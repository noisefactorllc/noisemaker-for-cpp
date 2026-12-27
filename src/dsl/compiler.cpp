#include "noisemaker/dsl/compiler.hpp"

#include "noisemaker/dsl/migration.hpp"
#include "noisemaker/dsl/parser.hpp"
#include "noisemaker/numeric.hpp"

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
#include <memory>
#include <set>
#include <stdexcept>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>

namespace noisemaker::graph::detail {
namespace {

std::optional<bool> declared_starter(const effects::EffectDefinition& definition) noexcept {
  for (const auto& [name, value] : definition.raw) {
    if (name == "starter" && value.kind == effects::ValueKind::boolean) return value.boolean;
  }
  return std::nullopt;
}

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
      if (!current.inherited_seeds.empty()) {
        writer.token("inheritedSeeds");
        vector_values(writer, current.inherited_seeds, [](auto& out, const auto& item) { out.token(item); });
      }
      vector_values(writer, current.passes, [](auto& out, const auto& item) { admission(out, item); });
      if (!current.inline_chains.empty()) {
        vector_values(writer, current.inline_chains, [](auto& out, const auto& item) { out.token(item.surface); chain_steps(out, item.chain); });
      }
      if (current.inline_starter) {
        writer.token("inlineStarter");
        vector_values(writer, current.authored_inputs, [](auto& out, const auto& item) { out.token(item); });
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
  vector_values(writer, input.chains, [](auto& out, const auto& item) { location(out, item.loc); vector_values(out, item.steps, [](auto& inner, const auto& step_value) { step(inner, step_value); }); });
  surface(writer, input.render_surface); writer.boolean(input.require_executable); writer.boolean(input.executable);
  vector_values(writer, input.availability, [](auto& out, const auto& item) { admission(out, item); });
  if (input.shaders_pragma.has_value()) {
    writer.token("shaders");
    writer.token(*input.shaders_pragma);
  }
  if (input.legacy_edition.has_value()) {
    writer.token("legacy_edition");
    writer.token(*input.legacy_edition);
  }
  return sha256(writer.bytes());
}

}  // namespace noisemaker::graph::detail

namespace noisemaker::dsl {
namespace {

using graph::ExecutionChain;
using graph::ExecutionPlan;
using graph::PlanValue;
using graph::SurfaceReference;

struct SourceForm { Value::Kind kind; SourceLocation loc{}; };
struct ResolvedArgument { std::optional<std::string> name; PlanValue value; SourceForm source; SourceLocation loc{}; bool undefined_value = false; };

// The authority's `let` bindings: a partial keeps its call unresolved (its
// arguments resolve where it is called), an alias names an effect function,
// and a value binding resolves its expression at its first use.
struct UnboundRef { std::string name; SourceLocation loc; };

// Mirrors upstream validator.js substitute(clone(v.expr), [v.name]): the
// unbound identifiers that survive declaration-time substitution, so partial
// and call lets refuse direct and indirect cycles at declaration time.
struct HeldDraw {
  std::string prefix;
  std::string op;
  std::string name;
  bool chosen = false;
};

struct Partial {
  Call call;
  std::size_t color_splat_limit = std::numeric_limits<std::size_t>::max();
  std::vector<std::vector<UnboundRef>> partial_positional;
  std::map<std::string, std::vector<UnboundRef>> partial_named;
  std::vector<UnboundRef> unbound_refs;
  std::optional<HeldDraw> draw;
};
struct BindingEnv;
struct Alias { std::string name; };
struct LazyValue {
  std::variant<Value, Call> expression;
  std::optional<PlanValue> value;
  std::optional<SourceForm> source;
  std::vector<UnboundRef> unbound_refs;
  // Bindings in force when a chain-valued let was declared, so later
  // redeclarations do not change what the chain resolves to while still
  // compiling a fresh inline chain (and checking let_id_origin) at each use.
  std::shared_ptr<BindingEnv> captured_bindings;
  // Whether the resolved value came from a string literal, directly or through
  // another value binding; the authority's evaluateValue meta carries this so
  // osc() can refuse a quoted string type.
  bool from_string = false;
};
using InternalBinding = std::variant<LazyValue, Partial, Alias>;
struct BindingEnv {
  std::map<std::string, InternalBinding> bindings;
};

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
using Diagnostic = graph::CompileDiagnostic;

struct EnumTables {
  // effect namespace -> object(function -> object(parameter -> object(choice -> value)))
  std::map<std::string, effects::Value> registered;
  // table name -> object(member -> value), including the registry's palette
  std::map<std::string, effects::Value> standard;
};

// Seed keys use source order. A partial consumes its occurrence at declaration,
// even when unused. Argument chains inside it are counted there only once.
struct DrawScope {
  std::uint32_t seed = 0;
  std::map<std::string, std::size_t> occurrences;
  std::map<std::string, std::size_t> effect_lets;
  std::map<std::string, std::size_t> value_lets;
  std::set<std::string> reserved;
  std::set<std::string> claimed;
  std::set<std::size_t> saved_chains;
  std::string argument_key;

  std::string next(const std::string& op) {
    const auto func = op.substr(op.rfind('.') + 1);
    return func + "_" + std::to_string(++occurrences[func]);
  }

  std::string let_key(const std::string& name, bool effect) {
    const auto count = ++(effect ? effect_lets : value_lets)[name];
    return "let:" + name + (count == 1 ? "" : "#" + std::to_string(count));
  }

  void reserve_ids(const Call& call) {
    for (const auto& arg : call.arguments) {
      if (arg.name == "_id" && arg.value.kind == Value::Kind::string) reserved.insert(arg.value.string_value());
      if (arg.value.kind == Value::Kind::chain) reserve_ids(arg.value.chain());
      if (arg.value.kind == Value::Kind::call) reserve_ids(arg.value.call());
    }
  }

  void reserve_ids(const Chain& chain) {
    for (const auto& item : chain.calls) {
      if (const auto* call = std::get_if<Call>(&item)) reserve_ids(*call);
      else for (const auto& entry : std::get<Subchain>(item).body) reserve_ids(entry);
    }
  }
};

struct Scope {
  std::optional<DrawScope> draws;
  mutable std::optional<EnumTables> enums;
  std::map<std::string, InternalBinding> bindings;
  // A copied or merged partial keeps each argument's original source position.
  std::map<std::pair<std::size_t, std::string>, InternalBinding> saved_bindings;
  const effects::EffectRegistry* registry = nullptr;
  std::vector<std::string> search;
  std::vector<graph::InlineChain>* pending = nullptr;
  std::size_t inline_count = 0;
  std::vector<std::string> pending_names;
  std::vector<Diagnostic> diagnostics;
  ExecutionPlan* plan = nullptr;
  SourceLocation first_unavailable{};
  bool have_unavailable = false;
  bool legacy_1x_oracle = false;
};

auto* binding_at(auto& scope, const std::string& name, const SourceLocation& loc) {
  const auto saved = scope.saved_bindings.find({loc.index, name});
  if (saved != scope.saved_bindings.end()) return &saved->second;
  const auto live = scope.bindings.find(name);
  return live == scope.bindings.end() ? nullptr : &live->second;
}

[[noreturn]] void unassigned_variable(const std::string& name, const SourceLocation& loc) {
  std::string message = "Variable used before assignment";
  if (message.find(name) == std::string::npos) message += ": '" + name + "'";
  throw DslError(message, loc, "S003");
}

[[noreturn]] void value_error(std::string message, const SourceLocation& loc) {
  throw DslError(std::move(message), loc);
}

PlanValue evaluate(const Value& value, Scope& scope, int osc_depth = 0,
                   const std::vector<std::string>& resolving = {}, bool* from_string = nullptr);
ExecutionChain compile_chain(const Chain& chain, Scope& scope, bool inline_chain);
const Value& bound_expression(const Value& value, const Scope& scope);
SourceForm source_form(const Value& value, const Scope& scope);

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

effects::Value& object_entry(effects::Value& object, const std::string& name) {
  for (auto& member : object.object) {
    if (member.first == name) return member.second;
  }
  object.object.push_back(effects::ObjectEntry{name, effects::Value::object_value({})});
  return object.object.back().second;
}

// A compile owns its lookup tables. Registry addresses can be reused by a
// later compile with different choices, even at the same effect count.
const EnumTables& enums_for(const Scope& scope) {
  if (scope.enums) return *scope.enums;
  EnumTables tables;
  for (const auto& [name, members] : static_std_enums()) {
    tables.standard[name] = effects::Value::object_value({members.begin(), members.end()});
  }
  if (const auto* palette = scope.registry->get("filter", "palette"); palette != nullptr) {
    for (const auto& parameter : palette->parameters) {
      if (parameter.name != "index") continue;
      auto& palette_table = tables.standard.try_emplace("palette", effects::Value::object_value({})).first->second;
      for (const auto& [name, value] : parameter.choices) {
        if (!name.empty() && name.back() == ':') continue;
        if (value.kind == effects::ValueKind::null_value) continue;
        palette_table.object.push_back(effects::ObjectEntry{name, value});
      }
    }
  }
  for (const auto* effect : scope.registry->list()) {
    for (const auto& parameter : effect->parameters) {
      if (parameter.choices.empty() || parameter.enum_name.has_value()) continue;
      auto& ns = tables.registered.try_emplace(effect->name_space, effects::Value::object_value({})).first->second;
      auto& function_object = object_entry(ns, effect->function);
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
  return scope.enums.emplace(std::move(tables));
}

std::optional<effects::Value> resolve_enum_path(const std::vector<std::string>& segments, const Scope& scope) {
  if (segments.empty()) return std::nullopt;
  const EnumTables& tables = enums_for(scope);
  const auto& head = segments.front();
  const effects::Value* current = nullptr;
  if (const auto found = tables.registered.find(head); found != tables.registered.end()) {
    current = &found->second;  // the namespace's object tree
  } else if (const auto standard_table = tables.standard.find(head); standard_table != tables.standard.end()) {
    current = &standard_table->second;
  } else {
    return std::nullopt;
  }
  for (std::size_t index = 1; index < segments.size(); ++index) {
    if (current->kind != effects::ValueKind::object) return std::nullopt;
    bool member_found = false;
    for (const auto& member : current->object) {
      if (member.first == segments[index]) {
        current = &member.second;
        member_found = true;
        break;
      }
    }
    if (!member_found) return std::nullopt;
  }
  return *current;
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

std::optional<effects::Value> resolve_dotted_enum(const std::string& name, const Scope& scope) {
  std::vector<std::string> segments;
  std::size_t start = 0;
  while (true) {
    const auto dot = name.find('.', start);
    segments.push_back(name.substr(start, dot - start));
    if (dot == std::string::npos) break;
    start = dot + 1;
  }
  return resolve_enum_path(segments, scope);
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
      if (const auto resolved = resolve_dotted_enum(raw.string, scope);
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
    const SourceForm source = source_form(*fields[0], scope);
    if (source.kind == Value::Kind::string || (raw.kind == PlanValue::Kind::string && type_from_string)) {
      const std::string base_message = "String literal not allowed for osc() type";
      const std::string message = !raw.string.empty() && base_message.find(raw.string) == std::string::npos
                                      ? base_message + ": '" + raw.string + "'"
                                      : base_message;
      const SourceLocation loc = source.kind == Value::Kind::string ? source.loc : fields[0]->loc;
      throw DslError(message, loc, "S001");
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
      auto* found = binding_at(scope, identifier.name, value.loc);
      if (!found) {
        if (std::find(scope.pending_names.begin(), scope.pending_names.end(), identifier.name) != scope.pending_names.end()) {
          unassigned_variable(identifier.name, value.loc);
        }
        return PlanValue::string_value(identifier.name);
      }
      if (std::holds_alternative<Partial>(*found)) value_error("Effect partial \"" + identifier.name + "\" cannot be used as a value", value.loc);
      // An effect alias used as a value stays the effect's bare name.
      if (const auto* alias = std::get_if<Alias>(found)) return PlanValue::string_value(alias->name);
      auto& binding = std::get<LazyValue>(*found);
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
        binding.source = SourceForm{Value::Kind::call, call->loc};
        if (call->name == "osc" && !is_oscillator_call(*call)) {
          binding.value = PlanValue::osc_effect_call();
        } else {
          binding.value = call->name == "osc" ? compile_oscillator(*call, scope, osc_depth, next) : ignore_input(*call);
        }
      } else {
        const auto& expression = std::get<Value>(binding.expression);
        // A chain held by a let compiles into a fresh inline chain at every
        // use (never reusing an earlier step's hidden `inline:N` surface),
        // so element `_id:` origins inside it are checked on each use, while
        // keeping the bindings in force where the let was declared.
        if (bound_expression(expression, scope).kind == Value::Kind::chain) {
          if (binding.captured_bindings) {
            const Value bound_expr = expression;
            const auto captured = binding.captured_bindings;
            struct BindingsGuard {
              std::map<std::string, InternalBinding>& target;
              std::map<std::string, InternalBinding> saved;
              ~BindingsGuard() { target = std::move(saved); }
            };
            auto merged = scope.bindings;
            for (const auto& [captured_name, entry] : captured->bindings) {
              merged.insert_or_assign(captured_name, entry);
            }
            BindingsGuard guard{scope.bindings, std::move(scope.bindings)};
            scope.bindings = std::move(merged);
            return evaluate(bound_expr, scope, osc_depth, next, &binding_from_string);
          }
          return evaluate(expression, scope, osc_depth, next, &binding_from_string);
        }
        binding.source = source_form(expression, scope);
        binding.value = evaluate(expression, scope, osc_depth, next, &binding_from_string);
      }
      binding.from_string = binding_from_string;
      if (from_string != nullptr && binding.from_string) *from_string = true;
      return *binding.value;
    }
    case Value::Kind::vector: {
      std::vector<PlanValue> values;
      values.reserve(value.vector().values.size());
      for (const auto& item : value.vector().values) values.push_back(evaluate(item, scope, 0, resolving));
      if (values.size() != value.vector().width) {
        value_error("vec" + std::to_string(value.vector().width) + " requires " +
                    std::to_string(value.vector().width) + " numeric values", value.loc);
      }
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
const LazyValue* bound_chain_binding(const Value& value, const Scope& scope) {
  const Value* current = &value;
  const LazyValue* matched = nullptr;
  std::set<std::string_view> seen;
  while (current->kind == Value::Kind::identifier) {
    const auto& name = current->identifier_value().name;
    if (!seen.insert(name).second) break;
    const auto* binding = std::get_if<LazyValue>(binding_at(scope, name, current->loc));
    if (!binding) break;
    const auto* expr = std::get_if<Value>(&binding->expression);
    if (!expr) break;
    matched = binding;
    current = expr;
  }
  return current->kind == Value::Kind::chain ? matched : nullptr;
}

const Value& bound_expression(const Value& value, const Scope& scope) {
  const Value* current = &value;
  std::set<std::string_view> seen;
  while (current->kind == Value::Kind::identifier) {
    const auto& name = current->identifier_value().name;
    if (!seen.insert(name).second) break;
    const auto* binding = std::get_if<LazyValue>(binding_at(scope, name, current->loc));
    if (!binding) break;
    const auto* expr = std::get_if<Value>(&binding->expression);
    if (!expr) break;
    current = expr;
  }
  return *current;
}

SourceForm source_form(const Value& value, const Scope& scope) {
  const Value* current = &value;
  std::set<std::string_view> seen;
  while (current->kind == Value::Kind::identifier) {
    const auto& name = current->identifier_value().name;
    if (!seen.insert(name).second) break;
    const auto* binding = std::get_if<LazyValue>(binding_at(scope, name, current->loc));
    if (!binding) break;
    if (binding->source.has_value()) return *binding->source;
    const auto* expression = std::get_if<Value>(&binding->expression);
    if (!expression) break;
    current = expression;
  }
  return {current->kind, current->loc};
}

// Like bindCalls in the CPU compiler, bind only names already in scope where
// the argument is written. An override at a later call has its own location.
void save_argument_bindings(const Value& value, Scope& scope) {
  const auto save = [&](const std::string& name, const SourceLocation& loc, bool callable) {
    const auto found = scope.bindings.find(name);
    if (found == scope.bindings.end()) return;
    if (callable && std::holds_alternative<LazyValue>(found->second)) return;
    scope.saved_bindings.try_emplace(std::pair{loc.index, name}, found->second);
  };
  const auto save_call = [&](const Call& call) {
    save(call.name, call.loc, true);
    for (const auto& arg : call.arguments) save_argument_bindings(arg.value, scope);
  };
  if (value.kind == Value::Kind::identifier) {
    save(value.identifier_value().name, value.loc, false);
  } else if (value.kind == Value::Kind::chain) {
    for (const auto& item : value.chain().calls) {
      if (const auto* call = std::get_if<Call>(&item)) save_call(*call);
      else for (const auto& nested : std::get<Subchain>(item).body) save_call(nested);
    }
  } else if (value.kind == Value::Kind::call) {
    for (const auto& arg : value.call().arguments) save_argument_bindings(arg.value, scope);
  } else if (value.kind == Value::Kind::vector) {
    for (const auto& item : value.vector().values) save_argument_bindings(item, scope);
  } else if (value.kind == Value::Kind::unary) {
    save_argument_bindings(*value.unary().argument, scope);
  } else if (value.kind == Value::Kind::binary) {
    save_argument_bindings(*value.binary().left, scope);
    save_argument_bindings(*value.binary().right, scope);
  }
}

void capture_literals(Call& call, const Scope& scope);

void capture_literals(Value& value, const Scope& scope) {
  if (value.kind == Value::Kind::chain) {
    for (auto& element : std::get<ChainValue>(value.data).chain->calls) {
      if (auto* call = std::get_if<Call>(&element)) capture_literals(*call, scope);
    }
  } else if (value.kind == Value::Kind::call) {
    capture_literals(*std::get<CallValue>(value.data).call, scope);
  } else if (value.kind == Value::Kind::identifier) {
    const auto& resolved = bound_expression(value, scope);
    if (resolved.kind == Value::Kind::color || (scope.draws && resolved.kind == Value::Kind::number)) {
      value = resolved;
    }
  }
}

void capture_literals(Call& call, const Scope& scope) {
  for (auto& argument : call.arguments) capture_literals(argument.value, scope);
}

void mark_let_ids(Value& value);

void mark_let_ids(Call& call) {
  for (auto& argument : call.arguments) {
    if (argument.name == "_id" && !argument.let_id_origin) {
      argument.let_id_origin = std::make_shared<bool>(false);
    }
    mark_let_ids(argument.value);
  }
}

void mark_let_ids(Chain& chain) {
  for (auto& element : chain.calls) {
    if (auto* call = std::get_if<Call>(&element)) {
      mark_let_ids(*call);
    } else if (auto* block = std::get_if<Subchain>(&element)) {
      for (auto& item : block->body) mark_let_ids(item);
    }
  }
}

void mark_let_ids(Value& value) {
  switch (value.kind) {
    case Value::Kind::chain:
      mark_let_ids(*std::get<ChainValue>(value.data).chain);
      break;
    case Value::Kind::call:
      mark_let_ids(*std::get<CallValue>(value.data).call);
      break;
    case Value::Kind::array:
      for (auto& item : std::get<ArrayValue>(value.data).values) mark_let_ids(item);
      break;
    case Value::Kind::vector:
      for (auto& item : std::get<VectorValue>(value.data).values) mark_let_ids(item);
      break;
    case Value::Kind::unary:
      mark_let_ids(*std::get<UnaryValue>(value.data).argument);
      break;
    case Value::Kind::binary:
      mark_let_ids(*std::get<BinaryValue>(value.data).left);
      mark_let_ids(*std::get<BinaryValue>(value.data).right);
      break;
    default:
      break;
  }
}

std::string canonical_name(const effects::EffectDefinition& definition, const std::string& name) {
  for (const auto& [alias, canonical] : definition.parameter_aliases) {
    if (alias == name) return canonical;
  }
  return name;
}

void validate_argument_source_form(const SourceForm& source, const effects::ParameterDefinition& parameter) {
  if (source.kind == Value::Kind::string && parameter.type != "string") {
    std::string kind = parameter.type;
    if (kind == "int" || kind == "float") kind = "numeric";
    else if (kind == "member" || kind == "enum" || kind == "palette") kind = "member/enum";
    throw DslError("String literal not allowed for " + kind + " parameter '" + parameter.name + "'", source.loc, "S001");
  }
  if (source.kind == Value::Kind::identifier && parameter.type == "string" && parameter.choices.empty()) {
    throw DslError("String parameter '" + parameter.name + "' requires a quoted string literal, got Ident",
                   source.loc, "S001");
  }
}

PlanValue json_clone_number(double value) {
  if (!std::isfinite(value)) return PlanValue::null();
  return PlanValue::number_value(value);
}

PlanValue resolve_arg_value(const Value& node, const Scope& scope, PlanValue value, bool* json_cloned) {
  *json_cloned = false;
  if (value.kind != PlanValue::Kind::number) return value;
  const bool negative_zero = value.number == 0.0 && std::signbit(value.number);
  if (std::isfinite(value.number) && !negative_zero) return value;
  if (node.kind != Value::Kind::identifier) return value;
  if (!std::get_if<LazyValue>(binding_at(scope, node.identifier_value().name, node.loc))) return value;
  // A value cloned through a let keeps its sign, including a negative zero
  // (upstream validator clone), so only non-finite values become null.
  *json_cloned = true;
  return json_clone_number(value.number);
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

// The DSL resolves numeric expressions before the registry normalizes arguments.
// Direct registry calls keep their strict type and range checks.
PlanValue resolve_numeric_argument(const effects::ParameterDefinition& parameter, PlanValue value,
                                   const Call& call, const CallArgument& argument, Scope& scope) {
  const auto& name = parameter.name;
  if (value.kind == PlanValue::Kind::boolean) {
    value = PlanValue::number_value(value.boolean ? 1.0 : 0.0);
  } else if (value.kind == PlanValue::Kind::string && value.string.find('.') != std::string::npos &&
             bound_expression(argument.value, scope).kind == Value::Kind::identifier) {
    const auto resolved = resolve_dotted_enum(value.string, scope);
    if (resolved && resolved->kind == effects::ValueKind::number) value = PlanValue::number_value(resolved->number);
    else if (resolved && resolved->kind == effects::ValueKind::boolean) value = PlanValue::number_value(resolved->boolean ? 1.0 : 0.0);
    else throw DslError("Cannot resolve enum value for '" + name + "': '" + value.string + "'", argument.value.loc, "S001");
  } else if (value.kind == PlanValue::Kind::surface && parameter.default_value) {
    return resolve_osc_effect_call(&parameter, name, call, argument, scope);
  }
  if (parameter.type != "int" && value.kind == PlanValue::Kind::number) {
    const auto clamp = [&](const auto& limit, bool lower) {
      if (!limit || limit->kind != effects::ValueKind::number ||
          !(lower ? value.number < limit->number : value.number > limit->number)) return;
      scope.diagnostics.push_back({"S002", "warning", "Argument out of range for '" + name + "' in " + call.name + "()"});
      value.number = limit->number;
    };
    clamp(parameter.min, true);
    clamp(parameter.max, false);
  }
  return value;
}

std::vector<ResolvedArgument> resolve_arguments(const Call& call, Scope& scope,
                                                const effects::EffectDefinition* definition,
                                                const std::string& element_key) {
  std::vector<ResolvedArgument> result;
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
    std::string outer_key;
    if (scope.draws && definition && name) {
      const auto op = definition->name_space + "." + definition->function;
      outer_key = std::exchange(scope.draws->argument_key, element_key + "/" + draw_key_param_name(op, *name));
    }
    const PlanValue evaluated = evaluate(argument.value, scope);
    if (scope.draws && definition && name) scope.draws->argument_key = std::move(outer_key);
    bool json_cloned = false;
    PlanValue resolved = resolve_arg_value(argument.value, scope, evaluated, &json_cloned);
    const effects::ParameterDefinition* parameter = nullptr;
    if (definition && name) {
      for (const auto& item : definition->parameters) {
        if (item.name == *name) {
          parameter = &item;
          break;
        }
      }
    }
    if (resolved.kind == PlanValue::Kind::osc_effect_call) {
      resolved = resolve_osc_effect_call(parameter, name.value_or(std::string()), call, argument, scope);
    } else if (parameter) {
      if (resolved.kind == PlanValue::Kind::string && argument.value.kind == Value::Kind::identifier &&
          resolved.string.find('.') == std::string::npos && !scope.bindings.contains(resolved.string) &&
          std::any_of(parameter->choices.begin(), parameter->choices.end(), [&](const auto& choice) {
            return choice.first == resolved.string && choice.second.kind == effects::ValueKind::null_value;
          })) {
        unassigned_variable(resolved.string, argument.value.loc);
      }
      if (parameter->type == "float" || parameter->type == "int" || parameter->type == "palette") {
        // The current compiler replaces non-finite scalar expressions before clamping.
        // JSON cloning turns a non-finite let value into null before this check.
        if (parameter->type != "int" && !graph::is_legacy_1x_edition(*scope.plan) &&
            evaluated.kind == PlanValue::Kind::number && !std::isfinite(evaluated.number)) {
          const char* label = json_cloned ? "null" : std::isnan(evaluated.number) ? "NaN" :
                              evaluated.number < 0 ? "-Infinity" : "Infinity";
          scope.diagnostics.push_back({"S002", "warning", "Argument out of range for '" + *name +
              "' in " + call.name + "() (got " + label + ", requires a finite number)"});
          if (parameter->default_value && parameter->default_value->kind == effects::ValueKind::number) {
            resolved = PlanValue::number_value(parameter->default_value->number);
          } else {
            resolved = PlanValue::null();
          }
        }
        resolved = resolve_numeric_argument(*parameter, std::move(resolved), call, argument, scope);
      } else if (resolved.kind == PlanValue::Kind::array) {
        const auto& expr = bound_expression(argument.value, scope);
        if (expr.kind == Value::Kind::array) {
          for (auto& item : resolved.array) {
            if (item.kind != PlanValue::Kind::number) {
              scope.diagnostics.push_back(Diagnostic{
                  "S002", "warning",
                  "Array element must be a number for '" + *name + "' in " + call.name + "()"});
              item = PlanValue::number_value(0.0);
            }
          }
        } else if (expr.kind == Value::Kind::vector) {
          const std::size_t vec_width = expr.vector().width;
          const bool matching_vector =
              (parameter->type == "vec2" && vec_width == 2U) ||
              (parameter->type == "vec3" && vec_width == 3U) ||
              (parameter->type == "vec4" && vec_width == 4U) ||
              (parameter->type == "color" && (vec_width == 3U || vec_width == 4U));
          if (matching_vector) {
            for (auto& item : resolved.array) {
              if (item.kind == PlanValue::Kind::number) continue;
              if (parameter->type == "vec3" && item.kind == PlanValue::Kind::oscillator) continue;
              scope.diagnostics.push_back(Diagnostic{
                  "S002", "warning",
                  "Argument out of range for '" + *name + "' in " + call.name + "()"});
              item = PlanValue::number_value(0.0);
            }
          }
        }
      }
    }
    result.push_back({argument.name, resolved, source_form(argument.value, scope), argument.loc,
                      evaluated.kind == PlanValue::Kind::null_value && !json_cloned});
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

// A mixer with no pipeline inputs can start a chain (definition.js).
bool is_starter(const effects::EffectDefinition& definition) {
  if (definition.kind == "generator") return true;
  if (const auto declared = graph::detail::declared_starter(definition)) return *declared;
  if (definition.kind != "mixer") return false;
  static constexpr std::string_view inputs[]{"inputTex", "inputTex3d", "inputGeo", "inputXyz", "inputVel",
                                              "inputRgba", "src", "o0", "o1", "o2", "o3", "o4", "o5", "o6", "o7"};
  for (const auto& pass : definition.passes) {
    for (const auto& input : pass.inputs) {
      const auto& route = input.second;
      if (std::find(std::begin(inputs), std::end(inputs), route) != std::end(inputs)) return false;
      if (route.starts_with("global_") &&
          std::none_of(definition.textures.begin(), definition.textures.end(),
                       [&](const auto& texture) { return texture.name == route; })) return false;
    }
  }
  return true;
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

std::optional<std::string> written_id(const Call& call) {
  const auto it = std::find_if(call.arguments.rbegin(), call.arguments.rend(),
                               [](const auto& arg) { return arg.name == "_id"; });
  if (it == call.arguments.rend() || it->value.kind != Value::Kind::string) return std::nullopt;
  return it->value.string_value();
}

std::string held_key(const HeldDraw& held, const Call& site, Scope& scope, bool count) {
  auto name = held.name;
  const auto id = written_id(site);
  if (count && id && scope.draws->claimed.insert(*id).second) {
    name = *id;
    if (name == held.name) {
      name += "'";
      scope.diagnostics.push_back({"S014", "warning", "'" + *id +
          "' is the let's own name for an element, so this element draws as '" + name + "'"});
    }
  }
  return held.prefix + "/" + held.op + "@" + name;
}

std::string element_draw_key(const effects::EffectDefinition& def, const std::optional<std::string>& id,
                             Scope& scope, bool count) {
  auto& draws = *scope.draws;
  const auto op = draw_key_effect_name(def.name_space + "." + def.function);
  std::string name;
  if (count) {
    const auto occurrence = draws.next(op);
    if (id && draws.claimed.insert(*id).second) {
      name = *id;
    } else {
      name = occurrence;
      while (draws.reserved.contains(name)) name += "'";
      if (name != occurrence) {
        scope.diagnostics.push_back({"S014", "warning", "'" + occurrence +
            "' is another element's _id:, so this element draws as '" + name + "'"});
      }
    }
    draws.reserved.insert(name);
  }
  if (!draws.argument_key.empty()) return draws.argument_key + "/e:" + op;
  return op + "@" + name;
}

void inherit_seeds(graph::EffectStep& step, const effects::EffectDefinition& definition,
                   std::uint32_t seed, const std::string& key);

// Compiles one chain, as the authority's compileChain. A statement chain that
// begins with a generator must end with write(oN) or write3d(); a chain
// argument needs no write(): its last image is the argument's surface.
ExecutionChain compile_chain(const Chain& source_chain, Scope& scope, bool inline_chain) {
  ExecutionChain chain;
  chain.loc = source_chain.loc;
  const bool count = !scope.draws || !scope.draws->saved_chains.contains(source_chain.loc.index);
  bool has_image = false;
  bool has_volume = false;
  bool starts_with_generator = false;
  bool active_particle_pipeline = false;
  std::optional<PlanValue> forwarded_particle_height_tex;
  std::optional<PlanValue> forwarded_particle_diffuse_tex;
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
    const auto* found_binding = binding_at(scope, call.name, call.loc);
    std::string element_key;
    if (found_binding) {
      auto target = found_binding;
      // In an argument an alias follows a later partial of its target.
      // A statement calls the named effect itself.
      for (int hops = 0; target && hops < 16; ++hops) {
        const auto* alias = std::get_if<Alias>(target);
        if (!alias) break;
        call.name = alias->name;
        if (!inline_chain || !scope.draws) break;
        const auto next = scope.bindings.find(call.name);
        target = next == scope.bindings.end() ? nullptr : &next->second;
      }
      if (const auto* partial = std::get_if<Partial>(target)) {
        if (partial->draw) element_key = held_key(*partial->draw, call, scope, count);
        auto result = merge_partial(*partial, call);
        color_splat_limit = result.color_splat_limit;
        call = std::move(result.call);
      }
    }
    const bool is_read = call.name == "read" || call.name == "read3d";
    std::optional<std::string> id;
    bool skip = false;
    const bool mixed_mode = call.argument_mode == Call::ArgumentMode::mixed;
    const bool merged = !mixed_mode && call.argument_mode == Call::ArgumentMode::positional &&
        std::any_of(call.arguments.begin(), call.arguments.end(), [](const auto& arg) { return arg.name.has_value(); });
    const auto last_id = std::find_if(call.arguments.rbegin(), call.arguments.rend(),
                                      [](const auto& arg) { return arg.name == "_id"; });
    if (last_id != call.arguments.rend()) {
      if (last_id->value.kind != Value::Kind::string || !valid_element_id(last_id->value.string_value())) {
        throw DslError("_id: takes a string literal of letters, digits and '_' that starts with a letter", call.loc, "S001");
      }
      if (last_id->let_id_origin) {
        if (*last_id->let_id_origin) {
          throw DslError("_id: \"" + last_id->value.string_value() +
                             "\" is in a 'let' value used more than once, so its uses would share one id",
                         call.loc, "S011");
        }
        *last_id->let_id_origin = true;
      }
      id = last_id->value.string_value();
    }
    std::erase_if(call.arguments, [&](const auto& arg) {
      if (arg.name == "_id") return true;
      if (arg.name == "_skip" && is_read) {
        skip = arg.value.kind == Value::Kind::boolean && arg.value.boolean();
        return true;
      }
      return arg.name == "_skip" && arg.value.kind == Value::Kind::boolean && !arg.value.boolean();
    });
    const std::vector<std::string> namespaces = call.name_space.has_value() ? std::vector<std::string>{*call.name_space} : scope.search;
    const auto* definition = scope.registry->resolve(call.name, namespaces);
    if (std::get_if<LazyValue>(found_binding) &&
        definition == nullptr && call.name != "read" && call.name != "read3d") {
      throw DslError("Binding \"" + call.name + "\" is not callable", call.loc);
    }
    if (definition && scope.draws && element_key.empty() && !is_read && call.name != "write" && call.name != "write3d") {
      element_key = element_draw_key(*definition, id, scope, count);
    }
    if (definition) bind_effect_arguments(call, *definition, scope, color_splat_limit, merged, mixed_mode);
    // Chain arguments compile while the arguments resolve; they belong to this call.
    std::vector<graph::InlineChain> inline_chains;
    auto* const outer_pending = scope.pending;
    scope.pending = &inline_chains;
    std::vector<ResolvedArgument> args;
    try {
      args = resolve_arguments(call, scope, definition, element_key);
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

    if (definition == nullptr) throw DslError("Unknown effect \"" + call.name + "\" in search namespaces " + joined(namespaces), call.loc, "S001");

    const bool legacy1x = graph::is_legacy_1x_edition(*scope.plan);
    const bool had_upstream_image = has_image;
    const bool had_upstream_volume = has_volume;
    bool is_inline_starter = false;
    if (definition->domain == "volume-generator") {
      if (index != 0 && !(legacy1x && definition->iterated && has_volume)) {
        if (legacy1x) throw DslError("Generator " + definition->id + " must begin a chain", call.loc, "S005");
        if (scope.legacy_1x_oracle) throw DslError("Generator " + definition->id + " must begin a chain", call.loc);
        is_inline_starter = true;
      }
      if (index == 0) starts_with_generator = true;
      if (is_inline_starter) has_image = false;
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
    } else if (is_starter(*definition)) {
      if (index != 0) {
        if (legacy1x) throw DslError("Generator " + definition->id + " must begin a chain", call.loc, "S005");
        if (scope.legacy_1x_oracle) throw DslError("Generator " + definition->id + " must begin a chain", call.loc);
        is_inline_starter = true;
      } else {
        starts_with_generator = true;
      }
      if (is_inline_starter) has_volume = false;
      has_image = true;
    } else if (!has_image) {
      if (has_input_texture(*definition)) throw DslError(definition->kind + " " + definition->id + " requires an input; begin with a generator or read(oN)", call.loc, "S005");
      has_image = true;
    }

    std::vector<effects::ParameterArgument> parameter_args;
    for (std::size_t argument_index = 0; argument_index < args.size(); ++argument_index) {
      const auto& argument = args[argument_index];
      const std::string supplied = argument.name.value_or(argument_index < definition->parameters.size() ? definition->parameters[argument_index].name : "argument " + std::to_string(argument_index + 1));
      const std::string canonical = canonical_name(*definition, supplied);
      const auto parameter = std::find_if(definition->parameters.begin(), definition->parameters.end(),
                                          [&](const auto& item) { return item.name == canonical; });
      const bool known = parameter != definition->parameters.end();
      if (argument.undefined_value && known) continue;
      if (known) validate_argument_source_form(argument.source, *parameter);
      PlanValue passed = argument.value;
      if (known && !legacy1x && parameter->type == "int" &&
          (passed.kind == PlanValue::Kind::number || passed.kind == PlanValue::Kind::boolean)) {
        const double raw = passed.kind == PlanValue::Kind::boolean ? (passed.boolean ? 1.0 : 0.0) : passed.number;
        const std::optional<double> min_v =
            (parameter->min.has_value() && parameter->min->kind == effects::ValueKind::number)
                ? std::optional<double>(parameter->min->number)
                : std::nullopt;
        const std::optional<double> max_v =
            (parameter->max.has_value() && parameter->max->kind == effects::ValueKind::number)
                ? std::optional<double>(parameter->max->number)
                : std::nullopt;
        const auto coerced = noisemaker::coerce_discrete_int(raw, min_v, max_v);
        if (!coerced.ok) {
          const SourceLocation error_loc = argument.loc.line != 0 ? argument.loc : call.loc;
          const std::string detail = coerced.error == noisemaker::DiscreteIntError::non_finite
              ? ("Integer parameter '" + canonical + "' in " + call.name + "() requires a finite number")
              : ("Integer parameter '" + canonical + "' in " + call.name +
                 "() must round to an exact integer within |value| < 16777216");
          throw DslError(detail, error_loc, "S016");
        }
        if (coerced.out_of_range) {
          scope.diagnostics.push_back(Diagnostic{
              "S002", "warning",
              "Argument out of range for '" + canonical + "' in " + call.name + "()"});
        }
        passed = PlanValue::number_value(coerced.value);
      }
      parameter_args.push_back({supplied, std::move(passed)});
    }
    effects::NormalizedArguments normalized;
    try { normalized = scope.registry->normalize(*definition, parameter_args, true, legacy1x); }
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
    if (is_inline_starter) {
      step.inline_starter = true;
      for (const auto& explicit_name : step.explicit_params) {
        const auto param_it = std::find_if(
            definition->parameters.begin(), definition->parameters.end(),
            [&](const auto& item) { return item.name == explicit_name; });
        if (param_it != definition->parameters.end() &&
            (param_it->type == "surface" || param_it->type == "volume" || param_it->type == "geometry")) {
          step.authored_inputs.push_back(explicit_name);
        }
      }
      bool bound_surface = false;
      bool bound_volume = false;
      bool bound_geometry = false;
      for (const auto& declared : definition->parameters) {
        const bool authored = std::find(step.authored_inputs.begin(), step.authored_inputs.end(),
                                        declared.name) != step.authored_inputs.end();
        if (authored) continue;
        auto binding_it = std::find_if(
            step.params.begin(), step.params.end(),
            [&](const auto& b) { return b.name == declared.name; });
        if (declared.type == "surface" && !bound_surface && had_upstream_image) {
          if (binding_it != step.params.end()) {
            binding_it->value = PlanValue::surface_value(SurfaceReference::input());
          } else {
            step.params.push_back({declared.name, PlanValue::surface_value(SurfaceReference::input())});
          }
          bound_surface = true;
        } else if (declared.type == "volume" && !bound_volume && had_upstream_volume) {
          if (binding_it != step.params.end()) {
            binding_it->value = PlanValue::string_value("inputTex3d");
          } else {
            step.params.push_back({declared.name, PlanValue::string_value("inputTex3d")});
          }
          bound_volume = true;
        } else if (declared.type == "geometry" && !bound_geometry && had_upstream_volume) {
          if (binding_it != step.params.end()) {
            binding_it->value = PlanValue::string_value("inputGeo");
          } else {
            step.params.push_back({declared.name, PlanValue::string_value("inputGeo")});
          }
          bound_geometry = true;
        }
      }
    }
    // Particle surface forwarding (render/pointsEmit -> downstream particle behaviors):
    // Surfaces authored on the owning emitter reach downstream behaviors unless
    // overridden locally; a second emitter resets the forwarded surfaces.
    const bool creates_particles = std::any_of(
        definition->textures.begin(), definition->textures.end(),
        [](const auto& texture) { return texture.name == "global_xyz"; });
    if (!legacy1x) {
      if (creates_particles) {
        active_particle_pipeline = true;
        forwarded_particle_height_tex.reset();
        forwarded_particle_diffuse_tex.reset();
        for (const auto& binding : step.params) {
          if (binding.name == "heightTex" && binding.value.kind == PlanValue::Kind::surface) {
            forwarded_particle_height_tex = binding.value;
          } else if (binding.name == "diffuseTex" && binding.value.kind == PlanValue::Kind::surface) {
            forwarded_particle_diffuse_tex = binding.value;
          }
        }
      } else if (active_particle_pipeline) {
        const auto forward_surface = [&](std::string_view param_name,
                                         const std::optional<PlanValue>& forwarded) {
          if (!forwarded.has_value()) return;
          const auto declared = std::find_if(
              definition->parameters.begin(), definition->parameters.end(),
              [&](const auto& item) { return item.name == param_name && item.type == "surface"; });
          if (declared == definition->parameters.end()) return;
          if (std::find(step.explicit_params.begin(), step.explicit_params.end(), param_name) !=
              step.explicit_params.end()) {
            return;
          }
          if (std::find(step.authored_inputs.begin(), step.authored_inputs.end(), param_name) !=
              step.authored_inputs.end()) {
            return;
          }
          auto binding_it = std::find_if(
              step.params.begin(), step.params.end(),
              [&](const auto& item) { return item.name == param_name; });
          if (binding_it != step.params.end()) {
            if (binding_it->value.kind == PlanValue::Kind::null_value) {
              binding_it->value = *forwarded;
            }
          } else {
            step.params.push_back({std::string(param_name), *forwarded});
          }
        };
        forward_surface("heightTex", forwarded_particle_height_tex);
        forward_surface("diffuseTex", forwarded_particle_diffuse_tex);
      }
    }
    step.loc = call.loc;
    if (!element_key.empty()) inherit_seeds(step, *definition, scope.draws->seed, element_key);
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

std::uint32_t seed_draw(std::uint32_t seed, std::string_view key);

void count_saved_arguments(const Call& call, Scope& scope) {
  auto& draws = *scope.draws;
  const auto count = [&](const CallArgument& arg) {
    if (arg.value.kind != Value::Kind::chain) return;
    const auto& chain = arg.value.chain();
    draws.saved_chains.insert(chain.loc.index);
    for (const auto& item : chain.calls) {
      const auto* nested = std::get_if<Call>(&item);
      if (!nested) continue;
      auto name = nested->name;
      const auto binding = scope.bindings.find(name);
      if (binding != scope.bindings.end()) {
        if (const auto* alias = std::get_if<Alias>(&binding->second)) name = alias->name;
        if (std::holds_alternative<Partial>(binding->second)) {
          count_saved_arguments(*nested, scope);
          continue;
        }
      }
      const auto* def = scope.registry->resolve(name, nested->name_space
          ? std::vector<std::string>{*nested->name_space} : scope.search);
      if (def) draws.next(draw_key_effect_name(def->name_space + "." + def->function));
      count_saved_arguments(*nested, scope);
    }
  };
  const auto slots = call_args_by_slot(call);
  for (const auto* arg : slots.positional) count(*arg);
  for (const auto& arg : slots.named) count(*arg.second);
}

// A literal random value is drawn where its let is declared. The saved call
// must retain that value if the same name is subsequently reassigned.
bool declare_drawn_value(const Binding& binding, const Call& call, Scope& scope) {
  auto& draws = *scope.draws;
  const auto& args = call.arguments;
  if (call.name == "rand" && args.size() == 2 && !args[0].name && !args[1].name &&
      args[0].value.kind == Value::Kind::number && args[1].value.kind == Value::Kind::number) {
    const double low = args[0].value.number();
    const double high = args[1].value.number();
    const auto u = seed_draw(draws.seed, draws.let_key(binding.name, false));
    const double value = low + ((u >> 8) / 16777216.0) * (high - low);
    LazyValue drawn{Value::number(value, call.loc), PlanValue::number_value(value),
                    SourceForm{Value::Kind::number, call.loc}, {}, {}, false};
    scope.bindings.insert_or_assign(binding.name, std::move(drawn));
    return true;
  }
  // A pick of bare calls to existing partials holds the selected partial.
  // Copying the result later consumes an effect-let name, not an occurrence.
  if (call.name == "pick" && !args.empty()) {
    std::vector<const Partial*> choices;
    for (const auto& arg : args) {
      if (arg.name || arg.value.kind != Value::Kind::chain || arg.value.chain().calls.size() != 1) return false;
      const auto* choice = std::get_if<Call>(&arg.value.chain().calls.front());
      if (!choice || !choice->arguments.empty()) return false;
      const auto found = scope.bindings.find(choice->name);
      if (found == scope.bindings.end()) return false;
      const auto* held = std::get_if<Partial>(&found->second);
      if (!held || !held->draw) return false;
      choices.push_back(held);
    }
    const auto u = seed_draw(draws.seed, draws.let_key(binding.name, false));
    auto chosen = *choices[u % choices.size()];
    chosen.draw->chosen = true;
    scope.bindings.insert_or_assign(binding.name, std::move(chosen));
    return true;
  }
  return false;
}

void declare_binding(const Binding& binding, Scope& scope) {
  std::vector<UnboundRef> value_refs;
  if (const auto* call = std::get_if<Call>(&binding.value)) {
    if (scope.draws && !scope.bindings.contains(call->name) && declare_drawn_value(binding, *call, scope)) return;
    if (call->name != "osc" && !unsupported_input_name(call->name)) {
      // Track still-unbound names for forward references and declaration cycles.
      const std::vector<std::string> resolving{binding.name};
      const SlotArgs slots = call_args_by_slot(*call);
      std::vector<std::vector<UnboundRef>> own_positional;
      std::map<std::string, std::vector<UnboundRef>> own_named;
      for (const auto* argument : slots.positional) {
        own_positional.push_back(collect_unbound_refs(argument->value, scope, resolving, true));
        save_argument_bindings(argument->value, scope);
      }
      for (const auto& [name, argument] : slots.named) {
        own_named[name] = collect_unbound_refs(argument->value, scope, resolving, true);
        save_argument_bindings(argument->value, scope);
      }
      Partial partial;
      partial.call = *call;
      capture_literals(partial.call, scope);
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
      if (scope.draws) {
        const auto* def = scope.registry->resolve(partial.call.name, partial.call.name_space
            ? std::vector<std::string>{*partial.call.name_space} : scope.search);
        if (def) {
          auto& draws = *scope.draws;
          const auto op = draw_key_effect_name(def->name_space + "." + def->function);
          const auto name = partial.draw ? partial.draw->name : draws.next(op);
          partial.draw = HeldDraw{draws.let_key(binding.name, true), op, written_id(*call).value_or(name)};
          count_saved_arguments(*call, scope);
        }
      }
      mark_let_ids(partial.call);
      scope.bindings.insert_or_assign(binding.name, std::move(partial));
      return;
    }
  } else {
    const auto& value = std::get<Value>(binding.value);
    // Check cycles before copying a callable or reporting an unassigned name.
    value_refs = collect_unbound_refs(value, scope, {binding.name}, true);
    if (auto alias = alias_binding(value, scope); alias.has_value()) {
      if (auto* partial = std::get_if<Partial>(&*alias)) {
        // An alias of a partial resolves the partial's own argument refs under
        // the new name, so an indirect cycle is refused at declaration time.
        std::vector<std::string> resolving{binding.name, value.identifier_value().name};
        Partial resolved = std::move(*partial);
        if (resolved.draw && resolved.draw->chosen) {
          scope.draws->let_key(binding.name, true);
          resolved.draw->chosen = false;
        }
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
        unassigned_variable(name, value.loc);
      }
    }
  }
  LazyValue lazy{binding.value, std::nullopt, std::nullopt, std::move(value_refs), {}, false};
  if (auto* value = std::get_if<Value>(&lazy.expression)) {
    if (value->kind == Value::Kind::identifier) {
      if (const auto* target = bound_chain_binding(*value, scope)) {
        *value = std::get<Value>(target->expression);
        lazy.captured_bindings = target->captured_bindings;
      }
    } else if (value->kind == Value::Kind::chain) {
      lazy.captured_bindings = std::make_shared<BindingEnv>(BindingEnv{scope.bindings});
    }
    if (scope.draws) scope.draws->let_key(binding.name, value->kind == Value::Kind::chain);
    capture_literals(*value, scope);
    mark_let_ids(*value);
  } else {
    auto& call = std::get<Call>(lazy.expression);
    lazy.unbound_refs = collect_unbound_refs(call, scope, {binding.name}, true);
    if (scope.draws) scope.draws->let_key(binding.name, false);
    capture_literals(call, scope);
    mark_let_ids(call);
  }
  scope.bindings.insert_or_assign(binding.name, std::move(lazy));
}

// The CPU DSL draws independently by key, with unsigned arithmetic throughout.
std::uint32_t seed_draw(std::uint32_t seed, std::string_view key) {
  const auto mix = [](std::uint32_t value) {
    value += 0x9e3779b9U;
    value = (value ^ (value >> 16)) * 0x21f0aaadU;
    value = (value ^ (value >> 15)) * 0x735a2d97U;
    return value ^ (value >> 15);
  };
  std::uint32_t hash = 0x811c9dc5U;
  for (unsigned char byte : key) hash = (hash ^ byte) * 0x01000193U;
  return mix(mix(seed) ^ hash);
}

bool is_seed_parameter(const effects::EffectDefinition& definition,
                       const effects::ParameterDefinition& param) {
  for (const auto& [key, value] : param.raw) {
    if (key == "inheritsSeed" && value.kind == effects::ValueKind::boolean) return value.boolean;
  }
  // Older snapshots predate the inheritsSeed field (CPU random.js).
  return param.inherits_seed || param.name == "seed" ||
         (definition.id == "points/life" && param.name == "matrixSeed") ||
         (definition.id == "classicNoisedeck/splat" && param.name == "speckSeed");
}

void inherit_seeds(graph::EffectStep& step, const effects::EffectDefinition& definition,
                   std::uint32_t seed, const std::string& key) {
  for (const auto& param : definition.parameters) {
    if (!is_seed_parameter(definition, param) ||
        std::find(step.explicit_params.begin(), step.explicit_params.end(), param.name) != step.explicit_params.end() ||
        !param.min || !param.max || param.min->kind != effects::ValueKind::number ||
        param.max->kind != effects::ValueKind::number ||
        !std::isfinite(param.min->number) || !std::isfinite(param.max->number)) continue;
    const auto [low, high] = std::minmax({std::ceil(param.min->number), std::floor(param.max->number)});
    if (low < std::numeric_limits<std::int32_t>::min() || high > std::numeric_limits<std::int32_t>::max()) {
      throw DslError("Inherited seed bounds must fit a signed 32-bit integer", step.loc);
    }
    const auto range = static_cast<std::int64_t>(high) - static_cast<std::int64_t>(low) + 1;
    const auto name = draw_key_param_name(definition.name_space + "." + definition.function, param.name);
    const auto draw = seed_draw(seed, key + "/" + name + "/inherit");
    const auto value = PlanValue::number_value(low + draw % range);
    const auto binding = std::find_if(step.params.begin(), step.params.end(),
                                      [&](const auto& item) { return item.name == param.name; });
    if (binding == step.params.end()) step.params.push_back({param.name, value});
    else binding->value = value;
    step.inherited_seeds.push_back(param.name);
  }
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

  // When a program declares `shaders 1*` against a manifest-backed registry
  // (or an explicit host LegacyEditionProvider), resolve an isolated authentic
  // 1.x edition without mutating the caller's 2.x registry. Fail closed with
  // ERR_LEGACY_EDITION_UNAVAILABLE if the version is unavailable or incomplete.
  std::optional<effects::EffectRegistry> isolated_legacy_registry;
  std::optional<effects::LegacyEditionBundle> resolved_legacy_bundle;
  const effects::EffectRegistry* active_registry = &registry;
  if (program.shaders.has_value() && !options.legacy_1x &&
      (options.legacy_edition_provider || registry.manifest_backed())) {
    const auto parsed = graph::parse_shaders_pragma(program.shaders->value);
    if (!parsed.has_value()) {
      throw DslError(
          std::string(effects::kErrLegacyEditionUnavailable) +
              ": invalid legacy shader edition '" + program.shaders->value + "'",
          program.shaders->loc, std::string(effects::kErrLegacyEditionUnavailable));
    }
    if (options.legacy_edition_provider) {
      resolved_legacy_bundle =
          options.legacy_edition_provider(parsed->version, parsed->path_segment);
    } else {
      resolved_legacy_bundle = effects::resolve_bundled_legacy_edition(parsed->version);
    }
    if (!resolved_legacy_bundle.has_value()) {
      throw DslError(
          std::string(effects::kErrLegacyEditionUnavailable) +
              ": legacy shader edition '" + parsed->version + "' (" +
              parsed->path_segment + ") is unavailable",
          program.shaders->loc, std::string(effects::kErrLegacyEditionUnavailable));
    }
    std::string reason;
    if (!effects::validate_legacy_edition_bundle(*resolved_legacy_bundle, &reason)) {
      throw DslError(
          std::string(effects::kErrLegacyEditionUnavailable) +
              ": legacy shader edition '" + parsed->version + "' is incomplete (" +
              reason + ")",
          program.shaders->loc, std::string(effects::kErrLegacyEditionUnavailable));
    }
    isolated_legacy_registry.emplace(*resolved_legacy_bundle->catalog);
    // Overlay any custom non-catalog definitions registered on the caller's registry.
    for (const auto* def : registry.list()) {
      if (def != nullptr &&
          isolated_legacy_registry->get(def->name_space, def->function) == nullptr) {
        isolated_legacy_registry->register_effect(*def);
      }
    }
    active_registry = &(*isolated_legacy_registry);
  }

  ExecutionPlan plan;
  Scope scope;
  scope.registry = active_registry;
  scope.search = program.search;
  scope.plan = &plan;
  scope.legacy_1x_oracle = options.legacy_1x;
  if (program.seed && !program.shaders && !options.legacy_1x) {
    auto& draws = scope.draws.emplace();
    draws.seed = program.seed->value;
    for (const auto& chain : program.chains) draws.reserve_ids(chain);
    for (const auto& binding : program.bindings) {
      if (const auto* call = std::get_if<Call>(&binding.value)) draws.reserve_ids(*call);
      else if (const auto& value = std::get<Value>(binding.value); value.kind == Value::Kind::chain) {
        draws.reserve_ids(value.chain());
      }
    }
  }
  std::size_t next_binding = 0;
  const auto declare_through = [&](std::size_t chain_index) {
    while (next_binding < program.bindings.size() && program.bindings[next_binding].plan_index <= chain_index) {
      declare_binding(program.bindings[next_binding++], scope);
    }
  };

  plan.search = program.search;
  if (program.shaders.has_value()) {
    plan.shaders_pragma = program.shaders->value;
  }
  if (resolved_legacy_bundle.has_value()) {
    plan.legacy_edition = resolved_legacy_bundle->version;
    plan.legacy_catalog = resolved_legacy_bundle->catalog;
    plan.legacy_routes = resolved_legacy_bundle->routes;
    plan.legacy_routes_mrt = resolved_legacy_bundle->routes_mrt;
  }
  plan.require_executable = options.require_executable;
  const auto& provenance = active_registry->provenance();
  plan.provenance.kind = active_registry->manifest_backed() ? "manifest" : "custom";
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
    plan.chains.push_back(compile_chain(program.chains[chain_index], scope, false));
    scope.pending_names.clear();
  }
  declare_through(std::numeric_limits<std::size_t>::max());
  SurfaceReference last_written;
  for (const auto& chain : plan.chains) {
    for (const auto& step : chain.steps) if (const auto* write = std::get_if<graph::WriteStep>(&step)) last_written = write->surface;
  }
  plan.render_surface = program.render.has_value()
                           ? SurfaceReference::named(program.render->name, program.render->index, program.render->loc)
                           : last_written;
  if (plan.render_surface.kind == SurfaceReference::Kind::none) throw DslError("No render surface specified and no write() found - add render(oN) or write(oN)", program.loc);
  plan.executable = !scope.have_unavailable;
  if (options.require_executable && !plan.executable) {
    for (const auto& admission : plan.availability) {
      if (admission.status != graph::AvailabilityStatus::compatible && admission.status != graph::AvailabilityStatus::scatter) throw DslError(availability_text(admission), scope.first_unavailable);
    }
  }
  // Settle duplicate `_id:` entries after compilation in first-occurrence
  // group order: inline chains compile while resolving arguments before their
  // enclosing step, so every step after the first claimant keeps `id_duplicate`
  // set and emits an S010 warning.
  std::vector<std::string> element_id_order;
  std::map<std::string, std::vector<graph::CompiledStep*>> element_id_groups;
  std::function<void(ExecutionChain&)> collect_element_ids = [&](ExecutionChain& chain) {
    for (auto& compiled : chain.steps) {
      if (auto* effect = std::get_if<graph::EffectStep>(&compiled)) {
        for (auto& inline_arg : effect->inline_chains) {
          collect_element_ids(inline_arg.chain);
        }
      }
      const std::optional<std::string>* step_id = std::visit(
          [](const auto& item) -> const std::optional<std::string>* { return &item.id; },
          compiled);
      if (step_id->has_value()) {
        auto [it, inserted] = element_id_groups.emplace(**step_id, std::vector<graph::CompiledStep*>{});
        if (inserted) element_id_order.push_back(**step_id);
        it->second.push_back(&compiled);
      }
    }
  };
  for (auto& chain : plan.chains) {
    collect_element_ids(chain);
  }
  for (const auto& id : element_id_order) {
    const auto& records = element_id_groups.at(id);
    for (std::size_t index = 1; index < records.size(); ++index) {
      std::visit([](auto& item) { item.id_duplicate = true; }, *records[index]);
      scope.diagnostics.push_back(Diagnostic{
          "S010", "warning",
          "Duplicate _id: \"" + id + "\": another element, compiled before this one, keeps it"});
    }
  }

  plan.diagnostics = std::move(scope.diagnostics);
  plan.media_steps.clear();
  std::size_t next_step_index = 0;
  std::function<void(ExecutionChain&)> assign_media_steps = [&](ExecutionChain& chain) {
    for (auto& compiled : chain.steps) {
      if (auto* effect = std::get_if<graph::EffectStep>(&compiled)) {
        for (auto& inline_arg : effect->inline_chains) {
          assign_media_steps(inline_arg.chain);
        }
        const std::size_t step_index = next_step_index++;
        effect->step_index = step_index;
        effect->state_key.reset();
        effect->media_texture_id.reset();
        if (effect->snapshot_index >= plan.effects.size()) continue;
        const auto& def = plan.effects[effect->snapshot_index].definition;
        const std::string op = def.name_space + "." + def.function;
        if (effect->id.has_value() && !effect->id_duplicate) {
          effect->state_key = graph::element_state_key(*effect->id, op);
        }
        if (def.external_texture.has_value() && !def.external_texture->empty()) {
          const auto& ext_tex = *def.external_texture;
          const std::string media_texture_id = effect->state_key.has_value()
              ? (*effect->state_key + "_" + ext_tex)
              : (ext_tex + "_step_" + std::to_string(step_index));
          effect->media_texture_id = media_texture_id;
          graph::MediaStep entry;
          entry.step_index = step_index;
          entry.op = op;
          entry.texture_id = media_texture_id;
          entry.external_texture = ext_tex;
          if (effect->state_key.has_value()) {
            entry.state_key = effect->state_key;
            entry.id = effect->id;
          }
          plan.media_steps.push_back(std::move(entry));
        }
      } else {
        ++next_step_index;
      }
    }
  };
  for (auto& chain : plan.chains) {
    assign_media_steps(chain);
  }
  plan.provenance.plan_payload_sha256 = graph::detail::plan_payload_sha256(plan);
  return plan;
}

}  // namespace noisemaker::dsl

namespace noisemaker::graph {

bool is_valid_shaders_pragma(std::string_view version) noexcept {
  if (version.empty() || version[0] != '1') return false;
  std::size_t pos = 1;
  int parts = 1;
  while (pos < version.size()) {
    if (version[pos] != '.' || parts >= 3) return false;
    ++pos;
    if (pos >= version.size()) return false;
    if (version[pos] == '0') {
      ++pos;
      if (pos < version.size() && version[pos] != '.') return false;
    } else if (version[pos] >= '1' && version[pos] <= '9') {
      while (pos < version.size() && version[pos] >= '0' && version[pos] <= '9') ++pos;
    } else {
      return false;
    }
    ++parts;
  }
  return true;
}

bool is_legacy_1x_edition(const ExecutionPlan& plan) noexcept {
  return plan.shaders_pragma.has_value() && is_valid_shaders_pragma(*plan.shaders_pragma);
}

std::optional<ParsedShadersPragma> parse_shaders_pragma(std::string_view version) {
  if (!is_valid_shaders_pragma(version)) return std::nullopt;
  std::size_t dots = 0;
  for (char ch : version) {
    if (ch == '.') ++dots;
  }
  ParsedShadersPragma parsed;
  parsed.version = std::string(version);
  parsed.precision = dots == 0 ? "major" : (dots == 1 ? "minor" : "patch");
  parsed.path_segment = "/" + parsed.version + "/";
  return parsed;
}

std::string element_state_key(std::string_view id, std::string_view op) {
  return "id_" + std::string(id) + "@" + std::string(op);
}

bool is_starter_definition(const effects::EffectDefinition& definition) noexcept {
  if (const auto declared = detail::declared_starter(definition)) return *declared;
  if (definition.kind == "generator" || definition.domain == "volume-generator") return true;
  if (definition.kind == "filter" || definition.domain == "volume-filter" ||
      definition.domain == "volume-renderer" || definition.domain == "loop-begin" ||
      definition.domain == "loop-end") {
    return false;
  }
  for (const auto& pass : definition.passes) {
    for (const auto& input : pass.inputs) {
      if (input.second == "inputTex") return false;
    }
  }
  return true;
}

std::vector<StepStateScope> resolve_state_scopes(const ExecutionPlan& plan) {
  std::vector<StepStateScope> result;
  const bool legacy1x = is_legacy_1x_edition(plan);
  const auto is_owner_role = [](std::string_view role) {
    return role == "owner" || role == "writer" || role == "host-filled";
  };
  const auto find_group_resource = [](const effects::EffectDefinition& def,
                                      std::string_view tex_name)
      -> const effects::CooperatingGroupDefinition* {
    for (const auto& entry : def.cooperating_groups) {
      for (const auto& [res_name, res_role] : entry.resources) {
        if (res_name == tex_name) return &entry;
      }
    }
    return nullptr;
  };
  const auto collect_global_refs = [](const effects::EffectDefinition& def) {
    std::vector<std::string> refs;
    const auto add = [&](const std::string& name) {
      if (!name.starts_with("global_")) return;
      if (std::find(refs.begin(), refs.end(), name) == refs.end()) refs.push_back(name);
    };
    for (const auto& tex : def.textures) add(tex.name);
    for (const auto& pass : def.passes) {
      for (const auto& [u, name] : pass.inputs) add(name);
      for (const auto& [u, name] : pass.outputs) add(name);
      for (const auto& [u, name] : pass.storage_textures) add(name);
    }
    for (const auto* out : {&def.output_tex, &def.output_tex3d, &def.output_geo,
                            &def.output_xyz, &def.output_velocity, &def.output_rgba}) {
      if (out->has_value()) add(**out);
    }
    return refs;
  };

  for (std::size_t chain_index = 0; chain_index < plan.chains.size(); ++chain_index) {
    const auto& chain = plan.chains[chain_index];
    const std::string chain_scope = "chain_" + std::to_string(chain_index);
    // Pre-scan non-particle cooperating groups for owner identity keying.
    struct GroupScope {
      std::string scope;
      bool has_owner = false;
    };
    std::map<std::string, GroupScope> group_scopes;
    if (!legacy1x) {
      for (std::size_t step_index = 0; step_index < chain.steps.size(); ++step_index) {
        const auto* step = std::get_if<EffectStep>(&chain.steps[step_index]);
        if (!step || step->snapshot_index >= plan.effects.size()) continue;
        const auto& def = plan.effects[step->snapshot_index].definition;
        const std::string op = def.name_space + "." + def.function;
        const bool keyed = step->id.has_value() && !step->id_duplicate;
        const std::optional<std::string> el_key =
            keyed ? std::optional<std::string>(element_state_key(*step->id, op))
                  : std::nullopt;
        for (const auto& entry : def.cooperating_groups) {
          if (entry.group == "particles") continue;
          const bool owner = is_owner_role(entry.role);
          auto it = group_scopes.find(entry.group);
          if (it == group_scopes.end()) {
            group_scopes.emplace(
                entry.group, GroupScope{(owner && el_key.has_value()) ? *el_key : chain_scope, owner});
          } else if (owner && !it->second.has_owner) {
            if (el_key.has_value()) it->second.scope = *el_key;
            it->second.has_owner = true;
          }
        }
      }
    }

    std::string current_particle_scope;
    std::map<std::string, std::size_t> seen_private_globals;
    std::set<std::string> seen_legacy_effects;

    for (std::size_t step_index = 0; step_index < chain.steps.size(); ++step_index) {
      const auto* step = std::get_if<EffectStep>(&chain.steps[step_index]);
      if (!step || step->snapshot_index >= plan.effects.size()) continue;
      const auto& def = plan.effects[step->snapshot_index].definition;
      const std::string op = def.name_space + "." + def.function;
      const std::string node_id = "node_" + std::to_string(step->step_index.value_or(step_index));
      const bool keyed = step->id.has_value() && !step->id_duplicate;
      const std::optional<std::string> el_key =
          keyed ? std::optional<std::string>(element_state_key(*step->id, op))
                : std::nullopt;
      const std::string state_id = el_key.value_or(chain_scope + "_" + node_id);
      const std::string legacy_scope_id =
          el_key.value_or(seen_legacy_effects.contains(def.id) ? (chain_scope + "_" + node_id) : chain_scope);
      if (legacy1x) seen_legacy_effects.insert(def.id);
      const bool creates_particles = std::any_of(
          def.textures.begin(), def.textures.end(),
          [](const auto& t) { return t.name == "global_xyz"; });
      if (creates_particles) {
        current_particle_scope = el_key.value_or(chain_scope + "_" + node_id);
      }

      StepStateScope scope_entry;
      scope_entry.chain_index = chain_index;
      scope_entry.step_index = step_index;
      scope_entry.effect_id = def.id;
      scope_entry.op = op;
      scope_entry.identity = keyed ? step->id : std::nullopt;
      scope_entry.element_key = el_key;

      const auto private_scope_for = [&](const std::string& tex_name) -> std::string {
        if (el_key.has_value()) return *el_key;
        auto [it, inserted] = seen_private_globals.emplace(tex_name, step_index);
        if (inserted || it->second == step_index) return chain_scope;
        return chain_scope + "_" + node_id;
      };

      for (const auto& tex_name : collect_global_refs(def)) {
        if (legacy1x) {
          scope_entry.own_state.emplace_back(tex_name, tex_name + "_" + legacy_scope_id);
          continue;
        }
        const auto* group_decl = find_group_resource(def, tex_name);
        if (group_decl != nullptr) {
          if (group_decl->group == "particles") {
            const std::string scope_id =
                current_particle_scope.empty() ? private_scope_for(tex_name) : current_particle_scope;
            const std::string virtual_id = tex_name + "_" + scope_id;
            const bool is_owner =
                group_decl->role == "owner" || creates_particles || current_particle_scope.empty();
            if (is_owner) scope_entry.own_state.emplace_back(tex_name, virtual_id);
            else scope_entry.shared_state.emplace_back(tex_name, virtual_id);
          } else {
            const auto it = group_scopes.find(group_decl->group);
            const std::string scope_id = it != group_scopes.end() ? it->second.scope : chain_scope;
            const std::string virtual_id = tex_name + "_" + scope_id;
            if (is_owner_role(group_decl->role)) scope_entry.own_state.emplace_back(tex_name, virtual_id);
            else scope_entry.shared_state.emplace_back(tex_name, virtual_id);
          }
          continue;
        }
        const std::string virtual_id = tex_name + "_" + private_scope_for(tex_name);
        scope_entry.own_state.emplace_back(tex_name, virtual_id);
      }
      (void)state_id;
      result.push_back(std::move(scope_entry));
    }
  }
  return result;
}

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
    for (const auto& chain : plan.chains) if (!valid_chain(chain)) return false;
    return !plan.provenance.plan_payload_sha256.empty() && plan.provenance.plan_payload_sha256 == detail::plan_payload_sha256(plan);
  } catch (...) {
    return false;
  }
}

}  // namespace noisemaker::graph
