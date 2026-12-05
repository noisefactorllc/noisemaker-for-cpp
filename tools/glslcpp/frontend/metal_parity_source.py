"""Authenticated Apple M4 Metal lowering mirrors for the CPU authority.

Mirrors the ``adaptCanonicalSource``/``factorySource`` lowerings that
noisemaker-for-cpu's ``scripts/upstream/compile-glsl.js`` applies for
``filter/chrome`` and ``filter/rotate`` (GAP-050 series). Every replacement is
the exact CPU-authority string, applied with an exact-match census guard so a
changed upstream source fails loudly instead of silently lowering differently.
"""

from __future__ import annotations

import hashlib


CHROME_BLUR_KEYS = frozenset({"filter/chrome:chBlurH", "filter/chrome:chBlurV"})
ROTATE_KEY = "filter/rotate:rot"
METAL_LOWERED_KEYS = CHROME_BLUR_KEYS | {ROTATE_KEY}

# CPU authority: filter/chrome lowers `smoothness / 100.0` in chBlurH/chBlurV
# to float32 reciprocal multiplication. Guarded by the `vec2 dirPx =` anchor
# the CPU authority requires.
_CHROME_ANCHOR = "vec2 dirPx ="
_CHROME_RATIO = (
    "mix(1.0, 16.0, smoothness / 100.0)",
    "mix(1.0, 16.0, float(float(smoothness) * float(1.0 / 100.0)))",
)

# CPU authority: filter/rotate lowers `-angle * TAU / 360.0` with Metal's
# folded constant factor. TAU is a const variable in rot.glsl, so it survives
# normalization exactly as the CPU authority's post-preprocess text does.
_ROTATE_ANGLE = (
    "rotate2D(-angle * TAU / 360.0)",
    "rotate2D(float(-angle * float(TAU * float(1.0 / 360.0))))",
)


def _fail(key: str, message: str) -> ValueError:
    return ValueError(f"metal-parity-source: {key}: {message}")


def _replace_once(source: str, key: str, target: str, replacement: str) -> str:
    count = source.count(target)
    if count != 1:
        raise _fail(key, f"lowering target census mismatch ({count}): {target!r}")
    return source.replace(target, replacement, 1)


def transform_chrome(source: str, key: str) -> str:
    if _CHROME_ANCHOR not in source:
        raise _fail(key, "chrome blur anchor changed")
    return _replace_once(source, key, *_CHROME_RATIO)


def transform_rotate(source: str, key: str) -> str:
    return _replace_once(source, key, *_ROTATE_ANGLE)


def transform_metal_lowered_source(source: str, key: str) -> str:
    """Apply the CPU-authority Metal lowering to a pinned corpus source."""
    if key in CHROME_BLUR_KEYS:
        return transform_chrome(source, key)
    if key == ROTATE_KEY:
        return transform_rotate(source, key)
    raise _fail(key, "program key carries no Metal lowering")


__all__ = [
    "CHROME_BLUR_KEYS", "METAL_LOWERED_KEYS", "ROTATE_KEY",
    "transform_chrome", "transform_metal_lowered_source", "transform_rotate",
]
