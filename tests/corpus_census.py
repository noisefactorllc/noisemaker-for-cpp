"""Corpus cardinalities derived from the committed vendored/pending split.

Tests that used to pin "212 programs / 211 typed rows / 213 catalog rows /
167 effects" read those facts from here instead. Every value is computed from
the pinned corpus manifest and ``pending.json`` (see
``tools/glslcpp/corpus_ratchet.py``), whose closure over the JS authority's
program set ``check_corpus --check`` enforces, so a count can never silently
drift away from what the authority ships.
"""

from __future__ import annotations

import functools
import hashlib
import json
import pathlib

from tools.glslcpp import check_corpus

ROOT = pathlib.Path(__file__).resolve().parents[1]
CORPUS = ROOT / "tools/glslcpp/corpus" / check_corpus.REVISION
# This retained corpus contains the original classic and particle sources.
RETAINED_REVISION = "fbfd91bafd522b2c0abd9de4baff8b091a97afd7"
RETAINED_CORPUS = CORPUS.with_name(RETAINED_REVISION)
PREPARED_CORPUS = CORPUS.with_name("32d8d3e6a6dbb3dee2dfbcc8d31bd1c52342eca3")
HISTORICAL_REVISION = "0ed489ec46842bffba33ee2ec65a218b6dda51f5"
HISTORICAL_CORPUS = ROOT / "tools/glslcpp/corpus" / HISTORICAL_REVISION
_HISTORICAL_DOCUMENT_SHA256 = {
    "manifest.json": "1feb7bfa85b0ede3bb07fa51e612c33707bce5dad0c621e75c6a644b6b3dcc86",
    "metadata.json": "b6055f69cbe503b562ec939a7654eb87e7dd335837514fe8cc7861a8738fe382",
    "pending.json": "fffd7422e304e57aad01941151f315e187edb2b5954d0e360d46b93e64293601",
}
_RETIRED_ROWS = (
    {"defines": {}, "program_key": "filter/bc:bc"},
    {"defines": {}, "linear_srgb_lane_index_profile": "linear-srgb-colorspace-lane-index-v1",
     "program_key": "filter/colorspace:colorspace"},
    {"defines": {}, "program_key": "filter/hs:hs"},
)


# Restore only the source shapes absent from the current shader edition.
# The original manifest and the pre-expansion key digest are checked below.
_PRE_MOVE_ROWS = (
    {'caustic_word_hash_profile': 'caustic-float-bits-scalar-word-hash-v1',
     'defines': {'NOISE_TYPE': 10},
     'program_key': 'classicNoisedeck/caustic:caustic',
     'runtime_define_profile': 'runtime-defines-generic-v1'},
    {'defines': {},
     'linear_srgb_lane_index_profile': 'linear-srgb-cellnoise-lane-index-v1',
     'program_key': 'classicNoisedeck/cellNoise:cellNoise'},
    {'defines': {'KERNEL': 0, 'SHAPE': 1},
     'mutable_global_array_profile': 'mutable-global-nine-array-cellrefract-v1',
     'program_key': 'classicNoisedeck/cellRefract:cellRefract',
     'runtime_define_profile': 'runtime-defines-generic-v1'},
    {'defines': {}, 'program_key': 'classicNoisedeck/coalesce:coalesce'},
    {'defines': {}, 'program_key': 'classicNoisedeck/composite:composite'},
    {'defines': {'DIRECTION': 2, 'KERNEL': 0, 'LOOP_OFFSET': 10, 'METRIC': 0},
     'mutable_global_array_profile': 'mutable-global-nine-array-kaleido-v1',
     'program_key': 'classicNoisedeck/kaleido:kaleido',
     'runtime_define_profile': 'runtime-defines-generic-v1',
     'scalar_uint_xor_profile': 'scalar-uint-xor-v1'},
    {'defines': {'COLOR_MODE': 2, 'NOISE_TYPE': 10},
     'moodscape_frontend_profile': 'moodscape-runtime-frontend-v1',
     'program_key': 'classicNoisedeck/moodscape:moodscape',
     'runtime_define_profile': 'runtime-defines-generic-v1'},
    {'defines': {'COLOR_MODE': 6, 'LOOP_OFFSET': 300, 'METRIC': 0, 'NOISE_TYPE': 10, 'REFRACT_MODE': 2},
     'noise_frontend_profile': 'classic-noise-frontend-admission-v1',
     'program_key': 'classicNoisedeck/noise:noise',
     'runtime_define_profile': 'runtime-defines-generic-v1'},
    {'defines': {}, 'program_key': 'classicNoisedeck/refract:refract'},
    {'defines': {'LOOP_A_OFFSET': 40, 'LOOP_B_OFFSET': 30},
     'linear_srgb_lane_index_profile': 'linear-srgb-shapes-lane-index-v1',
     'program_key': 'classicNoisedeck/shapes:shapes',
     'runtime_define_profile': 'runtime-defines-generic-v1',
     'scalar_uint_xor_profile': 'scalar-uint-xor-v1',
     'shapes_float_bits_ingress_profile': 'shapes-float-bits-ingress-v1',
     'shapes_rvalue_assign_profile': 'shapes-rvalue-assign-v1'},
    {'defines': {}, 'program_key': 'classicNoisedeck/splat:splat'},
    {'defines': {}, 'program_key': 'filter/fibers:fibersBlend'},
    {'defines': {}, 'program_key': 'filter/scratches:scratchesBlend'},
    {'defines': {}, 'program_key': 'filter/strayHair:strayHairBlend'},
)


def prepared_defaults(key: str) -> dict:
    from tools.glslcpp.check_semantics import _program_defaults

    metadata = (PREPARED_CORPUS / "metadata.json").read_bytes()
    if hashlib.sha256(metadata).hexdigest() != "eefe3f3218268baec734483288828daf651365e3c886cbb9550b31e7fb85a6e7":
        raise AssertionError("prepared program metadata drift")
    return _program_defaults(json.loads(metadata), key)


def retained_defaults(key: str) -> dict:
    from tools.glslcpp.check_semantics import _program_defaults

    metadata = json.loads((RETAINED_CORPUS / "metadata.json").read_bytes())
    return _program_defaults(metadata, key)


def historical_document(name: str) -> dict:
    """Read an immutable historical authority document, checking its original bytes."""
    raw = (HISTORICAL_CORPUS / name).read_bytes()
    if hashlib.sha256(raw).hexdigest() != _HISTORICAL_DOCUMENT_SHA256[name]:
        raise AssertionError(f"historical authority document drift: {name}")
    return json.loads(raw)
# The two frozen-fragment programs dispatched through hand-written legacy
# factories as well as their typed rows (src/generated/filter_invert.cpp,
# synth_solid.cpp): the catalog carries both physical rows for each.
LEGACY_DUPLICATE_KEYS = ("filter/invert:inv", "synth/solid:solid")


@functools.lru_cache(maxsize=None)
def manifest_programs() -> tuple[dict, ...]:
    return tuple(json.loads((CORPUS / "manifest.json").read_text(encoding="utf-8"))["programs"])


@functools.lru_cache(maxsize=None)
def pending() -> dict:
    return json.loads((CORPUS / "pending.json").read_text(encoding="utf-8"))


def vendored_count() -> int:
    return len(manifest_programs())


def pending_count() -> int:
    return len(pending()["pending"])


def authority_program_count() -> int:
    return len(pending()["authority"]["programs"])


def metadata_effect_count() -> int:
    return len({entry["effect_id"] for entry in manifest_programs()})


def typed_keys() -> list[str]:
    """Fragment factory keys, excluding scatter and the exact whole-pass mesh route."""
    return sorted(entry["program_key"] for entry in manifest_programs()
                  if entry["runtime_key"] is not None
                  and entry["program_key"] != "render/meshRender:render")


def typed_count() -> int:
    return len(typed_keys())


def mrt_keys() -> list[str]:
    return sorted(entry["program_key"] for entry in manifest_programs() if len(entry["outputs"]) > 1)


def single_output_typed_count() -> int:
    return typed_count() - len(set(mrt_keys()) & set(typed_keys()))


def _route_row_extras(doc: dict) -> int:
    """Extra route rows beyond one per program.

    One extra row per additional DISTINCT binding projection of a multi-bound
    program. The generated route table shares one row among bindings whose
    whole descriptor is byte-identical -- the executor refuses a byte-identical
    duplicate of a descriptor as a generation defect -- so extras count
    distinct projections, not bindings. Distinctness mirrors the generator's
    descriptor: the row's samplers (a binding may swap the sampler set), the
    binding's ordered outputs, and the binding's output extent.
    """
    extra = 0
    mrt = set(mrt_keys())
    for row in doc["canonical_programs"]:
        if row["program_key"] in mrt:
            continue
        bindings = row.get("binding_outputs", [])
        if not bindings:
            continue
        distinct = {(json.dumps(binding.get("samplers", row["samplers"]), sort_keys=True),
                     json.dumps(binding["outputs"], sort_keys=True),
                     json.dumps(binding["extent"], sort_keys=True))
                    for binding in bindings}
        extra += len(distinct) - 1
    return extra


@functools.lru_cache(maxsize=None)
def single_output_route_row_count() -> int:
    doc = json.loads((ROOT / "src/effects/generated/backend_compatibility.json").read_text(encoding="utf-8"))
    return single_output_typed_count() + _route_row_extras(doc)


def catalog_row_count() -> int:
    """Physical single-output KernelFactory rows: typed rows plus the legacy duplicates."""
    return single_output_typed_count() + len(LEGACY_DUPLICATE_KEYS)


def ordinal(key: str) -> int:
    """A program's live sorted ordinal in the typed slice (its `typed_<n>` namespace)."""
    return typed_keys().index(key)


def typed_key_sha256() -> str:
    import hashlib

    return hashlib.sha256(("\n".join(typed_keys()) + "\n").encode()).hexdigest()


# The typed slice immediately before the corpus expansion that introduced the
# vendored/pending ratchet: 211 rows with this exact sorted key-list digest.
# Milestone reconstructions and "row landed at ordinal N" pins that predate the
# expansion are measured on the explicitly reconstructed historical slice.
PRE_EXPANSION_TYPED_KEY_SHA256 = "29a148b26cfe4f550ac82325810655eb0e5ffad2c3a4e5241e42600bac9f76c1"


@functools.lru_cache(maxsize=None)
def expansion_keys() -> frozenset[str]:
    """Corpus programs vendored by the authority-projected expansion.

    Derived, not listed: exactly the vendored programs whose effect metadata was
    projected from the authority record (metadata provenance
    ``authority_projected``) rather than carried by the pre-expansion snapshot.
    """
    metadata = json.loads((CORPUS / "metadata.json").read_text(encoding="utf-8"))
    projected = set(metadata["provenance"].get("authority_projected", []))
    return frozenset(entry["program_key"] for entry in manifest_programs() if entry["effect_id"] in projected)


def pre_expansion_capabilities(capabilities: list[str] | tuple[str, ...]) -> list[str]:
    """Preserve the original declaration order without the later math builtins."""
    return [name for name in capabilities if name not in {"asin", "asinh", "cosh", "sinh"}]


def without_expansion(spec: dict, *, keep_current_capabilities: bool = False) -> dict:
    """Reconstruct the historical pre-expansion slice from the live carriers.

    Restore only the explicitly retired rows from the old authority;
    later authority additions and expansion rows do not belong to this slice.
    The original 211-row key digest remains mandatory.
    Keep the live vocabulary only for current checks and manifests
    whose recorded digests already include the later math builtins.
    """
    import copy
    import hashlib

    if spec.get("revision") not in {HISTORICAL_REVISION, CORPUS.name}:
        raise AssertionError("historical slice projection requires a known authority revision")
    result = copy.deepcopy(spec)
    if not keep_current_capabilities:
        result["capabilities"] = pre_expansion_capabilities(result["capabilities"])
    historical = historical_document("manifest.json")
    known = (set(typed_keys()) if spec["revision"] != HISTORICAL_REVISION else
             {item["program_key"] for item in historical["programs"]
              if item["runtime_key"] is not None})
    unknown = {item["program_key"] for item in result["programs"]} - known
    if unknown:
        raise AssertionError(f"historical slice projection contains unknown authority keys: {sorted(unknown)}")
    from types import SimpleNamespace
    from tools.glslcpp.frontend import prng_boolean_mix_select_profile as prng
    field = "prng_boolean_mix_select_profile"
    carriers = [row for row in result["programs"] if field in row]
    if spec["revision"] == HISTORICAL_REVISION:
        if carriers:
            raise AssertionError("historical PRNG projection drift: carrier on historical source")
    else:
        current_keys = (prng.KEYS & known) - {"synth/noise:noise"}
        selected = [row for row in result["programs"] if row["program_key"] in current_keys]
        if (len(selected) != len(current_keys)
                or {row["program_key"] for row in selected} != current_keys
                or len(carriers) != len(selected)
                or any(row.get(field) != prng.PROFILE for row in selected)):
            raise AssertionError("historical PRNG projection drift: current carrier census or identity")
        entries = {entry["program_key"]: entry for entry in manifest_programs()}
        for row in selected:
            key = row["program_key"]
            entry = entries[key]
            raw = (CORPUS / entry["source"]).read_bytes()
            if (hashlib.sha256(raw).hexdigest() != entry["raw_sha256"]
                    or not prng.requires_profile(SimpleNamespace(key=key, raw_source=raw.decode("utf-8")))):
                raise AssertionError("historical PRNG projection drift: current source identity")
            del row[field]
        for row in result["programs"]:
            if row["program_key"] == "synth/noise:noise":
                if row["defines"].pop("COLOR_MODE", None) != 1:
                    raise AssertionError("current Noise color mode drift")
        result["programs"].extend(copy.deepcopy(_PRE_MOVE_ROWS))
    metadata = historical_document("metadata.json")
    projected = set(metadata["provenance"].get("authority_projected", []))
    historical_keys = {item["program_key"] for item in historical["programs"]
                       if item["runtime_key"] is not None and item["effect_id"] not in projected}
    result["programs"] = [item for item in result["programs"]
                          if item["program_key"] in historical_keys]
    if spec["revision"] != HISTORICAL_REVISION:
        # These runtime carriers were added after the frozen authority. Keep
        # the older carriers and require the exact new rows before projecting.
        later_runtime_keys = {
            "classicNoisedeck/caustic:caustic",
            "classicNoisedeck/cellRefract:cellRefract",
            "classicNoisedeck/effects:effects",
            "classicNoisedeck/kaleido:kaleido",
            "classicNoisedeck/moodscape:moodscape",
            "classicNoisedeck/noise:noise",
            "classicNoisedeck/shapes:shapes",
            "filter/emboss:emboss",
            "filter/extrude:extrude",
            "filter/halftone:halftone",
            "filter/hatch:hatch",
            "filter/lowPoly:lowPoly",
            "filter/strokes:stkSmear",
            "filter/texture:texture",
            "synth/perlin:perlin",
            "synth/shape:shape",
        }
        carried = {item["program_key"] for item in result["programs"]
                   if item["program_key"] in later_runtime_keys
                   and item.get("runtime_define_profile") == "runtime-defines-generic-v1"}
        if carried != later_runtime_keys:
            raise AssertionError("historical runtime carrier census drift")
        for item in result["programs"]:
            if item["program_key"] in later_runtime_keys:
                if item.pop("runtime_define_profile") != "runtime-defines-generic-v1":
                    raise AssertionError("historical runtime carrier identity drift")
            if item["program_key"] == "classicNoisedeck/moodscape:moodscape":
                if item.get("moodscape_frontend_profile") != "moodscape-runtime-frontend-v1":
                    raise AssertionError("historical Moodscape frontend carrier identity drift")
                item["moodscape_frontend_profile"] = "moodscape-frontend-admission-v1"
        # The 6f98d26a corpus moved Stipple off the derivative screen onto its
        # fixed-point carrier and gave Craquelure the scalar uint right-shift
        # carrier. The frozen authority's rows carry the older shapes.
        projected = {"filter/stipple:stipple": (
                         "stipple_fixed_point_profile", "stipple-fixed-point-v1",
                         "derivative_admission_profile", "derivative-admission-v1"),
                     "filter/craquelure:craquelure": (
                         "hash_scalar_uint_rshift_profile", "hash-scalar-uint-rshift-v1",
                         None, None)}
        if {item["program_key"] for item in result["programs"]
                if item["program_key"] in projected} != set(projected):
            raise AssertionError("historical 6f98d26a carrier census drift")
        for index, item in enumerate(result["programs"]):
            if item["program_key"] not in projected:
                continue
            field, profile, older_field, older_profile = projected[item["program_key"]]
            if item.pop(field, None) != profile or (
                    older_field is not None and older_field in item):
                raise AssertionError("historical 6f98d26a carrier identity drift")
            if older_field is not None:
                item[older_field] = older_profile
            result["programs"][index] = dict(sorted(item.items()))
        present = {item["program_key"] for item in result["programs"]}
        result["programs"].extend(copy.deepcopy(item) for item in _RETIRED_ROWS
                                  if item["program_key"] not in present)
    result["programs"].sort(key=lambda item: item["program_key"])
    result["revision"] = HISTORICAL_REVISION
    result["compatibility_transforms"]["filter/corrupt:corrupt"] = "corrupt-sample-uv-alias-v1"
    # The historical authority's vector equality was an always-truthy typed
    # array (fixed at 8ae8e2a) and coalesce aliased its UVs (fixed by 26d6f42).
    result["compatibility_transforms"]["classicNoisedeck/coalesce:coalesce"] = "coalesce-uv-alias-v1"
    result["compatibility_transforms"]["classicNoisedeck/refract:refract"] = (
        "refract-truthy-vector-conditional-noop-v1")
    result["custom_comparer_profiles"]["classicNoisedeck/lensDistortion:lensDistortion"] = (
        "canonical-js-vector-equality-result-truthiness-v1")
    keys = [item["program_key"] for item in result["programs"]]
    digest = hashlib.sha256(("\n".join(keys) + "\n").encode()).hexdigest()
    if digest != PRE_EXPANSION_TYPED_KEY_SHA256:
        raise AssertionError(f"pre-expansion projection drift: {len(keys)} rows, key sha {digest}")
    return result


def pre_expansion_manifest(manifest: dict) -> dict:
    """Return the original 212-program corpus, independently of the live census."""
    import copy

    revision = manifest.get("revision")
    if revision not in {HISTORICAL_REVISION, CORPUS.name}:
        raise AssertionError("historical manifest projection requires a known authority revision")
    pinned = json.loads((ROOT / "tools/glslcpp/corpus" / revision / "manifest.json").read_text())
    if manifest != pinned:
        raise AssertionError("historical manifest projection requires the exact pinned manifest")
    result = copy.deepcopy(historical_document("manifest.json"))
    projected = set(historical_document("metadata.json")["provenance"].get("authority_projected", []))
    result["programs"] = [item for item in result["programs"] if item["effect_id"] not in projected]
    if len(result["programs"]) != 212:
        raise AssertionError(f"pre-expansion corpus projection drift: {len(result['programs'])} programs")
    return result
