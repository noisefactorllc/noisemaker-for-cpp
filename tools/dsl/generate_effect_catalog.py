"""Validate the frozen CPU effect schema and emit a dependency-free C++ catalog."""

from __future__ import annotations

import argparse
import hashlib
import json
import math
import os
import pathlib
import subprocess
import sys
import tempfile
from collections import Counter, defaultdict
from typing import Any

if __package__ in (None, ""):
    sys.path.insert(0, str(pathlib.Path(__file__).resolve().parents[2]))

from tools.dsl import generate_backend_compatibility as backend
from tools.glslcpp.check_corpus import REVISION as CORPUS_REVISION
from tools.glslcpp.frontend import preprocess as shader_preprocess

ROOT = pathlib.Path(__file__).resolve().parents[2]
DEFAULT_COMPATIBILITY = ROOT / "src/effects/generated/backend_compatibility.json"
# ECMAScript WhiteSpace and LineTerminator characters used by String.prototype.trim.
JS_WHITESPACE = "\t\n\v\f\r \u00a0\u1680\u2028\u2029\u202f\u205f\u3000\ufeff" + "".join(
    chr(code) for code in range(0x2000, 0x200b))
CATALOG_SCHEMA = "noisemaker-cpp.cpu-effect-catalog.v1"
GENERATOR_SCHEMA = "noisemaker-cpp.effect-catalog-generator.v1"
BACKEND_SCHEMA = "noisemaker-cpp.backend-compatibility.v1"
COMPATIBILITY_SHA256 = "10e9c2cabba3050bee1f17bd4925614d9b603829eb79a58f829535f2d77ec01d"
MAX_SUPPORTED_PORTABLE_VERSION = 2
PORTABLE_FORMAT = "noisemaker-portable-effect"
TILING_MODES = frozenset({"exact", "overlap", "none"})
LOOP_LEVELS = frozenset({"noise", "exact"})
UNSET_BEHAVIORS = frozenset({"chain", "black", "own", "named"})
INPUT_TEXTURE_TYPES = frozenset({"surface", "volume", "geometry"})
COOPERATING_GROUP_ROLES = frozenset({"owner", "writer", "reader", "reader-writer", "host-filled"})
COOPERATING_RESOURCE_ROLES = frozenset({"read", "write", "read-write", "host-filled"})

EFFECT_KEYS = frozenset({
    "id", "directoryName", "name", "namespace", "func", "kind", "domain", "tags",
    "description", "paramAliases", "params", "passes", "textures", "externalTexture",
    "outputTex", "outputTex3d", "outputGeo", "outputXyz", "outputVel", "outputRgba", "iterated", "loopRole", "starter",
    "tiling", "tilingReason", "samplingRadius", "loopLevel", "cooperatingGroups",
    "includes", "format", "version", "formatVersion",
})
PARAM_KEYS = frozenset({
    "type", "default", "define", "uniform", "zero", "enum", "choices", "min", "max",
    "texture", "colorModeUniform", "cpuOnly", "unset", "inheritsSeed", "displayOrder",
    "uiCategory", "uiOrder", "ui",
})
PASS_KEYS = frozenset({"name", "program", "inputs", "outputs", "storageTextures", "uniforms", "count", "repeat", "conditions", "viewport", "blend", "drawMode", "drawBuffers", "type", "defines"})
TEXTURE_KEYS = frozenset({"width", "height", "format"})
DIMENSION_KEYS = frozenset({"default", "param", "paramDefault", "screenDivide", "inputOverride", "power", "inherit"})


class CatalogError(ValueError):
    pass


_RADIUS_PX_KEYS = frozenset({"px", "renderScale"})
_RADIUS_PARAM_KEYS = frozenset({"param", "scale", "add", "min", "max", "abs", "renderScale"})
_RADIUS_COMBINE_KEYS = ("max", "sum", "prod")


def _is_finite_num(value: Any) -> bool:
    return isinstance(value, (int, float)) and not isinstance(value, bool) and math.isfinite(value)


def _validate_sampling_radius(spec: Any, globals_map: dict[str, Any] | None, base_path: str = "samplingRadius", depth: int = 0) -> None:
    if depth > 8:
        raise CatalogError(f"{base_path} exceeds maximum nesting depth")
    if _is_finite_num(spec):
        if spec < 0:
            raise CatalogError(f"{base_path} must be a non-negative finite number")
        return
    if not isinstance(spec, dict) or not spec:
        raise CatalogError(f"{base_path} must be a non-negative number or a non-empty radius expression object")
    keys = list(spec.keys())
    has_px = "px" in spec
    has_param = "param" in spec
    combine_key = None
    if not has_px and not has_param:
        for k in keys:
            if k in _RADIUS_COMBINE_KEYS:
                combine_key = k
                break
    form_count = (1 if has_px else 0) + (1 if has_param else 0) + (1 if combine_key is not None else 0)
    if form_count != 1:
        raise CatalogError(f"{base_path} must specify exactly one of px, param, max, sum, or prod")
    if has_px:
        for k in keys:
            if k not in _RADIUS_PX_KEYS:
                raise CatalogError(f"{base_path}.{k} is not a recognized pixel-radius field")
        if not _is_finite_num(spec["px"]) or spec["px"] < 0:
            raise CatalogError(f"{base_path}.px must be a non-negative finite number")
        if "renderScale" in spec and not isinstance(spec["renderScale"], bool):
            raise CatalogError(f"{base_path}.renderScale must be a boolean")
        return
    if has_param:
        for k in keys:
            if k not in _RADIUS_PARAM_KEYS:
                raise CatalogError(f"{base_path}.{k} is not a recognized parameter-radius field")
        pname = spec["param"]
        if not isinstance(pname, str) or not pname:
            raise CatalogError(f"{base_path}.param must be a non-empty parameter name")
        if isinstance(globals_map, dict) and pname not in globals_map:
            raise CatalogError(f"{base_path}.param names {pname!r}, which is not declared in globals")
        for num_key in ("scale", "add", "min", "max"):
            if num_key in spec and not _is_finite_num(spec[num_key]):
                raise CatalogError(f"{base_path}.{num_key} must be a finite number")
        if "min" in spec and spec["min"] < 0:
            raise CatalogError(f"{base_path}.min must be non-negative")
        if "max" in spec and spec["max"] < 0:
            raise CatalogError(f"{base_path}.max must be non-negative")
        if "min" in spec and "max" in spec and spec["min"] > spec["max"]:
            raise CatalogError(f"{base_path}.min must not exceed max")
        for bool_key in ("abs", "renderScale"):
            if bool_key in spec and not isinstance(spec[bool_key], bool):
                raise CatalogError(f"{base_path}.{bool_key} must be a boolean")
        return
    for k in keys:
        if k != combine_key:
            raise CatalogError(f"{base_path}.{k} is not allowed alongside {combine_key!r}")
    items = spec[combine_key]
    if not isinstance(items, list) or not items:
        raise CatalogError(f"{base_path}.{combine_key} must be a non-empty array of radius expressions")
    for idx, item in enumerate(items):
        _validate_sampling_radius(item, globals_map, f"{base_path}.{combine_key}.{idx}", depth + 1)


def _dim_specs_equal(a: Any, b: Any) -> bool:
    if isinstance(a, dict) and isinstance(b, dict):
        ka = sorted(k for k, v in a.items() if v is not None)
        kb = sorted(k for k, v in b.items() if v is not None)
        if ka != kb:
            return False
        return all(_dim_specs_equal(a[k], b[k]) for k in ka)
    if isinstance(a, dict) or isinstance(b, dict):
        return False
    if (
        not isinstance(a, bool)
        and not isinstance(b, bool)
        and isinstance(a, (int, float))
        and isinstance(b, (int, float))
    ):
        return float(a) == float(b)
    norm = lambda v: "screen" if v in ("full", "100%") else v
    na, nb = norm(a), norm(b)
    return type(na) is type(nb) and na == nb


def _viewport_covers_outputs(p: dict[str, Any], textures: dict[str, Any]) -> bool:
    viewport = p.get("viewport")
    if not viewport:
        return True
    if isinstance(viewport, str):
        return viewport in ("screen", "full", "100%")
    if not isinstance(viewport, dict):
        return False
    vx = viewport.get("x")
    vy = viewport.get("y")
    if vx is not None and (isinstance(vx, bool) or not isinstance(vx, (int, float)) or float(vx) != 0.0):
        return False
    if vy is not None and (isinstance(vy, bool) or not isinstance(vy, (int, float)) or float(vy) != 0.0):
        return False
    width_spec = viewport.get("width") if viewport.get("width") is not None else viewport.get("w")
    height_spec = viewport.get("height") if viewport.get("height") is not None else viewport.get("h")
    if width_spec is None or height_spec is None:
        return False
    raw_outs = p.get("outputs") if p.get("outputs") else p.get("storageTextures")
    if not isinstance(raw_outs, dict) or not raw_outs:
        return False
    for oid in raw_outs.values():
        if not isinstance(oid, str):
            return False
        spec = textures.get(oid)
        if not isinstance(spec, dict):
            if not (_dim_specs_equal(width_spec, "screen") and _dim_specs_equal(height_spec, "screen")):
                return False
        elif not (_dim_specs_equal(spec.get("width"), width_spec) and _dim_specs_equal(spec.get("height"), height_spec)):
            return False
    return True


def _validate_tiling_declaration(definition: dict[str, Any]) -> None:
    has_tiling = "tiling" in definition and definition["tiling"] is not None
    has_reason = "tilingReason" in definition and definition["tilingReason"] is not None
    has_radius = "samplingRadius" in definition and definition["samplingRadius"] is not None
    if not has_tiling:
        if has_reason:
            raise CatalogError('tilingReason requires tiling: "none"')
        if has_radius:
            raise CatalogError("samplingRadius requires a tiling declaration")
        return
    tiling = definition["tiling"]
    if tiling not in TILING_MODES:
        raise CatalogError(f"invalid tiling mode: {tiling!r}")
    globals_map = definition.get("globals") if isinstance(definition.get("globals"), dict) else (
        definition.get("params") if isinstance(definition.get("params"), dict) else None
    )
    if tiling == "exact":
        if has_reason:
            raise CatalogError('tilingReason is only allowed when tiling is "none"')
        if has_radius and (not _is_finite_num(definition["samplingRadius"]) or definition["samplingRadius"] != 0):
            raise CatalogError('samplingRadius must be 0 or omitted when tiling is "exact"')
    elif tiling == "overlap":
        if has_reason:
            raise CatalogError('tilingReason is only allowed when tiling is "none"')
        if not has_radius:
            raise CatalogError('samplingRadius is required when tiling is "overlap"')
        _validate_sampling_radius(definition["samplingRadius"], globals_map)
    elif tiling == "none":
        reason = definition.get("tilingReason")
        if not isinstance(reason, str) or not reason.strip():
            raise CatalogError('tilingReason must be a non-empty string when tiling is "none"')
        if has_radius:
            raise CatalogError('samplingRadius must be omitted when tiling is "none"')
    if tiling in ("exact", "overlap"):
        reasons: list[str] = []
        all_textures: dict[str, Any] = {}
        for tkey in ("textures", "textures3d"):
            tmap = definition.get(tkey)
            if isinstance(tmap, dict):
                all_textures.update(tmap)
        for tn, spec in all_textures.items():
            if isinstance(spec, dict) and spec.get("persistent") is True:
                reasons.append(f"declares persistent texture '{tn}'")
            if isinstance(tn, str) and tn.startswith("global_"):
                reasons.append(f"uses shared global state ({tn})")
        ext_mesh = definition.get("externalMesh")
        if isinstance(ext_mesh, str) and ext_mesh:
            reasons.append(f"reads host-filled mesh geometry ('{ext_mesh}')")
        raw_passes = definition.get("passes")
        passes = list(raw_passes.values()) if isinstance(raw_passes, dict) else (raw_passes if isinstance(raw_passes, list) else [])
        definitely_written: set[str] = set()
        written: set[str] = set()
        read_before_write: set[str] = set()
        for p in passes:
            if not isinstance(p, dict):
                continue
            dm = p.get("drawMode")
            if isinstance(dm, str) and dm and dm != "quad":
                reasons.append(f"uses full-frame geometry draw mode ({dm})")
            p_ins: set[str] = set()
            ins = p.get("inputs")
            if isinstance(ins, dict):
                for ref in ins.values():
                    if isinstance(ref, str):
                        if ref.startswith("global_"):
                            reasons.append(f"uses shared global state ({ref})")
                        if ref in ("feedback", "selfTex"):
                            reasons.append(f"reads previous-frame feedback ({ref})")
                        p_ins.add(ref)
            p_outs: list[str] = []
            for okey in ("outputs", "storageTextures"):
                omap = p.get(okey)
                if isinstance(omap, dict):
                    for ref in omap.values():
                        if isinstance(ref, str):
                            if ref.startswith("global_"):
                                reasons.append(f"uses shared global state ({ref})")
                            if ref.startswith("feedback_"):
                                reasons.append(f"reads previous-frame feedback ({ref})")
                            p_outs.append(ref)
            partial_viewport = bool(p.get("viewport") and not p.get("clear") and not _viewport_covers_outputs(p, all_textures))
            partial = bool((isinstance(dm, str) and dm and dm != "quad") or p.get("blend") or partial_viewport)
            if partial:
                p_ins.update(p_outs)
            definite = not p.get("conditions") and not partial
            for key in p_ins:
                if key not in definitely_written:
                    read_before_write.add(key)
            for key in p_outs:
                written.add(key)
                if definite:
                    definitely_written.add(key)
        for key in sorted(read_before_write):
            if key in written and not key.startswith("global_") and key != "outputTex":
                reasons.append(f"reads previous-frame internal state ({key})")
        if reasons:
            raise CatalogError(f'tiling "{tiling}" contradicts effect state/history: {reasons[0]}')


def validate_portable_definition(definition: dict[str, Any]) -> None:
    """Validate Portable v2 format/version and 2.x declarative metadata fields.

    Fails closed when `formatVersion` or `version` exceeds
    `MAX_SUPPORTED_PORTABLE_VERSION`, or when any 2.x metadata field is invalid.
    """
    if not isinstance(definition, dict):
        raise CatalogError("Portable definition must be an object")
    fmt = definition.get("format")
    if fmt is not None and fmt != PORTABLE_FORMAT:
        raise CatalogError(f"unsupported Portable format: {fmt!r}")
    format_version = definition.get("formatVersion")
    if format_version is not None:
        if isinstance(format_version, bool) or not isinstance(format_version, int) or format_version < 1 or format_version > MAX_SUPPORTED_PORTABLE_VERSION:
            raise CatalogError(f"unsupported Portable formatVersion: {format_version!r}")
    if fmt == PORTABLE_FORMAT:
        version = definition.get("version")
        if isinstance(version, bool) or not isinstance(version, int) or version != MAX_SUPPORTED_PORTABLE_VERSION:
            raise CatalogError(f"unsupported Portable package version: {version!r}")
    _validate_tiling_declaration(definition)
    loop_level = definition.get("loopLevel")
    if loop_level is not None and loop_level not in LOOP_LEVELS:
        raise CatalogError(f"invalid loopLevel: {loop_level!r}")
    includes = definition.get("includes")
    if includes is not None:
        try:
            shader_preprocess.validate_declared_includes(includes)
        except shader_preprocess.PreprocessError as error:
            raise CatalogError(str(error)) from error
    groups = definition.get("cooperatingGroups")
    if groups is not None:
        if not isinstance(groups, list):
            raise CatalogError("cooperatingGroups must be a list")
        for index, entry in enumerate(groups):
            if not isinstance(entry, dict) or not isinstance(entry.get("group"), str) or not entry["group"]:
                raise CatalogError(f"cooperatingGroups[{index}] requires a non-empty group")
            if entry.get("role") not in COOPERATING_GROUP_ROLES:
                raise CatalogError(f"cooperatingGroups[{index}] has invalid role {entry.get('role')!r}")
            resources = entry.get("resources")
            if not isinstance(resources, dict):
                raise CatalogError(f"cooperatingGroups[{index}].resources must be an object")
            for res_name, res_role in resources.items():
                if not isinstance(res_name, str) or not res_name or res_role not in COOPERATING_RESOURCE_ROLES:
                    raise CatalogError(f"cooperatingGroups[{index}].resources.{res_name} has invalid role {res_role!r}")
    globals_map = definition.get("globals") or definition.get("params") or {}
    if isinstance(globals_map, dict):
        for param_name, spec in globals_map.items():
            if not isinstance(spec, dict):
                continue
            unset = spec.get("unset")
            if unset is not None:
                if spec.get("type") not in INPUT_TEXTURE_TYPES:
                    raise CatalogError(f"globals.{param_name}.unset is only valid for surface, volume, or geometry parameters")
                if unset not in UNSET_BEHAVIORS:
                    raise CatalogError(f"globals.{param_name}.unset has invalid value {unset!r}")


def _decode(value: Any, context: str = "value") -> Any:
    if not isinstance(value, dict) or "$type" not in value:
        raise CatalogError(f"untyped value envelope in {context}")
    kind = value["$type"]
    if kind == "null":
        if set(value) != {"$type"}: raise CatalogError(f"malformed null envelope in {context}")
        return None
    if kind in {"string", "boolean"}:
        if set(value) != {"$type", "value"}: raise CatalogError(f"malformed {kind} envelope in {context}")
        if kind == "string" and not isinstance(value["value"], str): raise CatalogError(f"malformed string envelope in {context}")
        if kind == "boolean" and not isinstance(value["value"], bool): raise CatalogError(f"malformed boolean envelope in {context}")
        return value["value"]
    if kind == "number":
        if set(value) != {"$type", "value"}: raise CatalogError(f"malformed number envelope in {context}")
        number = value["value"]
        if number == "NaN": return math.nan
        if number == "+Infinity": return math.inf
        if number == "-Infinity": return -math.inf
        if number == "-0": return -0.0
        if isinstance(number, (int, float)) and not isinstance(number, bool): return number
        raise CatalogError(f"malformed number envelope in {context}")
    if kind == "array":
        if set(value) != {"$type", "items"} or not isinstance(value["items"], list): raise CatalogError(f"malformed array envelope in {context}")
        return [_decode(item, f"{context}[{index}]") for index, item in enumerate(value["items"])]
    if kind == "object":
        if set(value) != {"$type", "entries"} or not isinstance(value["entries"], list): raise CatalogError(f"malformed object envelope in {context}")
        result: dict[str, Any] = {}
        for index, entry in enumerate(value["entries"]):
            if not isinstance(entry, list) or len(entry) != 2 or not isinstance(entry[0], str): raise CatalogError(f"malformed object entry in {context}[{index}]")
            if entry[0] in result: raise CatalogError(f"duplicate object key in {context}: {entry[0]}")
            result[entry[0]] = _decode(entry[1], f"{context}.{entry[0]}")
        return result
    raise CatalogError(f"unknown value envelope type in {context}: {kind}")


def _check_keys(value: Any, allowed: frozenset[str], context: str) -> None:
    if not isinstance(value, dict):
        raise CatalogError(f"{context} must be an object")
    unknown = sorted(set(value) - allowed)
    if unknown:
        raise CatalogError(f"unknown schema field(s) in {context}: {', '.join(unknown)}")


def load_export(path: pathlib.Path) -> list[dict[str, Any]]:
    try:
        document = json.loads(path.read_text(encoding="utf-8"))
    except (OSError, json.JSONDecodeError) as error:
        raise CatalogError(f"unable to read CPU catalog export: {error}") from error
    _check_keys(document, frozenset({"schema", "records"}), "catalog export")
    if document.get("schema") != CATALOG_SCHEMA or not isinstance(document.get("records"), list):
        raise CatalogError("CPU catalog export schema mismatch")
    records = []
    for index, record in enumerate(document["records"]):
        if not isinstance(record, dict): raise CatalogError(f"effect[{index}] must be an object")
        records.append({key: _decode(value, f"effect[{index}].{key}") for key, value in record.items()})
    if len(records) != 203:
        raise CatalogError(f"CPU definition count drift: {len(records)}")
    for index, effect in enumerate(records):
        _check_keys(effect, EFFECT_KEYS, f"effect[{index}]")
        if "starter" in effect and type(effect["starter"]) is not bool:
            raise CatalogError(f"effect[{index}].starter must be boolean")
        for name, parameter in (effect.get("params") or {}).items():
            _check_keys(parameter, PARAM_KEYS, f"effect[{index}].params.{name}")
        for pass_index, current_pass in enumerate(effect.get("passes") or []):
            _check_keys(current_pass, PASS_KEYS, f"effect[{index}].passes[{pass_index}]")
        for name, texture in (effect.get("textures") or {}).items():
            _check_keys(texture, TEXTURE_KEYS, f"effect[{index}].textures.{name}")
            for dimension_name in ("width", "height"):
                dimension = texture.get(dimension_name)
                if isinstance(dimension, dict):
                    _check_keys(dimension, DIMENSION_KEYS, f"effect[{index}].textures.{name}.{dimension_name}")
    return records


def export_records(cpu_root: pathlib.Path) -> list[dict[str, Any]]:
    with tempfile.TemporaryDirectory(prefix="noisemaker-catalog-export-") as directory:
        output = pathlib.Path(directory) / "catalog.json"
        exporter = ROOT / "tools/dsl/export_cpu_catalog.mjs"
        result = subprocess.run(["node", str(exporter), "--cpu-root", str(cpu_root), "--output", str(output)],
                                check=False, text=True, capture_output=True)
        if result.returncode:
            detail = result.stderr.strip() or result.stdout.strip()
            raise CatalogError(f"CPU catalog export failed: {detail}")
        return load_export(output)


def _authority(cpu_root: pathlib.Path, shader_git: pathlib.Path, compatibility: dict[str, Any]) -> dict[str, Any]:
    try:
        authority = backend._authority(cpu_root, shader_git)
    except Exception as error:
        raise CatalogError(f"CPU/upstream authority lock rejected: {error}") from error
    persisted = compatibility.get("authority")
    if not isinstance(persisted, dict):
        raise CatalogError("compatibility authority provenance missing")
    for key in ("cpu_behavioral_file_count", "cpu_behavioral_lock", "cpu_package_lock_sha256", "cpu_package_sha256", "cpu_source_lock_sha256", "source_lock_sha256", "upstream_package_lock_sha256", "upstream_package_sha256", "upstream_revision", "upstream_tree"):
        if authority.get(key) != persisted.get(key):
            raise CatalogError(f"compatibility authority mismatch: {key}")
    if compatibility.get("corpus_revision") != CORPUS_REVISION:
        raise CatalogError("compatibility corpus revision mismatch")
    # Content-addressed on purpose: the behavioral lock identifies the exact
    # authority bytes, works for git and non-git roots alike, and never falls
    # back silently to a second meaning the way a failed `git rev-parse` did.
    authority["cpu_revision"] = authority["cpu_behavioral_lock"]
    return authority


def _validate_compatibility(compatibility: dict[str, Any], records: list[dict[str, Any]], compatibility_path: pathlib.Path) -> tuple[dict[str, Any], dict[str, Any]]:
    """Authenticate and join every backend status to every authority pass."""
    try:
        if hashlib.sha256(compatibility_path.read_bytes()).hexdigest() != COMPATIBILITY_SHA256:
            raise CatalogError("compatibility manifest SHA-256 mismatch")
    except OSError as error:
        raise CatalogError(f"unable to read compatibility manifest: {error}") from error
    try:
        backend.validate_document(compatibility, repository=ROOT)
    except Exception as error:
        raise CatalogError(f"compatibility manifest structural validation failed: {error}") from error
    canonical = compatibility.get("canonical_programs")
    closure = compatibility.get("reference_key_closure")
    passes = compatibility.get("reference_passes")
    if not isinstance(canonical, list) or len({row.get("program_key") for row in canonical}) != len(canonical):
        raise CatalogError("compatibility canonical keys are not unique")
    record_closure = sorted({f"{effect['namespace']}/{effect['directoryName']}:{item.get('program')}"
                             for effect in records for item in effect.get("passes") or []})
    if not isinstance(closure, list) or closure != record_closure:
        raise CatalogError("compatibility key closure is not the exact ordered authority program key set")
    status_by_key = {row["program_key"]: row["status"] for row in canonical}
    scatter = compatibility.get("scatter")
    if not isinstance(scatter, dict) or scatter.get("program_key") != "filter/wormhole:deposit" or scatter.get("status") != "registered":
        raise CatalogError("compatibility scatter row is not exact")
    status_by_key[scatter["program_key"]] = "scatter"
    contracts = compatibility.get("scatter_contracts")
    from tools.dsl.generate_backend_compatibility import SCATTER_CONTRACT_KEYS
    if (not isinstance(contracts, list)
            or {item.get("program_key") for item in contracts} != set(SCATTER_CONTRACT_KEYS)
            or any(item.get("status") != "registered" for item in contracts)):
        raise CatalogError("compatibility particle-family scatter contracts are not exact")
    for item in contracts:
        status_by_key[item["program_key"]] = "scatter"
    joined = {key: status_by_key.get(key, "missing") for key in closure}
    if any(status not in {"compatible", "incompatible", "missing", "scatter"} for status in joined.values()):
        raise CatalogError("compatibility joined status is unknown")
    expected_passes: list[tuple[str, int, str | None, str]] = []
    for effect in records:
        for index, current_pass in enumerate(effect.get("passes", [])):
            key = f"{effect['namespace']}/{effect['directoryName']}:{current_pass.get('program')}"
            expected_passes.append((effect["id"], index, current_pass.get("name"), key))
    if not isinstance(passes, list) or len(passes) != len(expected_passes):
        raise CatalogError("compatibility reference pass cardinality drift")
    for row, expected in zip(passes, expected_passes):
        if (row.get("effect_id"), row.get("pass_index"), row.get("pass_name"), row.get("program_key")) != expected:
            raise CatalogError("compatibility reference pass ordering/identity drift")
        if row.get("status") != joined[expected[3]]:
            raise CatalogError(f"compatibility status mismatch for {expected[3]}")
        effect = next(effect for effect in records if effect["id"] == expected[0])
        current_pass = effect["passes"][expected[1]]
        expected_authority = {"blend": current_pass.get("blend", False), "inputs": current_pass.get("inputs", {}),
                              "name": current_pass.get("name"), "outputs": current_pass.get("outputs", {}),
                              "repeat": current_pass.get("repeat"), "uniforms": current_pass.get("uniforms", {})}
        if current_pass.get("defines"):
            expected_authority["defines"] = current_pass["defines"]
        if "viewport" in current_pass:
            expected_authority["viewport"] = current_pass["viewport"]
        if row.get("authority_pass") != expected_authority:
            raise CatalogError(f"compatibility authority pass projection mismatch for {expected[3]} pass {expected[1]}")
    if {row["program_key"] for row in passes} != set(closure):
        raise CatalogError("compatibility reference pass/key closure mismatch")
    pass_statuses = Counter(row["status"] for row in passes)
    backend_statuses = Counter(row["status"] for row in canonical)
    backend_statuses["scatter"] = 1 + len(contracts)
    effect_status: dict[str, list[str]] = defaultdict(list)
    for row in passes:
        effect_status[row["effect_id"]].append(row["status"])
    executable = sum(all(status in {"compatible", "scatter"} for status in values) for values in effect_status.values())
    derived = {"definitions": len(records), "passes": len(passes), "reference_program_keys": len(closure),
               "backend_programs": sum(backend_statuses.values()), "compatible_programs": backend_statuses["compatible"],
               "incompatible_programs": backend_statuses["incompatible"], "missing_passes": pass_statuses["missing"],
               "scatter_passes": pass_statuses["scatter"], "executable_definitions": executable,
               "incomplete_definitions": len(records) - executable}
    return compatibility, derived


def _number_text(value: float) -> str:
    if math.isnan(value):
        return "std::numeric_limits<double>::quiet_NaN()"
    if math.isinf(value):
        return "-std::numeric_limits<double>::infinity()" if value < 0 else "std::numeric_limits<double>::infinity()"
    if value == 0.0 and math.copysign(1.0, value) < 0:
        return "-0.0"
    text = repr(value)
    if text == "-0.0":
        return text
    if "e" not in text and "." not in text:
        text += ".0"
    return text


def _canonical_json_value(value: Any) -> Any:
    """Encode one value with exactly the export/load typed-envelope contract."""
    if value is None: return {"$type": "null"}
    if isinstance(value, bool): return {"$type": "boolean", "value": value}
    if isinstance(value, (int, float)):
        if isinstance(value, float) and math.isnan(value): number: Any = "NaN"
        elif isinstance(value, float) and math.isinf(value): number = "-Infinity" if value < 0 else "+Infinity"
        elif isinstance(value, float) and value == 0.0 and math.copysign(1.0, value) < 0: number = "-0"
        else: number = value
        return {"$type": "number", "value": number}
    if isinstance(value, str): return {"$type": "string", "value": value}
    if isinstance(value, list): return {"$type": "array", "items": [_canonical_json_value(item) for item in value]}
    if isinstance(value, dict):
        return {"$type": "object", "entries": [[key, _canonical_json_value(item)] for key, item in value.items()]}
    raise CatalogError(f"cannot canonicalize value of type {type(value).__name__}")


def _canonical_record(record: dict[str, Any]) -> dict[str, Any]:
    """Keep record field keys observable while enveloping every field value."""
    return {key: _canonical_json_value(value) for key, value in record.items()}


def _cpp_string(value: str) -> str:
    return json.dumps(value, ensure_ascii=False)


def cpp_value(value: Any) -> str:
    if value is None:
        return "Value::null()"
    if isinstance(value, bool):
        return f"Value::boolean_value({'true' if value else 'false'})"
    if isinstance(value, (int, float)):
        return f"Value::number_value({_number_text(float(value))})"
    if isinstance(value, str):
        return f"Value::string_value({_cpp_string(value)})"
    if isinstance(value, list):
        return "Value::array_value({" + ", ".join(cpp_value(item) for item in value) + "})"
    if isinstance(value, dict):
        return "Value::object_value({" + ", ".join(
            "{" + _cpp_string(str(key)) + ", " + cpp_value(child) + "}" for key, child in value.items()) + "})"
    raise CatalogError(f"cannot serialize value of type {type(value).__name__}")


def _cpp_optional_string(value: Any) -> str:
    return f"std::string({_cpp_string(value)})"


def _texture_format(value: Any, context: str = "texture.format") -> str:
    if not isinstance(value, str):
        raise CatalogError(f"{context} must be a string when present")
    return value


def _blend(value: Any, context: str = "pass.blend") -> str:
    if isinstance(value, bool):
        return f"BlendDefinition{{BlendKind::boolean, {'true' if value else 'false'}, {{}}}}"
    if isinstance(value, list) and len(value) == 2 and all(isinstance(factor, str) for factor in value):
        return (
            "BlendDefinition{BlendKind::factors, false, "
            f"{{{_cpp_string(value[0])}, {_cpp_string(value[1])}}}}}"
        )
    raise CatalogError(f"{context} must be a boolean or an ordered two-string factor array")


def _dimension(value: Any) -> str:
    raw = cpp_value(value)
    if isinstance(value, str):
        if value == "input":
            kind = "DimensionKind::input"
        elif value == "screen":
            kind = "DimensionKind::screen"
        elif value == "resolution":
            kind = "DimensionKind::resolution"
        elif value.endswith("%"):
            kind = "DimensionKind::screen_division"
        else:
            kind = "DimensionKind::unknown"
        return f"DimensionExpression{{{kind}, {_cpp_string(value)}, std::string(), 0.0, 0.0, 1, {raw}}}"
    if isinstance(value, (int, float)):
        return f"DimensionExpression{{DimensionKind::literal, std::string(), std::string(), {_number_text(float(value))}, 0.0, 1, {raw}}}"
    if isinstance(value, dict):
        if "param" in value and "power" in value:
            kind = "DimensionKind::power"
            power = int(value["power"])
        elif "param" in value and "paramDefault" in value:
            kind = "DimensionKind::parameter_default"
            power = 1
        elif "param" in value:
            kind = "DimensionKind::parameter"
            power = 1
        elif "screenDivide" in value:
            kind = "DimensionKind::screen_division"
            power = 1
        else:
            kind = "DimensionKind::unknown"
            power = 1
        parameter = value.get("param", value.get("screenDivide", ""))
        default = value.get("default", value.get("paramDefault", 0.0))
        override = value.get("inputOverride", "")
        return f"DimensionExpression{{{kind}, {_cpp_string(str(parameter))}, {_cpp_string(str(override))}, 0.0, {_number_text(float(default))}, {power}, {raw}}}"
    return f"DimensionExpression{{DimensionKind::unknown, std::string(), std::string(), 0.0, 0.0, 1, {raw}}}"


def _raw_pairs(value: dict[str, Any], skip: set[str] | None = None) -> str:
    skip = skip or set()
    pairs = ["{" + _cpp_string(key) + ", " + cpp_value(child) + "}" for key, child in value.items() if key not in skip]
    return "{" + ", ".join(pairs) + "}"


def _authority_pass_cpp(authority_pass: dict[str, Any]) -> list[str]:
    lines = [f"      p.authority_pass.name = {_cpp_string(str(authority_pass.get('name', '')))};"]
    for key, value in (authority_pass.get("inputs") or {}).items():
        lines.append(f"      p.authority_pass.inputs.emplace_back({_cpp_string(str(key))}, {_cpp_string(str(value))});")
    for key, value in (authority_pass.get("outputs") or {}).items():
        lines.append(f"      p.authority_pass.outputs.emplace_back({_cpp_string(str(key))}, {_cpp_string(str(value))});")
    for key, value in (authority_pass.get("uniforms") or {}).items():
        lines.append(f"      p.authority_pass.uniforms.emplace_back({_cpp_string(str(key))}, {cpp_value(value)});")
    lines.extend([f"      p.authority_pass.blend = {cpp_value(authority_pass.get('blend', False))};",
                  f"      p.authority_pass.repeat = {cpp_value(authority_pass.get('repeat'))};"])
    if authority_pass.get("defines"):
        lines.append(f"      p.authority_pass.defines = {cpp_value(authority_pass['defines'])};")
    if "viewport" in authority_pass:
        lines.append(f"      p.authority_pass.viewport = {cpp_value(authority_pass['viewport'])};")
    return lines


def _emit_effect(index: int, effect: dict[str, Any]) -> list[str]:
    lines = [f"NOISEMAKER_CATALOG_OUTLINE static EffectDefinition make_effect_{index}() {{", "  EffectDefinition e;"]
    assignments = {
        "id": effect.get("id", ""), "directory_name": effect.get("directoryName", ""),
        "name": effect.get("name", ""), "name_space": effect.get("namespace", ""),
        "function": effect.get("func", ""), "kind": effect.get("kind", ""),
        "domain": effect.get("domain", ""), "description": effect.get("description", ""),
    }
    for field, value in assignments.items():
        lines.append(f"  e.{field} = {_cpp_string(str(value))};")
    lines.append("  e.tags = {" + ", ".join(_cpp_string(str(x)) for x in effect.get("tags", [])) + "};")
    lines.append("  e.parameter_aliases = {" + ", ".join("{" + _cpp_string(k) + ", " + _cpp_string(v) + "}" for k, v in (effect.get("paramAliases") or {}).items()) + "};")
    for name, parameter in (effect.get("params") or {}).items():
        lines += ["  {", "    ParameterDefinition p;", f"    p.name = {_cpp_string(name)};", f"    p.type = {_cpp_string(str(parameter.get('type', '')))};"]
        if "default" in parameter: lines.append(f"    p.default_value = {cpp_value(parameter['default'])};")
        for key, field in (("define", "define"), ("uniform", "uniform"), ("texture", "texture"), ("colorModeUniform", "color_mode_uniform")):
            if key in parameter: lines.append(f"    p.{field} = {_cpp_optional_string(parameter[key])};")
        if "zero" in parameter: lines.append(f"    p.zero = {cpp_value(parameter['zero'])};")
        for key, field in (("enum", "enum_values"), ("choices", "choices")):
            if key in parameter:
                if key == "enum" and isinstance(parameter[key], str):
                    lines.append(f"    p.enum_name = {_cpp_optional_string(parameter[key])};")
                else:
                    lines.append(f"    p.{field} = {_raw_pairs(parameter[key])};")
        for key in ("min", "max"):
            if key in parameter: lines.append(f"    p.{key} = {cpp_value(parameter[key])};")
        if parameter.get("cpuOnly") is not None: lines.append(f"    p.cpu_only = {'true' if parameter['cpuOnly'] else 'false'};")
        lines.append(f"    p.raw = {_raw_pairs(parameter)};")
        lines += ["    e.parameters.push_back(std::move(p));", "  }"]
    for name, texture in (effect.get("textures") or {}).items():
        lines += ["  {", "    TextureDefinition t;", f"    t.name = {_cpp_string(name)};", f"    t.width = {_dimension(texture.get('width'))};", f"    t.height = {_dimension(texture.get('height'))};"]
        if "format" in texture:
            format_value = _texture_format(texture["format"], f"{effect.get('id', '<effect>')}.{name}.format")
            lines.append(f"    t.format = {_cpp_optional_string(format_value)};")
        lines.append(f"    t.raw = {_raw_pairs(texture)};")
        lines += ["    e.textures.push_back(std::move(t));", "  }"]
    for raw_pass in effect.get("passes", []):
        current_pass = backend.normalize_pass(raw_pass)
        lines += ["  {", "    PassDefinition p;", f"    p.name = {_cpp_string(str(current_pass.get('name', '')))};", f"    p.program = {_cpp_string(str(current_pass.get('program', '')))};"]
        for key, field in (("inputs", "inputs"), ("outputs", "outputs")):
            pairs = "{" + ", ".join("{" + _cpp_string(k) + ", " + _cpp_string(str(v)) + "}" for k, v in (current_pass.get(key) or {}).items()) + "}"
            lines.append(f"    p.{field} = {pairs};")
        if raw_pass.get("storageTextures") is not None:
            routes = ", ".join("{" + _cpp_string(k) + ", " + _cpp_string(v) + "}"
                              for k, v in raw_pass["storageTextures"].items())
            lines.append(f"    p.storage_textures = {{{routes}}};")
        if "uniforms" in current_pass: lines.append(f"    p.uniforms = {_raw_pairs(current_pass['uniforms'])};")
        for key in ("count", "repeat", "conditions", "viewport", "drawBuffers", "defines"):
            if key in current_pass: lines.append(f"    p.{ {'drawBuffers':'draw_buffers'}.get(key,key) } = {cpp_value(current_pass[key])};")
        if "blend" in current_pass:
            blend_context = f"{effect.get('id', '<effect>')}.{current_pass.get('name', '<pass>')}.blend"
            lines.append(f"    p.blend = {_blend(current_pass['blend'], blend_context)};")
        if "drawMode" in current_pass: lines.append(f"    p.draw_mode = {_cpp_optional_string(current_pass['drawMode'])};")
        if "type" in current_pass: lines.append(f"    p.type = {_cpp_optional_string(current_pass['type'])};")
        lines.append(f"    p.raw = {_raw_pairs(raw_pass)};")
        lines += ["    e.passes.push_back(std::move(p));", "  }"]
    for key, field in (("externalTexture", "external_texture"), ("outputTex", "output_tex"), ("outputTex3d", "output_tex3d"), ("outputGeo", "output_geo"), ("outputXyz", "output_xyz"), ("outputVel", "output_velocity"), ("outputRgba", "output_rgba"), ("loopRole", "loop_role")):
        if key.startswith("output") and key in effect:
            if not isinstance(effect[key], str) or not effect[key].strip(JS_WHITESPACE):
                raise CatalogError(f"{effect.get('id', '<effect>')}.{key} must be a non-empty string")
        if key in effect and effect[key] is not None: lines.append(f"  e.{field} = {_cpp_optional_string(effect[key])};")
    for entry in effect.get("cooperatingGroups") or []:
        resources = ", ".join("{" + _cpp_string(name) + ", " + _cpp_string(role) + "}"
                              for name, role in entry["resources"].items())
        lines.append("  e.cooperating_groups.push_back({" + _cpp_string(entry["group"]) + ", " +
                     _cpp_string(entry["role"]) + ", {" + resources + "}});")
    if "iterated" in effect: lines.append(f"  e.iterated = {'true' if effect['iterated'] else 'false'};")
    lines.append(f"  e.raw = {_raw_pairs(effect)};")
    lines += ["  return e;", "}"]
    return lines


def _emit_cpp(records: list[dict[str, Any]], compatibility: dict[str, Any], authority: dict[str, Any], normalized_hash: str, payload_hash: str) -> bytes:
    lines = ["// Generated by tools/dsl/generate_effect_catalog.py; do not edit.", '#include "noisemaker/effects/catalog.hpp"', "#include <cmath>", "#include <limits>", "#include <utility>", "",
             "// Every record builder is kept out of line: inlined into one initializer, the",
             "// combined frame of the catalog and compatibility rows exceeds an 8 MiB stack.",
             "#if defined(_MSC_VER)", "#define NOISEMAKER_CATALOG_OUTLINE __declspec(noinline)",
             "#elif defined(__GNUC__) || defined(__clang__)", "#define NOISEMAKER_CATALOG_OUTLINE __attribute__((noinline))",
             "#else", "#define NOISEMAKER_CATALOG_OUTLINE", "#endif", "", "namespace noisemaker::effects {", ""]
    for index, effect in enumerate(records): lines.extend(_emit_effect(index, effect)); lines.append("")
    appenders: list[str] = []
    for index, row in enumerate(compatibility["canonical_programs"]):
        name = f"append_program_compatibility_{index}"
        appenders.append(name)
        lines += [f"NOISEMAKER_CATALOG_OUTLINE static void {name}(EffectCatalog& c) {{"] + _program_compatibility_cpp(row) + ["}", ""]
    record_by_id = {record["id"]: record for record in records}
    for index, reference in enumerate(compatibility["reference_passes"]):
        name = f"append_reference_pass_{index}"
        appenders.append(name)
        lines += [f"NOISEMAKER_CATALOG_OUTLINE static void {name}(EffectCatalog& c) {{"] + _reference_pass_cpp(reference, record_by_id) + ["}", ""]
    lines += ["const EffectDefinition* EffectCatalog::find(const std::string& id) const {", "  const auto found = index.find(id);", "  if (found != index.end()) return &definitions[found->second];", "  for (std::size_t i = 0; i < definitions.size(); ++i) {", "    if (definitions[i].id == id) { index.emplace(id, i); return &definitions[i]; }", "  }", "  return nullptr;", "}", "", "const EffectCatalog& effect_catalog() {", "  static const EffectCatalog catalog = [] {", "    EffectCatalog c;"]
    lines += [f"    c.provenance.schema = {_cpp_string(GENERATOR_SCHEMA)};", f"    c.provenance.backend_schema = {_cpp_string(BACKEND_SCHEMA)};", f"    c.provenance.corpus_revision = {_cpp_string(CORPUS_REVISION)};", f"    c.provenance.cpu_behavioral_lock = {_cpp_string(authority['cpu_behavioral_lock'])};", f"    c.provenance.cpu_behavioral_file_count = {authority['cpu_behavioral_file_count']};", f"    c.provenance.cpu_revision = {_cpp_string(authority['cpu_revision'])};", f"    c.provenance.source_lock_sha256 = {_cpp_string(authority['source_lock_sha256'])};", f"    c.provenance.cpu_package_sha256 = {_cpp_string(authority['cpu_package_sha256'])};", f"    c.provenance.cpu_package_lock_sha256 = {_cpp_string(authority['cpu_package_lock_sha256'])};", f"    c.provenance.cpu_source_lock_sha256 = {_cpp_string(authority['cpu_source_lock_sha256'])};", f"    c.provenance.upstream_revision = {_cpp_string(authority['upstream_revision'])};", f"    c.provenance.upstream_tree = {_cpp_string(authority.get('upstream_tree', ''))};", f"    c.provenance.upstream_package_sha256 = {_cpp_string(authority['upstream_package_sha256'])};", f"    c.provenance.upstream_package_lock_sha256 = {_cpp_string(authority['upstream_package_lock_sha256'])};", f"    c.provenance.generated_payload_sha256 = {_cpp_string(payload_hash)};", f"    c.provenance.normalized_record_stream_sha256 = {_cpp_string(normalized_hash)};", f"    c.provenance.compatibility_sha256 = {_cpp_string(COMPATIBILITY_SHA256)};", f"    c.provenance.first_effect_id = {_cpp_string(records[0]['id'])};", f"    c.provenance.last_effect_id = {_cpp_string(records[-1]['id'])};"]
    counts = compatibility["_derived_counts"]
    for field, key in (("definitions", "definitions"), ("passes", "passes"), ("reference_program_keys", "reference_program_keys"), ("backend_programs", "backend_programs"), ("compatible_programs", "compatible_programs"), ("incompatible_programs", "incompatible_programs"), ("missing_passes", "missing_passes"), ("scatter_passes", "scatter_passes"), ("executable_definitions", "executable_definitions"), ("incomplete_definitions", "incomplete_definitions")):
        lines.append(f"    c.provenance.counts.{field} = {counts[key]};")
    backend_counts = compatibility["counts"]
    for field, key in (("backend_fragment_rows", "fragment_rows"), ("backend_unique_fragment_keys", "unique_fragment_keys"), ("backend_raw_exact", "raw_exact"), ("backend_semantic_exact", "semantic_exact")):
        lines.append(f"    c.provenance.{field} = {backend_counts[key]};")
    for index in range(len(records)): lines.append(f"    c.definitions.push_back(make_effect_{index}());")
    lines += [f"    {name}(c);" for name in appenders]
    scatter = compatibility["scatter"]
    lines += _scatter_cpp(scatter)
    for contract in compatibility.get("scatter_contracts", []):
        lines += _scatter_cpp(contract, "c.scatter_contracts")
    lines += ["    return c;", "  }();", "  return catalog;", "}", "", "}  // namespace noisemaker::effects", ""]
    return "\n".join(lines).encode("utf-8")


def _program_compatibility_cpp(row: dict[str, Any]) -> list[str]:
    lines: list[str] = []
    lines += ["    {", "      ProgramCompatibility p;", f"      p.effect_id = {_cpp_string(row['effect_id'])};", f"      p.program = {_cpp_string(row['program'])};", f"      p.program_key = {_cpp_string(row['program_key'])};", f"      p.status = {_cpp_string(str(row.get('status', 'incompatible')))};", "      p.reasons = {" + ", ".join("{" + _cpp_string(str(r.get('code',''))) + ", " + _cpp_string(str(r.get('detail',''))) + "}" for r in row.get('reasons', [])) + "};"]
    if row.get("factory", {}).get("canonical"): lines.append(f"      p.canonical_factory = {_cpp_optional_string(row['factory']['canonical'])};")
    if row.get("new_raw_sha256"): lines.append(f"      p.source_sha256 = {_cpp_optional_string(row['new_raw_sha256'])};")
    if row.get("semantic", {}).get("old_typed_ir_sha256"): lines.append(f"      p.semantic_sha256 = {_cpp_optional_string(row['semantic']['old_typed_ir_sha256'])};")
    for binding in row.get("binding_outputs", []):
        lines += [f"      {{", f"        ProgramCompatibility::BindingOutputs b;",
                  f"        b.pass_index = {binding['pass_index']};",
                  f"        b.pass_name = {_cpp_string(str(binding['pass_name']))};"]
        for output in binding["outputs"]:
            lines.append("        b.outputs.emplace_back(" + str(output.get("slot", 0)) + ", " +
                         ", ".join(_cpp_string(str(output.get(k, ''))) for k in ("physical_name", "logical_route", "cpp_type")) + ");")
        lines += ["        p.binding_outputs.push_back(std::move(b));", "      }"]
    lines.append(f"      p.raw = {_raw_pairs(row)};")
    lines += ["      c.canonical_programs.push_back(std::move(p));", "    }"]
    return lines


def _reference_pass_cpp(reference: dict[str, Any], record_by_id: dict[str, Any]) -> list[str]:
    lines: list[str] = []
    effect = record_by_id[reference["effect_id"]]
    authority_pass = reference["authority_pass"]
    lines += ["    {", "      ReferencePassCompatibility p;", f"      p.effect_id = {_cpp_string(reference['effect_id'])};", f"      p.pass_index = {reference['pass_index']};", f"      p.pass_name = {_cpp_string(reference['pass_name'])};", f"      p.program_key = {_cpp_string(reference['program_key'])};", f"      p.status = {_cpp_string(reference['status'])};", "      p.reasons = {" + ", ".join("{" + _cpp_string(str(r.get('code',''))) + ", " + _cpp_string(str(r.get('detail',''))) + "}" for r in reference.get('reasons', [])) + "};"]
    lines += _authority_pass_cpp(authority_pass)
    lines += ["      c.reference_passes.push_back(std::move(p));", "    }"]
    return lines


def _scatter_cpp(scatter: dict[str, Any], target: str = "c.scatter") -> list[str]:
    lines: list[str] = []
    lines += ["    {", "      ScatterCompatibility s;", f"      s.program_key = {_cpp_string(scatter['program_key'])};", f"      s.adapter = {_cpp_string(scatter['adapter'])};", f"      s.registry = {_cpp_string(scatter['registry'])};", f"      s.draw_mode = {_cpp_string(scatter['draw_mode'])};", f"      s.dimensionality = {_cpp_string(scatter['dimensionality'])};", f"      s.count = {_cpp_string(scatter['count'])};", f"      s.input_texture = {_cpp_string(scatter['input_texture'])};", f"      s.destination_mutation = {_cpp_string(scatter['destination_mutation'])};", f"      s.blend = {'true' if scatter['blend'] else 'false'};"]
    for uniform in scatter["uniforms"]:
        lines.append("      s.uniforms.push_back({" + ", ".join(_cpp_string(str(uniform.get(k, ''))) for k in ("name", "type", "cpp_type", "source", "source_name", "resource")) + "});")
    for output in scatter.get("outputs", [{"slot": 0, "physical_name": "fragColor", "logical_route": scatter.get("output_route", ""), "cpp_type": "glsl::Vec4"}]):
        lines.append("      s.outputs.push_back({" + str(output.get("slot", 0)) + ", " + ", ".join(_cpp_string(str(output.get(k, ''))) for k in ("physical_name", "logical_route", "cpp_type")) + "});")
    reasons = scatter.get("reasons") or [{"code": "explicit_scatter_adapter", "detail": scatter["program_key"]}]
    lines.append("      s.reasons = {" + ", ".join("{" + _cpp_string(str(r.get("code", ""))) + ", " + _cpp_string(str(r.get("detail", ""))) + "}" for r in reasons) + "};")
    if target == "c.scatter":
        lines.append("      c.scatter = std::move(s);")
    else:
        lines.append(f"      {target}.push_back(std::move(s));")
    lines.append("    }")
    return lines


def generate(*, cpu_root: pathlib.Path, shader_git: pathlib.Path, compatibility_path: pathlib.Path = DEFAULT_COMPATIBILITY) -> tuple[bytes, bytes]:
    if cpu_root.is_symlink() or not cpu_root.is_dir(): raise CatalogError("--cpu-root must name a real directory")
    if shader_git.is_symlink() or not shader_git.is_dir(): raise CatalogError("--shader-git must name a real directory")
    try: compatibility = json.loads(compatibility_path.read_text(encoding="utf-8"))
    except (OSError, json.JSONDecodeError) as error: raise CatalogError(f"unable to read compatibility manifest: {error}") from error
    if compatibility.get("schema") != "noisemaker-cpp.backend-compatibility.v1": raise CatalogError("compatibility schema mismatch")
    records = export_records(cpu_root)
    authority = _authority(cpu_root, shader_git, compatibility)
    compatibility, derived = _validate_compatibility(compatibility, records, compatibility_path)
    compatibility = dict(compatibility); compatibility["_derived_counts"] = derived
    normalized = b"\n".join(json.dumps(_canonical_record(record), sort_keys=True, separators=(",", ":"), ensure_ascii=False).encode() for record in records) + b"\n"
    normalized_hash = hashlib.sha256(normalized).hexdigest()
    placeholder_cpp = _emit_cpp(records, compatibility, authority, normalized_hash, "")
    payload_hash = hashlib.sha256(placeholder_cpp).hexdigest()
    cpp = _emit_cpp(records, compatibility, authority, normalized_hash, payload_hash)
    provenance = {"schema": GENERATOR_SCHEMA, "backend_schema": BACKEND_SCHEMA, "corpus_revision": CORPUS_REVISION, "compatibility_sha256": COMPATIBILITY_SHA256,
                  "authority": {key: authority[key] for key in ("cpu_behavioral_file_count", "cpu_behavioral_lock", "cpu_package_lock_sha256", "cpu_package_sha256", "cpu_source_lock_sha256", "source_lock_sha256", "upstream_package_lock_sha256", "upstream_package_sha256", "upstream_revision", "upstream_tree")},
                  "counts": derived, "backend_counts": compatibility["counts"], "first_effect_id": records[0]["id"], "last_effect_id": records[-1]["id"],
                  "normalized_record_stream_sha256": normalized_hash, "generated_payload_sha256": payload_hash}
    return cpp, (json.dumps(provenance, indent=2, sort_keys=True) + "\n").encode()


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--cpu-root", type=pathlib.Path, required=True)
    parser.add_argument("--shader-git", type=pathlib.Path, required=True)
    parser.add_argument("--compatibility", type=pathlib.Path, default=DEFAULT_COMPATIBILITY)
    parser.add_argument("--output-dir", type=pathlib.Path, default=ROOT / "src/effects/generated")
    parser.add_argument("--check", action="store_true")
    args = parser.parse_args(argv)
    # Lead every run with its inputs so a check receipt names the exact
    # materialization it authenticated, even when a stage crashes.
    print(f"effect-catalog check: cpu-root={args.cpu_root} shader-git={args.shader_git} check={args.check}")
    try:
        cpp, provenance = generate(cpu_root=args.cpu_root, shader_git=args.shader_git,
                                   compatibility_path=args.compatibility)
        targets = [args.output_dir / "effect_catalog.cpp", args.output_dir / "effect_catalog.provenance.json"]
        if args.check:
            if not targets[0].is_file() or targets[0].read_bytes() != cpp: raise CatalogError(f"generated catalog drift: {targets[0]}")
            if not targets[1].is_file() or targets[1].read_bytes() != provenance: raise CatalogError(f"catalog provenance drift: {targets[1]}")
        else:
            args.output_dir.mkdir(parents=True, exist_ok=True)
            targets[0].write_bytes(cpp); targets[1].write_bytes(provenance)
    except (CatalogError, ValueError, OSError) as error:
        print(f"error: {error}")
        return 1
    except Exception as error:  # report any other crash instead of an empty receipt
        print(f"error: {type(error).__name__}: {error}")
        return 1
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
