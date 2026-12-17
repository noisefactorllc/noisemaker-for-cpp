"""Frontend admission for the GLSL ES ``asin`` intrinsic.

``asin`` has a scalar/vector implementation in ``include/noisemaker/glsl_runtime.hpp``
and the pinned boundary programs call it, so the analyzer must match the same
``unary_float`` family as its ``acos`` sibling.
"""

from __future__ import annotations

import unittest

from tools.glslcpp.frontend import parse_program
from tools.glslcpp.frontend.diagnostics import SemanticError
from tools.glslcpp.frontend.semantic import analyze_program

KEY = "asin-admission:asin"

SOURCE = """#version 300 es
precision highp float;
out vec4 fragColor;
void main() {
    float scalar = asin(0.5);
    vec3 lanes = asin(vec3(0.25, 0.5, 0.75));
    fragColor = vec4(lanes, scalar);
}
"""

BAD_SOURCE = SOURCE.replace("asin(0.5)", "asin(true)")


def _analyzed(source: str):
    return analyze_program(parse_program(source, KEY), KEY)


class AsinAdmissionTests(unittest.TestCase):
    def test_scalar_and_vector_calls_analyze(self):
        program = _analyzed(SOURCE)
        self.assertTrue(program.functions)

    def test_bool_argument_is_rejected(self):
        with self.assertRaises(SemanticError) as caught:
            _analyzed(BAD_SOURCE)
        self.assertIn("E_NO_OVERLOAD", str(caught.exception))

    def test_builtin_id_is_appended_not_inserted(self):
        from tools.glslcpp.frontend.body_semantic import _BUILTIN_IDS
        self.assertEqual(min(_BUILTIN_IDS.values()), _BUILTIN_IDS["asinh"])
        self.assertGreater(_BUILTIN_IDS["tan"], _BUILTIN_IDS["asin"])


if __name__ == "__main__":
    unittest.main()
