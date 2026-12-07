#include "test_harness.hpp"

#include "noisemaker/dsl/compiler.hpp"
#include "noisemaker/dsl/migration.hpp"
#include "noisemaker/effects/registry.hpp"
#include "noisemaker/renderer.hpp"

#include <string>
#include <utility>
#include <vector>

namespace {

using noisemaker::effects::EffectDefinition;
using noisemaker::effects::EffectRegistry;
using noisemaker::effects::ParameterDefinition;
using noisemaker::effects::PassDefinition;
using noisemaker::effects::Value;
using noisemaker::graph::EffectStep;
using noisemaker::graph::PlanValue;

const PlanValue& param_of(const EffectStep& step, std::string_view name) {
  for (const auto& binding : step.params) {
    if (binding.name == name) return binding.value;
  }
  throw std::runtime_error("missing param");
}

}  // namespace

TEST(migration_entries_cover_moved_effects_renamed_inputs_and_draw_keys) {
  REQUIRE(noisemaker::dsl::kAliasEolDate == "2028-06-01");
  REQUIRE(noisemaker::dsl::kMigrationRevision == 5);
  REQUIRE(noisemaker::dsl::migration_entries().size() == 55U);

  // Moved effect IDs (both slash and dotted forms)
  REQUIRE(noisemaker::dsl::moved_effect_target("classicNoisedeck/cellRefract") == "filter/cellRefract");
  REQUIRE(noisemaker::dsl::moved_effect_target("classicNoisedeck/coalesce") == "mixer/coalesce");
  REQUIRE(noisemaker::dsl::moved_effect_target("classicNoisedeck/composite") == "mixer/composite");
  REQUIRE(noisemaker::dsl::moved_effect_target("classicNoisedeck/kaleido") == "filter/kaleido");
  REQUIRE(noisemaker::dsl::moved_effect_target("classicNoisedeck/refract") == "filter/refract");
  REQUIRE(noisemaker::dsl::moved_effect_target("classicNoisedeck.kaleido") == "filter.kaleido");
  REQUIRE(!noisemaker::dsl::moved_effect_target("synth/noise").has_value());

  // Draw keys preserve original op and input names across renames
  REQUIRE(noisemaker::dsl::draw_key_effect_name("filter.kaleido") == "classicNoisedeck.kaleido");
  REQUIRE(noisemaker::dsl::draw_key_effect_name("mixer.coalesce") == "classicNoisedeck.coalesce");
  REQUIRE(noisemaker::dsl::draw_key_effect_name("synth.noise") == "synth.noise");

  REQUIRE(noisemaker::dsl::draw_key_param_name("filter.lighting", "heightTex") == "heightMap");
  REQUIRE(noisemaker::dsl::draw_key_param_name("mixer.blendMode", "blendTex") == "tex");
  REQUIRE(noisemaker::dsl::draw_key_param_name("mixer.coalesce", "blendTex") == "tex");
  REQUIRE(noisemaker::dsl::draw_key_param_name("mixer.distortion", "displacementTex") == "tex");
  REQUIRE(noisemaker::dsl::draw_key_param_name("mixer.focusBlur", "depthTex") == "tex");
  REQUIRE(noisemaker::dsl::draw_key_param_name("mixer.mashup", "baseTex") == "source");
  REQUIRE(noisemaker::dsl::draw_key_param_name("mixer.mashup", "layer7Tex") == "layer7_tex");
  REQUIRE(noisemaker::dsl::draw_key_param_name("render.pointsBillboardRender", "spriteTex") == "tex");
  REQUIRE(noisemaker::dsl::draw_key_param_name("synth.cellularAutomata", "seedTex") == "tex");
  REQUIRE(noisemaker::dsl::draw_key_param_name("synth.navierStokes", "forceTex") == "tex");
  REQUIRE(noisemaker::dsl::draw_key_param_name("synth.remap", "zone0Tex") == "zone0_tex");
  REQUIRE(noisemaker::dsl::draw_key_param_name("synth3d.cellularAutomata3d", "seedVol") == "source");
  REQUIRE(noisemaker::dsl::draw_key_param_name("synth3d.cellularAutomata3d", "seedGeo") == "geoSource");
  REQUIRE(noisemaker::dsl::draw_key_param_name("synth3d.heightmap3d", "colorTex") == "tex");

  // Alias lookup helper returns the renamed inputs for a target effect
  const auto ca3d_aliases = noisemaker::dsl::renamed_input_aliases_for("synth3d/cellularAutomata3d");
  REQUIRE(ca3d_aliases.size() == 2U);
  REQUIRE(ca3d_aliases[0].first == "source" && ca3d_aliases[0].second == "seedVol");
  REQUIRE(ca3d_aliases[1].first == "geoSource" && ca3d_aliases[1].second == "seedGeo");
}

TEST(deprecated_input_aliases_compile_identically_to_canonical_names) {
  EffectDefinition src;
  src.id = "fixture/solid";
  src.name_space = "fixture";
  src.function = "solid";
  src.kind = "generator";
  src.domain = "image";
  src.passes.push_back({"main", "solid", {}, {{"fragColor", "outputTex"}}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}});

  EffectDefinition mix;
  mix.id = "mixer/blendMode";
  mix.name_space = "mixer";
  mix.function = "blendMode";
  mix.kind = "mixer";
  mix.domain = "image";
  mix.parameter_aliases = noisemaker::dsl::renamed_input_aliases_for("mixer/blendMode");
  ParameterDefinition blend_tex;
  blend_tex.name = "blendTex";
  blend_tex.type = "surface";
  blend_tex.default_value = Value::string_value("none");
  mix.parameters.push_back(blend_tex);
  mix.passes.push_back({"main", "blend", {{"inputTex", "inputTex"}, {"blendTex", "blendTex"}}, {{"fragColor", "outputTex"}}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}});

  EffectRegistry registry({src, mix});

  const auto plan_old = noisemaker::dsl::compile(
      "search fixture, mixer\nsolid().write(o1)\nsolid().blendMode(tex: read(o1)).write(o0)\n",
      registry);
  const auto plan_new = noisemaker::dsl::compile(
      "search fixture, mixer\nsolid().write(o1)\nsolid().blendMode(blendTex: read(o1)).write(o0)\n",
      registry);
  const auto& step_old = std::get<EffectStep>(plan_old.chains[1].steps[1]);
  const auto& step_new = std::get<EffectStep>(plan_new.chains[1].steps[1]);
  REQUIRE(param_of(step_old, "blendTex").surface.name == "o1");
  REQUIRE(param_of(step_new, "blendTex").surface.name == "o1");
  REQUIRE(step_old.explicit_params == std::vector<std::string>({"blendTex"}));
  REQUIRE(step_new.explicit_params == std::vector<std::string>({"blendTex"}));

  // Canonical name wins when both old and new names are supplied.
  const auto plan_both = noisemaker::dsl::compile(
      "search fixture, mixer\n"
      "solid().write(o1)\n"
      "solid().write(o2)\n"
      "solid().blendMode(tex: read(o1), blendTex: read(o2)).write(o0)\n",
      registry);
  const auto& step_both = std::get<EffectStep>(plan_both.chains[2].steps[1]);
  REQUIRE(param_of(step_both, "blendTex").surface.name == "o2");
}

TEST(catalog_alias_renders_byte_identically_to_canonical_input_name) {
  const noisemaker::Renderer renderer;
  noisemaker::RenderOptions opts;
  opts.width = 8U;
  opts.height = 8U;
  opts.time = 0.25;
  opts.seed = 1.0;
  // points/flow already carries alias `fieldTex -> heightTex` in the live catalog.
  const auto alias_bytes = renderer.render(
      "search synth, render, points\n"
      "noise(seed: 1).write(o1)\n"
      "solid(color: #808080).pointsEmit(stateSize: x64).flow(fieldTex: read(o1), iterationCount: 1).pointsRender().write(o0)\n"
      "render(o0)\n",
      opts).to_rgba8();
  const auto canonical_bytes = renderer.render(
      "search synth, render, points\n"
      "noise(seed: 1).write(o1)\n"
      "solid(color: #808080).pointsEmit(stateSize: x64).flow(heightTex: read(o1), iterationCount: 1).pointsRender().write(o0)\n"
      "render(o0)\n",
      opts).to_rgba8();
  REQUIRE(alias_bytes == canonical_bytes);
}
