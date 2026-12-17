#include "noisemaker/effects/registry.hpp"
#include "default_view.hpp"
#include "noisemaker/effects/legacy_edition.hpp"
#include "noisemaker/effects/mesh_render_contract.hpp"

#include "noisemaker/dsl/lexer.hpp"
#include "noisemaker/js_number.hpp"
#include "noisemaker/numeric.hpp"

#include <algorithm>
#include <cmath>
#include <iostream>
#include <limits>
#include <map>
#include <stdexcept>
#include <charconv>
#include <tuple>
#include <set>
#include <array>
#include <utility>

namespace noisemaker::effects {
namespace {

using graph::PlanValue;

// Hard removal date for every deprecated parameter alias: definition.js
// ALIAS_EOL_DATE, mirroring upstream shaders/src/lang/paramAliases.js.
constexpr std::string_view kParameterAliasEolDate = "2028-06-01";

// Generic over the entry containers in play: std::pair<std::string, Value>
// rows (definition.raw and friends), Value's own ObjectEntry rows
// (include/noisemaker/effects/catalog_types.hpp), and Value::object's
// ObjectVector member.
template <typename Fields>
const Value* field(const Fields& fields,
                  std::string_view name) {
  for (const auto& item : fields) if (item.first == name) return &item.second;
  return nullptr;
}

template <typename Fields>
const Value& required_field(const Fields& fields,
                            std::string_view name, ValueKind kind, const std::string& context) {
  const auto* value = field(fields, name);
  if (value == nullptr || value->kind != kind) {
    throw std::invalid_argument("Malformed compatible compatibility row " + context + ": field " + std::string(name));
  }
  return *value;
}

template <typename Fields>
std::string string_field(const Fields& fields, std::string_view name);
template <typename Fields>
void exact_object(const Fields& fields,
                  std::initializer_list<std::string_view> allowed,
                  const std::string& context,
                  std::initializer_list<std::string_view> optional = {}) {
  std::set<std::string_view> names(allowed.begin(), allowed.end());
  names.insert(optional.begin(), optional.end());
  std::set<std::string_view> required(allowed.begin(), allowed.end());
  std::set<std::string> seen;
  for (const auto& pair : fields) {
    if (!names.count(pair.first) || !seen.insert(pair.first).second)
      throw std::invalid_argument("Malformed compatible compatibility row " + context + ": exact object keys");
  }
  for (const auto& name : required)
    if (!seen.count(std::string(name)))
      throw std::invalid_argument("Malformed compatible compatibility row " + context + ": missing object key");
}

void nonempty_string(const Value& value, const std::string& context) {
  if (value.kind != ValueKind::string || value.string.empty())
    throw std::invalid_argument("Malformed compatible compatibility row " + context + ": non-empty string expected");
}

bool hex_sha256(std::string_view value) {
  if (value.size() != 64) return false;
  for (const char character : value) {
    if (!((character >= '0' && character <= '9') || (character >= 'a' && character <= 'f'))) return false;
  }
  return true;
}

void sha256_field(const Value& value, const std::string& context) {
  if (value.kind != ValueKind::string || !hex_sha256(value.string))
    throw std::invalid_argument("Malformed compatible compatibility row " + context + ": lowercase sha256 expected");
}

void safe_path_field(const Value& value, bool source_root, const std::string& context) {
  nonempty_string(value, context);
  const std::string& path = value.string;
  if (path.front() == '/' || path.find('\\') != std::string::npos ||
      (source_root && path.rfind("sources/", 0) != 0) || (!source_root && path.rfind("src/", 0) != 0))
    throw std::invalid_argument("Malformed compatible compatibility row " + context + ": unsafe path");
  std::size_t start = 0;
  while (start <= path.size()) {
    const auto end = path.find('/', start);
    const auto component = path.substr(start, end == std::string::npos ? std::string::npos : end - start);
    if (component.empty() || component == "." || component == "..")
      throw std::invalid_argument("Malformed compatible compatibility row " + context + ": unsafe path component");
    if (end == std::string::npos) break;
    start = end + 1;
  }
}

bool same_value(const Value& left, const Value& right) {
  if (left.kind != right.kind) return false;
  if (left.kind == ValueKind::null_value) return true;
  if (left.kind == ValueKind::boolean) return left.boolean == right.boolean;
  if (left.kind == ValueKind::number) return left.number == right.number;
  if (left.kind == ValueKind::string) return left.string == right.string;
  if (left.kind == ValueKind::array) {
    if (left.array.size() != right.array.size()) return false;
    for (std::size_t index = 0; index < left.array.size(); ++index) if (!same_value(left.array[index], right.array[index])) return false;
    return true;
  }
  if (left.object.size() != right.object.size()) return false;
  for (std::size_t index = 0; index < left.object.size(); ++index) {
    if (left.object[index].first != right.object[index].first || !same_value(left.object[index].second, right.object[index].second)) return false;
  }
  return true;
}

void required_binding_array(const Value& value, const std::string& context, bool output) {
  if (value.kind != ValueKind::array) throw std::invalid_argument("Malformed compatible compatibility row " + context + ": binding array expected");
  std::set<std::string> names;
  for (const auto& item : value.array) {
    if (item.kind != ValueKind::object) throw std::invalid_argument("Malformed compatible compatibility row " + context + ": binding object expected");
    if (output) exact_object(item.object, {"slot", "physical_name", "logical_route", "cpp_type"}, context);
    else if (context.find(".samplers") != std::string::npos) exact_object(item.object, {"name", "type", "cpp_type", "source", "resource"}, context);
    else exact_object(item.object, {"name", "type", "cpp_type", "source", "source_name"}, context);
    nonempty_string(required_field(item.object, "cpp_type", ValueKind::string, context), context + ".cpp_type");
    if (!output && !names.insert(required_field(item.object, "name", ValueKind::string, context).string).second)
      throw std::invalid_argument("Malformed compatible compatibility row " + context + ": duplicate binding name");
    if (output) {
      const auto& slot = required_field(item.object, "slot", ValueKind::number, context);
      if (!std::isfinite(slot.number) || slot.number < 0 || std::trunc(slot.number) != slot.number)
        throw std::invalid_argument("Malformed compatible compatibility row " + context + ": output slot");
      nonempty_string(required_field(item.object, "physical_name", ValueKind::string, context), context + ".physical_name");
      nonempty_string(required_field(item.object, "logical_route", ValueKind::string, context), context + ".logical_route");
    } else if (context.find(".samplers") != std::string::npos) {
      nonempty_string(required_field(item.object, "name", ValueKind::string, context), context + ".name");
      if (required_field(item.object, "type", ValueKind::string, context).string != "sampler2D" ||
          required_field(item.object, "cpp_type", ValueKind::string, context).string != "const Surface&")
        throw std::invalid_argument("Malformed compatible compatibility row " + context + ": sampler ABI");
      const auto& source = required_field(item.object, "source", ValueKind::string, context).string;
      if (source == "resource") {
        nonempty_string(required_field(item.object, "resource", ValueKind::string, context), context + ".resource");
      } else if (source == "transparent_black") {
        required_field(item.object, "resource", ValueKind::null_value, context);
      } else {
        throw std::invalid_argument("Malformed compatible compatibility row " + context + ": sampler ABI");
      }
    } else {
      nonempty_string(required_field(item.object, "name", ValueKind::string, context), context + ".name");
      const auto& type = required_field(item.object, "type", ValueKind::string, context);
      const auto& name = required_field(item.object, "name", ValueKind::string, context).string;
      const auto& cpp_type = required_field(item.object, "cpp_type", ValueKind::string, context).string;
      const auto& source = required_field(item.object, "source", ValueKind::string, context);
      const auto& source_name = required_field(item.object, "source_name", ValueKind::string, context).string;
      if (name == "viewMatrix" || type.string == "mat4" || cpp_type == "glsl::Mat4") {
        if ((context != "render/pointsBillboardRender:depthKeys.uniforms" &&
             context != "render/renderLandscape3d:landscape.uniforms" &&
             context != "render/renderLit3d:renderLit3d.uniforms") ||
            name != "viewMatrix" || type.string != "mat4" || cpp_type != "glsl::Mat4" ||
            source.string != "reserved_runtime_state" || source_name != name)
          throw std::invalid_argument("Malformed compatible compatibility row " + context + ": view matrix ABI");
        continue;
      }
      // Audio arrays are reserved bindings of these two authenticated programs,
      // not a general array type admitted for other uniform declarations.
      const bool audio_binding = name == "audioWaveform" || name == "audioSpectrum" ||
          type.string == "float[128]" || cpp_type == "glsl::AudioUniform128";
      if (audio_binding) {
        const bool correct_program =
            (context == "synth/scope:scope.uniforms" && name == "audioWaveform") ||
            (context == "synth/spectrum:spectrum.uniforms" && name == "audioSpectrum");
        if (!correct_program || type.string != "float[128]" || cpp_type != "glsl::AudioUniform128" ||
            source.string != "reserved_runtime_state" || source_name != name)
          throw std::invalid_argument("Malformed compatible compatibility row " + context + ": audio uniform ABI");
        continue;
      }
      // "vec4[267]"/"vec4[275]": Remap's retired packed uniform, at its old
      // and new widths (see glsl::RemapUniformData). "double"/"dvec3"/
      // "dvec4": Remap's real custom_adapter ABI (bind_remap reads zone
      // geometry/color/bounds at full double precision -- see
      // src/effects/remap.cpp and src/graph/executor.cpp's
      // materialize_plan_value). Additive throughout: nothing here narrows
      // what any other program's row may already declare.
      const std::array<std::string_view, 13> allowed_types = {"float", "int", "bool", "vec2", "vec3", "vec4", "ivec2", "vec4[267]", "vec4[275]", "double", "dvec3", "dvec4", "mat3"};
      if (std::find(allowed_types.begin(), allowed_types.end(), type.string) == allowed_types.end())
        throw std::invalid_argument("Malformed compatible compatibility row " + context + ": uniform type");
      const std::array<std::string_view, 6> allowed_sources = {"effect_parameter", "pass_literal", "pass_derived", "reserved_runtime_state", "resource", "external_texture"};
      if (std::find(allowed_sources.begin(), allowed_sources.end(), source.string) == allowed_sources.end())
        throw std::invalid_argument("Malformed compatible compatibility row " + context + ": uniform source");
      nonempty_string(required_field(item.object, "source_name", ValueKind::string, context), context + ".source_name");
    }
  }
}

// The two admitted capability vocabularies, as space-separated token lists: the
// live typed vocabulary and the frozen 1.5.46 edition vocabulary. A row must
// carry exactly the vocabulary of the catalog that owns it.
constexpr std::string_view kCurrentCapabilityCensusText = "assign abs acos asin atan blocks clamp conditional cos constructors distance dot exp floor fract functions if integer-modulo length mat2-vector-multiply max min mix mod multi-declarations normalize pow radians scalar-vector-arithmetic sign sin smoothstep sqrt step sinh cosh asinh swizzles texelFetch texture textureSize uint-vector-bitwise counted-for-v1 discarded-local-counter-statement-v1 fixed-nine-local-literal-init-counted-read-v1 fixed-grid-counter-store-v1 fixed-array-in-parameter-v1 fixed-affine-centers13-v1 source-global-literal-int-v1";
constexpr std::string_view kLegacyCapabilityCensusText = "assign abs acos atan blocks clamp conditional cos constructors distance dot exp floor fract functions if integer-modulo length mat2-vector-multiply max min mix mod multi-declarations normalize pow radians scalar-vector-arithmetic sign sin smoothstep sqrt step swizzles texelFetch texture textureSize uint-vector-bitwise counted-for-v1 discarded-local-counter-statement-v1 fixed-nine-local-literal-init-counted-read-v1 fixed-grid-counter-store-v1 fixed-array-in-parameter-v1 fixed-affine-centers13-v1 source-global-literal-int-v1";

std::set<std::string> census_tokens(std::string_view text) {
  std::set<std::string> tokens;
  std::size_t start = 0;
  while (start < text.size()) {
    const auto end = text.find(' ', start);
    tokens.insert(std::string(text.substr(start, end == std::string_view::npos ? text.size() - start : end - start)));
    if (end == std::string_view::npos) break;
    start = end + 1;
  }
  return tokens;
}

void validate_compatible_raw(const ProgramCompatibility& row, bool is_v1_0_351, bool is_v1_5_46) {
  const auto& raw = row.raw;
  const std::string context = row.program_key;
  if (context == mesh_contract::route.program_key) {
    const auto& expected_mesh_row = is_v1_0_351 ? legacy_1_0_351_mesh_contract_expected_row()
                                  : is_v1_5_46 ? mesh_contract::v1_5_46::expected_row()
                                                : mesh_contract::expected_row();
    const auto& mesh_route = is_v1_0_351 || is_v1_5_46 ? mesh_contract::v1_5_46::route : mesh_contract::route;
    if (!same_value(Value::object_value(raw), Value::object_value(expected_mesh_row)) ||
        row.canonical_factory != mesh_route.canonical_factory ||
        row.source_sha256 != mesh_route.source_sha256 || row.semantic_sha256.has_value()) {
      throw std::invalid_argument("Malformed mesh whole-pass source/ABI contract");
    }
    return;
  }
  exact_object(raw, {"row_kind", "effect_id", "program", "program_key", "status", "reasons", "source", "old_raw_sha256", "new_raw_sha256", "typed_abi_sha256", "old_raw_bytes", "new_raw_bytes", "source_classification", "compatibility_transform", "derivative_use", "draw_mode", "dimensionality", "capabilities", "uniforms", "samplers", "outputs", "output_abi", "semantic", "factory", "authority_pass"}, context, {"binding_outputs"});
  if (const auto* bindings = field(raw, "binding_outputs"); bindings != nullptr) {
    // A program bound by several authority passes records every binding's own
    // output routes and extent. Each binding must join the authenticated
    // output-ABI shape (same ordered physical outputs as the row) and name a
    // distinct pass; the constructor cross-checks each binding against the
    // registered definition. The first binding reproduces the canonical row
    // exactly -- it is the row's own identity.
    if (bindings->kind != ValueKind::array || bindings->array.empty())
      throw std::invalid_argument("Malformed compatible compatibility row " + context + ": binding_outputs");
    for (const auto& item : bindings->array) {
      if (item.kind != ValueKind::object)
        throw std::invalid_argument("Malformed compatible compatibility row " + context + ": binding_outputs entry");
      exact_object(item.object, {"pass_index", "pass_name", "samplers", "outputs", "extent"}, context + ".binding_outputs");
      // Input routes are per-binding too (a multi-bound program reads
      // different resources from different passes); everything else about a
      // sampler -- name, type, cpp_type -- is a program fact and must
      // match the row exactly.
      // Pointer probes rather than reference bindings: gcc's
      // -Wdangling-reference false-positives on template functions that
      // return references into their arguments, and the check fires -Werror
      // in the sanitizers build.
      const Value* binding_samplers = field(item.object, "samplers");
      const Value* row_samplers = field(raw, "samplers");
      if (binding_samplers == nullptr || row_samplers == nullptr ||
          binding_samplers->kind != ValueKind::array || row_samplers->kind != ValueKind::array)
        throw std::invalid_argument("Malformed compatible compatibility row " + context + ": binding samplers");
      if (binding_samplers->array.size() != row_samplers->array.size())
        throw std::invalid_argument("Malformed compatible compatibility row " + context + ": binding sampler count");
      required_binding_array(*binding_samplers, context + ".binding_outputs.samplers", false);
      for (std::size_t slot = 0; slot < binding_samplers->array.size(); ++slot) {
        if (binding_samplers->array[slot].kind != ValueKind::object || row_samplers->array[slot].kind != ValueKind::object)
          throw std::invalid_argument("Malformed compatible compatibility row " + context + ": binding sampler entry");
        if (string_field(binding_samplers->array[slot].object, "name") != string_field(row_samplers->array[slot].object, "name") ||
            string_field(binding_samplers->array[slot].object, "type") != string_field(row_samplers->array[slot].object, "type") ||
            string_field(binding_samplers->array[slot].object, "cpp_type") != string_field(row_samplers->array[slot].object, "cpp_type"))
          throw std::invalid_argument("Malformed compatible compatibility row " + context + ": binding sampler ABI");
      }
      const Value* index = field(item.object, "pass_index");
      if (index == nullptr || index->kind != ValueKind::number ||
          !std::isfinite(index->number) || index->number < 0 || std::trunc(index->number) != index->number)
        throw std::invalid_argument("Malformed compatible compatibility row " + context + ": binding pass index");
      nonempty_string(required_field(item.object, "pass_name", ValueKind::string, context + ".binding_outputs"),
                      context + ".binding_outputs.pass_name");
      const Value* outputs = field(item.object, "outputs");
      const Value* row_outputs = field(raw, "outputs");
      if (outputs == nullptr || row_outputs == nullptr ||
          outputs->kind != ValueKind::array || row_outputs->kind != ValueKind::array)
        throw std::invalid_argument("Malformed compatible compatibility row " + context + ": binding outputs");
      if (outputs->array.size() != row_outputs->array.size())
        throw std::invalid_argument("Malformed compatible compatibility row " + context + ": binding output count");
      for (std::size_t slot = 0; slot < outputs->array.size(); ++slot) {
        if (outputs->array[slot].kind != ValueKind::object || row_outputs->array[slot].kind != ValueKind::object)
          throw std::invalid_argument("Malformed compatible compatibility row " + context + ": binding output entry");
        exact_object(outputs->array[slot].object, {"slot", "physical_name", "logical_route", "cpp_type"},
                     context + ".binding_outputs.outputs");
        if (string_field(outputs->array[slot].object, "physical_name") !=
                string_field(row_outputs->array[slot].object, "physical_name") ||
            field(outputs->array[slot].object, "slot")->number != field(row_outputs->array[slot].object, "slot")->number ||
            string_field(outputs->array[slot].object, "cpp_type") != string_field(row_outputs->array[slot].object, "cpp_type"))
          throw std::invalid_argument("Malformed compatible compatibility row " + context + ": binding output ABI");
      }
      const Value* extent = field(item.object, "extent");
      if (extent == nullptr || extent->kind != ValueKind::object)
        throw std::invalid_argument("Malformed compatible compatibility row " + context + ": binding extent");
      exact_object(extent->object, {"width", "height", "format"}, context + ".binding_outputs.extent");
    }
    if (bindings->array.size() < 2U)
      throw std::invalid_argument("Malformed compatible compatibility row " + context + ": single-binding binding_outputs");
  }
  for (const auto name : {"effect_id", "program", "program_key"}) nonempty_string(required_field(raw, name, ValueKind::string, context), context + "." + std::string(name));
  if (field(raw, "program_key")->string != field(raw, "effect_id")->string + ":" + field(raw, "program")->string)
    throw std::invalid_argument("Malformed compatible compatibility row " + context + ": program identity");
  if (field(raw, "row_kind")->string != "canonical" || field(raw, "status")->string != "compatible") throw std::invalid_argument("Malformed compatible compatibility row " + context + ": status identity");
  const auto& reasons = required_field(raw, "reasons", ValueKind::array, context);
  if (!reasons.array.empty()) throw std::invalid_argument("Malformed compatible compatibility row " + context + ": compatible reasons must be empty");
  safe_path_field(required_field(raw, "source", ValueKind::string, context), true, context + ".source");
  for (const auto name : {"typed_abi_sha256", "old_raw_sha256", "new_raw_sha256"}) sha256_field(required_field(raw, name, ValueKind::string, context), context + "." + std::string(name));
  for (const auto name : {"old_raw_bytes", "new_raw_bytes"}) {
    const auto& bytes = required_field(raw, name, ValueKind::number, context);
    if (!std::isfinite(bytes.number) || bytes.number < 0 || std::trunc(bytes.number) != bytes.number) throw std::invalid_argument("Malformed compatible compatibility row " + context + ": raw byte count");
  }
  const auto& classification = required_field(raw, "source_classification", ValueKind::string, context);
  if (classification.string != "raw_exact" && classification.string != "semantic_exact") throw std::invalid_argument("Malformed compatible compatibility row " + context + ": source classification");
  nonempty_string(required_field(raw, "compatibility_transform", ValueKind::string, context), context + ".compatibility_transform");
  const auto& dimensionality = required_field(raw, "dimensionality", ValueKind::string, context).string;
  const std::array<std::string_view, 6> allowed_domains = {
      "image", "volume-generator", "volume-filter", "volume-renderer", "loop-begin", "loop-end"};
  if (std::find(allowed_domains.begin(), allowed_domains.end(), dimensionality) == allowed_domains.end() ||
      required_field(raw, "draw_mode", ValueKind::string, context).string != "fragment") {
    throw std::invalid_argument("Malformed compatible compatibility row " + context + ": execution ABI");
  }
  required_field(raw, "derivative_use", ValueKind::boolean, context);
  {
    const auto& capabilities = field(raw, "capabilities")->array;
    std::set<std::string> unique;
    const auto census = census_tokens(is_v1_0_351 || is_v1_5_46 ? kLegacyCapabilityCensusText : kCurrentCapabilityCensusText);
    if (capabilities.size() != census.size()) throw std::invalid_argument("Malformed compatible compatibility row " + context + ": capability census");
    for (const auto& capability : capabilities) if (capability.kind != ValueKind::string || capability.string.empty() || !unique.insert(capability.string).second) throw std::invalid_argument("Malformed compatible compatibility row " + context + ": duplicate capability");
    if (unique != census) throw std::invalid_argument("Malformed compatible compatibility row " + context + ": capability vocabulary");
  }
  required_binding_array(required_field(raw, "samplers", ValueKind::array, context), context + ".samplers", false);
  required_binding_array(required_field(raw, "uniforms", ValueKind::array, context), context + ".uniforms", false);
  required_binding_array(required_field(raw, "outputs", ValueKind::array, context), context + ".outputs", true);
  const auto& semantic = required_field(raw, "semantic", ValueKind::object, context).object;
  exact_object(semantic, {"old_token_sha256", "new_token_sha256", "old_typed_ir_sha256", "new_typed_ir_sha256"}, context + ".semantic");
  for (const auto name : {"old_token_sha256", "old_typed_ir_sha256", "new_token_sha256", "new_typed_ir_sha256"}) required_field(semantic, name, ValueKind::string, context + ".semantic");
  for (const auto name : {"old_token_sha256", "old_typed_ir_sha256", "new_token_sha256", "new_typed_ir_sha256"}) sha256_field(required_field(semantic, name, ValueKind::string, context + ".semantic"), context + ".semantic." + std::string(name));
  if (field(semantic, "old_token_sha256")->string != field(semantic, "new_token_sha256")->string || field(semantic, "old_typed_ir_sha256")->string != field(semantic, "new_typed_ir_sha256")->string) throw std::invalid_argument("Malformed compatible compatibility row " + context + ": semantic hash mismatch");
  const auto& output = required_field(raw, "output_abi", ValueKind::object, context).object;
  exact_object(output, {"cardinality", "canonical_slots", "extent", "logical_routes", "physical_names", "single_output_canonical"}, context + ".output_abi");
  required_field(output, "canonical_slots", ValueKind::array, context + ".output_abi");
  required_field(output, "cardinality", ValueKind::number, context + ".output_abi");
  required_field(output, "logical_routes", ValueKind::array, context + ".output_abi");
  required_field(output, "physical_names", ValueKind::array, context + ".output_abi");
  required_field(output, "single_output_canonical", ValueKind::boolean, context + ".output_abi");
  const auto& extent = required_field(output, "extent", ValueKind::object, context + ".output_abi").object;
  const std::string extent_context = context + ".output_abi.extent";
  exact_object(extent, {"width", "height", "format"}, extent_context);
  const auto& format = required_field(extent, "format", ValueKind::string, extent_context);
  const std::array<std::string_view, 6> formats = {"rgba8", "rgba8unorm", "rgba16f", "rgba16float", "rgba32f", "rgba32float"};
  if (std::find(formats.begin(), formats.end(), format.string) == formats.end()) throw std::invalid_argument("Malformed compatible compatibility row " + context + ": output format");
  // A compatible row's extent is a token the four-way binding-ABI grammar
  // spells identically everywhere: "screen", "input", a percentage literal
  // ("100%", "6.25%", "50%", ...), a positive integer, or an object (e.g. screenDivide/param).
  const auto percentage = [](const std::string& text) {
    if (text.size() < 2 || text.back() != '%') return false;
    std::size_t index = 0;
    bool digits = false;
    while (index + 1 < text.size() && text[index] >= '0' && text[index] <= '9') { ++index; digits = true; }
    if (index + 1 < text.size() && text[index] == '.') {
      ++index;
      bool fraction = false;
      while (index + 1 < text.size() && text[index] >= '0' && text[index] <= '9') { ++index; fraction = true; }
      digits = digits && fraction;
    }
    return digits && index + 1 == text.size();
  };
  for (const auto name : {"height", "width"}) {
    const auto* dimension = field(extent, name);
    const bool valid_string = dimension != nullptr && dimension->kind == ValueKind::string &&
      (dimension->string == "screen" || dimension->string == "input" || percentage(dimension->string));
    const bool valid_number = dimension != nullptr && dimension->kind == ValueKind::number &&
      std::isfinite(dimension->number) && dimension->number >= 1.0 && std::trunc(dimension->number) == dimension->number;
    const bool valid_object = dimension != nullptr && dimension->kind == ValueKind::object && !dimension->object.empty();
    if (!valid_string && !valid_number && !valid_object)
      throw std::invalid_argument("Malformed compatible compatibility row " + context + ": output extent");
  }
  const auto& outputs = field(raw, "outputs")->array;
  const auto& slots = field(output, "canonical_slots")->array;
  const auto& logical = field(output, "logical_routes")->array;
  const auto& physical = field(output, "physical_names")->array;
  const auto cardinality_value = field(output, "cardinality");
  const auto single_value = field(output, "single_output_canonical");
  if (cardinality_value->number <= 0 || std::trunc(cardinality_value->number) != cardinality_value->number ||
      static_cast<std::size_t>(cardinality_value->number) != outputs.size() || slots.size() != outputs.size() ||
      logical.size() != outputs.size() || physical.size() != outputs.size() ||
      single_value->boolean != (outputs.size() == 1)) throw std::invalid_argument("Malformed compatible compatibility row " + context + ": output ABI cardinality");
  for (std::size_t i = 0; i < outputs.size(); ++i) {
    if (outputs[i].kind != ValueKind::object || field(outputs[i].object, "slot") == nullptr ||
        field(outputs[i].object, "logical_route") == nullptr || field(outputs[i].object, "physical_name") == nullptr ||
        field(outputs[i].object, "slot")->number != static_cast<double>(i) ||
        field(outputs[i].object, "logical_route")->kind != ValueKind::string || field(outputs[i].object, "physical_name")->kind != ValueKind::string ||
        logical[i].kind != ValueKind::string || physical[i].kind != ValueKind::string ||
        field(outputs[i].object, "logical_route")->string != logical[i].string ||
        field(outputs[i].object, "physical_name")->string != physical[i].string ||
        slots[i].kind != ValueKind::number || slots[i].number != static_cast<double>(i) ||
        logical[i].string.empty() || physical[i].string.empty()) throw std::invalid_argument("Malformed compatible compatibility row " + context + ": output ABI projection");
  }
  const auto& authority_pass = required_field(raw, "authority_pass", ValueKind::object, context).object;
  exact_object(authority_pass, {"name", "inputs", "outputs", "uniforms", "blend", "repeat"}, context + ".authority_pass", {"defines", "viewport"});
  required_field(authority_pass, "name", ValueKind::string, context + ".authority_pass");
  required_field(authority_pass, "inputs", ValueKind::object, context + ".authority_pass");
  required_field(authority_pass, "outputs", ValueKind::object, context + ".authority_pass");
  required_field(authority_pass, "uniforms", ValueKind::object, context + ".authority_pass");
  required_field(authority_pass, "blend", ValueKind::boolean, context + ".authority_pass");
  const auto* repeat_value = field(authority_pass, "repeat");
  const bool valid_repeat_number = repeat_value != nullptr && repeat_value->kind == ValueKind::number &&
      std::isfinite(repeat_value->number) && repeat_value->number >= 0 && std::trunc(repeat_value->number) == repeat_value->number;
  const bool valid_repeat_string = repeat_value != nullptr && repeat_value->kind == ValueKind::string &&
      !repeat_value->string.empty();
  const bool valid_repeat_null = repeat_value != nullptr && repeat_value->kind == ValueKind::null_value;
  if (!valid_repeat_number && !valid_repeat_string && !valid_repeat_null) {
    throw std::invalid_argument("Malformed compatible compatibility row " + context + ": authority pass repeat");
  }
  if (const auto* defines = field(authority_pass, "defines"); defines != nullptr) {
    if (defines->kind != ValueKind::object || defines->object.empty())
      throw std::invalid_argument("Malformed compatible compatibility row " + context + ": authority pass defines");
    for (const auto& item : defines->object) {
      if (item.first.empty() || item.second.kind != ValueKind::number ||
          !std::isfinite(item.second.number) || std::trunc(item.second.number) != item.second.number)
        throw std::invalid_argument("Malformed compatible compatibility row " + context + ": authority pass defines");
    }
  }
  if (const auto* viewport = field(authority_pass, "viewport"); viewport != nullptr) {
    if (viewport->kind != ValueKind::object || viewport->object.empty())
      throw std::invalid_argument("Malformed compatible compatibility row " + context + ": authority pass viewport");
    for (const auto& item : viewport->object) {
      if (item.first != "width" && item.first != "height")
        throw std::invalid_argument("Malformed compatible compatibility row " + context + ": authority pass viewport");
    }
  }
  const auto& factory = required_field(raw, "factory", ValueKind::object, context).object;
  exact_object(factory, {"canonical", "emitted_factory", "legacy_public", "route", "typed_manifest_output", "typed_manifest_output_sha256"}, context + ".factory");
  for (const auto name : {"canonical", "emitted_factory", "legacy_public", "typed_manifest_output"}) nonempty_string(required_field(factory, name, ValueKind::string, context + ".factory"), context + ".factory." + std::string(name));
  sha256_field(required_field(factory, "typed_manifest_output_sha256", ValueKind::string, context + ".factory"), context + ".factory.typed_manifest_output_sha256");
  const auto& route = required_field(factory, "route", ValueKind::object, context + ".factory").object;
  const std::string route_context = context + ".factory.route";
  const auto& route_kind = required_field(route, "kind", ValueKind::string, route_context);
  if (route_kind.string == "typed_emitter") {
    exact_object(route, {"factory", "kind", "source", "source_sha256"}, context + ".factory.route");
    if (required_field(route, "factory", ValueKind::string, context + ".factory.route").string != field(factory, "canonical")->string) throw std::invalid_argument("Malformed compatible compatibility row " + context + ": factory route identity");
  } else if (route_kind.string == "custom_adapter") {
    exact_object(route, {"binding_abi", "emitted_factory", "factory", "kind", "output_abi", "source", "source_sha256"}, context + ".factory.route");
    if (required_field(route, "factory", ValueKind::string, context + ".factory.route").string != field(factory, "canonical")->string || required_field(route, "emitted_factory", ValueKind::string, context + ".factory.route").string != field(factory, "emitted_factory")->string) throw std::invalid_argument("Malformed compatible compatibility row " + context + ": custom route identity");
    const auto& abi = required_field(route, "binding_abi", ValueKind::object, route_context).object;
    const std::string abi_context = route_context + ".binding_abi";
    exact_object(abi, {"samplers", "uniforms"}, abi_context);
    for (const auto name : {"samplers", "uniforms"}) {
      const auto& entries = required_field(abi, name, ValueKind::array, abi_context);
      std::set<std::string> binding_names;
      for (const auto& entry : entries.array) {
        if (entry.kind != ValueKind::object) throw std::invalid_argument("Malformed compatible compatibility row " + context + ": custom binding ABI");
        exact_object(entry.object, {"cpp_type", "name", "source"}, context + ".factory.route.binding_abi");
        nonempty_string(required_field(entry.object, "cpp_type", ValueKind::string, context), context + ".custom.cpp_type");
        nonempty_string(required_field(entry.object, "name", ValueKind::string, context), context + ".custom.name");
        nonempty_string(required_field(entry.object, "source", ValueKind::string, context), context + ".custom.source");
        if (!binding_names.insert(field(entry.object, "name")->string).second)
          throw std::invalid_argument("Malformed compatible compatibility row " + context + ": duplicate custom binding name");
      }
    }
    const auto& route_output = required_field(route, "output_abi", ValueKind::object, context + ".factory.route").object;
    exact_object(route_output, {"cardinality", "cpp_type"}, context + ".factory.route.output_abi");
    if (required_field(route_output, "cardinality", ValueKind::number, context).number != 1 || required_field(route_output, "cpp_type", ValueKind::string, context).string != "glsl::Vec4") throw std::invalid_argument("Malformed compatible compatibility row " + context + ": custom output ABI");
  } else throw std::invalid_argument("Malformed compatible compatibility row " + context + ": factory route kind");
  safe_path_field(required_field(route, "source", ValueKind::string, context + ".factory.route"), false, context + ".factory.route.source");
  sha256_field(required_field(route, "source_sha256", ValueKind::string, context + ".factory.route"), context + ".factory.route.source_sha256");
}

void validate_sampler_sources(const Value& samplers, const PassDefinition& pass,
                             const std::string& program_key) {
  for (const auto& sampler : samplers.array) {
    const auto input = std::find_if(pass.inputs.begin(), pass.inputs.end(), [&](const auto& candidate) {
      return candidate.first == string_field(sampler.object, "name");
    });
    const bool unbound = string_field(sampler.object, "source") == "transparent_black";
    if (unbound ? input != pass.inputs.end() :
        (input == pass.inputs.end() || input->second != string_field(sampler.object, "resource")))
      throw std::invalid_argument("Canonical sampler source does not match catalog: " + program_key);
  }
}

void validate_authority_pass(const ProgramCompatibility& row, const PassDefinition& pass) {
  if (row.program_key != mesh_contract::route.program_key)
    validate_sampler_sources(*field(row.raw, "samplers"), pass, row.program_key);
  const auto* raw = field(row.raw, "authority_pass");
  if (raw == nullptr || raw->kind != ValueKind::object) throw std::invalid_argument("Canonical authority pass is missing: " + row.program_key);
  std::vector<std::pair<std::string, Value>> inputs;
  for (const auto& item : pass.inputs) inputs.emplace_back(item.first, Value::string_value(item.second));
  std::vector<std::pair<std::string, Value>> outputs;
  for (const auto& item : pass.outputs) outputs.emplace_back(item.first, Value::string_value(item.second));
  std::vector<std::pair<std::string, Value>> uniforms;
  for (const auto& item : pass.uniforms) uniforms.emplace_back(item.first, item.second);
  Value blend = Value::boolean_value(false);
  if (pass.blend.has_value()) {
    if (pass.blend->kind == BlendKind::boolean) blend = Value::boolean_value(pass.blend->enabled);
    else blend = Value::array_value({Value::string_value(pass.blend->factors[0]), Value::string_value(pass.blend->factors[1])});
  }
  std::vector<std::pair<std::string, Value>> expected_fields = {
      {"blend", std::move(blend)},
      {"inputs", Value::object_value(std::move(inputs))},
      {"name", Value::string_value(pass.name)},
      {"outputs", Value::object_value(std::move(outputs))},
      {"repeat", pass.repeat.value_or(Value::null())},
      {"uniforms", Value::object_value(std::move(uniforms))}};
  if (pass.defines.has_value()) expected_fields.emplace_back("defines", *pass.defines);
  if (pass.viewport.has_value()) expected_fields.emplace_back("viewport", *pass.viewport);
  // The mesh adapter and typed generator write different field orders.
  // validate_compatible_raw rejects duplicate and unknown keys before this
  // comparison. Each named value, including nested object order, stays exact.
  if (raw->object.size() != expected_fields.size())
    throw std::invalid_argument("Canonical authority pass does not match catalog: " + row.program_key);
  for (const auto& expected : expected_fields) {
    const auto* actual = field(raw->object, expected.first);
    if (actual == nullptr || !same_value(*actual, expected.second))
      throw std::invalid_argument("Canonical authority pass does not match catalog: " + row.program_key);
  }
}

void validate_reference_authority(const ReferencePassCompatibility& row, const PassDefinition& pass) {
  const auto& actual = row.authority_pass;
  if (actual.name != pass.name || actual.inputs != pass.inputs || actual.outputs != pass.outputs ||
      actual.uniforms.size() != pass.uniforms.size())
    throw std::invalid_argument("Reference authority pass metadata mismatch: " + row.program_key);
  for (std::size_t i = 0; i < pass.uniforms.size(); ++i) {
    if (actual.uniforms[i].first != pass.uniforms[i].first || !same_value(actual.uniforms[i].second, pass.uniforms[i].second))
      throw std::invalid_argument("Reference authority uniform metadata mismatch: " + row.program_key);
  }
  Value expected_blend = Value::boolean_value(false);
  if (pass.blend.has_value()) {
    if (pass.blend->kind == BlendKind::boolean) expected_blend = Value::boolean_value(pass.blend->enabled);
    else expected_blend = Value::array_value({Value::string_value(pass.blend->factors[0]), Value::string_value(pass.blend->factors[1])});
  }
  if (!same_value(actual.blend, expected_blend) || !same_value(actual.repeat, pass.repeat.value_or(Value::null())))
    throw std::invalid_argument("Reference authority blend/repeat metadata mismatch: " + row.program_key);
  if (actual.defines.has_value() != pass.defines.has_value() ||
      (actual.defines.has_value() && !same_value(*actual.defines, *pass.defines)))
    throw std::invalid_argument("Reference authority defines metadata mismatch: " + row.program_key);
  if (actual.viewport.has_value() != pass.viewport.has_value() ||
      (actual.viewport.has_value() && !same_value(*actual.viewport, *pass.viewport)))
    throw std::invalid_argument("Reference authority viewport metadata mismatch: " + row.program_key);
}

template <typename Fields>
std::string string_field(const Fields& fields,
                         std::string_view name) {
  const auto* value = field(fields, name);
  return value != nullptr && value->kind == ValueKind::string ? value->string : std::string{};
}

// The authenticated dimension expressions in `output_abi.extent` are either
// a string, a literal number, or an object (e.g. screenDivide/param);
// all project to one canonical token matching Python str(dict).
std::string extent_token(const Value* value) {
  if (value == nullptr) return {};
  if (value->kind == ValueKind::string) return value->string;
  if (value->kind == ValueKind::number && std::isfinite(value->number) &&
      std::trunc(value->number) == value->number) {
    return std::to_string(static_cast<long long>(value->number));
  }
  if (value->kind == ValueKind::object) {
    std::string result = "{";
    for (std::size_t i = 0; i < value->object.size(); ++i) {
      if (i > 0) result += ", ";
      result += "'" + value->object[i].first + "': ";
      const auto& child = value->object[i].second;
      if (child.kind == ValueKind::string) {
        result += "'" + child.string + "'";
      } else if (child.kind == ValueKind::number) {
        if (std::trunc(child.number) == child.number) {
          result += std::to_string(static_cast<long long>(child.number));
        } else {
          result += std::to_string(child.number);
        }
      } else if (child.kind == ValueKind::boolean) {
        result += child.boolean ? "True" : "False";
      }
    }
    result += "}";
    return result;
  }
  return {};
}

// A canonical row's binding entry names a registered definition pass; resolve
// it with bounds and program agreement enforced, failing closed otherwise.
[[nodiscard]] const PassDefinition& required_definition_pass(
    const EffectDefinition* definition, std::size_t index, const std::string& context) {
  if (definition == nullptr || index >= definition->passes.size())
    throw std::invalid_argument("Canonical compatibility binding pass is not registered: " + context);
  return definition->passes[index];
}

// The binding-ABI digest, serialized from the authenticated compatibility row
// rather than from the projection the executor sees. `graph::executor`
// re-serializes the same grammar from the value-owned admission and refuses to
// dispatch when the two disagree, so this is a deliberate second
// implementation of one grammar, not a shared helper.
std::string binding_abi_digest(const std::vector<std::pair<std::string, Value>>& raw,
                               const std::vector<graph::CompatibilityBinding>& defines,
                               const Value* samplers_override = nullptr,
                               const Value* outputs_override = nullptr,
                               const Value* extent_override = nullptr) {
  std::string bytes;
  const auto emit = [&bytes](std::string_view value) {
    bytes.append(value);
    bytes.push_back('\x1f');
  };
  const auto section = [&bytes](std::string_view name) {
    bytes.append(name);
    bytes.push_back('\x1e');
  };
  const auto binding_array_digest = [&](std::string_view name, const Value* override_value = nullptr) {
    section(name);
    const auto* items = override_value != nullptr ? override_value : field(raw, name);
    if (items != nullptr && items->kind == ValueKind::array) {
      for (const auto& item : items->array) {
        if (item.kind != ValueKind::object) continue;
        emit(string_field(item.object, "name"));
        emit(string_field(item.object, "type"));
        emit(string_field(item.object, "source"));
        emit(string_field(item.object, "source_name"));
        emit(string_field(item.object, "resource"));
        emit(string_field(item.object, "cpp_type"));
      }
    }
    bytes.push_back('\x1e');
  };
  // A binding-aware caller substitutes the dispatching pass's own sampler
  // routes, output routes and extent; the grammar is otherwise the row's.
  binding_array_digest("samplers", samplers_override);
  binding_array_digest("uniforms");
  section("outputs");
  const Value* outputs = outputs_override != nullptr ? outputs_override : field(raw, "outputs");
  if (outputs != nullptr && outputs->kind == ValueKind::array) {
    for (const auto& item : outputs->array) {
      if (item.kind != ValueKind::object) continue;
      const auto* slot = field(item.object, "slot");
      emit(std::to_string(slot != nullptr && slot->kind == ValueKind::number
                              ? static_cast<std::size_t>(slot->number)
                              : std::size_t{0}));
      emit(string_field(item.object, "physical_name"));
      emit(string_field(item.object, "logical_route"));
      emit(string_field(item.object, "cpp_type"));
    }
  }
  bytes.push_back('\x1e');
  section("extent");
  if (extent_override != nullptr) {
    emit(extent_token(field(extent_override->object, "width")));
    emit(extent_token(field(extent_override->object, "height")));
    emit(extent_token(field(extent_override->object, "format")));
  } else if (const auto* output_abi = field(raw, "output_abi");
      output_abi != nullptr && output_abi->kind == ValueKind::object) {
    if (const auto* extent = field(output_abi->object, "extent");
        extent != nullptr && extent->kind == ValueKind::object) {
      emit(extent_token(field(extent->object, "width")));
      emit(extent_token(field(extent->object, "height")));
      emit(extent_token(field(extent->object, "format")));
    } else {
      emit({}); emit({}); emit({});
    }
  } else {
    emit({}); emit({}); emit({});
  }
  bytes.push_back('\x1e');
  section("defines");
  for (const auto& define : defines) {
    emit(define.name);
    emit(define.cpp_type);
    emit(define.source);
  }
  bytes.push_back('\x1e');
  return graph::detail::sha256(bytes);
}


graph::CompatibilityBinding binding_value(const Value& value) {
  graph::CompatibilityBinding result;
  if (value.kind != ValueKind::object) return result;
  result.name = string_field(value.object, "name");
  result.type = string_field(value.object, "type");
  result.source = string_field(value.object, "source");
  result.source_name = string_field(value.object, "source_name");
  result.resource = string_field(value.object, "resource");
  result.cpp_type = string_field(value.object, "cpp_type");
  return result;
}

void binding_array(const Value* value, std::vector<graph::CompatibilityBinding>& output) {
  if (value == nullptr || value->kind != ValueKind::array) return;
  for (const auto& item : value->array) output.push_back(binding_value(item));
}

graph::CompatibilityOutput output_value(const Value& value) {
  graph::CompatibilityOutput result;
  if (value.kind != ValueKind::object) return result;
  const auto* slot = field(value.object, "slot");
  if (slot != nullptr && slot->kind == ValueKind::number &&
      std::isfinite(slot->number) && slot->number >= 0.0) {
    result.slot = static_cast<std::size_t>(slot->number);
  }
  result.physical_name = string_field(value.object, "physical_name");
  result.logical_route = string_field(value.object, "logical_route");
  result.cpp_type = string_field(value.object, "cpp_type");
  return result;
}

void output_array(const Value* value,
                  std::vector<graph::CompatibilityOutput>& output) {
  if (value == nullptr || value->kind != ValueKind::array) return;
  for (const auto& item : value->array) output.push_back(output_value(item));
}

PlanValue copy_value(const Value& value) {
  switch (value.kind) {
    case ValueKind::null_value: return PlanValue::null();
    case ValueKind::boolean: return PlanValue::boolean_value(value.boolean);
    case ValueKind::number: return PlanValue::number_value(value.number);
    case ValueKind::string: return PlanValue::string_value(value.string);
    case ValueKind::array: {
      std::vector<PlanValue> values;
      values.reserve(value.array.size());
      for (const auto& item : value.array) values.push_back(copy_value(item));
      return PlanValue::array_value(std::move(values));
    }
    case ValueKind::object: {
      const auto* kind = field(value.object, "kind");
      if (kind != nullptr && kind->kind == ValueKind::string && kind->string == "input") {
        return PlanValue::surface_value(graph::SurfaceReference::input());
      }
      if (kind != nullptr && kind->kind == ValueKind::string && kind->string == "surface") {
        const auto* name = field(value.object, "name");
        const auto* index = field(value.object, "index");
        if (name != nullptr && name->kind == ValueKind::string && index != nullptr &&
            index->kind == ValueKind::number && std::isfinite(index->number) &&
            index->number >= 0.0) {
          return PlanValue::surface_value(graph::SurfaceReference::named(
              name->string, static_cast<std::size_t>(index->number)));
        }
      }
      throw std::invalid_argument("Unsupported object parameter value");
    }
  }
  throw std::invalid_argument("Unsupported parameter value");
}

void fill_authority_pass(graph::PassAdmission& result, const PassDefinition& pass) {
  result.authority_pass.name = pass.name;
  result.authority_pass.inputs = pass.inputs;
  result.authority_pass.outputs = pass.outputs;
  for (const auto& uniform : pass.uniforms) result.authority_pass.uniforms.emplace_back(uniform.first, copy_value(uniform.second));
  if (!pass.blend.has_value()) result.authority_pass.blend_kind = "none";
  else if (pass.blend->kind == BlendKind::boolean) {
    result.authority_pass.blend_kind = "boolean";
    result.authority_pass.blend = pass.blend->enabled;
  } else {
    result.authority_pass.blend_kind = "factors";
    result.authority_pass.blend = true;
    result.authority_pass.blend_factors = pass.blend->factors;
  }
  if (pass.repeat.has_value()) result.authority_pass.repeat = copy_value(*pass.repeat);
  if (pass.defines.has_value()) result.authority_pass.defines = *pass.defines;
  if (pass.viewport.has_value()) result.authority_pass.viewport = *pass.viewport;
}

graph::ScatterContract scatter_contract(const ScatterCompatibility& scatter) {
  graph::ScatterContract result;
  result.adapter = scatter.adapter;
  result.registry = scatter.registry;
  result.draw_mode = scatter.draw_mode;
  result.dimensionality = scatter.dimensionality;
  result.count = scatter.count;
  result.input_texture = scatter.input_texture;
  result.destination_mutation = scatter.destination_mutation;
  result.blend = scatter.blend;
  for (const auto& uniform : scatter.uniforms) result.uniforms.push_back({uniform.name, {}, uniform.source, uniform.source_name, uniform.resource, uniform.cpp_type});
  for (const auto& output : scatter.outputs) result.outputs.push_back({output.slot, output.physical_name, output.logical_route, output.cpp_type});
  return result;
}

const std::vector<std::pair<std::string, Value>>& choices_for(const ParameterDefinition& parameter) {
  return parameter.choices.empty() ? parameter.enum_values : parameter.choices;
}

const Value* choice(const ParameterDefinition& parameter, std::string_view key) {
  const auto& choices = choices_for(parameter);
  for (const auto& item : choices) if (item.first == key) return &item.second;
  return nullptr;
}

std::string final_member(std::string value) {
  const auto dot = value.find_last_of('.');
  if (dot != std::string::npos) value.erase(0, dot + 1);
  return value;
}

std::string choice_names(const ParameterDefinition& parameter, bool omit_null) {
  std::string result;
  bool first = true;
  for (const auto& item : choices_for(parameter)) {
    if (omit_null && item.second.kind == ValueKind::null_value) continue;
    if (!first) result += ", ";
    first = false;
    result += item.first;
  }
  return result;
}

// Bound-violation messages cross into the checked plan stream verbatim, so the
// bound must read exactly as `${min}` does in the JavaScript authority --
// including `String(-0) === "0"`. One serializer: noisemaker/js_number.hpp.
std::string number_text(double value) { return js_number_to_string(value); }

PlanValue enum_value(const ParameterDefinition& parameter, PlanValue value,
                    const std::string& name) {
  if (value.kind != PlanValue::Kind::string) return value;
  const std::string key = final_member(value.string);
  const Value* found = choice(parameter, key);
  if (found == nullptr || found->kind == ValueKind::null_value) {
    throw std::invalid_argument("Parameter \"" + name + "\" must be one of " +
                                choice_names(parameter, true));
  }
  return copy_value(*found);
}

PlanValue color_value(PlanValue value, const std::string& name) {
  if (value.kind != PlanValue::Kind::string) return value;
  const std::string& text = value.string;
  if ((text.size() != 7 && text.size() != 9) || text.front() != '#') {
    throw std::invalid_argument("Parameter \"" + name + "\" must be an RGB or RGBA color");
  }
  auto hex = [](char c) -> int {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
  };
  std::vector<PlanValue> components;
  for (std::size_t i = 1; i < text.size(); i += 2) {
    const int hi = hex(text[i]);
    const int lo = hex(text[i + 1]);
    if (hi < 0 || lo < 0) {
      throw std::invalid_argument("Parameter \"" + name + "\" must be an RGB or RGBA color");
    }
    components.push_back(PlanValue::number_value(static_cast<double>(hi * 16 + lo) / 255.0));
  }
  return PlanValue::array_value(std::move(components));
}

[[noreturn]] void type_error(const std::string& name, std::string_view text) {
  throw std::invalid_argument("Parameter \"" + name + "\" " + std::string(text));
}

PlanValue normalize_value(const ParameterDefinition& parameter, PlanValue value,
                          const std::string& name, bool allow_non_finite_number,
                          bool legacy_1x = false) {
  // An `osc(...)` automation value (numeric parameters only, matching
  // upstream's uniformSpecs contract) is kept as-is here and resolved to a
  // concrete number per render; static values validate as before.
  if (value.kind == PlanValue::Kind::oscillator && (parameter.type == "float" || parameter.type == "int")) {
    return value;
  }
  if (parameter.type == "float") {
    // A float parameter may declare inline choices (the `rotation` parameter
    // of the palette filters); a bare choice name resolves as for `int`.
    if (!parameter.choices.empty()) value = enum_value(parameter, std::move(value), name);
    if (!(allow_non_finite_number && value.kind == PlanValue::Kind::null_value) &&
        (value.kind != PlanValue::Kind::number || (!allow_non_finite_number && !std::isfinite(value.number)))) {
      type_error(name, "must be a finite number");
    }
  } else if (parameter.type == "int") {
    if (!choices_for(parameter).empty()) value = enum_value(parameter, std::move(value), name);
    if (legacy_1x) {
      if (value.kind != PlanValue::Kind::number || !std::isfinite(value.number) ||
          std::trunc(value.number) != value.number) {
        type_error(name, "must be an integer");
      }
    } else {
      if (value.kind == PlanValue::Kind::boolean) value = PlanValue::number_value(value.boolean ? 1.0 : 0.0);
      if (value.kind != PlanValue::Kind::number) type_error(name, "must be an integer");
      const std::optional<double> min_v =
          (parameter.min.has_value() && parameter.min->kind == ValueKind::number)
              ? std::optional<double>(parameter.min->number)
              : std::nullopt;
      const std::optional<double> max_v =
          (parameter.max.has_value() && parameter.max->kind == ValueKind::number)
              ? std::optional<double>(parameter.max->number)
              : std::nullopt;
      const auto coerced = noisemaker::coerce_discrete_int(value.number, min_v, max_v);
      if (!coerced.ok) {
        type_error(name, coerced.error == noisemaker::DiscreteIntError::non_finite
                             ? "requires a finite number"
                             : "must round to an exact integer within |value| < 16777216");
      }
      value.number = coerced.value;
    }
  } else if (parameter.type == "bool" || parameter.type == "boolean") {
    if (allow_non_finite_number &&
        (value.kind == PlanValue::Kind::number || value.kind == PlanValue::Kind::null_value)) {
      value = PlanValue::boolean_value(value.kind == PlanValue::Kind::number ? value.number != 0.0 : true);
    }
    if (value.kind != PlanValue::Kind::boolean) type_error(name, "must be boolean");
  } else if (parameter.type == "color") {
    value = color_value(std::move(value), name);
    if (value.kind != PlanValue::Kind::array || (value.array.size() != 3 && value.array.size() != 4)) {
      type_error(name, "must be an RGB or RGBA color");
    }
    for (const auto& item : value.array) if (item.kind != PlanValue::Kind::number) type_error(name, "must be an RGB or RGBA color");
  } else if (parameter.type == "vec2" || parameter.type == "vec3" || parameter.type == "vec4") {
    const std::size_t width = static_cast<std::size_t>(parameter.type.back() - '0');
    if (value.kind != PlanValue::Kind::array || value.array.size() != width) type_error(name, "must be a " + parameter.type);
    for (const auto& item : value.array) {
      if (item.kind != PlanValue::Kind::number && item.kind != PlanValue::Kind::oscillator) {
        type_error(name, "must be a " + parameter.type);
      }
    }
  } else if (parameter.type == "mat3") {
    if (value.kind != PlanValue::Kind::array || value.array.size() != 9) type_error(name, "must be a mat3");
    for (const auto& item : value.array) if (item.kind != PlanValue::Kind::number || !std::isfinite(item.number)) type_error(name, "must be a mat3");
  } else if (parameter.type == "enum") {
    value = enum_value(parameter, std::move(value), name);
    if (value.kind != PlanValue::Kind::number) type_error(name, "must be an enum value");
  } else if (parameter.type == "member" || parameter.type == "palette") {
    value = enum_value(parameter, std::move(value), name);
    if (!allow_non_finite_number || !(value.kind == PlanValue::Kind::null_value ||
        (value.kind == PlanValue::Kind::number && !std::isfinite(value.number)))) {
      if (value.kind != PlanValue::Kind::number || !std::isfinite(value.number) ||
          std::trunc(value.number) != value.number) type_error(name, "must be an enum value");
    }
  } else if (parameter.type == "string") {
    if (value.kind != PlanValue::Kind::string) type_error(name, "must be a string");
    if (!choices_for(parameter).empty()) {
      const std::string key = final_member(value.string);
      if (const Value* found = choice(parameter, key); found != nullptr) value = copy_value(*found);
      else {
        bool direct = false;
        for (const auto& item : choices_for(parameter)) {
          const PlanValue candidate = copy_value(item.second);
          if (candidate.kind == PlanValue::Kind::string && candidate.string == value.string) { direct = true; break; }
        }
        if (!direct) throw std::invalid_argument("Parameter \"" + name + "\" must be one of " + choice_names(parameter, false));
      }
    }
  } else if (parameter.type == "surface") {
    if (value.kind == PlanValue::Kind::null_value || (value.kind == PlanValue::Kind::string && value.string == "none")) value = PlanValue::null();
    else if (value.kind == PlanValue::Kind::string && value.string == "inputTex") value = PlanValue::surface_value(graph::SurfaceReference::input());
    else if (value.kind != PlanValue::Kind::surface) type_error(name, "must be a surface reference");
  } else if (parameter.type == "volume" || parameter.type == "geometry") {
    if (value.kind != PlanValue::Kind::string || value.string.empty()) type_error(name, "must be a " + parameter.type + " reference");
  } else {
    throw std::invalid_argument("Unsupported parameter type \"" + parameter.type + "\"");
  }
  if (value.kind == PlanValue::Kind::number) {
    if (parameter.min.has_value() && parameter.min->kind == ValueKind::number && value.number < parameter.min->number) {
      throw std::invalid_argument("Parameter \"" + name + "\" must be at least " + number_text(parameter.min->number));
    }
    if (parameter.max.has_value() && parameter.max->kind == ValueKind::number && value.number > parameter.max->number) {
      throw std::invalid_argument("Parameter \"" + name + "\" must be at most " + number_text(parameter.max->number));
    }
  }
  return value;
}

void validate_sampling_radius(const Value& spec, const std::vector<ParameterDefinition>& params,
                              const std::string& base_path, int depth = 0) {
  if (depth > 8) {
    throw std::invalid_argument(base_path + " exceeds maximum nesting depth");
  }
  if (spec.kind == ValueKind::number) {
    if (!std::isfinite(spec.number) || spec.number < 0.0) {
      throw std::invalid_argument(base_path + " must be a non-negative finite number");
    }
    return;
  }
  if (spec.kind != ValueKind::object) {
    throw std::invalid_argument(base_path + " must be a non-negative number or a radius expression object");
  }
  if (spec.object.empty()) {
    throw std::invalid_argument(base_path + " must not be empty");
  }
  const auto find_key = [&](std::string_view key) -> const Value* {
    for (const auto& entry : spec.object) {
      if (entry.first == key) return &entry.second;
    }
    return nullptr;
  };
  const bool has_px = find_key("px") != nullptr;
  const bool has_param = find_key("param") != nullptr;
  std::string_view combine_key;
  if (!has_px && !has_param) {
    for (const auto& entry : spec.object) {
      if (entry.first == "max" || entry.first == "sum" || entry.first == "prod") {
        combine_key = entry.first;
        break;
      }
    }
  }
  const int form_count = (has_px ? 1 : 0) + (has_param ? 1 : 0) + (!combine_key.empty() ? 1 : 0);
  if (form_count != 1) {
    throw std::invalid_argument(base_path + " must specify exactly one of px, param, max, sum, or prod");
  }
  if (has_px) {
    for (const auto& entry : spec.object) {
      if (entry.first != "px" && entry.first != "renderScale") {
        throw std::invalid_argument(base_path + "." + entry.first + " is not a recognized pixel-radius field");
      }
    }
    const Value* px = find_key("px");
    if (px == nullptr || px->kind != ValueKind::number || !std::isfinite(px->number) || px->number < 0.0) {
      throw std::invalid_argument(base_path + ".px must be a non-negative finite number");
    }
    if (const Value* rs = find_key("renderScale"); rs != nullptr && rs->kind != ValueKind::boolean) {
      throw std::invalid_argument(base_path + ".renderScale must be a boolean");
    }
    return;
  }
  if (has_param) {
    for (const auto& entry : spec.object) {
      if (entry.first != "param" && entry.first != "scale" && entry.first != "add" &&
          entry.first != "min" && entry.first != "max" && entry.first != "abs" &&
          entry.first != "renderScale") {
        throw std::invalid_argument(base_path + "." + entry.first + " is not a recognized parameter-radius field");
      }
    }
    const Value* pname = find_key("param");
    if (pname == nullptr || pname->kind != ValueKind::string || pname->string.empty()) {
      throw std::invalid_argument(base_path + ".param must be a non-empty parameter name");
    }
    if (!params.empty()) {
      const bool found = std::any_of(params.begin(), params.end(),
                                     [&](const ParameterDefinition& p) { return p.name == pname->string; });
      if (!found) {
        throw std::invalid_argument(base_path + ".param names '" + pname->string + "', which is not declared in globals");
      }
    }
    for (std::string_view num_key : {"scale", "add", "min", "max"}) {
      if (const Value* nv = find_key(num_key); nv != nullptr && (nv->kind != ValueKind::number || !std::isfinite(nv->number))) {
        throw std::invalid_argument(base_path + "." + std::string(num_key) + " must be a finite number");
      }
    }
    const Value* min_v = find_key("min");
    const Value* max_v = find_key("max");
    if (min_v != nullptr && min_v->number < 0.0) {
      throw std::invalid_argument(base_path + ".min must be non-negative");
    }
    if (max_v != nullptr && max_v->number < 0.0) {
      throw std::invalid_argument(base_path + ".max must be non-negative");
    }
    if (min_v != nullptr && max_v != nullptr && min_v->number > max_v->number) {
      throw std::invalid_argument(base_path + ".min must not exceed max");
    }
    for (std::string_view bool_key : {"abs", "renderScale"}) {
      if (const Value* bv = find_key(bool_key); bv != nullptr && bv->kind != ValueKind::boolean) {
        throw std::invalid_argument(base_path + "." + std::string(bool_key) + " must be a boolean");
      }
    }
    return;
  }
  for (const auto& entry : spec.object) {
    if (entry.first != combine_key) {
      throw std::invalid_argument(base_path + "." + entry.first + " is not allowed alongside '" + std::string(combine_key) + "'");
    }
  }
  const Value* items = find_key(combine_key);
  if (items == nullptr || items->kind != ValueKind::array || items->array.empty()) {
    throw std::invalid_argument(base_path + "." + std::string(combine_key) + " must be a non-empty array of radius expressions");
  }
  for (std::size_t i = 0; i < items->array.size(); ++i) {
    validate_sampling_radius(items->array[i], params,
                             base_path + "." + std::string(combine_key) + "." + std::to_string(i),
                             depth + 1);
  }
}

bool is_truthy_value(const Value* value) {
  if (value == nullptr) return false;
  switch (value->kind) {
    case ValueKind::null_value:
      return false;
    case ValueKind::boolean:
      return value->boolean;
    case ValueKind::number:
      return std::isfinite(value->number) && value->number != 0.0;
    case ValueKind::string:
      return !value->string.empty();
    case ValueKind::array:
    case ValueKind::object:
      return true;
  }
  return false;
}

bool dim_specs_equal(const Value& a, const Value& b) {
  auto norm_str = [](const std::string& s) -> std::string_view {
    if (s == "full" || s == "100%") return "screen";
    return s;
  };
  if (a.kind != b.kind) return false;
  switch (a.kind) {
    case ValueKind::null_value:
      return true;
    case ValueKind::boolean:
      return a.boolean == b.boolean;
    case ValueKind::number:
      return a.number == b.number;
    case ValueKind::string:
      return norm_str(a.string) == norm_str(b.string);
    case ValueKind::array:
      if (a.array.size() != b.array.size()) return false;
      for (std::size_t i = 0; i < a.array.size(); ++i) {
        if (!dim_specs_equal(a.array[i], b.array[i])) return false;
      }
      return true;
    case ValueKind::object: {
      std::map<std::string, const Value*> ma;
      std::map<std::string, const Value*> mb;
      for (const auto& entry : a.object) {
        if (entry.second.kind != ValueKind::null_value) ma[entry.first] = &entry.second;
      }
      for (const auto& entry : b.object) {
        if (entry.second.kind != ValueKind::null_value) mb[entry.first] = &entry.second;
      }
      if (ma.size() != mb.size()) return false;
      auto ia = ma.begin();
      auto ib = mb.begin();
      for (; ia != ma.end(); ++ia, ++ib) {
        if (ia->first != ib->first || !dim_specs_equal(*ia->second, *ib->second)) return false;
      }
      return true;
    }
  }
  return false;
}

Value dimension_to_value(const TextureDefinition& tex, const char* key, const DimensionExpression& dim) {
  if (const auto* raw_dim = field(tex.raw, key); raw_dim != nullptr && raw_dim->kind != ValueKind::null_value) {
    return *raw_dim;
  }
  if (dim.raw.kind != ValueKind::null_value) return dim.raw;
  switch (dim.kind) {
    case DimensionKind::screen:
      return Value::string_value("screen");
    case DimensionKind::input:
      return Value::string_value("input");
    case DimensionKind::resolution:
      return Value::string_value("resolution");
    case DimensionKind::literal:
      return Value::number_value(dim.literal);
    case DimensionKind::parameter:
    case DimensionKind::power: {
      std::vector<std::pair<std::string, Value>> obj{{"param", Value::string_value(dim.parameter)}};
      if (dim.power != 1) obj.push_back({"power", Value::number_value(static_cast<double>(dim.power))});
      return Value::object_value(std::move(obj));
    }
    case DimensionKind::parameter_default:
      return Value::object_value({{"paramDefault", Value::string_value(dim.parameter)}});
    case DimensionKind::screen_division:
      return Value::object_value({{"screenDivide", Value::number_value(dim.literal)}});
    case DimensionKind::unknown:
      return Value::null();
  }
  return Value::null();
}

bool viewport_covers_outputs(const PassDefinition& pass, const Value& viewport,
                             const std::vector<TextureDefinition>& textures,
                             const Value* textures3d) {
  if (!is_truthy_value(&viewport)) return true;
  if (viewport.kind == ValueKind::string) {
    return viewport.string == "screen" || viewport.string == "full" || viewport.string == "100%";
  }
  if (viewport.kind != ValueKind::object) return false;
  for (const char* axis : {"x", "y"}) {
    if (const auto* v = field(viewport.object, axis); v != nullptr && v->kind != ValueKind::null_value) {
      if (v->kind != ValueKind::number || v->number != 0.0) return false;
    }
  }
  const Value* width_spec = field(viewport.object, "width");
  if (width_spec == nullptr || width_spec->kind == ValueKind::null_value) {
    width_spec = field(viewport.object, "w");
  }
  const Value* height_spec = field(viewport.object, "height");
  if (height_spec == nullptr || height_spec->kind == ValueKind::null_value) {
    height_spec = field(viewport.object, "h");
  }
  if (width_spec == nullptr || width_spec->kind == ValueKind::null_value ||
      height_spec == nullptr || height_spec->kind == ValueKind::null_value) {
    return false;
  }
  const auto& out_map = !pass.outputs.empty() ? pass.outputs : pass.storage_textures;
  if (out_map.empty()) return false;
  const Value screen_val = Value::string_value("screen");
  for (const auto& [slot, id] : out_map) {
    (void)slot;
    const TextureDefinition* found = nullptr;
    for (const auto& tex : textures) {
      if (tex.name == id) {
        found = &tex;
        break;
      }
    }
    if (found != nullptr) {
      const Value tw = dimension_to_value(*found, "width", found->width);
      const Value th = dimension_to_value(*found, "height", found->height);
      if (!dim_specs_equal(tw, *width_spec) || !dim_specs_equal(th, *height_spec)) return false;
      continue;
    }
    if (textures3d != nullptr && textures3d->kind == ValueKind::object) {
      if (const auto* spec3d = field(textures3d->object, id); spec3d != nullptr && spec3d->kind == ValueKind::object) {
        const Value* w3 = field(spec3d->object, "width");
        const Value* h3 = field(spec3d->object, "height");
        if (w3 == nullptr || h3 == nullptr || !dim_specs_equal(*w3, *width_spec) ||
            !dim_specs_equal(*h3, *height_spec)) {
          return false;
        }
        continue;
      }
    }
    if (!dim_specs_equal(*width_spec, screen_val) || !dim_specs_equal(*height_spec, screen_val)) {
      return false;
    }
  }
  return true;
}

void validate_tiling_declaration(const EffectDefinition& definition) {
  const bool has_tiling = definition.tiling.has_value();
  const bool has_reason = definition.tiling_reason.has_value();
  const bool has_radius = definition.sampling_radius.has_value();
  if (!has_tiling) {
    if (has_reason) throw std::invalid_argument("tilingReason requires tiling: \"none\" in effect \"" + definition.id + "\"");
    if (has_radius) throw std::invalid_argument("samplingRadius requires a tiling declaration in effect \"" + definition.id + "\"");
    return;
  }
  const std::string& tiling = *definition.tiling;
  if (tiling != "exact" && tiling != "overlap" && tiling != "none") {
    throw std::invalid_argument("Invalid tiling mode \"" + tiling + "\" in effect \"" + definition.id + "\"");
  }
  if (tiling == "exact") {
    if (has_reason) throw std::invalid_argument("tilingReason is only allowed when tiling is \"none\"");
    if (has_radius && (definition.sampling_radius->kind != ValueKind::number || definition.sampling_radius->number != 0.0)) {
      throw std::invalid_argument("samplingRadius must be 0 or omitted when tiling is \"exact\"");
    }
  } else if (tiling == "overlap") {
    if (has_reason) throw std::invalid_argument("tilingReason is only allowed when tiling is \"none\"");
    if (!has_radius) throw std::invalid_argument("samplingRadius is required when tiling is \"overlap\"");
    validate_sampling_radius(*definition.sampling_radius, definition.parameters, "samplingRadius", 0);
  } else if (tiling == "none") {
    if (!has_reason || dsl::is_blank(*definition.tiling_reason)) {
      throw std::invalid_argument("tilingReason must be a non-empty string when tiling is \"none\"");
    }
    if (has_radius) throw std::invalid_argument("samplingRadius must be omitted when tiling is \"none\"");
  }
  if (tiling == "exact" || tiling == "overlap") {
    std::vector<std::string> reasons;
    for (const auto& tex : definition.textures) {
      if (const auto* persistent = field(tex.raw, "persistent");
          persistent != nullptr && persistent->kind == ValueKind::boolean && persistent->boolean) {
        reasons.push_back("declares persistent texture '" + tex.name + "'");
      }
      if (tex.name.starts_with("global_")) {
        reasons.push_back("uses shared global state (" + tex.name + ")");
      }
    }
    const Value* textures3d = field(definition.raw, "textures3d");
    if (textures3d != nullptr && textures3d->kind == ValueKind::object) {
      for (const auto& entry : textures3d->object) {
        if (entry.second.kind == ValueKind::object) {
          if (const auto* persistent = field(entry.second.object, "persistent");
              persistent != nullptr && persistent->kind == ValueKind::boolean && persistent->boolean) {
            reasons.push_back("declares persistent texture '" + entry.first + "'");
          }
        }
        if (entry.first.starts_with("global_")) {
          reasons.push_back("uses shared global state (" + entry.first + ")");
        }
      }
    }
    if (const auto* ext_mesh = field(definition.raw, "externalMesh");
        ext_mesh != nullptr && ext_mesh->kind == ValueKind::string && !ext_mesh->string.empty()) {
      reasons.push_back("reads host-filled mesh geometry ('" + ext_mesh->string + "')");
    }
    std::set<std::string> definitely_written;
    std::set<std::string> written;
    std::set<std::string> read_before_write;
    for (const auto& pass : definition.passes) {
      if (pass.draw_mode.has_value() && !pass.draw_mode->empty() && *pass.draw_mode != "quad") {
        reasons.push_back("uses full-frame geometry draw mode (" + *pass.draw_mode + ")");
      }
      std::set<std::string> pass_inputs;
      for (const auto& [k, ref] : pass.inputs) {
        (void)k;
        if (ref.starts_with("global_")) reasons.push_back("uses shared global state (" + ref + ")");
        if (ref == "feedback" || ref == "selfTex") reasons.push_back("reads previous-frame feedback (" + ref + ")");
        pass_inputs.insert(ref);
      }
      std::vector<std::string> pass_outputs;
      for (const auto& map : {&pass.outputs, &pass.storage_textures}) {
        for (const auto& [k, ref] : *map) {
          (void)k;
          if (ref.starts_with("global_")) reasons.push_back("uses shared global state (" + ref + ")");
          if (ref.starts_with("feedback_")) reasons.push_back("reads previous-frame feedback (" + ref + ")");
          pass_outputs.push_back(ref);
        }
      }
      const bool has_blend = pass.blend.has_value() &&
                             (pass.blend->kind == BlendKind::factors || pass.blend->enabled);
      const Value* vp = pass.viewport.has_value() ? &(*pass.viewport) : field(pass.raw, "viewport");
      const bool has_clear = is_truthy_value(field(pass.raw, "clear"));
      const bool partial_viewport =
          vp != nullptr && is_truthy_value(vp) && !has_clear &&
          !viewport_covers_outputs(pass, *vp, definition.textures, textures3d);
      const bool partial = (pass.draw_mode.has_value() && !pass.draw_mode->empty() && *pass.draw_mode != "quad") ||
                           has_blend || partial_viewport;
      if (partial) {
        for (const auto& key : pass_outputs) pass_inputs.insert(key);
      }
      const bool definite = !pass.conditions.has_value() && !partial;
      for (const auto& key : pass_inputs) {
        if (!definitely_written.count(key)) read_before_write.insert(key);
      }
      for (const auto& key : pass_outputs) {
        written.insert(key);
        if (definite) definitely_written.insert(key);
      }
    }
    for (const auto& key : read_before_write) {
      if (written.count(key) && !key.starts_with("global_") && key != "outputTex") {
        reasons.push_back("reads previous-frame internal state (" + key + ")");
      }
    }
    if (!reasons.empty()) {
      throw std::invalid_argument("tiling \"" + tiling + "\" contradicts effect state/history: " + reasons.front());
    }
  }
}

}  // namespace

EffectRegistry::EffectRegistry(const EffectCatalog& catalog)
    : canonical_programs_(catalog.canonical_programs), reference_passes_(catalog.reference_passes),
      scatter_(catalog.scatter), scatter_contracts_(catalog.scatter_contracts), provenance_(catalog.provenance) {
  const bool has_admission = !canonical_programs_.empty() || !reference_passes_.empty() || scatter_.has_value() || !scatter_contracts_.empty();
  if (!has_admission) {
    if (!provenance_.schema.empty()) throw std::invalid_argument("Custom catalog cannot carry production provenance");
    for (const auto& definition : catalog.definitions) register_effect(definition);
    provenance_.schema = "noisemaker-cpp.execution-plan.custom";
    provenance_.cpu_behavioral_lock = "custom";
    provenance_.normalized_record_stream_sha256 = "custom";
    provenance_.compatibility_sha256 = "custom";
    return;
  }
  if (provenance_.schema.empty()) {
    for (const auto& definition : catalog.definitions) register_effect(definition);
    provenance_.schema = "noisemaker-cpp.execution-plan.custom";
    provenance_.cpu_behavioral_lock = "custom";
    provenance_.normalized_record_stream_sha256 = "custom";
    provenance_.compatibility_sha256 = "custom";
    return;
  }
  // The generated singleton's address is the private provenance capability.
  // Copies and caller-constructed catalogs retain no manifest authority, even
  // when their public fields and stored locks are copied byte-for-byte.
  const bool is_rolling_singleton = (&catalog == &effect_catalog());
  const bool is_bundled_legacy = is_bundled_legacy_catalog(&catalog);
  if (!is_rolling_singleton && !is_bundled_legacy)
    throw std::invalid_argument("Production catalog requires the generated singleton");
  if (is_rolling_singleton && (
      provenance_.schema != "noisemaker-cpp.effect-catalog-generator.v1" ||
      provenance_.backend_schema != "noisemaker-cpp.backend-compatibility.v1" ||
      provenance_.corpus_revision != "50d8877f11a9870994274e0213eebb9b06729733" ||
      provenance_.generated_payload_sha256 != "68c833766d1b7047cdfab4433c9c5a708e11fd59549605ee5e5cbfaea8144727" ||
      provenance_.normalized_record_stream_sha256 != "482c4e60dcb8692df5f9e46fa3ad0d5a1b778f5565a47358e19592411fbed6e0" ||
      provenance_.compatibility_sha256 != "10e9c2cabba3050bee1f17bd4925614d9b603829eb79a58f829535f2d77ec01d" ||
      provenance_.cpu_behavioral_lock != "ec17426c9895f26f6345bc245d8f99aa96c5cef9965091d4aa2ced4a08657a7c" ||
      provenance_.cpu_behavioral_file_count != 120 ||
      provenance_.cpu_revision != "ec17426c9895f26f6345bc245d8f99aa96c5cef9965091d4aa2ced4a08657a7c" ||
      provenance_.source_lock_sha256 != "ce3059a0b7ae3508e93a5a557878a3f5b6132435bc12206a3b6861a12aececea" ||
      provenance_.cpu_package_sha256 != "f00f155ac9c09fcda470f99210a7dae9e79985ca4d29a48f2bec26d63641d807" ||
      provenance_.cpu_package_lock_sha256 != "724bfaf208346605cae0ce9a74d0e84c76dd3aeb8fedb44fb894ad03c4dad03d" ||
      provenance_.cpu_source_lock_sha256 != "ad84228cf2f574ba82a44012154cb3141718b1355a151367e49d8c3be2d634a8" ||
      provenance_.upstream_revision != "50d8877f11a9870994274e0213eebb9b06729733" ||
      provenance_.upstream_tree != "2251abad49817e87828abedb424f6106333b1acc" ||
      provenance_.upstream_package_sha256 != "ba8dfb0a24172f5e93d970e8f277b5c7d0f93ef61e7b032a686d72f37d028cd5" ||
      provenance_.upstream_package_lock_sha256 != "9fef66fe26b1aa35c02a024d095c06ffaf76090c29d77b7524bf920737e57274" ||
      provenance_.first_effect_id != "classicNoisedeck/bitEffects" ||
      provenance_.last_effect_id != "synth3d/shape3d"))
    throw std::invalid_argument("Production catalog provenance authentication failed");
  const bool matches_v1_5_46 =
      is_bundled_legacy &&
      provenance_.schema == "noisemaker-cpp.effect-catalog-generator.v1" &&
      provenance_.backend_schema == "noisemaker-cpp.backend-compatibility.v1" &&
      provenance_.corpus_revision == "0c96a71abdf2808309865741390d8dec71b87ba4" &&
      provenance_.generated_payload_sha256 == "2cb41654c9635ace9546e4db13ae0979b338a8b1254e65f14f829ed77789d890" &&
      provenance_.normalized_record_stream_sha256 == "9ab6409e26011b2d68e6b336392592c6ed5311fb9bd77933eb1156a99097dad1" &&
      provenance_.compatibility_sha256 == "fe46247379418c04f7affad99b44128ec118f9a0a6d53cf35c803023b85f54e4" &&
      provenance_.cpu_behavioral_lock == "7be4bc58110272c0e8bd35963640ce7441f33244ea91eac687115faa46a6fbce" &&
      provenance_.cpu_behavioral_file_count == 98 &&
      provenance_.cpu_revision == "7be4bc58110272c0e8bd35963640ce7441f33244ea91eac687115faa46a6fbce" &&
      provenance_.source_lock_sha256 == "498eed221eadeeeb8712af2027f90f0c793062d1caa7bd9c8b77eb26572b2a8f" &&
      provenance_.cpu_package_sha256 == "f00f155ac9c09fcda470f99210a7dae9e79985ca4d29a48f2bec26d63641d807" &&
      provenance_.cpu_package_lock_sha256 == "724bfaf208346605cae0ce9a74d0e84c76dd3aeb8fedb44fb894ad03c4dad03d" &&
      provenance_.cpu_source_lock_sha256 == "a6405abf0a508d4b99c21ee122fda2ba16f42ad43dcdcb3ca433626a26b13d4a" &&
      provenance_.upstream_revision == "0c96a71abdf2808309865741390d8dec71b87ba4" &&
      provenance_.upstream_tree == "6d0414db69ef06de823e1270a53da764850b0036" &&
      provenance_.upstream_package_sha256 == "f4f3631825c68351c5b47d6e71f94da7cea030e7e1b84cdcd4306ba82b6466e5" &&
      provenance_.upstream_package_lock_sha256 == "b7aa419cfd1b161e86cd6eb5708f02d959aa354e4c511463ec9a57da9a9d39cb" &&
      provenance_.first_effect_id == "classicNoisedeck/bitEffects" &&
      provenance_.last_effect_id == "synth3d/shape3d";
  const bool matches_v1_0_351 =
      is_bundled_legacy &&
      provenance_.schema == "noisemaker-cpp.effect-catalog-generator.v1" &&
      provenance_.backend_schema == "noisemaker-cpp.backend-compatibility.v1" &&
      provenance_.corpus_revision == "b631fc2c37d75f4cedbdc5e760486f7ecd3a2ca8" &&
      provenance_.generated_payload_sha256 == "eb0a8a3ed382fde41670caf54386979e60035d2f4d4a5294ac69db1b766a35e7" &&
      provenance_.normalized_record_stream_sha256 == "fb72ad197ea19e667c5697fd234d983e5b70f299bad1d79bde69661969342215" &&
      provenance_.compatibility_sha256 == "21d474e62727301aa24cd2e84c7b4c8daec65f084f3f1eb448b2c369030b9002" &&
      provenance_.cpu_behavioral_lock == "5371081fc7103609a0051b17e330a17b9d0819ba3a063e810024642794c8a1e3" &&
      provenance_.cpu_behavioral_file_count == 98 &&
      provenance_.cpu_revision == "5371081fc7103609a0051b17e330a17b9d0819ba3a063e810024642794c8a1e3" &&
      provenance_.source_lock_sha256 == "fe3de11f8c4c0627024fb281e0cab112d4f017647be4b9e979535fdfb1088e39" &&
      provenance_.cpu_package_sha256 == "f00f155ac9c09fcda470f99210a7dae9e79985ca4d29a48f2bec26d63641d807" &&
      provenance_.cpu_package_lock_sha256 == "724bfaf208346605cae0ce9a74d0e84c76dd3aeb8fedb44fb894ad03c4dad03d" &&
      provenance_.cpu_source_lock_sha256 == "71bb1db2b645caf3e52abda1b616ce42f8815d3d9275f9152ca80b48f2bd80a9" &&
      provenance_.upstream_revision == "b631fc2c37d75f4cedbdc5e760486f7ecd3a2ca8" &&
      provenance_.upstream_tree == "0b911a99c9d93ec2fa98c56f62964a945753d407" &&
      provenance_.upstream_package_sha256 == "f744dec27bfa1c3408c58da88e916c4da71fe5f3fd34dc5633dfa9af05cc8b69" &&
      provenance_.upstream_package_lock_sha256 == "7bc2eaa3d228d4c69c6e0ef74e37efdd5f18b936297b42877d0efe0d9ae0b520" &&
      provenance_.first_effect_id == "classicNoisedeck/bitEffects" &&
      provenance_.last_effect_id == "synth3d/shape3d";
  if (is_bundled_legacy && !matches_v1_5_46 && !matches_v1_0_351)
    throw std::invalid_argument("Production catalog provenance authentication failed");
  manifest_backed_ = true;
  definitions_.reserve(catalog.definitions.size());
  for (const auto& definition : catalog.definitions) register_effect(definition);
  const bool strict_manifest = !catalog.provenance.schema.empty();
  // The two authenticated 1.x catalogs share a census independent of the live corpus.
  const auto& counts = provenance_.counts;
  if (is_bundled_legacy &&
      (counts.definitions != 210 || counts.passes != 348 || counts.reference_program_keys != 308 ||
       counts.backend_programs != 308 || counts.compatible_programs != 301 || counts.incompatible_programs != 0 ||
       counts.missing_passes != 0 || counts.scatter_passes != 16 || counts.executable_definitions != 210 ||
       counts.incomplete_definitions != 0 || catalog.provenance.backend_fragment_rows != 303 ||
       catalog.provenance.backend_unique_fragment_keys != 301 || catalog.provenance.backend_raw_exact != 308 ||
       catalog.provenance.backend_semantic_exact != 0))
    throw std::invalid_argument("Bundled catalog census drift");
  if (strict_manifest && (definitions_.size() != counts.definitions ||
      canonical_programs_.size() != counts.compatible_programs || reference_passes_.size() != counts.passes ||
      !scatter_.has_value() || scatter_contracts_.size() != 6 || !hex_sha256(provenance_.compatibility_sha256)))
    throw std::invalid_argument("Compatibility census cardinality drift");
  if (is_rolling_singleton && (provenance_.counts.definitions != 203 || provenance_.counts.passes != 342 || provenance_.counts.reference_program_keys != 302 ||
      provenance_.counts.backend_programs != 302 || provenance_.counts.compatible_programs != 295 || provenance_.counts.incompatible_programs != 0 ||
      provenance_.counts.missing_passes != 0 || provenance_.counts.scatter_passes != 16 || provenance_.counts.executable_definitions != 203 ||
      provenance_.counts.incomplete_definitions != 0))
    throw std::invalid_argument("Compatibility provenance census drift");
  if (is_rolling_singleton && (provenance_.backend_fragment_rows != 297 || provenance_.backend_unique_fragment_keys != 295 ||
      provenance_.backend_raw_exact != 302 || provenance_.backend_semantic_exact != 0))
    throw std::invalid_argument("Backend provenance census drift");
  std::set<std::string> canonical_keys;
  canonical_views_.reserve(canonical_programs_.size());
  for (const auto& row : canonical_programs_) {
    if (!canonical_keys.insert(row.program_key).second || row.effect_id.empty() || row.program.empty() ||
        row.program_key != row.effect_id + ":" + row.program)
      throw std::invalid_argument("Malformed or duplicate canonical compatibility identity: " + row.program_key);
    if (row.status != "compatible" && row.status != "incompatible") throw std::invalid_argument("Invalid canonical compatibility status");
    if (row.status == "compatible" && !row.reasons.empty()) throw std::invalid_argument("Compatible canonical row has reasons: " + row.program_key);
    if (row.status == "incompatible" && row.reasons.empty()) throw std::invalid_argument("Incompatible canonical row has no reasons: " + row.program_key);
    const auto slash = row.effect_id.find('/');
    const auto* definition = slash == std::string::npos ? nullptr : get(row.effect_id.substr(0, slash), row.effect_id.substr(slash + 1));
    if (definition == nullptr) throw std::invalid_argument("Canonical compatibility effect is not registered: " + row.effect_id);
    std::size_t pass_index = definition->passes.size();
    for (std::size_t i = 0; i < definition->passes.size(); ++i) if (definition->passes[i].program == row.program) { pass_index = i; break; }
    if (pass_index == definition->passes.size()) throw std::invalid_argument("Canonical compatibility pass is not registered: " + row.program_key);
    if (row.status == "compatible") {
      validate_compatible_raw(row, matches_v1_0_351, matches_v1_5_46);
      const auto* raw_effect = field(row.raw, "effect_id");
      const auto* raw_program = field(row.raw, "program");
      const auto* raw_key = field(row.raw, "program_key");
      const auto* raw_status = field(row.raw, "status");
      if (raw_effect == nullptr || raw_effect->kind != ValueKind::string || raw_effect->string != row.effect_id ||
          raw_program == nullptr || raw_program->kind != ValueKind::string || raw_program->string != row.program ||
          raw_key == nullptr || raw_key->kind != ValueKind::string || raw_key->string != row.program_key ||
          raw_status == nullptr || raw_status->kind != ValueKind::string || raw_status->string != "compatible")
        throw std::invalid_argument("Canonical compatibility identity cross-check failed: " + row.program_key);
      validate_authority_pass(row, definition->passes[pass_index]);
    }
    const auto* binding_outputs = field(row.raw, "binding_outputs");
    if (binding_outputs != nullptr && binding_outputs->kind == ValueKind::array) {
      // Every binding entry must join the registered definition: the pass at
      // the recorded index runs exactly this program under exactly this name.
      // The first binding is the row's own identity -- the derived first
      // definition pass with this program -- so the projections cannot drift.
      for (const auto& item : binding_outputs->array) {
        const std::size_t binding_index = static_cast<std::size_t>(
            field(item.object, "pass_index")->number);
        const auto& binding_pass = required_definition_pass(definition, binding_index, row.program_key);
        if (binding_pass.name != field(item.object, "pass_name")->string ||
            binding_pass.program != row.program)
          throw std::invalid_argument("Canonical compatibility binding does not join catalog: " + row.program_key);
        validate_sampler_sources(*field(item.object, "samplers"), binding_pass, row.program_key);
      }
      const auto& first = binding_outputs->array.front();
      if (static_cast<std::size_t>(field(first.object, "pass_index")->number) != pass_index)
        throw std::invalid_argument("Canonical compatibility first binding is not the row identity: " + row.program_key);
    }
    graph::PassAdmission view;
    view.status = row.status == "compatible" ? graph::AvailabilityStatus::compatible : graph::AvailabilityStatus::incompatible;
    view.identity = {pass_index, definition->passes[pass_index].name, row.program_key};
    view.canonical_factory = row.canonical_factory.value_or("");
    view.source_sha256 = row.source_sha256.value_or("");
    view.semantic_sha256 = row.semantic_sha256.value_or("");
    // Generated-route identity. `validate_compatible_raw` has already proven
    // these fields exist and are well formed for every compatible row; an
    // incompatible row keeps whatever the authenticated document carries and
    // is rejected by execution on status alone.
    view.typed_abi_sha256 = string_field(row.raw, "typed_abi_sha256");
    if (const auto* factory = field(row.raw, "factory"); factory != nullptr && factory->kind == ValueKind::object) {
      view.emitted_factory = string_field(factory->object, "emitted_factory");
      if (const auto* route = field(factory->object, "route"); route != nullptr && route->kind == ValueKind::object) {
        view.route_kind = string_field(route->object, "kind");
        // A custom adapter's binding ABI carries the compile defines: the
        // entries with no GLSL uniform of the same name. They stay in their
        // own list and never join the uniform ABI.
        if (view.route_kind == "custom_adapter") {
          std::set<std::string> uniform_names;
          if (const auto* uniforms = field(row.raw, "uniforms"); uniforms != nullptr && uniforms->kind == ValueKind::array)
            for (const auto& item : uniforms->array)
              if (item.kind == ValueKind::object) uniform_names.insert(string_field(item.object, "name"));
          const auto* abi = field(route->object, "binding_abi");
          const auto* entries = abi != nullptr && abi->kind == ValueKind::object
                                    ? field(abi->object, "uniforms") : nullptr;
          if (entries != nullptr && entries->kind == ValueKind::array) {
            for (const auto& item : entries->array) {
              if (item.kind != ValueKind::object) continue;
              const std::string name = string_field(item.object, "name");
              if (name.empty() || uniform_names.count(name) != 0) continue;
              graph::CompatibilityBinding define;
              define.name = name;
              define.cpp_type = string_field(item.object, "cpp_type");
              define.source = string_field(item.object, "source");
              if (define.cpp_type.empty() || define.source != "custom_adapter")
                throw std::invalid_argument("Malformed custom adapter compile define: " + row.program_key);
              view.compile_defines.push_back(std::move(define));
            }
          }
        }
      }
    }
    if (const auto* output_abi = field(row.raw, "output_abi");
        output_abi != nullptr && output_abi->kind == ValueKind::object) {
      if (const auto* extent = field(output_abi->object, "extent");
          extent != nullptr && extent->kind == ValueKind::object) {
        view.output_extent.width = extent_token(field(extent->object, "width"));
        view.output_extent.height = extent_token(field(extent->object, "height"));
        view.output_extent.format = extent_token(field(extent->object, "format"));
      }
    }
    view.dimensionality = string_field(row.raw, "dimensionality");
    view.draw_mode = string_field(row.raw, "draw_mode");
    for (const auto& reason : row.reasons) view.reasons.push_back({reason.first, reason.second});
    binding_array(field(row.raw, "samplers"), view.samplers);
    binding_array(field(row.raw, "uniforms"), view.uniforms);
    output_array(field(row.raw, "outputs"), view.outputs);
    if (const auto* capabilities = field(row.raw, "capabilities"); capabilities != nullptr)
      for (const auto& item : capabilities->array) view.capabilities.push_back(item.string);
    canonical_views_.emplace_back();
    if (binding_outputs != nullptr && binding_outputs->kind == ValueKind::array) {
      // One projection per binding: the binding's own output routes and
      // extent, and the binding-ABI digest serialized over them. The
      // program-level facts (factories, samplers, uniforms, defines, source
      // identity) stay shared.
      for (const auto& item : binding_outputs->array) {
        graph::PassAdmission binding_view = view;
        binding_view.identity = {
            static_cast<std::size_t>(field(item.object, "pass_index")->number),
            string_field(item.object, "pass_name"), row.program_key};
        // The base copy already carries the row's own samplers/outputs; a
        // binding's per-pass routes REPLACE them, never append.
        binding_view.samplers.clear();
        binding_view.outputs.clear();
        binding_array(field(item.object, "samplers"), binding_view.samplers);
        output_array(field(item.object, "outputs"), binding_view.outputs);
        if (const auto* extent = field(item.object, "extent");
            extent != nullptr && extent->kind == ValueKind::object) {
          binding_view.output_extent.width = extent_token(field(extent->object, "width"));
          binding_view.output_extent.height = extent_token(field(extent->object, "height"));
          binding_view.output_extent.format = extent_token(field(extent->object, "format"));
        }
        binding_view.binding_abi_sha256 = binding_abi_digest(
            row.raw, view.compile_defines, field(item.object, "samplers"),
            field(item.object, "outputs"), field(item.object, "extent"));
        canonical_views_.back().push_back(std::move(binding_view));
      }
    } else {
      view.binding_abi_sha256 = binding_abi_digest(row.raw, view.compile_defines);
      canonical_views_.back().push_back(std::move(view));
    }
  }
  std::set<std::tuple<std::string, std::size_t, std::string>> reference_keys;
  std::size_t expected_reference = 0;
  for (const auto& row : reference_passes_) {
    const auto identity = std::make_tuple(row.effect_id, row.pass_index, row.program_key);
    if (!reference_keys.insert(identity).second || row.status == "registered") throw std::invalid_argument("Malformed or duplicate reference pass compatibility");
    const auto slash = row.effect_id.find('/');
    const auto* definition = slash == std::string::npos ? nullptr : get(row.effect_id.substr(0, slash), row.effect_id.substr(slash + 1));
    if (definition == nullptr || row.pass_index >= definition->passes.size() || definition->passes[row.pass_index].name != row.pass_name ||
        definition->id + ":" + definition->passes[row.pass_index].program != row.program_key)
      throw std::invalid_argument("Reference pass identity does not join catalog: " + row.effect_id);
    validate_reference_authority(row, definition->passes[row.pass_index]);
    if (strict_manifest) {
      std::size_t ordinal = 0;
      for (const auto& candidate : definitions_) {
        for (std::size_t index = 0; index < candidate.passes.size(); ++index) {
          if (ordinal == expected_reference && (candidate.id != row.effect_id || index != row.pass_index))
            throw std::invalid_argument("Reference pass authority ordering drift");
          ++ordinal;
        }
      }
      ++expected_reference;
    }
    const auto canonical = std::find_if(canonical_programs_.begin(), canonical_programs_.end(), [&](const auto& item) { return item.program_key == row.program_key; });
    auto expected_reasons = [](std::initializer_list<std::pair<std::string_view, std::string_view>> values) {
      std::vector<std::pair<std::string, std::string>> result;
      for (const auto& value : values) result.emplace_back(value.first, value.second);
      return result;
    };
    if (row.status == "compatible" || row.status == "incompatible") {
      if (canonical == canonical_programs_.end() || canonical->status != row.status) throw std::invalid_argument("Reference/canonical compatibility status mismatch: " + row.program_key);
      if (row.status == "compatible" && !row.reasons.empty()) throw std::invalid_argument("Compatible reference has reasons: " + row.program_key);
      if (row.status == "incompatible" && row.reasons != canonical->reasons) throw std::invalid_argument("Incompatible reference reason mismatch: " + row.program_key);
    } else if (row.status == "missing") {
      const bool contract_row = std::any_of(scatter_contracts_.begin(), scatter_contracts_.end(), [&](const auto& item) { return item.program_key == row.program_key; });
      if (canonical != canonical_programs_.end() || (scatter_ && scatter_->program_key == row.program_key) || contract_row) throw std::invalid_argument("Missing reference has a backend row: " + row.program_key);
      if (row.reasons != expected_reasons({{"missing_backend_program", row.program_key}})) throw std::invalid_argument("Missing reference reason mismatch: " + row.program_key);
    } else if (row.status == "scatter") {
      const bool contract_row = std::any_of(scatter_contracts_.begin(), scatter_contracts_.end(), [&](const auto& item) { return item.program_key == row.program_key; });
      const bool wormhole_row = scatter_ && scatter_->program_key == row.program_key;
      if (canonical != canonical_programs_.end() || (!wormhole_row && !contract_row)) throw std::invalid_argument("Invalid scatter reference row");
      if (row.reasons != expected_reasons({{"explicit_scatter_adapter", row.program_key}})) throw std::invalid_argument("Scatter reference reason mismatch: " + row.program_key);
    } else throw std::invalid_argument("Invalid reference compatibility status");
  }
  if (strict_manifest && expected_reference != counts.passes) throw std::invalid_argument("Compatibility reference authority cardinality drift");
  if (scatter_ && (scatter_->program_key != "filter/wormhole:deposit" || scatter_->adapter != "noisemaker::scatter::wormhole::adapter" || scatter_->registry != "noisemaker::scatter::resolve_scatter_adapter" ||
      scatter_->draw_mode != "points" || scatter_->dimensionality != "image" || scatter_->count != "input" ||
      scatter_->input_texture != "inputTex" || scatter_->destination_mutation != "in_place_accumulate" ||
      !scatter_->blend || scatter_->uniforms.size() != 4 || scatter_->outputs.size() != 1 || scatter_->outputs[0].slot != 0 ||
      scatter_->outputs[0].physical_name != "fragColor" || scatter_->outputs[0].logical_route != "wormhole_accum" || scatter_->outputs[0].cpp_type != "glsl::Vec4" ||
      scatter_->uniforms[0].name != "kink" || scatter_->uniforms[1].name != "stride" || scatter_->uniforms[2].name != "rotation" || scatter_->uniforms[3].name != "wrap" ||
      std::any_of(scatter_->uniforms.begin(), scatter_->uniforms.end(), [](const auto& uniform) { return uniform.cpp_type != "double" || uniform.source != "effect_parameter" || uniform.name.empty(); }) ||
      scatter_->reasons != std::vector<std::pair<std::string, std::string>>{{"explicit_scatter_adapter", "filter/wormhole:deposit"}}))
    throw std::invalid_argument("Malformed scatter compatibility contract");
  const std::vector<std::tuple<const char*, const char*, const char*, const char*, const char*, const char*, size_t>> expected_contracts{
      {"points/physarum:deposit", "noisemaker::scatter::physarum::adapter", "points", "xyzTex", "input", "global_physarum_pheromone", 1},
      {"points/dla:depositGrid", "noisemaker::scatter::dla::adapter", "points", "xyzTex", "input", "global_dla_grid", 1},
      {"points/lenia:deposit", "noisemaker::scatter::lenia::adapter", "points", "xyzTex", "input", "global_lenia_density", 1},
      {"filter3d/flow3d:deposit", "noisemaker::scatter::flow3d::adapter", "points", "stateTex1", "pass", "global_flow3d_trail", 2},
      {"render/pointsRender:deposit", "noisemaker::scatter::points_render::adapter", "points", "xyzTex", "input", "global_points_trail", is_bundled_legacy ? 10U : 5U},
      {"render/pointsBillboardRender:deposit", "noisemaker::scatter::points_billboard_render::adapter", "billboards", "xyzTex", "input", "defocus", is_bundled_legacy ? 22U : 17U},
  };
  if (scatter_contracts_.size() != expected_contracts.size()) throw std::invalid_argument("Scatter contract cardinality drift");
  for (const auto& [key, adapter, draw_mode, input_texture, count, logical_route, uniform_count] : expected_contracts) {
    const auto contract = std::find_if(scatter_contracts_.begin(), scatter_contracts_.end(), [&](const auto& item) { return item.program_key == key; });
    if (contract == scatter_contracts_.end()) throw std::invalid_argument("Missing scatter compatibility contract: " + std::string(key));
    if (contract->adapter != adapter || contract->registry != "noisemaker::scatter::resolve_scatter_adapter" || contract->draw_mode != draw_mode ||
        contract->dimensionality != "image" || contract->count != count || contract->input_texture != input_texture ||
        contract->destination_mutation != "in_place_accumulate" || !contract->blend || contract->uniforms.size() != uniform_count ||
        contract->outputs.size() != 1 || contract->outputs[0].slot != 0 || contract->outputs[0].physical_name != "fragColor" ||
        contract->outputs[0].logical_route != logical_route || contract->outputs[0].cpp_type != "glsl::Vec4" ||
        std::any_of(contract->uniforms.begin(), contract->uniforms.end(), [&](const auto& uniform) {
          return uniform.cpp_type != default_view::scatter_type(key, uniform.name) ||
                 uniform.source != "effect_parameter" || uniform.name.empty();
        }) ||
        contract->reasons != std::vector<std::pair<std::string, std::string>>{{"explicit_scatter_adapter", key}})
      throw std::invalid_argument("Malformed particle-family scatter contract: " + std::string(key));
  }
}

EffectRegistry::EffectRegistry(std::vector<EffectDefinition> definitions) {
  provenance_.schema = "noisemaker-cpp.execution-plan.custom";
  provenance_.cpu_behavioral_lock = "custom";
  provenance_.normalized_record_stream_sha256 = "custom";
  provenance_.compatibility_sha256 = "custom";
  for (auto& definition : definitions) register_effect(std::move(definition));
}

EffectRegistry& EffectRegistry::register_effect(EffectDefinition definition) {
  if (definition.name_space.empty() || definition.function.empty()) throw std::invalid_argument("Effect definition requires namespace and func");
  if (definition.id.empty()) definition.id = definition.name_space + "/" + definition.function;
  if (definition.domain.empty()) definition.domain = "image";
  if (definition.id != definition.name_space + "/" + definition.function) throw std::invalid_argument("Effect definition id does not match namespace and func");
  if (definition.kind != "generator" && definition.kind != "filter" && definition.kind != "mixer") throw std::invalid_argument("Invalid effect kind \"" + definition.kind + "\"");
  if (definition.passes.empty()) throw std::invalid_argument("Effect definition requires at least one pass");
  const std::vector<std::string> domains = {"image", "volume-generator", "volume-filter", "volume-renderer", "loop-begin", "loop-end"};
  if (std::find(domains.begin(), domains.end(), definition.domain) == domains.end()) throw std::invalid_argument("Invalid effect domain \"" + definition.domain + "\"");
  if (get(definition.name_space, definition.function) != nullptr) throw std::invalid_argument("Effect \"" + definition.id + "\" is already registered");
  // Portable v2 format/version fail-closed validation.
  std::optional<std::string> declared_format = definition.portable_format;
  std::optional<double> declared_version;
  if (definition.portable_version.has_value()) declared_version = static_cast<double>(*definition.portable_version);
  for (const auto& [key, val] : definition.raw) {
    if (key == "format" && !declared_format.has_value() && val.kind == ValueKind::string) {
      declared_format = val.string;
    } else if ((key == "version" || key == "formatVersion") && val.kind == ValueKind::number) {
      if (key == "formatVersion" && (!std::isfinite(val.number) || std::trunc(val.number) != val.number ||
                                     val.number < 1.0 || val.number > static_cast<double>(kMaxSupportedPortableVersion))) {
        throw std::invalid_argument("Unsupported Portable formatVersion in effect \"" + definition.id + "\"");
      }
      if (!declared_version.has_value()) declared_version = val.number;
    }
  }
  if (declared_format.has_value()) {
    if (*declared_format != "noisemaker-portable-effect") {
      throw std::invalid_argument("Unsupported Portable format \"" + *declared_format + "\" in effect \"" + definition.id + "\"");
    }
    if (!declared_version.has_value() || !std::isfinite(*declared_version) ||
        std::trunc(*declared_version) != *declared_version ||
        static_cast<int>(*declared_version) != kMaxSupportedPortableVersion) {
      throw std::invalid_argument("Unsupported Portable package version in effect \"" + definition.id + "\"");
    }
  } else if (declared_version.has_value() &&
             (!std::isfinite(*declared_version) || std::trunc(*declared_version) != *declared_version ||
              static_cast<int>(*declared_version) > kMaxSupportedPortableVersion)) {
    throw std::invalid_argument("Unsupported Portable package version in effect \"" + definition.id + "\"");
  }
  validate_tiling_declaration(definition);
  if (definition.loop_level.has_value() && *definition.loop_level != "noise" &&
      *definition.loop_level != "exact") {
    throw std::invalid_argument("Invalid loopLevel \"" + *definition.loop_level + "\" in effect \"" + definition.id + "\"");
  }
  for (const auto& group : definition.cooperating_groups) {
    if (group.group.empty()) throw std::invalid_argument("Cooperating group name must be non-empty");
    if (group.role != "owner" && group.role != "writer" && group.role != "reader" &&
        group.role != "reader-writer" && group.role != "host-filled") {
      throw std::invalid_argument("Invalid cooperating group role \"" + group.role + "\"");
    }
    for (const auto& [res_name, res_role] : group.resources) {
      if (res_name.empty() ||
          (res_role != "read" && res_role != "write" && res_role != "read-write" && res_role != "host-filled")) {
        throw std::invalid_argument("Invalid cooperating group resource role \"" + res_role + "\"");
      }
    }
  }
  for (const auto& param : definition.parameters) {
    if (param.unset.has_value()) {
      if (param.type != "surface" && param.type != "volume" && param.type != "geometry") {
        throw std::invalid_argument("Parameter \"" + param.name + "\" unset policy is only valid for surface, volume, or geometry types");
      }
      if (*param.unset != "chain" && *param.unset != "black" && *param.unset != "own" && *param.unset != "named") {
        throw std::invalid_argument("Invalid unset behavior \"" + *param.unset + "\" for parameter \"" + param.name + "\"");
      }
    }
  }
  for (const auto* route : {&definition.output_tex, &definition.output_tex3d, &definition.output_geo,
                            &definition.output_xyz, &definition.output_velocity, &definition.output_rgba}) {
    if (*route && dsl::is_blank(**route)) throw std::invalid_argument("Effect output name must be a non-empty string");
  }
  for (auto& pass : definition.passes) {
    if (pass.outputs.empty()) pass.outputs = pass.storage_textures;
  }
  definitions_.push_back(std::move(definition));
  return *this;
}

const EffectDefinition* EffectRegistry::get(std::string_view name_space, std::string_view function) const noexcept {
  const std::string id = std::string(name_space) + "/" + std::string(function);
  for (const auto& definition : definitions_) if (definition.id == id) return &definition;
  return nullptr;
}

const EffectDefinition* EffectRegistry::resolve(std::string_view function, const std::vector<std::string>& search) const noexcept {
  for (const auto& name_space : search) if (const auto* result = get(name_space, function); result != nullptr) return result;
  return nullptr;
}

std::vector<const EffectDefinition*> EffectRegistry::list() const {
  std::vector<const EffectDefinition*> result;
  for (const auto& definition : definitions_) result.push_back(&definition);
  auto folded = [](std::string value) {
    for (char& character : value) if (character >= 'A' && character <= 'Z') character = static_cast<char>(character - 'A' + 'a');
    return value;
  };
  std::sort(result.begin(), result.end(), [&](const auto* left, const auto* right) {
    const std::string left_folded = folded(left->id);
    const std::string right_folded = folded(right->id);
    if (left_folded != right_folded) return left_folded < right_folded;
    return left->id < right->id;
  });
  return result;
}

NormalizedArguments EffectRegistry::normalize(const EffectDefinition& definition,
                                              const std::vector<ParameterArgument>& arguments,
                                              bool allow_non_finite_number,
                                              bool legacy_1x) const {
  std::vector<ParameterDefinition> params = definition.parameters;
  std::vector<std::pair<std::string, PlanValue>> values;
  std::vector<bool> present(params.size(), false);
  values.reserve(params.size());
  for (const auto& parameter : params) {
    if (parameter.default_value.has_value()) values.emplace_back(parameter.name, normalize_value(parameter, copy_value(*parameter.default_value), parameter.name, allow_non_finite_number, legacy_1x));
    else values.emplace_back(parameter.name, PlanValue::null());
  }
  const bool named = !arguments.empty() && arguments.front().name.has_value();
  // definition.js normalizeArguments: deprecated aliases resolve as upstream's
  // resolveParamAliases. Only named arguments participate. An alias without its
  // canonical name migrates its value, the canonical name wins when both are
  // supplied, and the alias is always consumed. A null value is the
  // authority's `undefined` argument value.
  std::set<std::string> canonical_supplied;
  std::set<std::string> alias_warned;
  if (named) {
    for (const auto& argument : arguments) {
      if (argument.name.has_value() && argument.value.kind != graph::PlanValue::Kind::null_value) canonical_supplied.insert(*argument.name);
    }
  }
  for (std::size_t index = 0; index < arguments.size(); ++index) {
    const std::optional<std::string> supplied = named ? arguments[index].name : (index < params.size() ? std::optional<std::string>(params[index].name) : std::nullopt);
    const std::string supplied_name = supplied.value_or("argument " + std::to_string(index + 1));
    std::string name = supplied_name;
    if (named && supplied.has_value()) {
      for (const auto& alias : definition.parameter_aliases) if (alias.first == *supplied) { name = alias.second; break; }
    }
    std::size_t parameter_index = params.size();
    for (std::size_t candidate = 0; candidate < params.size(); ++candidate) if (params[candidate].name == name) { parameter_index = candidate; break; }
    if (parameter_index == params.size()) {
      std::string accepted;
      for (const auto& parameter : params) { if (!accepted.empty()) accepted += ", "; accepted += parameter.name; }
      throw std::invalid_argument("Unknown parameter \"" + supplied_name + "\" for " + definition.id + "; accepted: " + accepted);
    }
    if (named && name != supplied_name) {
      // Every alias hit warns once, as upstream's S007 diagnostic does.
      if (arguments[index].value.kind != graph::PlanValue::Kind::null_value && alias_warned.insert(supplied_name).second) {
        std::cerr << "param '" << supplied_name << "' is deprecated, use '" << name
                  << "' instead. Aliases will be removed on " << kParameterAliasEolDate << ".\n";
        if (canonical_supplied.count(name) == 0U) {
          values[parameter_index].second = normalize_value(params[parameter_index], arguments[index].value, name, allow_non_finite_number, legacy_1x);
          present[parameter_index] = true;
        }
      }
      continue;
    }
    values[parameter_index].second = normalize_value(params[parameter_index], arguments[index].value, supplied_name, allow_non_finite_number, legacy_1x);
    present[parameter_index] = true;
  }
  for (std::size_t index = 0; index < params.size(); ++index) {
    if (!present[index] && !params[index].default_value.has_value()) throw std::invalid_argument("Missing required parameter \"" + params[index].name + "\" for " + definition.id);
  }
  NormalizedArguments result;
  for (std::size_t index = 0; index < params.size(); ++index) if (present[index] || params[index].default_value.has_value()) result.values.push_back({params[index].name, std::move(values[index].second)});
  return result;
}

graph::PassAdmission EffectRegistry::admission(const EffectDefinition& definition, std::size_t pass_index) const {
  if (pass_index >= definition.passes.size()) throw std::invalid_argument("Pass index out of range");
  const auto& pass = definition.passes[pass_index];
  graph::PassAdmission result;
  result.identity = {pass_index, pass.name, definition.id + ":" + pass.program};
  fill_authority_pass(result, pass);
  if (!manifest_backed_ && reference_passes_.empty()) {
    result.status = graph::AvailabilityStatus::compatible;
    return result;
  }
  const ReferencePassCompatibility* reference = nullptr;
  for (const auto& candidate : reference_passes_) if (candidate.effect_id == definition.id && candidate.pass_index == pass_index && candidate.program_key == result.identity.program_key) { reference = &candidate; break; }
  if (reference == nullptr) throw std::invalid_argument("Reference pass compatibility missing after validated construction");
  for (const auto& reason : reference->reasons) result.reasons.push_back({reason.first, reason.second});
  if (reference->status == "scatter") {
    result.status = graph::AvailabilityStatus::scatter;
    result.reasons = {{"explicit_scatter_adapter", result.identity.program_key}};
    // Bind the scatter contract that owns this exact program key.  The
    // single wormhole row must never leak onto the particle-family rows:
    // their routes differ (global_dla_grid vs wormhole_accum), and the
    // executor's pass-output-ABI check fails closed on a foreign route.
    if (scatter_ && scatter_->program_key == result.identity.program_key) {
      result.scatter = scatter_contract(*scatter_);
    } else {
      for (const auto& item : scatter_contracts_) {
        if (item.program_key == result.identity.program_key) {
          result.scatter = scatter_contract(item);
          break;
        }
      }
    }
    if (result.identity.program_key == "render/pointsBillboardRender:deposit") {
      if (!result.scatter.has_value() || pass.outputs.size() != 1U || pass.outputs[0].first != "fragColor" ||
          (pass.outputs[0].second != "defocus" && pass.outputs[0].second != "global_billboard_trail"))
        throw std::invalid_argument("Billboard scatter pass route differs from registered authority");
      result.scatter->outputs[0].logical_route = pass.outputs[0].second;
    }
    return result;
  }
  result.status = reference->status == "compatible" ? graph::AvailabilityStatus::compatible :
                  (reference->status == "incompatible" ? graph::AvailabilityStatus::incompatible : graph::AvailabilityStatus::missing);
  const auto canonical = std::find_if(canonical_programs_.begin(), canonical_programs_.end(), [&](const auto& item) { return item.program_key == reference->program_key; });
  if (canonical != canonical_programs_.end()) {
    const std::size_t index = static_cast<std::size_t>(canonical - canonical_programs_.begin());
    // A program bound by several authority passes carries one projection per
    // binding; dispatch always authenticates through the projection of the
    // pass being dispatched. A pass with no projection is a generation defect
    // and must fail closed here, not at the executor's ABI check.
    const auto& views = canonical_views_[index];
    const auto view_iterator = std::find_if(views.begin(), views.end(), [&](const auto& item) {
      return item.identity.index == pass_index && item.identity.name == pass.name;
    });
    if (view_iterator == views.end())
      throw std::invalid_argument("Canonical compatibility binding is not projected: " + reference->program_key);
    const auto& view = *view_iterator;
    result.canonical_factory = view.canonical_factory;
    result.source_sha256 = view.source_sha256;
    result.semantic_sha256 = view.semantic_sha256;
    result.emitted_factory = view.emitted_factory;
    result.route_kind = view.route_kind;
    result.typed_abi_sha256 = view.typed_abi_sha256;
    result.binding_abi_sha256 = view.binding_abi_sha256;
    result.output_extent = view.output_extent;
    result.compile_defines = view.compile_defines;
    result.dimensionality = view.dimensionality;
    result.draw_mode = view.draw_mode;
    result.capabilities = view.capabilities;
    result.samplers = view.samplers;
    result.uniforms = view.uniforms;
    result.outputs = view.outputs;
  }
  return result;
}

}  // namespace noisemaker::effects
