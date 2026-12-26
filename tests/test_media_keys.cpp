#include "test_harness.hpp"

#include "noisemaker/dsl/compiler.hpp"
#include "noisemaker/effects/registry.hpp"
#include "noisemaker/graph/execution_plan.hpp"
#include "noisemaker/graph/executor.hpp"
#include "noisemaker/renderer.hpp"
#include "noisemaker/surface.hpp"

#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace {

using noisemaker::RenderOptions;
using noisemaker::Renderer;
using noisemaker::Surface;
using noisemaker::graph::EffectStep;
using noisemaker::graph::GraphError;
using noisemaker::graph::GraphErrorCode;

Surface solid_rgba8(std::size_t width, std::size_t height, std::array<std::uint8_t, 4> pixel) {
  std::vector<std::uint8_t> bytes(width * height * 4U);
  for (std::size_t i = 0; i < width * height; ++i) {
    bytes[i * 4U + 0U] = pixel[0];
    bytes[i * 4U + 1U] = pixel[1];
    bytes[i * 4U + 2U] = pixel[2];
    bytes[i * 4U + 3U] = pixel[3];
  }
  return Surface::from_rgba8(width, height, bytes);
}

const EffectStep& effect_step_at(const noisemaker::graph::ExecutionPlan& plan,
                                 std::size_t chain_index, std::size_t step_index) {
  REQUIRE(chain_index < plan.chains.size());
  REQUIRE(step_index < plan.chains[chain_index].steps.size());
  const auto* step = std::get_if<EffectStep>(&plan.chains[chain_index].steps[step_index]);
  REQUIRE(step != nullptr);
  return *step;
}

EffectStep& mutable_effect_step_at(noisemaker::graph::ExecutionPlan& plan,
                                   std::size_t chain_index, std::size_t step_index) {
  REQUIRE(chain_index < plan.chains.size());
  REQUIRE(step_index < plan.chains[chain_index].steps.size());
  auto* step = std::get_if<EffectStep>(&plan.chains[chain_index].steps[step_index]);
  REQUIRE(step != nullptr);
  return *step;
}

}  // namespace

TEST(media_keys_persist_across_edits_and_populate_media_steps) {
  const Renderer renderer;
  const char* source_a =
      "search synth, filter\n"
      "media(_id: \"photo\", imageSize: vec2(1, 1)).write(o0)\n"
      "render(o0)\n";
  const char* source_b =
      "search synth, filter\n"
      "noise().write(o1)\n"
      "media(_id: \"photo\", imageSize: vec2(1, 1)).write(o0)\n"
      "render(o0)\n";

  const auto plan_a = renderer.compile(source_a);
  const auto plan_b = renderer.compile(source_b);

  REQUIRE(plan_a.media_steps.size() == 1U);
  REQUIRE(plan_a.media_steps[0].step_index == 0U);
  REQUIRE(plan_a.media_steps[0].op == "synth.media");
  REQUIRE(plan_a.media_steps[0].texture_id == "id_photo@synth.media_imageTex");
  REQUIRE(plan_a.media_steps[0].external_texture == "imageTex");
  REQUIRE(plan_a.media_steps[0].state_key == "id_photo@synth.media");
  REQUIRE(plan_a.media_steps[0].id == "photo");

  REQUIRE(plan_b.media_steps.size() == 1U);
  REQUIRE(plan_b.media_steps[0].step_index == 2U);
  REQUIRE(plan_b.media_steps[0].op == "synth.media");
  REQUIRE(plan_b.media_steps[0].texture_id == "id_photo@synth.media_imageTex");
  REQUIRE(plan_b.media_steps[0].external_texture == "imageTex");
  REQUIRE(plan_b.media_steps[0].state_key == "id_photo@synth.media");
  REQUIRE(plan_b.media_steps[0].id == "photo");

  const auto& step_a = effect_step_at(plan_a, 0U, 0U);
  const auto& step_b = effect_step_at(plan_b, 1U, 0U);
  REQUIRE(step_a.step_index == 0U);
  REQUIRE(step_a.state_key == "id_photo@synth.media");
  REQUIRE(step_a.media_texture_id == "id_photo@synth.media_imageTex");
  REQUIRE(step_b.step_index == 2U);
  REQUIRE(step_b.state_key == "id_photo@synth.media");
  REQUIRE(step_b.media_texture_id == "id_photo@synth.media_imageTex");

  RenderOptions keyed_opts;
  keyed_opts.width = 1U;
  keyed_opts.height = 1U;
  keyed_opts.external_textures.push_back(
      {"id_photo@synth.media_imageTex", solid_rgba8(1U, 1U, {255, 0, 0, 255})});
  keyed_opts.external_textures.push_back(
      {"imageTex", solid_rgba8(1U, 1U, {0, 0, 255, 255})});

  const std::vector<std::uint8_t> expected_red = {255, 0, 0, 255};
  const std::vector<std::uint8_t> expected_blue = {0, 0, 255, 255};
  REQUIRE(renderer.render(source_a, keyed_opts).to_rgba8() == expected_red);
  REQUIRE(renderer.render(source_b, keyed_opts).to_rgba8() == expected_red);

  RenderOptions fallback_opts;
  fallback_opts.width = 1U;
  fallback_opts.height = 1U;
  fallback_opts.external_textures.push_back(
      {"imageTex", solid_rgba8(1U, 1U, {0, 0, 255, 255})});
  REQUIRE(renderer.render(source_a, fallback_opts).to_rgba8() == expected_blue);
}

TEST(positional_media_bindings_count_reads_and_writes_in_upstream_step_order) {
  const Renderer renderer;
  const char* source =
      "search synth, filter\n"
      "noise().write(o1)\n"
      "read(o1).invert().write(o2)\n"
      "media(imageSize: vec2(1, 1)).write(o0)\n"
      "render(o0)\n";

  const auto plan = renderer.compile(source);
  REQUIRE(plan.media_steps.size() == 1U);
  REQUIRE(plan.media_steps[0].step_index == 5U);
  REQUIRE(plan.media_steps[0].op == "synth.media");
  REQUIRE(plan.media_steps[0].texture_id == "imageTex_step_5");
  REQUIRE(plan.media_steps[0].external_texture == "imageTex");
  REQUIRE(!plan.media_steps[0].state_key.has_value());
  REQUIRE(!plan.media_steps[0].id.has_value());

  const auto& step = effect_step_at(plan, 2U, 0U);
  REQUIRE(step.step_index == 5U);
  REQUIRE(!step.state_key.has_value());
  REQUIRE(step.media_texture_id == "imageTex_step_5");

  RenderOptions opts;
  opts.width = 1U;
  opts.height = 1U;
  opts.external_textures.push_back(
      {"imageTex_step_5", solid_rgba8(1U, 1U, {255, 0, 0, 255})});
  opts.external_textures.push_back(
      {"imageTex", solid_rgba8(1U, 1U, {0, 0, 255, 255})});

  const std::vector<std::uint8_t> expected_red = {255, 0, 0, 255};
  REQUIRE(renderer.render(source, opts).to_rgba8() == expected_red);

  // Inline chain steps are visited before their enclosing effect step.
  const char* inline_source =
      "search synth, mixer\n"
      "solid(color: #000000).blendMode(blendTex: media(imageSize: vec2(1, 1)), mode: mix, mix: 1).write(o0)\n"
      "render(o0)\n";
  const auto inline_plan = renderer.compile(inline_source);
  REQUIRE(inline_plan.media_steps.size() == 1U);
  REQUIRE(inline_plan.media_steps[0].step_index == 1U);
  REQUIRE(inline_plan.media_steps[0].texture_id == "imageTex_step_1");
}

TEST(two_keyed_media_elements_render_distinct_images_matching_pinned_oracle) {
  const Renderer renderer;
  const char* source =
      "search synth, mixer\n"
      "media(_id: \"left\", imageSize: vec2(4, 4)).write(o1)\n"
      "media(_id: \"right\", imageSize: vec2(4, 4)).blendMode(blendTex: read(o1), mode: mix, mix: 0.5).write(o0)\n"
      "render(o0)\n";

  const auto plan = renderer.compile(source);
  REQUIRE(plan.media_steps.size() == 2U);
  REQUIRE(plan.media_steps[0].step_index == 0U);
  REQUIRE(plan.media_steps[0].texture_id == "id_left@synth.media_imageTex");
  REQUIRE(plan.media_steps[0].id == "left");
  REQUIRE(plan.media_steps[1].step_index == 2U);
  REQUIRE(plan.media_steps[1].texture_id == "id_right@synth.media_imageTex");
  REQUIRE(plan.media_steps[1].id == "right");

  std::vector<std::uint8_t> left_bytes(4U * 4U * 4U);
  std::vector<std::uint8_t> right_bytes(4U * 4U * 4U);
  for (std::size_t y = 0; y < 4U; ++y) {
    for (std::size_t x = 0; x < 4U; ++x) {
      const std::size_t i = (y * 4U + x) * 4U;
      left_bytes[i + 0U] = static_cast<std::uint8_t>(20U + x * 60U);
      left_bytes[i + 1U] = static_cast<std::uint8_t>(10U + y * 30U);
      left_bytes[i + 2U] = 40U;
      left_bytes[i + 3U] = 255U;
      right_bytes[i + 0U] = 15U;
      right_bytes[i + 1U] = static_cast<std::uint8_t>(200U - x * 40U);
      right_bytes[i + 2U] = static_cast<std::uint8_t>(50U + y * 50U);
      right_bytes[i + 3U] = 255U;
    }
  }

  RenderOptions opts;
  opts.width = 4U;
  opts.height = 4U;
  opts.external_textures.push_back(
      {"id_left@synth.media_imageTex", Surface::from_rgba8(4U, 4U, left_bytes)});
  opts.external_textures.push_back(
      {"id_right@synth.media_imageTex", Surface::from_rgba8(4U, 4U, right_bytes)});

  // Captured directly from pinned noisemaker-for-cpu d529088c2b9d6fe2979090b60b45b1ffd3273e4c.
  const std::vector<std::uint8_t> oracle_expected = {
      18, 150, 120, 255,  48, 130, 120, 255,  78, 110, 120, 255, 108, 90, 120, 255,
      18, 135,  95, 255,  48, 115,  95, 255,  78,  95,  95, 255, 108, 75,  95, 255,
      18, 120,  70, 255,  48, 100,  70, 255,  78,  80,  70, 255, 108, 60,  70, 255,
      18, 104,  45, 255,  48,  85,  45, 255,  78,  65,  45, 255, 108, 45,  45, 255,
  };
  REQUIRE(renderer.render(source, opts).to_rgba8() == oracle_expected);

  const char* select_left =
      "search synth, mixer\n"
      "media(_id: \"left\", imageSize: vec2(4, 4)).write(o1)\n"
      "media(_id: \"right\", imageSize: vec2(4, 4)).blendMode(blendTex: read(o1), mode: mix, mix: 1.0).write(o0)\n"
      "render(o0)\n";
  const char* select_right =
      "search synth, mixer\n"
      "media(_id: \"left\", imageSize: vec2(4, 4)).write(o1)\n"
      "media(_id: \"right\", imageSize: vec2(4, 4)).blendMode(blendTex: read(o1), mode: mix, mix: 0.0).write(o0)\n"
      "render(o0)\n";
  const auto rendered_left = renderer.render(select_left, opts).to_rgba8();
  const auto rendered_right = renderer.render(select_right, opts).to_rgba8();
  REQUIRE(rendered_left != rendered_right);
  REQUIRE(rendered_left != oracle_expected);
  REQUIRE(rendered_right != oracle_expected);
}

TEST(external_texture_lookup_precedence_all_four_levels) {
  const Renderer renderer;
  const std::vector<std::uint8_t> c1 = {255, 0, 0, 255};
  const std::vector<std::uint8_t> c2 = {0, 255, 0, 255};
  const std::vector<std::uint8_t> c3 = {0, 0, 255, 255};
  const std::vector<std::uint8_t> c4 = {255, 255, 0, 255};

  const char* keyed_source =
      "search synth\n"
      "media(_id: \"photo\", imageSize: vec2(1, 1)).write(o0)\n"
      "render(o0)\n";

  // 1. mediaTextureId wins over <stateKey>_<externalTexture>, <externalTexture>_step_<stepIndex>, bare.
  {
    auto plan = renderer.compile(keyed_source);
    auto& step = mutable_effect_step_at(plan, 0U, 0U);
    step.media_texture_id = "custom_media_override";

    RenderOptions opts;
    opts.width = 1U;
    opts.height = 1U;
    opts.external_textures.push_back({"custom_media_override", solid_rgba8(1U, 1U, {255, 0, 0, 255})});
    opts.external_textures.push_back({"id_photo@synth.media_imageTex", solid_rgba8(1U, 1U, {0, 255, 0, 255})});
    opts.external_textures.push_back({"imageTex_step_0", solid_rgba8(1U, 1U, {0, 0, 255, 255})});
    opts.external_textures.push_back({"imageTex", solid_rgba8(1U, 1U, {255, 255, 0, 255})});

    REQUIRE(renderer.render(plan, opts).to_rgba8() == c1);
  }

  // 2. <stateKey>_<externalTexture> wins over <externalTexture>_step_<stepIndex> and bare.
  {
    auto plan = renderer.compile(keyed_source);
    auto& step = mutable_effect_step_at(plan, 0U, 0U);
    step.media_texture_id.reset();

    RenderOptions opts;
    opts.width = 1U;
    opts.height = 1U;
    opts.external_textures.push_back({"id_photo@synth.media_imageTex", solid_rgba8(1U, 1U, {0, 255, 0, 255})});
    opts.external_textures.push_back({"imageTex_step_0", solid_rgba8(1U, 1U, {0, 0, 255, 255})});
    opts.external_textures.push_back({"imageTex", solid_rgba8(1U, 1U, {255, 255, 0, 255})});

    REQUIRE(renderer.render(plan, opts).to_rgba8() == c2);

    // An unbound mediaTextureId also falls through cleanly to <stateKey>_<externalTexture>.
    step.media_texture_id = "unbound_media_override";
    REQUIRE(renderer.render(plan, opts).to_rgba8() == c2);
  }

  // 3. <externalTexture>_step_<stepIndex> wins over bare <externalTexture>.
  {
    auto plan = renderer.compile(keyed_source);
    auto& step = mutable_effect_step_at(plan, 0U, 0U);
    step.media_texture_id.reset();
    step.state_key.reset();

    RenderOptions opts;
    opts.width = 1U;
    opts.height = 1U;
    opts.external_textures.push_back({"imageTex_step_0", solid_rgba8(1U, 1U, {0, 0, 255, 255})});
    opts.external_textures.push_back({"imageTex", solid_rgba8(1U, 1U, {255, 255, 0, 255})});

    REQUIRE(renderer.render(plan, opts).to_rgba8() == c3);
  }

  // 4. Bare <externalTexture> fallback applies when no specific binding matches.
  {
    const auto plan = renderer.compile(keyed_source);
    RenderOptions opts;
    opts.width = 1U;
    opts.height = 1U;
    opts.external_textures.push_back({"imageTex", solid_rgba8(1U, 1U, {255, 255, 0, 255})});

    REQUIRE(renderer.render(plan, opts).to_rgba8() == c4);
  }
}

TEST(iterated_group_external_texture_resolves_keyed_binding) {
  const Renderer renderer;
  const char* source =
      "search synth, filter, render\n"
      "solid(color: #000000).loopBegin(alpha: 1).text(_id: \"lbl\", matteColor: #000000, matteOpacity: 0).loopEnd().write(o0)\n"
      "render(o0)\n";

  const auto plan = renderer.compile(source);
  REQUIRE(plan.media_steps.size() == 1U);
  REQUIRE(plan.media_steps[0].step_index == 2U);
  REQUIRE(plan.media_steps[0].op == "filter.text");
  REQUIRE(plan.media_steps[0].texture_id == "id_lbl@filter.text_textTex");
  REQUIRE(plan.media_steps[0].external_texture == "textTex");
  REQUIRE(plan.media_steps[0].state_key == "id_lbl@filter.text");
  REQUIRE(plan.media_steps[0].id == "lbl");

  RenderOptions opts;
  opts.width = 2U;
  opts.height = 2U;
  opts.external_textures.push_back(
      {"id_lbl@filter.text_textTex", solid_rgba8(2U, 2U, {0, 255, 0, 255})});
  opts.external_textures.push_back(
      {"textTex", solid_rgba8(2U, 2U, {255, 0, 0, 255})});

  const std::vector<std::uint8_t> expected_green = {
      0, 255, 0, 255,  0, 255, 0, 255,
      0, 255, 0, 255,  0, 255, 0, 255,
  };
  REQUIRE(renderer.render(source, opts).to_rgba8() == expected_green);
}

TEST(bare_external_texture_reaches_every_media_step) {
  const Renderer renderer;
  const char* source =
      "search synth, mixer\n"
      "media(_id: \"first\", imageSize: vec2(1, 1)).write(o1)\n"
      "media(_id: \"second\", imageSize: vec2(1, 1)).blendMode(blendTex: read(o1), mode: mix, mix: 0.5).write(o0)\n"
      "render(o0)\n";

  RenderOptions opts;
  opts.width = 1U;
  opts.height = 1U;
  opts.external_textures.push_back(
      {"imageTex", solid_rgba8(1U, 1U, {0, 200, 100, 255})});

  const std::vector<std::uint8_t> expected = {0, 200, 100, 255};
  REQUIRE(renderer.render(source, opts).to_rgba8() == expected);
}

TEST(missing_external_texture_raises_existing_graph_error) {
  const Renderer renderer;
  const char* source =
      "search synth\n"
      "media(_id: \"photo\", imageSize: vec2(1, 1)).write(o0)\n"
      "render(o0)\n";

  RenderOptions empty_opts;
  empty_opts.width = 1U;
  empty_opts.height = 1U;
  REQUIRE_THROWS_AS(renderer.render(source, empty_opts), GraphError);

  RenderOptions wrong_key_opts;
  wrong_key_opts.width = 1U;
  wrong_key_opts.height = 1U;
  wrong_key_opts.external_textures.push_back(
      {"id_other@synth.media_imageTex", solid_rgba8(1U, 1U, {255, 0, 0, 255})});
  try {
    static_cast<void>(renderer.render(source, wrong_key_opts));
    REQUIRE(false);
  } catch (const GraphError& error) {
    REQUIRE(error.code() == GraphErrorCode::read_before_write);
    REQUIRE(error.effect_id() == "synth/media");
  }
}

TEST(duplicate_element_id_keys_only_first_element_and_later_uses_step_binding) {
  const Renderer renderer;
  const char* source =
      "search synth, mixer\n"
      "media(_id: \"photo\", imageSize: vec2(1, 1)).write(o1)\n"
      "media(_id: \"photo\", imageSize: vec2(1, 1)).write(o0)\n"
      "render(o0)\n";

  const auto plan = renderer.compile(source);
  REQUIRE(plan.media_steps.size() == 2U);
  REQUIRE(plan.media_steps[0].step_index == 0U);
  REQUIRE(plan.media_steps[0].texture_id == "id_photo@synth.media_imageTex");
  REQUIRE(plan.media_steps[0].state_key == "id_photo@synth.media");
  REQUIRE(plan.media_steps[0].id == "photo");

  REQUIRE(plan.media_steps[1].step_index == 2U);
  REQUIRE(plan.media_steps[1].texture_id == "imageTex_step_2");
  REQUIRE(!plan.media_steps[1].state_key.has_value());
  REQUIRE(!plan.media_steps[1].id.has_value());

  const auto& first_step = effect_step_at(plan, 0U, 0U);
  const auto& second_step = effect_step_at(plan, 1U, 0U);
  REQUIRE(first_step.state_key == "id_photo@synth.media");
  REQUIRE(first_step.media_texture_id == "id_photo@synth.media_imageTex");
  REQUIRE(!second_step.state_key.has_value());
  REQUIRE(second_step.media_texture_id == "imageTex_step_2");

  RenderOptions opts;
  opts.width = 1U;
  opts.height = 1U;
  opts.external_textures.push_back(
      {"id_photo@synth.media_imageTex", solid_rgba8(1U, 1U, {255, 0, 0, 255})});
  opts.external_textures.push_back(
      {"imageTex_step_2", solid_rgba8(1U, 1U, {0, 0, 255, 255})});

  const std::vector<std::uint8_t> expected_blue = {0, 0, 255, 255};
  REQUIRE(renderer.render(source, opts).to_rgba8() == expected_blue);

  // Built-in I/O steps (read/write) claim _id before later effects, and
  // cross-op duplicates keep only the first element's key.
  const char* io_claim_source =
      "search synth, filter\n"
      "solid(color: #000000).write(o1, _id: \"q\")\n"
      "media(_id: \"q\", imageSize: vec2(1, 1)).text(_id: \"q\", matteColor: #000000, matteOpacity: 0).write(o0)\n"
      "render(o0)\n";
  const auto io_plan = renderer.compile(io_claim_source);
  REQUIRE(io_plan.media_steps.size() == 2U);
  REQUIRE(io_plan.media_steps[0].step_index == 2U);
  REQUIRE(io_plan.media_steps[0].texture_id == "imageTex_step_2");
  REQUIRE(!io_plan.media_steps[0].state_key.has_value());
  REQUIRE(io_plan.media_steps[1].step_index == 3U);
  REQUIRE(io_plan.media_steps[1].texture_id == "textTex_step_3");
  REQUIRE(!io_plan.media_steps[1].state_key.has_value());

  const char* cross_op_source =
      "search synth, filter\n"
      "media(_id: \"q\", imageSize: vec2(1, 1)).text(_id: \"q\", matteColor: #000000, matteOpacity: 0).write(o0)\n"
      "render(o0)\n";
  const auto cross_plan = renderer.compile(cross_op_source);
  REQUIRE(cross_plan.media_steps.size() == 2U);
  REQUIRE(cross_plan.media_steps[0].texture_id == "id_q@synth.media_imageTex");
  REQUIRE(cross_plan.media_steps[0].state_key == "id_q@synth.media");
  REQUIRE(cross_plan.media_steps[1].texture_id == "textTex_step_1");
  REQUIRE(!cross_plan.media_steps[1].state_key.has_value());
}
