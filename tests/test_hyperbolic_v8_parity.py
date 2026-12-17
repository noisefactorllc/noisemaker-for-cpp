"""Bit-exact parity for the hyperbolic GLSL builtins against V8's Math.*.

``tiles/vesperCuts`` calls ``sinh``, ``cosh`` and ``asinh`` on signed values.
The CPU oracle evaluates those JavaScript lanes with ``Math.sinh``,
``Math.cosh`` and ``Math.asinh`` and narrows the result to float32, so the
port must return the same 32 bits for the same argument. This test compiles
the runtime header directly and compares every lane with node.
"""

from __future__ import annotations

import shutil
import subprocess
import tempfile
import unittest
from pathlib import Path

from tests.gate import full_run_only

ROOT = Path(__file__).resolve().parents[1]

HARNESS = """
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cstdint>
#include "noisemaker/glsl_runtime.hpp"
static void emit(const char* name, float v) {
  std::uint32_t bits; std::memcpy(&bits, &v, 4);
  std::printf("%s %08x\\n", name, bits);
}
int main(int argc, char** argv) {
  for (int i = 1; i < argc; ++i) {
    double x = std::strtod(argv[i], nullptr);
    emit("sinh", noisemaker::glsl::sinh(x));
    emit("cosh", noisemaker::glsl::cosh(x));
    emit("asinh", noisemaker::glsl::asinh(x));
  }
  return 0;
}
"""

REFERENCE = """
const fs = require("node:fs");
const buf = new DataView(new ArrayBuffer(4));
const bits = (v) => {
  buf.setFloat32(0, Math.fround(v));
  return buf.getUint32(0).toString(16).padStart(8, "0");
};
for (const a of JSON.parse(fs.readFileSync(process.argv[1], "utf8"))) {
  const x = Number(a);
  console.log("sinh", bits(Math.sinh(x)));
  console.log("cosh", bits(Math.cosh(x)));
  console.log("asinh", bits(Math.asinh(x)));
}
"""


def _arguments() -> list[str]:
    """Signed lanes on both sides of every branch point of the fdlibm routines."""
    values: list[float] = [0.0, -0.0, 0.25, -0.25, 1.0, -1.0]
    for exponent in (-60, -56, -54, -30, -28, -27, -10, -2, 0, 1, 2, 21, 22, 27, 28, 29, 40):
        scale = 2.0 ** exponent
        values.extend([scale, -scale, 1.5 * scale, -1.5 * scale])
    values.extend([0.5, -0.5, 3.0, -3.0, 22.5, -22.5, 700.0, -700.0])
    return [repr(value) for value in values]


class HyperbolicParityTests(unittest.TestCase):
    @full_run_only
    def test_bits_match_v8_math(self):
        if shutil.which("g++") is None or shutil.which("node") is None:
            self.skipTest("g++ and node are required")
        arguments = _arguments()
        with tempfile.TemporaryDirectory() as temporary:
            workspace = Path(temporary)
            source = workspace / "hyperbolic_probe.cpp"
            source.write_text(HARNESS, encoding="utf-8")
            binary = workspace / "hyperbolic_probe"
            subprocess.run(
                ["g++", "-std=c++20", "-O1", "-I", str(ROOT / "include"),
                 str(source), str(ROOT / "src/fdlibm.cpp"),
                 str(ROOT / "src/numeric.cpp"), "-o", str(binary)],
                check=True, capture_output=True)
            port = subprocess.run([str(binary), *arguments], check=True,
                                  capture_output=True, text=True).stdout.split()
            request = workspace / "arguments.json"
            request.write_text(__import__("json").dumps(arguments), encoding="utf-8")
            reference = subprocess.run(
                ["node", "-e", REFERENCE, str(request)], check=True,
                capture_output=True, text=True).stdout.split()
        self.assertEqual(len(port), len(reference))
        for index in range(0, len(reference), 2):
            name, expected = reference[index], reference[index + 1]
            with self.subTest(builtin=name, argument=arguments[index // 6]):
                self.assertEqual(name, port[index])
                got = port[index + 1]
                if expected == "7fc00000" and got in ("7fc00000", "ffc00000"):
                    continue
                self.assertEqual(expected, got)


if __name__ == "__main__":
    unittest.main()
