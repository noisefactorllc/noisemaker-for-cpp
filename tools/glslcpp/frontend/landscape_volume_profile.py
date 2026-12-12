"""Exact Landscape 3D volume-atlas loop and view proof."""

from __future__ import annotations

import hashlib
from typing import NamedTuple

from .loop_proof import clear_counted_loop_proofs
from .typed_ir import TypedExpression, TypedProgram


KEY = "render/renderLandscape3d:landscape"
RAW_SHA256 = "fcddc7f09299f53715432bae73e861066e3ac55eed5c1aeea258692ae9a9ca41"
RAW_BYTES = 16888
NORMALIZED_SHA256 = "86f6333c92f1cafef39bc57c9cdbaeb64e478512560e4aacd23de0adac7376af"
NORMALIZED_BYTES = 13795
FUNCTIONS_SHA256 = "36d1154743d47cdb6edc867992da4545aeb374ff0a60cbe47070432fc59cdbb0"
WHOLE_SHA256 = "44d98e90e0ec123e0ca9f6b948ce718ef1ad3572ca0ece252c102b57046b15ae"
INTERFACE_SHA256 = "cdff3f8f71bb53806820041f24e4b068a41d3c0106fe0deedaef856c1070bf2f"
VIEW_TANGENT_SHA256 = "edcfd01378fbeb595df59fe256d77d1b4c354332ccd4576f76a936220066cce3"
VOLUME_SIZE_MAX = 256
DEPTH_KEYS = "render/pointsBillboardRender:depthKeys"
DEPTH_RAW_SHA256 = "1b502635b3035566ef85892e01ffbe0c2e1afcaa9145e31688653d4439898ca1"
DEPTH_WHOLE_SHA256 = "f758ab29342bee0b69f0f5b9f8cbb25e6d2a66db098b5e210777519cd75ebaad"


def _sha(value: object) -> str:
    return hashlib.sha256(repr(value).encode("utf-8")).hexdigest()


def _whole(program: TypedProgram, functions: tuple) -> tuple:
    return (program.key, program.source, program.raw_source,
            program.declarations, functions, program.resources,
            program.body_status, program.local_type_names, program.structs,
            program.uniform_blocks, program.interface_symbols,
            program.builtin_symbols, program.preprocessor_defines)


LIT_KEY = "render/renderLit3d:renderLit3d"
LIT_RAW_SHA256 = "d828f2e4d40ebbf9bcbc8acf3b1492e4748aeb125ddf37a7fb18d89d36be8110"
LIT_TYPED_SHA256 = "ad96dca851b02e74a0de28909fc08500a18feb094761a2e5a618fd8e216082bc"


class ViewMatrix(NamedTuple):
    objects: tuple
    product: TypedExpression | None


def view_matrix(program: TypedProgram, source_hash: str | None) -> ViewMatrix:
    """Bind only the reviewed view rotation reads and depth-key product."""
    from .struct_frontier_profile import _program_nodes

    if program.key == KEY:
        authenticate(program, source_hash)
        expected_id, read_count = 23, 9
    elif program.key == LIT_KEY:
        if (source_hash != LIT_RAW_SHA256
                or hashlib.sha256(program.raw_source.encode()).hexdigest() != LIT_RAW_SHA256
                or _sha(program) != LIT_TYPED_SHA256):
            raise ValueError(f"{LIT_KEY}: view matrix source or tree mismatch")
        expected_id, read_count = 14, 9
    elif program.key == DEPTH_KEYS:
        functions = clear_counted_loop_proofs(program.functions)
        if (source_hash != DEPTH_RAW_SHA256
                or hashlib.sha256(program.raw_source.encode()).hexdigest() != DEPTH_RAW_SHA256
                or _sha(_whole(program, functions)) != DEPTH_WHOLE_SHA256):
            raise ValueError(f"{DEPTH_KEYS}: view matrix source or tree mismatch")
        expected_id, read_count = 5, 1
    else:
        raise ValueError(f"{program.key}: unexpected view matrix")

    matrices = [d for d in program.declarations if d.symbol.type.display() == "mat4"]
    if len(matrices) != 1:
        raise ValueError(f"{program.key}: matrix declaration mismatch")
    declaration = matrices[0]
    symbol = declaration.symbol
    reads = [(n, parent) for _, _, n, parent in _program_nodes(program)
             if n.type.display() == "mat4"]
    if (symbol.name != "viewMatrix" or symbol.storage != "uniform"
            or symbol.id != expected_id or len(reads) != read_count
            or any(n.kind != "id" or n.symbol_id != symbol.id for n, _ in reads)):
        raise ValueError(f"{program.key}: view matrix read mismatch")
    product = None
    if program.key == DEPTH_KEYS:
        node, product = reads[0]
        if (product is None or product.kind != "binary" or product.operator != "*"
                or product.children[0] is not node or product.type.display() != "vec4"
                or product.children[1].type.display() != "vec4"):
            raise ValueError(f"{program.key}: view matrix product mismatch")
    return ViewMatrix((declaration, symbol, *(n for n, _ in reads)), product)


def authenticate(program: TypedProgram, source_hash: str | None):
    """Return the exact bound contract shared by the loop proof and binder."""
    from .runtime_loop_bound_profile import (
        RuntimeLoopBoundContract, RuntimeScalarBoundSeed,
    )

    functions = clear_counted_loop_proofs(program.functions)
    defines = tuple((item.name, item.kind, item.canonical_value)
                    for item in program.preprocessor_defines)
    whole = _whole(program, functions)
    interface = (program.declarations, program.resources,
                 program.local_type_names, program.structs,
                 program.uniform_blocks, program.interface_symbols,
                 program.builtin_symbols, program.preprocessor_defines)
    if (program.key != KEY or source_hash != RAW_SHA256
            or len(program.raw_source.encode("utf-8")) != RAW_BYTES
            or hashlib.sha256(program.raw_source.encode("utf-8")).hexdigest() != RAW_SHA256
            or len(program.source.encode("utf-8")) != NORMALIZED_BYTES
            or hashlib.sha256(program.source.encode("utf-8")).hexdigest() != NORMALIZED_SHA256
            or defines != (("FILTERING", "str", "int"), ("VIEW_MODE", "str", "int"))
            or program.body_status != "analyzed"
            or len(functions) != 22
            or _sha(functions) != FUNCTIONS_SHA256
            or _sha(whole) != WHOLE_SHA256
            or _sha(interface) != INTERFACE_SHA256):
        raise ValueError(f"{KEY}: source, variant, or typed-tree profile mismatch")
    symbols = {item.symbol.name: item.symbol for item in program.declarations}
    volume_size = symbols.get("volumeSize")
    volume_cache = symbols.get("volumeCache")
    analytical_geo = symbols.get("analyticalGeo")
    if (volume_size is None or volume_size.id != 10
            or volume_size.type.display() != "int"
            or volume_size.storage != "uniform"
            or volume_cache is None or volume_cache.id != 5
            or volume_cache.type.display() != "sampler2D"
            or analytical_geo is None or analytical_geo.id != 6
            or analytical_geo.type.display() != "sampler2D"):
        raise ValueError(f"{KEY}: volume atlas interface mismatch")
    view_tangent = symbols.get("viewTanHalfFov")
    if (view_tangent is None or view_tangent.id != 25
            or view_tangent.type.display() != "float"
            or view_tangent.storage != "uniform"):
        raise ValueError(f"{KEY}: perspective tangent uniform mismatch")
    from .struct_frontier_profile import _program_nodes, _span
    sites = tuple((_span(node), _sha(node))
                  for _, _, node, _ in _program_nodes(program)
                  if node.kind == "id" and node.symbol_id == view_tangent.id)
    if len(sites) != 2 or _sha(sites) != VIEW_TANGENT_SHA256:
        raise ValueError(f"{KEY}: perspective tangent reads mismatch")
    seed = RuntimeScalarBoundSeed(
        volume_size.id, VOLUME_SIZE_MAX,
        "runtime-volume-atlas-surface-cap", volume_size)
    return RuntimeLoopBoundContract(
        KEY, seed, "volume-atlas-size", "volumeSize", 1,
        VOLUME_SIZE_MAX, 64,
        f"{KEY} volume atlas shape or size mismatch",
        input_surface_name="volumeCache")


class RelationalRecord(NamedTuple):
    reductions: tuple[TypedExpression, ...]
    relationals: tuple[TypedExpression, ...]
    declarations: tuple[TypedExpression, ...]
    swizzles: tuple[TypedExpression, ...]


def relational_nodes(program: TypedProgram, source_hash: str | None) -> RelationalRecord:
    authenticate(program, source_hash)
    from .struct_frontier_profile import _program_nodes, _span
    callees = {"any", "all", "lessThan", "greaterThan", "equal",
               "notEqual", "lessThanEqual", "greaterThanEqual"}
    entries = tuple((function.name, node.callee, _span(node), _sha(node),
                     node.type.display(),
                     tuple(child.type.display() for child in node.children),
                     parent.kind if parent is not None else None, node)
                    for function, _statement, node, parent in _program_nodes(program)
                    if node.kind == "builtin" and node.callee in callees)
    if (len(entries) != 9
            or _sha(tuple(entry[:-1] for entry in entries))
            != "1fb649f51bb424e29bf4e1e7fce753c5b86fd2ad0ba44d31a81b7bfc444c31bd"
            or sum(entry[1] == "any" for entry in entries) != 4
            or sum(entry[1] == "lessThanEqual" for entry in entries) != 1):
        raise ValueError(f"{KEY}: relational/reduction census mismatch")
    reductions = tuple(entry[-1] for entry in entries if entry[1] == "any")
    relationals = tuple(entry[-1] for entry in entries if entry[1] != "any")
    if any(reduction.children[0] not in relationals for reduction in reductions):
        raise ValueError(f"{KEY}: relational reduction child mismatch")
    declarations = tuple(node for _function, _statement, node, _parent
                         in _program_nodes(program)
                         if node.kind == "declaration"
                         and node.type.display() == "bvec3")
    if (len(declarations) != 1
            or _sha(tuple((_span(item), _sha(item)) for item in declarations))
            != "fb60816e38e41b6ef5b203508830ce5c6d9a11c2146cc5151c2c94ae4880d160"):
        raise ValueError(f"{KEY}: relational local census mismatch")
    swizzles = tuple(node for _function, _statement, node, _parent
                     in _program_nodes(program)
                     if node.kind == "swizzle" and node.children
                     and node.children[0].type.display() == "bvec3")
    if (len(swizzles) != 8
            or _sha(tuple((_span(item), _sha(item), item.member)
                          for item in swizzles))
            != "f9a0427840654cd3d7032a43e443e279222546d2b67acc90ff8fe016219bea74"):
        raise ValueError(f"{KEY}: relational swizzle census mismatch")
    return RelationalRecord(reductions, relationals, declarations, swizzles)


def valid_index(node: TypedExpression, owner: str, matrix_id: int = 23) -> bool:
    base, index = node.children
    if owner == "renderView":
        return (base.type.display() in {"vec3", "ivec3"}
                and index.kind == "id" and index.symbol_id in {143, 151})
    if (owner != "viewToWorld" or index.kind != "literal"
            or index.literal_value not in {0, 1, 2}):
        return False
    if base.kind == "id":
        return base.type.display() == "mat4" and base.symbol_id == matrix_id
    return (base.kind == "index" and base.type.display() == "vec4"
            and valid_index(base, owner, matrix_id))


def axis_indexes(program: TypedProgram, source_hash: str | None) -> tuple[TypedExpression, ...]:
    from .struct_frontier_profile import _program_nodes, _span
    if program.key == LIT_KEY:
        view_matrix(program, source_hash)
        indexes = tuple((f.name, value) for f, _, value, _ in _program_nodes(program)
                        if value.kind == "index")
        if (len(indexes) != 18 or any(owner != "viewToWorld" or not valid_index(node, owner, 14)
                                      for owner, node in indexes)):
            raise ValueError(f"{LIT_KEY}: view rotation index mismatch")
        return tuple(node for _, node in indexes)
    authenticate(program, source_hash)
    entries = tuple((function.name, _span(node), _sha(node),
                     node.type.display(), node.children[0].type.display(),
                     node.children[1].type.display(), node.children[1].kind,
                     parent.kind if parent is not None else None,
                     node.children[0].kind, node)
                    for function, _statement, node, parent in _program_nodes(program)
                    if node.kind == "index")
    if (len(entries) != 37
            or _sha(tuple(entry[:-1] for entry in entries))
            != "894b63817b6ae16b2626a4e002ad4cf4077b3a613c9da386062059a998e50a31"
            or sum(entry[0] == "renderView" for entry in entries) != 19
            or any(not valid_index(entry[-1], entry[0]) for entry in entries)):
        raise ValueError(f"{KEY}: bounded axis-index census mismatch")
    return tuple(entry[-1] for entry in entries)


class SamplerRecord(NamedTuple):
    parameters: tuple
    uses: tuple[TypedExpression, ...]


def borrowed_samplers(program: TypedProgram, source_hash: str | None) -> SamplerRecord:
    authenticate(program, source_hash)
    from .struct_frontier_profile import _program_nodes, _span
    parameters = tuple((function, parameter)
                       for function in program.functions
                       for parameter in function.parameters
                       if parameter.type.kind == "sampler")
    uses = tuple(node for _function, _statement, node, _parent
                 in _program_nodes(program)
                 if node.kind == "id" and node.type.kind == "sampler"
                 and node.symbol_id in {40, 49, 52})
    if (len(parameters) != 3
            or _sha(tuple((function.name, parameter.id, parameter.name,
                           _span(parameter), _sha(parameter))
                          for function, parameter in parameters))
            != "2d6bd4575a6eff6fe75a3d96e4ba56e4906d11eb849aefdd5fef200e0010f99e"
            or len(uses) != 10
            or _sha(tuple((next(function.name for function, _statement, candidate, _parent
                                in _program_nodes(program) if candidate is node),
                           node.symbol_id, _span(node), _sha(node))
                          for node in uses))
            != "9a08623ef9964bad4757a50cc253a3afc02dd2ddd0a985f64c30bc00cd7231ec"):
        raise ValueError(f"{KEY}: borrowed sampler census mismatch")
    return SamplerRecord(parameters, uses)


class ExposureParameter(NamedTuple):
    parameter: tuple
    parameter_object: object
    uses: tuple[TypedExpression, ...]
    constructs: tuple[TypedExpression, ...]
    assigns: tuple[TypedExpression, ...]


def exposed_face_parameter(program: TypedProgram, source_hash: str | None) -> ExposureParameter:
    """Bind the one bvec3 parameter of exposedFace, its id uses and the
    exact bvec3(false) constructor sites the hoisted crossed locals need."""
    authenticate(program, source_hash)
    from .struct_frontier_profile import _program_nodes, _span
    rows: list[tuple] = []
    objects: list[object] = []
    for function in program.functions:
        for ordinal, parameter in enumerate(function.parameters):
            if parameter.type.display() == "bvec3":
                rows.append((function.name, ordinal, parameter.id, parameter.name,
                             _span(parameter), parameter.type.display(),
                             parameter.direction))
                objects.append(parameter)
    if (len(rows) != 1
            or rows[0] != ("exposedFace", 1, 67, "crossed", "197:30-197:43", "bvec3", "in")
            or _sha(tuple(rows))
            != "fcadbdfe07ac0e99919e2fd280524894096acf38556a32f2a69f33ac7e65f3a4"):
        raise ValueError(f"{KEY}: exposed-face parameter mismatch")
    uses = tuple(node for _function, _statement, node, _parent
                 in _program_nodes(program)
                 if node.kind == "id" and getattr(node, "symbol_id", None) == 67)
    if (len(uses) != 6
            or _sha(tuple((next(function.name for function, _statement, candidate, _parent
                                in _program_nodes(program) if candidate is node),
                           _span(node), _sha(node), node.symbol_id)
                          for node in uses))
            != "7dcb557969d25b20232c5269bcb7ea8e0c8d7200e39941c01ce61038f9de6de9"):
        raise ValueError(f"{KEY}: exposed-face parameter use mismatch")
    constructs = tuple(node for _function, _statement, node, _parent
                       in _program_nodes(program)
                       if node.kind == "construct" and node.constructor_type is not None
                       and node.constructor_type.display() == "bvec3")
    if (len(constructs) != 1
            or _sha(tuple((next(function.name for function, _statement, candidate, _parent
                                in _program_nodes(program) if candidate is node),
                           _span(node), _sha(node))
                          for node in constructs))
            != "9349df705d0eb967717e0a760e9554a4569b0023c28339acd1fb15baf0bdf540"):
        raise ValueError(f"{KEY}: exposed-face constructor census mismatch")
    assigns = tuple(node for _function, _statement, node, _parent
                    in _program_nodes(program)
                    if node.kind == "assign" and node.type.display() == "bvec3")
    if (len(assigns) != 1
            or _sha(tuple((next(function.name for function, _statement, candidate, _parent
                                in _program_nodes(program) if candidate is node),
                           _span(node), _sha(node))
                          for node in assigns))
            != "db08be93a386ce2c9b79be13af1fa5f794ed24d9252952426e2a4ab631019316"):
        raise ValueError(f"{KEY}: exposed-face assign census mismatch")
    return ExposureParameter(rows[0], objects[0], uses, constructs, assigns)


def view_call(program: TypedProgram, source_hash: str | None) -> TypedExpression:
    authenticate(program, source_hash)
    from .struct_frontier_profile import _program_nodes, _span
    calls = tuple((function.name, _span(node), _sha(node), node.callee,
                   node.signature_id, node)
                  for function, _statement, node, _parent in _program_nodes(program)
                  if node.kind == "call" and node.type.display() == "void")
    if (len(calls) != 1 or calls[0][3:5] != ("renderView", 90)
            or _sha(tuple(item[:-1] for item in calls))
            != "9765d35008342b6d3806f37dede66d6a71fe1ed9d06a6b9d9a998bcdf422c7c9"):
        raise ValueError(f"{KEY}: view call census mismatch")
    return calls[0][-1]


def validate_metadata(effect: dict) -> None:
    params = effect.get("params", {})
    if (params.get("volumeSize") != {
            "default": 64, "type": "int", "uniform": "volumeSize",
            "ui": {"control": False, "label": "volume size"}}
            or params.get("viewMode", {}).get("choices")
            != {"ortho": 1, "perspective": 2}
            or params.get("filtering", {}).get("choices")
            != {"isosurface": 0, "voxel": 1}):
        raise ValueError(f"{KEY}: volume, view, or filtering metadata mismatch")


__all__ = ["KEY", "authenticate",
           "relational_nodes", "axis_indexes", "borrowed_samplers",
           "view_call", "validate_metadata", "view_matrix"]
