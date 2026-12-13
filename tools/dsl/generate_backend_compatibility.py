"""Generate the authenticated C++ backend compatibility census.

The generator deliberately has two external authority inputs.  It never
checks out or mutates the shader repository: source blobs are read with
``git cat-file`` at the pinned commit.  The checked-in JSON is evidence for
the later catalog/compiler stages, not a hand-maintained allow-list.
"""

from __future__ import annotations

import argparse
import copy
import dataclasses
import hashlib
import json
import os
import pathlib
import re
import subprocess
import tempfile
import sys
from collections import Counter, defaultdict
from typing import Any

if __package__ in (None, ""):
    sys.path.insert(0, str(pathlib.Path(__file__).resolve().parents[2]))

from tools.glslcpp import check_corpus, check_semantics, corpus_ratchet, generate_typed_slice
from tools.dsl import mesh_render_contract
from tools.glslcpp.emit_typed_cpp import DOUBLE_CUBEMAP_BASIS_SOURCES
from tools.glslcpp.frontend import parse_program
from tools.glslcpp.frontend.remap_profile import (
    KEY as REMAP_KEY,
    CUSTOM_ADAPTER_FACTORY as REMAP_CUSTOM_ADAPTER_FACTORY,
    CUSTOM_ADAPTER_SOURCE as REMAP_CUSTOM_ADAPTER_SOURCE,
    custom_adapter_binding_abi as remap_custom_adapter_binding_abi,
    verify_custom_adapter_binding_abi as remap_verify_custom_adapter_binding_abi)
from tools.glslcpp.frontend.crt_adapter_profile import (
    KEY as CRT_ADAPTER_KEY,
    CUSTOM_ADAPTER_FACTORY as CRT_CUSTOM_ADAPTER_FACTORY,
    CUSTOM_ADAPTER_SOURCE as CRT_CUSTOM_ADAPTER_SOURCE,
    custom_adapter_binding_abi as crt_custom_adapter_binding_abi,
    verify_custom_adapter_binding_abi as crt_verify_custom_adapter_binding_abi)
from tools.glslcpp.frontend import f32_color_adapter_profile
from tools.glslcpp.frontend.snow_profile import (
    KEY as SNOW_KEY,
    CUSTOM_ADAPTER_FACTORY as SNOW_CUSTOM_ADAPTER_FACTORY,
    CUSTOM_ADAPTER_SOURCE as SNOW_CUSTOM_ADAPTER_SOURCE,
    custom_adapter_binding_abi as snow_custom_adapter_binding_abi,
    verify_custom_adapter_binding_abi as snow_verify_custom_adapter_binding_abi)
from tools.glslcpp.frontend.median_profile import (
    KEY as MEDIAN_KEY,
    CUSTOM_ADAPTER_FACTORY as MEDIAN_CUSTOM_ADAPTER_FACTORY,
    CUSTOM_ADAPTER_SOURCE as MEDIAN_CUSTOM_ADAPTER_SOURCE,
    custom_adapter_binding_abi as median_custom_adapter_binding_abi,
    verify_custom_adapter_binding_abi as median_verify_custom_adapter_binding_abi)
from tools.glslcpp.frontend.lexer import tokenize
from tools.glslcpp.frontend.preprocess import normalize
from tools.glslcpp.frontend.semantic import analyze_program


ROOT = pathlib.Path(__file__).resolve().parents[2]
OUTPUT = ROOT / "src/effects/generated/backend_compatibility.json"
UPSTREAM_REVISION = "50d8877f11a9870994274e0213eebb9b06729733"
UPSTREAM_TREE = "2251abad49817e87828abedb424f6106333b1acc"
SOURCE_LOCK_SHA256 = "ce3059a0b7ae3508e93a5a557878a3f5b6132435bc12206a3b6861a12aececea"
CPU_PACKAGE_SHA256 = "f00f155ac9c09fcda470f99210a7dae9e79985ca4d29a48f2bec26d63641d807"
CPU_LOCK_SHA256 = "724bfaf208346605cae0ce9a74d0e84c76dd3aeb8fedb44fb894ad03c4dad03d"
UPSTREAM_PACKAGE_SHA256 = "ba8dfb0a24172f5e93d970e8f277b5c7d0f93ef61e7b032a686d72f37d028cd5"
UPSTREAM_LOCK_SHA256 = "9fef66fe26b1aa35c02a024d095c06ffaf76090c29d77b7524bf920737e57274"
CORPUS_REVISION = check_corpus.REVISION
SCATTER_KEY = "filter/wormhole:deposit"
# Particle-family deposit programs executed through registered C++ scatter
# adapters (src/effects/scatter/*.cpp, behaviorally locked by
# tests/test_scatter_*.cpp). wormhole keeps the singular historical `scatter`
# contract; these programs register through `scatter_contracts`, including
# the two render programs with ordered multi-pass bindings.
SCATTER_CONTRACT_KEYS = frozenset({
    "points/physarum:deposit",
    "points/dla:depositGrid",
    "points/lenia:deposit",
    "filter3d/flow3d:deposit",
    "render/pointsRender:deposit",
    "render/pointsBillboardRender:deposit",
})
SCATTER_KEYS = frozenset({SCATTER_KEY}) | SCATTER_CONTRACT_KEYS
# Adapter metadata mirrored from the C++ registrations: the adapter symbol,
# the bindings each adapter reads, and the accumulate destination mutation.
# `count` names where the draw count comes from: "input" iterates the input
# texel count, "pass" reads the authority pass `count` (flow3d).
_SCATTER_CONTRACTS: dict[str, dict[str, Any]] = {
    "points/physarum:deposit": {
        "adapter": "noisemaker::scatter::physarum::adapter", "draw_mode": "points",
        "count": "input", "input_texture": "xyzTex",
        "samplers": ["xyzTex", "rgbaTex"], "output_route": "global_physarum_pheromone",
        "uniforms": ["deposit"],
        "source_sha256": "340def672386279e0407bb56630bd37b78e6bdacd348d942737dfc268de6b72f",
    },
    "points/dla:depositGrid": {
        "adapter": "noisemaker::scatter::dla::adapter", "draw_mode": "points",
        "count": "input", "input_texture": "xyzTex",
        "samplers": ["xyzTex", "velTex", "rgbaTex"], "output_route": "global_dla_grid",
        "uniforms": ["deposit"],
        "source_sha256": "bbafff4c1dcd4883c8c7ab243161074fb74313b744476a7f6f229a0165722439",
    },
    "points/lenia:deposit": {
        "adapter": "noisemaker::scatter::lenia::adapter", "draw_mode": "points",
        "count": "input", "input_texture": "xyzTex",
        "samplers": ["xyzTex"], "output_route": "global_lenia_density",
        "uniforms": ["depositAmount"],
        "source_sha256": "7e1d94a931b0c5b5c2cc63bcc22c1f8dd9772c0a1df67224a67c73ad9d348f91",
    },
    "filter3d/flow3d:deposit": {
        "adapter": "noisemaker::scatter::flow3d::adapter", "draw_mode": "points",
        "count": "pass", "input_texture": "stateTex1",
        "samplers": ["stateTex1", "stateTex2"], "output_route": "global_flow3d_trail",
        "uniforms": ["density", "volumeSize"],
        "source_sha256": "3df54b20e8dd1716c63156758097d1935c04082caac806a60c54611fc15df823",
    },
    "render/pointsRender:deposit": {
        "adapter": "noisemaker::scatter::points_render::adapter", "draw_mode": "points",
        "count": "input", "input_texture": "xyzTex",
        "samplers": ["xyzTex", "rgbaTex"], "output_route": "global_points_trail",
        "output_routes": ["global_points_trail"],
        "uniforms": ["density", "viewMode", "rotation", "translation", "zoom"],
        "source_sha256": "340def672386279e0407bb56630bd37b78e6bdacd348d942737dfc268de6b72f",
        "pass_count": 3,
        "pass_sha256": "84a9baab9c15dc91a540e72d496c94ee3d95dd4850b9f0a071efc10ee45a3160",
    },
    "render/pointsBillboardRender:deposit": {
        "adapter": "noisemaker::scatter::points_billboard_render::adapter",
        "draw_mode": "billboards", "count": "input", "input_texture": "xyzTex",
        "samplers": ["xyzTex", "rgbaTex", "orderTex", "spriteTex", "spriteMeanTex"],
        "output_route": "defocus", "output_routes": ["defocus", "global_billboard_trail"],
        "uniforms": ["density", "viewMode", "rotation", "translation", "zoom",
                     "shapeMode", "blendMode", "blurLayer", "depositOpacity", "seed",
                     "sizeVariation", "rotationVar", "pointSize", "sizeDistance",
                     "brightnessDistance", "aperture", "focalDistance"],
        "source_sha256": "c6981a708d7d9771eacd8e945c4d18b9f811795a4203fb91618b105719221ff1",
        "pass_count": 8,
        "pass_sha256": "5bd620d5ba27145a7890f8b93f36d3e1f62e29cf36726c57aa0a2901e17cd1c3",
    },
}
for _key, _contract in _SCATTER_CONTRACTS.items():
    _contract["program_key"] = _key
    _contract["registry"] = "noisemaker::scatter::resolve_scatter_adapter"
    _contract["destination_mutation"] = "in_place_accumulate"
    _contract["blend"] = True
    _contract["dimensionality"] = "image"
    _contract["uniforms"] = [
        {"name": name, "cpp_type": "glsl::DVec3" if name in {"rotation", "translation"} else "double",
         "source": "effect_parameter"}
        for name in _contract["uniforms"]
    ]
VIEW_UNIFORMS = {
    "render/renderLit3d:renderLit3d": {
        "viewMatrix": "mat4", "viewPosition": "vec3", "viewTanHalfFov": "float",
    },
    "render/renderLandscape3d:landscape": {
        "viewMatrix": "mat4", "viewPosition": "vec3", "viewTanHalfFov": "float", "viewOrthoHeight": "float",
    },
    "render/pointsBillboardRender:depthKeys": {"viewMatrix": "mat4"},
}
VIEW_NAMES = frozenset(name for program in VIEW_UNIFORMS.values() for name in program)
RESERVED_RUNTIME = frozenset({
    "resolution", "fullResolution", "invFullResolution", "aspectInv",
    "renderScale", "tileOffset", "time",
    *VIEW_NAMES,
    "frame", "seed", "deltaTime", "audioWaveform", "audioSpectrum", "midiClockCount",
})
# These uniforms are supplied by the canonical CPU binding layer rather than
# by an effect parameter or pass map. Keep the list explicit: an unlisted
# typed uniform must remain an admission failure instead of silently becoming
# a pass-derived value.
PASS_DERIVED_BINDINGS = {
    "aspect": "fullResolution_aspect_ratio",
    "centerLoX": "canonical_center_low_x_default",
    "centerLoY": "canonical_center_low_y_default",
    "data": "remap_uniform_data",
    "LOOP_OFFSET": "typed_compile_define",
    "LOOP_A_OFFSET": "typed_compile_define",
    "LOOP_B_OFFSET": "typed_compile_define",
    "motion": "canonical_motion_default",
    "NOISE_TYPE": "typed_compile_define",
    "size": "canonical_size_default",
    "splatSource": "canonical_splat_source_default",
    "speed": "canonical_speed_default",
    # The generic runtime-define contract (tools/glslcpp/generate_typed_slice.py's
    # GENERIC_DYNAMIC_DEFINE_TYPES) declares each of these as a real
    # `uniform int NAME;` for the programs it admits -- the same
    # `typed_compile_define` source LOOP_OFFSET/NOISE_TYPE already use. A name
    # only reaches this lookup when it is in a program's typed_abi.uniforms, so
    # a name shared by unrelated effects (MODE) is unambiguous per program.
    "LENS_TYPE": "typed_compile_define",
    "MODE": "typed_compile_define",
    "SHAPE": "typed_compile_define",
    "METHOD": "typed_compile_define",
    "OCTAVES": "typed_compile_define",
    "OUTPUT_MODE": "typed_compile_define",
    "RIDGES": "typed_compile_define",
    "STYLE": "typed_compile_define",
    "WRAP": "typed_compile_define",
    "PATTERN": "typed_compile_define",
    "BEHAVIOR": "typed_compile_define",
    "BLEND_MODE": "typed_compile_define",
    "SHAPE_A": "typed_compile_define",
    "SHAPE_B": "typed_compile_define",
    "FILTERING": "typed_compile_define",
    "INVERT": "typed_compile_define",
    "VIEW_MODE": "typed_compile_define",
    "COLOR_MODE": "typed_compile_define",
    "DIMENSIONS": "typed_compile_define",
    "METRIC": "typed_compile_define",
    "REFRACT_MODE": "typed_compile_define",
    "DEPTH_SOURCE": "typed_compile_define",
    "EXTRUDE_TYPE": "typed_compile_define",
    "LP_BORDER": "typed_compile_define",
    "LP_LIGHT": "typed_compile_define",
    "EFFECT": "typed_compile_define",
    "FLIP": "typed_compile_define",
    "KERNEL": "typed_compile_define",
    "DIRECTION": "typed_compile_define",
    "resetState": "canonical_reset_state_default",
    "useCustom": "canonical_use_custom_default",
}
CPP_TYPES = {
    "float": "float", "int": "std::int32_t", "uint": "std::uint32_t",
    "bool": "bool", "vec2": "glsl::Vec2", "vec3": "glsl::Vec3",
    "vec4": "glsl::Vec4", "ivec2": "glsl::IVec2", "ivec3": "glsl::IVec3",
    "ivec4": "glsl::IVec4", "uvec2": "glsl::UVec2", "uvec3": "glsl::UVec3",
    "uvec4": "glsl::UVec4", "mat2": "glsl::Mat2", "mat3": "glsl::Mat3",
}
# Mirrors tools/glslcpp/emit_typed_cpp.py's
# `_CLASSIC_NOISEDECK_DOUBLE_PALETTE_CARRIERS` exactly -- the authority binds
# classicNoisedeck's paletteAmp/paletteFreq/paletteOffset/palettePhase as raw
# un-rounded JS doubles (renderer.js buildBindings()), narrowing to float32
# only where its own per-op arithmetic narrows; a `glsl::Vec3` (float lanes)
# uniform ABI narrows at construction instead, before that arithmetic runs,
# which is measurably not byte-exact against the authority. This was once
# the only carrier list `_cpp_type()` applied; `is_double_vector_uniform()`
# below generalizes the same rule to every vec3/vec4 effect-parameter
# uniform in the corpus (this explicit program list is kept only because it is
# already proven, not because the general rule wouldn't also reach it: it
# would, identically). Two independent generators (this one and
# emit_typed_cpp.py) each compute a uniform's cpp_type; they must agree, so
# this list is deliberately kept identical to, not derived from, the other.
CLASSIC_NOISEDECK_PALETTE_UNIFORM_NAMES = (
    "paletteOffset", "paletteAmp", "paletteFreq", "palettePhase",
)
CLASSIC_NOISEDECK_DOUBLE_PALETTE_PROGRAMS = frozenset({
    "classicNoisedeck/cellNoise:cellNoise",
    "classicNoisedeck/colorLab:colorLab",
    "classicNoisedeck/fractal:fractal",
    "classicNoisedeck/noise:noise",
    "classicNoisedeck/shapeMixer:shapeMixer",
    "classicNoisedeck/shapes:shapes",
})
CLASSIC_NOISEDECK_DOUBLE_PALETTE_CARRIERS = frozenset(
    (program_key, uniform_name)
    for program_key in CLASSIC_NOISEDECK_DOUBLE_PALETTE_PROGRAMS
    for uniform_name in CLASSIC_NOISEDECK_PALETTE_UNIFORM_NAMES
)
# The only vec2/vec3/vec4 uniform NAMES, anywhere in the pinned corpus,
# that are not sourced from an ordinary DSL effect parameter:
# filter/normalMap's `uniform vec4 size|motion`, defaulted from
# createCanonicalBindings()'s own `Float32Array(4)`
# (PASS_DERIVED_BINDINGS's "canonical_size_default"/
# "canonical_motion_default" above), and every program's own
# `resolution`/`fullResolution`/`tileOffset` (vec2, `reserved_runtime_state`
# -- RESERVED_RUNTIME above), because no catalog parameter maps onto any of
# these five names anywhere in the corpus. `imageSize` (synth/media's own
# vec2 effect parameter, formerly its own hand-picked
# `DOUBLE_PRECISION_VEC2_UNIFORM_CARRIERS` carrier -- see the file's git
# history) is NOT in this list: it is an ordinary `source ==
# "effect_parameter"` vec2 uniform like any other, so the general rule
# below reaches it on its own, exactly like the five classicNoisedeck
# palette programs above reach theirs. Kept as an explicit name list (not
# derived) for the same reason PASS_DERIVED_BINDINGS itself is explicit: an
# unlisted vec2/vec3/vec4 uniform that is genuinely not
# effect-parameter-sourced must fail closed via `source`, not silently
# widen.
DOUBLE_VECTOR_UNIFORM_EXCLUDED_NAMES = frozenset({
    "size", "motion", "resolution", "fullResolution", "invFullResolution",
    "tileOffset", "viewPosition",
})
# `synth/solid:solid`'s `color` is an ordinary effect-parameter vec3
# uniform, but this port's frozen, hand-written
# `src/generated/synth_solid.cpp` legacy factory (dispatched over the typed
# emitter's own row for the same key) reads it with a literal
# `bindings.get_or<glsl::Vec3>("color", ...)` -- `_legacy_factories` below
# authenticates the typed row's ABI against that exact literal, so widening
# this uniform without also hand-editing the frozen file would fail that
# authentication. `solid.glsl`'s only use of `color` is `color * alpha`
# (vector-times-scalar, which narrows unconditionally either way -- see
# tools/glslcpp/emit_typed_cpp.py's `_double_vector_expression` docstring),
# so this carve-out changes nothing observable. Mirrored exactly in that
# file's `_FROZEN_LEGACY_FACTORY_VECTOR_UNIFORM_EXCLUSION`.
FROZEN_LEGACY_FACTORY_VECTOR_UNIFORM_EXCLUSION = frozenset({
    ("synth/solid:solid", "color"),
})
SUPPORTED_DRAW_MODES = frozenset({"fragment", "triangles"})
SUPPORTED_DOMAINS = frozenset({"image", "volume-generator", "volume-filter", "volume-renderer", "loop-begin", "loop-end"})


def is_double_vector_uniform(display: str, name: str | None, source: str | None,
                              program_key: str | None = None) -> bool:
    """Whether a vec3/vec4 uniform still carries the authority's raw,
    un-rounded JS double all the way to bind time.

    Generalizes `CLASSIC_NOISEDECK_DOUBLE_PALETTE_CARRIERS` (see its
    docstring) from five hand-picked programs to every vec3/vec4 uniform
    the authority actually sources the same way theirs are: spread
    verbatim from `options.uniforms` in createCanonicalBindings()
    (noisemaker-for-cpu's src/csl/glsl-kernel.js) -- exactly
    `source == "effect_parameter"` in this generator's own classification
    a few lines above, which is already computed from the authority's own
    catalog metadata (`params`/`paramAliases`/`param_by_uniform`/
    `param_by_color_mode_uniform`), not guessed from names. This reaches
    `synth/media:mediaInput`'s `imageSize` (vec2) exactly the way it
    reaches every vec3/vec4 effect-parameter uniform: `imageSize` is
    declared as an ordinary "vec2" catalog param (default `[1024, 1024]`,
    `uniform: "imageSize"`), the only vec2-typed effect parameter anywhere
    in the corpus, so this rule generalizes cleanly across all three
    widths rather than needing a separate carrier list one vec width down.
    `resolution`/`fullResolution`/`tileOffset` (also vec2, but
    `reserved_runtime_state`) come from a `Float32Array` instead, never
    from `source == "effect_parameter"`, so the check above already
    excludes them on its own -- `DOUBLE_VECTOR_UNIFORM_EXCLUDED_NAMES`
    lists them anyway, alongside `size`/`motion`, as a fail-closed belt
    matching tools/glslcpp/emit_typed_cpp.py's `_is_double_vector_uniform`,
    which has no `source` to check and relies on this name list alone.
    """
    return (display in {"vec2", "vec3", "vec4"} and source == "effect_parameter"
            and name not in DOUBLE_VECTOR_UNIFORM_EXCLUDED_NAMES
            and (program_key, name) not in FROZEN_LEGACY_FACTORY_VECTOR_UNIFORM_EXCLUSION)


class CompatibilityError(ValueError):
    """Fail-closed generation error."""


def _sha(data: bytes) -> str:
    return hashlib.sha256(data).hexdigest()


def _regular_files(root: pathlib.Path) -> list[pathlib.Path]:
    if root.is_symlink() or not root.is_dir():
        raise CompatibilityError(f"authority directory missing or symlink: {root}")
    result: list[pathlib.Path] = []
    for current, dirs, names in os.walk(root, followlinks=False):
        current_path = pathlib.Path(current)
        for name in dirs:
            if (current_path / name).is_symlink():
                raise CompatibilityError(f"authority source tree contains symlink: {current_path / name}")
        for name in names:
            path = current_path / name
            if path.is_symlink():
                raise CompatibilityError(f"authority source tree contains symlink: {path}")
            if not path.is_file():
                raise CompatibilityError(f"authority source tree contains non-file: {path}")
            result.append(path)
    return result


def behavioral_lock(cpu_root: pathlib.Path) -> tuple[str, int]:
    files = _regular_files(cpu_root / "src")
    for relative in ("scripts/upstream/source-lock.js", "package.json", "package-lock.json"):
        path = cpu_root / relative
        if path.is_symlink() or not path.is_file():
            raise CompatibilityError(f"missing CPU authority file: {relative}")
        files.append(path)
    files.sort(key=lambda item: item.relative_to(cpu_root).as_posix())
    digest = hashlib.sha256()
    for path in files:
        relative = path.relative_to(cpu_root).as_posix()
        data = path.read_bytes()
        digest.update(relative.encode())
        digest.update(b"\0")
        digest.update(str(len(data)).encode())
        digest.update(b"\0")
        digest.update(data)
    return digest.hexdigest(), len(files)


def _git(shader_git: pathlib.Path, *args: str) -> bytes:
    try:
        result = subprocess.run(
            ["git", "-C", str(shader_git), *args], check=True,
            stdout=subprocess.PIPE, stderr=subprocess.PIPE,
        )
    except (OSError, subprocess.CalledProcessError) as error:
        detail = error.stderr.decode(errors="replace").strip() if isinstance(error, subprocess.CalledProcessError) else str(error)
        raise CompatibilityError(f"shader git command failed: {' '.join(args)}: {detail}") from error
    return result.stdout


def _git_blob(shader_git: pathlib.Path, revision: str, relative: str) -> bytes:
    try:
        return _git(shader_git, "cat-file", "blob", f"{revision}:{relative}")
    except CompatibilityError:
        # Shallow or archive-materialized shader checkouts cannot serve the
        # pinned blob; read the same pinned bytes from the working tree.  The
        # callers compare every blob against pinned expectations, so the
        # digest strength is unchanged.
        file = shader_git / relative
        if file.is_symlink() or not file.is_file():
            raise
        return file.read_bytes()


def _tree_paths(shader_git: pathlib.Path) -> list[str]:
    paths: list[str] = []
    for base in ("shaders/effects", "shaders/src"):
        for path in sorted((shader_git / base).rglob("*")):
            if path.is_symlink():
                raise CompatibilityError(f"upstream source tree contains unsupported entry: {path.name!r}")
            if path.is_file():
                paths.append(path.relative_to(shader_git).as_posix())
    return paths


def _tree_source_digest(shader_git: pathlib.Path) -> str:
    # Same stream as _source_digest, read from the working tree instead of
    # git objects: shallow authority checkouts cannot serve the pinned blobs.
    paths = _tree_paths(shader_git)
    paths.sort(key=str.lower)
    digest = hashlib.sha256()
    for relative in paths:
        data = (shader_git / relative).read_bytes()
        digest.update(relative.encode())
        digest.update(b"\0")
        digest.update(str(len(data)).encode())
        digest.update(b"\0")
        digest.update(data)
    return digest.hexdigest()


def _source_digest(shader_git: pathlib.Path, revision: str) -> str:
    records = _git(shader_git, "ls-tree", "-r", "-z", revision, "--", "shaders/effects", "shaders/src")
    paths: list[str] = []
    for record in records.split(b"\0"):
        if not record:
            continue
        header, raw_path = record.split(b"\t", 1)
        mode, kind, _ = header.decode().split()
        if kind != "blob" or mode not in {"100644", "100755"}:
            raise CompatibilityError(f"upstream source tree contains unsupported entry: {raw_path!r}")
        paths.append(raw_path.decode())
    # Node's String.prototype.localeCompare (used by the CPU source-lock
    # module) orders these path names case-insensitively on the pinned host.
    # The upstream tree contains the uppercase HELP_TEMPLATE.md sentinel, so
    # plain byte/Unicode sorting would authenticate a different stream.
    paths.sort(key=str.lower)
    digest = hashlib.sha256()
    # One persistent cat-file --batch process serves every pinned blob.  A
    # spawn per blob (over a thousand files) dominated the check's runtime and
    # pushed it past the runner window; the served bytes are identical.
    process = subprocess.Popen(
        ["git", "-C", str(shader_git), "cat-file", "--batch"],
        stdin=subprocess.PIPE, stdout=subprocess.PIPE,
        stderr=subprocess.DEVNULL,
    )
    try:
        for relative in paths:
            request = f"{revision}:{relative}"
            process.stdin.write(f"{request}\n".encode())
            process.stdin.flush()
            header = process.stdout.readline()
            if not header:
                raise CompatibilityError(f"shader git blob read failed: {relative}")
            # A missing or ambiguous reply echoes the whole request line,
            # so compare against the exact request instead of splitting on
            # spaces: a path with a space would otherwise mis-parse.
            reply = header.decode()
            if reply == f"{request} missing\n" or reply.endswith(" ambiguous\n"):
                # Same fallback _git_blob applies: shallow or
                # archive-materialized shader checkouts cannot serve the
                # pinned blob, so authenticate the same bytes from the tree.
                file = shader_git / relative
                if file.is_symlink() or not file.is_file():
                    raise CompatibilityError(f"shader git blob read failed: {relative}")
                data = file.read_bytes()
            else:
                fields = reply.rstrip("\n").split(" ")
                if len(fields) != 3:
                    raise CompatibilityError(f"shader git blob read failed: {relative}")
                try:
                    size = int(fields[2])
                except ValueError:
                    raise CompatibilityError(
                        f"shader git blob read failed: {relative}") from None
                data = process.stdout.read(size)
                if len(data) != size or process.stdout.read(1) != b"\n":
                    raise CompatibilityError(f"shader git blob read failed: {relative}")
            digest.update(relative.encode())
            digest.update(b"\0")
            digest.update(str(len(data)).encode())
            digest.update(b"\0")
            digest.update(data)
    finally:
        try:
            process.stdin.close()
        except OSError:
            pass
        process.kill()
        process.wait()
    return digest.hexdigest()


def _authority(cpu_root: pathlib.Path, shader_git: pathlib.Path) -> dict[str, Any]:
    cpu_package = (cpu_root / "package.json").read_bytes()
    cpu_lock = (cpu_root / "package-lock.json").read_bytes()
    source_lock = (cpu_root / "scripts/upstream/source-lock.js").read_text(encoding="utf-8")
    if _sha(cpu_package) != CPU_PACKAGE_SHA256:
        raise CompatibilityError("CPU package.json SHA-256 mismatch")
    if _sha(cpu_lock) != CPU_LOCK_SHA256:
        raise CompatibilityError("CPU package-lock.json SHA-256 mismatch")
    lock_match = re.search(r"PINNED_SOURCE_DIGEST\s*=\s*'([0-9a-f]{64})'", source_lock)
    revision_match = re.search(r"PINNED_UPSTREAM_REVISION\s*=\s*'([0-9a-f]{40})'", source_lock)
    if not lock_match or lock_match.group(1) != SOURCE_LOCK_SHA256:
        raise CompatibilityError("CPU source-lock digest declaration mismatch")
    if not revision_match or revision_match.group(1) != UPSTREAM_REVISION:
        raise CompatibilityError("CPU source-lock revision declaration mismatch")
    behavioral, file_count = behavioral_lock(cpu_root)
    try:
        revision = _git(shader_git, "rev-parse", "--verify", f"{UPSTREAM_REVISION}^{{commit}}").decode().strip()
        tree = _git(shader_git, "rev-parse", f"{UPSTREAM_REVISION}^{{tree}}").decode().strip()
        if revision != UPSTREAM_REVISION or tree != UPSTREAM_TREE:
            raise CompatibilityError("upstream revision/tree mismatch")
        upstream_package = _git_blob(shader_git, UPSTREAM_REVISION, "package.json")
        upstream_lock = _git_blob(shader_git, UPSTREAM_REVISION, "package-lock.json")
        source_digest = _source_digest(shader_git, UPSTREAM_REVISION)
    except CompatibilityError as error:
        if not str(error).startswith("shader git command failed"):
            raise
        # Shallow or archive-materialized shader checkouts cannot serve the
        # pinned blobs.  Authenticate the same pinned bytes from the working
        # tree instead; the digest comparisons below are unchanged.
        upstream_package = (shader_git / "package.json").read_bytes()
        upstream_lock = (shader_git / "package-lock.json").read_bytes()
        source_digest = _tree_source_digest(shader_git)
    if _sha(upstream_package) != UPSTREAM_PACKAGE_SHA256:
        raise CompatibilityError("upstream package.json SHA-256 mismatch")
    if _sha(upstream_lock) != UPSTREAM_LOCK_SHA256:
        raise CompatibilityError("upstream package-lock.json SHA-256 mismatch")
    if source_digest != SOURCE_LOCK_SHA256:
        raise CompatibilityError("upstream source-lock digest mismatch")
    return {
        "cpu_behavioral_lock": behavioral,
        "cpu_behavioral_file_count": file_count,
        "cpu_package_sha256": CPU_PACKAGE_SHA256,
        "cpu_package_lock_sha256": CPU_LOCK_SHA256,
        "cpu_source_lock_sha256": _sha((cpu_root / "scripts/upstream/source-lock.js").read_bytes()),
        "source_lock_sha256": SOURCE_LOCK_SHA256,
        "upstream_revision": UPSTREAM_REVISION,
        "upstream_tree": UPSTREAM_TREE,
        "upstream_package_sha256": UPSTREAM_PACKAGE_SHA256,
        "upstream_package_lock_sha256": UPSTREAM_LOCK_SHA256,
    }


_NUMERIC_BLEND_FACTORS = {
    0: "zero", 0x0300: "src-color", 0x0301: "one-minus-src-color",
    0x0302: "src-alpha", 0x0303: "one-minus-src-alpha", 0x0304: "dst-alpha",
    0x0305: "one-minus-dst-alpha", 0x0306: "dst-color", 0x0307: "one-minus-dst-color",
}


def normalize_pass(raw: dict[str, Any]) -> dict[str, Any]:
    result = dict(raw)
    if raw.get("storageTextures") and not raw.get("outputs"):
        result["outputs"] = raw["storageTextures"]
    if isinstance(raw.get("blend"), list):
        result["blend"] = [_NUMERIC_BLEND_FACTORS.get(factor, "one")
                           if type(factor) in (int, float) else factor for factor in raw["blend"]]
    return result


def _node_effect_records(cpu_root: pathlib.Path) -> list[dict[str, Any]]:
    module = (cpu_root / "src/effects/generated/upstream-snapshot.js").resolve()
    script = (
        "import {effectRecords} from " + json.dumps(module.as_uri()) + ";"
        "process.stdout.write(JSON.stringify(effectRecords));"
    )
    try:
        result = subprocess.run(["node", "--input-type=module", "-e", script], check=True,
                                stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
        value = json.loads(result.stdout)
    except (OSError, subprocess.CalledProcessError, json.JSONDecodeError) as error:
        raise CompatibilityError(f"unable to load CPU effect records: {error}") from error
    if not isinstance(value, list):
        raise CompatibilityError("CPU effect records are not an array")
    for effect in value:
        effect["passes"] = [normalize_pass(raw) for raw in effect["passes"]]
    return value


def _span_free(value: Any, field: str = "") -> Any:
    if (field in {"span", "source", "raw_source", "counted_loop_proof", "counter_proof",
                  "fixed_nine_table_proof", "fixed_grid_counter_store_proof",
                  "fixed_array_in_parameter_proof", "fixed_affine_centers13_proof"}
            or field.endswith("_span")):
        return None
    if dataclasses.is_dataclass(value):
        result: dict[str, Any] = {}
        for item in dataclasses.fields(value):
            child = _span_free(getattr(value, item.name), item.name)
            if child is not None:
                result[item.name] = child
        return result
    if isinstance(value, (tuple, list)):
        return [_span_free(item, field) for item in value]
    if isinstance(value, dict):
        return {key: _span_free(item, str(key)) for key, item in sorted(value.items())}
    if isinstance(value, float):
        return value.hex()
    if value is None or isinstance(value, (str, int, bool)):
        return value
    return repr(value)


def _typed(source: str, key: str, defines: dict[str, Any]) -> Any:
    parsed = parse_program(source, key, defines)
    return analyze_program(parsed, key)


def _typed_hash(typed: Any) -> str:
    payload = json.dumps(_span_free(typed), sort_keys=True, separators=(",", ":")).encode()
    return _sha(payload)


def _canonical_token_hash(source: str) -> str:
    normalized = normalize(source)["source"]
    stream = [(token.kind, token.value) for token in tokenize(normalized)]
    return _sha(json.dumps(stream, separators=(",", ":")).encode())


# (name, source) pairs for which the JS CPU authority explicitly rounds a
# scalar GLSL "float" uniform to float32 before a kernel ever reads it:
# glsl-kernel.js's createCanonicalBindings wraps exactly `time`, `seed`
# (render-seed fallback) and `renderScale` in `f32(...)`, and
# src/graph/executor.cpp's resolve_authenticated_pass_derived() hardcodes
# `noisemaker::f32(...)` for the "aspect"/"speed"/"centerLoX"/"centerLoY"
# pass-derived defaults (aspect and the speed/centerLo zero-defaults) --
# independent of `cpp_type`, so their ABI entry must keep the C++ `float`
# variant or `resolve_uniform`'s variant-type check throws.
#
# Every OTHER scalar "float" uniform is an ordinary, UNROUNDED JS Number in
# the authority: a DSL effect parameter or JSON pass literal, read and used
# at full double precision with no `f32()`/PooledFloat32Array boundary
# anywhere between the DSL value and the kernel body. Binding those as C++
# `float` here rounds them once, silently, before the typed kernel (which
# already declares them `double` via `bindings.get_number(...)`) ever sees
# them -- a real value bug, not a rounding-boundary nuance.
_FROUNDED_SCALAR_UNIFORMS = frozenset({
    ("time", "reserved_runtime_state"),
    ("renderScale", "reserved_runtime_state"),
    ("viewTanHalfFov", "reserved_runtime_state"),
    ("viewOrthoHeight", "reserved_runtime_state"),
    ("seed", "effect_parameter"),
    ("aspect", "pass_derived"),
    ("centerLoX", "pass_derived"),
    ("centerLoY", "pass_derived"),
    ("speed", "pass_derived"),
})

# `synth/solid:solid` and `filter/invert:inv` are the two frozen-fragment
# duplicates dispatched through a hand-written "legacy" factory
# (src/generated/synth_solid.cpp, filter_invert.cpp) instead of the typed
# emitter's own generated row for the same key -- _legacy_factories() below
# authenticates that hand-written file's ACTUAL binding calls against this
# census. synth_solid.cpp reads its one float parameter with
# `bindings.get_or<float>("alpha", ...)`, an exact-type accessor (unlike the
# typed emitter's `get_number`, which accepts either variant) -- so this one
# binding genuinely needs the strict `float` variant, not `double`.
_LEGACY_FACTORY_FLOAT_UNIFORMS = frozenset({
    ("synth/solid:solid", "alpha"),
})


def _cpp_type(display: str, name: str | None = None, source: str | None = None,
             program_key: str | None = None) -> str:
    if (display == "mat4" and name == "viewMatrix" and source == "reserved_runtime_state"
            and program_key in VIEW_UNIFORMS):
        return "glsl::Mat4"
    if (display == "mat3" and name == "cubeBasis"
            and source == "effect_parameter"
            and program_key in DOUBLE_CUBEMAP_BASIS_SOURCES):
        return "glsl::DMat3"
    # This exact current-source route declares `uniform int seed`, but its
    # compiled CPU factory reads the full render seed as a JS Number in
    # `float(seed)`. The typed emitter authenticates the same source and
    # carries it as double until the first Float32 vector boundary.
    # synth3d/cellularAutomata3d:simulate joins with raw source sha256
    # 0e2cf2bb49dffd6d5e1360772e750fde7328c0e29e2122bcb829ab00e006b881: its
    # factory binds `$bindings["seed"]` raw and multiplies it in JS-number
    # precision inside hash3, so a std::int32_t truncation at bind time
    # flips every past-2^31 seed one rounding before the authority.
    if (program_key in {"synth3d/noise3d:precompute",
                        "synth3d/cell3d:precompute",
                        "synth3d/cellularAutomata3d:simulate"} and name == "seed"
            and source == "effect_parameter" and display == "int"):
        return "double"
    if (display == "float[128]" and source == "reserved_runtime_state"
            and (program_key, name) in {("synth/scope:scope", "audioWaveform"),
                                      ("synth/spectrum:spectrum", "audioSpectrum")}):
        return "glsl::AudioUniform128"
    if display == "float" and (program_key, name) in _LEGACY_FACTORY_FLOAT_UNIFORMS:
        return "float"
    if display == "float" and (name, source) not in _FROUNDED_SCALAR_UNIFORMS:
        return "double"
    if (program_key, name) in CLASSIC_NOISEDECK_DOUBLE_PALETTE_CARRIERS:
        return "glsl::DVec3"
    if is_double_vector_uniform(display, name, source, program_key):
        return {"vec2": "glsl::DVec2", "vec3": "glsl::DVec3", "vec4": "glsl::DVec4"}[display]
    if display in CPP_TYPES:
        return CPP_TYPES[display]
    if display.startswith("sampler"):
        return "const Surface&"
    return display


def _typed_manifest(repository: pathlib.Path, generated: dict[str, Any], corpus_keys: set[str]) -> dict[str, dict[str, Any]]:
    path = repository / "src/typed_generated/typed_manifest.json"
    try:
        document = json.loads(path.read_text(encoding="utf-8"))
    except (OSError, json.JSONDecodeError) as error:
        raise CompatibilityError(f"invalid typed manifest: {error}") from error
    generated_programs = generated.get("programs")
    if document != generated:
        raise CompatibilityError("typed manifest is not the authenticated emitter output")
    programs = document.get("programs")
    if not isinstance(programs, list):
        raise CompatibilityError("typed manifest programs missing")
    result: dict[str, dict[str, Any]] = {}
    for item in programs:
        key = item.get("program_key")
        if not isinstance(key, str) or key in result:
            raise CompatibilityError("typed manifest duplicate/malformed key")
        if not isinstance(item.get("source_sha256"), str) or not _SHA256.fullmatch(item["source_sha256"]):
            raise CompatibilityError(f"{key}: typed manifest source hash missing")
        if not isinstance(item.get("output_sha256"), str) or not _SHA256.fullmatch(item["output_sha256"]):
            raise CompatibilityError(f"{key}: typed manifest output hash missing")
        if not isinstance(item.get("factory"), str) or not item.get("typed_abi") \
                or not isinstance(item.get("factory_route"), dict):
            raise CompatibilityError(f"{key}: typed manifest emitter ABI missing")
        result[key] = item
    expected = corpus_keys - SCATTER_KEYS - {mesh_render_contract.KEY}
    if set(result) != expected:
        raise CompatibilityError("typed manifest/corpus closure mismatch")
    return result


def _authenticated_typed_manifest(repository: pathlib.Path) -> dict[str, Any]:
    try:
        generated = generate_typed_slice.generate_outputs(repository)
        manifest_bytes = generated["src/typed_generated/typed_manifest.json"]
        slice_bytes = generated["src/typed_generated/typed_slice.cpp"]
    except Exception as error:
        raise CompatibilityError(f"typed emitter authentication failed: {error}") from error
    manifest_path = repository / "src/typed_generated/typed_manifest.json"
    slice_path = repository / "src/typed_generated/typed_slice.cpp"
    if manifest_path.read_bytes() != manifest_bytes:
        raise CompatibilityError("typed manifest drift from authenticated emitter")
    if slice_path.read_bytes() != slice_bytes:
        raise CompatibilityError("typed_slice.cpp drift from authenticated emitter")
    try:
        return json.loads(manifest_bytes)
    except json.JSONDecodeError as error:
        raise CompatibilityError(f"authenticated typed manifest is invalid: {error}") from error


def _pass_index(effect: dict[str, Any], key: str) -> dict[str, Any]:
    _, program = key.split(":", 1)
    matches = [item for item in effect.get("passes", []) if item.get("program") == program]
    if len(matches) != 1:
        raise CompatibilityError(f"{key}: expected exactly one authority pass")
    return matches[0]


def _authority_passes(effect: dict[str, Any], key: str) -> list[dict[str, Any]]:
    """Every authority pass that binds this program, in effect order.

    A fragment program may be bound by several passes (each a distinct
    runtime binding of the same compiled program; the corpus manifest records
    the full binding set). Render scatter adapters also have several passes.
    """
    _, program = key.split(":", 1)
    matches = [item for item in effect.get("passes", []) if item.get("program") == program]
    if not matches:
        raise CompatibilityError(f"{key}: no authority pass runs this program")
    return matches


def _authority_pass(current_pass: dict[str, Any]) -> dict[str, Any]:
    result = {
        "blend": current_pass.get("blend", False),
        "inputs": current_pass.get("inputs", {}),
        "name": current_pass.get("name"),
        "outputs": current_pass.get("outputs", {}),
        "repeat": current_pass.get("repeat"),
        "uniforms": current_pass.get("uniforms", {}),
    }
    if current_pass.get("defines"):
        result["defines"] = current_pass["defines"]
    if "viewport" in current_pass:
        result["viewport"] = current_pass["viewport"]
    return result


def _extent(effect: dict[str, Any], current_pass: dict[str, Any], route: str) -> dict[str, Any]:
    texture = effect.get("textures", {}).get(route)
    if not isinstance(texture, dict):
        texture = {}
    viewport = current_pass.get("viewport")
    if isinstance(viewport, dict):
        return {"width": viewport.get("width", texture.get("width", "screen")),
                "height": viewport.get("height", texture.get("height", "screen")),
                "format": texture.get("format", "rgba16f")}
    return {"width": texture.get("width", "screen"), "height": texture.get("height", "screen"),
            "format": texture.get("format", "rgba16f")}


def _binding_abi(effect: dict[str, Any], current_pass: dict[str, Any], typed_record: dict[str, Any]) -> tuple[dict[str, Any], list[dict[str, Any]], list[dict[str, Any]]]:
    params = effect.get("params", {})
    aliases = effect.get("paramAliases", {})
    # The CPU definition's public parameter name and shader uniform name are
    # intentionally allowed to differ (for example ``shape`` -> ``metric`` or
    # ``x`` -> ``scaleX``).  Build this map from the authority metadata rather
    # than guessing from identifiers in generated C++.
    param_by_uniform = {
        spec.get("uniform"): name for name, spec in params.items()
        if isinstance(spec, dict) and isinstance(spec.get("uniform"), str)
    }
    param_by_color_mode_uniform = {
        spec.get("colorModeUniform"): name for name, spec in params.items()
        if isinstance(spec, dict) and isinstance(spec.get("colorModeUniform"), str)
    }
    uniform_map = current_pass.get("uniforms", {})
    input_map = current_pass.get("inputs", {})
    uniforms: list[dict[str, Any]] = []
    samplers: list[dict[str, Any]] = []
    unresolved: list[dict[str, Any]] = []
    typed_abi = typed_record.get("typed_abi")
    if not isinstance(typed_abi, dict):
        raise CompatibilityError(f"{typed_record.get('program_key')}: typed emitter ABI missing")
    typed_uniforms = typed_abi.get("uniforms")
    typed_samplers = typed_abi.get("samplers")
    if not isinstance(typed_uniforms, list) or not isinstance(typed_samplers, list):
        raise CompatibilityError(f"{typed_record.get('program_key')}: malformed typed emitter ABI")
    sampler_names = set(typed_samplers)
    for declaration in typed_uniforms:
        name = declaration.get("name") if isinstance(declaration, dict) else None
        typ = declaration.get("type") if isinstance(declaration, dict) else None
        if not isinstance(name, str) or not isinstance(typ, str):
            unresolved.append({"name": name, "reason": "malformed typed declaration"})
            continue
        if name in sampler_names:
            source = "resource" if name in input_map else ("external_texture" if effect.get("externalTexture") else "transparent_black")
            item = {"name": name, "type": "sampler2D", "cpp_type": "const Surface&", "source": source,
                    "resource": input_map.get(name)}
            samplers.append(item)
            continue
        mapped = uniform_map.get(name, name)
        if mapped in params or mapped in aliases or name in params or name in param_by_uniform or name in param_by_color_mode_uniform:
            source = "effect_parameter"
            source_name = aliases.get(mapped, mapped)
            if name in param_by_uniform:
                source_name = param_by_uniform[name]
            elif name in param_by_color_mode_uniform:
                source_name = param_by_color_mode_uniform[name]
        elif mapped in RESERVED_RUNTIME or name in RESERVED_RUNTIME:
            source = "reserved_runtime_state"
            source_name = mapped if mapped in RESERVED_RUNTIME else name
        elif mapped in input_map or mapped in effect.get("textures", {}):
            source = "resource"
            source_name = mapped
        elif name in uniform_map and not isinstance(uniform_map[name], str):
            # A pass-uniform entry whose value is a literal rather than a name
            # (e.g. `uniforms: {clearValue: 0}`): the executor reads it back from
            # the pass definition by the uniform's own name.
            source = "pass_literal"
            source_name = name
        elif name in uniform_map:
            source = "pass_derived"
            source_name = mapped
        elif (name == "VIEW_MODE" and
              typed_record.get("program_key") == "render/pointsBillboardRender:depthKeys"):
            source = "pass_derived"
            source_name = "typed_pass_define"
        elif name in PASS_DERIVED_BINDINGS:
            source = "pass_derived"
            source_name = PASS_DERIVED_BINDINGS[name]
        else:
            source = None
            source_name = mapped
        program_key = typed_record.get("program_key")
        if name in VIEW_NAMES or source_name in VIEW_NAMES or typ == "mat4":
            if (VIEW_UNIFORMS.get(program_key, {}).get(name) != typ or source_name != name
                    or source != "reserved_runtime_state"):
                raise CompatibilityError(f"{program_key}: invalid default view binding {name}")
        if (program_key == "synth3d/noise3d:precompute" and name == "seed"
                and typed_record.get("source_sha256") !=
                "60ce97d188bf78bc84176c063943f29c25371e4325f13cedbb4eec889c905727"):
            raise CompatibilityError(f"{program_key}: Number seed carrier source mismatch")
        if (program_key == "synth3d/cell3d:precompute" and name == "seed"
                and typed_record.get("source_sha256") !=
                "83ef13ab1e5997c76e64280d11e0bdb0eaedd6f41a504d2b1e79761cd1dd1755"):
            raise CompatibilityError(f"{program_key}: Number seed carrier source mismatch")
        if (program_key == "synth3d/cellularAutomata3d:simulate" and name == "seed"
                and typed_record.get("source_sha256") !=
                "0e2cf2bb49dffd6d5e1360772e750fde7328c0e29e2122bcb829ab00e006b881"):
            raise CompatibilityError(f"{program_key}: Number seed carrier source mismatch")
        if (program_key in DOUBLE_CUBEMAP_BASIS_SOURCES and name == "cubeBasis"
                and typed_record.get("source_sha256") not in DOUBLE_CUBEMAP_BASIS_SOURCES[program_key]):
            raise CompatibilityError(f"{program_key}: double matrix carrier source mismatch")
        cpp_type = _cpp_type(typ, name, source, program_key)
        item = {"name": name, "type": typ, "cpp_type": cpp_type, "source": source,
                "source_name": source_name}
        uniforms.append(item)
        if source is None:
            unresolved.append({"name": name, "reason": "unclassified binding"})
    return {"unresolved": unresolved}, uniforms, samplers


_REMAP_GLSL_TYPE_BY_CPP_TYPE = {
    "double": "double", "glsl::Vec2": "vec2", "glsl::DVec3": "dvec3", "glsl::DVec4": "dvec4",
}


def _remap_top_level_binding_abi(
        effect: dict[str, Any], current_pass: dict[str, Any],
) -> tuple[dict[str, Any], list[dict[str, Any]], list[dict[str, Any]]]:
    """The real dispatch-time ABI for synth/remap:remap's custom_adapter route.

    The sampler name stays in the shader ABI. Its surface and the color
    mode flag both read the parameter named by the pass input.
    """
    def surface_for(sampler: str) -> str:
        target = current_pass.get("inputs", {}).get(sampler)
        if isinstance(target, str):
            param = effect.get("params", {}).get(target)
            if (isinstance(param, dict) and param.get("type") == "surface"
                    and param.get("colorModeUniform") == sampler.removesuffix("_tex") + "_active"):
                return target
        raise CompatibilityError(f"{REMAP_KEY}: invalid surface route for {sampler}")

    reserved = {"tileOffset", "fullResolution", "resolution"}
    uniforms: list[dict[str, Any]] = []
    samplers: list[dict[str, Any]] = []
    for item in remap_custom_adapter_binding_abi():
        name, cpp_type = item["name"], item["cpp_type"]
        if cpp_type == "sampler2D":
            samplers.append({"name": name, "type": "sampler2D", "cpp_type": "const Surface&",
                             "source": "resource", "resource": surface_for(name)})
            continue
        glsl_type = _REMAP_GLSL_TYPE_BY_CPP_TYPE[cpp_type]
        if name in reserved:
            uniforms.append({"name": name, "type": glsl_type, "cpp_type": cpp_type,
                             "source": "reserved_runtime_state", "source_name": name})
            continue
        source_name = surface_for(name.removesuffix("_active") + "_tex") if name.endswith("_active") else name
        uniforms.append({"name": name, "type": glsl_type, "cpp_type": cpp_type,
                         "source": "effect_parameter", "source_name": source_name})
    return {"unresolved": []}, uniforms, samplers


def _snow_top_level_binding_abi() -> tuple[dict[str, Any], list[dict[str, Any]], list[dict[str, Any]]]:
    """The real dispatch-time ABI for filter/snow:snow's custom_adapter route.

    Every name in snow_custom_adapter_binding_abi(), classified by its real
    executor source: inputTex is a resource (matching the effect's own
    declared `inputTex` surface parameter and its pass.inputs route); time is
    reserved_runtime_state (it is in RESERVED_RUNTIME like every other
    filter's `time`, bound from the render's own clock, never an authored DSL
    parameter); alpha/pause/density are effect_parameter, each matching a
    declared DSL parameter of the same name. _binding_abi()'s generic logic
    instead classifies snow.glsl's own DECLARED interface, which also
    carries resolution/tileOffset/fullResolution -- every filter's GLSL
    scaffold declares those three regardless of whether the shader body uses
    them -- but bind_snow (the real, dispatched factory;
    src/effects/snow.cpp) never reads either of them, exactly like snow.js
    (its ground truth) never binds them either.
    """
    uniforms: list[dict[str, Any]] = []
    samplers: list[dict[str, Any]] = []
    for item in snow_custom_adapter_binding_abi():
        name, cpp_type = item["name"], item["cpp_type"]
        if cpp_type == "sampler2D":
            samplers.append({"name": name, "type": "sampler2D", "cpp_type": "const Surface&",
                             "source": "resource", "resource": name})
            continue
        if name in RESERVED_RUNTIME:
            uniforms.append({"name": name, "type": "double", "cpp_type": cpp_type,
                             "source": "reserved_runtime_state", "source_name": name})
            continue
        uniforms.append({"name": name, "type": "double", "cpp_type": cpp_type,
                         "source": "effect_parameter", "source_name": name})
    return {"unresolved": []}, uniforms, samplers


def _program_entry(repository: pathlib.Path, typed_rows: dict[str, dict[str, Any]], defines: dict[str, Any], effect: dict[str, Any], entry: dict[str, Any], old: bytes, new: bytes) -> dict[str, Any]:
    key = entry["program_key"]
    authority_passes = _authority_passes(effect, key)
    # The canonical row is the program's compiled admission. Its identity,
    # binding ABI and output extent are projected from the program's first
    # authority binding -- the same first-pass identity
    # src/effects/registry.cpp records for the canonical row -- while every
    # binding (including its own inputs/uniforms/outputs routes) stays
    # enumerated in the document's reference_passes rows for this program.
    if key == "render/pointsBillboardRender:depthKeys":
        from tools.glslcpp.corpus_ratchet import depth_keys_pass_defines
        depth_keys_pass_defines(effect)
        defines = {"VIEW_MODE": 1}
    elif any(item.get("defines") for item in authority_passes):
        raise CompatibilityError(f"{key}: authority pass declares pass-level defines")
    current_pass = authority_passes[0]
    old_text = old.decode("utf-8")
    classification = "raw_exact" if old == new else "incompatible"
    old_token = _canonical_token_hash(old_text)
    new_token = _canonical_token_hash(new.decode("utf-8"))
    old_typed: Any = None
    new_typed: Any = None
    typed_record = typed_rows.get(key)
    if typed_record is None:
        raise CompatibilityError(f"{key}: missing authenticated typed emitter row")
    if typed_record.get("source_sha256") != _sha(old):
        raise CompatibilityError(f"{key}: typed manifest source hash mismatch")
    try:
        old_typed = _typed(old_text, key, defines)
        old_ir = _typed_hash(old_typed)
    except Exception as error:
        raise CompatibilityError(f"{key}: typed IR authority failed: {error}") from error
    new_ir = None
    if old != new:
        try:
            new_typed = _typed(new.decode("utf-8"), key, defines)
            new_ir = _typed_hash(new_typed)
        except Exception:
            new_ir = None
        if new_typed is not None and new_token == old_token and new_ir == old_ir:
            classification = "semantic_exact"
        else:
            classification = "incompatible"
    if classification == "semantic_exact":
        transform = "semantic-comment-only-v1"
    elif classification == "raw_exact":
        transform = typed_record.get("compatibility_transform", "none")
    else:
        transform = "none"
    if key == REMAP_KEY:
        # _binding_abi's generic logic classifies remap.glsl's own DECLARED
        # interface (the packed std140 `data[275]` array, tileOffset,
        # fullResolution, zone{N}_tex) -- the ABI the retired typed-generation
        # path needed. bind_remap (the real, dispatched factory) never reads
        # that array; it reads the semantic names declared in
        # remap_custom_adapter_binding_abi() directly. This is the actual
        # dispatch-time ABI PassAdmission/resolve_uniform materializes.
        abi, uniforms, samplers = _remap_top_level_binding_abi(effect, current_pass)
    elif key == SNOW_KEY:
        abi, uniforms, samplers = _snow_top_level_binding_abi()
    else:
        abi, uniforms, samplers = _binding_abi(effect, current_pass, typed_record)
    typed_abi = typed_record["typed_abi"]
    physical_outputs = list(typed_abi["outputs"])
    logical_outputs = list(current_pass.get("outputs", {}).values())
    output_mismatch = len(logical_outputs) != len(physical_outputs)
    outputs = [{"slot": index, "physical_name": physical, "logical_route": logical_outputs[index] if index < len(logical_outputs) else None,
                "cpp_type": "glsl::Vec4"} for index, physical in enumerate(physical_outputs)]
    reasons: list[dict[str, str]] = []
    if classification == "incompatible":
        reasons.append({"code": "source_incompatible", "detail": "pinned source is not raw- or dual-semantic-equivalent"})
    if abi["unresolved"]:
        reasons.extend({"code": "unclassified_binding", "detail": item["name"]} for item in abi["unresolved"])
    if output_mismatch:
        reasons.append({"code": "output_abi_mismatch", "detail": f"physical={len(physical_outputs)} logical={len(logical_outputs)}"})
    draw_mode = current_pass.get("drawMode", "fragment")
    if draw_mode not in SUPPORTED_DRAW_MODES:
        reasons.append({"code": "unsupported_draw_mode", "detail": str(draw_mode)})
    if effect.get("domain", "image") not in SUPPORTED_DOMAINS:
        reasons.append({"code": "unsupported_dimensionality", "detail": str(effect.get("domain"))})
    extent = _extent(effect, current_pass, logical_outputs[0] if logical_outputs else "outputTex")
    for axis in ("width", "height"):
        # The binding-ABI extent grammar spells a string, positive integer, or
        # an authenticated parameter/screen-division dictionary (which projects
        # to an identical token across C++, JS, and Python).
        value = extent[axis]
        if isinstance(value, bool) or not (
            isinstance(value, (str, int)) or
            (isinstance(value, dict) and ("param" in value or "screenDivide" in value))
        ):
            reasons.append({"code": "unsupported_output_extent",
                            "detail": f"{axis}={json.dumps(value, sort_keys=True)}"})
    status = "compatible" if not reasons else "incompatible"
    factory = typed_record.get("factory")
    entry_result = {
        "program_key": key, "effect_id": entry["effect_id"], "program": entry["program"],
        "source": entry["source"], "old_raw_sha256": _sha(old), "old_raw_bytes": len(old),
        "new_raw_sha256": _sha(new), "new_raw_bytes": len(new),
        "source_classification": classification,
        "semantic": {"old_token_sha256": old_token, "new_token_sha256": new_token,
                      "old_typed_ir_sha256": old_ir,
                      "new_typed_ir_sha256": old_ir if classification == "raw_exact" else new_ir},
        "compatibility_transform": transform,
        "uniforms": uniforms, "samplers": samplers,
        "outputs": outputs,
        "output_abi": {"cardinality": len(outputs), "logical_routes": logical_outputs,
                       "physical_names": physical_outputs, "canonical_slots": list(range(len(outputs)),),
                       "extent": extent, "single_output_canonical": len(outputs) == 1},
        "derivative_use": bool(typed_abi["uses_derivatives"]),
        "draw_mode": draw_mode, "dimensionality": effect.get("domain", "image"),
        "factory": {"canonical": factory, "legacy_public": factory,
                     "typed_manifest_output": typed_record.get("output"),
                     "typed_manifest_output_sha256": typed_record.get("output_sha256"),
                     "emitted_factory": typed_record.get("emitted_factory"),
                     "route": typed_record.get("factory_route")},
        "typed_abi_sha256": _sha(_encoded(typed_abi)),
        "capabilities": list(typed_record.get("capabilities", [])),
        "status": status, "reasons": reasons,
        "authority_pass": _authority_pass(current_pass),
    }
    if len(authority_passes) > 1:
        # One compiled program renders from every pass that binds it, and each
        # pass routes the program's outputs into its own resources (and may
        # size them differently). The canonical row keeps the first binding's
        # ABI; binding_outputs records every binding's own output routes and
        # extent so a dispatch through any binding authenticates against this
        # document. The first binding must reproduce the canonical row exactly.
        bindings: list[dict[str, Any]] = []
        for index, pass_item in enumerate(effect["passes"]):
            if pass_item.get("program") != entry["program"]:
                continue
            logical = list(pass_item.get("outputs", {}).values())
            if len(logical) != len(physical_outputs):
                raise CompatibilityError(
                    f"{key}: binding pass {pass_item.get('name')} output count "
                    f"differs from the program ABI "
                    f"(physical={len(physical_outputs)} logical={len(logical)})")
            binding_extent = _extent(effect, pass_item, logical[0] if logical else "outputTex")
            # Input routes are per-pass too: the same program reads different
            # resources from different passes (physarum's passthrough program
            # reads the pheromone state from its copy pass and the user input
            # from its passthrough pass). Remap each sampler's resource through
            # this pass's inputs. An omitted sampler reads transparent black.
            binding_samplers = []
            for sampler in samplers:
                inputs_map = pass_item.get("inputs", {})
                name = sampler["name"]
                source = "resource" if name in inputs_map else ("external_texture" if effect.get("externalTexture") else "transparent_black")
                binding_samplers.append({**sampler, "source": source, "resource": inputs_map.get(name)})
            bindings.append({
                "pass_index": index, "pass_name": pass_item.get("name"),
                "samplers": binding_samplers,
                "outputs": [{"slot": slot, "physical_name": physical,
                             "logical_route": logical[slot] if slot < len(logical) else None,
                             "cpp_type": "glsl::Vec4"}
                            for slot, physical in enumerate(physical_outputs)],
                "extent": binding_extent,
            })
        if bindings[0]["outputs"] != outputs or bindings[0]["extent"] != extent or bindings[0]["samplers"] != samplers:
            raise CompatibilityError(f"{key}: first binding ABI drift against the canonical row")
        entry_result["binding_outputs"] = bindings
    return entry_result


def _shader_path(entry: dict[str, Any]) -> str:
    relative = pathlib.PurePosixPath(entry["source"]).relative_to("sources")
    parts = relative.parts
    return pathlib.PurePosixPath("shaders", "effects", *parts[:2], "glsl", parts[-1]).as_posix()


def _scatter_source_entry(entry: dict[str, Any], effect: dict[str, Any], old: bytes, new: bytes,
                          contract: dict[str, Any] | None = None) -> dict[str, Any]:
    classification = "raw_exact" if old == new else "incompatible"
    current_pass = (_authority_passes(effect, entry["program_key"])[0]
                    if contract and "pass_sha256" in contract
                    else _pass_index(effect, entry["program_key"]))
    logical_outputs = list((current_pass.get("outputs") or {}).values())
    route = contract["output_route"] if contract else "wormhole_accum"
    draw_mode = contract["draw_mode"] if contract else "points"
    if logical_outputs != [route]:
        raise CompatibilityError(f"{entry['program_key']}: scatter output route drift")
    texture = (effect.get("textures") or {}).get(logical_outputs[0])
    if not isinstance(texture, dict):
        raise CompatibilityError(f"{entry['program_key']}: authenticated scatter texture declaration missing")
    extent = _extent(effect, current_pass, logical_outputs[0])
    return {
        "program_key": entry["program_key"], "effect_id": entry["effect_id"],
        "program": entry["program"], "source": entry["source"],
        "old_raw_sha256": _sha(old), "old_raw_bytes": len(old),
        "new_raw_sha256": _sha(new), "new_raw_bytes": len(new),
        "source_classification": classification,
        "semantic": None, "compatibility_transform": "none",
        "uniforms": [], "samplers": [],
        "outputs": [{"slot": 0, "physical_name": "fragColor",
                      "logical_route": route, "cpp_type": "glsl::Vec4"}],
        "output_abi": {"cardinality": 1, "logical_routes": [route],
                       "physical_names": ["fragColor"], "canonical_slots": [0],
                       "extent": extent,
                       "single_output_canonical": True},
        "derivative_use": False, "draw_mode": draw_mode, "dimensionality": "image",
        "factory": {"canonical": None, "legacy_public": None,
                     "typed_manifest_output": None, "typed_manifest_output_sha256": None},
        "capabilities": [], "status": "registered", "reasons": [],
        "authority_pass": {},
    }


def _render_scatter_passes(effect: dict[str, Any], key: str) -> list[tuple[int, dict[str, Any]]]:
    program = key.split(":", 1)[1]
    return [(index, {name: value for name, value in item.items() if name != "key"})
            for index, item in enumerate(effect.get("passes", []))
            if item.get("program") == program]


def _render_scatter_bindings(effect: dict[str, Any], key: str) -> list[dict[str, Any]]:
    return [{"pass_index": index, "pass_name": item["name"],
             "draw_mode": item.get("drawMode"), "count": item.get("count"),
             "inputs": item.get("inputs"), "outputs": item.get("outputs"),
             "uniforms": item.get("uniforms"), "blend": item.get("blend"),
             "defines": item.get("defines")}
            for index, item in _render_scatter_passes(effect, key)]


def authenticate_scatter_contract(key: str, source_bytes: bytes, effect: dict[str, Any]) -> None:
    """Authenticate one registered particle-family scatter contract.

    Fails closed unless the authority pass set matches the registered source
    and ordered pass fingerprint, each pass has the registered scatter ABI,
    and the source round-trips the normalizer and parser unchanged.
    """
    contract = _SCATTER_CONTRACTS.get(key)
    if contract is None:
        raise ValueError(f"{key}: no registered scatter contract")
    _, program = key.split(":", 1)
    passes = [item for item in effect.get("passes", []) if item.get("program") == program]
    if "pass_sha256" in contract:
        selected = _render_scatter_passes(effect, key)
        payload = json.dumps([item for _, item in selected], sort_keys=True,
                             separators=(",", ":")).encode()
        if (len(selected) != contract["pass_count"]
                or hashlib.sha256(payload).hexdigest() != contract["pass_sha256"]):
            raise ValueError(f"{key}: ordered authority scatter pass set mismatch")
        routes = []
        for _, item in selected:
            if (item.get("drawMode") != contract["draw_mode"]
                    or item.get("count") != contract["count"]
                    or set((item.get("inputs") or {})) != set(contract["samplers"])
                    or any(not isinstance(route, str) or not route
                           for route in (item.get("inputs") or {}).values())
                    or set((item.get("outputs") or {})) != {"fragColor"}):
                raise ValueError(f"{key}: authority scatter binding mismatch")
            route = item["outputs"]["fragColor"]
            texture = (effect.get("textures") or {}).get(route)
            if not isinstance(texture, dict) or not isinstance(texture.get("format"), str):
                raise ValueError(f"{key}: authority scatter output texture mismatch")
            routes.append(route)
        if sorted(set(routes)) != sorted(contract["output_routes"]):
            raise ValueError(f"{key}: authority scatter output routes mismatch")
    elif len(passes) != 1:
        raise ValueError(f"{key}: expected exactly one authority pass, found {len(passes)}")
    current_pass = passes[0]
    if current_pass.get("drawMode") != contract["draw_mode"]:
        raise ValueError(f"{key}: authority drawMode {current_pass.get('drawMode')!r} "
                         f"does not match the registered {contract['draw_mode']!r} contract")
    outputs = current_pass.get("outputs") or {}
    if "pass_sha256" not in contract and outputs != {"fragColor": contract["output_route"]}:
        raise ValueError(f"{key}: authority outputs {json.dumps(outputs, sort_keys=True)} "
                         f"do not route fragColor to {contract['output_route']}")
    texture = (effect.get("textures") or {}).get(contract["output_route"])
    if not isinstance(texture, dict) or not isinstance(texture.get("format"), str):
        raise ValueError(f"{key}: authority texture {contract['output_route']} is not declared")
    if hashlib.sha256(source_bytes).hexdigest() != contract["source_sha256"]:
        raise ValueError(f"{key}: scatter source bytes do not match the registered "
                         f"corpus sha256 {contract['source_sha256']}")
    try:
        source = source_bytes.decode("utf-8")
        normalize(source)
        parse_program(source, key)
    except Exception as error:  # noqa: BLE001 -- fail closed with the diagnostic
        raise ValueError(f"{key}: scatter source failed the corpus front door: {error}") from error


def _scatter_contract_document(contract: dict[str, Any], row: dict[str, Any],
                               effect: dict[str, Any], current_pass: dict[str, Any]) -> dict[str, Any]:
    """One registered particle-family scatter contract, mirrored from the C++
    adapter registrations (src/effects/scatter/*.cpp) and authenticated
    against the authority effect record."""
    return {
        "program_key": contract["program_key"], "effect_id": row["effect_id"],
        "program": row["program"], "status": "registered",
        "adapter": contract["adapter"], "registry": contract["registry"],
        "draw_mode": contract["draw_mode"], "count": contract["count"],
        "input_texture": contract["input_texture"], "samplers": list(contract["samplers"]),
        "destination_mutation": contract["destination_mutation"],
        "uniforms": [dict(item) for item in contract["uniforms"]],
        "output_route": contract["output_route"], "blend": contract["blend"],
        "source": row["source"], "old_raw_sha256": row["old_raw_sha256"],
        "new_raw_sha256": row["new_raw_sha256"],
        "source_classification": row["source_classification"],
        "output_abi": row["output_abi"], "dimensionality": contract["dimensionality"],
        "authority_pass": _authority_pass(current_pass),
        **({"pass_sha256": contract["pass_sha256"],
            "pass_bindings": _render_scatter_bindings(effect, contract["program_key"])}
           if "pass_sha256" in contract else {}),
        "reasons": [],
    }


def _normalized_binding_abi(uniforms: list[dict[str, Any]], samplers: list[dict[str, Any]]) -> dict[str, Any]:
    def normalize(items: list[dict[str, Any]]) -> list[dict[str, Any]]:
        return [{"name": item["name"], "cpp_type": item["cpp_type"], "source": item["source"]}
                for item in items]
    return {"uniforms": normalize(uniforms), "samplers": normalize(samplers)}


def _legacy_factory_body(text: str, name: str) -> str:
    match = re.search(
        rf"(BoundKernel\s+{re.escape(name)}\s*\([^)]*\)\s*\{{.*?\n\}})", text, re.DOTALL)
    if match is None:
        raise CompatibilityError(f"legacy factory body missing: {name}")
    return match.group(1)


def _legacy_factory_abi(text: str, body: str, key: str) -> tuple[dict[str, Any], dict[str, Any]]:
    uniforms: list[dict[str, Any]] = []
    samplers: list[dict[str, Any]] = []
    calls = re.compile(
        r"(?:bindings|b)\.texture\(\"(?P<texture>[^\"]+)\"\)"
        r"|(?:bindings|b)\.get_or<(?P<get_or_type>[^>]+)>\(\"(?P<get_or_name>[^\"]+)\""
        r"|(?:bindings|b)\.get<(?P<get_type>[^>]+)>\(\"(?P<get_name>[^\"]+)\"\)"
        r"|(?:bindings|b)\.get_number\(\"(?P<number_name>[^\"]+)\"\)")
    for match in calls.finditer(body):
        if match.group("texture") is not None:
            samplers.append({"name": match.group("texture"), "cpp_type": "const Surface&", "source": "resource"})
        elif match.group("get_or_name") is not None:
            uniforms.append({"name": match.group("get_or_name"), "cpp_type": match.group("get_or_type"), "source": "effect_parameter"})
        elif match.group("get_name") is not None:
            uniforms.append({"name": match.group("get_name"), "cpp_type": match.group("get_type"), "source": "effect_parameter"})
        else:
            uniforms.append({"name": match.group("number_name"), "cpp_type": "double", "source": "effect_parameter"})
    if not uniforms and not samplers:
        raise CompatibilityError(f"{key}: legacy factory binding ABI is empty")
    callback_matches = re.findall(r"BoundKernel\s*\([^;\n]*,\s*&\s*([A-Za-z_][A-Za-z0-9_]*)\s*\)", body)
    if not callback_matches:
        raise CompatibilityError(f"{key}: legacy factory callback is missing")
    callback = callback_matches[-1]
    if not re.search(rf"\bvoid\s+{re.escape(callback)}\s*\([^)]*(?:glsl::)?Vec4&\s+\w+[^)]*\)", text):
        raise CompatibilityError(f"{key}: legacy factory output ABI is missing")
    binding_abi = _normalized_binding_abi(uniforms, samplers)
    output_abi = {"cardinality": 1, "cpp_type": "glsl::Vec4"}
    return binding_abi, output_abi


def _canonical_factory_abi(row: dict[str, Any]) -> tuple[dict[str, Any], dict[str, Any]]:
    # The public canonical ABI uses a stable name order for the legacy
    # equivalence contract. The implementation parser below preserves the
    # source call order and must match this explicit order; it must not sort
    # the implementation evidence after extraction.
    binding_abi = _normalized_binding_abi(
        sorted(row["uniforms"], key=lambda item: item["name"]),
        sorted(row["samplers"], key=lambda item: item["name"]),
    )
    output_abi = {
        "cardinality": row["output_abi"].get("cardinality"),
        "cpp_type": "glsl::Vec4" if row["output_abi"].get("cardinality") == 1 else None,
    }
    return binding_abi, output_abi


def _canonical_row_projection(row: dict[str, Any]) -> dict[str, Any]:
    projection = copy.deepcopy(row)
    projection.pop("row_kind", None)
    factory = projection.get("factory")
    if isinstance(factory, dict):
        factory.pop("legacy", None)
        factory.pop("legacy_public", None)
    return projection


def _legacy_factories(repository: pathlib.Path, rows: dict[str, dict[str, Any]]) -> dict[str, dict[str, Any]]:
    """Discover and authenticate legacy factories from independently parsed source."""
    result: dict[str, dict[str, Any]] = {}
    directory = repository / "src/generated"
    if directory.is_symlink() or not directory.is_dir():
        raise CompatibilityError("legacy generated factory directory missing")
    for path in sorted(directory.glob("*.cpp")):
        text = path.read_text(encoding="utf-8")
        program_match = re.search(r"^// Program: ([^\n]+)$", text, re.MULTILINE)
        source_match = re.search(r"^// Source SHA-256: ([0-9a-f]{64})$", text, re.MULTILINE)
        factory_match = re.search(r"\bBoundKernel (bind_[A-Za-z0-9_]+)\(const glsl::Bindings&", text)
        if not (program_match and source_match and factory_match):
            continue
        key = program_match.group(1)
        if key not in rows:
            raise CompatibilityError(f"legacy factory has no canonical row: {key}")
        if key in result:
            raise CompatibilityError(f"duplicate legacy factory metadata: {key}")
        row = rows[key]
        if source_match.group(1) != row["old_raw_sha256"]:
            raise CompatibilityError(f"legacy factory source drift: {key}")
        body = _legacy_factory_body(text, factory_match.group(1))
        binding_abi, output_abi = _legacy_factory_abi(text, body, key)
        expected_binding, expected_output = _canonical_factory_abi(row)
        if binding_abi != expected_binding or output_abi != expected_output:
            raise CompatibilityError(f"legacy factory ABI mismatch: {key}")
        result[key] = {
            "name": factory_match.group(1), "path": path.relative_to(repository).as_posix(),
            "source_sha256": _sha(path.read_bytes()),
            "source_program_sha256": source_match.group(1),
            "canonical_name": row["factory"]["canonical"],
            "implementation_identity": "source-body-bound",
            "body_sha256": _sha(body.encode()),
            "binding_abi": binding_abi,
            "binding_abi_sha256": _sha(_encoded(binding_abi)),
            "output_abi": output_abi,
            "output_abi_sha256": _sha(_encoded(output_abi)),
        }
    return result


# Custom-adapter routes this generator recognizes. bit_effects's ABI is
# regex-scraped from its literal `b.get<T>("name")` text (see below); remap's,
# snow's and median's are declared explicitly by their frontend profile
# modules -- bind_remap builds its names at runtime and has no such literal
# text to scrape (see remap_profile.py's docstring for the full rationale);
# median's COULD be scraped like bit_effects's (every one of bind_median's
# reads is a literal call) but is declared explicitly anyway, to register
# exactly the way remap does.
_CUSTOM_ADAPTER_KEYS = frozenset({"classicNoisedeck/bitEffects:bitEffects", REMAP_KEY, SNOW_KEY, MEDIAN_KEY,
                                  CRT_ADAPTER_KEY, *f32_color_adapter_profile.KEYS})


def _median_custom_factory_route(repository: pathlib.Path, key: str) -> dict[str, Any]:
    source_path = repository / MEDIAN_CUSTOM_ADAPTER_SOURCE
    if source_path.is_symlink() or not source_path.is_file():
        raise CompatibilityError("custom factory source missing")
    source = source_path.read_text(encoding="utf-8")
    if not re.search(r"BoundKernel\s+bind_median\s*\([^)]*\)", source):
        raise CompatibilityError(f"{key}: custom factory identity missing")
    try:
        median_verify_custom_adapter_binding_abi(repository)
    except ValueError as error:
        raise CompatibilityError(f"{key}: {error}") from error
    calls = list(median_custom_adapter_binding_abi())
    # Dispatched bind pointer stays the generated `bind_filter_median_median`
    # symbol (now a one-line trampoline into bind_median, not the typed
    # kernel it used to be); `factory`/`canonical` name the real hand-written
    # function it trampolines to -- same split as remap's route above.
    emitted = "bind_" + key.replace("/", "_").replace(":", "_")
    return {
        "kind": "custom_adapter", "factory": MEDIAN_CUSTOM_ADAPTER_FACTORY,
        "emitted_factory": emitted, "source": source_path.relative_to(repository).as_posix(),
        "source_sha256": _sha(source_path.read_bytes()),
        "binding_abi": {
            "uniforms": [c for c in calls if c["cpp_type"] != "sampler2D"],
            "samplers": [{"name": c["name"], "cpp_type": "const Surface&", "source": "custom_adapter"}
                        for c in calls if c["cpp_type"] == "sampler2D"],
        },
        "output_abi": {"cardinality": 1, "cpp_type": "glsl::Vec4"},
    }


def _remap_custom_factory_route(repository: pathlib.Path, key: str) -> dict[str, Any]:
    source_path = repository / REMAP_CUSTOM_ADAPTER_SOURCE
    if source_path.is_symlink() or not source_path.is_file():
        raise CompatibilityError("custom factory source missing")
    source = source_path.read_text(encoding="utf-8")
    if not re.search(r"BoundKernel\s+bind_remap\s*\([^)]*\)", source):
        raise CompatibilityError(f"{key}: custom factory identity missing")
    try:
        remap_verify_custom_adapter_binding_abi(repository)
    except ValueError as error:
        raise CompatibilityError(f"{key}: {error}") from error
    calls = list(remap_custom_adapter_binding_abi())
    emitted = "bind_" + key.replace("/", "_").replace(":", "_")
    return {
        "kind": "custom_adapter", "factory": REMAP_CUSTOM_ADAPTER_FACTORY,
        "emitted_factory": emitted, "source": source_path.relative_to(repository).as_posix(),
        "source_sha256": _sha(source_path.read_bytes()),
        "binding_abi": {
            "uniforms": [c for c in calls if c["cpp_type"] != "sampler2D"],
            "samplers": [{"name": c["name"], "cpp_type": "const Surface&", "source": "custom_adapter"}
                        for c in calls if c["cpp_type"] == "sampler2D"],
        },
        "output_abi": {"cardinality": 1, "cpp_type": "glsl::Vec4"},
    }


def _snow_custom_factory_route(repository: pathlib.Path, key: str) -> dict[str, Any]:
    source_path = repository / SNOW_CUSTOM_ADAPTER_SOURCE
    if source_path.is_symlink() or not source_path.is_file():
        raise CompatibilityError("custom factory source missing")
    source = source_path.read_text(encoding="utf-8")
    if not re.search(r"BoundKernel\s+bind_snow\s*\([^)]*\)", source):
        raise CompatibilityError(f"{key}: custom factory identity missing")
    try:
        snow_verify_custom_adapter_binding_abi(repository)
    except ValueError as error:
        raise CompatibilityError(f"{key}: {error}") from error
    calls = list(snow_custom_adapter_binding_abi())
    emitted = "bind_" + key.replace("/", "_").replace(":", "_")
    return {
        "kind": "custom_adapter", "factory": SNOW_CUSTOM_ADAPTER_FACTORY,
        "emitted_factory": emitted, "source": source_path.relative_to(repository).as_posix(),
        "source_sha256": _sha(source_path.read_bytes()),
        "binding_abi": {
            "uniforms": [c for c in calls if c["cpp_type"] != "sampler2D"],
            "samplers": [{"name": c["name"], "cpp_type": "const Surface&", "source": "custom_adapter"}
                        for c in calls if c["cpp_type"] == "sampler2D"],
        },
        "output_abi": {"cardinality": 1, "cpp_type": "glsl::Vec4"},
    }


def _crt_custom_factory_route(repository: pathlib.Path, key: str) -> dict[str, Any]:
    source_path = repository / CRT_CUSTOM_ADAPTER_SOURCE
    if source_path.is_symlink() or not source_path.is_file():
        raise CompatibilityError("custom factory source missing")
    source = source_path.read_text(encoding="utf-8")
    if not re.search(r"BoundKernel\s+bind_current_crt\s*\([^)]*\)", source):
        raise CompatibilityError(f"{key}: custom factory identity missing")
    try:
        crt_verify_custom_adapter_binding_abi(repository)
    except ValueError as error:
        raise CompatibilityError(f"{key}: {error}") from error
    calls = list(crt_custom_adapter_binding_abi())
    emitted = "bind_" + key.replace("/", "_").replace(":", "_")
    return {
        "kind": "custom_adapter", "factory": CRT_CUSTOM_ADAPTER_FACTORY,
        "emitted_factory": emitted, "source": source_path.relative_to(repository).as_posix(),
        "source_sha256": _sha(source_path.read_bytes()),
        "binding_abi": {
            "uniforms": [c for c in calls if c["cpp_type"] != "sampler2D"],
            "samplers": [{"name": c["name"], "cpp_type": "const Surface&", "source": "custom_adapter"}
                        for c in calls if c["cpp_type"] == "sampler2D"],
        },
        "output_abi": {"cardinality": 1, "cpp_type": "glsl::Vec4"},
    }


def _f32_color_custom_factory_route(repository: pathlib.Path, key: str) -> dict[str, Any]:
    source_path = repository / f32_color_adapter_profile.CUSTOM_ADAPTER_SOURCE
    if source_path.is_symlink() or not source_path.is_file():
        raise CompatibilityError("custom factory source missing")
    source = source_path.read_text(encoding="utf-8")
    binder = f32_color_adapter_profile.bind_function(key)
    if not re.search(rf"BoundKernel\s+{binder}\s*\([^)]*\)", source):
        raise CompatibilityError(f"{key}: custom factory identity missing")
    try:
        f32_color_adapter_profile.verify_custom_adapter_binding_abi(repository, key)
    except ValueError as error:
        raise CompatibilityError(f"{key}: {error}") from error
    calls = list(f32_color_adapter_profile.custom_adapter_binding_abi(key))
    emitted = "bind_" + key.replace("/", "_").replace(":", "_")
    return {
        "kind": "custom_adapter", "factory": f32_color_adapter_profile.CUSTOM_ADAPTER_FACTORIES[key],
        "emitted_factory": emitted, "source": source_path.relative_to(repository).as_posix(),
        "source_sha256": _sha(source_path.read_bytes()),
        "binding_abi": {
            "uniforms": [c for c in calls if c["cpp_type"] != "sampler2D"],
            "samplers": [{"name": c["name"], "cpp_type": "const Surface&", "source": "custom_adapter"}
                        for c in calls if c["cpp_type"] == "sampler2D"],
        },
        "output_abi": {"cardinality": 1, "cpp_type": "glsl::Vec4"},
    }


def _custom_factory_route(repository: pathlib.Path, key: str) -> dict[str, Any]:
    if key not in _CUSTOM_ADAPTER_KEYS:
        raise CompatibilityError(f"unknown custom factory route: {key}")
    if key == REMAP_KEY:
        return _remap_custom_factory_route(repository, key)
    if key == SNOW_KEY:
        return _snow_custom_factory_route(repository, key)
    if key == CRT_ADAPTER_KEY:
        return _crt_custom_factory_route(repository, key)
    if key in f32_color_adapter_profile.KEYS:
        return _f32_color_custom_factory_route(repository, key)
    if key == MEDIAN_KEY:
        return _median_custom_factory_route(repository, key)
    source_path = repository / "src/effects/bit_effects.cpp"
    if source_path.is_symlink() or not source_path.is_file():
        raise CompatibilityError("custom factory source missing")
    source = source_path.read_text(encoding="utf-8")
    calls = []
    for match in re.finditer(r"b\.get<([^>]+)>\(\"([^\"]+)\"\)|b\.get_number\(\"([^\"]+)\"\)", source):
        cpp_type, typed_name, number_name = match.groups()
        calls.append({"name": typed_name or number_name,
                      "cpp_type": cpp_type or "double", "source": "custom_adapter"})
    if len(calls) != 20:
        raise CompatibilityError(f"{key}: custom factory binding ABI census drift")
    if not re.search(r"BoundKernel\s+bind_bit_effects\s*\([^)]*\)", source) \
            or not re.search(r"\bVec4&\s+\w+", source):
        raise CompatibilityError(f"{key}: custom factory identity/output ABI missing")
    emitted = "bind_" + key.replace("/", "_").replace(":", "_")
    return {
        "kind": "custom_adapter", "factory": "noisemaker::effects::bind_bit_effects",
        "emitted_factory": emitted, "source": source_path.relative_to(repository).as_posix(),
        "source_sha256": _sha(source_path.read_bytes()),
        "binding_abi": {"uniforms": calls, "samplers": []},
        "output_abi": {"cardinality": 1, "cpp_type": "glsl::Vec4"},
    }


def _factory_evidence(repository: pathlib.Path, typed_rows: dict[str, dict[str, Any]],
                     rows: dict[str, dict[str, Any]]) -> dict[str, Any]:
    selected: dict[str, dict[str, Any]] = {}
    for key in sorted(rows):
        if key in SCATTER_KEYS:
            continue
        if key == mesh_render_contract.KEY:
            mesh_render_contract.validate_row(rows[key], repository)
            selected[key] = rows[key]["factory"]
            continue
        typed = typed_rows.get(key)
        if not isinstance(typed, dict) or not isinstance(typed.get("factory_route"), dict):
            raise CompatibilityError(f"{key}: selected factory evidence missing")
        route = typed["factory_route"]
        if route.get("kind") == "custom_adapter":
            expected_route = _custom_factory_route(repository, key)
            if route != expected_route:
                raise CompatibilityError(f"{key}: typed custom factory route drift")
        elif route.get("kind") == "typed_emitter":
            source = repository / str(route.get("source", ""))
            if source.is_symlink() or not source.is_file() or _sha(source.read_bytes()) != route.get("source_sha256"):
                raise CompatibilityError(f"{key}: typed factory source drift")
        else:
            raise CompatibilityError(f"{key}: unknown selected factory route")
        selected[key] = {"canonical": typed.get("factory"),
                         "emitted_factory": typed.get("emitted_factory"), "route": route}
    return {"selected": selected, "legacy": _legacy_factories(repository, rows)}


def generate(*, cpu_root: pathlib.Path, shader_git: pathlib.Path, repository: pathlib.Path = ROOT) -> dict[str, Any]:
    cpu_root = cpu_root.resolve(); shader_git = shader_git.resolve(); repository = repository.resolve()
    authority = _authority(cpu_root, shader_git)
    corpus = check_corpus.validate_corpus(repository)
    # The corpus/pending closure is re-derived from the live authority here, so
    # every regeneration proves pending.json still names exactly the authority's
    # programs, sources and effect projections.
    try:
        corpus_ratchet.verify_authority(repository, cpu_root, shader_git)
    except ValueError as error:
        raise CompatibilityError(f"corpus ratchet authority derivation failed: {error}") from error
    corpus_root = check_corpus._corpus_root(repository)
    manifest = check_corpus._load_json(corpus_root / "manifest.json", "manifest")
    entries = check_corpus._validate_manifest(manifest)
    corpus_keys = {item["program_key"] for item in entries}
    if mesh_render_contract.KEY in corpus_keys:
        mesh_render_contract.authenticate_authority(cpu_root, shader_git)
    authenticated_typed = _authenticated_typed_manifest(repository)
    typed_rows = _typed_manifest(repository, authenticated_typed, corpus_keys)
    metadata = check_corpus._load_json(corpus_root / "metadata.json", "metadata")
    defines_by_key = {
        key: check_semantics._metadata_defaults(metadata, key)
        for key in typed_rows
    }
    effect_records = _node_effect_records(cpu_root)
    effects = {item["id"]: item for item in effect_records}
    contract_documents: list[dict[str, Any]] = []
    source_rows: list[dict[str, Any]] = []
    scatter_extent: dict[str, Any] | None = None
    for entry in entries:
        key = entry["program_key"]
        effect = effects.get(entry["effect_id"])
        if effect is None:
            raise CompatibilityError(f"{key}: authority effect missing")
        current_pass = _authority_passes(effect, key)[0]
        old = (corpus_root / entry["source"]).read_bytes()
        new = _git_blob(shader_git, UPSTREAM_REVISION, _shader_path(entry))
        if key == mesh_render_contract.KEY:
            mesh_render_contract.authenticate_fragment(old, metadata["effects"][entry["effect_id"]])
            if new != old:
                raise CompatibilityError("mesh whole-pass source identity drift")
            source_rows.append(mesh_render_contract.compatibility_row(repository))
        elif key == SCATTER_KEY:
            scatter_row = _scatter_source_entry(entry, effect, old, new)
            scatter_extent = scatter_row["output_abi"]["extent"]
            source_rows.append(scatter_row)
        elif key in SCATTER_CONTRACT_KEYS:
            contract = _SCATTER_CONTRACTS[key]
            contract_row = _scatter_source_entry(entry, effect, old, new, contract)
            source_rows.append(contract_row)
            contract_documents.append(_scatter_contract_document(contract, contract_row, effect, current_pass))
        else:
            source_rows.append(_program_entry(repository, typed_rows, defines_by_key.get(key, {}), effect, entry, old, new))
    by_key = {item["program_key"]: item for item in source_rows}
    if len(by_key) != len(entries) or set(by_key) != corpus_keys or SCATTER_KEY not in by_key \
            or set(SCATTER_CONTRACT_KEYS) - set(by_key):
        raise CompatibilityError("corpus source closure cardinality drift")
    fragment_unique = [item for item in source_rows if item["program_key"] not in SCATTER_KEYS]
    if len(fragment_unique) != len(entries) - len(SCATTER_KEYS):
        raise CompatibilityError("fragment unique census drift")
    factory_evidence = _factory_evidence(repository, typed_rows, by_key)
    legacy_factories = factory_evidence["legacy"]
    duplicate_keys = sorted(legacy_factories)
    if duplicate_keys != ["filter/invert:inv", "synth/solid:solid"]:
        raise CompatibilityError("legacy factory census drift")
    fragment_rows = list(fragment_unique)
    for key in duplicate_keys:
        duplicate = json.loads(json.dumps(by_key[key]))
        duplicate["row_kind"] = "legacy_duplicate"
        duplicate["factory"]["legacy_public"] = legacy_factories[key]["name"]
        duplicate["factory"]["legacy"] = legacy_factories[key]
        fragment_rows.append(duplicate)
    for item in fragment_rows:
        item.setdefault("row_kind", "canonical")
    if len(fragment_rows) != len(fragment_unique) + len(duplicate_keys):
        raise CompatibilityError("fragment row census drift")
    # Every reference pass gets one and only one status.  The source corpus is
    # the executable fragment closure; the remaining authority passes are
    # explicit missing rows, never silently omitted.
    reference_passes: list[dict[str, Any]] = []
    seen_pass_keys: Counter[str] = Counter()
    for effect in effect_records:
        for index, current_pass in enumerate(effect.get("passes", [])):
            key = f"{effect['id']}:{current_pass['program']}"
            seen_pass_keys[key] += 1
            if key == SCATTER_KEY:
                status, reasons = "scatter", [{"code": "explicit_scatter_adapter", "detail": "filter/wormhole:deposit"}]
            elif key in SCATTER_CONTRACT_KEYS:
                status, reasons = "scatter", [{"code": "explicit_scatter_adapter", "detail": key}]
            elif key in by_key:
                status, reasons = by_key[key]["status"], by_key[key]["reasons"]
            else:
                status, reasons = "missing", [{"code": "missing_backend_program", "detail": key}]
            reference_passes.append({"effect_id": effect["id"], "pass_index": index, "pass_name": current_pass.get("name"),
                                     "program_key": key, "status": status, "reasons": reasons,
                                     "authority_pass": _authority_pass(current_pass)})
    authority_program_keys = _authority_program_keys(repository)
    if (len(reference_passes) != sum(len(effect.get("passes", [])) for effect in effect_records)
            or set(seen_pass_keys) != authority_program_keys):
        raise CompatibilityError("reference pass status cardinality drift")
    scatter = by_key[SCATTER_KEY]
    scatter_contract = {
        "program_key": SCATTER_KEY, "status": "registered", "adapter": "noisemaker::scatter::wormhole::adapter",
        "registry": "noisemaker::scatter::resolve_scatter_adapter", "draw_mode": "points", "count": "input",
        "input_texture": "inputTex", "destination_mutation": "in_place_accumulate",
        "uniforms": [{"name": name, "cpp_type": "double", "source": "effect_parameter"}
                     for name in ("kink", "stride", "rotation", "wrap")],
        "binding_abi": {"uniforms": [{"name": name, "cpp_type": "double", "source": "effect_parameter"}
                                       for name in ("kink", "stride", "rotation", "wrap")],
                        "samplers": []},
        "output_route": "wormhole_accum", "blend": True,
        "source": scatter["source"], "old_raw_sha256": scatter["old_raw_sha256"],
        "new_raw_sha256": scatter["new_raw_sha256"], "source_classification": scatter["source_classification"],
        "output_abi": scatter["output_abi"], "dimensionality": scatter["dimensionality"],
        "reasons": [],
    }
    classifications = Counter(item["source_classification"] for item in source_rows)
    incompatible_keys = sorted(item["program_key"] for item in source_rows if item["source_classification"] == "incompatible")
    document = {
        "schema": "noisemaker-cpp.backend-compatibility.v1",
        "corpus_revision": CORPUS_REVISION,
        "authority": authority,
        "counts": {
            "definitions": len(effect_records), "reference_passes": len(reference_passes),
            "reference_program_keys": len(seen_pass_keys), "fragment_rows": len(fragment_rows),
            "unique_fragment_keys": len(fragment_unique), "duplicate_fragment_keys": duplicate_keys,
            "raw_exact": classifications["raw_exact"], "semantic_exact": classifications["semantic_exact"],
            "incompatible": classifications["incompatible"], "incompatible_keys": incompatible_keys,
            "status_compatible": sum(item["status"] == "compatible" for item in fragment_unique),
            "status_incompatible": sum(item["status"] == "incompatible" for item in fragment_unique),
            "registered_scatter_contracts": len(contract_documents),
        },
        "fragments": fragment_rows,
        "canonical_programs": sorted(fragment_unique, key=lambda item: item["program_key"]),
        "reference_passes": reference_passes,
        "reference_key_closure": sorted(seen_pass_keys),
        "scatter": scatter_contract,
        "scatter_contracts": sorted(contract_documents, key=lambda item: item["program_key"]),
    }
    validate_document(document, expected_source_hashes={
        item["program_key"]: item["new_raw_sha256"] for item in source_rows
    }, repository=repository, factory_evidence=factory_evidence,
    expected_scatter_extent=scatter_extent)
    return document


def _authority_program_keys(repository: pathlib.Path) -> set[str]:
    """The authority program key set recorded by the corpus ratchet (pending.json)."""
    root = check_corpus._corpus_root(repository)
    document = corpus_ratchet.load_pending(root)
    return {item["program_key"] for item in document["authority"]["programs"]}


def _encoded(document: dict[str, Any]) -> bytes:
    return (json.dumps(document, indent=2) + "\n").encode()


_SHA256 = re.compile(r"^[0-9a-f]{64}$")
_BINDING_SOURCES = frozenset({
    "effect_parameter", "pass_literal", "pass_derived",
    "reserved_runtime_state", "resource", "external_texture",
})


def _validate_sampler_sources(samplers: Any, inputs: Any) -> None:
    if not isinstance(samplers, list) or not isinstance(inputs, dict):
        raise CompatibilityError("sampler ABI route is invalid")
    names: set[str] = set()
    for sampler in samplers:
        if (not isinstance(sampler, dict)
                or set(sampler) != {"name", "type", "cpp_type", "source", "resource"}
                or not isinstance(sampler["name"], str) or not sampler["name"]
                or sampler["name"] in names or sampler["type"] != "sampler2D"
                or sampler["cpp_type"] != "const Surface&"):
            raise CompatibilityError("sampler ABI route is invalid")
        name = sampler["name"]
        names.add(name)
        if sampler["source"] == "transparent_black":
            valid = name not in inputs and sampler["resource"] is None
        else:
            valid = (sampler["source"] == "resource" and name in inputs
                     and isinstance(sampler["resource"], str) and bool(sampler["resource"])
                     and sampler["resource"] == inputs[name])
        if not valid:
            raise CompatibilityError("sampler ABI route is invalid")


def validate_document(document: dict[str, Any], *, expected_source_hashes: dict[str, str] | None = None,
                      repository: pathlib.Path = ROOT,
                      factory_evidence: dict[str, Any] | None = None,
                      expected_scatter_extent: dict[str, Any] | None = None) -> None:
    """Validate persisted admission evidence, failing closed on edits."""
    if document.get("schema") != "noisemaker-cpp.backend-compatibility.v1":
        raise CompatibilityError("backend compatibility schema mismatch")
    counts = document.get("counts")
    fragments = document.get("fragments")
    canonical = document.get("canonical_programs")
    references = document.get("reference_passes")
    scatter = document.get("scatter")
    if not isinstance(counts, dict) or not isinstance(fragments, list) or not isinstance(canonical, list) \
            or not isinstance(references, list) or not isinstance(scatter, dict):
        raise CompatibilityError("backend compatibility sections are malformed")
    corpus_programs = check_corpus._validate_manifest(check_corpus._load_json(
        check_corpus._corpus_root(repository) / "manifest.json", "manifest"))
    expected_canonical = {entry["program_key"] for entry in corpus_programs} - SCATTER_KEYS
    canonical_keys = [item.get("program_key") for item in canonical]
    if len(canonical) != len(expected_canonical) or set(canonical_keys) != expected_canonical \
            or len(fragments) != len(canonical) + 2:
        raise CompatibilityError("backend compatibility census cardinality drift")
    if len(set(canonical_keys)) != len(canonical_keys) or any(not isinstance(key, str) for key in canonical_keys):
        raise CompatibilityError("forged or duplicate canonical program key")
    if scatter.get("program_key") != SCATTER_KEY or scatter.get("status") != "registered":
        raise CompatibilityError("scatter registration missing or forged")
    contracts = document.get("scatter_contracts")
    if not isinstance(contracts, list) or len(contracts) != len(SCATTER_CONTRACT_KEYS) \
            or {item.get("program_key") for item in contracts} != set(SCATTER_CONTRACT_KEYS) \
            or any(item.get("status") != "registered"
                   or item.get("adapter") != _SCATTER_CONTRACTS.get(item.get("program_key"), {}).get("adapter")
                   for item in contracts):
        raise CompatibilityError("particle-family scatter contract registration missing or forged")
    metadata = check_corpus._load_json(check_corpus._corpus_root(repository) / "metadata.json", "metadata")
    for item in contracts:
        key = item["program_key"]
        registered = _SCATTER_CONTRACTS[key]
        if "pass_sha256" not in registered:
            continue
        if item.get("uniforms") != registered["uniforms"]:
            raise CompatibilityError(f"{key}: scatter pose uniform contract differs from authority")
        effect = metadata["effects"].get(key.split(":", 1)[0])
        if not isinstance(effect, dict):
            raise CompatibilityError(f"{key}: scatter effect metadata missing")
        if item.get("pass_sha256") != registered["pass_sha256"] \
                or item.get("pass_bindings") != _render_scatter_bindings(effect, key):
            raise CompatibilityError(f"{key}: ordered scatter pass bindings differ from authority")
    if not references or any(not isinstance(item, dict) for item in references):
        raise CompatibilityError("reference pass status closure drift")
    allowed_statuses = {"compatible", "incompatible", "missing", "scatter"}
    reference_keys = document.get("reference_key_closure")
    if not isinstance(reference_keys, list) or set(reference_keys) != _authority_program_keys(repository) \
            or sorted(set(reference_keys)) != reference_keys:
        raise CompatibilityError("reference key closure missing or forged")
    if {item.get("program_key") for item in references} != set(reference_keys):
        raise CompatibilityError("reference key membership drift")
    for item in references:
        if not isinstance(item.get("effect_id"), str) or not isinstance(item.get("pass_index"), int) \
                or item["pass_index"] < 0 or not isinstance(item.get("pass_name"), str):
            raise CompatibilityError("reference pass identity malformed")
        if item.get("status") not in allowed_statuses or not isinstance(item.get("program_key"), str):
            raise CompatibilityError("unknown reference pass status or key")
        if not isinstance(item.get("reasons"), list):
            raise CompatibilityError("reference pass reasons malformed")
        authority_pass = item.get("authority_pass")
        required_authority = {"blend", "inputs", "name", "outputs", "repeat", "uniforms"}
        if (not isinstance(authority_pass, dict)
                or not required_authority.issubset(authority_pass)
                or not set(authority_pass).issubset(required_authority | {"defines", "viewport"})):
            raise CompatibilityError("reference authority pass metadata malformed")
        if not isinstance(authority_pass["name"], str) or not isinstance(authority_pass["inputs"], dict) or not isinstance(authority_pass["outputs"], dict) or not isinstance(authority_pass["uniforms"], dict):
            raise CompatibilityError("reference authority pass shape malformed")
        if not isinstance(authority_pass["blend"], (bool, list)) or (isinstance(authority_pass["blend"], list) and (len(authority_pass["blend"]) != 2 or any(not isinstance(item, str) for item in authority_pass["blend"]))):
            raise CompatibilityError("reference authority blend malformed")
        if authority_pass["repeat"] is not None and ((isinstance(authority_pass["repeat"], str) and not authority_pass["repeat"]) or (not isinstance(authority_pass["repeat"], (int, str)) or isinstance(authority_pass["repeat"], bool) or (isinstance(authority_pass["repeat"], int) and authority_pass["repeat"] < 0))):
            raise CompatibilityError("reference authority repeat malformed")
        if "defines" in authority_pass and (not isinstance(authority_pass["defines"], dict)
                or not authority_pass["defines"]
                or any(not isinstance(name, str) or not name or isinstance(value, bool)
                       or not isinstance(value, int)
                       for name, value in authority_pass["defines"].items())):
            raise CompatibilityError("reference authority defines malformed")
        if "viewport" in authority_pass and (not isinstance(authority_pass["viewport"], dict)
                or not authority_pass["viewport"]
                or not set(authority_pass["viewport"]).issubset({"width", "height"})):
            raise CompatibilityError("reference authority viewport malformed")
        for reason in item["reasons"]:
            if not isinstance(reason, dict) or not isinstance(reason.get("code"), str) \
                    or not isinstance(reason.get("detail"), str):
                raise CompatibilityError("reference pass reason malformed")
        key = item["program_key"]
        if key in canonical_keys:
            expected_status = next(row["status"] for row in canonical if row["program_key"] == key)
            expected_reasons = next(row["reasons"] for row in canonical if row["program_key"] == key)
        elif key == SCATTER_KEY:
            expected_status = "scatter"
            expected_reasons = [{"code": "explicit_scatter_adapter", "detail": SCATTER_KEY}]
        elif key in SCATTER_CONTRACT_KEYS:
            expected_status = "scatter"
            expected_reasons = [{"code": "explicit_scatter_adapter", "detail": key}]
        else:
            expected_status = "missing"
            expected_reasons = [{"code": "missing_backend_program", "detail": key}]
        if item["status"] != expected_status or item["reasons"] != expected_reasons:
            raise CompatibilityError("reference pass status/reason is not recomputed closure")
    fragment_keys = [item.get("program_key") for item in fragments]
    if set(fragment_keys) != set(canonical_keys) or len(fragment_keys) != len(canonical_keys) + 2:
        raise CompatibilityError("fragment row closure drift")
    if any(not isinstance(item, dict) or item.get("program_key") not in set(canonical_keys)
           or item.get("row_kind") not in {"canonical", "legacy_duplicate"}
           for item in fragments):
        raise CompatibilityError("fragment row contents malformed")
    duplicate_fragment_keys = sorted(item.get("program_key") for item in fragments
                                     if item.get("row_kind") == "legacy_duplicate")
    if duplicate_fragment_keys != sorted(counts.get("duplicate_fragment_keys", [])) \
            or sorted(counts.get("duplicate_fragment_keys", [])) != ["filter/invert:inv", "synth/solid:solid"]:
        raise CompatibilityError("legacy duplicate row evidence drift")
    canonical_by_key = {row["program_key"]: row for row in canonical}
    for row in fragments:
        if row.get("row_kind") != "legacy_duplicate":
            continue
        canonical_row = canonical_by_key.get(row.get("program_key"))
        if canonical_row is None or _canonical_row_projection(row) != _canonical_row_projection(canonical_row):
            raise CompatibilityError("legacy duplicate differs from canonical row")
    if factory_evidence is None:
        typed_manifest = _authenticated_typed_manifest(repository)
        typed_programs = typed_manifest.get("programs")
        if not isinstance(typed_programs, list):
            raise CompatibilityError("authenticated typed factory evidence missing")
        typed_rows = {item.get("program_key"): item for item in typed_programs if isinstance(item, dict)}
        factory_evidence = _factory_evidence(
            repository, typed_rows, {row.get("program_key"): row for row in canonical})
    selected_evidence = factory_evidence.get("selected") if isinstance(factory_evidence, dict) else None
    legacy_evidence = factory_evidence.get("legacy") if isinstance(factory_evidence, dict) else None
    if not isinstance(selected_evidence, dict) or not isinstance(legacy_evidence, dict):
        raise CompatibilityError("authenticated factory evidence missing")
    for row in canonical:
        if row.get("program_key") == mesh_render_contract.KEY:
            try:
                mesh_render_contract.validate_row(row, repository)
            except ValueError as error:
                raise CompatibilityError(str(error)) from error
            continue
        if not isinstance(row, dict) or row.get("status") not in {"compatible", "incompatible"} \
                or not isinstance(row.get("source"), str) \
                or not _SHA256.fullmatch(str(row.get("old_raw_sha256", ""))) \
                or not _SHA256.fullmatch(str(row.get("new_raw_sha256", ""))):
            raise CompatibilityError("source hash drift or malformed source row")
        if not row["source"].startswith("sources/") or ".." in pathlib.PurePosixPath(row["source"]).parts:
            raise CompatibilityError("source path escapes authenticated corpus")
        if expected_source_hashes is not None and row["new_raw_sha256"] != expected_source_hashes.get(row["program_key"]):
            raise CompatibilityError("source object drift")
        semantic = row.get("semantic")
        if not isinstance(semantic, dict) or not _SHA256.fullmatch(str(semantic.get("old_token_sha256", ""))) \
                or not _SHA256.fullmatch(str(semantic.get("old_typed_ir_sha256", ""))):
            raise CompatibilityError("semantic evidence malformed")
        if row.get("source_classification") == "semantic_exact":
            if not _SHA256.fullmatch(str(semantic.get("new_token_sha256", ""))) \
                    or not _SHA256.fullmatch(str(semantic.get("new_typed_ir_sha256", ""))) \
                    or semantic["new_token_sha256"] != semantic["old_token_sha256"] \
                    or semantic["new_typed_ir_sha256"] != semantic["old_typed_ir_sha256"]:
                raise CompatibilityError("semantic equality evidence incomplete")
        reasons = row.get("reasons")
        if not isinstance(reasons, list) or (row.get("status") == "compatible" and reasons) \
                or (row.get("status") != "compatible" and not reasons):
            raise CompatibilityError("status/reason admission mismatch")
        if any(not isinstance(reason, dict) or not isinstance(reason.get("code"), str)
               or not isinstance(reason.get("detail"), str) for reason in reasons):
            raise CompatibilityError("fragment reason malformed")
        if not isinstance(row.get("uniforms"), list) or not isinstance(row.get("samplers"), list):
            raise CompatibilityError("binding ABI malformed")
        # A non-image dimensionality (volume/loop domains) or an unsupported draw
        # mode is admissible evidence only as an incompatible row that names it.
        if not isinstance(row.get("dimensionality"), str) or not isinstance(row.get("draw_mode"), str):
            raise CompatibilityError("unsupported draw mode or dimensionality")
        if row.get("dimensionality") not in SUPPORTED_DOMAINS and (
                row.get("status") != "incompatible" or {"code": "unsupported_dimensionality",
                                                       "detail": row["dimensionality"]} not in row["reasons"]):
            raise CompatibilityError("unsupported draw mode or dimensionality")
        if row.get("draw_mode") not in SUPPORTED_DRAW_MODES and (
                row.get("status") != "incompatible" or {"code": "unsupported_draw_mode",
                                                       "detail": row["draw_mode"]} not in row["reasons"]):
            raise CompatibilityError("unsupported draw mode or dimensionality")
        if row.get("status") == "compatible":
            authority = row.get("authority_pass")
            _validate_sampler_sources(row["samplers"], authority.get("inputs") if isinstance(authority, dict) else None)
            for binding in row.get("binding_outputs", []):
                reference = next((item for item in references
                                  if item["program_key"] == row["program_key"]
                                  and item["pass_index"] == binding.get("pass_index")
                                  and item["pass_name"] == binding.get("pass_name")), None)
                if reference is None:
                    raise CompatibilityError("sampler binding pass is missing")
                _validate_sampler_sources(binding.get("samplers"), reference["authority_pass"]["inputs"])
        for binding in row["uniforms"]:
            if not isinstance(binding, dict):
                raise CompatibilityError("unclassified binding in ABI")
            # Unclassified bindings must name their incompatible-row reason.
            if binding.get("source") not in _BINDING_SOURCES and (
                    binding.get("source") is not None or row.get("status") != "incompatible"
                    or {"code": "unclassified_binding", "detail": binding.get("name")} not in reasons):
                raise CompatibilityError("unclassified binding in ABI")
        for binding in row["samplers"]:
            if not isinstance(binding, dict) or (binding.get("source") not in _BINDING_SOURCES | {"transparent_black"}
                    and (binding.get("source") is not None or row.get("status") != "incompatible"
                         or {"code": "unclassified_binding", "detail": binding.get("name")} not in reasons)):
                raise CompatibilityError("unclassified binding in ABI")
        output_abi = row.get("output_abi")
        outputs = row.get("outputs")
        if not isinstance(output_abi, dict) or not isinstance(outputs, list) \
                or output_abi.get("cardinality") != len(outputs) \
                or output_abi.get("canonical_slots") != list(range(len(outputs))) \
                or output_abi.get("physical_names") != [item.get("physical_name") for item in outputs] \
                or output_abi.get("logical_routes") != [item.get("logical_route") for item in outputs]:
            raise CompatibilityError("output ABI mismatch")
        extent = output_abi.get("extent")
        if not isinstance(extent, dict) or set(extent) != {"width", "height", "format"}:
            raise CompatibilityError("output extent ABI malformed")
        factory = row.get("factory")
        if not isinstance(factory, dict) or not isinstance(factory.get("canonical"), str) \
                or not _SHA256.fullmatch(str(factory.get("typed_manifest_output_sha256", ""))):
            raise CompatibilityError("factory authentication missing")
        route = factory.get("route")
        if not isinstance(route, dict) or route.get("factory") != factory.get("canonical") \
                or route.get("kind") not in {"typed_emitter", "custom_adapter"} \
                or not isinstance(route.get("source"), str) \
                or not _SHA256.fullmatch(str(route.get("source_sha256", ""))):
            raise CompatibilityError("factory route authentication missing")
        route_path = repository / route["source"]
        if route_path.is_symlink() or not route_path.is_file() or _sha(route_path.read_bytes()) != route["source_sha256"]:
            raise CompatibilityError("factory implementation source drift")
        expected_factory = selected_evidence.get(row["program_key"])
        if not isinstance(expected_factory, dict) \
                or factory.get("canonical") != expected_factory.get("canonical") \
                or factory.get("emitted_factory") != expected_factory.get("emitted_factory") \
                or route != expected_factory.get("route"):
            raise CompatibilityError("selected factory evidence drift")
        if not _SHA256.fullmatch(str(row.get("typed_abi_sha256", ""))):
            raise CompatibilityError("typed emitter ABI evidence missing")
    for row in fragments:
        if row.get("row_kind") != "legacy_duplicate":
            continue
        factory = row.get("factory")
        legacy = factory.get("legacy") if isinstance(factory, dict) else None
        expected_legacy = legacy_evidence.get(row.get("program_key"))
        if not isinstance(legacy, dict) or not isinstance(expected_legacy, dict) \
                or legacy != expected_legacy \
                or legacy.get("canonical_name") != factory.get("canonical") \
                or factory.get("legacy_public") != expected_legacy.get("name"):
            raise CompatibilityError("legacy factory equivalence evidence missing")
    if not isinstance(scatter.get("source"), str) or not scatter["source"].startswith("sources/") \
            or ".." in pathlib.PurePosixPath(scatter["source"]).parts \
            or not _SHA256.fullmatch(str(scatter.get("old_raw_sha256", ""))) \
            or not _SHA256.fullmatch(str(scatter.get("new_raw_sha256", ""))) \
            or scatter.get("source_classification") not in {"raw_exact", "semantic_exact", "incompatible"} \
            or not isinstance(scatter.get("binding_abi"), dict) \
            or not isinstance(scatter.get("output_abi"), dict):
        raise CompatibilityError("scatter evidence bundle incomplete")
    if expected_source_hashes is not None and scatter["new_raw_sha256"] != expected_source_hashes.get(SCATTER_KEY):
        raise CompatibilityError("scatter source object drift")
    scatter_output = scatter["output_abi"]
    if scatter_output.get("cardinality") != 1 \
            or scatter_output.get("physical_names") != ["fragColor"] \
            or scatter_output.get("logical_routes") != ["wormhole_accum"] \
            or scatter_output.get("canonical_slots") != [0]:
        raise CompatibilityError("scatter output ABI mismatch")
    extent = scatter_output.get("extent")
    if not isinstance(extent, dict) or set(extent) != {"width", "height", "format"} \
            or not all(isinstance(extent[key], str) for key in ("width", "height", "format")):
        raise CompatibilityError("scatter output extent ABI malformed")
    if expected_scatter_extent is not None and extent != expected_scatter_extent:
        raise CompatibilityError("scatter output extent differs from authenticated effect texture")
    expected_scatter_bindings = [{"name": name, "cpp_type": "double", "source": "effect_parameter"}
                                 for name in ("kink", "stride", "rotation", "wrap")]
    if scatter.get("adapter") != "noisemaker::scatter::wormhole::adapter" \
            or scatter.get("registry") != "noisemaker::scatter::resolve_scatter_adapter" \
            or scatter.get("draw_mode") != "points" or scatter.get("dimensionality") != "image" \
            or scatter.get("count") != "input" or scatter.get("input_texture") != "inputTex" \
            or scatter.get("destination_mutation") != "in_place_accumulate" \
            or scatter.get("blend") is not True \
            or scatter.get("binding_abi") != {"uniforms": expected_scatter_bindings, "samplers": []} \
            or scatter.get("uniforms") != expected_scatter_bindings:
        raise CompatibilityError("scatter adapter contract forged")
    expected_counts = {
        "fragment_rows": len(fragments), "unique_fragment_keys": len(canonical),
        "reference_passes": len(references),
        "incompatible_keys": sorted(row["program_key"] for row in canonical
                                     if row.get("source_classification") == "incompatible"),
    }
    for name, value in expected_counts.items():
        if counts.get(name) != value:
            raise CompatibilityError(f"backend compatibility count drift: {name}")


def write(*, cpu_root: pathlib.Path, shader_git: pathlib.Path, repository: pathlib.Path = ROOT) -> None:
    data = _encoded(generate(cpu_root=cpu_root, shader_git=shader_git, repository=repository))
    target = repository / OUTPUT.relative_to(ROOT)
    target.parent.mkdir(parents=True, exist_ok=True)
    target.write_bytes(data)
    (repository / mesh_render_contract.HEADER).write_bytes(mesh_render_contract.render_header(repository))


def check(*, cpu_root: pathlib.Path, shader_git: pathlib.Path, repository: pathlib.Path = ROOT) -> None:
    target = repository / OUTPUT.relative_to(ROOT)
    # Materialize the regenerated candidate in the system temporary area so a
    # failed check cannot mutate the checkout or leave a generated candidate in
    # the repository. Only the byte comparison is authoritative.
    expected = _encoded(generate(cpu_root=cpu_root, shader_git=shader_git, repository=repository))
    if (repository / mesh_render_contract.HEADER).read_bytes() != mesh_render_contract.render_header(repository):
        raise CompatibilityError("mesh whole-pass generated contract drift")
    with tempfile.TemporaryDirectory(prefix="noisemaker-backend-compat-") as directory:
        candidate = pathlib.Path(directory) / "backend_compatibility.json"
        candidate.write_bytes(expected)
        if not target.is_file() or target.read_bytes() != candidate.read_bytes():
            raise CompatibilityError(f"backend compatibility manifest drift: {target}")


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--cpu-root", type=pathlib.Path, required=True)
    parser.add_argument("--shader-git", type=pathlib.Path, required=True)
    parser.add_argument("--write", action="store_true")
    parser.add_argument("--check", action="store_true")
    args = parser.parse_args(argv)
    if args.write and args.check:
        parser.error("--write and --check are mutually exclusive")
    if not args.write and not args.check:
        parser.error("one of --write or --check is required")
    # Lead every run with its inputs so a check receipt names the exact
    # materialization it authenticated, even when a stage crashes.
    print(f"backend-compatibility check: cpu-root={args.cpu_root} shader-git={args.shader_git}")
    try:
        if args.write:
            write(cpu_root=args.cpu_root, shader_git=args.shader_git)
        else:
            check(cpu_root=args.cpu_root, shader_git=args.shader_git)
    except (CompatibilityError, ValueError, OSError) as error:
        print(f"error: {error}")
        return 1
    except Exception as error:  # report any other crash instead of an empty receipt
        print(f"error: {type(error).__name__}: {error}")
        return 1
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
