#include "test_harness.hpp"
#include "noisemaker/renderer.hpp"
#include "noisemaker/effects/mesh_render_contract.hpp"

#include <algorithm>
#include <functional>
#include <limits>
#include <string>

namespace {
using namespace noisemaker;
using namespace noisemaker::graph;

std::string source(std::string_view call, bool legacy = false) {
  return std::string("search synth, render\n") + (legacy ? "shaders 1\n" : "") + "solid(color: #f00)." + std::string(call) +
         ".write(o0)\nrender(o0)\n";
}

RenderOptions mesh_options() {
  RenderOptions options;
  options.width = 9U;
  options.height = 7U;
  options.mesh_data = MeshData{3U, 1U,
      {-0.8F, -0.7F, 0.0F, 1.0F, 0.7F, -0.6F, 0.4F, 1.0F, -0.1F, 0.9F, -0.2F, 1.0F},
      {0.0F, 0.0F, 1.0F, 0.0F, 0.0F, 0.0F, 1.0F, 0.0F, 0.0F, 0.0F, 1.0F, 0.0F}};
  return options;
}

const EffectStep& mesh_step(const ExecutionPlan& plan) {
  for (const auto& chain : plan.chains) {
    for (const auto& variant : chain.steps) {
      const auto* step = std::get_if<EffectStep>(&variant);
      if (step != nullptr && step->effect.id == "render/meshRender") return *step;
    }
  }
  throw std::logic_error("mesh step missing");
}
}  // namespace

TEST(mesh_whole_pass_graph_matches_current_and_legacy_cpu_captures) {
  // CpuRenderer at 38b5fe10, with the same mesh upload and clear pass.
  struct Capture {
    std::string_view call;
    std::string_view hash;
    bool legacy = false;
  };
  const Capture cases[] = {
      {"meshRender(scale: 0.7, offset: [0.2,0,0], rotation: [0,0,35], meshColor: #fc8)",
       "fe81d5015bb458bb86f323c633f49889b40fc3de29ac90aa7f6b60fd336666b3"},
      {"meshRender()", "e2c6d13dbddf4569a89f441e592978f1d3c0b2c6157fd04857271aa6c64f0884"},
      {"meshRender(scale: 0.7, offsetX: 0.2, rotateZ: 35, meshColor: #fc8)",
       "5fd222fe471d25214f5999fe7ae27a5404655662783544d433015500153f50a7", true},
      {"meshRender(wireframe: wireframe)", "9d3cf2c490412dfb34f726306f4b86f013135db64a8d9b8ca62398865fdab043"},
  };
  Renderer renderer;
  const auto options = mesh_options();
  for (const auto& [call, hash, legacy] : cases) {
    const auto result = renderer.render(source(call, legacy), options);
    const auto bytes = result.to_rgba8();
    REQUIRE(result.pass_count() == 3U);
    REQUIRE(bytes.size() == 9U * 7U * 4U);
    REQUIRE(detail::sha256(std::string_view(reinterpret_cast<const char*>(bytes.data()), bytes.size())) == hash);
    REQUIRE(bytes[0] == 25U);
    REQUIRE(bytes[1] == 25U);
    REQUIRE(bytes[2] == 38U);
    REQUIRE(bytes[3] == 255U);
  }
}

TEST(mesh_whole_pass_route_authentication_rejects_forged_metadata_and_abi) {
  Renderer renderer;
  const auto plan = renderer.compile(source("meshRender()"));
  const auto& step = mesh_step(plan);
  const auto& admission = step.passes[1];
  REQUIRE(admission.route_kind == "whole_pass");
  REQUIRE(authenticate_factory_route(step, admission)->bind == nullptr);
  const std::function<void(PassAdmission&)> mutations[] = {
      [](auto& value) { value.route_kind = "typed_emitter"; },
      [](auto& value) { value.source_sha256[0] = value.source_sha256[0] == '0' ? '1' : '0'; },
      [](auto& value) { value.typed_abi_sha256[0] = value.typed_abi_sha256[0] == '0' ? '1' : '0'; },
      [](auto& value) { std::swap(value.uniforms[0], value.uniforms[1]); },
      [](auto& value) { value.uniforms[0].cpp_type = "glsl::Vec3"; },
      [](auto& value) { std::swap(value.samplers[0], value.samplers[1]); },
      [](auto& value) { value.output_extent.format = "rgba32f"; },
  };
  for (const auto& mutate : mutations) {
    auto forged = admission;
    mutate(forged);
    REQUIRE_THROWS_AS(authenticate_factory_route(step, forged), GraphError);
  }
  const auto& definition = plan.effects[step.snapshot_index].definition;
  REQUIRE_THROWS_AS(bind_factory_route(step, admission, definition, glsl::Bindings{}), GraphError);
}

TEST(mesh_whole_pass_controls_fail_closed_and_missing_mesh_data_draws_the_empty_mesh) {
  Renderer renderer;
  const auto plan = renderer.compile(source("meshRender()"));
  const auto& step = mesh_step(plan);
  const auto& definition = plan.effects[step.snapshot_index].definition;
  const auto options = mesh_options();
  const BindingMaterializationContext context{&options, &definition, 9U, 7U};
  const auto& admission = step.passes[1];
  preflight_pass_abi(step, admission, definition.passes[1], context);
  const std::function<void(effects::PassDefinition&)> mutations[] = {
      [](auto& value) { value.count = effects::Value::string_value("resolution"); },
      [](auto& value) { value.raw.emplace_back("countUniform", effects::Value::string_value("meshScale")); },
      [](auto& value) { value.draw_mode = "fragment"; },
      [](auto& value) { value.blend->enabled = true; },
      [](auto& value) { value.viewport = effects::Value::string_value("screen"); },
  };
  for (const auto& mutate : mutations) {
    auto forged = definition.passes[1];
    mutate(forged);
    REQUIRE_THROWS_AS(preflight_pass_abi(step, admission, forged, context), GraphError);
  }
  // CPU 3cc7a036: with no meshData the authority binds emptyMeshData(), the
  // zero-filled 256x256 mesh, so no triangle draws over the clear pass.
  auto missing = options;
  missing.mesh_data.reset();
  const BindingMaterializationContext empty_context{&missing, &definition, 9U, 7U};
  preflight_pass_abi(step, admission, definition.passes[1], empty_context);
  auto zero = options;
  zero.mesh_data = MeshData{256U, 256U, std::vector<float>(256U * 256U * 4U, 0.0F),
                            std::vector<float>(256U * 256U * 4U, 0.0F)};
  const auto empty = renderer.render(plan, missing);
  const auto explicit_zero = renderer.render(plan, zero);
  REQUIRE(!missing.mesh_data.has_value());
  REQUIRE(std::equal(explicit_zero.surface().data().begin(), explicit_zero.surface().data().end(),
                     empty.surface().data().begin(), empty.surface().data().end()));
  const auto bytes = empty.to_rgba8();
  REQUIRE(empty.pass_count() == 3U);
  REQUIRE(bytes == explicit_zero.to_rgba8());
  for (std::size_t pixel = 0; pixel < 9U * 7U; ++pixel) {
    REQUIRE(bytes[pixel * 4U] == 25U);
    REQUIRE(bytes[pixel * 4U + 1U] == 25U);
    REQUIRE(bytes[pixel * 4U + 2U] == 38U);
    REQUIRE(bytes[pixel * 4U + 3U] == 255U);
  }
  const BindingMaterializationContext invalid_context{nullptr, &definition, 9U, 7U};
  REQUIRE_THROWS_AS(preflight_pass_abi(step, admission, definition.passes[1], invalid_context), GraphError);
}

TEST(mesh_whole_pass_external_mesh_dimensions_and_routes_fail_before_allocation) {
  Renderer renderer;
  const auto plan = renderer.compile(source("meshRender()"));
  const std::pair<std::size_t, std::size_t> dimensions[] = {
      {0U, 1U}, {1U, 0U}, {kMaxSurfacePixels + 1U, 1U},
      {1U, kMaxSurfacePixels + 1U},
      {std::numeric_limits<std::size_t>::max(), 2U},
  };
  for (const auto& [width, height] : dimensions) {
    auto options = mesh_options();
    options.mesh_data->tex_width = width;
    options.mesh_data->tex_height = height;
    try {
      (void)renderer.render(plan, options);
      REQUIRE(false);
    } catch (const GraphError& error) {
      REQUIRE(error.code() == GraphErrorCode::invalid_dimension);
      REQUIRE(error.detail() == "mesh texture dimensions are invalid");
    }
  }
  for (const auto name : {"global_mesh0_positions", "global_mesh0_normals"}) {
    for (const bool seed : {false, true}) {
      for (const bool loaded : {false, true}) {
        auto options = mesh_options();
        if (!loaded) options.mesh_data.reset();
        if (seed) options.seed_surfaces.push_back({name, Surface(1U, 1U)});
        else options.external_textures.push_back({name, Surface(1U, 1U)});
        try {
          (void)renderer.render(plan, options);
          REQUIRE(false);
        } catch (const GraphError& error) {
          REQUIRE(error.code() == GraphErrorCode::duplicate_output);
          REQUIRE(error.detail() == "duplicate mesh data route");
        }
      }
    }
  }
}

TEST(mesh_whole_pass_iterated_groups_remain_unsupported_by_cpu_authority) {
  Renderer renderer;
  const auto plan = renderer.compile(source("loopBegin(iterationCount: 2).meshRender().loopEnd()"));
  try {
    (void)renderer.render(plan, mesh_options());
    REQUIRE(false);
  } catch (const GraphError& error) {
    REQUIRE(error.code() == GraphErrorCode::unsupported_draw_mode);
    REQUIRE(error.detail() == "CPU authority does not support mesh whole-pass rendering inside iterated groups");
    REQUIRE(error.effect_id() == "render/meshRender");
    REQUIRE(error.program_key() == "render/meshRender:render");
    REQUIRE(error.pass_index() == 1U);
  }
}
