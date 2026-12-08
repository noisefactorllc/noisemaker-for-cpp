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
  REQUIRE(!stored->tiling_reason.has_value());
  REQUIRE(stored->sampling_radius.has_value() && stored->sampling_radius->number == 4.0);
  REQUIRE(stored->loop_level == "exact");
  REQUIRE(stored->includes.size() == 1U && stored->includes[0] == "shared/hash.glsl");
  REQUIRE(stored->cooperating_groups.size() == 1U);
  REQUIRE(stored->parameters[0].unset == "chain");
  REQUIRE(stored->parameters[0].ui_category == "input");
  REQUIRE(stored->parameters[0].display_order == 1);
  REQUIRE(stored->parameters[1].inherits_seed);

  auto none_def = base_effect();
  none_def.id = "fixture/stateful";
  none_def.function = "stateful";
  none_def.tiling = "none";
  none_def.tiling_reason = "persistent simulation state";
  EffectRegistry none_reg({none_def});
  const auto* none_stored = none_reg.get("fixture", "stateful");
  REQUIRE(none_stored != nullptr);
  REQUIRE(none_stored->tiling == "none");
  REQUIRE(none_stored->tiling_reason == "persistent simulation state");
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
  // Authoritative samplingRadius expressions + state/history contradictions.
  {
    auto def = base_effect();
    ParameterDefinition rad;
    rad.name = "radius";
    rad.type = "float";
    rad.default_value = Value::number_value(2.0);
    def.parameters.push_back(rad);
    def.tiling = "overlap";
    def.sampling_radius = Value::object_value({
        {"max", Value::array_value({
                    Value::object_value({{"px", Value::number_value(4.0)}, {"renderScale", Value::boolean_value(true)}}),
                    Value::object_value({{"param", Value::string_value("radius")},
                                         {"scale", Value::number_value(2.0)},
                                         {"min", Value::number_value(0.0)},
                                         {"max", Value::number_value(32.0)},
                                         {"abs", Value::boolean_value(true)}}),
                })},
    });
    EffectRegistry reg({def});
    REQUIRE(reg.get("fixture", "meta") != nullptr);
  }
  {
    auto def = base_effect();
    def.tiling = "overlap";
    def.tiling_reason = "not allowed";
    def.sampling_radius = Value::number_value(2.0);
    REQUIRE_THROWS_AS(EffectRegistry({def}), std::invalid_argument);
  }
  {
    auto def = base_effect();
    def.tiling = "overlap";
    def.sampling_radius = Value::object_value({{"px", Value::number_value(2.0)}, {"param", Value::string_value("r")}});
    REQUIRE_THROWS_AS(EffectRegistry({def}), std::invalid_argument);
  }
  {
    auto def = base_effect();
    def.tiling = "overlap";
    ParameterDefinition rad;
    rad.name = "radius";
    rad.type = "float";
    rad.default_value = Value::number_value(2.0);
    def.parameters.push_back(rad);
    def.sampling_radius = Value::object_value({{"param", Value::string_value("missing")}});
    REQUIRE_THROWS_AS(EffectRegistry({def}), std::invalid_argument);
  }
  {
    auto def = base_effect();
    def.tiling = "none";
    def.tiling_reason = "   ";
    REQUIRE_THROWS_AS(EffectRegistry({def}), std::invalid_argument);
  }
  {
    auto def = base_effect();
    def.tiling = "exact";
    def.passes[0].inputs.push_back({"prev", "feedback"});
    REQUIRE_THROWS_AS(EffectRegistry({def}), std::invalid_argument);
  }
  {
    auto def = base_effect();
    def.tiling = "exact";
    def.passes[0].draw_mode = "points";
    REQUIRE_THROWS_AS(EffectRegistry({def}), std::invalid_argument);
  }
  {
    auto def = base_effect();
    def.tiling = "exact";
    noisemaker::effects::TextureDefinition st;
    st.name = "stateTex";
    st.raw = {{"persistent", Value::boolean_value(true)}};
    def.textures.push_back(st);
    REQUIRE_THROWS_AS(EffectRegistry({def}), std::invalid_argument);
  }
  // Uncleared partial viewport writing internal buffer -> implicit destination read.
  {
    auto def = base_effect();
    def.tiling = "exact";
    noisemaker::effects::TextureDefinition buf;
    buf.name = "_buf";
    buf.width.kind = noisemaker::effects::DimensionKind::screen;
    buf.height.kind = noisemaker::effects::DimensionKind::screen;
    def.textures.push_back(buf);
    PassDefinition part;
    part.name = "part";
    part.program = "part";
    part.viewport = Value::object_value({
        {"x", Value::number_value(0.0)},
        {"y", Value::number_value(0.0)},
        {"width", Value::number_value(64.0)},
        {"height", Value::number_value(64.0)},
    });
    part.inputs = {{"inputTex", "inputTex"}};
    part.outputs = {{"fragColor", "_buf"}};
    PassDefinition show;
    show.name = "show";
    show.program = "show";
    show.inputs = {{"b", "_buf"}};
    show.outputs = {{"fragColor", "outputTex"}};
    def.passes = {part, show};
    REQUIRE_THROWS_AS(EffectRegistry({def}), std::invalid_argument);

    // Stateless control: cleared partial viewport is accepted.
    def.passes[0].raw.push_back({"clear", Value::boolean_value(true)});
    EffectRegistry cleared_reg({def});
    REQUIRE(cleared_reg.get("fixture", "meta") != nullptr);
  }
  // Stateless control: full-target volume-atlas viewport covering its output texture is accepted.
  {
    auto def = base_effect();
    def.tiling = "exact";
    ParameterDefinition vs;
    vs.name = "volumeSize";
    vs.type = "int";
    vs.default_value = Value::number_value(64.0);
    def.parameters.push_back(vs);
    noisemaker::effects::TextureDefinition vol;
    vol.name = "volumeCache";
    vol.width.kind = noisemaker::effects::DimensionKind::parameter;
    vol.width.parameter = "volumeSize";
    vol.height.kind = noisemaker::effects::DimensionKind::power;
    vol.height.parameter = "volumeSize";
    vol.height.power = 2;
    def.textures.push_back(vol);
    PassDefinition gen;
    gen.name = "gen";
    gen.program = "gen";
    gen.viewport = Value::object_value({
        {"x", Value::number_value(0.0)},
        {"y", Value::number_value(0.0)},
        {"width", Value::object_value({{"param", Value::string_value("volumeSize")}})},
        {"height", Value::object_value({{"param", Value::string_value("volumeSize")}, {"power", Value::number_value(2.0)}})},
    });
    gen.outputs = {{"fragColor", "volumeCache"}};
    def.passes = {gen};
    EffectRegistry full_vol_reg({def});
    REQUIRE(full_vol_reg.get("fixture", "meta") != nullptr);
  }
}
