#include "test_harness.hpp"

#include "noisemaker/dsl/compiler.hpp"
#include "noisemaker/dsl/error.hpp"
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

TEST(moved_composite_preserves_the_cpu_distance_width_for_rgba_input) {
  const noisemaker::Renderer renderer;
  noisemaker::RenderOptions opts;
  opts.width = 9U;
  opts.height = 7U;
  opts.time = 0.375;
  opts.seed = 13.0;
  const auto digest = [&](const std::string& color) {
    const auto bytes = renderer.render(
        "search synth, mixer\nsolid(color: #0000ff).write(o1)\n"
        "solid(color: #ff0000).composite(blendTex: read(o1), inputColor: " +
        color + ", blendMode: 1).write(o0)\nrender(o0)\n", opts).to_rgba8();
    return noisemaker::graph::detail::sha256(
        std::string_view(reinterpret_cast<const char*>(bytes.data()), bytes.size()));
  };
  REQUIRE(digest("#ff0000") == "17600fe5add7b4f9fcff029fd7c12cfbfb6494257494fd3f9a3c98a0b7684c83");
  REQUIRE(digest("#ff0000ff") == "22cd3693908b523d591db753d0c9c20fd0d2c53725eeb9c7e38e3add6eca4cdd");
}

TEST(moved_effects_require_current_ids_and_preserve_archived_names) {
  // Canonical CPU 38b5fe10, rendered with the current namespace and input.
  struct Case {
    std::string name;
    std::string target;
    std::string rgba8;
  };
  const Case cases[] = {
      {"cellRefract", "filter", "6cc3be9f0d696c8d86234eea9e5299aed4637b8a886abe4d2fc33f15596faffe"},
      {"kaleido", "filter", "1218bcd59c8198ff28024aa719e3a08d42e41e3a8835b72a1ef4e284fd5e18a4"},
      {"refract", "filter", "e9e6446105eb74aca25fdc62f126e656b2c67ce0f38891aad9f2e24febfbaf78"},
      {"coalesce", "mixer", "a75d80131283bd90755d37a8641817851004b5ad143f4e93d2a41af96b36be9b"},
      {"composite", "mixer", "a75d80131283bd90755d37a8641817851004b5ad143f4e93d2a41af96b36be9b"},
  };
  noisemaker::Renderer renderer;
  noisemaker::RenderOptions opts;
  opts.width = 9U;
  opts.height = 7U;
  opts.time = 0.375;
  opts.seed = 13.0;
  for (const auto& item : cases) {
    const bool mixer = item.target == "mixer";
    const auto program = [&](bool old, bool legacy) {
      std::string source = "search synth, ";
      source += old ? "classicNoisedeck\n" : item.target + "\n";
      if (legacy) source += "shaders 1\n";
      if (mixer) source += "perlin(seed: 17).write(o1)\n";
      source += "perlin(seed: 7)." + item.name + "(";
      if (mixer) source += old ? "tex: read(o1)" : "blendTex: read(o1)";
      return source + ").write(o0)\nrender(o0)\n";
    };
    bool refused = false;
    try {
      static_cast<void>(renderer.compile(program(true, false)));
    } catch (const noisemaker::dsl::DslError& error) {
      REQUIRE(error.code == "S001");
      refused = true;
    }
    REQUIRE(refused);
    const auto current = renderer.compile(program(false, false));
    const auto& step = std::get<EffectStep>(current.chains.back().steps.at(1));
    REQUIRE(step.effect.id == item.target + "/" + item.name);
    const auto bytes = renderer.render(current, opts).to_rgba8();
    REQUIRE(noisemaker::graph::detail::sha256(
        std::string_view(reinterpret_cast<const char*>(bytes.data()), bytes.size())) == item.rgba8);
    const auto archived = renderer.compile(program(true, true));
    REQUIRE(std::get<EffectStep>(archived.chains.back().steps.at(1)).effect.id ==
            "classicNoisedeck/" + item.name);
    REQUIRE(renderer.render(archived, opts).to_rgba8() == bytes);
  }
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
      "noise(seed: 2).pointsEmit(stateSize: x64).flow(fieldTex: read(o1), iterationCount: 1).pointsRender().write(o0)\n"
      "render(o0)\n",
      opts).to_rgba8();
  const auto canonical_bytes = renderer.render(
      "search synth, render, points\n"
      "noise(seed: 1).write(o1)\n"
      "noise(seed: 2).pointsEmit(stateSize: x64).flow(heightTex: read(o1), iterationCount: 1).pointsRender().write(o0)\n"
      "render(o0)\n",
      opts).to_rgba8();
  REQUIRE(alias_bytes == canonical_bytes);
}
