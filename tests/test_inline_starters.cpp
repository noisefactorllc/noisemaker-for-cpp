#include "test_harness.hpp"

#include "noisemaker/dsl/compiler.hpp"
#include "noisemaker/effects/registry.hpp"
#include "noisemaker/graph/execution_plan.hpp"
#include "noisemaker/renderer.hpp"

#include <string>
#include <vector>

namespace {

using noisemaker::RenderOptions;
using noisemaker::Renderer;
using noisemaker::dsl::DslError;
using noisemaker::effects::EffectDefinition;
using noisemaker::effects::EffectRegistry;
using noisemaker::effects::ParameterDefinition;
using noisemaker::effects::PassDefinition;
using noisemaker::effects::Value;
using noisemaker::graph::EffectStep;
using noisemaker::graph::PlanValue;
using noisemaker::graph::SurfaceReference;

const PlanValue& param_of(const EffectStep& step, std::string_view name) {
  for (const auto& binding : step.params) {
    if (binding.name == name) return binding.value;
  }
  throw std::runtime_error("missing param");
}

RenderOptions small_opts() {
  RenderOptions opts;
  opts.width = 8U;
  opts.height = 8U;
  opts.time = 0.25;
  opts.seed = 1.0;
  return opts;
}

}  // namespace

TEST(channel_combine_honors_the_explicit_nonstarter_even_with_no_pipeline_sampler) {
  const auto plan = Renderer{}.compile(
      "search synth, mixer\n"
      "solid().channelCombine().write(o0)\nrender(o0)\n");
  const auto& step = std::get<EffectStep>(plan.chains.at(0).steps.at(1));
  const auto& definition = plan.effects.at(step.snapshot_index).definition;
  REQUIRE(definition.id == "mixer/channelCombine");
  REQUIRE(!step.inline_starter);
  REQUIRE(!noisemaker::graph::is_starter_definition(definition));
  auto inferred = definition;
  std::erase_if(inferred.raw, [](const auto& item) { return item.first == "starter"; });
  REQUIRE(noisemaker::graph::is_starter_definition(inferred));
}

TEST(inline_starter_without_unset_matching_input_replaces_chain_image) {
  const Renderer renderer;
  const auto opts = small_opts();
  const auto inline_img = renderer.render(
      "search synth\n"
      "solid(color: #ff0000).solid(color: #00ff00).write(o0)\n"
      "render(o0)\n",
      opts).to_rgba8();
  const auto solo_img = renderer.render(
      "search synth\n"
      "solid(color: #00ff00).write(o0)\n"
      "render(o0)\n",
      opts).to_rgba8();
  REQUIRE(inline_img == solo_img);
}

TEST(shaders_1x_pragma_still_rejects_inline_starters_with_s005) {
  const Renderer renderer;
  bool threw = false;
  try {
    (void)renderer.compile(
        "search synth\n"
        "shaders 1\n"
        "solid(color: #ff0000).solid(color: #00ff00).write(o0)\n");
  } catch (const DslError& error) {
    threw = true;
    REQUIRE(error.code.has_value() && *error.code == "S005");
  }
  REQUIRE(threw);
}

TEST(inline_starter_binds_first_unset_surface_input_and_preserves_authored_inputs) {
  const Renderer renderer;
  const auto opts = small_opts();
  // cellularAutomata has a `seedTex` surface input (default none).
  // Inline after solid(#ff0000) binds `seedTex` to the received chain image.
  const auto plan = renderer.compile(
      "search synth\n"
      "solid(color: #ff0000).cellularAutomata(zoom: x8).write(o0)\n");
  REQUIRE(noisemaker::graph::validate_execution_plan(plan));
  const auto& step = std::get<EffectStep>(plan.chains[0].steps[1]);
  REQUIRE(step.inline_starter);
  REQUIRE(step.authored_inputs.empty());
  const auto& tex = param_of(step, "seedTex");
  REQUIRE(tex.kind == PlanValue::Kind::surface && tex.surface.kind == SurfaceReference::Kind::input);

  const auto inline_bytes = renderer.render(
      "search synth\n"
      "solid(color: #ff0000).cellularAutomata(zoom: x8).write(o0)\n"
      "render(o0)\n",
      opts).to_rgba8();
  const auto explicit_bytes = renderer.render(
      "search synth\n"
      "solid(color: #ff0000).write(o1)\n"
      "cellularAutomata(zoom: x8, tex: read(o1)).write(o0)\n"
      "render(o0)\n",
      opts).to_rgba8();
  REQUIRE(inline_bytes == explicit_bytes);

  // Authored surface input is NEVER overwritten by the received chain image.
  const auto authored_bytes = renderer.render(
      "search synth\n"
      "solid(color: #ff0000).write(o1)\n"
      "solid(color: #0000ff).cellularAutomata(zoom: x8, tex: read(o1)).write(o0)\n"
      "render(o0)\n",
      opts).to_rgba8();
  REQUIRE(authored_bytes == explicit_bytes);
}

TEST(inline_starter_binds_first_unset_input_in_definition_order_for_surface_volume_and_geometry) {
  EffectDefinition src2d;
  src2d.id = "fixture/src2d";
  src2d.name_space = "fixture";
  src2d.function = "src2d";
  src2d.kind = "generator";
  src2d.domain = "image";
  src2d.passes.push_back({"main", "src2d", {}, {{"color", "outputTex"}}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}});

  EffectDefinition multi = src2d;
  multi.id = "fixture/multi";
  multi.function = "multi";
  multi.passes[0].program = "multi";
  ParameterDefinition first_tex;
  first_tex.name = "firstTex";
  first_tex.type = "surface";
  first_tex.default_value = Value::null();
  ParameterDefinition second_tex;
  second_tex.name = "secondTex";
  second_tex.type = "surface";
  second_tex.default_value = Value::null();
  multi.parameters = {first_tex, second_tex};

  EffectDefinition vol_src;
  vol_src.id = "fixture/volSrc";
  vol_src.name_space = "fixture";
  vol_src.function = "volSrc";
  vol_src.kind = "generator";
  vol_src.domain = "volume-generator";
  vol_src.passes.push_back({"main", "volSrc", {}, {{"vol", "outputTex3d"}}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}});

  EffectDefinition vol_consumer = vol_src;
  vol_consumer.id = "fixture/volNext";
  vol_consumer.function = "volNext";
  vol_consumer.passes[0].program = "volNext";
  ParameterDefinition seed_vol;
  seed_vol.name = "seedVol";
  seed_vol.type = "volume";
  seed_vol.default_value = Value::string_value("none");
  ParameterDefinition seed_geo;
  seed_geo.name = "seedGeo";
  seed_geo.type = "geometry";
  seed_geo.default_value = Value::string_value("none");
  vol_consumer.parameters = {seed_vol, seed_geo};

  EffectRegistry registry({src2d, multi, vol_src, vol_consumer});

  // Neither authored -> firstTex gets input, secondTex stays null
  {
    const auto plan = noisemaker::dsl::compile(
        "search fixture\nsrc2d().multi().write(o0)\n", registry);
    const auto& step = std::get<EffectStep>(plan.chains[0].steps[1]);
    REQUIRE(step.inline_starter);
    REQUIRE(param_of(step, "firstTex").kind == PlanValue::Kind::surface);
    REQUIRE(param_of(step, "firstTex").surface.kind == SurfaceReference::Kind::input);
    REQUIRE(param_of(step, "secondTex").kind == PlanValue::Kind::null_value);
  }
  // firstTex authored -> firstTex preserved, secondTex gets input
  {
    const auto plan = noisemaker::dsl::compile(
        "search fixture\nsrc2d().write(o1)\nsrc2d().multi(firstTex: read(o1)).write(o0)\n", registry);
    const auto& step = std::get<EffectStep>(plan.chains[1].steps[1]);
    REQUIRE(step.inline_starter);
    REQUIRE(step.authored_inputs.size() == 1U && step.authored_inputs[0] == "firstTex");
    REQUIRE(param_of(step, "firstTex").surface.kind == SurfaceReference::Kind::named);
    REQUIRE(param_of(step, "firstTex").surface.name == "o1");
    REQUIRE(param_of(step, "secondTex").kind == PlanValue::Kind::surface);
    REQUIRE(param_of(step, "secondTex").surface.kind == SurfaceReference::Kind::input);
  }
  // Volume inline starter binds first unset volume and geometry inputs
  {
    const auto plan = noisemaker::dsl::compile(
        "search fixture\nvolSrc().volNext().write3d(vol0, geo0)\nrender(o0)\n", registry);
    const auto& step = std::get<EffectStep>(plan.chains[0].steps[1]);
    REQUIRE(step.inline_starter);
    REQUIRE(param_of(step, "seedVol").kind == PlanValue::Kind::string);
    REQUIRE(param_of(step, "seedVol").string == "inputTex3d");
    REQUIRE(param_of(step, "seedGeo").kind == PlanValue::Kind::string);
    REQUIRE(param_of(step, "seedGeo").string == "inputGeo");
  }
}

TEST(inline_volume_solid_output) {
  const Renderer renderer;
  const auto opts = small_opts();
  const auto plan = renderer.compile(
      "search synth, synth3d\n"
      "noise3d(volumeSize: x16).solid(color: #00ff00).write(o0)\n"
      "render(o0)\n");
  REQUIRE(plan.render_surface.name == "o0");
  const auto& solid = std::get<EffectStep>(plan.chains.at(0).steps.at(1));
  REQUIRE(solid.effect.id == "synth/solid");
  REQUIRE(solid.inline_starter);

  const auto pixels = renderer.render(plan, opts).to_rgba8();
  const auto expected = renderer.render(
      "search synth\nsolid(color: #00ff00).write(o0)\nrender(o0)\n", opts).to_rgba8();
  REQUIRE(pixels.size() == opts.width * opts.height * 4U);
  REQUIRE(pixels == expected);
}
