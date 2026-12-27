#pragma once

#include "noisemaker/effects/catalog_types.hpp"
#include "noisemaker/generated/catalog.hpp"
#include "noisemaker/dsl/error.hpp"

#include <cstddef>
#include <array>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace noisemaker::effects {
struct EffectCatalog;
}  // namespace noisemaker::effects

namespace noisemaker::graph {

struct SurfaceReference {
  enum class Kind { none, input, named };
  Kind kind = Kind::none;
  std::string name;
  std::size_t index = 0;
  dsl::SourceLocation loc{};

  static SurfaceReference none(dsl::SourceLocation loc = {}) { return {Kind::none, {}, 0, std::move(loc)}; }
  static SurfaceReference input(dsl::SourceLocation loc = {}) { return {Kind::input, {}, 0, std::move(loc)}; }
  static SurfaceReference named(std::string value, std::size_t surface_index,
                                dsl::SourceLocation loc = {}) {
    return {Kind::named, std::move(value), surface_index, std::move(loc)};
  }
};

struct PlanValue {
  // `oscillator` is an `osc(...)` automation value: `number` holds the oscKind
  // (0-6) and `array` its five fields in order -- min, max, speed, offset,
  // seed -- each a number or a nested oscillator. It is resolved to a number
  // per render, never bound as-is.
  enum class Kind { null_value, boolean, number, string, array, surface, oscillator, osc_effect_call };
  Kind kind = Kind::null_value;
  bool boolean = false;
  double number = 0.0;
  std::string string;
  std::vector<PlanValue> array;
  SurfaceReference surface{};

  static PlanValue null() { return {}; }
  // Internal marker for an `osc()` call the authority treats as a call to an
  // effect named `osc` (no type keyword, no oscKind first positional, some
  // arguments, and not every keyword an oscillator field). It never enters a
  // render plan: argument resolution converts it to the parameter default.
  static PlanValue osc_effect_call() { PlanValue result; result.kind = Kind::osc_effect_call; return result; }
  static PlanValue boolean_value(bool value) { PlanValue result; result.kind = Kind::boolean; result.boolean = value; return result; }
  static PlanValue number_value(double value) { PlanValue result; result.kind = Kind::number; result.number = value; return result; }
  static PlanValue string_value(std::string value) { PlanValue result; result.kind = Kind::string; result.string = std::move(value); return result; }
  static PlanValue array_value(std::vector<PlanValue> value) { PlanValue result; result.kind = Kind::array; result.array = std::move(value); return result; }
  static PlanValue surface_value(SurfaceReference value) { PlanValue result; result.kind = Kind::surface; result.surface = std::move(value); return result; }
  static PlanValue oscillator_value(int osc_type, PlanValue min, PlanValue max, PlanValue speed,
                                    PlanValue offset, PlanValue seed) {
    PlanValue result;
    result.kind = Kind::oscillator;
    result.number = osc_type;
    result.array = {std::move(min), std::move(max), std::move(speed), std::move(offset), std::move(seed)};
    return result;
  }
};

struct ParameterBinding { std::string name; PlanValue value; };
struct EffectIdentity { std::string id; std::string domain; std::string kind; };
struct PassIdentity { std::size_t index = 0; std::string name; std::string program_key; };

struct AvailabilityReason { std::string code; std::string detail; };
enum class AvailabilityStatus { compatible, scatter, missing, incompatible };
struct CompatibilityBinding {
  std::string name;
  std::string type;
  std::string source;
  std::string source_name;
  std::string resource;
  std::string cpp_type;
};

struct AuthorityPassMetadata {
  std::string name;
  std::vector<std::pair<std::string, std::string>> inputs;
  std::vector<std::pair<std::string, std::string>> outputs;
  std::vector<std::pair<std::string, PlanValue>> uniforms;
  std::string blend_kind;
  bool blend = false;
  std::array<std::string, 2> blend_factors{};
  std::optional<PlanValue> repeat;
  std::optional<effects::Value> defines;
  std::optional<effects::Value> viewport;
};

struct CompatibilityOutput {
  std::size_t slot = 0;
  std::string physical_name;
  std::string logical_route;
  std::string cpp_type;
};

// The authenticated `output_abi.extent` of a canonical program. The width and
// height are the authority's own dimension expressions; the format is the
// quantization the destination must use.
struct OutputExtent {
  std::string width;
  std::string height;
  std::string format;
};

using ScatterOutput = CompatibilityOutput;

struct ScatterContract {
  std::string adapter;
  std::string registry;
  std::string draw_mode;
  std::string dimensionality;
  std::string count;
  std::string input_texture;
  std::string destination_mutation;
  bool blend = false;
  std::vector<CompatibilityBinding> uniforms;
  std::vector<CompatibilityOutput> outputs;
};

struct PassAdmission {
  PassIdentity identity;
  AvailabilityStatus status = AvailabilityStatus::missing;
  std::vector<AvailabilityReason> reasons;
  std::string canonical_factory;
  std::string source_sha256;
  std::string semantic_sha256;
  // Generated-route identity carried by value so execution can authenticate
  // the selected typed factory without consulting a live registry. These are
  // the authenticated compatibility facts `factory.emitted_factory`,
  // `factory.route.kind`, and `typed_abi_sha256`.
  std::string emitted_factory;
  std::string route_kind;
  std::string typed_abi_sha256;
  // Digest of the ordered sampler ABI, ordered uniform ABI, output ABI,
  // output extent, and compile defines below. Execution recomputes it from
  // those owned lists and refuses to dispatch when they disagree, so the
  // ordered ABI cannot be reordered or retyped behind the identity strings.
  std::string binding_abi_sha256;
  OutputExtent output_extent;
  // Custom-adapter compile defines. These are never GLSL uniforms and never
  // merge into the uniform ABI; only a `custom_adapter` route consumes them.
  std::vector<CompatibilityBinding> compile_defines;
  std::vector<std::string> capabilities;
  std::string dimensionality;
  std::string draw_mode;
  std::vector<CompatibilityBinding> samplers;
  std::vector<CompatibilityBinding> uniforms;
  std::vector<CompatibilityOutput> outputs;
  AuthorityPassMetadata authority_pass;
  std::optional<ScatterContract> scatter;
};

struct PlanProvenance {
  // Exact source identity and the canonical execution payload identity. These
  // are copied into a plan and never derived from a live registry at execute.
  std::string source_sha256;
  std::string source_name;
  std::string plan_payload_sha256;
  std::string kind;
  std::string schema;
  std::string backend_schema;
  std::string corpus_revision;
  std::string generated_payload_sha256;
  std::string normalized_record_stream_sha256;
  std::string authority_lock;
  std::string cpu_revision;
  std::string source_lock_sha256;
  std::string cpu_package_sha256;
  std::string cpu_package_lock_sha256;
  std::string cpu_source_lock_sha256;
  std::string upstream_revision;
  std::string upstream_package_sha256;
  std::string upstream_package_lock_sha256;
  std::string upstream_tree;
  std::string compatibility_sha256;
  struct Counts {
    std::size_t definitions = 0;
    std::size_t passes = 0;
    std::size_t reference_program_keys = 0;
    std::size_t backend_programs = 0;
    std::size_t compatible_programs = 0;
    std::size_t incompatible_programs = 0;
    std::size_t missing_passes = 0;
    std::size_t scatter_passes = 0;
    std::size_t executable_definitions = 0;
    std::size_t incomplete_definitions = 0;
  } counts;
};

struct PlanEffectSnapshot {
  effects::EffectDefinition definition;
  std::vector<PassAdmission> admissions;
  std::string snapshot_sha256;
};

struct ReadStep { SurfaceReference surface; dsl::SourceLocation loc{}; std::optional<std::string> id{}; bool skip = false; bool id_duplicate = false; };
struct WriteStep { SurfaceReference surface; dsl::SourceLocation loc{}; std::optional<std::string> id{}; bool id_duplicate = false; };
// The built-in volume I/O (upstream `_write3d` and `_read3d`): write3d stores
// the current volume and geometry under two names and passes the chain
// through; read3d starts a chain from them.
struct Write3DStep { std::string volume; std::string geometry; dsl::SourceLocation loc{}; std::optional<std::string> id{}; bool id_duplicate = false; };
struct Read3DStep { std::string volume; std::string geometry; dsl::SourceLocation loc{}; std::optional<std::string> id{}; bool skip = false; bool id_duplicate = false; };
struct InlineChain;
struct EffectStep {
  EffectIdentity effect;
  std::size_t snapshot_index = 0;
  std::vector<ParameterBinding> params;
  std::vector<std::string> explicit_params;
  std::vector<PassAdmission> passes;
  // Chain arguments (`tex: solid(color: #f00)`): each runs before the step's
  // iteration group and writes the hidden surface that the argument names.
  std::vector<InlineChain> inline_chains;
  dsl::SourceLocation loc{};
  std::optional<std::string> id{};
  // Derived element-id and media-binding metadata; intentionally omitted from plan_payload_sha256.
  bool id_duplicate = false;
  std::optional<std::size_t> step_index{};
  std::optional<std::string> state_key{};
  std::optional<std::string> media_texture_id{};
  bool inline_starter = false;
  std::vector<std::string> authored_inputs;
  std::vector<std::string> inherited_seeds{};
};
using CompiledStep = std::variant<ReadStep, EffectStep, WriteStep, Write3DStep, Read3DStep>;

struct ExecutionChain {
  std::vector<CompiledStep> steps;
  dsl::SourceLocation loc{};
};

struct InlineChain {
  std::string surface;
  ExecutionChain chain;
};

struct ParsedShadersPragma {
  std::string version;
  std::string precision;
  std::string path_segment;
};

struct CompileDiagnostic {
  std::string code;
  std::string severity;
  std::string message;
};

struct MediaStep {
  std::size_t step_index = 0;
  std::string op;
  std::string texture_id;
  std::string external_texture;
  std::optional<std::string> state_key{};
  std::optional<std::string> id{};
};

struct ExecutionPlan {
  std::vector<std::string> search;
  std::optional<std::string> shaders_pragma;
  std::optional<std::string> legacy_edition;
  const effects::EffectCatalog* legacy_catalog = nullptr;
  std::span<const generated::FactoryRoute> legacy_routes{};
  std::span<const generated::FactoryRouteMrt> legacy_routes_mrt{};
  std::vector<PlanEffectSnapshot> effects;
  std::vector<ExecutionChain> chains;
  // Derived media-binding table; intentionally omitted from plan_payload_sha256.
  std::vector<MediaStep> media_steps;
  SurfaceReference render_surface;
  bool require_executable = false;
  bool executable = false;
  std::vector<PassAdmission> availability;
  std::vector<CompileDiagnostic> diagnostics;
  PlanProvenance provenance;
};

[[nodiscard]] bool is_valid_shaders_pragma(std::string_view version) noexcept;
[[nodiscard]] bool is_legacy_1x_edition(const ExecutionPlan& plan) noexcept;
[[nodiscard]] std::optional<ParsedShadersPragma> parse_shaders_pragma(std::string_view version);
[[nodiscard]] bool is_starter_definition(const effects::EffectDefinition& definition) noexcept;

struct StepStateScope {
  std::size_t chain_index = 0;
  std::size_t step_index = 0;
  std::string effect_id;
  std::string op;
  std::optional<std::string> identity;
  std::optional<std::string> element_key;
  std::vector<std::pair<std::string, std::string>> own_state;
  std::vector<std::pair<std::string, std::string>> shared_state;
};

[[nodiscard]] std::string element_state_key(std::string_view id, std::string_view op);
[[nodiscard]] std::vector<StepStateScope> resolve_state_scopes(const ExecutionPlan& plan);

// Returns true only when every owned snapshot, step reference, and the plan
// payload authenticate against their canonical value-owned bytes.
[[nodiscard]] bool validate_execution_plan(const ExecutionPlan& plan) noexcept;

// Canonical hashes are exposed for source-bound oracle projections and for
// execution-side diagnostics; both operate only on value-owned plan data.
//
// NOT A STABLE API. `detail` here means what it says: these functions exist
// for this repository's own oracle and diagnostic code. They are visible in an
// installed header only because this header is reachable from
// `noisemaker/renderer.hpp`, not because outside callers are invited to build
// on them. Their names, signatures and the exact bytes they hash will change
// without a version bump.
namespace detail {
[[nodiscard]] std::string sha256(std::string_view bytes);
[[nodiscard]] std::string admission_sha256(const PassAdmission& admission);
[[nodiscard]] std::string snapshot_sha256(const PlanEffectSnapshot& snapshot);
[[nodiscard]] std::string plan_payload_sha256(const ExecutionPlan& plan);
}  // namespace detail

}  // namespace noisemaker::graph
