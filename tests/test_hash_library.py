"""Tests for shared shader #include expansion and the bit-exact hash library."""

from __future__ import annotations

from dataclasses import replace
import hashlib
import json
import pathlib
import tempfile
import unittest

from tools.glslcpp.frontend import parse_program
from tools.glslcpp.frontend import preprocess
from tools.glslcpp.frontend.semantic import analyze_program

ROOT = pathlib.Path(__file__).resolve().parents[1]
SHARED_HASH = ROOT / "tools/glslcpp/shared/hash.glsl"
FIXTURE = ROOT / "tests/fixtures/hash_bitexact.json"


class SharedHashIncludeTests(unittest.TestCase):
    def test_splat_emits_only_authenticated_shared_hash_functions(self) -> None:
        from tools.glslcpp import check_corpus, generate_typed_slice as generator
        from tools.glslcpp.emit_typed_cpp import TypedEmissionError, render_typed_cpp
        from tools.glslcpp.parser import GeneratorError

        key = "synth/navierStokes:nsSplat"
        source = (check_corpus._corpus_root(ROOT) /
                  "sources/synth/navierStokes/nsSplat.glsl").read_text(encoding="utf-8")
        digest = hashlib.sha256(source.encode()).hexdigest()
        typed = analyze_program(parse_program(source, key))
        generator.validate_capabilities(typed, generator.APPROVED_CAPABILITIES, source_hash=digest)
        emitted = render_typed_cpp(typed, key, digest)
        self.assertIn("glsl::nm_rand_f32(", emitted)
        self.assertIn("glsl::nm_seed_u32(", emitted)
        forged = replace(typed, functions=tuple(
            replace(fn, body=fn.body[:-1]) if fn.name == "nm_rand_f32" else fn
            for fn in typed.functions))
        with self.assertRaisesRegex(GeneratorError, "shared hash"):
            generator.validate_capabilities(forged, generator.APPROVED_CAPABILITIES, source_hash=digest)
        with self.assertRaisesRegex(TypedEmissionError, "shared hash"):
            render_typed_cpp(forged, key, digest)

    def test_local_scratch_hashes_are_source_bound_and_keep_their_own_arithmetic(self) -> None:
        from tools.glslcpp import check_corpus, generate_typed_slice as generator
        from tools.glslcpp.emit_typed_cpp import TypedEmissionError, render_typed_cpp
        from tools.glslcpp.parser import GeneratorError

        for name in ("fibers", "scratches", "strayHair"):
            with self.subTest(effect=name):
                key = f"filter/{name}:{name}"
                source = (check_corpus._corpus_root(ROOT) /
                          f"sources/filter/{name}/{name}.glsl").read_text(encoding="utf-8")
                digest = hashlib.sha256(source.encode()).hexdigest()
                typed = analyze_program(parse_program(source, key))
                generator.validate_capabilities(
                    typed, generator.APPROVED_CAPABILITIES, source_hash=digest)
                emitted = render_typed_cpp(typed, key, digest)
                self.assertNotIn("glsl::nm_hash_u32(", emitted)
                self.assertIn(" >> ", emitted)
                forged = replace(typed, functions=tuple(
                    replace(fn, body=fn.body[:-1]) if fn.name == "nm_hash_u32" else fn
                    for fn in typed.functions))
                with self.assertRaisesRegex(GeneratorError, "local hash"):
                    generator.validate_capabilities(
                        forged, generator.APPROVED_CAPABILITIES, source_hash=digest)
                with self.assertRaisesRegex(TypedEmissionError, "local hash"):
                    render_typed_cpp(forged, key, digest)

    def test_expand_shared_hash_include_normalizes_parses_and_analyzes(self) -> None:
        source = (
            "#version 300 es\n"
            "precision highp float;\n"
            '#include "shared/hash.glsl"\n'
            "uniform int seed;\n"
            "out vec4 fragColor;\n"
            "void main() {\n"
            "    uint s = nm_seed_u32(seed);\n"
            "    ivec2 cell = nm_lattice_ivec2(gl_FragCoord.xy);\n"
            "    uint h = nm_cell_hash2(cell, s);\n"
            "    float v = nm_hash_to_unorm(h);\n"
            "    fragColor = vec4(v, v, v, 1.0);\n"
            "}\n"
        )
        expanded, used = preprocess.expand_shared_includes(source)
        self.assertEqual(("shared/hash.glsl",), used)
        self.assertIn("uint nm_hash_u32(uint u)", expanded)
        self.assertNotIn('#include "shared/hash.glsl"', expanded)

        normalized = preprocess.normalize(source)
        self.assertEqual(["fragColor"], normalized["outputs"])
        parsed = parse_program(source, "fixture/hash:hash", {})
        typed = analyze_program(parsed, "fixture/hash:hash")
        names = {fn.signature.name for fn in typed.functions if fn.body}
        self.assertIn("nm_hash_u32", names)
        self.assertIn("nm_pcg3d", names)
        self.assertIn("nm_cell_hash2", names)
        self.assertIn("nm_cell_hash3", names)

    def test_include_digest_uses_nm_include_v1_domain_framing(self) -> None:
        stage_bytes = b'void main() {}\n'
        shared_bytes = SHARED_HASH.read_bytes()
        digest = preprocess.include_digest(
            "shaders/main.glsl",
            stage_bytes,
            [("shared/hash.glsl", shared_bytes)],
        )
        hasher = hashlib.sha256()
        hasher.update(b"nm-include-v1\x00")
        for path, payload in (
            ("shaders/main.glsl", stage_bytes),
            ("shared/hash.glsl", shared_bytes),
        ):
            encoded_path = path.encode("utf-8")
            hasher.update(len(encoded_path).to_bytes(8, "big"))
            hasher.update(encoded_path)
            hasher.update(len(payload).to_bytes(8, "big"))
            hasher.update(payload)
        self.assertEqual(hasher.hexdigest(), digest)

    def test_malformed_traversal_unknown_and_cycle_includes_fail_closed(self) -> None:
        bad_cases = [
            '#include <shared/hash.glsl>\nvoid main() {}\n',
            '#include "other/hash.glsl"\nvoid main() {}\n',
            '#include "shared/../hash.glsl"\nvoid main() {}\n',
            '#include "shared/hash.wgsl"\nvoid main() {}\n',
            '#include "shared/missing.glsl"\nvoid main() {}\n',
            '#include "shared/hash.glsl" // trailing\nvoid main() {}\n',
        ]
        for source in bad_cases:
            with self.subTest(source=source.splitlines()[0]):
                with self.assertRaises(preprocess.PreprocessError):
                    preprocess.expand_shared_includes(source)

        with tempfile.TemporaryDirectory() as tmp:
            shared = pathlib.Path(tmp) / "shared"
            shared.mkdir()
            (shared / "a.glsl").write_text('#include "shared/b.glsl"\n', encoding="utf-8")
            (shared / "b.glsl").write_text('#include "shared/a.glsl"\n', encoding="utf-8")
            with self.assertRaisesRegex(preprocess.PreprocessError, "cycle"):
                preprocess.expand_shared_includes(
                    '#include "shared/a.glsl"\nvoid main() {}\n',
                    shared_root=pathlib.Path(tmp),
                )

    def test_validate_declared_includes_checks_order_uniqueness_and_paths(self) -> None:
        self.assertEqual(
            ["shared/a.glsl", "shared/hash.glsl"],
            preprocess.validate_declared_includes(["shared/a.glsl", "shared/hash.glsl"]),
        )
        for bad in (
            ["shared/hash.glsl", "shared/a.glsl"],
            ["shared/hash.glsl", "shared/hash.glsl"],
            ["shared/Hash.glsl", "shared/hash.glsl"],
            ["../shared/hash.glsl"],
            ["shared/hash.txt"],
            "shared/hash.glsl",
        ):
            with self.subTest(bad=bad):
                with self.assertRaises(preprocess.PreprocessError):
                    preprocess.validate_declared_includes(bad)

    def test_commented_include_is_ignored(self) -> None:
        source = (
            "// #include \"shared/missing.glsl\"\n"
            "/* #include \"shared/missing.glsl\" */\n"
            "out vec4 fragColor;\n"
            "void main() { fragColor = vec4(1.0); }\n"
        )
        expanded, used = preprocess.expand_shared_includes(source)
        self.assertEqual((), used)
        self.assertEqual(source, expanded)

    def test_tracked_hash_fixture_contains_all_sections(self) -> None:
        data = json.loads(FIXTURE.read_text(encoding="utf-8"))
        self.assertEqual(1, data["schemaVersion"])
        for key in (
            "hash_u32", "hash_uvec2", "hash_uvec3", "hash_uvec4",
            "pcg3d", "cell_hash2", "cell_hash3", "lattice_floor2",
            "seed_u32", "rand_u32", "rand_f32", "lattice_i32", "lattice_ivec3",
        ):
            self.assertTrue(data[key], f"missing fixture section {key}")


if __name__ == "__main__":
    unittest.main()
