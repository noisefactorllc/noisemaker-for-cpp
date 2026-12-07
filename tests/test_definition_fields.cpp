#include "test_harness.hpp"

#include "noisemaker/effects/registry.hpp"

#include <stdexcept>
#include <string>

namespace {

using noisemaker::effects::CooperatingGroupDefinition;
using noisemaker::effects::EffectDefinition;
using noisemaker::effects::EffectRegistry;
using noisemaker::effects::ParameterDefinition;
using noisemaker::effects::PassDefinition;
using noisemaker::effects::Value;

EffectDefinition base_effect() {
  EffectDefinition def;
  def.id = "fixture/meta";
  def.name_space = "fixture";
  def.function = "meta";
  def.kind = "filter";
  def.domain = "image";
  PassDefinition pass;
  pass.name = "main";
  pass.program = "meta";
  pass.inputs = {{"inputTex", "inputTex"}};
  pass.outputs = {{"fragColor", "outputTex"}};
  def.passes.push_back(pass);
  return def;
}

}  // namespace

TEST(effect_registry_retains_2x_definition_fields_and_portable_v2_metadata) {
  auto def = base_effect();
  def.portable_format = "noisemaker-portable-effect";
  def.portable_version = 2;
  def.tiling = "overlap";
  def.tiling_reason = "3x3 neighborhood";
  def.sampling_radius = Value::number_value(4.0);
  def.loop_level = "exact";
  def.includes = {"shared/hash.glsl"};
  def.cooperating_groups = {
      CooperatingGroupDefinition{"particles", "reader", {{"global_xyz", "read"}}},
  };
  ParameterDefinition tex;
  tex.name = "heightTex";
  tex.type = "surface";
  tex.default_value = Value::string_value("none");
  tex.unset = "chain";
  tex.ui_category = "input";
  tex.display_order = 1;
  def.parameters.push_back(tex);

  ParameterDefinition seed;
  seed.name = "jitterSeed";
  seed.type = "int";
  seed.default_value = Value::number_value(1.0);
  seed.inherits_seed = true;
  def.parameters.push_back(seed);

  EffectRegistry registry({def});
  const auto* stored = registry.get("fixture", "meta");
  REQUIRE(stored != nullptr);
  REQUIRE(stored->portable_format == "noisemaker-portable-effect");
  REQUIRE(stored->portable_version == 2);
  REQUIRE(stored->tiling == "overlap");
  REQUIRE(stored->tiling_reason == "3x3 neighborhood");
  REQUIRE(stored->sampling_radius.has_value() && stored->sampling_radius->number == 4.0);
  REQUIRE(stored->loop_level == "exact");
  REQUIRE(stored->includes.size() == 1U && stored->includes[0] == "shared/hash.glsl");
  REQUIRE(stored->cooperating_groups.size() == 1U);
  REQUIRE(stored->parameters[0].unset == "chain");
  REQUIRE(stored->parameters[0].ui_category == "input");
  REQUIRE(stored->parameters[0].display_order == 1);
  REQUIRE(stored->parameters[1].inherits_seed);
}

TEST(effect_registry_fails_closed_on_unsupported_portable_format_version) {
  REQUIRE(noisemaker::effects::kMaxSupportedPortableVersion == 2);
  {
    auto def = base_effect();
    def.portable_format = "noisemaker-portable-effect";
    def.portable_version = 3;
    REQUIRE_THROWS_AS(EffectRegistry({def}), std::invalid_argument);
  }
  {
    auto def = base_effect();
    def.portable_format = "noisemaker-portable-effect";
    def.portable_version = 1;
    REQUIRE_THROWS_AS(EffectRegistry({def}), std::invalid_argument);
  }
  {
    auto def = base_effect();
    def.portable_format = "noisemaker-portable-effect";
    REQUIRE_THROWS_AS(EffectRegistry({def}), std::invalid_argument);
  }
  {
    auto def = base_effect();
    def.portable_format = "unknown-portable-format";
    def.portable_version = 2;
    REQUIRE_THROWS_AS(EffectRegistry({def}), std::invalid_argument);
  }
  {
    auto def = base_effect();
    def.raw = {{"formatVersion", Value::number_value(3.0)}};
    REQUIRE_THROWS_AS(EffectRegistry({def}), std::invalid_argument);
  }
  {
    auto def = base_effect();
    def.raw = {
        {"format", Value::string_value("noisemaker-portable-effect")},
        {"version", Value::number_value(3.0)},
    };
    REQUIRE_THROWS_AS(EffectRegistry({def}), std::invalid_argument);
  }
}

TEST(effect_registry_validates_tiling_loop_level_unset_and_cooperating_groups) {
  {
    auto def = base_effect();
    def.tiling = "invalid";
    REQUIRE_THROWS_AS(EffectRegistry({def}), std::invalid_argument);
  }
  {
    auto def = base_effect();
    def.loop_level = "approximate";
    REQUIRE_THROWS_AS(EffectRegistry({def}), std::invalid_argument);
  }
  {
    auto def = base_effect();
    ParameterDefinition f;
    f.name = "amount";
    f.type = "float";
    f.unset = "chain";
    def.parameters.push_back(f);
    REQUIRE_THROWS_AS(EffectRegistry({def}), std::invalid_argument);
  }
  {
    auto def = base_effect();
    ParameterDefinition s;
    s.name = "blendTex";
    s.type = "surface";
    s.unset = "repeat";
    def.parameters.push_back(s);
    REQUIRE_THROWS_AS(EffectRegistry({def}), std::invalid_argument);
  }
  {
    auto def = base_effect();
    def.cooperating_groups = {
        CooperatingGroupDefinition{"particles", "admin", {{"global_xyz", "read"}}},
    };
    REQUIRE_THROWS_AS(EffectRegistry({def}), std::invalid_argument);
  }
  {
    auto def = base_effect();
    def.cooperating_groups = {
        CooperatingGroupDefinition{"particles", "reader", {{"global_xyz", "execute"}}},
    };
    REQUIRE_THROWS_AS(EffectRegistry({def}), std::invalid_argument);
  }
}
