#include "noisemaker/dsl/compiler.hpp"

#include "noisemaker/dsl/parser.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <functional>
#include <limits>
#include <iostream>
#include <map>
#include <set>
#include <stdexcept>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>

namespace noisemaker::graph::detail {
namespace {

class CanonicalWriter final {
 public:
  void token(std::string_view value) {
    bytes_ += std::to_string(value.size());
    bytes_ += ':';
    bytes_ += value;
  }
  void number(double value) {
    // Canonical numeric values are IEEE-754 binary64 bits, written in
    // big-endian hexadecimal. This avoids implementation-specific decimal
    // formatting (including exponent spelling) and is directly portable to
    // JavaScript DataView/getUint32 hashing.
    std::uint64_t bits = 0;
    static_assert(sizeof(bits) == sizeof(value));
    std::memcpy(&bits, &value, sizeof(bits));
    char encoded[16]{};
    constexpr char hex[] = "0123456789abcdef";
    for (int index = 15; index >= 0; --index) {
      encoded[index] = hex[bits & 0xfu];
      bits >>= 4u;
    }
    token(std::string("number-bits:") + std::string(encoded, sizeof(encoded)));
  }
  void boolean(bool value) { token(value ? "true" : "false"); }
  void size(std::size_t value) { token(std::to_string(value)); }
  void optional(bool present) { boolean(present); }
  [[nodiscard]] const std::string& bytes() const noexcept { return bytes_; }

 private:
  std::string bytes_;
};

void value(CanonicalWriter& writer, const effects::Value& input);

void plan_value(CanonicalWriter& writer, const PlanValue& input) {
  writer.size(static_cast<std::size_t>(input.kind));
  switch (input.kind) {
    case PlanValue::Kind::null_value: break;
    case PlanValue::Kind::osc_effect_call:
      // The marker never reaches a render plan; argument resolution converts it.
      throw std::runtime_error("osc effect call marker reached the plan stream");
    case PlanValue::Kind::boolean: writer.boolean(input.boolean); break;
    case PlanValue::Kind::number: writer.number(input.number); break;
    case PlanValue::Kind::string: writer.token(input.string); break;
    case PlanValue::Kind::array:
      writer.size(input.array.size());
      for (const auto& item : input.array) plan_value(writer, item);
      break;
    case PlanValue::Kind::surface:
      writer.size(static_cast<std::size_t>(input.surface.kind));
      writer.token(input.surface.name);
      writer.size(input.surface.index);
      break;
    case PlanValue::Kind::oscillator:
      writer.size(static_cast<std::size_t>(input.number));
      for (const auto& field : input.array) plan_value(writer, field);
      break;
  }
}

void location(CanonicalWriter& writer, const dsl::SourceLocation& input) {
  writer.token(input.source_name);
  writer.size(input.line);
  writer.size(input.column);
  writer.size(input.index);
}

template <typename T, typename F>
void vector_values(CanonicalWriter& writer, const std::vector<T>& values, F&& emit) {
  writer.size(values.size());
  for (const auto& item : values) emit(writer, item);
}

void string_pairs(CanonicalWriter& writer, const std::vector<std::pair<std::string, std::string>>& values) {
  vector_values(writer, values, [](CanonicalWriter& out, const auto& item) {
    out.token(item.first); out.token(item.second);
  });
}

template <typename Fields>
void value_pairs(CanonicalWriter& writer, const Fields& values) {
  vector_values(writer, values, [](CanonicalWriter& out, const auto& item) {
    out.token(item.first); value(out, item.second);
  });
}

void optional_value(CanonicalWriter& writer, const std::optional<effects::Value>& input) {
  writer.optional(input.has_value());
  if (input.has_value()) value(writer, *input);
}

void optional_string(CanonicalWriter& writer, const std::optional<std::string>& input) {
  writer.optional(input.has_value());
  if (input.has_value()) writer.token(*input);
}

void dimension(CanonicalWriter& writer, const effects::DimensionExpression& input) {
  writer.size(static_cast<std::size_t>(input.kind));
  writer.token(input.parameter);
  writer.token(input.input_override);
  writer.number(input.literal);
  writer.number(input.default_value);
  writer.number(static_cast<double>(input.power));
  value(writer, input.raw);
}

void parameter(CanonicalWriter& writer, const effects::ParameterDefinition& input) {
  writer.token(input.name); writer.token(input.type); optional_value(writer, input.default_value);
  optional_string(writer, input.define); optional_value(writer, input.zero);
  value_pairs(writer, input.choices); value_pairs(writer, input.enum_values);
  optional_string(writer, input.enum_name); optional_value(writer, input.min); optional_value(writer, input.max);
  optional_string(writer, input.uniform); optional_string(writer, input.texture);
  optional_string(writer, input.color_mode_uniform); writer.boolean(input.cpu_only); value_pairs(writer, input.raw);
}

void blend(CanonicalWriter& writer, const std::optional<effects::BlendDefinition>& input) {
  writer.optional(input.has_value());
  if (input.has_value()) {
    writer.size(static_cast<std::size_t>(input->kind)); writer.boolean(input->enabled);
    writer.token(input->factors[0]); writer.token(input->factors[1]);
  }
}

void pass(CanonicalWriter& writer, const effects::PassDefinition& input) {
  writer.token(input.name); writer.token(input.program); string_pairs(writer, input.inputs);
  string_pairs(writer, input.outputs); value_pairs(writer, input.uniforms); optional_value(writer, input.count);
  optional_value(writer, input.repeat); optional_value(writer, input.conditions); optional_value(writer, input.viewport);
  blend(writer, input.blend); optional_string(writer, input.draw_mode); optional_value(writer, input.draw_buffers);
  if (!input.storage_textures.empty()) {
    writer.token("storageTextures");
    string_pairs(writer, input.storage_textures);
  }
  value_pairs(writer, input.raw);
}

void texture(CanonicalWriter& writer, const effects::TextureDefinition& input) {
  writer.token(input.name); dimension(writer, input.width); dimension(writer, input.height);
  optional_string(writer, input.format); value_pairs(writer, input.raw);
}

void value(CanonicalWriter& writer, const effects::Value& input) {
  writer.size(static_cast<std::size_t>(input.kind));
  writer.boolean(input.boolean); writer.number(input.number); writer.token(input.string);
  vector_values(writer, input.array, [](CanonicalWriter& out, const auto& item) { value(out, item); });
  value_pairs(writer, input.object);
}

void definition(CanonicalWriter& writer, const effects::EffectDefinition& input) {
  writer.token(input.id); writer.token(input.directory_name); writer.token(input.name); writer.token(input.name_space);
  writer.token(input.function); writer.token(input.kind); writer.token(input.domain); vector_values(writer, input.tags, [](auto& out, const auto& item) { out.token(item); });
  writer.token(input.description); string_pairs(writer, input.parameter_aliases);
  vector_values(writer, input.parameters, [](auto& out, const auto& item) { parameter(out, item); });
  vector_values(writer, input.passes, [](auto& out, const auto& item) { pass(out, item); });
  vector_values(writer, input.textures, [](auto& out, const auto& item) { texture(out, item); });
  optional_string(writer, input.external_texture); optional_string(writer, input.output_tex3d); optional_string(writer, input.output_geo);
  optional_string(writer, input.output_xyz); optional_string(writer, input.output_velocity); optional_string(writer, input.output_rgba);
  if (input.output_tex) {
    writer.token("outputTex");
    writer.token(*input.output_tex);
  }
  writer.boolean(input.iterated); optional_string(writer, input.loop_role); value_pairs(writer, input.raw);
}

void binding(CanonicalWriter& writer, const CompatibilityBinding& input) {
  writer.token(input.name); writer.token(input.type); writer.token(input.source); writer.token(input.source_name);
  writer.token(input.resource); writer.token(input.cpp_type);
}

void output(CanonicalWriter& writer, const CompatibilityOutput& input) {
  writer.size(input.slot); writer.token(input.physical_name);
  writer.token(input.logical_route); writer.token(input.cpp_type);
}

void authority_pass(CanonicalWriter& writer, const AuthorityPassMetadata& input) {
  writer.token(input.name); string_pairs(writer, input.inputs); string_pairs(writer, input.outputs); vector_values(writer, input.uniforms, [](auto& out, const auto& item) { out.token(item.first); plan_value(out, item.second); });
  writer.token(input.blend_kind); writer.boolean(input.blend); writer.token(input.blend_factors[0]); writer.token(input.blend_factors[1]);
  writer.optional(input.repeat.has_value()); if (input.repeat.has_value()) plan_value(writer, *input.repeat);
  writer.optional(input.defines.has_value()); if (input.defines.has_value()) value(writer, *input.defines);
  writer.optional(input.viewport.has_value()); if (input.viewport.has_value()) value(writer, *input.viewport);
}

void admission(CanonicalWriter& writer, const PassAdmission& input) {
  writer.size(input.identity.index); writer.token(input.identity.name); writer.token(input.identity.program_key);
  writer.size(static_cast<std::size_t>(input.status)); vector_values(writer, input.reasons, [](auto& out, const auto& item) { out.token(item.code); out.token(item.detail); });
  writer.token(input.canonical_factory); writer.token(input.source_sha256); writer.token(input.semantic_sha256);
  writer.token(input.emitted_factory); writer.token(input.route_kind); writer.token(input.typed_abi_sha256);
  writer.token(input.binding_abi_sha256);
  writer.token(input.output_extent.width); writer.token(input.output_extent.height); writer.token(input.output_extent.format);
  vector_values(writer, input.compile_defines, [](auto& out, const auto& item) { binding(out, item); });
  vector_values(writer, input.capabilities, [](auto& out, const auto& item) { out.token(item); });
  writer.token(input.dimensionality); writer.token(input.draw_mode);
  vector_values(writer, input.samplers, [](auto& out, const auto& item) { binding(out, item); });
  vector_values(writer, input.uniforms, [](auto& out, const auto& item) { binding(out, item); });
  vector_values(writer, input.outputs, [](auto& out, const auto& item) { output(out, item); }); authority_pass(writer, input.authority_pass);
  writer.optional(input.scatter.has_value());
  if (input.scatter.has_value()) {
    const auto& scatter = *input.scatter;
    writer.token(scatter.adapter); writer.token(scatter.registry); writer.token(scatter.draw_mode); writer.token(scatter.dimensionality);
    writer.token(scatter.count); writer.token(scatter.input_texture); writer.token(scatter.destination_mutation); writer.boolean(scatter.blend);
    vector_values(writer, scatter.uniforms, [](auto& out, const auto& item) { binding(out, item); });
    vector_values(writer, scatter.outputs, [](auto& out, const auto& item) { out.size(item.slot); out.token(item.physical_name); out.token(item.logical_route); out.token(item.cpp_type); });
  }
}

void snapshot(CanonicalWriter& writer, const PlanEffectSnapshot& input) {
  definition(writer, input.definition); vector_values(writer, input.admissions, [](auto& out, const auto& item) { admission(out, item); });
}

void surface(CanonicalWriter& writer, const SurfaceReference& input) {
  writer.size(static_cast<std::size_t>(input.kind)); writer.token(input.name); writer.size(input.index); location(writer, input.loc);
}

void step(CanonicalWriter& writer, const CompiledStep& input);

void chain_steps(CanonicalWriter& writer, const ExecutionChain& input) {
  location(writer, input.loc);
  vector_values(writer, input.steps, [](auto& out, const auto& item) { step(out, item); });
}

void dsl_value(CanonicalWriter& writer, const dsl::Value& input) {
  switch (input.kind) {
    case dsl::Value::Kind::number: writer.size(2); writer.number(input.number()); return;
    case dsl::Value::Kind::boolean: writer.size(1); writer.boolean(input.boolean()); return;
    case dsl::Value::Kind::string: writer.size(3); writer.token(input.string_value()); return;
    case dsl::Value::Kind::array: {
      writer.size(4);
      writer.size(input.array_value().values.size());
      for (const auto& item : input.array_value().values) dsl_value(writer, item);
      return;
    }
    case dsl::Value::Kind::color: {
      writer.size(4);
      writer.size(input.color_value().components.size());
      for (const double component : input.color_value().components) writer.number(component);
      return;
    }
    case dsl::Value::Kind::surface: {
      writer.size(5);
      const auto& surface = input.surface_value();
      writer.token(surface.name);
      writer.size(surface.index);
      return;
    }
    default: writer.size(0); return;
  }
}

void plan_entry(CanonicalWriter& writer, const ExecutionChain& input) {
  if (input.kind == ExecutionChain::Kind::chain) {
    chain_steps(writer, input);
    return;
  }
  if (input.kind == ExecutionChain::Kind::branch) {
    writer.token("branch");
    location(writer, input.loc);
    dsl_value(writer, input.condition);
    vector_values(writer, input.then_body, [](auto& out, const auto& item) { plan_entry(out, item); });
    vector_values(writer, input.elif_clauses, [](auto& out, const auto& item) {
      location(out, item.loc); dsl_value(out, item.condition);
      vector_values(out, item.body, [](auto& inner, const auto& entry) { plan_entry(inner, entry); });
    });
    vector_values(writer, input.else_body, [](auto& out, const auto& item) { plan_entry(out, item); });
    return;
  }
  if (input.kind == ExecutionChain::Kind::return_statement) {
    writer.token("return");
    location(writer, input.loc);
    writer.optional(input.return_value.has_value());
    if (input.return_value.has_value()) dsl_value(writer, *input.return_value);
    return;
  }
  writer.token(input.kind == ExecutionChain::Kind::break_statement ? "break" : "continue");
  location(writer, input.loc);
}

void step(CanonicalWriter& writer, const CompiledStep& input) {
  std::visit([&](const auto& current) {
    using T = std::decay_t<decltype(current)>;
    bool skip = false;
    if constexpr (std::is_same_v<T, ReadStep> || std::is_same_v<T, Read3DStep>) skip = current.skip;
    if (current.id || skip) {
      writer.token("element-metadata");
      optional_string(writer, current.id);
      writer.boolean(skip);
    }
    if constexpr (std::is_same_v<T, ReadStep>) { writer.token("read"); surface(writer, current.surface); location(writer, current.loc); }
    else if constexpr (std::is_same_v<T, WriteStep>) { writer.token("write"); surface(writer, current.surface); location(writer, current.loc); }
    else if constexpr (std::is_same_v<T, Write3DStep> || std::is_same_v<T, Read3DStep>) {
      writer.token(std::is_same_v<T, Write3DStep> ? "write3d" : "read3d");
      writer.token(current.volume); writer.token(current.geometry); location(writer, current.loc);
    } else {
      // A step without chain arguments keeps the original `effect` grammar.
      writer.token(current.inline_chains.empty() ? "effect" : "effect+inline");
      writer.token(current.effect.id); writer.token(current.effect.domain); writer.token(current.effect.kind); writer.size(current.snapshot_index);
      vector_values(writer, current.params, [](auto& out, const auto& item) { out.token(item.name); plan_value(out, item.value); });
      vector_values(writer, current.explicit_params, [](auto& out, const auto& item) { out.token(item); });
      vector_values(writer, current.passes, [](auto& out, const auto& item) { admission(out, item); });
      if (!current.inline_chains.empty()) {
        vector_values(writer, current.inline_chains, [](auto& out, const auto& item) { out.token(item.surface); chain_steps(out, item.chain); });
      }
      location(writer, current.loc);
    }
  }, input);
}


}  // namespace

std::string sha256(std::string_view input) {
  constexpr std::array<std::uint32_t, 64> k = {
      0x428a2f98u,0x71374491u,0xb5c0fbcfu,0xe9b5dba5u,0x3956c25bu,0x59f111f1u,0x923f82a4u,0xab1c5ed5u,
      0xd807aa98u,0x12835b01u,0x243185beu,0x550c7dc3u,0x72be5d74u,0x80deb1feu,0x9bdc06a7u,0xc19bf174u,
      0xe49b69c1u,0xefbe4786u,0x0fc19dc6u,0x240ca1ccu,0x2de92c6fu,0x4a7484aau,0x5cb0a9dcu,0x76f988dau,
      0x983e5152u,0xa831c66du,0xb00327c8u,0xbf597fc7u,0xc6e00bf3u,0xd5a79147u,0x06ca6351u,0x14292967u,
      0x27b70a85u,0x2e1b2138u,0x4d2c6dfcu,0x53380d13u,0x650a7354u,0x766a0abbu,0x81c2c92eu,0x92722c85u,
      0xa2bfe8a1u,0xa81a664bu,0xc24b8b70u,0xc76c51a3u,0xd192e819u,0xd6990624u,0xf40e3585u,0x106aa070u,
      0x19a4c116u,0x1e376c08u,0x2748774cu,0x34b0bcb5u,0x391c0cb3u,0x4ed8aa4au,0x5b9cca4fu,0x682e6ff3u,
      0x748f82eeu,0x78a5636fu,0x84c87814u,0x8cc70208u,0x90befffau,0xa4506cebu,0xbef9a3f7u,0xc67178f2u};
  std::array<std::uint32_t, 8> h = {0x6a09e667u,0xbb67ae85u,0x3c6ef372u,0xa54ff53au,0x510e527fu,0x9b05688cu,0x1f83d9abu,0x5be0cd19u};
  const std::uint64_t bit_length = static_cast<std::uint64_t>(input.size()) * 8u;
  const std::size_t padded = ((input.size() + 9u + 63u) / 64u) * 64u;
  std::string message(padded, '\0');
  std::memcpy(message.data(), input.data(), input.size()); message[input.size()] = static_cast<char>(0x80);
  for (int byte = 0; byte < 8; ++byte) message[padded - 1 - byte] = static_cast<char>(bit_length >> (byte * 8));
  for (std::size_t offset = 0; offset < padded; offset += 64) {
    std::array<std::uint32_t, 64> words{};
    for (std::size_t i = 0; i < 16; ++i) words[i] = (static_cast<std::uint32_t>(static_cast<unsigned char>(message[offset + 4*i])) << 24) | (static_cast<std::uint32_t>(static_cast<unsigned char>(message[offset + 4*i + 1])) << 16) | (static_cast<std::uint32_t>(static_cast<unsigned char>(message[offset + 4*i + 2])) << 8) | static_cast<std::uint32_t>(static_cast<unsigned char>(message[offset + 4*i + 3]));
    for (std::size_t i = 16; i < 64; ++i) { const auto s0 = std::rotr(words[i-15], 7u) ^ std::rotr(words[i-15], 18u) ^ (words[i-15] >> 3); const auto s1 = std::rotr(words[i-2], 17u) ^ std::rotr(words[i-2], 19u) ^ (words[i-2] >> 10); words[i] = words[i-16] + s0 + words[i-7] + s1; }
    auto working = h;
    for (std::size_t i = 0; i < 64; ++i) { const auto s1 = std::rotr(working[4], 6u) ^ std::rotr(working[4], 11u) ^ std::rotr(working[4], 25u); const auto ch = (working[4] & working[5]) ^ (~working[4] & working[6]); const auto temp1 = working[7] + s1 + ch + k[i] + words[i]; const auto s0 = std::rotr(working[0], 2u) ^ std::rotr(working[0], 13u) ^ std::rotr(working[0], 22u); const auto maj = (working[0] & working[1]) ^ (working[0] & working[2]) ^ (working[1] & working[2]); const auto temp2 = s0 + maj; working = {temp1 + temp2, working[0], working[1], working[2], working[3] + temp1, working[4], working[5], working[6]}; }
    for (std::size_t i = 0; i < 8; ++i) h[i] += working[i];
  }
  std::string result; result.reserve(64); constexpr char hex[] = "0123456789abcdef";
  for (const auto word : h) for (int shift = 28; shift >= 0; shift -= 4) result += hex[(word >> shift) & 0xfu];
  return result;
}

std::string admission_sha256(const PassAdmission& input) {
  CanonicalWriter writer; admission(writer, input); return sha256(writer.bytes());
}

std::string snapshot_sha256(const PlanEffectSnapshot& input) {
  CanonicalWriter writer; snapshot(writer, input); return sha256(writer.bytes());
}

std::string plan_payload_sha256(const ExecutionPlan& input) {
  CanonicalWriter writer;
  vector_values(writer, input.search, [](auto& out, const auto& item) { out.token(item); });
  vector_values(writer, input.effects, [](auto& out, const auto& item) { snapshot(out, item); });
  vector_values(writer, input.chains, [](auto& out, const auto& item) { plan_entry(out, item); });
  surface(writer, input.render_surface); writer.boolean(input.require_executable); writer.boolean(input.executable);
  vector_values(writer, input.availability, [](auto& out, const auto& item) { admission(out, item); });
  return sha256(writer.bytes());
}

}  // namespace noisemaker::graph::detail

namespace noisemaker::dsl {
namespace {

using graph::ExecutionChain;
using graph::ExecutionPlan;
using graph::PlanValue;
using graph::SurfaceReference;

struct ResolvedArgument { std::optional<std::string> name; PlanValue value; SourceLocation loc{}; bool undefined_value = false; };

// The authority's `let` bindings: a partial keeps its call unresolved (its
// arguments resolve where it is called), an alias names an effect function,
// and a value binding resolves its expression at its first use.
struct UnboundRef { std::string name; SourceLocation loc; };

// Mirrors upstream validator.js substitute(clone(v.expr), [v.name]): the
// unbound identifiers that survive declaration-time substitution, so partial
// and call lets refuse direct and indirect cycles at declaration time.
struct Partial {
  Call call;
  std::size_t color_splat_limit = std::numeric_limits<std::size_t>::max();
  std::vector<std::vector<UnboundRef>> partial_positional;
  std::map<std::string, std::vector<UnboundRef>> partial_named;
  std::vector<UnboundRef> unbound_refs;
};
struct Alias { std::string name; };
struct LazyValue {
  std::variant<Value, Call> expression;
  std::optional<PlanValue> value;
  std::vector<UnboundRef> unbound_refs;
  // Whether the resolved value came from a string literal, directly or through
  // another value binding; the authority's evaluateValue meta carries this so
  // osc() can refuse a quoted string type.
  bool from_string = false;
};
using InternalBinding = std::variant<LazyValue, Partial, Alias>;

// Mirrors the authority's callArgsBySlot: positional arguments keep their
// order; named arguments keep their first-occurrence order with the last
// occurrence's value, so a duplicate keyword collapses to one entry.
struct SlotArgs {
  std::vector<const CallArgument*> positional;
  std::vector<std::pair<std::string, const CallArgument*>> named;
};

SlotArgs call_args_by_slot(const Call& call) {
  SlotArgs out;
  std::map<std::string, std::size_t> index;
  for (const auto& argument : call.arguments) {
    if (!argument.name.has_value()) {
      out.positional.push_back(&argument);
      continue;
    }
    const auto found = index.find(*argument.name);
    if (found == index.end()) {
      index.emplace(*argument.name, out.named.size());
      out.named.push_back({*argument.name, &argument});
    } else {
      out.named[found->second].second = &argument;
    }
  }
  return out;
}

bool add_unique_ref(std::vector<UnboundRef>& refs, UnboundRef ref) {
  for (const auto& item : refs) if (item.name == ref.name) return false;
  refs.push_back(std::move(ref));
  return true;
}


// The authority's CompileScope: the bindings of a program plus the compiler of
// chain arguments. A chain in an argument compiles to its own chain that writes
// a hidden surface named `inline:N`; the consuming step carries it.
struct Diagnostic {
  std::string code;
  std::string severity;
  std::string message;
};

struct Scope {
  std::map<std::string, InternalBinding> bindings;
  const effects::EffectRegistry* registry = nullptr;
  std::vector<std::string> search;
  std::vector<graph::InlineChain>* pending = nullptr;
  std::size_t inline_count = 0;
  std::vector<std::string> pending_names;
  std::vector<Diagnostic> diagnostics;
  ExecutionPlan* plan = nullptr;
  SourceLocation first_unavailable{};
  bool have_unavailable = false;
};

[[noreturn]] void value_error(std::string message, const SourceLocation& loc) {
  throw DslError(std::move(message), loc);
}

PlanValue evaluate(const Value& value, Scope& scope, int osc_depth = 0,
                   const std::vector<std::string>& resolving = {}, bool* from_string = nullptr);
ExecutionChain compile_chain(const Chain& chain, Scope& scope, bool inline_chain);

// Mirrors upstream std_enums.js oscKind (sine..noise2d; noise/noise1d alias kind
// 5, noise2d is the two-stage periodic noise).
constexpr std::array<std::pair<std::string_view, int>, 8> kOscKinds{{
    {"sine", 0}, {"tri", 1}, {"saw", 2}, {"sawInv", 3}, {"square", 4},
    {"noise", 5}, {"noise1d", 5}, {"noise2d", 6}}};
constexpr std::array<std::string_view, 6> kOscParamOrder{"type", "min", "max", "speed", "offset", "seed"};
constexpr int kMaxAutomationDepth = 8;

// Mirrors upstream shaders/src/lang/std_enums.js (palette entries come from the
// registry's filter/palette definition so they stay in lockstep with the
// catalog). Table values stay as the registry's choice values.
using EnumTable = std::map<std::string, effects::Value>;

EnumTable null_map(std::initializer_list<std::pair<const std::string, effects::Value>> entries) {
  return EnumTable(entries);
}

const std::map<std::string, EnumTable>& static_std_enums() {
  static const std::map<std::string, EnumTable> table{
      {"channel", null_map({{"r", effects::Value::number_value(0.0)}, {"g", effects::Value::number_value(1.0)},
                            {"b", effects::Value::number_value(2.0)}, {"a", effects::Value::number_value(3.0)}})},
      {"color", null_map({{"mono", effects::Value::number_value(0.0)}, {"rgb", effects::Value::number_value(1.0)},
                          {"hsv", effects::Value::number_value(2.0)}})},
      {"oscType", null_map({{"sine", effects::Value::number_value(0.0)}, {"linear", effects::Value::number_value(1.0)},
                            {"sawtooth", effects::Value::number_value(2.0)}, {"sawtoothInv", effects::Value::number_value(3.0)},
                            {"square", effects::Value::number_value(4.0)}, {"noise1d", effects::Value::number_value(5.0)},
                            {"noise2d", effects::Value::number_value(6.0)}})},
      {"oscKind", null_map({{"sine", effects::Value::number_value(0.0)}, {"tri", effects::Value::number_value(1.0)},
                            {"saw", effects::Value::number_value(2.0)}, {"sawInv", effects::Value::number_value(3.0)},
                            {"square", effects::Value::number_value(4.0)}, {"noise", effects::Value::number_value(5.0)},
                            {"noise1d", effects::Value::number_value(5.0)}, {"noise2d", effects::Value::number_value(6.0)}})},
      {"midiMode", null_map({{"noteChange", effects::Value::number_value(0.0)}, {"gateNote", effects::Value::number_value(1.0)},
                             {"gateVelocity", effects::Value::number_value(2.0)}, {"triggerNote", effects::Value::number_value(3.0)},
                             {"velocity", effects::Value::number_value(4.0)}, {"cc", effects::Value::number_value(5.0)},
                             {"cc14", effects::Value::number_value(6.0)}, {"nrpn", effects::Value::number_value(7.0)},
                             {"pitchBend", effects::Value::number_value(8.0)}, {"pressure", effects::Value::number_value(9.0)},
                             {"polyPressure", effects::Value::number_value(10.0)}})},
      {"midiZone", null_map({{"lower", effects::Value::number_value(0.0)}, {"upper", effects::Value::number_value(1.0)}})},
      {"audioBand", null_map({{"low", effects::Value::number_value(0.0)}, {"mid", effects::Value::number_value(1.0)},
                              {"high", effects::Value::number_value(2.0)}, {"vol", effects::Value::number_value(3.0)},
                              {"raw", effects::Value::number_value(4.0)}})},
  };
  return table;
}
// Mirrors upstream shaders/src/renderer/canvas.js sanitizeEnumName.
std::optional<std::string> sanitize_enum_name(const std::string& name) {
  std::string result;
  for (std::size_t index = 0; index < name.size();) {
    if (std::isspace(static_cast<unsigned char>(name[index]))) {
      std::size_t run = 0;
      while (index + run < name.size() && std::isspace(static_cast<unsigned char>(name[index + run]))) ++run;
      if (index + run < name.size()) {
        unsigned char next = static_cast<unsigned char>(name[index + run]);
        if (std::isalpha(next)) result.push_back(static_cast<char>(std::toupper(next)));
        else result.push_back(name[index + run]);
        index += run + 1;
        continue;
      }
      index += run;
      continue;
    }
    result.push_back(name[index++]);
  }
  std::string cleaned;
  for (const char item : result) {
    const unsigned char character = static_cast<unsigned char>(item);
    if (std::isalnum(character) || item == '_') cleaned.push_back(item);
  }
  bool valid = !cleaned.empty();
  if (valid && !(std::isalpha(static_cast<unsigned char>(cleaned[0])) || cleaned[0] == '_')) valid = false;
  for (std::size_t index = 1; valid && index < cleaned.size(); ++index) {
    const unsigned char character = static_cast<unsigned char>(cleaned[index]);
    if (!(std::isalnum(character) || cleaned[index] == '_')) valid = false;
  }
  if (!valid) return std::nullopt;
  return cleaned;
}

struct EnumTables {
  // effect namespace -> object(function -> object(parameter -> object(choice -> value)))
  std::map<std::string, effects::Value> registered;
  // table name -> object(member -> value), including the registry's palette
  std::map<std::string, effects::Value> standard;
};

effects::Value& object_entry(effects::Value& object, const std::string& name) {
  for (auto& member : object.object) {
    if (member.first == name) return member.second;
  }
  object.object.push_back(effects::ObjectEntry{name, effects::Value::object_value({})});
  return object.object.back().second;
}

// Mirrors the authority's enumsFor: one table set per registry, cached against
// the registry's effect count so a rebuilt registry gets fresh tables.
const EnumTables& enums_for(const Scope& scope) {
  struct CacheEntry {
    std::size_t count = 0;
    std::optional<EnumTables> tables;
  };
  static std::map<const effects::EffectRegistry*, CacheEntry> cache;
  const std::size_t count = scope.registry->list().size();
  CacheEntry& entry = cache[scope.registry];
  if (entry.tables.has_value() && entry.count == count) return *entry.tables;

  EnumTables tables;
  for (const auto& [name, members] : static_std_enums()) {
    tables.standard[name] = effects::Value::object_value({members.begin(), members.end()});
  }
  if (const auto* palette = scope.registry->get("filter", "palette"); palette != nullptr) {
    for (const auto& parameter : palette->parameters) {
      if (parameter.name != "index") continue;
      auto& palette_table = tables.standard["palette"];
      palette_table = effects::Value::object_value({});
      for (const auto& [name, value] : parameter.choices) {
        if (!name.empty() && name.back() == ':') continue;
        if (value.kind == effects::ValueKind::null_value) continue;
        palette_table.object.push_back(effects::ObjectEntry{name, value});
      }
    }
  }
  for (const auto* effect : scope.registry->list()) {
    auto& namespace_object = tables.registered[effect->name_space];
    if (namespace_object.kind != effects::ValueKind::object) namespace_object = effects::Value::object_value({});
    for (const auto& parameter : effect->parameters) {
      if (parameter.choices.empty() || parameter.enum_name.has_value()) continue;
      auto& function_object = object_entry(namespace_object, effect->function);
      auto& parameter_object = object_entry(function_object, parameter.name);
      for (const auto& [choice_name, value] : parameter.choices) {
        if (!choice_name.empty() && choice_name.back() == ':') continue;
        if (value.kind == effects::ValueKind::null_value) continue;
        parameter_object.object.push_back(effects::ObjectEntry{choice_name, value});
        if (const auto sanitized = sanitize_enum_name(choice_name);
            sanitized.has_value() && *sanitized != choice_name) {
          parameter_object.object.push_back(effects::ObjectEntry{*sanitized, value});
        }
      }
    }
  }
  entry.count = count;
  entry.tables = std::move(tables);
  return *entry.tables;
}

std::optional<effects::Value> resolve_enum_path(const std::vector<std::string>& segments, const Scope& scope) {
  if (segments.empty()) return std::nullopt;
  const EnumTables& tables = enums_for(scope);
  const auto& head = segments.front();
  std::optional<effects::Value> current;
  if (const auto found = tables.registered.find(head); found != tables.registered.end()) {
    current = found->second;  // the namespace's object tree
  } else if (const auto standard_table = tables.standard.find(head); standard_table != tables.standard.end()) {
    current = standard_table->second;
  } else {
    return std::nullopt;
  }
  for (std::size_t index = 1; index < segments.size(); ++index) {
    if (!current.has_value() || current->kind != effects::ValueKind::object) return std::nullopt;
    bool member_found = false;
    for (const auto& member : current->object) {
      if (member.first == segments[index]) {
        const effects::Value next = member.second;
        current = next;
        member_found = true;
        break;
      }
    }
    if (!member_found) return std::nullopt;
  }
  return current;
}

bool is_oscillator_call(const Call& call);

bool unsupported_input_name(std::string_view name) { return name == "midi" || name == "audio"; }

// The authority's parser makes osc() an oscillator only when it has a `type:`
// keyword, an oscKind member as its first positional, no arguments at all, or
// keywords that are all oscillator fields. Any other osc() stays a call to an
// effect named `osc`, which a parameter gives its default with S002, without
// evaluating the call's arguments.
bool is_oscillator_call(const Call& call) {
  std::vector<const Value*> positional;
  std::vector<const CallArgument*> named;
  for (const auto& argument : call.arguments) {
    if (argument.name.has_value()) named.push_back(&argument);
    else positional.push_back(&argument.value);
  }
  const bool type_named = std::any_of(named.begin(), named.end(),
                                      [](const auto* argument) { return *argument->name == "type"; });
  const bool first_is_osc_kind = !positional.empty() && positional.front()->kind == Value::Kind::identifier &&
                                 positional.front()->identifier_value().name.rfind("oscKind.", 0) == 0;
  const bool no_arguments = positional.empty() && named.empty();
  const bool all_named_are_fields = !named.empty() &&
      std::all_of(named.begin(), named.end(), [](const auto* argument) {
        return std::find(kOscParamOrder.begin(), kOscParamOrder.end(), *argument->name) != kOscParamOrder.end();
      });
  return type_named || first_is_osc_kind || no_arguments || all_named_are_fields;
}

PlanValue ignore_input(const Call& call) {
  std::cerr << "Warning: " << call.name << "() is unsupported in CPU ports; real-time input is unavailable. Ignoring this unsupported input value.\n";
  // DSL values have no null literal; this marker never enters the render plan.
  return PlanValue::null();
}

// Upstream resolveAutomationEnum(node.oscType, 'oscKind', 0, 0..6, 'osc', 'type'):
// a number, an enum member path or a bare oscKind name gives the kind it names
// when that is one of 0 to 6. Anything else gives undefined, and the caller
// falls back to 0 with S002.
std::optional<int> osc_type_of(const PlanValue& raw, const Scope& scope) {
  std::optional<double> kind;
  if (raw.kind == PlanValue::Kind::number) {
    kind = raw.number;
  } else if (raw.kind == PlanValue::Kind::string) {
    if (raw.string.find('.') != std::string::npos) {
      std::vector<std::string> segments;
      std::size_t start = 0;
      while (true) {
        const std::size_t dot = raw.string.find('.', start);
        segments.push_back(raw.string.substr(start, dot == std::string::npos ? std::string::npos : dot - start));
        if (dot == std::string::npos) break;
        start = dot + 1;
      }
      if (const auto resolved = resolve_enum_path(segments, scope);
          resolved.has_value() && resolved->kind == effects::ValueKind::number) {
        kind = resolved->number;
      }
    } else {
      const auto found = std::find_if(kOscKinds.begin(), kOscKinds.end(),
                                      [&](const auto& item) { return item.first == raw.string; });
      if (found != kOscKinds.end()) kind = static_cast<double>(found->second);
    }
  }
  if (!kind.has_value()) return std::nullopt;
  const double value = *kind;
  if (!(std::isfinite(value) && value == std::trunc(value) && value >= 0 && value <= 6)) return std::nullopt;
  return static_cast<int>(value);
}

// The name upstream's pushDiag appends to the S002 message (extractIdentifierName):
// an identifier or member path, or the literal's value, with `[Type]` when the
// value is falsy or the node has none.
std::string js_number_text(double value) {
  if (value == 0.0 && std::signbit(value)) return "0";
  char buffer[32]{};
  const auto result = std::to_chars(buffer, buffer + sizeof(buffer), value);
  return std::string(buffer, result.ptr);
}

std::string osc_type_label(const PlanValue& raw, const Value& node) {
  if (raw.kind == PlanValue::Kind::osc_effect_call) return "osc";
  if (raw.kind == PlanValue::Kind::string || (raw.kind == PlanValue::Kind::number && raw.number != 0.0) ||
      (raw.kind == PlanValue::Kind::boolean && raw.boolean)) {
    if (raw.kind == PlanValue::Kind::number) return js_number_text(raw.number);
    if (raw.kind == PlanValue::Kind::boolean) return "true";
    return raw.string;
  }
  if (raw.kind == PlanValue::Kind::number) return "[Number]";
  if (raw.kind == PlanValue::Kind::boolean) return "[Boolean]";
  if (node.kind == Value::Kind::color) {
    std::string text;
    std::vector<double> components(node.color_value().components);
    if (components.size() == 3) components.push_back(1.0);
    for (std::size_t index = 0; index < components.size(); ++index) {
      if (index) text += ',';
      text += js_number_text(components[index]);
    }
    return text;
  }
  if (raw.kind == PlanValue::Kind::array) {
    return node.kind == Value::Kind::vector ? "vec" + std::to_string(node.vector().width) : "[ArrayLiteral]";
  }
  if (raw.kind == PlanValue::Kind::oscillator) return "[Oscillator]";
  if (node.kind == Value::Kind::call) {
    const std::string_view name = node.call().name;
    if (name == "osc") return "[Oscillator]";
    if (name == "midi") return "[Midi]";
    if (name == "audio") return "[Audio]";
  }
  return "[unknown]";
}

// The authority's compileOscillator: positional arguments fill
// type/min/max/speed/offset/seed in order (extras are dropped and never
// evaluated, with no diagnostic), named ones select by name, every field takes
// the upstream default, min/max clamp into [0, 1], fields may nest osc(), and
// the type resolves as upstream resolveAutomationEnum does (see osc_type_of).
PlanValue compile_oscillator(const Call& call, Scope& scope, int depth,
                             const std::vector<std::string>& resolving = {}) {
  if (depth > kMaxAutomationDepth) {
    value_error("Automation nesting exceeds the maximum depth of " + std::to_string(kMaxAutomationDepth), call.loc);
  }
  std::array<const Value*, kOscParamOrder.size()> fields{};
  // Positional arguments fill the first unclaimed parameter slots left to
  // right; named arguments claim their own slots and win over a positional
  // that would fill the same slot.
  std::vector<const Value*> positional;
  for (const auto& argument : call.arguments) {
    if (argument.name.has_value()) {
      const auto found = std::find(kOscParamOrder.begin(), kOscParamOrder.end(), *argument.name);
      if (found == kOscParamOrder.end()) {
        value_error("osc() unknown parameter '" + *argument.name + "'; valid: type, min, max, speed, offset, seed",
                    call.loc);
      }
      fields[static_cast<std::size_t>(found - kOscParamOrder.begin())] = &argument.value;
    } else {
      positional.push_back(&argument.value);
    }
  }
  std::size_t positional_cursor = 0;
  for (std::size_t slot = 0; slot < fields.size() && positional_cursor < positional.size(); ++slot) {
    if (fields[slot] == nullptr) fields[slot] = positional[positional_cursor++];
  }

  int osc_type = 0;
  if (fields[0] != nullptr) {
    bool type_from_string = false;
    const PlanValue raw = evaluate(*fields[0], scope, depth + 1, resolving, &type_from_string);
    if (raw.kind == PlanValue::Kind::string && type_from_string) {
      const std::string base_message = "String literal not allowed for osc() type";
      const std::string label = raw.string.empty() ? "[String]" : raw.string;
      const std::string message = base_message.find(label) == std::string::npos
                                      ? base_message + ": '" + label + "'"
                                      : base_message;
      const SourceLocation& error_loc =
          fields[0]->kind == Value::Kind::string ? call.loc : fields[0]->loc;
      throw DslError(message, error_loc, "S001");
    }
    if (const auto resolved = osc_type_of(raw, scope); resolved.has_value()) {
      osc_type = *resolved;
    } else {
      const std::string base_message = "osc() type must resolve to a supported enum value";
      const std::string label = osc_type_label(raw, *fields[0]);
      const std::string message = !label.empty() && base_message.find(label) == std::string::npos
                                      ? base_message + ": '" + label + "'"
                                      : base_message;
      scope.diagnostics.push_back(Diagnostic{"S002", "warning", message});
      osc_type = 0;
    }
  }

  const auto number_field = [&](std::size_t index, std::string_view name, double fallback, bool clamp) {
    if (fields[index] == nullptr) return PlanValue::number_value(fallback);
    const PlanValue value = evaluate(*fields[index], scope, depth + 1, resolving);
    if (value.kind == PlanValue::Kind::null_value) return PlanValue::number_value(fallback);
    if (value.kind == PlanValue::Kind::oscillator) return value;
    if (value.kind == PlanValue::Kind::boolean) return PlanValue::number_value(value.boolean ? 1.0 : 0.0);
    if (value.kind != PlanValue::Kind::number || !std::isfinite(value.number)) {
      value_error("osc() " + std::string(name) + " must be a number or a nested osc()", call.loc);
    }
    return PlanValue::number_value(clamp ? std::max(0.0, std::min(1.0, value.number)) : value.number);
  };
  PlanValue min = number_field(1, "min", 0.0, true);
  PlanValue max = number_field(2, "max", 1.0, true);
  PlanValue speed = number_field(3, "speed", 1.0, false);
  PlanValue offset = number_field(4, "offset", 0.0, false);
  PlanValue seed = number_field(5, "seed", 1.0, false);
  return PlanValue::oscillator_value(osc_type, std::move(min), std::move(max), std::move(speed),
                                     std::move(offset), std::move(seed));
}

PlanValue compile_inline_chain(const Chain& chain, Scope& scope) {
  ExecutionChain compiled = compile_chain(chain, scope, true);
  const std::string surface = "inline:" + std::to_string(scope.inline_count++);
  scope.pending->push_back(graph::InlineChain{surface, std::move(compiled)});
  return PlanValue::surface_value(SurfaceReference::named(surface, 0, chain.loc));
}

// Collects the unbound identifiers of one node, declared before `evaluate` so
// both walkers see each other.
void collect_unbound_refs(const Value& node, Scope& scope,
                          const std::vector<std::string>& resolving,
                          bool throw_on_cycle, std::vector<UnboundRef>& out);
std::vector<UnboundRef> collect_unbound_refs(const Call& call, Scope& scope,
                                             const std::vector<std::string>& resolving,
                                             bool throw_on_cycle);

PlanValue evaluate(const Value& value, Scope& scope, int osc_depth,
                   const std::vector<std::string>& resolving, bool* from_string) {
  switch (value.kind) {
    case Value::Kind::number: return PlanValue::number_value(value.number());
    case Value::Kind::string:
      // The authority's meta marks values that came from a string literal so
      // osc() can refuse a quoted string type.
      if (from_string != nullptr) *from_string = true;
      return PlanValue::string_value(value.string_value());
    case Value::Kind::boolean: return PlanValue::boolean_value(value.boolean());
    case Value::Kind::color: {
      std::vector<PlanValue> components;
      for (const double component : value.color_value().components) components.push_back(PlanValue::number_value(component));
      return PlanValue::array_value(std::move(components));
    }
    case Value::Kind::surface: {
      const auto& surface = value.surface_value();
      return PlanValue::surface_value(SurfaceReference::named(surface.name, surface.index, surface.loc));
    }
    case Value::Kind::array: {
      std::vector<PlanValue> values;
      values.reserve(value.array_value().values.size());
      // The authority maps array items without the meta, so a string inside an
      // array never marks the array as string-sourced.
      for (const auto& item : value.array_value().values) values.push_back(evaluate(item, scope, osc_depth, resolving));
      return PlanValue::array_value(std::move(values));
    }
    case Value::Kind::call: {
      if (value.call().name == "osc" && !is_oscillator_call(value.call())) {
        return PlanValue::osc_effect_call();
      }
      if (unsupported_input_name(value.call().name)) return ignore_input(value.call());
      if (value.call().name == "osc") return compile_oscillator(value.call(), scope, osc_depth, resolving);
      value_error("Unsupported DSL value Call \"" + value.call().name + "\"", value.loc);
    }
    case Value::Kind::identifier: {
      const auto& identifier = value.identifier_value();
      const auto found = scope.bindings.find(identifier.name);
      if (found == scope.bindings.end()) {
        if (std::find(scope.pending_names.begin(), scope.pending_names.end(), identifier.name) != scope.pending_names.end()) {
          value_error("Variable used before assignment: '" + identifier.name + "'", value.loc);
        }
        return PlanValue::string_value(identifier.name);
      }
      if (std::holds_alternative<Partial>(found->second)) value_error("Effect partial \"" + identifier.name + "\" cannot be used as a value", value.loc);
      // An effect alias used as a value stays the effect's bare name.
      if (const auto* alias = std::get_if<Alias>(&found->second)) return PlanValue::string_value(alias->name);
      auto& binding = std::get<LazyValue>(found->second);
      if (binding.value.has_value()) {
        if (from_string != nullptr && binding.from_string) *from_string = true;
        return *binding.value;
      }
      if (std::find(resolving.begin(), resolving.end(), identifier.name) != resolving.end()) {
        std::string message = "Automation cycle detected: ";
        for (const auto& name : resolving) message += name + " -> ";
        value_error(message + identifier.name, value.loc);
      }
      auto next = resolving;
      next.push_back(identifier.name);
      bool binding_from_string = false;
      if (const auto* call = std::get_if<Call>(&binding.expression)) {
        if (call->name == "osc" && !is_oscillator_call(*call)) {
          binding.value = PlanValue::osc_effect_call();
        } else {
          binding.value = call->name == "osc" ? compile_oscillator(*call, scope, osc_depth, next) : ignore_input(*call);
        }
      } else {
        binding.value = evaluate(std::get<Value>(binding.expression), scope, osc_depth, next, &binding_from_string);
      }
      binding.from_string = binding_from_string;
      if (from_string != nullptr && binding.from_string) *from_string = true;
      return *binding.value;
    }
    case Value::Kind::vector: {
      // Components keep their evaluated form; the parameter contract reports a
      // non-number component (S002, replaced by 0) as upstream's vector
      // branches do.
      std::vector<PlanValue> values;
      for (const auto& item : value.vector().values) values.push_back(evaluate(item, scope, 0, resolving));
      return PlanValue::array_value(std::move(values));
    }
    case Value::Kind::unary: {
      const PlanValue operand = evaluate(*value.unary().argument, scope, 0, resolving);
      if (operand.kind != PlanValue::Kind::number) value_error("Unary arithmetic requires a number", value.loc);
      return PlanValue::number_value(value.unary().operator_token == '-' ? -operand.number : operand.number);
    }
    case Value::Kind::binary: {
      const PlanValue left = evaluate(*value.binary().left, scope, 0, resolving);
      const PlanValue right = evaluate(*value.binary().right, scope, 0, resolving);
      if (left.kind != PlanValue::Kind::number || right.kind != PlanValue::Kind::number) value_error("Arithmetic requires numeric values", value.loc);
      switch (value.binary().operator_token) {
        case '+': return PlanValue::number_value(left.number + right.number);
        case '-': return PlanValue::number_value(left.number - right.number);
        case '*': return PlanValue::number_value(left.number * right.number);
        default: return PlanValue::number_value(left.number / right.number);
      }
    }
    case Value::Kind::chain: {
      if (scope.pending != nullptr) return compile_inline_chain(value.chain(), scope);
      value_error("Unsupported DSL value Chain", value.loc);
    }
  }
  value_error("Unsupported DSL value", value.loc);
}

// Tracks the unbound identifiers that survive declaration-time substitution,
// mirroring upstream validator.js substitute(clone(v.expr), [v.name]) so
// partial and call lets refuse direct and indirect cycles at declaration time.
// Plain arrays carry no refs, as the authority's array check returns early.
void collect_unbound_refs(const Value& node, Scope& scope,
                          const std::vector<std::string>& resolving,
                          bool throw_on_cycle, std::vector<UnboundRef>& out) {
  switch (node.kind) {
    case Value::Kind::identifier: {
      const std::string& name = node.identifier_value().name;
      const auto found = std::find(resolving.begin(), resolving.end(), name);
      if (found != resolving.end()) {
        if (throw_on_cycle) {
          std::string message = "Automation cycle detected: ";
          for (auto it = found; it != resolving.end(); ++it) message += *it + " -> ";
          throw DslError(message + name, node.loc, "S001");
        }
        return;
      }
      const auto bound = scope.bindings.find(name);
      if (bound != scope.bindings.end()) {
        std::vector<std::string> next = resolving;
        next.push_back(name);
        const std::vector<UnboundRef>* refs = nullptr;
        if (const auto* partial = std::get_if<Partial>(&bound->second)) refs = &partial->unbound_refs;
        else if (const auto* lazy = std::get_if<LazyValue>(&bound->second)) refs = &lazy->unbound_refs;
        // Alias bindings carry no refs, as the authority's `?? []` says.
        if (refs != nullptr) {
          for (const auto& ref : *refs) {
            collect_unbound_refs(Value::identifier(ref.name, {}, ref.loc), scope, next, throw_on_cycle, out);
          }
        }
        return;
      }
      add_unique_ref(out, UnboundRef{name, node.loc});
      return;
    }
    case Value::Kind::call:
      {
        std::vector<UnboundRef> refs = collect_unbound_refs(node.call(), scope, resolving, throw_on_cycle);
        for (auto& ref : refs) add_unique_ref(out, std::move(ref));
        return;
      }
    case Value::Kind::chain:
      for (const auto& element : node.chain().calls) {
        if (const auto* call = std::get_if<Call>(&element)) {
          for (const auto& argument : call->arguments) {
            collect_unbound_refs(argument.value, scope, resolving, throw_on_cycle, out);
          }
        }
      }
      return;
    case Value::Kind::vector:
      for (const auto& item : node.vector().values) collect_unbound_refs(item, scope, resolving, throw_on_cycle, out);
      return;
    case Value::Kind::unary:
      collect_unbound_refs(*node.unary().argument, scope, resolving, throw_on_cycle, out);
      return;
    case Value::Kind::binary:
      collect_unbound_refs(*node.binary().left, scope, resolving, throw_on_cycle, out);
      collect_unbound_refs(*node.binary().right, scope, resolving, throw_on_cycle, out);
      return;
    default:
      return;
  }
}

std::vector<UnboundRef> collect_unbound_refs(const Value& node, Scope& scope,
                                             const std::vector<std::string>& resolving,
                                             bool throw_on_cycle) {
  std::vector<UnboundRef> out;
  collect_unbound_refs(node, scope, resolving, throw_on_cycle, out);
  return out;
}

std::vector<UnboundRef> collect_unbound_refs(const Call& call, Scope& scope,
                                             const std::vector<std::string>& resolving,
                                             bool throw_on_cycle) {
  std::vector<UnboundRef> out;
  // Positional arguments first, then named ones in their first-occurrence
  // order, with a duplicate keyword collapsed to its last occurrence.
  const SlotArgs slots = call_args_by_slot(call);
  for (const auto* argument : slots.positional) {
    collect_unbound_refs(argument->value, scope, resolving, throw_on_cycle, out);
  }
  for (const auto& [name, argument] : slots.named) {
    static_cast<void>(name);
    collect_unbound_refs(argument->value, scope, resolving, throw_on_cycle, out);
  }
  return out;
}

std::vector<UnboundRef> resolve_ref_group(const std::vector<UnboundRef>& group, Scope& scope,
                                          const std::vector<std::string>& resolving,
                                          bool throw_on_cycle) {
  std::vector<UnboundRef> out;
  for (const auto& ref : group) {
    collect_unbound_refs(Value::identifier(ref.name, {}, ref.loc), scope, resolving, throw_on_cycle, out);
  }
  return out;
}

std::vector<UnboundRef> flatten_partial_refs(const Partial& partial) {
  std::vector<UnboundRef> refs;
  for (const auto& group : partial.partial_positional) {
    for (const auto& ref : group) add_unique_ref(refs, ref);
  }
  for (const auto& [name, group] : partial.partial_named) {
    static_cast<void>(name);
    for (const auto& ref : group) add_unique_ref(refs, ref);
  }
  return refs;
}

// Inspect aliases without evaluating an argument that might compile an inline chain.
const Value& bound_expression(const Value& value, const Scope& scope) {
  const Value* current = &value;
  std::set<std::string_view> seen;
  while (current->kind == Value::Kind::identifier) {
    const auto& name = current->identifier_value().name;
    if (!seen.insert(name).second) break;
    const auto found = scope.bindings.find(name);
    if (found == scope.bindings.end()) break;
    const auto* binding = std::get_if<LazyValue>(&found->second);
    if (!binding) break;
    const auto* expr = std::get_if<Value>(&binding->expression);
    if (!expr) break;
    current = expr;
  }
  return *current;
}

void capture_call_colors(Call& call, const Scope& scope);

void capture_hex_colors(Value& value, const Scope& scope) {
  if (value.kind == Value::Kind::chain) {
    for (auto& element : std::get<ChainValue>(value.data).chain->calls) {
      if (auto* call = std::get_if<Call>(&element)) capture_call_colors(*call, scope);
    }
  } else if (value.kind == Value::Kind::call) {
    capture_call_colors(*std::get<CallValue>(value.data).call, scope);
  } else if (value.kind == Value::Kind::identifier) {
    const auto& resolved = bound_expression(value, scope);
    if (resolved.kind == Value::Kind::color) value = resolved;
  }
}

void capture_call_colors(Call& call, const Scope& scope) {
  for (auto& argument : call.arguments) capture_hex_colors(argument.value, scope);
}

std::string canonical_name(const effects::EffectDefinition& definition, const std::string& name) {
  for (const auto& [alias, canonical] : definition.parameter_aliases) {
    if (alias == name) return canonical;
  }
  return name;
}

// Converts the authority's oscEffectCall marker for one resolved argument, as
// resolveArgs does: a string parameter refuses it with S001, a bool, numeric,
// vector, color or palette parameter warns with S002 and takes the default,
// and a member or enum parameter silently takes the default.
PlanValue resolve_osc_effect_call(const effects::ParameterDefinition* parameter, const std::string& name,
                                  const Call& call, const CallArgument& argument, Scope& scope) {
  if (parameter == nullptr) return PlanValue::osc_effect_call();
  if (parameter->type == "string") {
    const SourceLocation loc = argument.value.loc.line != 0 ? argument.value.loc
                               : argument.loc.line != 0     ? argument.loc
                                                            : call.loc;
    throw DslError("String parameter '" + name + "' requires a quoted string literal, got Call", loc, "S001");
  }
  const bool boolean_parameter = parameter->type == "bool" || parameter->type == "boolean";
  const bool member_parameter = parameter->type == "member" || parameter->type == "enum";
  static_cast<void>(member_parameter);  // A member or enum takes the default without a diagnostic.
  static constexpr std::array<std::string_view, 8> kNumericTypes{
      "float", "int", "palette", "color", "vec4", "vec3", "vec2", "mat3"};
  const bool numeric_parameter = std::find(kNumericTypes.begin(), kNumericTypes.end(), parameter->type) !=
                                 kNumericTypes.end();
  if (boolean_parameter || numeric_parameter) {
    scope.diagnostics.push_back(Diagnostic{
        "S002", "warning", "Argument out of range for '" + name + "' in " + call.name + "()"});
  }
  if (!parameter->default_value.has_value()) {
    return boolean_parameter ? PlanValue::boolean_value(false) : PlanValue::osc_effect_call();
  }
  const effects::Value& fallback = *parameter->default_value;
  if (boolean_parameter) return PlanValue::boolean_value(fallback.kind == effects::ValueKind::boolean && fallback.boolean);
  if (fallback.kind == effects::ValueKind::number) return PlanValue::number_value(fallback.number);
  if (fallback.kind == effects::ValueKind::boolean) return PlanValue::boolean_value(fallback.boolean);
  if (fallback.kind == effects::ValueKind::string) return PlanValue::string_value(fallback.string);
  if (fallback.kind == effects::ValueKind::array) {
    std::vector<PlanValue> values;
    for (const auto& item : fallback.array) values.push_back(PlanValue::number_value(item.number));
    return PlanValue::array_value(std::move(values));
  }
  return PlanValue::osc_effect_call();
}

// Parameter types whose value is a fixed-width vector. The authority's
// validator takes its own branch for each: a constructor of the matching width
// supplies the components, a non-finite component reports S002 and falls back
// to the declared default, and any other form reports S002 and takes the
// default.
std::size_t vector_width(std::string_view type) {
  if (type == "vec2") return 2;
  if (type == "vec3") return 3;
  if (type == "vec4") return 4;
  return 0;
}

std::string js_value_text(double value) {
  if (std::isnan(value)) return "NaN";
  if (std::isinf(value)) return value < 0 ? "-Infinity" : "Infinity";
  return js_number_text(value);
}

PlanValue parameter_default(const effects::ParameterDefinition* parameter) {
  if (parameter == nullptr || !parameter->default_value.has_value()) return PlanValue::null();
  const effects::Value& value = *parameter->default_value;
  switch (value.kind) {
    case effects::ValueKind::number: return PlanValue::number_value(value.number);
    case effects::ValueKind::boolean: return PlanValue::boolean_value(value.boolean);
    case effects::ValueKind::string: return PlanValue::string_value(value.string);
    case effects::ValueKind::array: {
      std::vector<PlanValue> items;
      for (const auto& item : value.array) items.push_back(PlanValue::number_value(item.number));
      return PlanValue::array_value(std::move(items));
    }
    default: return PlanValue::null();
  }
}

// Upstream's vectorFallback: the declared default array when the parameter has
// one, else zeros with a one in the fourth component of a vec4.
PlanValue vector_fallback(const effects::ParameterDefinition* parameter, std::size_t width) {
  if (parameter != nullptr && parameter->default_value.has_value() &&
      parameter->default_value->kind == effects::ValueKind::array) {
    std::vector<PlanValue> values;
    for (const auto& item : parameter->default_value->array) values.push_back(PlanValue::number_value(item.number));
    return PlanValue::array_value(std::move(values));
  }
  std::vector<PlanValue> values;
  for (std::size_t index = 0; index < width; ++index) {
    values.push_back(PlanValue::number_value(width == 4 && index == 3 ? 1.0 : 0.0));
  }
  return PlanValue::array_value(std::move(values));
}

void range_warning(Scope& scope, const std::string& name, const Call& call) {
  scope.diagnostics.push_back(Diagnostic{
      "S002", "warning", "Argument out of range for '" + name + "' in " + call.name + "()"});
}

void finite_warning(Scope& scope, const std::string& name, const Call& call, double value) {
  scope.diagnostics.push_back(Diagnostic{
      "S002", "warning",
      "Argument out of range for '" + name + "' in " + call.name + "() (got " + js_value_text(value) +
          ", requires a finite number)"});
}

void array_element_warning(Scope& scope, const std::string& name, const Call& call) {
  scope.diagnostics.push_back(Diagnostic{
      "S002", "warning", "Array element must be a number for '" + name + "' in " + call.name + "()"});
}

struct ComponentCheck {
  PlanValue value;
  bool non_finite = false;
};

// Upstream's vector branches collect finite components and replace a non-number
// component with 0 (S002). When any component is non-finite the validator
// reports S002 and substitutes the declared default for the whole vector.
ComponentCheck check_components(const std::vector<PlanValue>& components, std::size_t width,
                                Scope& scope, const Call& call, const std::string& name,
                                bool array_element) {
  std::vector<PlanValue> values;
  bool non_finite = false;
  for (const auto& component : components) {
    if (component.kind == PlanValue::Kind::number) {
      if (!std::isfinite(component.number)) {
        finite_warning(scope, name, call, component.number);
        non_finite = true;
      } else {
        values.push_back(component);
      }
    } else {
      if (array_element) array_element_warning(scope, name, call);
      else range_warning(scope, name, call);
      values.push_back(PlanValue::number_value(0));
    }
  }
  if (non_finite) return {vector_fallback(nullptr, width), true};
  return {PlanValue::array_value(std::move(values)), false};
}

// The array-literal branch reads raw AST items, as upstream does: a numeric
// literal is a number, anything else is a non-number element.
ComponentCheck check_ast_components(const Value& node, std::size_t width, Scope& scope,
                                    const Call& call, const std::string& name) {
  std::vector<PlanValue> values;
  bool non_finite = false;
  for (const auto& component : node.array_value().values) {
    if (component.kind == Value::Kind::number) {
      const double number = component.number();
      if (!std::isfinite(number)) {
        finite_warning(scope, name, call, number);
        non_finite = true;
      } else {
        values.push_back(PlanValue::number_value(number));
      }
    } else {
      array_element_warning(scope, name, call);
      values.push_back(PlanValue::number_value(0));
    }
  }
  if (non_finite) return {vector_fallback(nullptr, width), true};
  return {PlanValue::array_value(std::move(values)), false};
}

const std::set<std::string>& condition_state_names();

// Evaluates a vector constructor's components without the generic vector check,
// which upstream replaces with its per-type parameter branch.
PlanValue vector_parameter_value(const effects::ParameterDefinition& parameter, const Value& node,
                                 Scope& scope, const Call& call, const std::string& name) {
  const std::size_t declared = vector_width(parameter.type);
  const std::size_t width = declared != 0 ? declared : node.vector().width;
  std::vector<PlanValue> components;
  for (const auto& item : node.vector().values) components.push_back(evaluate(item, scope));
  const bool matches = parameter.type == "color"
      ? (node.vector().width == 3 || node.vector().width == 4) && components.size() == node.vector().width
      : node.vector().width == width && components.size() == width;
  if (!matches) {
    range_warning(scope, name, call);
    return parameter.type == "color" ? parameter_default(&parameter) : vector_fallback(&parameter, width);
  }
  const ComponentCheck checked = check_components(components, width, scope, call, name, false);
  if (checked.non_finite) {
    return parameter.type == "color" ? parameter_default(&parameter) : vector_fallback(&parameter, width);
  }
  return checked.value;
}

// Mirrors the validator's per-parameter branches for vector, color and numeric
// parameters: a division by zero result reports S002 and the parameter takes its
// default instead of leaking Infinity or NaN into a step.
PlanValue parameter_contract(const effects::ParameterDefinition* parameter, const Value& node,
                             PlanValue resolved, Scope& scope, const Call& call,
                             const std::string& name,
                             const effects::EffectDefinition* definition,
                             const std::map<std::string, PlanValue>& resolved_by_name) {
  if (parameter == nullptr) return resolved;
  const std::string& type = parameter->type;
  // An array literal takes its own branch before the per-type branches: an
  // element that is not a number becomes 0 with S002, and a non-finite element
  // replaces the whole value with the declared default.
  if (node.kind == Value::Kind::array && type != "surface") {
    const ComponentCheck checked = check_ast_components(node, node.array_value().values.size(), scope,
                                                        call, name);
    return checked.non_finite ? parameter_default(parameter) : checked.value;
  }
  if (type == "float" || type == "int") {
    // A vector constructor, array or hex color is not a number: the reference
    // numeric branch reports S002 and keeps the declared default.
    if (resolved.kind == PlanValue::Kind::array) {
      range_warning(scope, name, call);
      return parameter_default(parameter);
    }
    if (resolved.kind == PlanValue::Kind::number && !std::isfinite(resolved.number)) {
      finite_warning(scope, name, call, resolved.number);
      // A defaultFrom parameter takes the referenced argument's own resolved
      // value first, then the declared default.
      if (parameter->default_from.has_value()) {
        const std::string referenced = definition == nullptr
            ? *parameter->default_from
            : canonical_name(*definition, *parameter->default_from);
        const auto found = resolved_by_name.find(referenced);
        if (found != resolved_by_name.end()) return found->second;
      }
      return parameter_default(parameter);
    }
    return resolved;
  }
  const std::size_t width = vector_width(type);
  if (width == 0 && type != "color") return resolved;

  if (node.kind == Value::Kind::string) {
    throw DslError("String literal not allowed for " + type + " parameter '" + name + "'",
                   node.loc, "S001");
  }
  if (node.kind == Value::Kind::vector) return vector_parameter_value(*parameter, node, scope, call, name);

  // An array literal supplies components directly (upstream's ArrayLiteral
  // branch) and keeps its length; the runtime decides what is valid.
  if (resolved.kind == PlanValue::Kind::array && node.kind != Value::Kind::color) {
    const ComponentCheck checked = check_components(resolved.array, resolved.array.size(), scope,
                                                    call, name, true);
    if (checked.non_finite) {
      return type == "color" ? parameter_default(parameter) : vector_fallback(parameter, width);
    }
    return checked.value;
  }
  if (resolved.kind == PlanValue::Kind::array) {
    // A hex color node always carries an alpha component upstream: vec3 takes
    // the first three, vec4 keeps all four, and vec2 takes the S002 default.
    if (node.kind == Value::Kind::color && type.starts_with("vec")) {
      if (type == "vec2") {
        range_warning(scope, name, call);
        return vector_fallback(parameter, width);
      }
      std::vector<PlanValue> components = resolved.array;
      if (components.size() == 3) components.push_back(PlanValue::number_value(1));
      if (type == "vec3") components.resize(3);
      return PlanValue::array_value(std::move(components));
    }
    return resolved;
  }
  if (node.kind == Value::Kind::identifier && resolved.kind == PlanValue::Kind::string) {
    // A bound name was substituted by its value; upstream reads the value's
    // own node type, so a let-bound string is a String node (S001).
    if (scope.bindings.contains(node.identifier_value().name)) {
      throw DslError("String literal not allowed for " + type + " parameter '" + name + "'",
                     node.loc, "S001");
    }
    if (type == "vec2") {
      if (!condition_state_names().contains(resolved.string)) {
        throw DslError("Variable used before assignment: '" + resolved.string + "'", node.loc,
                       "S003");
      }
      // A state name is an Ident the vec2 branch does not accept as a vector.
      range_warning(scope, name, call);
      return vector_fallback(parameter, width);
    }
    return type == "color" ? parameter_default(parameter) : vector_fallback(parameter, width);
  }
  if (type == "color") {
    range_warning(scope, name, call);
    return parameter_default(parameter);
  }
  range_warning(scope, name, call);
  return vector_fallback(parameter, width);
}

std::vector<ResolvedArgument> resolve_arguments(const Call& call, Scope& scope,
                                                const effects::EffectDefinition* definition) {
  std::vector<ResolvedArgument> result;
  std::map<std::string, PlanValue> resolved_by_name;
  std::size_t positional = 0;
  struct DiagnosticGroup {
    std::ptrdiff_t index = 0;
    std::vector<Diagnostic> entries;
  };
  std::vector<DiagnosticGroup> diagnostic_groups;
  for (const auto& argument : call.arguments) {
    const std::size_t diagnostic_start = scope.diagnostics.size();
    std::optional<std::string> written;
    if (argument.name.has_value()) {
      written = argument.name;
    } else if (definition != nullptr) {
      if (positional < definition->parameters.size()) written = definition->parameters[positional].name;
      ++positional;
    }
    std::optional<std::string> name;
    if (definition != nullptr && written.has_value()) name = canonical_name(*definition, *written);
    else name = written;
    if (definition) {
      const auto& expr = bound_expression(argument.value, scope);
      if (expr.kind == Value::Kind::chain && std::any_of(expr.chain().calls.begin(), expr.chain().calls.end(),
          [](const auto& element) {
            const auto* call = std::get_if<Call>(&element);
            return !call || call->name == "read" || call->name == "read3d";
          })) {
        throw DslError("Chain for argument '" + (name.has_value() ? *name : std::string()) + "' in " + call.name +
                       "() may contain only effect calls", expr.chain().loc, "S001");
      }
    }
    // The authority structurally clones a let-bound value here (resolveArgValue),
    // which keeps a let-bound -0, NaN or infinity exact: the earlier JSON round
    // trip turned -0 into 0 and non-finite values into null, and a structural
    // clone of a Number returns the Number itself. The resolved argument therefore
    // equals the evaluated argument for every input.
    const effects::ParameterDefinition* parameter = nullptr;
    if (definition != nullptr && name.has_value()) {
      for (const auto& item : definition->parameters) {
        if (item.name == *name) {
          parameter = &item;
          break;
        }
      }
    }
    const std::string parameter_name = name.value_or(std::string());
    PlanValue resolved;
    const Value& effective = bound_expression(argument.value, scope);
    if (parameter != nullptr && vector_width(parameter->type) != 0 &&
        effective.kind == Value::Kind::vector) {
      resolved = vector_parameter_value(*parameter, effective, scope, call, parameter_name);
    } else {
      resolved = evaluate(argument.value, scope);
      resolved = parameter_contract(parameter, argument.value, std::move(resolved), scope, call,
                                    parameter_name, definition, resolved_by_name);
    }
    if (resolved.kind == PlanValue::Kind::osc_effect_call) {
      resolved = resolve_osc_effect_call(parameter, parameter_name, call, argument, scope);
    }
    if (name.has_value() && resolved.kind != PlanValue::Kind::null_value) {
      resolved_by_name[*name] = resolved;
    }
    result.push_back({argument.name, resolved, argument.loc,
                      resolved.kind == PlanValue::Kind::null_value});
    const std::ptrdiff_t parameter_index = definition == nullptr
        ? 0
        : (name.has_value()
              ? static_cast<std::ptrdiff_t>(std::distance(definition->parameters.begin(),
                  std::find_if(definition->parameters.begin(), definition->parameters.end(),
                               [&](const auto& item) { return item.name == *name; })))
              : -1);
    DiagnosticGroup group;
    group.index = parameter_index == static_cast<std::ptrdiff_t>(definition != nullptr ? definition->parameters.size() : 0)
                      ? (definition != nullptr ? -1 : 0)
                      : parameter_index;
    group.entries.assign(std::make_move_iterator(scope.diagnostics.begin() + static_cast<std::ptrdiff_t>(diagnostic_start)),
                         std::make_move_iterator(scope.diagnostics.end()));
    scope.diagnostics.resize(diagnostic_start);
    diagnostic_groups.push_back(std::move(group));
  }
  // libstdc++ 12 instantiates its deprecated get_temporary_buffer from inside
  // std::stable_sort's own headers, and clang 19 promotes that header-internal
  // warning to an error here. Sort (index, insertion-order) pairs with
  // std::sort instead; the insertion-order tiebreak preserves the exact
  // stable ordering this sort produced.
  std::vector<std::pair<std::ptrdiff_t, std::size_t>> group_order;
  group_order.reserve(diagnostic_groups.size());
  for (std::size_t position = 0; position < diagnostic_groups.size(); ++position)
    group_order.emplace_back(diagnostic_groups[position].index, position);
  std::sort(group_order.begin(), group_order.end());
  std::vector<DiagnosticGroup> ordered_groups;
  ordered_groups.reserve(group_order.size());
  for (const auto& ordered : group_order)
    ordered_groups.push_back(std::move(diagnostic_groups[ordered.second]));
  diagnostic_groups = std::move(ordered_groups);
  for (auto& group : diagnostic_groups) {
    scope.diagnostics.insert(scope.diagnostics.end(), std::make_move_iterator(group.entries.begin()),
                             std::make_move_iterator(group.entries.end()));
  }
  return result;
}

Partial merge_partial(const Partial& stored, const Call& call) {
  Partial result = stored;
  auto& merged = result.call;
  merged.loc = call.loc;
  if (call.name_space) merged.name_space = call.name_space;
  if (call.argument_mode == Call::ArgumentMode::none) return result;
  if (stored.call.argument_mode == Call::ArgumentMode::none) {
    merged.argument_mode = call.argument_mode;
    merged.arguments = call.arguments;
    return result;
  }
  std::vector<CallArgument> positional, named;
  const auto merge = [&](const CallArgument& arg) {
    if (!arg.name) { positional.push_back(arg); return; }
    const auto found = std::find_if(named.begin(), named.end(),
                                    [&](const auto& item) { return item.name == arg.name; });
    if (found == named.end()) named.push_back(arg);
    else *found = arg;
  };
  for (const auto& arg : stored.call.arguments) merge(arg);
  const auto earlier_positionals = positional.size();
  const bool earlier_keyword = std::any_of(named.begin(), named.end(), [](const auto& arg) {
    return arg.name != "_id" && arg.name != "_skip";
  });
  for (const auto& arg : call.arguments) merge(arg);
  // A call or a stored partial written with mixed forms keeps the mixed mode
  // after the merge; a merged call keeps both forms without the written flag.
  const bool written_mixed = stored.call.argument_mode == Call::ArgumentMode::mixed ||
                             call.argument_mode == Call::ArgumentMode::mixed;
  if (!positional.empty() && !written_mixed && earlier_keyword) {
    result.color_splat_limit = std::min(result.color_splat_limit, earlier_positionals);
  }
  merged.argument_mode = positional.empty() ? Call::ArgumentMode::named
                        : written_mixed ? Call::ArgumentMode::mixed
                        : Call::ArgumentMode::positional;
  merged.arguments = std::move(positional);
  merged.arguments.insert(merged.arguments.end(), named.begin(), named.end());
  return result;
}

void bind_effect_arguments(Call& call, const effects::EffectDefinition& definition,
                           const Scope& scope, std::size_t color_splat_limit, bool merged,
                           bool mixed) {
  const auto& params = definition.parameters;
  std::vector<CallArgument> positional, named;
  for (auto& arg : call.arguments) (arg.name ? named : positional).push_back(std::move(arg));
  if (mixed) {
    // Keywords claim their own slots; positionals fill the remaining unclaimed
    // slots left to right. Unknown keywords ride along after the bound slots.
    std::vector<CallArgument> extra_named;
    std::map<std::string, std::vector<CallArgument>> named_by_canonical;
    for (auto& arg : named) {
      const std::string canonical = canonical_name(definition, *arg.name);
      const bool known = std::any_of(params.begin(), params.end(),
                                     [&](const auto& parameter) { return parameter.name == canonical; });
      if (!known) extra_named.push_back(std::move(arg));
      else named_by_canonical[canonical].push_back(std::move(arg));
    }
    std::vector<CallArgument> bound;
    std::size_t pos_cursor = 0;
    const CallArgument* splat_arg = nullptr;
    std::array<double, 3> splat_values{};
    for (std::size_t i = 0; i < params.size(); ++i) {
      const auto& param_name = params[i].name;
      const bool from_keyword = named_by_canonical.contains(param_name);
      if (pos_cursor < positional.size() && param_name == "r" && params[i].type != "color" &&
          i + 2 < params.size() && params[i + 1].name == "g" && params[i + 2].name == "b") {
        const auto& color = bound_expression(positional[pos_cursor].value, scope);
        if (color.kind == Value::Kind::color && color.color_value().components.size() >= 3) {
          splat_arg = &positional[pos_cursor++];
          for (std::size_t c = 0; c < 3; ++c) splat_values[c] = color.color_value().components[c];
        }
      }
      if (from_keyword) {
        for (auto& arg : named_by_canonical[param_name]) bound.push_back(std::move(arg));
      } else if (splat_arg != nullptr && (param_name == "r" || param_name == "g" || param_name == "b")) {
        bound.push_back({param_name, Value::number(splat_values[param_name == "r" ? 0 : param_name == "g" ? 1 : 2], splat_arg->loc), splat_arg->loc});
      } else if (pos_cursor < positional.size()) {
        positional[pos_cursor].name = param_name;
        bound.push_back(std::move(positional[pos_cursor++]));
      }
    }
    if (pos_cursor < positional.size()) {
      std::cerr << "Too many positional arguments for " << call.name << "(): '" << call.name
                << "' takes " << params.size() << '\n';
    }
    for (auto& arg : extra_named) bound.push_back(std::move(arg));
    call.arguments = std::move(bound);
    return;
  }
  if (positional.size() > params.size()) {
    std::cerr << "Too many positional arguments for " << call.name << "(): '" << call.name
              << "' takes " << params.size() << '\n';
    positional.resize(params.size());
  }
  for (std::size_t r = 0; r < positional.size() && r < color_splat_limit && r + 2 < params.size(); ++r) {
    if (params[r].name != "r" || params[r].type == "color" || params[r+1].name != "g" || params[r+2].name != "b") continue;
    const auto& color = bound_expression(positional[r].value, scope);
    if (color.kind != Value::Kind::color) break;
    const auto& rgb = color.color_value().components;
    if (rgb.size() < 3) break;
    std::vector<CallArgument> channels;
    for (std::size_t c = 0; c < 3; ++c) {
      const auto& loc = positional[r].loc;
      channels.push_back({std::nullopt, Value::number(rgb[c], loc), loc});
    }
    auto out = positional.erase(positional.begin() + r, positional.begin() + std::min(r + 3, positional.size()));
    positional.insert(out, channels.begin(), channels.end());
    break;
  }
  call.arguments.clear();
  if (merged) {
    std::set<std::string> overridden;
    for (const auto& arg : named) overridden.insert(canonical_name(definition, *arg.name));
    for (std::size_t i = 0; i < positional.size(); ++i) {
      if (overridden.contains(params[i].name)) continue;
      positional[i].name = params[i].name;
      call.arguments.push_back(std::move(positional[i]));
    }
  } else call.arguments = std::move(positional);
  call.arguments.insert(call.arguments.end(), named.begin(), named.end());
}

bool valid_element_id(const std::string& value) {
  const auto letter = [](char c) { return ('A' <= c && c <= 'Z') || ('a' <= c && c <= 'z'); };
  return !value.empty() && letter(value.front()) && std::all_of(value.begin()+1, value.end(), [&](char c) {
    return letter(c) || ('0' <= c && c <= '9') || c == '_';
  });
}

// `read3d(vol, geo)` and `write3d(vol, geo)` take two positional references:
// identifiers such as vol0 and geo0, or surface references.
std::optional<std::array<std::string, 2>> volume_references(const Call::ArgumentMode mode,
                                                            const std::vector<const CallArgument*>& args) {
  if (mode != Call::ArgumentMode::positional || args.size() != 2) return std::nullopt;
  std::array<std::string, 2> names;
  for (std::size_t index = 0; index < 2; ++index) {
    const Value& value = args[index]->value;
    if (value.kind == Value::Kind::surface) names[index] = value.surface_value().name;
    else if (value.kind == Value::Kind::identifier && value.identifier_value().name.find('.') == std::string::npos) names[index] = value.identifier_value().name;
    else return std::nullopt;
  }
  return names;
}

std::optional<std::array<std::string, 2>> volume_references(const Call& call) {
  std::vector<const CallArgument*> args;
  for (const auto& argument : call.arguments) args.push_back(&argument);
  return volume_references(call.argument_mode, args);
}

std::optional<std::array<std::string, 2>> read3d_references(const Call& call) {
  if (call.argument_mode == Call::ArgumentMode::named) {
    const CallArgument* volume = nullptr;
    const CallArgument* geometry = nullptr;
    for (const auto& argument : call.arguments) {
      if (argument.name == "tex3d") volume = &argument;
      else if (argument.name == "geo") geometry = &argument;
    }
    if (volume == nullptr || geometry == nullptr) return std::nullopt;
    return volume_references(Call::ArgumentMode::positional, {volume, geometry});
  }
  return volume_references(call);
}

bool has_input_texture(const effects::EffectDefinition& definition) {
  for (const auto& pass : definition.passes) for (const auto& input : pass.inputs) if (input.second == "inputTex") return true;
  return false;
}

SurfaceReference surface_from_value(const PlanValue& value) {
  if (value.kind != PlanValue::Kind::surface || value.surface.kind != SurfaceReference::Kind::named) return {};
  return value.surface;
}

std::string availability_text(const graph::PassAdmission& admission) {
  std::string text = "Effect pass \"" + admission.identity.program_key + "\" unavailable";
  for (const auto& reason : admission.reasons) text += ": " + reason.code + " (" + reason.detail + ")";
  return text;
}

std::string joined(const std::vector<std::string>& values) {
  std::string result;
  for (std::size_t i = 0; i < values.size(); ++i) { if (i) result += ", "; result += values[i]; }
  return result;
}

// Compiles one chain, as the authority's compileChain. A statement chain that
// begins with a generator must end with write(oN) or write3d(); a chain
// argument needs no write(): its last image is the argument's surface.
ExecutionChain compile_chain(const Chain& source_chain, Scope& scope, bool inline_chain) {
  ExecutionChain chain;
  chain.loc = source_chain.loc;
  bool has_image = false;
  bool has_volume = false;
  bool starts_with_generator = false;
  std::optional<SourceLocation> open_loop;
  // A subchain block contributes its body calls in place.
  std::vector<const Call*> calls;
  for (const auto& element : source_chain.calls) {
    if (const auto* block = std::get_if<Subchain>(&element)) for (const auto& item : block->body) calls.push_back(&item);
    else calls.push_back(&std::get<Call>(element));
  }
  for (std::size_t index = 0; index < calls.size(); ++index) {
    Call call = *calls[index];
    auto color_splat_limit = std::numeric_limits<std::size_t>::max();
    const auto found_binding = scope.bindings.find(call.name);
    if (found_binding != scope.bindings.end()) {
      if (const auto* alias = std::get_if<Alias>(&found_binding->second)) {
        call.name = alias->name;
      } else if (const auto* partial = std::get_if<Partial>(&found_binding->second)) {
        auto result = merge_partial(*partial, call);
        color_splat_limit = result.color_splat_limit;
        call = std::move(result.call);
      } else {
        // Upstream resolveCall leaves a call alone when the name's symbol holds
        // a value: the call resolves as an ordinary effect call, and the value
        // is substituted only in value positions. A name no effect answers
        // still refuses the call.
        const std::vector<std::string> shadow_namespaces =
            call.name_space.has_value() ? std::vector<std::string>{*call.name_space} : scope.search;
        if (scope.registry->resolve(call.name, shadow_namespaces) == nullptr) {
          throw DslError("Binding \"" + call.name + "\" is not callable", call.loc);
        }
      }
    }
    const bool is_read = call.name == "read" || call.name == "read3d";
    std::optional<std::string> id;
    bool skip = false;
    const bool mixed_mode = call.argument_mode == Call::ArgumentMode::mixed;
    const bool merged = !mixed_mode && call.argument_mode == Call::ArgumentMode::positional &&
        std::any_of(call.arguments.begin(), call.arguments.end(), [](const auto& arg) { return arg.name.has_value(); });
    std::erase_if(call.arguments, [&](const auto& arg) {
      if (arg.name == "_id") {
        if (arg.value.kind == Value::Kind::string && valid_element_id(arg.value.string_value())) id = arg.value.string_value();
        else id.reset();
        return true;
      }
      if (arg.name == "_skip" && is_read) {
        skip = arg.value.kind == Value::Kind::boolean && arg.value.boolean();
        return true;
      }
      return arg.name == "_skip" && arg.value.kind == Value::Kind::boolean && !arg.value.boolean();
    });
    const std::vector<std::string> namespaces = call.name_space.has_value() ? std::vector<std::string>{*call.name_space} : scope.search;
    const auto* definition = scope.registry->resolve(call.name, namespaces);
    if (definition) bind_effect_arguments(call, *definition, scope, color_splat_limit, merged, mixed_mode);
    // Chain arguments compile while the arguments resolve; they belong to this call.
    std::vector<graph::InlineChain> inline_chains;
    auto* const outer_pending = scope.pending;
    scope.pending = &inline_chains;
    std::vector<ResolvedArgument> args;
    try {
      args = resolve_arguments(call, scope, definition);
    } catch (...) {
      scope.pending = outer_pending;
      throw;
    }
    scope.pending = outer_pending;

    if (call.name == "read") {
      if (index != 0 || args.size() != 1 || args.front().value.kind != PlanValue::Kind::surface) throw DslError("read(surface) must begin a chain", call.loc);
      SurfaceReference surface = surface_from_value(args.front().value);
      // A read in a chain argument carries its call location.
      if (inline_chain) surface.loc = call.loc;
      chain.steps.push_back(graph::ReadStep{std::move(surface), call.loc, id, skip});
      has_image = true;
      continue;
    }
    if (call.name == "write") {
      if (open_loop.has_value()) throw DslError("loopBegin must be closed by loopEnd before write", call.loc);
      if (!has_image || args.size() != 1 || args.front().value.kind != PlanValue::Kind::surface) throw DslError("write(surface) requires a current image", call.loc);
      chain.steps.push_back(graph::WriteStep{surface_from_value(args.front().value), call.loc, id});
      continue;
    }
    // Built-in volume I/O (upstream `_write3d` and `_read3d`).
    if (call.name == "write3d") {
      // Upstream's lexer reserves write3d, so it cannot start a chain.
      if (index == 0) throw DslError("Expected effect or IO function name", call.loc);
      if (open_loop.has_value()) throw DslError("loopBegin must be closed by loopEnd before write", call.loc);
      const auto references = volume_references(call);
      if (!references.has_value()) throw DslError("Expected surface reference", call.loc);
      chain.steps.push_back(graph::Write3DStep{(*references)[0], (*references)[1], call.loc, id});
      continue;
    }
    if (index == 0 && call.name == "read3d") {
      if (const auto references = read3d_references(call); references.has_value()) {
        chain.steps.push_back(graph::Read3DStep{(*references)[0], (*references)[1], call.loc, id, skip});
        has_volume = true;
        continue;
      }
    }

    if (definition == nullptr) throw DslError("Unknown effect \"" + call.name + "\" in search namespaces " + joined(namespaces), call.loc);

    if (definition->domain == "volume-generator") {
      if (index != 0 && !(definition->iterated && has_volume)) throw DslError("Generator " + definition->id + " must begin a chain", call.loc);
      if (index == 0) starts_with_generator = true;
      has_volume = true;
    } else if (definition->domain == "volume-filter") {
      if (!has_volume) throw DslError("volume filter " + definition->id + " requires a volume input", call.loc);
    } else if (definition->domain == "volume-renderer") {
      if (!has_volume) throw DslError("volume renderer " + definition->id + " requires a volume input", call.loc);
      has_image = true;
    } else if (definition->domain == "loop-begin") {
      if (!has_image) throw DslError(definition->id + " requires a current image", call.loc);
      if (open_loop.has_value()) throw DslError("nested loopBegin regions are not supported", call.loc);
      open_loop = call.loc;
    } else if (definition->domain == "loop-end") {
      if (!open_loop.has_value()) throw DslError("loopEnd has no matching loopBegin", call.loc);
      if (!has_image) throw DslError(definition->id + " requires a current image", call.loc);
      open_loop.reset();
    } else if (definition->kind == "generator") {
      if (index != 0) throw DslError("Generator " + definition->id + " must begin a chain", call.loc);
      starts_with_generator = true;
      has_image = true;
    } else if (!has_image) {
      if (has_input_texture(*definition)) throw DslError(definition->kind + " " + definition->id + " requires an input; begin with a generator or read(oN)", call.loc);
      has_image = true;
    }

    std::vector<effects::ParameterArgument> parameter_args;
    for (std::size_t argument_index = 0; argument_index < args.size(); ++argument_index) {
      const auto& argument = args[argument_index];
      const std::string supplied = argument.name.value_or(argument_index < definition->parameters.size() ? definition->parameters[argument_index].name : "argument " + std::to_string(argument_index + 1));
      const bool known = std::any_of(definition->parameters.begin(), definition->parameters.end(), [&](const auto& parameter) { return parameter.name == supplied; });
      if (argument.undefined_value && known) continue;
      parameter_args.push_back({supplied, argument.value});
    }
    effects::NormalizedArguments normalized;
    try { normalized = scope.registry->normalize(*definition, parameter_args, true, true); }
    catch (const std::exception& error) { throw DslError(error.what(), call.loc); }
    graph::EffectStep step;
    step.id = std::move(id);
    step.effect = {definition->id, definition->domain, definition->kind};
    ExecutionPlan& plan = *scope.plan;
    auto snapshot_it = std::find_if(plan.effects.begin(), plan.effects.end(), [&](const auto& snapshot) {
      return snapshot.definition.id == definition->id;
    });
    if (snapshot_it == plan.effects.end()) {
      graph::PlanEffectSnapshot snapshot;
      snapshot.definition = *definition;
      snapshot.admissions.reserve(definition->passes.size());
      for (std::size_t snapshot_pass = 0; snapshot_pass < definition->passes.size(); ++snapshot_pass)
        snapshot.admissions.push_back(scope.registry->admission(*definition, snapshot_pass));
      snapshot.snapshot_sha256 = graph::detail::snapshot_sha256(snapshot);
      plan.effects.push_back(std::move(snapshot));
      snapshot_it = std::prev(plan.effects.end());
    }
    step.snapshot_index = static_cast<std::size_t>(std::distance(plan.effects.begin(), snapshot_it));
    for (auto& binding : normalized.values) step.params.push_back(std::move(binding));
    for (std::size_t argument_index = 0; argument_index < args.size(); ++argument_index) {
      const auto& argument = args[argument_index];
      std::string supplied = argument.name.value_or(argument_index < definition->parameters.size() ? definition->parameters[argument_index].name : "argument " + std::to_string(argument_index + 1));
      if (argument.undefined_value) continue;
      // A deprecated alias records its canonical name, once, as upstream's
      // post-resolution `seen` set does (compiler.js explicitParams).
      for (const auto& alias : definition->parameter_aliases) if (alias.first == supplied) { supplied = alias.second; break; }
      if (std::find(step.explicit_params.begin(), step.explicit_params.end(), supplied) == step.explicit_params.end())
        step.explicit_params.push_back(std::move(supplied));
    }
    step.loc = call.loc;
    for (std::size_t pass_index = 0; pass_index < definition->passes.size(); ++pass_index) {
      auto admission = scope.registry->admission(*definition, pass_index);
      if (admission.status != graph::AvailabilityStatus::compatible && admission.status != graph::AvailabilityStatus::scatter && !scope.have_unavailable) {
        scope.have_unavailable = true;
        scope.first_unavailable = call.loc;
      }
      plan.availability.push_back(admission);
      step.passes.push_back(std::move(admission));
    }
    step.inline_chains = std::move(inline_chains);
    chain.steps.push_back(std::move(step));
  }
  if (open_loop.has_value()) throw DslError("loopBegin must be closed by loopEnd before the chain ends", *open_loop);
  const bool terminal_write = !chain.steps.empty() &&
      (std::holds_alternative<graph::WriteStep>(chain.steps.back()) || std::holds_alternative<graph::Write3DStep>(chain.steps.back()));
  if (!inline_chain && starts_with_generator && !terminal_write) throw DslError("Generator chain must end with write(oN)", chain.loc);
  return chain;
}

// Upstream `let x = noise` makes `x` an alias of the effect function, and
// `let y = x` copies a partial or an alias.
std::optional<InternalBinding> alias_binding(const Value& value, const Scope& scope) {
  if (value.kind != Value::Kind::identifier) return std::nullopt;
  const std::string& name = value.identifier_value().name;
  if (name.find('.') != std::string::npos) return std::nullopt;
  const auto found = scope.bindings.find(name);
  if (found != scope.bindings.end()) {
    if (std::holds_alternative<Partial>(found->second) || std::holds_alternative<Alias>(found->second)) return found->second;
    return std::nullopt;
  }
  if (scope.registry->resolve(name, scope.search) != nullptr) return InternalBinding{Alias{name}};
  return std::nullopt;
}

void declare_binding(const Binding& binding, Scope& scope) {
  if (const auto* call = std::get_if<Call>(&binding.value)) {
    if (call->name != "osc" && !unsupported_input_name(call->name)) {
      // Other partial arguments keep their existing use-site resolution, but
      // their unbound identifiers are tracked now, so declaration-time cycles
      // are refused as the authority refuses them.
      const std::vector<std::string> resolving{binding.name};
      const SlotArgs slots = call_args_by_slot(*call);
      std::vector<std::vector<UnboundRef>> own_positional;
      std::map<std::string, std::vector<UnboundRef>> own_named;
      for (const auto* argument : slots.positional) {
        own_positional.push_back(collect_unbound_refs(argument->value, scope, resolving, true));
      }
      for (const auto& [name, argument] : slots.named) {
        own_named[name] = collect_unbound_refs(argument->value, scope, resolving, true);
      }
      Partial partial;
      partial.call = *call;
      capture_call_colors(partial.call, scope);
      const auto previous = scope.bindings.find(partial.call.name);
      if (previous != scope.bindings.end()) {
        if (const auto* stored = std::get_if<Partial>(&previous->second)) {
          partial = merge_partial(*stored, partial.call);
          // The merged partial keeps the stored groups, then its own groups;
          // a same-name own entry replaces the stored one.
          partial.partial_positional = stored->partial_positional;
          for (auto& group : own_positional) partial.partial_positional.push_back(std::move(group));
          partial.partial_named = stored->partial_named;
          for (auto& [name, group] : own_named) partial.partial_named[name] = std::move(group);
        } else if (const auto* alias = std::get_if<Alias>(&previous->second)) {
          partial.call.name = alias->name;
          partial.partial_positional = std::move(own_positional);
          partial.partial_named = std::move(own_named);
        }
      } else {
        // A fresh partial keeps its own argument refs, so a later declaration
        // that walks them refuses an indirect cycle at declaration time.
        partial.partial_positional = std::move(own_positional);
        partial.partial_named = std::move(own_named);
      }
      partial.unbound_refs = flatten_partial_refs(partial);
      scope.bindings.insert_or_assign(binding.name, std::move(partial));
      return;
    }
  } else {
    const auto& value = std::get<Value>(binding.value);
    if (auto alias = alias_binding(value, scope); alias.has_value()) {
      if (auto* partial = std::get_if<Partial>(&*alias)) {
        // An alias of a partial resolves the partial's own argument refs under
        // the new name, so an indirect cycle is refused at declaration time.
        std::vector<std::string> resolving{binding.name, value.identifier_value().name};
        Partial resolved = std::move(*partial);
        for (auto& group : resolved.partial_positional) group = resolve_ref_group(group, scope, resolving, true);
        for (auto& [name, group] : resolved.partial_named) group = resolve_ref_group(group, scope, resolving, true);
        resolved.unbound_refs = flatten_partial_refs(resolved);
        scope.bindings.insert_or_assign(binding.name, std::move(resolved));
      } else {
        scope.bindings.insert_or_assign(binding.name, std::move(*alias));
      }
      return;
    }
    if (value.kind == Value::Kind::identifier) {
      const auto& name = value.identifier_value().name;
      if (name.find('.') == std::string::npos && scope.bindings.find(name) == scope.bindings.end() &&
          scope.registry->resolve(name, scope.search) == nullptr) {
        value_error("Variable used before assignment: '" + name + "'", value.loc);
      }
    }
  }
  LazyValue lazy{binding.value, std::nullopt, {}};
  if (auto* value = std::get_if<Value>(&lazy.expression)) {
    lazy.unbound_refs = collect_unbound_refs(*value, scope, {binding.name}, false);
    capture_hex_colors(*value, scope);
  } else {
    auto& call = std::get<Call>(lazy.expression);
    lazy.unbound_refs = collect_unbound_refs(call, scope, {binding.name}, false);
    capture_call_colors(call, scope);
  }
  scope.bindings.insert_or_assign(binding.name, std::move(lazy));
}

const std::set<std::string>& condition_state_names() {
  static const std::set<std::string> names{
      "time", "frame", "mouse", "resolution", "seed", "a", "u1", "u2", "u3", "u4",
      "s1", "s2", "b1", "b2", "a1", "a2", "deltaTime"};
  return names;
}

std::vector<std::string> split_path(const std::string& name) {
  std::vector<std::string> segments;
  std::size_t start = 0;
  while (true) {
    const std::size_t dot = name.find('.', start);
    segments.push_back(name.substr(start, dot == std::string::npos ? std::string::npos : dot - start));
    if (dot == std::string::npos) break;
    start = dot + 1;
  }
  return segments;
}

std::optional<effects::Value> resolve_condition_enum(const std::vector<std::string>& segments,
                                                     Scope& scope, const std::set<std::string>& seen) {
  if (segments.empty()) return std::nullopt;
  const std::string& head = segments.front();
  const auto found = scope.bindings.find(head);
  if (found != scope.bindings.end()) {
    if (const auto* alias = std::get_if<Alias>(&found->second)) {
      if (seen.contains(head)) return std::nullopt;
      std::vector<std::string> next = split_path(alias->name);
      next.insert(next.end(), segments.begin() + 1, segments.end());
      std::set<std::string> visited = seen;
      visited.insert(head);
      return resolve_condition_enum(next, scope, visited);
    }
    const auto* binding = std::get_if<LazyValue>(&found->second);
    if (binding == nullptr || seen.contains(head)) return std::nullopt;
    const auto* expr = std::get_if<Value>(&binding->expression);
    if (expr != nullptr && expr->kind == Value::Kind::identifier) {
      std::vector<std::string> next = split_path(expr->identifier_value().name);
      next.insert(next.end(), segments.begin() + 1, segments.end());
      std::set<std::string> visited = seen;
      visited.insert(head);
      return resolve_condition_enum(next, scope, visited);
    }
    return std::nullopt;
  }
  return resolve_enum_path(segments, scope);
}

void check_pending_reads(const Call& call, const Scope& scope);

void check_pending_reads(const Value& value, const Scope& scope) {
  if (scope.pending_names.empty()) return;
  if (value.kind == Value::Kind::identifier) {
    const auto& name = value.identifier_value().name;
    if (!scope.bindings.contains(name) &&
        std::find(scope.pending_names.begin(), scope.pending_names.end(), name) !=
            scope.pending_names.end()) {
      throw DslError("Variable used before assignment: '" + name + "'", value.loc, "S003");
    }
  }
  switch (value.kind) {
    case Value::Kind::call: check_pending_reads(value.call(), scope); break;
    case Value::Kind::chain:
      for (const auto& element : value.chain().calls) {
        if (const auto* call = std::get_if<Call>(&element)) check_pending_reads(*call, scope);
        else for (const auto& body_call : std::get<Subchain>(element).body) check_pending_reads(body_call, scope);
      }
      break;
    case Value::Kind::array:
      for (const auto& item : value.array_value().values) check_pending_reads(item, scope);
      break;
    case Value::Kind::vector:
      for (const auto& item : value.vector().values) check_pending_reads(item, scope);
      break;
    case Value::Kind::unary: check_pending_reads(*value.unary().argument, scope); break;
    case Value::Kind::binary:
      check_pending_reads(*value.binary().left, scope);
      check_pending_reads(*value.binary().right, scope);
      break;
    default: break;
  }
}

void check_pending_reads(const Call& call, const Scope& scope) {
  for (const auto& argument : call.arguments) check_pending_reads(argument.value, scope);
}

void check_condition(const Value& value, Scope& scope, std::set<std::string>& seen) {
  if (value.kind != Value::Kind::identifier) return;
  const std::string& name = value.identifier_value().name;
  if (name.find('.') != std::string::npos) {
    if (!resolve_condition_enum(split_path(name), scope, seen).has_value()) {
      throw DslError("Unknown enum path: '" + name + "'", value.loc, "S001");
    }
    return;
  }
  const auto found = scope.bindings.find(name);
  if (found != scope.bindings.end()) {
    if (seen.contains(name)) return;
    seen.insert(name);
    if (const auto* alias = std::get_if<Alias>(&found->second)) {
      check_condition(Value::identifier(alias->name, split_path(alias->name), value.loc), scope, seen);
    }
    if (const auto* binding = std::get_if<LazyValue>(&found->second)) {
      if (const auto* expr = std::get_if<Value>(&binding->expression)) check_condition(*expr, scope, seen);
    }
    return;
  }
  if (condition_state_names().contains(name)) return;
  throw DslError("Variable used before assignment: '" + name + "'", value.loc, "S003");
}

ExecutionChain compile_statement(const Statement& statement, Scope& scope);

std::vector<ExecutionChain> compile_block(const std::vector<BlockEntry>& body, Scope& scope) {
  std::map<std::string, std::optional<InternalBinding>> shadowed;
  std::vector<ExecutionChain> result;
  for (const auto& entry : body) {
    if (entry.kind == BlockEntry::Kind::binding) {
      if (!shadowed.contains(entry.binding.name)) {
        const auto found = scope.bindings.find(entry.binding.name);
        shadowed.emplace(entry.binding.name,
                         found != scope.bindings.end() ? std::optional<InternalBinding>(found->second)
                                                      : std::nullopt);
      }
      declare_binding(entry.binding, scope);
      continue;
    }
    result.push_back(compile_statement(entry.statement, scope));
  }
  for (const auto& [name, previous] : shadowed) {
    if (previous.has_value()) scope.bindings.insert_or_assign(name, *previous);
    else scope.bindings.erase(name);
  }
  return result;
}

ExecutionChain compile_statement(const Statement& statement, Scope& scope) {
  if (statement.kind == Statement::Kind::chain) return compile_chain(statement.chain, scope, false);
  ExecutionChain entry;
  entry.loc = statement.loc;
  if (statement.kind == Statement::Kind::if_statement) {
    entry.kind = ExecutionChain::Kind::branch;
    check_pending_reads(statement.condition, scope);
    {
      std::set<std::string> seen;
      check_condition(statement.condition, scope, seen);
    }
    entry.condition = statement.condition;
    entry.then_body = compile_block(statement.then_body, scope);
    for (const auto& clause : statement.elif_clauses) {
      check_pending_reads(clause.condition, scope);
      std::set<std::string> clause_seen;
      check_condition(clause.condition, scope, clause_seen);
      graph::ControlBranch compiled;
      compiled.loc = clause.loc;
      compiled.condition = clause.condition;
      compiled.body = compile_block(clause.body, scope);
      entry.elif_clauses.push_back(std::move(compiled));
    }
    entry.else_body = compile_block(statement.else_body, scope);
    return entry;
  }
  if (statement.kind == Statement::Kind::return_statement) {
    if (statement.return_value.has_value()) check_pending_reads(*statement.return_value, scope);
    entry.kind = ExecutionChain::Kind::return_statement;
    entry.return_value = statement.return_value;
    return entry;
  }
  entry.kind = statement.kind == Statement::Kind::break_statement ? ExecutionChain::Kind::break_statement
                                                                    : ExecutionChain::Kind::continue_statement;
  return entry;
}

}  // namespace

ExecutionPlan compile(std::string_view source, const effects::EffectRegistry& registry,
                      CompileOptions options, std::string_view source_name) {
  auto plan = compile(parse(source, source_name), registry, options);
  plan.provenance.source_sha256 = graph::detail::sha256(source);
  plan.provenance.source_name = std::string(source_name);
  plan.provenance.plan_payload_sha256 = graph::detail::plan_payload_sha256(plan);
  return plan;
}

ExecutionPlan compile(const Program& program, const effects::EffectRegistry& registry,
                      CompileOptions options) {
  if (program.search.empty()) throw DslError("Missing required search directive", program.loc);
  ExecutionPlan plan;
  Scope scope;
  scope.registry = &registry;
  scope.search = program.search;
  scope.plan = &plan;
  std::size_t next_binding = 0;
  const auto declare_through = [&](std::size_t chain_index) {
    while (next_binding < program.bindings.size() && program.bindings[next_binding].plan_index <= chain_index) {
      declare_binding(program.bindings[next_binding++], scope);
    }
  };

  plan.search = program.search;
  plan.require_executable = options.require_executable;
  const auto& provenance = registry.provenance();
  plan.provenance.kind = registry.manifest_backed() ? "manifest" : "custom";
  plan.provenance.schema = provenance.schema;
  plan.provenance.backend_schema = provenance.backend_schema;
  plan.provenance.corpus_revision = provenance.corpus_revision;
  plan.provenance.generated_payload_sha256 = provenance.generated_payload_sha256;
  plan.provenance.normalized_record_stream_sha256 = provenance.normalized_record_stream_sha256;
  plan.provenance.authority_lock = provenance.cpu_behavioral_lock;
  plan.provenance.cpu_revision = provenance.cpu_revision;
  plan.provenance.source_lock_sha256 = provenance.source_lock_sha256;
  plan.provenance.cpu_package_sha256 = provenance.cpu_package_sha256;
  plan.provenance.cpu_package_lock_sha256 = provenance.cpu_package_lock_sha256;
  plan.provenance.cpu_source_lock_sha256 = provenance.cpu_source_lock_sha256;
  plan.provenance.upstream_revision = provenance.upstream_revision;
  plan.provenance.upstream_package_sha256 = provenance.upstream_package_sha256;
  plan.provenance.upstream_package_lock_sha256 = provenance.upstream_package_lock_sha256;
  plan.provenance.upstream_tree = provenance.upstream_tree;
  plan.provenance.compatibility_sha256 = provenance.compatibility_sha256;
  plan.provenance.counts = {provenance.counts.definitions, provenance.counts.passes, provenance.counts.reference_program_keys,
                            provenance.counts.backend_programs, provenance.counts.compatible_programs, provenance.counts.incompatible_programs,
                            provenance.counts.missing_passes, provenance.counts.scatter_passes, provenance.counts.executable_definitions,
                            provenance.counts.incomplete_definitions};
  plan.provenance.source_name = program.loc.source_name;

  for (std::size_t chain_index = 0; chain_index < program.chains.size(); ++chain_index) {
    declare_through(chain_index);
    scope.pending_names.clear();
    for (std::size_t index = next_binding; index < program.bindings.size(); ++index) {
      scope.pending_names.push_back(program.bindings[index].name);
    }
    plan.chains.push_back(compile_statement(program.chains[chain_index], scope));
    scope.pending_names.clear();
  }
  declare_through(std::numeric_limits<std::size_t>::max());
  SurfaceReference last_written;
  const std::function<void(const std::vector<ExecutionChain>&)> visit = [&](const std::vector<ExecutionChain>& entries) {
    for (const auto& entry : entries) {
      if (entry.kind == ExecutionChain::Kind::branch) {
        visit(entry.then_body);
        for (const auto& clause : entry.elif_clauses) visit(clause.body);
        visit(entry.else_body);
      } else if (entry.kind == ExecutionChain::Kind::chain) {
        for (const auto& step : entry.steps) if (const auto* write = std::get_if<graph::WriteStep>(&step)) last_written = write->surface;
      }
    }
  };
  visit(plan.chains);
  plan.render_surface = program.render.has_value()
                           ? SurfaceReference::named(program.render->name, program.render->index, program.render->loc)
                           : last_written;
  const bool has_control_flow = std::any_of(plan.chains.begin(), plan.chains.end(), [](const auto& entry) {
    return entry.kind != ExecutionChain::Kind::chain;
  });
  if (plan.render_surface.kind == SurfaceReference::Kind::none && !has_control_flow) throw DslError("No render surface specified and no write() found - add render(oN) or write(oN)", program.loc);
  plan.executable = !scope.have_unavailable;
  if (options.require_executable && !plan.executable) {
    for (const auto& admission : plan.availability) {
      if (admission.status != graph::AvailabilityStatus::compatible && admission.status != graph::AvailabilityStatus::scatter) throw DslError(availability_text(admission), scope.first_unavailable);
    }
  }
  plan.provenance.plan_payload_sha256 = graph::detail::plan_payload_sha256(plan);
  return plan;
}

}  // namespace noisemaker::dsl

namespace noisemaker::graph {

bool validate_execution_plan(const ExecutionPlan& plan) noexcept {
  try {
    for (const auto& snapshot : plan.effects) {
      if (snapshot.definition.passes.size() != snapshot.admissions.size()) return false;
      if (snapshot.snapshot_sha256 != detail::snapshot_sha256(snapshot)) return false;
    }
    const std::function<bool(const ExecutionChain&)> valid_chain = [&](const ExecutionChain& chain) {
      for (const auto& compiled : chain.steps) {
        if (const auto* effect = std::get_if<EffectStep>(&compiled)) {
          if (effect->snapshot_index >= plan.effects.size()) return false;
          const auto& snapshot = plan.effects[effect->snapshot_index];
          if (effect->effect.id != snapshot.definition.id || effect->effect.domain != snapshot.definition.domain || effect->effect.kind != snapshot.definition.kind) return false;
          for (const auto& argument : effect->inline_chains) if (!valid_chain(argument.chain)) return false;
        }
      }
      return true;
    };
    const std::function<bool(const ExecutionChain&)> valid_entry = [&](const ExecutionChain& entry) {
      if (!valid_chain(entry)) return false;
      for (const auto& body : entry.then_body) if (!valid_entry(body)) return false;
      for (const auto& clause : entry.elif_clauses) for (const auto& body : clause.body) if (!valid_entry(body)) return false;
      for (const auto& body : entry.else_body) if (!valid_entry(body)) return false;
      return true;
    };
    for (const auto& chain : plan.chains) if (!valid_entry(chain)) return false;
    return !plan.provenance.plan_payload_sha256.empty() && plan.provenance.plan_payload_sha256 == detail::plan_payload_sha256(plan);
  } catch (...) {
    return false;
  }
}

}  // namespace noisemaker::graph
