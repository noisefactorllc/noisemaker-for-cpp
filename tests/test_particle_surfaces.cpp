#include "test_harness.hpp"

#include "noisemaker/dsl/compiler.hpp"
#include "noisemaker/effects/registry.hpp"
#include "noisemaker/graph/execution_plan.hpp"

#include <string>
#include <vector>

namespace {

using noisemaker::effects::CooperatingGroupDefinition;
using noisemaker::effects::EffectDefinition;
using noisemaker::effects::EffectRegistry;
using noisemaker::effects::ParameterDefinition;
using noisemaker::effects::PassDefinition;
using noisemaker::effects::TextureDefinition;
using noisemaker::effects::Value;
using noisemaker::graph::EffectStep;
using noisemaker::graph::PlanValue;
using noisemaker::graph::SurfaceReference;

ParameterDefinition surface_param(const std::string& name, const std::string& flag_uniform) {
  ParameterDefinition p;
  p.name = name;
  p.type = "surface";
  p.default_value = Value::string_value("none");
  p.color_mode_uniform = flag_uniform;
  return p;
}

EffectRegistry particle_registry() {
  EffectDefinition src;
  src.id = "synth/solid";
  src.name_space = "synth";
  src.function = "solid";
  src.kind = "generator";
  src.domain = "image";
  src.passes.push_back({"main", "solid", {}, {{"fragColor", "outputTex"}}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}});

  EffectDefinition emit;
  emit.id = "render/pointsEmit";
  emit.name_space = "render";
  emit.function = "pointsEmit";
  emit.kind = "filter";
  emit.domain = "image";
  emit.parameters = {
      surface_param("heightTex", "fieldActive"),
      surface_param("diffuseTex", "diffuseActive"),
  };
  emit.textures = {
      TextureDefinition{"global_xyz", {}, {}, std::string("rgba32f"), {}},
      TextureDefinition{"global_vel", {}, {}, std::string("rgba32f"), {}},
      TextureDefinition{"global_rgba", {}, {}, std::string("rgba8"), {}},
  };
  emit.cooperating_groups = {
      CooperatingGroupDefinition{"particles", "owner",
                                 {{"global_xyz", "write"}, {"global_vel", "write"}, {"global_rgba", "write"}}},
  };
  emit.passes.push_back({"init", "init", {{"inputTex", "inputTex"}}, {{"outXYZ", "global_xyz"}}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}});

  EffectDefinition flow;
  flow.id = "points/flow";
  flow.name_space = "points";
  flow.function = "flow";
  flow.kind = "filter";
  flow.domain = "image";
  flow.parameters = {
      surface_param("heightTex", "fieldActive"),
      surface_param("diffuseTex", "diffuseActive"),
  };
  flow.cooperating_groups = {
      CooperatingGroupDefinition{"particles", "reader-writer",
                                 {{"global_xyz", "read-write"}, {"global_vel", "read-write"}, {"global_rgba", "read-write"}}},
  };
  flow.passes.push_back({"agent", "agent", {{"inputTex", "inputTex"}, {"heightTex", "heightTex"}, {"diffuseTex", "diffuseTex"}}, {{"fragColor", "outputTex"}}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}});

  EffectDefinition flock = flow;
  flock.id = "points/flock";
  flock.function = "flock";
  flock.passes[0].program = "flock";

  return EffectRegistry({src, emit, flow, flock});
}

const PlanValue& param_of(const EffectStep& step, std::string_view name) {
  for (const auto& binding : step.params) {
    if (binding.name == name) return binding.value;
  }
  throw std::runtime_error("missing param");
}

}  // namespace

TEST(points_emit_forwards_height_and_diffuse_surfaces_to_downstream_behaviors) {
  const auto registry = particle_registry();
  const auto plan = noisemaker::dsl::compile(
      "search synth, render, points\n"
      "solid().write(o1)\n"
      "solid().write(o2)\n"
      "solid().pointsEmit(heightTex: read(o1), diffuseTex: read(o2)).flow().flock().write(o0)\n",
      registry);
  REQUIRE(noisemaker::graph::validate_execution_plan(plan));
  const auto& flow = std::get<EffectStep>(plan.chains[2].steps[2]);
  const auto& flock = std::get<EffectStep>(plan.chains[2].steps[3]);
  REQUIRE(param_of(flow, "heightTex").kind == PlanValue::Kind::surface);
  REQUIRE(param_of(flow, "heightTex").surface.name == "o1");
  REQUIRE(param_of(flow, "diffuseTex").kind == PlanValue::Kind::surface);
  REQUIRE(param_of(flow, "diffuseTex").surface.name == "o2");
  REQUIRE(param_of(flock, "heightTex").kind == PlanValue::Kind::surface);
  REQUIRE(param_of(flock, "heightTex").surface.name == "o1");
  REQUIRE(param_of(flock, "diffuseTex").kind == PlanValue::Kind::surface);
  REQUIRE(param_of(flock, "diffuseTex").surface.name == "o2");
}

TEST(particle_behavior_local_override_is_isolated_from_later_behaviors) {
  const auto registry = particle_registry();
  // Local named override on flow() must not leak to flock().
  {
    const auto plan = noisemaker::dsl::compile(
        "search synth, render, points\n"
        "solid().write(o1)\n"
        "solid().write(o3)\n"
        "solid().pointsEmit(heightTex: read(o1)).flow(heightTex: read(o3)).flock().write(o0)\n",
        registry);
    const auto& flow = std::get<EffectStep>(plan.chains[2].steps[2]);
    const auto& flock = std::get<EffectStep>(plan.chains[2].steps[3]);
    REQUIRE(param_of(flow, "heightTex").surface.name == "o3");
    REQUIRE(param_of(flock, "heightTex").surface.name == "o1");
  }
  // Local explicit `none` override on flow() disables only flow(), not flock().
  {
    const auto plan = noisemaker::dsl::compile(
        "search synth, render, points\n"
        "solid().write(o1)\n"
        "solid().pointsEmit(heightTex: read(o1)).flow(heightTex: none).flock().write(o0)\n",
        registry);
    const auto& flow = std::get<EffectStep>(plan.chains[1].steps[2]);
    const auto& flock = std::get<EffectStep>(plan.chains[1].steps[3]);
    REQUIRE(param_of(flow, "heightTex").kind == PlanValue::Kind::null_value);
    REQUIRE(param_of(flock, "heightTex").kind == PlanValue::Kind::surface);
    REQUIRE(param_of(flock, "heightTex").surface.name == "o1");
  }
}

TEST(second_particle_emitter_resets_forwarded_surfaces) {
  const auto registry = particle_registry();
  const auto plan = noisemaker::dsl::compile(
      "search synth, render, points\n"
      "solid().write(o1)\n"
      "solid().pointsEmit(heightTex: read(o1)).flow().pointsEmit().flock().write(o0)\n",
      registry);
  const auto& first_flow = std::get<EffectStep>(plan.chains[1].steps[2]);
  const auto& second_flock = std::get<EffectStep>(plan.chains[1].steps[4]);
  REQUIRE(param_of(first_flow, "heightTex").kind == PlanValue::Kind::surface);
  REQUIRE(param_of(first_flow, "heightTex").surface.name == "o1");
  REQUIRE(param_of(second_flock, "heightTex").kind == PlanValue::Kind::null_value);
  REQUIRE(param_of(second_flock, "diffuseTex").kind == PlanValue::Kind::null_value);
}

TEST(points_emit_chain_argument_surface_forwards_to_downstream_behaviors) {
  const auto registry = particle_registry();
  const auto plan = noisemaker::dsl::compile(
      "search synth, render, points\n"
      "solid().pointsEmit(heightTex: solid()).flow().write(o0)\n",
      registry);
  const auto& emit = std::get<EffectStep>(plan.chains[0].steps[1]);
  const auto& flow = std::get<EffectStep>(plan.chains[0].steps[2]);
  REQUIRE(param_of(emit, "heightTex").kind == PlanValue::Kind::surface);
  REQUIRE(param_of(flow, "heightTex").kind == PlanValue::Kind::surface);
  REQUIRE(param_of(flow, "heightTex").surface.name == param_of(emit, "heightTex").surface.name);
}

TEST(shaders_1x_pragma_disables_points_emit_surface_forwarding) {
  const auto registry = particle_registry();
  const auto plan = noisemaker::dsl::compile(
      "search synth, render, points\n"
      "shaders 1\n"
      "solid().write(o1)\n"
      "solid().pointsEmit(heightTex: read(o1)).flow().write(o0)\n",
      registry);
  const auto& flow = std::get<EffectStep>(plan.chains[1].steps[2]);
  REQUIRE(param_of(flow, "heightTex").kind == PlanValue::Kind::null_value);
}
