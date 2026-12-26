"""The historical-reconstruction memo (``tools/glslcpp/regen_cache.py``).

A cache that can serve wrong bytes is worse than no cache: it turns a real
regression into a green suite. Most of what follows is therefore about the
guards, not the speed. Each guard is exercised in the failing direction --
the cache is made to *want* to serve a stale entry and required to refuse.

Only one test pays for a real regeneration (~29 s); the rest drive the
cache's own logic with cheap synthetic payloads.
"""

from __future__ import annotations

import copy
from concurrent.futures import ThreadPoolExecutor
import hashlib
import json
import os
import pathlib
import sys
import tempfile
import threading
import unittest
from unittest import mock

REPOSITORY = pathlib.Path(__file__).resolve().parents[1]
if str(REPOSITORY) not in sys.path:
    sys.path.insert(0, str(REPOSITORY))

from tools.glslcpp import generate_typed_slice, regen_cache  # noqa: E402
from tests.gate import full_run_only

ENV = "NOISEMAKER_REGEN_CACHE"


class _CacheTempDir:
    """A cache root outside the repository, with the env var set."""

    def __enter__(self):
        self._previous = os.environ.get(ENV)
        self._temporary = tempfile.TemporaryDirectory()
        os.environ[ENV] = self._temporary.name
        return pathlib.Path(self._temporary.name)

    def __exit__(self, *exc):
        if self._previous is None:
            os.environ.pop(ENV, None)
        else:
            os.environ[ENV] = self._previous
        self._temporary.cleanup()
        return False


class OffByDefaultTests(unittest.TestCase):
    """The default must be the old behaviour, exactly."""

    def test_unset_env_disables_the_cache_entirely(self) -> None:
        previous = os.environ.pop(ENV, None)
        try:
            self.assertIsNone(regen_cache.cache_root())
        finally:
            if previous is not None:
                os.environ[ENV] = previous

    def test_empty_env_is_treated_as_unset(self) -> None:
        previous = os.environ.get(ENV)
        os.environ[ENV] = ""
        try:
            self.assertIsNone(regen_cache.cache_root())
        finally:
            if previous is None:
                os.environ.pop(ENV, None)
            else:
                os.environ[ENV] = previous

    def test_the_installed_wrapper_is_transparent_when_off(self) -> None:
        # The generator's public callable is wrapped, and the wrapper keeps a
        # handle on the original so an audit can bypass it.
        self.assertTrue(
            getattr(generate_typed_slice.generate_outputs, "_regen_cached", False))
        self.assertTrue(
            callable(generate_typed_slice.generate_outputs._uncached))

    def test_installing_twice_does_not_double_wrap(self) -> None:
        first = generate_typed_slice.generate_outputs
        again = regen_cache.install(generate_typed_slice)
        self.assertIs(first, again)
        self.assertIs(first._uncached, again._uncached)


class ContainmentTests(unittest.TestCase):
    """Caches, like builds, never live in the tree."""

    def test_a_cache_root_inside_the_repository_is_refused(self) -> None:
        previous = os.environ.get(ENV)
        os.environ[ENV] = str(REPOSITORY / "scratch-cache")
        try:
            with self.assertRaises(regen_cache.RegenCacheError):
                regen_cache.cache_root()
        finally:
            if previous is None:
                os.environ.pop(ENV, None)
            else:
                os.environ[ENV] = previous
            # `cache_root` mkdirs before validating; leave nothing behind.
            stray = REPOSITORY / "scratch-cache"
            if stray.is_dir():
                stray.rmdir()

    def test_the_repository_itself_is_refused(self) -> None:
        previous = os.environ.get(ENV)
        os.environ[ENV] = str(REPOSITORY)
        try:
            with self.assertRaises(regen_cache.RegenCacheError):
                regen_cache.cache_root()
        finally:
            if previous is None:
                os.environ.pop(ENV, None)
            else:
                os.environ[ENV] = previous


class KeyTests(unittest.TestCase):
    """What the key covers, proved by making each input change it."""

    def setUp(self) -> None:
        regen_cache._SOURCE_FINGERPRINT = None

    def tearDown(self) -> None:
        regen_cache._SOURCE_FINGERPRINT = None

    def _isolated_sources(self) -> pathlib.Path:
        # The push gate runs these tests in separate processes sharing a
        # checkout. Each probe must hash and edit only its own source tree.
        root = pathlib.Path(self.enterContext(tempfile.TemporaryDirectory()))
        for relative in ("emit_typed_cpp.py", "frontend/varying_uv_profile.py"):
            target = root / relative
            target.parent.mkdir(parents=True, exist_ok=True)
            target.write_bytes((REPOSITORY / "tools/glslcpp" / relative).read_bytes())
        self.enterContext(mock.patch.object(regen_cache, "_TOOLS", root))
        return root

    def test_an_emitter_edit_changes_the_source_fingerprint(self) -> None:
        """THE load-bearing guard. Without it a cache would serve pre-fix
        bytes after an emitter fix -- and the 2026-08-19 alias fix moved 42
        frozen pins, every one of which would have stayed green."""
        victim = self._isolated_sources() / "emit_typed_cpp.py"
        before = regen_cache.source_fingerprint()
        original = victim.read_bytes()
        victim.write_bytes(original + b"\n# probe\n")
        regen_cache._SOURCE_FINGERPRINT = None
        self.assertNotEqual(before, regen_cache.source_fingerprint())
        victim.write_bytes(original)
        regen_cache._SOURCE_FINGERPRINT = None
        self.assertEqual(before, regen_cache.source_fingerprint())

    def test_a_frontend_profile_edit_also_changes_it(self) -> None:
        """Not just the two authorities: any frontend record is an input."""
        victim = self._isolated_sources() / "frontend/varying_uv_profile.py"
        before = regen_cache.source_fingerprint()
        victim.write_bytes(victim.read_bytes() + b"\n# probe\n")
        regen_cache._SOURCE_FINGERPRINT = None
        self.assertNotEqual(before, regen_cache.source_fingerprint())

    def test_bytecode_directories_are_excluded_from_the_fingerprint(self) -> None:
        """Otherwise the key churns whenever the interpreter writes bytecode,
        and the cache never hits. Proved by planting one and requiring the
        fingerprint to hold still."""
        root = self._isolated_sources()
        before = regen_cache.source_fingerprint()
        (root / "__pycache__").mkdir()
        (root / "__pycache__" / "regen_probe.cpython-99.py").write_text(
            "# planted bytecode-adjacent source\n")
        (root / "emit_typed_cpp.pyc").write_bytes(b"bytecode")
        regen_cache._SOURCE_FINGERPRINT = None
        self.assertEqual(before, regen_cache.source_fingerprint())

    def test_removing_one_row_changes_the_spec_fingerprint(self) -> None:
        spec = generate_typed_slice.load_slice(REPOSITORY)
        projection = copy.deepcopy(spec)
        projection["programs"] = projection["programs"][:-1]
        self.assertNotEqual(regen_cache.spec_fingerprint(spec),
                            regen_cache.spec_fingerprint(projection))

    def test_key_ordering_is_irrelevant_but_content_is_not(self) -> None:
        spec = generate_typed_slice.load_slice(REPOSITORY)
        reordered = json.loads(json.dumps(spec))  # same content, fresh dict
        self.assertEqual(regen_cache.spec_fingerprint(spec),
                         regen_cache.spec_fingerprint(reordered))
        mutated = copy.deepcopy(spec)
        mutated["programs"][0] = dict(mutated["programs"][0])
        mutated["programs"][0]["defines"] = {"PROBE": 1}
        self.assertNotEqual(regen_cache.spec_fingerprint(spec),
                            regen_cache.spec_fingerprint(mutated))

    def test_the_entry_key_combines_both_inputs(self) -> None:
        spec = generate_typed_slice.load_slice(REPOSITORY)
        expected = hashlib.sha256(
            f"{regen_cache.source_fingerprint()}:"
            f"{regen_cache.spec_fingerprint(spec)}:"
            f"{regen_cache.compatibility_fingerprint(REPOSITORY)}:"
            f"{regen_cache.repository_inputs_fingerprint(REPOSITORY)}"
            .encode()).hexdigest()
        self.assertEqual(expected, regen_cache.entry_key(spec))

    def test_compatibility_document_presence_and_content_change_the_key(self) -> None:
        """An absent compatibility document must never collide with a present
        (or modified) document in the cache key."""
        spec = generate_typed_slice.load_slice(REPOSITORY)
        with tempfile.TemporaryDirectory() as tmp:
            repo = pathlib.Path(tmp)
            compat = repo / "src/effects/generated/backend_compatibility.json"

            absent_fp = regen_cache.compatibility_fingerprint(repo)
            absent_key = regen_cache.entry_key(spec, repo)
            self.assertEqual("absent", absent_fp)

            compat.parent.mkdir(parents=True, exist_ok=True)
            compat.write_bytes(b"")
            empty_fp = regen_cache.compatibility_fingerprint(repo)
            empty_key = regen_cache.entry_key(spec, repo)
            self.assertTrue(empty_fp.startswith("present:"))
            self.assertNotEqual(absent_fp, empty_fp)
            self.assertNotEqual(absent_key, empty_key)

            tracked = (REPOSITORY / "src/effects/generated/backend_compatibility.json").read_bytes()
            compat.write_bytes(tracked)
            present_fp = regen_cache.compatibility_fingerprint(repo)
            present_key = regen_cache.entry_key(spec, repo)
            self.assertNotEqual(empty_fp, present_fp)
            self.assertNotEqual(absent_key, present_key)
            self.assertNotEqual(empty_key, present_key)
            self.assertEqual(present_fp, regen_cache.compatibility_fingerprint(REPOSITORY))
            self.assertNotEqual(present_key, regen_cache.entry_key(spec, REPOSITORY))

            compat.write_bytes(tracked + b"\n")
            modified_key = regen_cache.entry_key(spec, repo)
            self.assertNotEqual(present_key, modified_key)

    def test_repository_inputs_cover_all_custom_adapter_sources_and_headers(self) -> None:
        """Every custom adapter source/header read by the typed generator,
        the shared GLSL include tree, and the active corpus change the key."""
        import importlib
        import pkgutil
        from tools.glslcpp import frontend as frontend_pkg

        discovered: set[pathlib.PurePosixPath] = {
            pathlib.PurePosixPath("src/effects/bit_effects.cpp"),
        }
        for info in pkgutil.iter_modules(frontend_pkg.__path__,
                                         prefix=frontend_pkg.__name__ + "."):
            mod = importlib.import_module(info.name)
            for attr in ("CUSTOM_ADAPTER_SOURCE", "CUSTOM_ADAPTER_HEADER"):
                val = getattr(mod, attr, None)
                if isinstance(val, str):
                    discovered.add(pathlib.PurePosixPath(val))
        self.assertTrue(
            discovered.issubset(set(regen_cache._CUSTOM_ADAPTER_FILES)),
            f"missing from _CUSTOM_ADAPTER_FILES: "
            f"{sorted(str(p) for p in discovered - set(regen_cache._CUSTOM_ADAPTER_FILES))}",
        )

        spec = generate_typed_slice.load_slice(REPOSITORY)
        with tempfile.TemporaryDirectory() as tmp:
            repo = pathlib.Path(tmp)
            # Populate all tracked adapter files, shared hash include, and a corpus file.
            corpus_file = regen_cache._active_corpus_relative() / "manifest.json"
            shared_file = pathlib.PurePosixPath("tools/glslcpp/shared/hash.glsl")
            watched = list(regen_cache._CUSTOM_ADAPTER_FILES) + [shared_file, corpus_file]
            for rel in watched:
                target = repo / rel
                target.parent.mkdir(parents=True, exist_ok=True)
                target.write_bytes((REPOSITORY / rel).read_bytes())

            baseline_fp = regen_cache.repository_inputs_fingerprint(repo)
            baseline_key = regen_cache.entry_key(spec, repo)
            for rel in watched:
                target = repo / rel
                original = target.read_bytes()
                try:
                    target.write_bytes(original + b"\n// comment-only edit\n")
                    self.assertNotEqual(
                        baseline_fp,
                        regen_cache.repository_inputs_fingerprint(repo),
                        f"editing {rel} did not change repository_inputs_fingerprint",
                    )
                    self.assertNotEqual(
                        baseline_key,
                        regen_cache.entry_key(spec, repo),
                        f"editing {rel} did not change entry_key",
                    )
                finally:
                    target.write_bytes(original)
            self.assertEqual(baseline_key, regen_cache.entry_key(spec, repo))

            # Replacing an adapter file with a symlink to identical bytes must
            # still change the key so the generator's symlink guard executes.
            remap_rel = pathlib.PurePosixPath("src/effects/remap.cpp")
            remap_path = repo / remap_rel
            shadow = repo / "shadow_remap.cpp"
            shadow.write_bytes(remap_path.read_bytes())
            remap_path.unlink()
            remap_path.symlink_to(shadow)
            self.assertNotEqual(baseline_key, regen_cache.entry_key(spec, repo))


class StoreAndLoadTests(unittest.TestCase):
    """Round-tripping, and the ways a half-written entry could be served."""

    PAYLOAD = {"src/typed_generated/typed_slice.cpp": b"// bytes\n",
               "src/typed_generated/typed_manifest.json": b"{}\n"}

    def test_round_trip_is_byte_exact(self) -> None:
        with _CacheTempDir() as root:
            regen_cache.store(root, "a" * 64, self.PAYLOAD, {"programs": []})
            self.assertEqual(self.PAYLOAD, regen_cache.load(root, "a" * 64))

    def test_a_missing_entry_is_a_miss_not_an_error(self) -> None:
        with _CacheTempDir() as root:
            self.assertIsNone(regen_cache.load(root, "b" * 64))

    def test_a_missing_blob_makes_the_entry_a_miss(self) -> None:
        """A truncated entry must never be served as a partial hit."""
        with _CacheTempDir() as root:
            regen_cache.store(root, "c" * 64, self.PAYLOAD, {"programs": []})
            directory = regen_cache._entry_dir(root, "c" * 64)
            blobs = [p for p in directory.iterdir()
                     if p.name not in {"index.json", "spec.json"}]
            self.assertTrue(blobs)
            blobs[0].unlink()
            self.assertIsNone(regen_cache.load(root, "c" * 64))

    def test_a_corrupt_index_makes_the_entry_a_miss(self) -> None:
        with _CacheTempDir() as root:
            regen_cache.store(root, "d" * 64, self.PAYLOAD, {"programs": []})
            (regen_cache._entry_dir(root, "d" * 64) / "index.json").write_text("{")
            self.assertIsNone(regen_cache.load(root, "d" * 64))

    def test_no_partial_files_survive_a_completed_store(self) -> None:
        with _CacheTempDir() as root:
            regen_cache.store(root, "e" * 64, self.PAYLOAD, {"programs": []})
            leftovers = list(regen_cache._entry_dir(root, "e" * 64)
                             .glob("*.partial"))
            self.assertEqual([], leftovers)

    def test_concurrent_same_key_stores_complete_without_colliding(self) -> None:
        blob = hashlib.sha256(next(iter(self.PAYLOAD)).encode()).hexdigest()[:16]
        for target_name in ("spec.json", blob, "index.json"):
            with self.subTest(target=target_name), _CacheTempDir() as root:
                outputs = self.PAYLOAD if target_name == blob else {}
                spec = {"programs": []} if target_name == "spec.json" else None
                barrier = threading.Barrier(2)
                replace = pathlib.Path.replace

                def synchronized_replace(source, target):
                    if pathlib.Path(target).name == target_name:
                        barrier.wait(timeout=10)
                    return replace(source, target)

                with mock.patch.object(pathlib.Path, "replace", synchronized_replace), \
                        ThreadPoolExecutor(max_workers=2) as pool:
                    futures = [pool.submit(regen_cache.store, root, "a" * 64,
                                           outputs, spec)
                               for _ in range(2)]
                    errors = [future.exception(timeout=15) for future in futures]
                self.assertEqual([None, None], errors)
                self.assertEqual(outputs, regen_cache.load(root, "a" * 64))
                directory = regen_cache._entry_dir(root, "a" * 64)
                if spec is not None:
                    self.assertEqual(spec, json.loads((directory / "spec.json").read_text()))
                self.assertEqual([], list(directory.glob("*.partial")))

    def test_failed_replace_cleans_up_its_temporary_file(self) -> None:
        with _CacheTempDir() as root:
            with mock.patch.object(pathlib.Path, "replace", side_effect=OSError("write failure")):
                with self.assertRaisesRegex(OSError, "write failure"):
                    regen_cache.store(root, "a" * 64, self.PAYLOAD, {"programs": []})
            self.assertEqual([], list(regen_cache._entry_dir(root, "a" * 64)
                                      .glob("*.partial")))

    def test_the_spec_is_stored_so_the_entry_can_be_audited(self) -> None:
        with _CacheTempDir() as root:
            regen_cache.store(root, "f" * 64, self.PAYLOAD, {"programs": [1]})
            spec_path = regen_cache._entry_dir(root, "f" * 64) / "spec.json"
            self.assertTrue(spec_path.is_file())
            self.assertEqual({"programs": [1]},
                             json.loads(spec_path.read_text()))


class RuntimeSourceDriftTests(unittest.TestCase):
    """A long-lived process must not cache with code loaded before an edit."""

    def test_source_edit_after_import_bypasses_read_and_write(self) -> None:
        class FakeGenerator:
            _ROOT = REPOSITORY

            def __init__(self) -> None:
                self.payload = b"before-edit"

            def load_slice(self, _repository):
                return {"programs": []}

            def generate_outputs(self, _repository=None):
                return {"artifact": self.payload}

        fake = FakeGenerator()
        with _CacheTempDir(), \
                mock.patch.object(regen_cache, "_import_collaborators"), \
                mock.patch.object(regen_cache, "_callable_snapshot",
                                  return_value={}), \
                mock.patch.object(regen_cache, "_fresh_source_fingerprint",
                                  return_value="loaded-source") as fresh:
            wrapped = regen_cache.install(fake)
            self.assertEqual(b"before-edit", wrapped(REPOSITORY)["artifact"])
            fake.payload = b"after-edit"
            fresh.return_value = "edited-on-disk"
            self.assertEqual(b"after-edit", wrapped(REPOSITORY)["artifact"])
            self.assertEqual(1, wrapped.source_drift_bypassed)


class EquivalenceTests(unittest.TestCase):
    """The only claim that ultimately matters: a hit equals the real thing.

    This is the one test that pays for a real regeneration.
    """

    @full_run_only
    def test_a_hit_is_byte_identical_to_an_uncached_regeneration(self) -> None:
        uncached = generate_typed_slice.generate_outputs._uncached
        spec = generate_typed_slice.load_slice(REPOSITORY)
        projection = copy.deepcopy(spec)
        projection["programs"] = [row for row in projection["programs"]
                                  if row["program_key"] != "filter/wobble:wobble"]
        with _CacheTempDir():
            with mock.patch.object(generate_typed_slice, "load_slice",
                                   return_value=projection):
                miss = generate_typed_slice.generate_outputs(REPOSITORY)
                hit = generate_typed_slice.generate_outputs(REPOSITORY)
                truth = uncached(REPOSITORY)
        self.assertEqual(set(truth), set(miss))
        for name in truth:
            self.assertEqual(truth[name], miss[name], f"{name}: miss differs")
            self.assertEqual(truth[name], hit[name], f"{name}: hit differs")

    def test_two_different_projections_do_not_share_an_entry(self) -> None:
        """The failure this rules out: one projection served for another."""
        spec = generate_typed_slice.load_slice(REPOSITORY)
        first = copy.deepcopy(spec)
        first["programs"] = [r for r in first["programs"]
                             if r["program_key"] != "filter/wobble:wobble"]
        second = copy.deepcopy(spec)
        second["programs"] = [r for r in second["programs"]
                              if r["program_key"] != "filter/parallax:parallax"]
        self.assertNotEqual(regen_cache.entry_key(first),
                            regen_cache.entry_key(second))


class CompatibilityDocumentCacheTests(unittest.TestCase):
    """Transitioning between absent and present compatibility documents with
    one cache directory must invalidate stale outputs and reuse identical ones."""

    def test_absent_to_tracked_compatibility_document_invalidates_and_reuses_cache(self) -> None:
        tracked_compat = (
            REPOSITORY / "src/effects/generated/backend_compatibility.json"
        ).read_bytes()

        class CompatAwareGenerator:
            def __init__(self, repo: pathlib.Path) -> None:
                self._ROOT = repo

            def load_slice(self, _repository):
                return {"programs": [{"program_key": "synth/noise:noise"}]}

            def generate_outputs(self, repository=None):
                target = pathlib.Path(repository if repository is not None else self._ROOT)
                compat = target / "src/effects/generated/backend_compatibility.json"
                if compat.is_file():
                    payload = hashlib.sha256(compat.read_bytes()).hexdigest().encode("ascii")
                else:
                    payload = b"absent-compat-routes"
                return {"src/typed_generated/typed_manifest.json": payload}

        with tempfile.TemporaryDirectory() as repo_tmp, _CacheTempDir():
            repo = pathlib.Path(repo_tmp)
            compat_path = repo / "src/effects/generated/backend_compatibility.json"
            out_path = repo / "src/typed_generated/typed_manifest.json"
            out_path.parent.mkdir(parents=True, exist_ok=True)

            generator = CompatAwareGenerator(repo)
            with mock.patch.object(regen_cache, "_import_collaborators"), \
                    mock.patch.object(regen_cache, "_callable_snapshot", return_value={}), \
                    mock.patch.object(regen_cache, "_fresh_source_fingerprint",
                                      return_value="stable-source"):
                wrapped = regen_cache.install(generator)
                # 1. Generate without compatibility document and write output.
                absent_outputs = wrapped(repo)
                self.assertEqual(1, wrapped.misses)
                self.assertEqual(0, wrapped.hits)
                out_path.write_bytes(absent_outputs["src/typed_generated/typed_manifest.json"])

                # 2. Restore tracked compatibility document: cached check must miss
                #    and produce outputs that differ from the stale on-disk file.
                compat_path.parent.mkdir(parents=True, exist_ok=True)
                compat_path.write_bytes(tracked_compat)
                present_outputs = wrapped(repo)
                self.assertEqual(2, wrapped.misses)
                self.assertEqual(0, wrapped.hits)
                self.assertNotEqual(
                    out_path.read_bytes(),
                    present_outputs["src/typed_generated/typed_manifest.json"],
                )
                self.assertEqual(
                    present_outputs,
                    wrapped._uncached(repo),
                )

                # 3. Write regenerated output and repeat check: cache hits and matches.
                out_path.write_bytes(present_outputs["src/typed_generated/typed_manifest.json"])
                cached_again = wrapped(repo)
                self.assertEqual(2, wrapped.misses)
                self.assertEqual(1, wrapped.hits)
                self.assertEqual(
                    out_path.read_bytes(),
                    cached_again["src/typed_generated/typed_manifest.json"],
                )


class CustomAdapterCacheTests(unittest.TestCase):
    """Editing any of the six custom adapter C++ sources with one cache
    directory must invalidate stale outputs and reuse identical ones."""

    _ADAPTER_SOURCES = (
        "src/effects/remap.cpp",
        "src/effects/snow.cpp",
        "src/effects/crt.cpp",
        "src/effects/f32_color.cpp",
        "src/effects/median.cpp",
        "src/effects/bit_effects.cpp",
    )

    def test_editing_each_custom_adapter_source_invalidates_and_reuses_cache(self) -> None:
        sources = self._ADAPTER_SOURCES

        class AdapterAwareGenerator:
            def __init__(self, repo: pathlib.Path) -> None:
                self._ROOT = repo

            def load_slice(self, _repository):
                return {"programs": [{"program_key": "filter/remap:remap"}]}

            def generate_outputs(self, repository=None):
                target = pathlib.Path(repository if repository is not None else self._ROOT)
                digests = {
                    rel: hashlib.sha256((target / rel).read_bytes()).hexdigest()
                    for rel in sources
                }
                payload = json.dumps(digests, sort_keys=True).encode("utf-8")
                return {"src/typed_generated/typed_manifest.json": payload}

        with tempfile.TemporaryDirectory() as repo_tmp, _CacheTempDir():
            repo = pathlib.Path(repo_tmp)
            for rel in sources:
                dest = repo / rel
                dest.parent.mkdir(parents=True, exist_ok=True)
                dest.write_bytes((REPOSITORY / rel).read_bytes())
            out_path = repo / "src/typed_generated/typed_manifest.json"
            out_path.parent.mkdir(parents=True, exist_ok=True)

            generator = AdapterAwareGenerator(repo)
            with mock.patch.object(regen_cache, "_import_collaborators"), \
                    mock.patch.object(regen_cache, "_callable_snapshot", return_value={}), \
                    mock.patch.object(regen_cache, "_fresh_source_fingerprint",
                                      return_value="stable-source"):
                wrapped = regen_cache.install(generator)
                initial = wrapped(repo)
                out_path.write_bytes(initial["src/typed_generated/typed_manifest.json"])
                expected_misses = 1
                expected_hits = 0
                self.assertEqual(expected_misses, wrapped.misses)
                self.assertEqual(expected_hits, wrapped.hits)

                for rel in sources:
                    target = repo / rel
                    target.write_bytes(target.read_bytes() + b"\n// comment-only edit\n")
                    updated = wrapped(repo)
                    expected_misses += 1
                    self.assertEqual(expected_misses, wrapped.misses)
                    self.assertEqual(expected_hits, wrapped.hits)
                    self.assertNotEqual(
                        out_path.read_bytes(),
                        updated["src/typed_generated/typed_manifest.json"],
                        f"stale manifest accepted after editing {rel}",
                    )
                    self.assertEqual(updated, wrapped._uncached(repo))

                    out_path.write_bytes(updated["src/typed_generated/typed_manifest.json"])
                    reused = wrapped(repo)
                    expected_hits += 1
                    self.assertEqual(expected_misses, wrapped.misses)
                    self.assertEqual(expected_hits, wrapped.hits)
                    self.assertEqual(
                        out_path.read_bytes(),
                        reused["src/typed_generated/typed_manifest.json"],
                    )


if __name__ == "__main__":
    unittest.main()


class ForgedProgramBypassTests(unittest.TestCase):
    """The hole the suite found on this cache's first run.

    Several tests forge a program by patching a collaborator and require
    `generate_outputs` to RAISE. The spec is untouched, so a spec-keyed memo
    would hand back the good bytes and the guard would never fire. The cache
    must stand down instead.
    """

    def test_a_patched_collaborator_is_detected(self) -> None:
        self.assertFalse(regen_cache._collaborators_are_patched(generate_typed_slice))
        with mock.patch.object(generate_typed_slice, "validate_capabilities"):
            self.assertTrue(
                regen_cache._collaborators_are_patched(generate_typed_slice))
        self.assertFalse(regen_cache._collaborators_are_patched(generate_typed_slice))

    def test_every_collaborator_the_suite_forges_is_detected(self) -> None:
        """The guard scans the namespace rather than a list of names. A list
        was tried first and missed `apply_smooth_edge_luma_weights` -- one of
        an `apply_*` family that grows with every carrier. These are the
        names the suite actually patches, plus one from that family."""
        for name in ("analyze_program", "validate_capabilities",
                     "render_typed_cpp", "apply_smooth_edge_luma_weights"):
            if not hasattr(generate_typed_slice, name):
                continue
            with self.subTest(collaborator=name):
                with mock.patch.object(generate_typed_slice, name):
                    self.assertTrue(
                        regen_cache._collaborators_are_patched(generate_typed_slice),
                        f"{name} is patched but the cache would still serve")
        for owner, name in (("check_corpus", "validate_corpus"),
                            ("check_semantics", "semantic_report")):
            target = getattr(generate_typed_slice, owner, None)
            if target is None or not hasattr(target, name):
                continue
            with self.subTest(collaborator=f"{owner}.{name}"):
                with mock.patch.object(target, name):
                    self.assertTrue(
                        regen_cache._collaborators_are_patched(generate_typed_slice))

    def test_a_patched_class_attribute_is_detected(self) -> None:
        """The second hole, and the one that cost three RED tests.

        `emit_typed_cpp._Emitter` is reached through a `from ... import`
        binding, so the emitter module is not an attribute of the generator
        and a module-level-only scan never saw it. Worse, the alias suite
        patches *methods* on that class, which a module-level scan could not
        see even if it had the module. The memo served pre-patch bytes and
        three neutralization tests -- whose whole job is to go RED -- came
        back green under the cache and red without it.

        The snapshot now walks every module under `tools.glslcpp` and every
        class inside them, so both shapes are covered.
        """
        from tools.glslcpp import emit_typed_cpp

        self.assertFalse(regen_cache._collaborators_are_patched(generate_typed_slice))
        for method in ("_collect_pooled_vector_aliases", "__post_init__"):
            with self.subTest(method=method):
                with mock.patch.object(emit_typed_cpp._Emitter, method,
                                       lambda self, *a, **k: None):
                    self.assertTrue(
                        regen_cache._collaborators_are_patched(generate_typed_slice),
                        f"_Emitter.{method} is patched but the cache would "
                        f"still serve")
        self.assertFalse(regen_cache._collaborators_are_patched(generate_typed_slice))

    def test_the_baseline_covers_the_whole_package_not_what_happened_to_load(
            self) -> None:
        """A collaborator imported after the snapshot would never be compared.

        It cannot be snapshot on first sight either: `mock.patch` imports its
        target before patching it, so first sight is already the patched
        value. `install` therefore imports the package up front, and this
        pins that the baseline really does span it.
        """
        baseline = generate_typed_slice._regen_cache_baseline
        owners = {owner for owner, _ in baseline if owner is not None}
        modules = {name for name in owners if name in sys.modules}
        self.assertIn("tools.glslcpp.emit_typed_cpp", modules)
        self.assertIn("tools.glslcpp.frontend.varying_uv_profile", modules)
        self.assertIn(("tools.glslcpp.emit_typed_cpp._Emitter",
                       "_collect_pooled_vector_aliases"), baseline)
        # And nothing under the package is missing from the recorded set.
        recorded = generate_typed_slice._regen_cache_baseline_modules
        self.assertLessEqual(set(regen_cache._collaborator_modules()),
                             set(recorded))

    def test_patching_with_a_plain_lambda_is_detected(self) -> None:
        """The hole that showed up as a FLAKY test.

        `mock.patch.object(target, name, a_lambda)` installs the lambda
        itself -- no Mock object ever exists -- so a type-sniffing guard
        misses it, and whether the test passed depended on whether an
        earlier test had already populated the entry. Identity against the
        import-time snapshot catches it.
        """
        self.assertFalse(regen_cache._collaborators_are_patched(generate_typed_slice))
        with mock.patch.object(generate_typed_slice,
                               "apply_const_global_tables",
                               lambda program, *a, **k: program):
            self.assertTrue(
                regen_cache._collaborators_are_patched(generate_typed_slice))
        self.assertFalse(regen_cache._collaborators_are_patched(generate_typed_slice))

    def test_the_guard_compares_identity_not_type(self) -> None:
        """Replacing a collaborator with an identical-looking function is
        still a replacement."""
        original = generate_typed_slice.validate_capabilities
        twin = lambda *a, **k: original(*a, **k)  # noqa: E731
        with mock.patch.object(generate_typed_slice,
                               "validate_capabilities", twin):
            self.assertTrue(
                regen_cache._collaborators_are_patched(generate_typed_slice))

    def test_the_snapshot_excludes_load_slice_and_non_callables(self) -> None:
        baseline = generate_typed_slice._regen_cache_baseline
        self.assertNotIn((None, "load_slice"), baseline)
        self.assertTrue(baseline, "the snapshot must not be empty")
        for (_owner, _name), value in baseline.items():
            self.assertTrue(callable(value))

    def test_patching_load_slice_alone_does_NOT_bypass(self) -> None:
        """Projections are the cache's whole purpose; they must still hit."""
        spec = generate_typed_slice.load_slice(REPOSITORY)
        with mock.patch.object(generate_typed_slice, "load_slice",
                               return_value=spec):
            self.assertFalse(
                regen_cache._collaborators_are_patched(generate_typed_slice))

    @full_run_only
    def test_a_forged_program_still_raises_with_the_cache_warm(self) -> None:
        """End to end: warm the cache on the live spec, then forge and
        require the generator's guard to fire anyway."""
        with _CacheTempDir():
            generate_typed_slice.generate_outputs(REPOSITORY)   # warm
            self.assertGreaterEqual(generate_typed_slice.generate_outputs.misses, 1)

            def refuse(*args, **kwargs):
                raise generate_typed_slice.GeneratorError("forged")

            with mock.patch.object(generate_typed_slice,
                                   "validate_capabilities", side_effect=refuse):
                with self.assertRaises(generate_typed_slice.GeneratorError):
                    generate_typed_slice.generate_outputs(REPOSITORY)


class AuditTests(unittest.TestCase):
    """The audit reports, it never crashes.

    A real audit found a poisoned entry -- one stored during a run with a
    forged collaborator, before the bypass guard existed -- and the first
    version of `verify_all` died on it instead of reporting it. An audit that
    aborts on the first bad entry cannot tell you how many others there are.
    """

    @full_run_only
    def test_an_unverifiable_entry_is_reported_not_raised(self) -> None:
        with _CacheTempDir() as root:
            # A spec that cannot possibly regenerate: the audit must survive it.
            regen_cache.store(root, "9" * 64,
                              {"src/typed_generated/typed_slice.cpp": b"x"},
                              {"programs": [{"program_key": "nope:nope",
                                             "defines": {}}]})
            code = regen_cache.verify_all()
        self.assertEqual(1, code, "a poisoned entry must fail the audit")

    def test_an_entry_without_a_stored_spec_is_unverifiable_not_passing(self) -> None:
        with _CacheTempDir() as root:
            regen_cache.store(root, "8" * 64,
                              {"src/typed_generated/typed_slice.cpp": b"x"})
            self.assertFalse((regen_cache._entry_dir(root, "8" * 64)
                              / "spec.json").exists())
            # Counted as unverifiable, which is not the same as verified.
            self.assertEqual(1, regen_cache.verify_all())
