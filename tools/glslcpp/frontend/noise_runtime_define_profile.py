"""Authenticated dynamic-define normalization for ``synth/noise``.

Noise's selector defines are uniforms in the native runtime.  The GLSL
source declares ``base`` only in the nested ``LOOP_OFFSET == 300`` branches;
the dynamic preprocessor lowers those branches to ordinary statements, so the
declaration must be hoisted before semantic analysis.  This transform is
deliberately source-locked.
"""

from __future__ import annotations

import hashlib


KEY = "synth/noise:noise"
PROFILE = "runtime-defines-noise-v1"
DYNAMIC_DEFINES = {"NOISE_TYPE": "int", "LOOP_OFFSET": "int", "COLOR_MODE": "int"}
NOISE_TYPE_CHOICES = frozenset({0, 1, 2, 3, 4, 5, 6, 10, 11})
LOOP_OFFSET_CHOICES = frozenset(
    {10, 20, 30, 40, 50, 60, 70, 80, 90, 100, 110, 120, 200, 210, 300, 400, 410})

RAW_SOURCE_SHA256 = "607378cb929b309b826bca05580769c18e93000faa7afdc69d9b7d57dff6fb7e"
RAW_SOURCE_BYTES = 18200
_BASE_ANCHOR = "    vec2 lf = vec2(1.0);"
_BASE_HOIST = "    vec2 lf = vec2(1.0); float base = 0.0;"
_BASE_REPLACEMENTS = (
    ("    float base = map(75.0, 1.0, 100.0, 40.0, 1.0);", "    base = 10.84848403930664;"),
    ("    float base = map(75.0, 1.0, 100.0, 6.0, 0.5);", "    base = 1.8888888359069824;"),
    ("    float base = map(75.0, 1.0, 100.0, 20.0, 3.0);", "    base = 7.292929649353027;"),
)
TRANSFORMED_SOURCE_SHA256 = "442aac89d1139e38297d8207d5947d9c537809a459bc3d83f41cabc5541d674a"
TRANSFORMED_SOURCE_BYTES = 18691
NORMALIZED_SOURCE_SHA256 = "9d7402a97d3c4c16da84d8f3fdb0bd023be1309ebee1d89e4f647add11eebd5c"
NORMALIZED_SOURCE_BYTES = 17714
PRE_RUNTIME_FUNCTIONS_SHA256 = "7a108b18558f1cc49ef3d72c920d10efa783dcc6e9307d45f380628084c819d1"
PRE_RUNTIME_WHOLE_SHA256 = "50315c638cd628ce050b74ecb844ea209ed3cbfe8e305d7ab10402936d3a09d2"
POST_RUNTIME_FUNCTIONS_SHA256 = "5ea4a81cebc9b24fc0e54337d2c9dbdb0c4c567af0caae1d35fbb36ab5b9337e"
POST_RUNTIME_WHOLE_SHA256 = "8cc522d64f741c82f3c8fd5fb25f9fe82005fb00480b8523d4a2cc652de1c129"


_CURRENT_HASH = "2703bd48e6beac565f973b5bb2569c53bf5dacaa26febe19efed2198b500f12d"
_SOURCE_VARIANTS = {
    _CURRENT_HASH: {'METAL_LOWERED_LINES': 19,
                    'FUNCTION_COUNT': 54,
                    'DECLARATION_COUNT': 21,
                    'GLOBAL_COORD_ID': 37,
                    'RAW_SOURCE_SHA256': '2703bd48e6beac565f973b5bb2569c53bf5dacaa26febe19efed2198b500f12d',
                    'RAW_SOURCE_BYTES': 21871,
                    'TRANSFORMED_SOURCE_SHA256': '78e5b1cf8ef09c01658d5d9488ac5e3a5a9a9f835ecc4ad16b70f5d63fb01ebf',
                    'TRANSFORMED_SOURCE_BYTES': 22977,
                    'NORMALIZED_SOURCE_SHA256': 'aa9fa71288c015b49b6645de87a8512e0131ea74b765d54c36dcf8553522887d',
                    'NORMALIZED_SOURCE_BYTES': 23395,
                    'PRE_RUNTIME_FUNCTIONS_SHA256': 'a63e8c5edc29533e6a99f0c647d1bfa8dae22c4b4fc77cb2a0df4c51af2345e2',
                    'PRE_RUNTIME_WHOLE_SHA256': '677d293f52da12c7423857fc70148c166f78194e7b022a9fa3b66291beef653c',
                    'POST_RUNTIME_FUNCTIONS_SHA256': 'c685b7f3ed6213007a6f53df0a75c3077a2eeeef84af51c0360455eb67f0ce39',
                    'POST_RUNTIME_WHOLE_SHA256': '43d80d97d2da09e7cb805faa8517882d0a356a722f62b2c55076f75485762374'},
    RAW_SOURCE_SHA256: {
        'RAW_SOURCE_SHA256': RAW_SOURCE_SHA256,
        'RAW_SOURCE_BYTES': RAW_SOURCE_BYTES,
        'TRANSFORMED_SOURCE_SHA256': TRANSFORMED_SOURCE_SHA256,
        'TRANSFORMED_SOURCE_BYTES': TRANSFORMED_SOURCE_BYTES,
        'NORMALIZED_SOURCE_SHA256': NORMALIZED_SOURCE_SHA256,
        'NORMALIZED_SOURCE_BYTES': NORMALIZED_SOURCE_BYTES,
        'PRE_RUNTIME_FUNCTIONS_SHA256': PRE_RUNTIME_FUNCTIONS_SHA256,
        'PRE_RUNTIME_WHOLE_SHA256': PRE_RUNTIME_WHOLE_SHA256,
        'POST_RUNTIME_FUNCTIONS_SHA256': POST_RUNTIME_FUNCTIONS_SHA256,
        'POST_RUNTIME_WHOLE_SHA256': POST_RUNTIME_WHOLE_SHA256,
        'METAL_LOWERED_LINES': 9,
        'FUNCTION_COUNT': 36,
    },
    '410a98f0d4ec80acde225cb5366a3bbaf752e5743f99bcd651a2c3cbb6cc3274': {'RAW_SOURCE_SHA256': '410a98f0d4ec80acde225cb5366a3bbaf752e5743f99bcd651a2c3cbb6cc3274',
 'RAW_SOURCE_BYTES': 18131,
 'TRANSFORMED_SOURCE_SHA256': '39edc72e1aafd638866a116afa10222f9daeb9770952fd625ba285f96cf9f2c2',
 'TRANSFORMED_SOURCE_BYTES': 18088,
 'NORMALIZED_SOURCE_SHA256': 'eac249201e5b732373401cad9b63c71d57e76dbd3b6c5f075098ba57f71e569a',
 'NORMALIZED_SOURCE_BYTES': 17259,
 'PRE_RUNTIME_FUNCTIONS_SHA256': '076bd00c7aefad0711bea02f9aa36390f64c98d46012ca46dea4d7a3f66663a8',
 'PRE_RUNTIME_WHOLE_SHA256': '1c2738cea1ffab42470761d05bd09b7bb81b7b5c3391b3cce5890b66b575482a',
 'POST_RUNTIME_FUNCTIONS_SHA256': 'eaccc05b3c8d7433dc28e5c5abfc075467630e7f3022c6577fe39426783ae3a2',
 'POST_RUNTIME_WHOLE_SHA256': 'de3134fd32b928ec4d7116e41dc54fdbafd4676aedaf32fc8cd0f2fabd84ca6b',
 'FUNCTION_COUNT': 35,
}}


def _source_variant(source_hash):
    site = _SOURCE_VARIANTS.get(source_hash)
    if site is None:
        raise _fail("dynamic source or interface fingerprint mismatch")
    return site


def _fail(message: str) -> ValueError:
    return ValueError(f"{PROFILE}: {message}")


def _sha(value: object) -> str:
    return hashlib.sha256(repr(value).encode("utf-8")).hexdigest()


def _whole(program: object) -> str:
    return _sha((program.key, program.source, program.raw_source,
                 program.declarations, program.functions, program.resources,
                 program.body_status, program.local_type_names, program.structs,
                 program.uniform_blocks, program.interface_symbols,
                 program.builtin_symbols, program.counted_loop_proof,
                 program.preprocessor_defines))


def _lower_current_selectors(source: str) -> str:
    """Expand the bounded norm lookup and independent sRGB lane writes."""
    from struct import pack, unpack

    table = "const float SIMPLEX_INV_NORM[8] = float[8]("
    lookup = "SIMPLEX_INV_NORM[clamp(octCount, 1, 8) - 1]"
    loop = "    for (int i = 0; i < 3; ++i) {\n"
    if any(source.count(site) != 1 for site in (table, lookup, loop, "octCount++;")):
        raise _fail("noise selector census mismatch")
    start = source.index(table)
    end = source.index(");", start + len(table))
    entries = source[start + len(table):end].split(",")
    if len(entries) != 8:
        raise _fail("noise norm table extent mismatch")
    # The reference materializes the table as float32 constants. The
    # endpoints implement the original clamp for out-of-range indices.
    values = [repr(unpack("!f", pack("!f", float(x)))[0]) for x in entries]
    selected = values[-1]
    for i in range(len(values) - 1, 0, -1):
        selected = f"(octCount <= {i} ? {values[i - 1]} : {selected})"
    source = (source[:start] + source[end + 2:]).replace(lookup, selected, 1)
    source = source.replace("octCount++;", "octCount += 1;", 1)
    start = source.index(loop)
    end = source.index("\n    }\n    return srgb;", start)
    body = source[start + len(loop):end]
    if body.count("srgb[i]") != 2 or body.count("clamped[i]") != 3:
        raise _fail("sRGB lane census mismatch")
    lanes = "\n".join(body.replace("[i]", "." + channel) for channel in "rgb")
    return source[:start] + lanes + source[end + len("\n    }"):]


def transform_source(source: str, program_key: str = KEY) -> str:
    """Apply the authenticated dynamic-define transform."""
    if program_key != KEY:
        raise _fail("program key mismatch")
    raw = source.encode("utf-8")
    site = _source_variant(hashlib.sha256(raw).hexdigest())
    if len(raw) != site["RAW_SOURCE_BYTES"] or hashlib.sha256(raw).hexdigest() != site["RAW_SOURCE_SHA256"]:
        raise _fail("source hash mismatch")
    if source.count(_BASE_ANCHOR) != 1:
        raise _fail("base hoist anchor census mismatch")
    if any(source.count(target) != 1 for target, _ in _BASE_REPLACEMENTS):
        raise _fail("base declaration census mismatch")
    transformed = source.replace(_BASE_ANCHOR, _BASE_HOIST, 1)
    for target, replacement in _BASE_REPLACEMENTS:
        transformed = transformed.replace(target, replacement, 1)
    if site.get("METAL_LOWERED_LINES"):
        from .metal_noise_lowering import apply as apply_metal_noise
        transformed = apply_metal_noise(transformed)
    if site["RAW_SOURCE_SHA256"] == _CURRENT_HASH:
        transformed = _lower_current_selectors(transformed)
    encoded = transformed.encode("utf-8")
    if (len(encoded) != site["TRANSFORMED_SOURCE_BYTES"]
            or hashlib.sha256(encoded).hexdigest() != site["TRANSFORMED_SOURCE_SHA256"]):
        raise _fail("transformed source fingerprint mismatch")
    lowered_lines = site.get("METAL_LOWERED_LINES", 0)
    if len(source.splitlines()) + lowered_lines != len(transformed.splitlines()):
        raise _fail("transform changed source line count")
    return transformed


def is_dynamic_program(program: object) -> bool:
    if getattr(program, "key", None) != KEY:
        return False
    defines = tuple((item.name, item.kind, item.canonical_value)
                    for item in getattr(program, "preprocessor_defines", ()))
    selectors = (("LOOP_OFFSET", "str", "int"), ("NOISE_TYPE", "str", "int"))
    if hashlib.sha256(program.raw_source.encode("utf-8")).hexdigest() == _CURRENT_HASH:
        selectors = (("COLOR_MODE", "str", "int"), *selectors)
    return defines == selectors


def authenticate_source(program: object, source_hash: str | None) -> None:
    """Check the complete dynamic source identity before carrier proofs run."""
    if not is_dynamic_program(program):
        raise _fail("dynamic Noise program identity mismatch")
    site = _source_variant(source_hash)
    raw = program.raw_source.encode("utf-8")
    if (source_hash != site["RAW_SOURCE_SHA256"] or len(raw) != site["RAW_SOURCE_BYTES"]
            or hashlib.sha256(raw).hexdigest() != site["RAW_SOURCE_SHA256"]
            or len(program.source.encode("utf-8")) != site["NORMALIZED_SOURCE_BYTES"]
            or hashlib.sha256(program.source.encode("utf-8")).hexdigest()
            != site["NORMALIZED_SOURCE_SHA256"]
            or len(program.functions) != site["FUNCTION_COUNT"]
            or len(program.declarations) != site.get("DECLARATION_COUNT", 17)):
        raise _fail("dynamic source or interface fingerprint mismatch")


def authenticate_runtime_loop(program: object, source_hash: str | None,
                              profile: str | None):
    from .runtime_loop_bound_profile import (
        RuntimeLoopBoundContract, RuntimeScalarBoundSeed,
        validate_runtime_loop_contract)

    if not is_dynamic_program(program):
        return None
    if profile != "runtime-loop-bound-v1":
        raise _fail("exact runtime-loop-bound profile required")
    authenticate_source(program, source_hash)
    site = _source_variant(source_hash)
    if ((_sha(program.functions), _whole(program)) not in {
            (site["PRE_RUNTIME_FUNCTIONS_SHA256"], site["PRE_RUNTIME_WHOLE_SHA256"]),
            (site["POST_RUNTIME_FUNCTIONS_SHA256"], site["POST_RUNTIME_WHOLE_SHA256"])}):
        raise _fail("dynamic typed tree fingerprint mismatch")
    octaves = next((item.symbol for item in program.declarations
                    if item.symbol.name == "octaves"), None)
    helper = next((item for item in program.functions if item.name == "multires"), None)
    if octaves is None or helper is None or len(helper.parameters) != 5:
        raise _fail("octaves runtime-loop identity mismatch")
    parameter = helper.parameters[2]
    if parameter.name != "oct" or parameter.type.display() != "int":
        raise _fail("octaves runtime-loop parameter mismatch")
    seed = RuntimeScalarBoundSeed(parameter.id, 8,
                                  "runtime-metadata-uniform-direct-parameter",
                                  parameter)
    return validate_runtime_loop_contract(RuntimeLoopBoundContract(
        KEY, seed, "integer-range", "octaves", 1, 8, 2,
        f"{KEY} octaves must be in [1,8]"))


def authenticate_scalar_xor(program: object, source_hash: str | None,
                            profile: str | None):
    from .scalar_uint_xor_profile import _collect

    if not is_dynamic_program(program):
        return None
    if profile != "scalar-uint-xor-v1":
        raise _fail("exact scalar uint XOR profile required")
    authenticate_source(program, source_hash)
    site = _source_variant(source_hash)
    if (_sha(program.functions) != site["POST_RUNTIME_FUNCTIONS_SHA256"]
            or _whole(program) != site["POST_RUNTIME_WHOLE_SHA256"]):
        raise _fail("post-runtime dynamic typed tree fingerprint mismatch")
    xors, parents, owners, _ = _collect(program)
    if source_hash == _CURRENT_HASH:
        # Shared module functions are independently authenticated and bound
        # to native helpers. Only the lattice jitter belongs to this profile.
        xors = [x for x in xors if owners[id(x)].name == "constantFromLatticeWithOffset"]
    if len(xors) != 3 or len({id(item) for item in xors}) != 3:
        raise _fail("scalar uint XOR census mismatch")
    if any(item.type.display() != "uint" or len(item.children) != 2
           or any(child.type.display() != "uint" for child in item.children)
           for item in xors):
        raise _fail("scalar uint XOR type mismatch")
    return tuple(xors)


def authenticate_noise_ingress(program: object, source_hash: str | None,
                               profile: str | None):
    from .scalar_uint_xor_profile import _walk_statement

    xors = authenticate_scalar_xor(program, source_hash, profile)
    if xors is None:
        return None
    located = []
    for function in program.functions:
        for statement in function.body:
            for value, _ in _walk_statement(statement):
                if value.kind == "builtin" and value.callee == "floatBitsToUint":
                    located.append(value)
    if len(located) != 1:
        raise _fail("float-bit ingress census mismatch")
    return tuple(located)


def dynamic_frame_contract(program: object):
    from .mutable_global_frame_profile import FrameContract, FrameField

    if not is_dynamic_program(program):
        raise _fail("dynamic Noise frame identity mismatch")
    site = _source_variant(hashlib.sha256(program.raw_source.encode("utf-8")).hexdigest())
    field = FrameField(site.get("GLOBAL_COORD_ID", 17), "globalCoord", "vec2", "glsl::Vec2", 2,
                       "per-lane-f32", "new Float32Array([0, 0])",
                       "float32-array")
    return FrameContract("Frame", "frame", "pixel", True, "const Frame& frame",
                         "const Frame&", 2, "main", (field,))


def authenticate_frame(program: object, source_hash: str | None,
                       profile: str | None):
    if not is_dynamic_program(program):
        return None
    if profile != "mutable-global-frame-noise-v1":
        raise _fail("exact mutable-global frame profile required")
    authenticate_source(program, source_hash)
    fields = tuple(item for item in program.declarations
                   if item.symbol.name == "globalCoord"
                   and item.symbol.storage == "global"
                   and item.type.display() == "vec2")
    if len(fields) != 1 or not fields[0].symbol.writable:
        raise _fail("globalCoord frame census mismatch")
    return fields


__all__ = [
    "DYNAMIC_DEFINES", "KEY", "LOOP_OFFSET_CHOICES", "NOISE_TYPE_CHOICES",
    "PROFILE", "RAW_SOURCE_BYTES", "RAW_SOURCE_SHA256",
    "TRANSFORMED_SOURCE_BYTES", "TRANSFORMED_SOURCE_SHA256", "transform_source",
]
