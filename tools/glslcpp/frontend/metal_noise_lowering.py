"""The CPU authority's Apple M4 Metal lowering for ``synth/noise``.

Mirrors the ``adaptCanonicalSource`` block the CPU authority applies to the
normalized canonical noise source (compile-glsl.js, GAP-050 series):

- ``simplexValue`` gains a ``simplexValueWithUvX`` twin that takes the hoisted
  octave base x coordinate, rounds ``uv - i`` to float32, and a wrapper that
  computes ``float(float(st.x * freq.x) + s)`` once per call.
- ``generate_octave`` dispatches the RGB inlined simplex calls through the twin
  with a ``NOISE_TYPE == 10`` runtime branch, hoisting ``baseX`` across calls.
- ``periodicFunction``'s cosine argument is rounded to float32
  (``cos(float(p * TAU))``; normalization expands the noise file's ``TAU``
  define to ``6.28318530718``, matching the CPU authority's post-preprocess
  text).

Applied to the pinned raw corpus source after the dynamic-define base hoist,
before parsing. Every guard is an exact census check.
"""

from __future__ import annotations

_SIMPLEX_HEADER = "float simplexValue(vec2 st, vec2 freq, float s, float blend) {"
_SIMPLEX_UV = "    vec2 uv = st * freq;\n    uv.x += s;"
_SIMPLEX_X0 = "vec2 x0 = uv - i + dot(i, C.xx);"
_PERIODIC = "return map(cos(p * TAU), -1.0, 1.0, 0.0, 1.0);"
_PERIODIC_LOWERED = "return map(cos(float(p * TAU)), -1.0, 1.0, 0.0, 1.0);"
_OCTAVE = (
    "vec3 generate_octave(vec2 st, vec2 freq, float s, float blend, float layer) {\n"
    "    vec3 color = vec3(0.0);\n"
    "    color.r = value(st, freq, s, blend);\n"
    "    color.g = value(st, freq, s + 10.0, blend);\n"
    "    color.b = value(st, freq, s + 20.0, blend);\n"
    "    return color;\n"
    "}"
)
_OCTAVE_LOWERED = (
    "vec3 generate_octave(vec2 st, vec2 freq, float s, float blend, float layer) {\n"
    "    vec3 color = vec3(0.0);\n"
    "    if (NOISE_TYPE == 10) {\n"
    "        float baseX = float(float(st.x * freq.x) + s);\n"
    "        color.r = simplexValueWithUvX(st, freq, baseX, blend);\n"
    "        color.g = simplexValueWithUvX(st, freq, float(baseX + 10.0), blend);\n"
    "        color.b = simplexValueWithUvX(st, freq, float(baseX + 20.0), blend);\n"
    "        return color;\n"
    "    }\n"
    "    color.r = value(st, freq, s, blend);\n"
    "    color.g = value(st, freq, s + 10.0, blend);\n"
    "    color.b = value(st, freq, s + 20.0, blend);\n"
    "    return color;\n"
    "}"
)
_WRAPPER = (
    "float simplexValue(vec2 st, vec2 freq, float s, float blend) {\n"
    "    return simplexValueWithUvX(st, freq, float(float(st.x * freq.x) + s), blend);\n"
    "}"
)

# The lowered tree adds one helper function and nine source lines.
ADDED_LINES = 9
ADDED_FUNCTIONS = 1


def _fail(message: str) -> ValueError:
    return ValueError(f"metal-noise-lowering: {message}")


def apply(source: str) -> str:
    """Apply the CPU authority's noise Metal lowering to a hoisted source."""
    start = None
    search_from = 0
    while True:
        start = source.find(_SIMPLEX_HEADER, search_from)
        if start < 0:
            raise _fail("simplex helper source changed")
        end = source.find("\n}", start)
        if end < 0:
            raise _fail("simplex helper body terminator changed")
        body = source[start:end]
        if _SIMPLEX_X0 in body and _SIMPLEX_UV in body:
            match_end = end
            break
        search_from = start + 1
    lowered = body.replace(_SIMPLEX_HEADER,
                           _SIMPLEX_HEADER.replace("simplexValue",
                                                   "simplexValueWithUvX")
                           .replace("float s,", "float uvX,"), 1)
    lowered = lowered.replace(_SIMPLEX_UV, "    vec2 uv = vec2(uvX, float(st.y * freq.y));", 1)
    lowered = lowered.replace(_SIMPLEX_X0,
                              "vec2 x0 = vec2(float(uv.x - i.x), float(uv.y - i.y)) + dot(i, C.xx);",
                              1)
    transformed = (source[:start] + lowered + "\n}" + "\n" + _WRAPPER
                   + source[end + 2:])
    for target, replacement, label in (
            (_PERIODIC, _PERIODIC_LOWERED, "periodic"),
            (_OCTAVE, _OCTAVE_LOWERED, "octave")):
        count = transformed.count(target)
        if count != 1:
            raise _fail(f"{label} target census mismatch ({count})")
        transformed = transformed.replace(target, replacement, 1)
    return transformed


__all__ = ["ADDED_FUNCTIONS", "ADDED_LINES", "apply"]
