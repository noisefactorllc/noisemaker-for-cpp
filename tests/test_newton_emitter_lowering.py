from __future__ import annotations

import dataclasses
import pathlib
import shutil
import subprocess
import tempfile
import unittest

from tools.glslcpp.check_corpus import REVISION as CORPUS_REVISION
from tools.glslcpp import generate_typed_slice
from tools.glslcpp import emit_typed_cpp
from tools.glslcpp.frontend import parse_program
from tools.glslcpp.frontend.semantic import analyze_program
from tests.gate import full_run_only


ROOT = pathlib.Path(__file__).resolve().parents[1]
KEY = "synth/newton:newton"
STRUCT_PROFILE = "struct-declaration-newton-v1"
OUT_PROFILE = "out-inout-admission-newton-v1"
SOURCE = ROOT / f"tools/glslcpp/corpus/{CORPUS_REVISION}/sources/synth/newton/newton.glsl"
SOURCE_HASH = "603090e299ccb08fd4db4bf54a2aa6668ed81be971a84a8b679c7f560e5c27ac"


def _program():
    source = SOURCE.read_text(encoding="utf-8")
    defaults = generate_typed_slice._defaults(ROOT, KEY)
    return analyze_program(parse_program(source, KEY, defaults), KEY)


class NewtonEmitterLoweringTests(unittest.TestCase):
    @full_run_only
    def test_poi_offsets_materialize_before_center_addition(self):
        # CPU 1627e68050f498a4a5ecdaa03f5e18291f0eaf25, canonicalFactory272:
        # each vec2(centerHi/LoX, centerHi/LoY) is a Float32Array before
        # vec2.add. Keeping those constructor lanes as doubles changes the
        # Newton starting coordinates and sampled v18's converged output.
        rendered = emit_typed_cpp.render_typed_cpp(
            _program(), KEY, SOURCE_HASH,
            struct_declaration_profile=STRUCT_PROFILE,
            out_inout_admission_profile=OUT_PROFILE)
        assignments = [line for line in rendered.splitlines()
                       if ("cHi =" in line or "cLo =" in line)
                       and "p.center" in line]
        self.assertEqual(2, len(assignments))
        unit = '''#include "noisemaker/glsl_types.hpp"
#include <bit>
#include <cstdint>
#include <iostream>
namespace glsl = noisemaker::glsl;
void check(glsl::Vec4 center, double hiX, double hiY, double loX, double loY) {
  struct { glsl::Vec4 center; } p{center};
  struct { double centerHiX, centerHiY, centerLoX, centerLoY; }
    state{hiX, hiY, loX, loY};
  glsl::Vec2 cHi, cLo;
''' + "\n".join(assignments) + '''
  for (float value : {cHi[0], cHi[1], cLo[0], cLo[1]})
    std::cout << std::bit_cast<std::uint32_t>(value) << '\\n';
}
int main() {
  check(glsl::Vec4(.25, .4330126941204071, 0, 7.771800092370995e-9),
        .19223566379292834, 2.8639730287992027, 0, 0);
  check(glsl::Vec4(.6545084714889526, .4755282700061798,
                  2.5699000261170113e-8, -1.1859000004221798e-8),
        .19223566379292834, 2.8639730287992027,
        2.106263670065723e-8, -7.45231276985509e-8);
}
'''
        compiler = shutil.which("c++") or shutil.which("clang++")
        self.assertIsNotNone(compiler, "a C++ compiler is required")
        with tempfile.TemporaryDirectory(prefix="newton-center-") as raw:
            source = pathlib.Path(raw) / "center.cpp"
            binary = pathlib.Path(raw) / "center"
            source.write_text(unit, encoding="utf-8")
            built = subprocess.run(
                [compiler, "-std=c++20", "-Wall", "-Wextra", "-Werror",
                 "-ffp-contract=off", "-I", str(ROOT / "include"),
                 str(source), str(ROOT / "src/numeric.cpp"), "-o", str(binary)],
                capture_output=True, text=True, check=False, timeout=60)
            self.assertEqual(0, built.returncode, built.stderr)
            result = subprocess.run([str(binary)], capture_output=True,
                                    text=True, check=False, timeout=10)
            self.assertEqual(0, result.returncode, result.stderr)
        self.assertEqual(
            [1055026358, 1079181777, 0, 839222461,
             1062782009, 1079360100, 860411638, 3015278868],
            [int(value) for value in result.stdout.splitlines()])

    def test_emits_authenticated_struct_array_out_and_log_lanes(self):
        rendered = emit_typed_cpp.render_typed_cpp(
            _program(), KEY, SOURCE_HASH,
            struct_declaration_profile=STRUCT_PROFILE,
            out_inout_admission_profile=OUT_PROFILE)
        self.assertIn("struct POIData final", rendered)
        self.assertIn("glsl::Vec4 center;", rendered)
        self.assertIn("double deg;", rendered)
        self.assertIn("double maxZoom;", rendered)
        self.assertEqual(7, rendered.count("return POIData{"))
        self.assertIn("std::array<glsl::Vec2, 8> roots{};", rendered)
        self.assertIn("glsl::Vec2& rr", rendered)
        self.assertIn("glsl::Vec2& ri", rendered)
        self.assertEqual(0, rendered.count("std::log("))
        self.assertEqual(0, rendered.count("std::log2("))
        # glsl::log()/glsl::log2() route through noisemaker::fdlibm, never
        # std::log/std::log2 -- see emit_typed_cpp.py's log-call emission
        # comment and tests/test_no_raw_transcendentals.py.
        self.assertEqual(2, rendered.count("glsl::log("))
        self.assertEqual(1, rendered.count("glsl::log2("))
        self.assertIn("7.771800092370995e-09", rendered)

    def test_struct_and_root_mutations_fail_closed(self):
        program = _program()
        struct = program.structs[0]
        forged_struct = dataclasses.replace(struct, name="ForeignPOIData")
        forged = dataclasses.replace(program, structs=(forged_struct,))
        with self.assertRaises(emit_typed_cpp.TypedEmissionError):
            emit_typed_cpp.render_typed_cpp(
                forged, KEY, SOURCE_HASH,
                struct_declaration_profile=STRUCT_PROFILE,
                out_inout_admission_profile=OUT_PROFILE)


if __name__ == "__main__":
    unittest.main()
