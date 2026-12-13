from __future__ import annotations

import hashlib
import copy
import json
import os
import pathlib
import subprocess
import tempfile
import unittest

from tests import corpus_census
from tools.glslcpp.check_corpus import REVISION as CORPUS_REVISION
from tools.dsl import generate_backend_compatibility as generator
from tools.dsl import mesh_render_contract


ROOT = pathlib.Path(__file__).resolve().parents[1]
# No defaults, and no import-time abort: the frozen CPU authority and the live
# shader checkout live outside the repository at machine-specific locations, so
# they must arrive by env. Raising here would break `unittest discover` for the
# entire suite on any checkout that lacks them, so the gate moved into
# setUpClass -- unset env skips, a set-but-wrong env still fails hard.
CPU_ENV = os.environ.get("NOISEMAKER_CPU_ROOT")
SHADER_ENV = os.environ.get("NOISEMAKER_SHADER_GIT")
CPU_ROOT = pathlib.Path(CPU_ENV or "/nonexistent")
SHADER_GIT = pathlib.Path(SHADER_ENV or "/nonexistent")
MANIFEST = ROOT / "src/effects/generated/backend_compatibility.json"


class UnboundSamplerCompatibilityTests(unittest.TestCase):
    def test_remap_sampler_and_mode_use_the_same_surface(self) -> None:
        metadata = json.loads((corpus_census.CORPUS / "metadata.json").read_bytes())
        effect = metadata["effects"]["synth/remap"]
        current = effect["passes"][0]
        _, uniforms, samplers = generator._remap_top_level_binding_abi(effect, current)
        generator._validate_sampler_sources(samplers, current["inputs"])
        sources = {row["name"]: row["source_name"] for row in uniforms}
        self.assertEqual({row["name"]: row["resource"] for row in samplers},
                         {f"zone{i}_tex": f"zone{i}Tex" for i in range(8)})
        for index in range(8):
            self.assertEqual(sources[f"zone{index}_active"], f"zone{index}Tex")
        for other in ("zone0_tex", "zone1Tex", None):
            broken = copy.deepcopy(current)
            broken["inputs"]["zone0_tex"] = other
            with self.subTest(source=other), self.assertRaises(generator.CompatibilityError):
                generator._remap_top_level_binding_abi(effect, broken)

    def test_persisted_unfed_sampler_is_validated_against_its_pass(self) -> None:
        document = json.loads(MANIFEST.read_text())
        key = "filter/blur:blurH"
        rows = [row for section in ("canonical_programs", "fragments")
                for row in document[section] if row["program_key"] == key]
        self.assertEqual(2, len(rows))
        name = rows[0]["samplers"][0]["name"]
        for row in rows:
            row["samplers"][0].update(source="transparent_black", resource=None)
            del row["authority_pass"]["inputs"][name]
        for row in document["reference_passes"]:
            if row["program_key"] == key:
                del row["authority_pass"]["inputs"][name]
        typed = generator._authenticated_typed_manifest(ROOT)
        evidence = generator._factory_evidence(
            ROOT, {row["program_key"]: row for row in typed["programs"]},
            {row["program_key"]: row for row in document["canonical_programs"]})
        generator.validate_document(document, factory_evidence=evidence)
        for mutation in ({"resource": "forged"}, {"source": "forged"},
                         {"type": "float"}, {"cpp_type": "float"}):
            with self.subTest(mutation=mutation):
                forged = copy.deepcopy(document)
                for section in ("canonical_programs", "fragments"):
                    row = next(row for row in forged[section] if row["program_key"] == key)
                    row["samplers"][0].update(mutation)
                with self.assertRaises(generator.CompatibilityError):
                    generator.validate_document(forged, factory_evidence=evidence)
        rows[0]["authority_pass"]["inputs"][name] = "requiredTex"
        with self.assertRaises(generator.CompatibilityError):
            generator.validate_document(document, factory_evidence=evidence)

    def test_unfed_sampler_has_an_explicit_black_source(self) -> None:
        typed = {"program_key": "fixture/unbound:main", "typed_abi": {
            "uniforms": [{"name": "inputTex", "type": "sampler2D"}],
            "samplers": ["inputTex"],
        }}
        abi, uniforms, samplers = generator._binding_abi({}, {"inputs": {}}, typed)
        self.assertEqual({"unresolved": []}, abi)
        self.assertEqual([], uniforms)
        self.assertEqual([{"name": "inputTex", "type": "sampler2D",
                           "cpp_type": "const Surface&", "source": "transparent_black",
                           "resource": None}], samplers)

    def test_fed_sampler_preserves_its_required_resource(self) -> None:
        typed = {"program_key": "fixture/bound:main", "typed_abi": {
            "uniforms": [{"name": "inputTex", "type": "sampler2D"}],
            "samplers": ["inputTex"],
        }}
        abi, _, samplers = generator._binding_abi(
            {}, {"inputs": {"inputTex": "requiredTex"}}, typed)
        self.assertEqual({"unresolved": []}, abi)
        self.assertEqual("resource", samplers[0]["source"])
        self.assertEqual("requiredTex", samplers[0]["resource"])


class ViewCompatibilityTests(unittest.TestCase):
    def test_view_uniforms_require_the_declared_program_and_carrier(self):
        landscape = "render/renderLandscape3d:landscape"
        depth = "render/pointsBillboardRender:depthKeys"

        def binding(key, name, typ, params=None):
            typed = {"program_key": key, "typed_abi": {
                "uniforms": [{"name": name, "type": typ}], "samplers": []}}
            _, uniforms, _ = generator._binding_abi({"params": params or {}}, {}, typed)
            return uniforms[0]

        lit = "render/renderLit3d:renderLit3d"
        for key in (landscape, depth, lit):
            row = binding(key, "viewMatrix", "mat4")
            self.assertEqual((row["source"], row["cpp_type"]), ("reserved_runtime_state", "glsl::Mat4"))
        for name, typ, carrier in (("viewPosition", "vec3", "glsl::Vec3"),
                                   ("viewTanHalfFov", "float", "float"),
                                   ("viewOrthoHeight", "float", "float")):
            self.assertEqual(binding(landscape, name, typ)["cpp_type"], carrier)
            if name == "viewOrthoHeight":
                with self.assertRaises(generator.CompatibilityError):
                    binding(lit, name, typ)
            else:
                self.assertEqual(binding(lit, name, typ)["cpp_type"], carrier)
            with self.assertRaises(generator.CompatibilityError):
                binding(depth, name, typ)
        with self.assertRaises(generator.CompatibilityError):
            binding("fixture/unrelated:pass", "viewMatrix", "mat4")
        with self.assertRaises(generator.CompatibilityError):
            binding(depth, "viewMatrix", "mat3")
        with self.assertRaises(generator.CompatibilityError):
            binding(landscape, "viewPosition", "vec3", {"viewPosition": {"type": "vec3"}})

    def test_point_pose_bindings_reject_narrowed_or_missing_vectors(self):
        for key in ("render/pointsRender:deposit", "render/pointsBillboardRender:deposit"):
            for name in ("rotation", "translation"):
                document = json.loads((ROOT / "src/effects/generated/backend_compatibility.json").read_bytes())
                row = next(item for item in document["scatter_contracts"] if item["program_key"] == key)
                pose = next(item for item in row["uniforms"] if item["name"] == name)
                self.assertEqual(pose["cpp_type"], "glsl::DVec3")
                if name == "rotation":
                    pose["cpp_type"] = "double"
                else:
                    row["uniforms"].remove(pose)
                with self.assertRaisesRegex(generator.CompatibilityError, "scatter pose"):
                    generator.validate_document(document)


class BackendCompatibilityTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls) -> None:
        if not CPU_ENV or not SHADER_ENV:
            raise unittest.SkipTest("NOISEMAKER_CPU_ROOT and NOISEMAKER_SHADER_GIT are required")
        if not CPU_ROOT.is_dir() or not SHADER_GIT.is_dir():
            raise RuntimeError("authority paths must name existing directories")
        cls.document = generator.generate(cpu_root=CPU_ROOT, shader_git=SHADER_GIT)
        typed = json.loads((ROOT / "src/typed_generated/typed_manifest.json").read_text(encoding="utf-8"))
        typed_rows = {item["program_key"]: item for item in typed["programs"]}
        rows = {row["program_key"]: row for row in cls.document["canonical_programs"]}
        rows[cls.document["scatter"]["program_key"]] = cls.document["scatter"]
        cls.factory_evidence = generator._factory_evidence(ROOT, typed_rows, rows)
        cls.authority_effects = {item["id"]: item
                                 for item in generator._node_effect_records(CPU_ROOT)}

    def test_authority_and_backend_census_are_authenticated(self) -> None:
        document = self.document
        whole_pass = [row for row in document["canonical_programs"]
                      if row["factory"]["route"]["kind"] == "whole_pass"]
        self.assertEqual([mesh_render_contract.KEY], [row["program_key"] for row in whole_pass])
        self.assertEqual(mesh_render_contract.compatibility_row(ROOT), whole_pass[0])
        self.assertEqual(corpus_census.typed_count() + len(whole_pass) + 2,
                         document["counts"]["fragment_rows"])
        self.assertEqual(corpus_census.typed_count() + len(whole_pass),
                         document["counts"]["unique_fragment_keys"])
        self.assertNotIn("semantic", whole_pass[0])
        self.assertNotIn("typed_manifest_output", whole_pass[0]["factory"])
        self.assertEqual(sorted(document["reference_key_closure"]),
                         [item["program_key"] for item in corpus_census.pending()["authority"]["programs"]])
        self.assertEqual(
            ["filter/invert:inv", "synth/solid:solid"],
            document["counts"]["duplicate_fragment_keys"],
        )
        self.assertEqual("filter/wormhole:deposit", document["scatter"]["program_key"])
        self.assertEqual(CORPUS_REVISION, document["authority"]["upstream_revision"])
        self.assertEqual("2251abad49817e87828abedb424f6106333b1acc", document["authority"]["upstream_tree"])
        self.assertEqual("ce3059a0b7ae3508e93a5a557878a3f5b6132435bc12206a3b6861a12aececea", document["authority"]["source_lock_sha256"])
        self.assertEqual(corpus_census.vendored_count(), document["counts"]["raw_exact"])
        self.assertEqual(0, document["counts"]["semantic_exact"])
        self.assertEqual([], document["counts"]["incompatible_keys"])
        bit = next(row for row in document["canonical_programs"]
                   if row["program_key"] == "classicNoisedeck/bitEffects:bitEffects")
        self.assertEqual("noisemaker::effects::bind_bit_effects", bit["factory"]["canonical"])
        self.assertEqual("custom_adapter", bit["factory"]["route"]["kind"])

    def test_multi_pass_programs_admit_through_their_first_binding(self) -> None:
        # A program bound by several authority passes is admitted once: the
        # canonical row carries the first binding's identity/ABI (the same
        # first-pass identity src/effects/registry.cpp records), and every
        # binding appears in reference_passes with the same compatible status.
        for key, effect_id, program in (
            ("points/physarum:passthrough", "points/physarum", "passthrough"),
            ("render/loopEnd:copy", "render/loopEnd", "copy"),
            ("filter/temporalAberration:delayShift", "filter/temporalAberration", "delayShift"),
        ):
            with self.subTest(program_key=key):
                row = next(row for row in self.document["canonical_programs"]
                           if row["program_key"] == key)
                self.assertEqual("compatible", row["status"])
                self.assertEqual([], row["reasons"])
                reference = [item for item in self.document["reference_passes"]
                             if item["program_key"] == key]
                self.assertGreaterEqual(len(reference), 2)
                self.assertEqual([(item["pass_index"], item["pass_name"]) for item in reference],
                                 [(item["pass_index"], item["pass_name"])
                                  for item in next(entry["pass_bindings"] for entry in
                                                   generator.check_corpus._validate_manifest(
                                                       generator.check_corpus._load_json(
                                                           generator.check_corpus._corpus_root(ROOT) / "manifest.json",
                                                           "manifest"))
                                                   if entry["program_key"] == key)])
                self.assertEqual(reference[0]["pass_name"], row["authority_pass"]["name"])
                for item in reference:
                    self.assertEqual("compatible", item["status"])
                    self.assertEqual([], item["reasons"])

    def test_multi_pass_rows_record_every_binding_output_route(self) -> None:
        # One compiled program renders from every pass that binds it, and each
        # pass routes the program's outputs into its own resources (physarum's
        # passthrough program lands in the pheromone state from its copy pass
        # and in the effect output from its passthrough pass). The canonical
        # row keeps the first binding's ABI; binding_outputs records every
        # binding's own output routes and output extent so a dispatch through
        # any binding authenticates against the document. Single-binding rows
        # carry no binding_outputs: their one binding already owns the row.
        # Input routes are per-binding too: the same program reads different
        # resources from different passes (physarum's passthrough program reads
        # the pheromone state from its copy pass and the user input from its
        # passthrough pass).
        for key, effect_id, expected in (
            ("points/physarum:passthrough", "points/physarum",
             [("copy", "global_physarum_pheromone"), ("passthrough", "outputTex")]),
            ("render/loopEnd:copy", "render/loopEnd",
             [("feedback", "global_accum"), ("output", "outputTex")]),
            ("filter/temporalAberration:delayShift", "filter/temporalAberration",
             [(f"shift{power}", f"_h{power}") for power in range(8, 0, -1)]),
        ):
            with self.subTest(program_key=key):
                row = next(row for row in self.document["canonical_programs"]
                           if row["program_key"] == key)
                effect = self.authority_effects[effect_id]
                bindings = row["binding_outputs"]
                self.assertEqual([item["pass_name"] for item in bindings],
                                 [name for name, _ in expected])
                self.assertEqual([item["pass_index"] for item in bindings],
                                 [index for index, pass_item in enumerate(effect["passes"])
                                  if pass_item["program"] == row["program"]])
                for item, (_, route) in zip(bindings, expected):
                    self.assertEqual([output["logical_route"] for output in item["outputs"]],
                                     [route])
                    self.assertEqual([output["physical_name"] for output in item["outputs"]],
                                     [output["physical_name"] for output in row["outputs"]])
                    pass_item = next(pass_item for pass_item in effect["passes"]
                                     if pass_item["name"] == item["pass_name"])
                    self.assertEqual(item["extent"],
                                     generator._extent(effect, pass_item, route))
                    # Samplers: program facts stay, the resource follows the
                    # pass's inputs mapping.
                    self.assertEqual(len(item["samplers"]), len(row["samplers"]))
                    for row_sampler, binding_sampler in zip(row["samplers"], item["samplers"]):
                        self.assertEqual(binding_sampler["name"], row_sampler["name"])
                        self.assertEqual(binding_sampler["type"], row_sampler["type"])
                        self.assertEqual(binding_sampler["cpp_type"], row_sampler["cpp_type"])
                        self.assertEqual(binding_sampler["resource"],
                                         pass_item["inputs"][row_sampler["name"]])
        row = next(row for row in self.document["canonical_programs"]
                   if row["program_key"] == "synth/solid:solid")
        self.assertNotIn("binding_outputs", row)

    def test_output_extent_uses_authority_default_for_absent_and_explicit_formats(self) -> None:
        effect = {"textures": {"_blurTemp": {"width": "input", "height": "input", "format": "rgba8unorm"}}}
        current_pass = {"viewport": {"width": "screen", "height": "screen"}}
        self.assertEqual("rgba8unorm", generator._extent(effect, current_pass, "_blurTemp")["format"])
        self.assertEqual("rgba16f", generator._extent(effect, current_pass, "outputTex")["format"])

        declared_without_format = {"textures": {"outputTex": {"width": "screen", "height": "screen"}}}
        self.assertEqual("rgba16f", generator._extent(declared_without_format, {}, "outputTex")["format"])
        declared_explicit = {"textures": {"outputTex": {"width": "screen", "height": "screen", "format": "rgba8unorm"}}}
        self.assertEqual("rgba8unorm", generator._extent(declared_explicit, {}, "outputTex")["format"])

    def test_viewport_overrides_each_extent_axis_before_texture_fallback(self) -> None:
        effect = {"textures": {"outputTex": {"width": {"param": "volumeSize"},
                                               "height": {"param": "volumeSize", "power": 2},
                                               "format": "rgba8unorm"}}}
        viewport = {"width": {"param": "volumeSize", "default": 32}}
        current_pass = {"viewport": viewport}
        self.assertEqual({"width": viewport["width"], "height": effect["textures"]["outputTex"]["height"],
                          "format": "rgba8unorm"}, generator._extent(effect, current_pass, "outputTex"))
        self.assertEqual({"width": "screen", "height": "screen", "format": "rgba16f"},
                         generator._extent({}, {}, "outputTex"))
        self.assertEqual(viewport, generator._authority_pass(current_pass)["viewport"])
        self.assertNotIn("viewport", generator._authority_pass({}))

    def test_scatter_extent_comes_from_authenticated_effect_texture(self) -> None:
        entry = {"program_key": "filter/wormhole:deposit", "effect_id": "filter/wormhole",
                 "program": "deposit", "source": "sources/filter/wormhole/deposit.glsl"}
        effect = {"textures": {"wormhole_accum": {"width": "100%", "height": "100%", "format": "rgba16f"}},
                  "passes": [{"program": "deposit", "outputs": {"fragColor": "wormhole_accum"}}]}
        row = generator._scatter_source_entry(entry, effect, b"old", b"new")
        self.assertEqual({"width": "100%", "height": "100%", "format": "rgba16f"}, row["output_abi"]["extent"])
        forged_effect = {"textures": {"wormhole_accum": {"width": "screen", "height": "screen", "format": "rgba8unorm"}},
                         "passes": [{"program": "deposit", "outputs": {"fragColor": "wormhole_accum"}}]}
        forged = generator._scatter_source_entry(entry, forged_effect, b"old", b"new")
        self.assertEqual({"width": "screen", "height": "screen", "format": "rgba8unorm"}, forged["output_abi"]["extent"])

    def test_scatter_extent_mutants_fail_closed(self) -> None:
        for mutate in (
            lambda document: document["scatter"]["output_abi"]["extent"].update(width="screen"),
            lambda document: document["scatter"]["output_abi"]["extent"].update(height="screen"),
            lambda document: document["scatter"]["output_abi"]["extent"].update(format="rgba8unorm"),
        ):
            self._assert_fails_closed(mutate)

    def test_manifest_is_deterministic_and_checkable(self) -> None:
        first = generator.generate(cpu_root=CPU_ROOT, shader_git=SHADER_GIT)
        second = generator.generate(cpu_root=CPU_ROOT, shader_git=SHADER_GIT)
        first_bytes = generator._encoded(first)
        second_bytes = generator._encoded(second)
        self.assertEqual(first_bytes, second_bytes)
        self.assertEqual(first_bytes, MANIFEST.read_bytes())
        generator.check(cpu_root=CPU_ROOT, shader_git=SHADER_GIT, repository=ROOT)
        first = hashlib.sha256(first_bytes).hexdigest()
        second = hashlib.sha256(MANIFEST.read_bytes()).hexdigest()
        self.assertEqual(first, second)

    def test_cli_requires_both_authority_paths(self) -> None:
        result = subprocess.run(
            ["python3", "-B", "tools/dsl/generate_backend_compatibility.py", "--check"],
            cwd=ROOT, env={**os.environ, "PYTHONDONTWRITEBYTECODE": "1"},
            text=True, capture_output=True,
        )
        self.assertNotEqual(0, result.returncode)
        self.assertIn("--cpu-root", result.stderr)
        self.assertIn("--shader-git", result.stderr)

    def _assert_fails_closed(self, mutate) -> None:
        forged = copy.deepcopy(self.document)
        mutate(forged)
        with self.assertRaises(generator.CompatibilityError):
            generator.validate_document(
                forged,
                expected_source_hashes={
                    row["program_key"]: row["new_raw_sha256"]
                    for row in self.document["canonical_programs"]
                } | {self.document["scatter"]["program_key"]: self.document["scatter"]["new_raw_sha256"]},
                factory_evidence=self.factory_evidence,
                expected_scatter_extent=self.document["scatter"]["output_abi"]["extent"],
            )

    def test_forged_duplicate_program_fails_closed(self) -> None:
        self._assert_fails_closed(
            lambda document: document["canonical_programs"].append(
                copy.deepcopy(document["canonical_programs"][0])))

    def test_missing_scatter_registration_fails_closed(self) -> None:
        self._assert_fails_closed(lambda document: document["scatter"].update(status="missing"))

    def test_particle_family_scatter_contracts_are_registered(self) -> None:
        contracts = {item["program_key"]: item for item in self.document["scatter_contracts"]}
        self.assertEqual(
            {"points/physarum:deposit", "points/dla:depositGrid",
             "points/lenia:deposit", "filter3d/flow3d:deposit",
             "render/pointsRender:deposit", "render/pointsBillboardRender:deposit"},
            set(contracts))
        for key, item in contracts.items():
            self.assertEqual("registered", item["status"])
            self.assertEqual("noisemaker::scatter::resolve_scatter_adapter", item["registry"])
            self.assertEqual("in_place_accumulate", item["destination_mutation"])
            self.assertEqual("billboards" if key == "render/pointsBillboardRender:deposit" else "points",
                             item["draw_mode"])
            self.assertEqual(item["output_route"], item["output_abi"]["logical_routes"][0])
        self.assertEqual(
            "noisemaker::scatter::physarum::adapter",
            contracts["points/physarum:deposit"]["adapter"])
        self.assertEqual(["xyzTex", "rgbaTex"],
                         contracts["points/physarum:deposit"]["samplers"])
        self.assertEqual([{"name": "depositAmount", "cpp_type": "double",
                           "source": "effect_parameter"}],
                         contracts["points/lenia:deposit"]["uniforms"])
        self.assertEqual("pass", contracts["filter3d/flow3d:deposit"]["count"])

    def test_particle_family_scatter_contract_mutants_fail_closed(self) -> None:
        for mutate in (
            lambda document: document["scatter_contracts"][0].update(status="compatible"),
            lambda document: document["scatter_contracts"][0].update(
                adapter="noisemaker::scatter::forged::adapter"),
            lambda document: document["scatter_contracts"].pop(),
        ):
            self._assert_fails_closed(mutate)

    def test_particle_family_scatter_authentication_fails_closed(self) -> None:
        import json as _json
        from tools.glslcpp import check_corpus
        metadata = _json.loads((ROOT / "tools/glslcpp/corpus" /
                                check_corpus.REVISION / "metadata.json").read_text())
        effect = metadata["effects"]["points/physarum"]
        raw = (ROOT / "tools/glslcpp/corpus" / check_corpus.REVISION /
               "sources/points/physarum/deposit.frag").read_bytes()
        generator.authenticate_scatter_contract("points/physarum:deposit", raw, effect)
        with self.assertRaises(ValueError):
            generator.authenticate_scatter_contract("filter/wormhole:deposit", raw, effect)
        deposit_index = next(index for index, item in enumerate(effect["passes"])
                             if item["program"] == "deposit")
        forged_pass = copy.deepcopy(effect)
        forged_pass["passes"][deposit_index]["outputs"] = {"fragColor": "global_forged"}
        with self.assertRaises(ValueError):
            generator.authenticate_scatter_contract("points/physarum:deposit", raw, forged_pass)
        forged_mode = copy.deepcopy(effect)
        forged_mode["passes"][deposit_index]["drawMode"] = "triangles"
        with self.assertRaises(ValueError):
            generator.authenticate_scatter_contract("points/physarum:deposit", raw, forged_mode)
        with self.assertRaises(ValueError):
            generator.authenticate_scatter_contract(
                "points/physarum:deposit", raw + b"\n", effect)

    def test_unclassified_binding_fails_closed(self) -> None:
        def remove_source(document):
            document["canonical_programs"][0]["uniforms"][0]["source"] = None
        self._assert_fails_closed(remove_source)

    def test_output_mismatch_fails_closed(self) -> None:
        def change_cardinality(document):
            document["canonical_programs"][0]["output_abi"]["cardinality"] += 1
        self._assert_fails_closed(change_cardinality)

    def test_source_drift_fails_closed(self) -> None:
        self._assert_fails_closed(
            lambda document: document["canonical_programs"][0].update(new_raw_sha256="0" * 64))

    def test_draw_mode_and_dimensionality_fail_closed(self) -> None:
        self._assert_fails_closed(lambda document: document["canonical_programs"][0].update(draw_mode="points"))
        self._assert_fails_closed(lambda document: document["canonical_programs"][0].update(dimensionality="volume"))

    def test_mesh_whole_pass_source_route_and_abi_forgery_fail_closed(self) -> None:
        for change in (
            lambda row: row["factory"]["route"].update(kind="typed_emitter"),
            lambda row: row["whole_pass_contract"].update(cpu_adapter_sha256="0" * 64),
            lambda row: row["whole_pass_contract"].update(vertex_sha256="0" * 64),
            lambda row: row["whole_pass_contract"].update(definition_sha256="0" * 64),
            lambda row: row["uniforms"].reverse(),
            lambda row: row["samplers"][0].update(resource="forged"),
            lambda row: row["output_abi"]["extent"].update(format="rgba32f"),
        ):
            def mutate(document, change=change):
                row = next(row for row in document["canonical_programs"]
                           if row["program_key"] == mesh_render_contract.KEY)
                change(row)
            self._assert_fails_closed(mutate)

    def test_unknown_status_reason_and_reference_key_fail_closed(self) -> None:
        self._assert_fails_closed(lambda document: document["canonical_programs"][0].update(status="maybe"))
        self._assert_fails_closed(lambda document: document["reference_passes"][0]["reasons"].append("not-structured"))
        self._assert_fails_closed(lambda document: document["reference_passes"][0].update(program_key="forged:key"))

    def test_output_names_routes_and_scatter_hash_fail_closed(self) -> None:
        self._assert_fails_closed(lambda document: document["canonical_programs"][0]["outputs"][0].update(physical_name="forged"))
        self._assert_fails_closed(lambda document: document["canonical_programs"][0]["outputs"][0].update(logical_route="forged"))
        self._assert_fails_closed(lambda document: document["scatter"].update(new_raw_sha256="forged"))

    def test_legacy_factory_evidence_is_independently_authenticated(self) -> None:
        for field in ("path", "source_sha256", "source_program_sha256", "body_sha256",
                      "binding_abi_sha256", "output_abi_sha256"):
            def forge(document, field=field):
                duplicate = next(row for row in document["fragments"]
                                 if row.get("row_kind") == "legacy_duplicate")
                duplicate["factory"]["legacy"][field] = "forged" if field in {"path", "source_program_sha256"} else "0" * 64
            self._assert_fails_closed(forge)

    def test_duplicate_rows_must_equal_canonical_projection(self) -> None:
        mutations = (
            lambda row: row.update(source="sources/forged.glsl"),
            lambda row: row.update(status="compatible" if row["status"] == "incompatible" else "incompatible"),
            lambda row: row["outputs"][0].update(cpp_type="forged"),
            lambda row: row["outputs"][0].update(logical_route="forged"),
            lambda row: row["uniforms"][0].update(cpp_type="forged"),
            lambda row: row["factory"]["route"].update(factory="forged::factory"),
            lambda row: row["factory"].update(legacy_public="forged::legacy"),
        )
        for mutate in mutations:
            def forge(document, mutate=mutate):
                duplicate = next(row for row in document["fragments"]
                                 if row.get("row_kind") == "legacy_duplicate")
                mutate(duplicate)
            self._assert_fails_closed(forge)

    def test_legacy_output_abi_is_scoped_to_bound_callback(self) -> None:
        body = (
            'BoundKernel bind_fixture(const glsl::Bindings& bindings) {\n'
            '  const auto state = bindings.get_or<std::int32_t>("mode", 0);\n'
            '  return BoundKernel(state, &pixel);\n'
            '}')
        text = (
            'void helper(const glsl::PixelContext&, glsl::Vec4& helper_output) {}\n'
            'void pixel(const glsl::PixelContext&, float& wrong_output) {}\n')
        with self.assertRaises(generator.CompatibilityError):
            generator._legacy_factory_abi(text, body, "fixture:key")

    def test_reordered_legacy_bindings_fail_generation(self) -> None:
        source_path = ROOT / "src/generated/synth_solid.cpp"
        source = source_path.read_text(encoding="utf-8")
        source = source.replace(
            'bindings.get_or<float>("alpha", 0.0f), bindings.get_or<glsl::Vec3>("color", glsl::Vec3(0.0f))',
            'bindings.get_or<glsl::Vec3>("color", glsl::Vec3(0.0f)), bindings.get_or<float>("alpha", 0.0f)')
        row = next(item for item in self.document["canonical_programs"]
                   if item["program_key"] == "synth/solid:solid")
        with tempfile.TemporaryDirectory(prefix="noisemaker-legacy-order-") as directory:
            generated = pathlib.Path(directory) / "src/generated"
            generated.mkdir(parents=True)
            (generated / source_path.name).write_text(source, encoding="utf-8")
            with self.assertRaises(generator.CompatibilityError):
                generator._legacy_factories(pathlib.Path(directory), {row["program_key"]: row})

    def test_selected_custom_factory_evidence_is_independently_authenticated(self) -> None:
        for mutate in (
            lambda route: route.update(factory="forged::factory"),
            lambda route: route.update(emitted_factory="forged::emitter"),
            lambda route: route.update(source="src/forged.cpp"),
            lambda route: route.update(source_sha256="0" * 64),
            lambda route: route["binding_abi"]["uniforms"][0].update(cpp_type="forged"),
            lambda route: route["output_abi"].update(cpp_type="forged"),
        ):
            def forge(document, mutate=mutate):
                row = next(item for item in document["canonical_programs"]
                           if item["program_key"] == "classicNoisedeck/bitEffects:bitEffects")
                mutate(row["factory"]["route"])
            self._assert_fails_closed(forge)

    def test_typed_manifest_requires_complete_authenticated_rows(self) -> None:
        corpus_root = generator.check_corpus._corpus_root(ROOT)
        entries = generator.check_corpus._validate_manifest(
            generator.check_corpus._load_json(corpus_root / "manifest.json", "manifest"))
        corpus_keys = {item["program_key"] for item in entries}
        typed_path = ROOT / "src/typed_generated/typed_manifest.json"
        typed = json.loads(typed_path.read_text(encoding="utf-8"))
        typed["programs"].pop()
        with self.assertRaises(generator.CompatibilityError):
            generator._typed_manifest(ROOT, typed, corpus_keys)
        typed = json.loads(typed_path.read_text(encoding="utf-8"))
        typed["programs"].append(copy.deepcopy(typed["programs"][0]))
        with self.assertRaises(generator.CompatibilityError):
            generator._typed_manifest(ROOT, typed, corpus_keys)

    def test_shader_repository_is_not_mutated(self) -> None:
        before = subprocess.run(["git", "-C", str(SHADER_GIT), "status", "--porcelain"],
                                check=True, text=True, capture_output=True).stdout
        generator.generate(cpu_root=CPU_ROOT, shader_git=SHADER_GIT)
        after = subprocess.run(["git", "-C", str(SHADER_GIT), "status", "--porcelain"],
                               check=True, text=True, capture_output=True).stdout
        self.assertEqual(before, after)


if __name__ == "__main__":
    unittest.main()
