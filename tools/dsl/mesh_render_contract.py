"""Exact source and binding contract for the CPU mesh whole-pass route."""

from __future__ import annotations

import argparse
import hashlib
import json
import pathlib
import subprocess

ROOT = pathlib.Path(__file__).resolve().parents[2]
KEY = "render/meshRender:render"
FACTORY = "noisemaker::effects::render_triangles"
NATIVE_SOURCE = "src/effects/mesh_render.cpp"
HEADER = "include/noisemaker/effects/mesh_render_contract.hpp"
CPU_SOURCE = "src/effects/cpu/mesh-render.js"
CPU_SHA256 = "39da314998f7e51c5bb30b1b703c6e07b9e613a2dd4fdbec9ce002dddf9d1442"
REVISION = "74aae7c5dd3a641a74131651a82104897d57e2dc"
UPSTREAM = {
    "definition.js": "701f21e407e2e21bd7de96e28f5112c2f21e83ca150e7ac1f2e81de4269cdfe8",
    "glsl/render.vert": "eee8c7eb141d7934acfed84cf81bf3d56a1f6a6631f835c72ee27f7135a586ab",
    "glsl/render.frag": "38fbad500bdb2d7f78bb29185ab22a19f895b5bb28c8984db666a420efc3b39c",
}
EFFECT_SHA256 = "fc7e95b5e5906f45567aa4d4b414684e00b40b7c969c1de0b340914c043b6a1b"
FRAGMENT_BYTES = 2305
PASS_UNIFORM_ORDER = (
    "meshScale", "meshOffset", "rotation", "translation", "zoom",
    "lightDirection", "diffuseColor", "diffuseIntensity", "specularColor",
    "specularIntensity", "shininess", "ambientColor", "rimIntensity",
    "rimPower", "meshColor", "wireframe")
LEGACY_UNIFORM_ORDER = (
    "meshScale", "meshOffsetX", "meshOffsetY", "meshOffsetZ", "rotateX", "rotateY", "rotateZ",
    "viewScale", "posX", "posY", "lightDirection", "diffuseColor", "diffuseIntensity",
    "specularColor", "specularIntensity", "shininess", "ambientColor", "rimIntensity",
    "rimPower", "meshColor", "wireframe")


def digest(raw: bytes) -> str:
    return hashlib.sha256(raw).hexdigest()


def canonical(value) -> bytes:
    return json.dumps(value, sort_keys=True, separators=(",", ":")).encode()


def authenticate_fragment(raw: bytes, effect: dict) -> None:
    if digest(raw) != UPSTREAM["glsl/render.frag"] or len(raw) != FRAGMENT_BYTES:
        raise ValueError("mesh whole-pass fragment source drift")
    if digest(canonical(effect)) != EFFECT_SHA256:
        raise ValueError("mesh whole-pass effect contract drift")


def authenticate_authority(cpu_root: pathlib.Path, shader_git: pathlib.Path) -> None:
    source = cpu_root / CPU_SOURCE
    if source.is_symlink() or digest(source.read_bytes()) != CPU_SHA256:
        raise ValueError("mesh CPU adapter source drift")
    git = None
    try:
        git = subprocess.run(["git", "-C", str(shader_git), "rev-parse", "--verify",
                              f"{REVISION}^{{commit}}"], check=True,
                             stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    except (OSError, subprocess.CalledProcessError):
        git = None
    for name, expected in UPSTREAM.items():
        if git is not None:
            raw = subprocess.check_output([
                "git", "-C", str(shader_git), "show",
                f"{REVISION}:shaders/effects/render/meshRender/{name}"])
        else:
            # Shallow or archive-materialized shader checkouts cannot serve
            # the pinned revision; authenticate the same bytes from the tree.
            path = shader_git / "shaders/effects/render/meshRender" / name
            if path.is_symlink() or not path.is_file():
                raise ValueError(f"mesh upstream geometry source missing: {name}")
            raw = path.read_bytes()
        if digest(raw) != expected:
            raise ValueError(f"mesh upstream geometry source drift: {name}")


def compatibility_row(repository: pathlib.Path = ROOT) -> dict:
    from tools.glslcpp import check_corpus
    root = check_corpus._corpus_root(repository)
    effect = json.loads((root / "metadata.json").read_text())["effects"]["render/meshRender"]
    source = root / "sources/render/meshRender/render.frag"
    if not source.exists():
        source = root / "pending-sources/render/meshRender/render.frag"
    authenticate_fragment(source.read_bytes(), effect)
    native = repository / NATIVE_SOURCE
    if native.is_symlink() or not native.is_file():
        raise ValueError("mesh native adapter source missing")
    return _row(effect, PASS_UNIFORM_ORDER, UPSTREAM, CPU_SHA256, EFFECT_SHA256,
                digest(native.read_bytes()), FRAGMENT_BYTES)


def _row(effect, uniform_order, upstream, cpu_sha, effect_sha, native_sha, fragment_bytes):
    current_pass = effect["passes"][1]
    aliases = {value.get("uniform", name): name for name, value in effect["params"].items()}
    uniforms = []
    for name, mapped in sorted(current_pass["uniforms"].items()):
        parameter = aliases.get(mapped, mapped)
        vector = effect["params"][parameter]["type"] in {"color", "vec3"}
        uniforms.append({"name": name, "type": "vec3" if vector else "float",
                         "cpp_type": "glsl::DVec3" if vector else "double",
                         "source": "effect_parameter", "source_name": parameter})
    uniforms.append({"name": "fullResolution", "type": "vec2", "cpp_type": "glsl::DVec2",
                     "source": "reserved_runtime_state", "source_name": "fullResolution"})
    samplers = [{"name": name, "type": "sampler2D", "cpp_type": "const Surface&",
                 "source": "resource", "resource": target}
                for name, target in sorted(current_pass["inputs"].items())]
    contract = {"cpu_adapter_sha256": cpu_sha,
                "vertex_sha256": upstream["glsl/render.vert"],
                "fragment_sha256": upstream["glsl/render.frag"],
                "definition_sha256": upstream["definition.js"],
                "effect_projection_sha256": effect_sha,
                "external_input": "meshData", "destination_mutation": "preserve_uncovered",
                "depth": "per_pass_less_clear_one", "count": "input"}
    output_abi = {"cardinality": 1, "canonical_slots": [0], "extent": {
        "width": "screen", "height": "screen", "format": "rgba16f"},
        "logical_routes": ["outputTex"], "physical_names": ["fragColor"],
        "single_output_canonical": True}
    abi_hash = digest(canonical({"uniforms": uniforms, "samplers": samplers,
                                 "output_abi": output_abi, "contract": contract}))
    return {
        "row_kind": "canonical", "effect_id": "render/meshRender", "program": "render",
        "program_key": KEY, "status": "compatible", "reasons": [],
        "source": "sources/render/meshRender/render.frag",
        "old_raw_sha256": upstream["glsl/render.frag"], "new_raw_sha256": upstream["glsl/render.frag"],
        "old_raw_bytes": fragment_bytes, "new_raw_bytes": fragment_bytes, "source_classification": "raw_exact",
        # Shared admission field: typed binding ABI, with no emitted GLSL/IR claim.
        "typed_abi_sha256": abi_hash, "whole_pass_contract": contract,
        "draw_mode": "triangles", "dimensionality": "image", "capabilities": [],
        "uniforms": uniforms, "samplers": samplers,
        "outputs": [{"slot": 0, "physical_name": "fragColor", "logical_route": "outputTex", "cpp_type": "glsl::Vec4"}],
        "output_abi": output_abi,
        "factory": {"canonical": FACTORY, "emitted_factory": FACTORY,
                    "route": {"kind": "whole_pass", "factory": FACTORY,
                              "source": NATIVE_SOURCE, "source_sha256": native_sha}},
        "authority_pass": {"name": "render", "inputs": {
                           name: current_pass["inputs"][name] for name in ("inputTex", "meshPositions", "meshNormals")},
                           "outputs": current_pass["outputs"], "uniforms": {
                           name: current_pass["uniforms"][name] for name in uniform_order},
                           "blend": False, "repeat": None},
    }


def validate_row(row: dict, repository: pathlib.Path = ROOT) -> None:
    if row != compatibility_row(repository):
        raise ValueError("mesh whole-pass route/source/ABI contract drift")


def _render_contract(row: dict) -> str:
    from tools.dsl.generate_effect_catalog import _raw_pairs
    from tools.glslcpp.generate_typed_slice import _binding_abi_sections
    sections = _binding_abi_sections(row, [])
    fields = [KEY, FACTORY, FACTORY, "whole_pass", row["new_raw_sha256"],
              row["typed_abi_sha256"], "whole-pass", "", *sections.values()]
    return ("inline const std::vector<std::pair<std::string, Value>>& expected_row() {\n"
            "  static const std::vector<std::pair<std::string, Value>> row = " + _raw_pairs(row) + ";\n"
            "  return row;\n}\n"
            "inline const graph::FactoryRouteDescriptor route{" +
            ", ".join(json.dumps(value) for value in fields) + ", nullptr};\n")


def render_header(repository: pathlib.Path = ROOT) -> bytes:
    row = compatibility_row(repository)
    # Rebuild the original scalar ABI from its frozen projection. The archived
    # descriptor carries the native source identity recorded with that edition.
    frozen = repository / "tools/glslcpp/corpus/32d8d3e6a6dbb3dee2dfbcc8d31bd1c52342eca3"
    effect = json.loads((frozen / "metadata.json").read_text())["effects"]["render/meshRender"]
    raw = (frozen / "sources/render/meshRender/render.frag").read_bytes()
    archived = _row(
        effect, LEGACY_UNIFORM_ORDER, {
            "definition.js": "4ab85873f6851d0d212e6ed71ff8335430ea69310d62924e32e02dd29e045e6f",
            "glsl/render.vert": "a4baf8432c78f411ba28782c3f1276aa08c7448a4e748ce864a1c9178d34ddb9",
            "glsl/render.frag": digest(raw),
        },
        "832a804f357173542daa4bd66f57fc4a0ae7c8388f0c5fdae7fe5408368a95c8",
        digest(canonical(effect)),
        "95598d82debc5f428b7818cfd565de2a36f9b51608961870deee91b89b83554c",
        len(raw))
    legacy = _render_contract(archived)
    if digest(legacy.encode()) != "44467688ab386feb0bf1aeba96e60e4109a81911aaf748faf6ae16aaf3031d79":
        raise ValueError("archived mesh contract drift")
    return ("// Generated by tools/dsl/mesh_render_contract.py; do not edit.\n"
            "#pragma once\n#include \"noisemaker/graph/executor.hpp\"\n"
            "namespace noisemaker::effects::mesh_contract {\n"
            + _render_contract(row) + "namespace v1_5_46 {\n" + legacy + "}\n}\n").encode()


def main() -> None:
    parser = argparse.ArgumentParser()
    parser.add_argument("--check", action="store_true")
    args = parser.parse_args()
    target = ROOT / HEADER
    expected = render_header()
    if args.check:
        if target.read_bytes() != expected:
            raise SystemExit("mesh whole-pass generated contract drift")
    else:
        target.write_bytes(expected)


if __name__ == "__main__":
    main()
