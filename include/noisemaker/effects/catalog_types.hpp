#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace noisemaker::effects {

enum class ValueKind { null_value, boolean, number, string, array, object };

// Object entries use this complete element type instead of
// std::pair<std::string, Value>. A std::vector<std::pair<std::string, Value>>
// member inside Value is uncompilable under clang with libstdc++: instantiating
// the pair's default constructor evaluates __is_implicitly_default_constructible<Value>,
// whose SFINAE temporary destroys a Value, instantiating ~Value -> ~vector<pair>
// -> _Vector_base's pointer arithmetic on the still-incomplete pair type
// (GCC escapes through a compiler-builtin shortcut clang does not take). The
// factory bodies stay out-of-line until ObjectEntry is complete; first/second
// keep every existing element access working.
//
// ObjectVector keeps the published pair-vector API surface: Value::object is
// still assignable from and convertible to
// std::vector<std::pair<std::string, Value>>, and ObjectEntry converts to and
// from that pair, so downstream clients that pass or assign the member as a
// pair vector keep compiling. Its member-function bodies are defined after
// ObjectEntry/Value are complete.
struct ObjectEntry;
struct Value;

// The member container keeps Value::object assignable from and convertible to
// std::vector<std::pair<std::string, Value>> so downstream pair-vector code
// keeps compiling. It must be defined (declarations only) before Value, whose
// member needs the complete class; the bodies live after ObjectEntry/Value are
// complete because they convert entries and pairs.
class ObjectVector : public std::vector<ObjectEntry> {
 public:
  using std::vector<ObjectEntry>::vector;
  ObjectVector() = default;
  ObjectVector(std::vector<ObjectEntry> value);
  ObjectVector(std::vector<std::pair<std::string, Value>> value);
  ObjectVector& operator=(std::vector<ObjectEntry> value);
  ObjectVector& operator=(std::vector<std::pair<std::string, Value>> value);
  operator std::vector<std::pair<std::string, Value>>() const;
};

struct Value {
  ValueKind kind = ValueKind::null_value;
  bool boolean = false;
  double number = 0.0;
  std::string string;
  std::vector<Value> array;
  ObjectVector object;

  static Value null();
  static Value boolean_value(bool value);
  static Value number_value(double value);
  static Value string_value(std::string value);
  static Value array_value(std::vector<Value> value);
  static Value object_value(std::vector<std::pair<std::string, Value>> value);
};

struct ObjectEntry {
  std::string first;
  Value second;
  ObjectEntry() = default;
  ObjectEntry(std::string key, Value value) : first(std::move(key)), second(std::move(value)) {}
  ObjectEntry(const std::pair<std::string, Value>& entry) : first(entry.first), second(entry.second) {}
  template <typename Key, typename EntryValue,
            typename = std::enable_if_t<std::is_convertible_v<const Key&, std::string> &&
                                        std::is_convertible_v<EntryValue&&, Value>>>
  ObjectEntry(std::pair<Key, EntryValue> entry) : first(std::move(entry.first)), second(std::move(entry.second)) {}
  operator std::pair<std::string, Value>() const { return {first, second}; }
};

inline ObjectVector::ObjectVector(std::vector<ObjectEntry> value) {
  std::vector<ObjectEntry>::operator=(std::move(value));
}

inline ObjectVector::ObjectVector(std::vector<std::pair<std::string, Value>> value) {
  reserve(value.size());
  for (auto& item : value) emplace_back(item.first, std::move(item.second));
}

inline ObjectVector& ObjectVector::operator=(std::vector<ObjectEntry> value) {
  std::vector<ObjectEntry>::operator=(std::move(value));
  return *this;
}

inline ObjectVector& ObjectVector::operator=(std::vector<std::pair<std::string, Value>> value) {
  std::vector<ObjectEntry> converted;
  converted.reserve(value.size());
  for (auto& item : value) converted.emplace_back(item.first, std::move(item.second));
  return *this = std::move(converted);
}

inline ObjectVector::operator std::vector<std::pair<std::string, Value>>() const {
  std::vector<std::pair<std::string, Value>> result;
  result.reserve(size());
  for (const auto& entry : *this) result.emplace_back(entry.first, entry.second);
  return result;
}

inline Value Value::null() { return {}; }
inline Value Value::boolean_value(bool value) { Value result; result.kind = ValueKind::boolean; result.boolean = value; return result; }
inline Value Value::number_value(double value) { Value result; result.kind = ValueKind::number; result.number = value; return result; }
inline Value Value::string_value(std::string value) { Value result; result.kind = ValueKind::string; result.string = std::move(value); return result; }
inline Value Value::array_value(std::vector<Value> value) { Value result; result.kind = ValueKind::array; result.array = std::move(value); return result; }
inline Value Value::object_value(std::vector<std::pair<std::string, Value>> value) {
  Value result;
  result.kind = ValueKind::object;
  result.object.reserve(value.size());
  for (auto& item : value) result.object.push_back(ObjectEntry{std::move(item.first), std::move(item.second)});
  return result;
}

enum class DimensionKind { input, screen, literal, parameter, parameter_default, power, screen_division, resolution, unknown };

struct DimensionExpression {
  DimensionKind kind = DimensionKind::unknown;
  std::string parameter;
  std::string input_override;
  double literal = 0.0;
  double default_value = 0.0;
  int power = 1;
  Value raw = Value::null();
};

inline constexpr int kMaxSupportedPortableVersion = 2;

struct ParameterDefinition {
  std::string name;
  std::string type;
  std::optional<Value> default_value;
  std::optional<std::string> define;
  std::optional<std::string> uniform;
  std::optional<Value> zero;
  std::vector<std::pair<std::string, Value>> enum_values;
  std::optional<std::string> enum_name;
  std::vector<std::pair<std::string, Value>> choices;
  std::optional<Value> min;
  std::optional<Value> max;
  std::optional<std::string> texture;
  std::optional<std::string> color_mode_uniform;
  bool cpu_only = false;
  std::vector<std::pair<std::string, Value>> raw;
  std::optional<std::string> unset;
  std::optional<std::string> ui_category;
  std::optional<int> display_order;
  bool inherits_seed = false;
};

struct TextureDefinition {
  std::string name;
  DimensionExpression width;
  DimensionExpression height;
  std::optional<std::string> format;
  std::vector<std::pair<std::string, Value>> raw;
};

enum class BlendKind { boolean, factors };

struct BlendDefinition {
  BlendKind kind = BlendKind::boolean;
  bool enabled = false;
  std::array<std::string, 2> factors{};
};

struct PassDefinition {
  std::string name;
  std::string program;
  std::vector<std::pair<std::string, std::string>> inputs;
  std::vector<std::pair<std::string, std::string>> outputs;
  std::vector<std::pair<std::string, Value>> uniforms;
  std::optional<Value> count;
  std::optional<Value> repeat;
  std::optional<Value> conditions;
  std::optional<Value> viewport;
  std::optional<BlendDefinition> blend;
  std::optional<std::string> draw_mode;
  std::optional<Value> draw_buffers;
  std::optional<std::string> type;
  std::optional<Value> defines;
  std::vector<std::pair<std::string, Value>> raw;
  std::vector<std::pair<std::string, std::string>> storage_textures;
};

struct CooperatingGroupDefinition {
  std::string group;
  std::string role;
  std::vector<std::pair<std::string, std::string>> resources;
};

struct EffectDefinition {
  std::string id;
  std::string directory_name;
  std::string name;
  std::string name_space;
  std::string function;
  std::string kind;
  std::string domain;
  std::vector<std::string> tags;
  std::string description;
  std::vector<std::pair<std::string, std::string>> parameter_aliases;
  std::vector<ParameterDefinition> parameters;
  std::vector<PassDefinition> passes;
  std::vector<TextureDefinition> textures;
  std::optional<std::string> external_texture;
  std::optional<std::string> output_tex3d;
  std::optional<std::string> output_geo;
  std::optional<std::string> output_xyz;
  std::optional<std::string> output_velocity;
  std::optional<std::string> output_rgba;
  bool iterated = false;
  std::optional<std::string> loop_role;
  std::vector<std::pair<std::string, Value>> raw;
  std::optional<std::string> output_tex;
  std::vector<CooperatingGroupDefinition> cooperating_groups;
  std::optional<std::string> tiling;
  std::optional<std::string> tiling_reason;
  std::optional<Value> sampling_radius;
  std::optional<std::string> loop_level;
  std::optional<std::string> portable_format;
  std::optional<int> portable_version;
  std::vector<std::string> includes;
};

struct ProgramCompatibility {
  // One binding's projection of a multi-bound canonical row: the pass that
  // binds the program plus that pass's own ordered output routes. The
  // program-level facts stay on the row.
  struct BindingOutputs {
    std::size_t pass_index = 0;
    std::string pass_name;
    std::vector<std::tuple<std::size_t, std::string, std::string, std::string>> outputs;
  };
  std::string effect_id;
  std::string program;
  std::string program_key;
  std::string status;
  std::vector<std::pair<std::string, std::string>> reasons;
  std::optional<std::string> canonical_factory;
  std::optional<std::string> source_sha256;
  std::optional<std::string> semantic_sha256;
  std::vector<BindingOutputs> binding_outputs;
  std::vector<std::pair<std::string, Value>> raw;
};

struct AuthorityPassMetadata {
  std::string name;
  std::vector<std::pair<std::string, std::string>> inputs;
  std::vector<std::pair<std::string, std::string>> outputs;
  std::vector<std::pair<std::string, Value>> uniforms;
  Value blend = Value::boolean_value(false);
  Value repeat = Value::null();
  std::optional<Value> defines;
  std::optional<Value> viewport;
};

struct ReferencePassCompatibility {
  std::string effect_id;
  std::size_t pass_index = 0;
  std::string pass_name;
  std::string program_key;
  std::string status;
  std::vector<std::pair<std::string, std::string>> reasons;
  AuthorityPassMetadata authority_pass;
};

struct CompatibilityBindingEvidence {
  std::string name;
  std::string type;
  std::string cpp_type;
  std::string source;
  std::string source_name;
  std::string resource;
};

struct CompatibilityOutputEvidence {
  std::size_t slot = 0;
  std::string physical_name;
  std::string logical_route;
  std::string cpp_type;
};

struct ScatterCompatibility {
  std::string program_key;
  std::string adapter;
  std::string registry;
  std::string draw_mode;
  std::string dimensionality;
  std::string count;
  std::string input_texture;
  std::string destination_mutation;
  bool blend = false;
  std::vector<CompatibilityBindingEvidence> uniforms;
  std::vector<CompatibilityOutputEvidence> outputs;
  std::vector<std::pair<std::string, std::string>> reasons;
};

struct CatalogCounts {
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
};

struct CatalogProvenance {
  std::string schema;
  std::string backend_schema;
  std::string corpus_revision;
  std::string cpu_behavioral_lock;
  std::size_t cpu_behavioral_file_count = 0;
  std::string cpu_revision;
  std::string source_lock_sha256;
  std::string cpu_package_sha256;
  std::string cpu_package_lock_sha256;
  std::string cpu_source_lock_sha256;
  std::string upstream_revision;
  std::string upstream_package_sha256;
  std::string upstream_package_lock_sha256;
  std::size_t backend_fragment_rows = 0;
  std::size_t backend_unique_fragment_keys = 0;
  std::size_t backend_raw_exact = 0;
  std::size_t backend_semantic_exact = 0;
  // SHA-256 of generated C++ bytes with this field's string value replaced by
  // an empty placeholder. This is intentionally non-self-referential.
  std::string generated_payload_sha256;
  std::string normalized_record_stream_sha256;
  std::string compatibility_sha256;
  std::string upstream_tree;
  std::string first_effect_id;
  std::string last_effect_id;
  CatalogCounts counts;
};

}  // namespace noisemaker::effects
