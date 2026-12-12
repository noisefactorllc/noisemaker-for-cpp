"""Exact Landscape volume-atlas and typed lowering regression tests."""

import dataclasses
import hashlib
import json
from pathlib import Path
import unittest

from tools.glslcpp.check_corpus import REVISION as CORPUS_REVISION
from tools.glslcpp import corpus_ratchet
from tools.glslcpp.frontend import parse_program
from tools.glslcpp.frontend.dynamic_define_hoist import HoistError, transform_source
from tools.glslcpp.frontend.landscape_volume_profile import (
    KEY, RAW_SHA256, authenticate, axis_indexes, borrowed_samplers,
    DEPTH_KEYS, DEPTH_RAW_SHA256, view_matrix, view_call, relational_nodes)
from tools.glslcpp.frontend.runtime_loop_bound_profile import apply_runtime_loop_bound
from tools.glslcpp.frontend.semantic import analyze_program
from tools.glslcpp.frontend.struct_frontier_profile import (
    LANDSCAPE_PROFILE, authenticate_struct_frontier)


CORPUS = (Path(__file__).resolve().parents[1]
          / f"tools/glslcpp/corpus/{CORPUS_REVISION}")


def source_and_effect():
    pending = json.loads((CORPUS / "pending.json").read_text())
    row = next((item for item in pending["pending"] if item["program_key"] == KEY), None)
    if row is not None:
        effect = pending["effects"]["render/renderLandscape3d"]
    else:
        manifest = json.loads((CORPUS / "manifest.json").read_text())
        row = next(item for item in manifest["programs"] if item["program_key"] == KEY)
        effect = json.loads((CORPUS / "metadata.json").read_text())["effects"]["render/renderLandscape3d"]
    return (CORPUS / row["source"]).read_bytes(), effect


def typed_program(raw):
    parsed = parse_program(transform_source(raw.decode(), KEY), KEY,
                           {"FILTERING": "int", "VIEW_MODE": "int"})
    parsed["raw_source"] = raw.decode()
    typed = analyze_program(parsed, KEY)
    return apply_runtime_loop_bound(typed, RAW_SHA256, "runtime-loop-bound-v1")


class LandscapeVolumeProfileTests(unittest.TestCase):
    def test_exact_landscape_probe_and_proof_census(self):
        raw, effect = source_and_effect()
        self.assertEqual(hashlib.sha256(raw).hexdigest(), RAW_SHA256)
        typed = typed_program(raw)
        contract = authenticate(typed, RAW_SHA256)
        self.assertEqual((contract.seed.maximum, contract.uniform_maximum), (256, 256))
        self.assertEqual((typed.counted_loop_proof.loop_count,
                          typed.counted_loop_proof.unproved_loop_count,
                          typed.counted_loop_proof.entrypoint_charge), (5, 0, 9990))
        structs = authenticate_struct_frontier(typed, RAW_SHA256, LANDSCAPE_PROFILE)
        self.assertEqual((len(structs.structs), len(structs.locals),
                          len(structs.members), len(structs.constructors)), (2, 3, 7, 5))
        relations = relational_nodes(typed, RAW_SHA256)
        self.assertEqual((len(relations.reductions), len(relations.relationals),
                          len(relations.declarations), len(relations.swizzles)), (4, 5, 1, 8))
        self.assertEqual((len(axis_indexes(typed, RAW_SHA256)),
                          len(borrowed_samplers(typed, RAW_SHA256).parameters),
                          len(borrowed_samplers(typed, RAW_SHA256).uses)), (37, 3, 10))
        matrix = view_matrix(typed, RAW_SHA256)
        self.assertIsNone(matrix.product)
        self.assertEqual(len(matrix.objects), 11)
        self.assertEqual(view_call(typed, RAW_SHA256).callee, "renderView")
        self.assertEqual(typed.source.count("vec3 viewRay;"), 1)
        self.assertEqual(typed.source.count("vec3 worldOrigin;"), 1)
        self.assertEqual(typed.raw_source, raw.decode())
        self.assertIsNone(corpus_ratchet.probe_program(KEY, raw, effect))

    def test_billboard_view_product_requires_the_authentic_matrix_and_tree(self):
        raw = (CORPUS / "sources/render/pointsBillboardRender/depthKeys.glsl").read_text()
        parsed = parse_program(transform_source(raw, DEPTH_KEYS), DEPTH_KEYS, {"VIEW_MODE": "int"})
        parsed["raw_source"] = raw
        typed = analyze_program(parsed, DEPTH_KEYS)
        matrix = view_matrix(typed, DEPTH_RAW_SHA256)
        self.assertIs(matrix.product.children[0], matrix.objects[-1])
        self.assertEqual(matrix.product.operator, "*")
        self.assertEqual(matrix.product.children[1].type.display(), "vec4")
        for candidate, source_hash in (
            (typed, RAW_SHA256),
            (dataclasses.replace(typed, raw_source=raw + "\n"), DEPTH_RAW_SHA256),
            (dataclasses.replace(typed, declarations=typed.declarations[:-1]), DEPTH_RAW_SHA256),
            (dataclasses.replace(typed, functions=()), DEPTH_RAW_SHA256),
        ):
            with self.subTest(source_hash=source_hash), self.assertRaises(ValueError):
                view_matrix(candidate, source_hash)

    def test_source_tree_variant_and_metadata_mutations_fail_closed(self):
        raw, effect = source_and_effect()
        typed = typed_program(raw)
        for candidate, source_hash in (
            (typed, "0" * 64),
            (dataclasses.replace(typed, key="foreign:landscape"), RAW_SHA256),
            (dataclasses.replace(typed, functions=()), RAW_SHA256),
            (dataclasses.replace(typed, raw_source=typed.raw_source + "\n"), RAW_SHA256),
        ):
            with self.subTest(candidate=candidate.key, source_hash=source_hash):
                with self.assertRaises(ValueError):
                    authenticate(candidate, source_hash)
        altered = json.loads(json.dumps(effect))
        altered["params"]["volumeSize"]["default"] = 512
        result = corpus_ratchet.probe_program(KEY, raw, altered)
        self.assertIsNotNone(result)
        self.assertEqual(result["stage"], "corpus.parameter_uniform")
        mutated = raw.replace(b"volumeSize * 4", b"volumeSize * 5")
        self.assertNotEqual(mutated, raw)
        with self.assertRaises(HoistError):
            transform_source(mutated.decode(), KEY)
        changed = dataclasses.replace(typed, raw_source=mutated.decode())
        with self.assertRaises(ValueError):
            authenticate(changed, hashlib.sha256(mutated).hexdigest())


if __name__ == "__main__":
    unittest.main()
