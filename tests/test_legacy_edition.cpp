#include "test_harness.hpp"

#include "noisemaker/dsl/compiler.hpp"
#include "noisemaker/effects/catalog.hpp"
#include "noisemaker/effects/legacy_edition.hpp"
#include "noisemaker/effects/registry.hpp"
#include "noisemaker/renderer.hpp"

#include <string>
#include <vector>

namespace {

using noisemaker::RenderOptions;
using noisemaker::Renderer;
using noisemaker::dsl::DslError;
using noisemaker::effects::EffectCatalog;
using noisemaker::effects::EffectRegistry;
using noisemaker::effects::LegacyEditionBundle;
using noisemaker::effects::kErrLegacyEditionUnavailable;

bool render3d_has_analytical_geo(const noisemaker::graph::ExecutionPlan& plan) {
  for (const auto& snapshot : plan.effects) {
    if (snapshot.definition.id != "render/render3d") continue;
    for (const auto& pass : snapshot.definition.passes) {
      for (const auto& input : pass.inputs) {
        if (input.first == "analyticalGeo") return true;
      }
    }
  }
  return false;
}

void expect_legacy_unavailable(const Renderer& renderer, const std::string& source) {
  bool threw = false;
  try {
    (void)renderer.compile(source);
  } catch (const DslError& error) {
    threw = true;
    REQUIRE(error.code.has_value());
    REQUIRE(*error.code == kErrLegacyEditionUnavailable);
  }
  REQUIRE(threw);
}

}  // namespace

TEST(bundled_legacy_editions_resolve_authentic_1_0_351_and_1_5_46_catalogs) {
  const auto r1 = noisemaker::effects::resolve_bundled_legacy_edition("1");
  const auto r15 = noisemaker::effects::resolve_bundled_legacy_edition("1.5");
  const auto r1546 = noisemaker::effects::resolve_bundled_legacy_edition("1.5.46");
  const auto r10 = noisemaker::effects::resolve_bundled_legacy_edition("1.0");
  const auto r10351 = noisemaker::effects::resolve_bundled_legacy_edition("1.0.351");

  REQUIRE(r1.has_value() && r1->version == "1.5.46");
  REQUIRE(r15.has_value() && r15->version == "1.5.46");
  REQUIRE(r1546.has_value() && r1546->version == "1.5.46");
  REQUIRE(r10.has_value() && r10->version == "1.0.351");
  REQUIRE(r10351.has_value() && r10351->version == "1.0.351");

  // Immutable 1.x catalogs are distinct from the rolling catalog singleton.
  REQUIRE(r15->catalog != &noisemaker::effects::effect_catalog());
  REQUIRE(r10->catalog != &noisemaker::effects::effect_catalog());
  REQUIRE(r10->catalog != r15->catalog);
  REQUIRE(r10->catalog->provenance.upstream_revision ==
          "b631fc2c37d75f4cedbdc5e760486f7ecd3a2ca8");
  REQUIRE(r15->catalog->provenance.upstream_revision ==
          "0c96a71abdf2808309865741390d8dec71b87ba4");

  for (const std::string missing : {"1.12.400", "1.0.353", "1.0.999", "1.2", "2", ""}) {
    REQUIRE(!noisemaker::effects::resolve_bundled_legacy_edition(missing).has_value());
  }
}

TEST(compiler_selects_authentic_legacy_editions_and_fails_closed_on_unavailable_versions) {
  Renderer renderer;

  for (const std::string pragma : {"1.0", "1.0.351"}) {
    const auto plan = renderer.compile(
        "search synth3d, render\nshaders " + pragma +
        "\nnoise3d().render3d().write(o0)\nrender(o0)\n");
    REQUIRE(plan.shaders_pragma.has_value() && *plan.shaders_pragma == pragma);
    REQUIRE(plan.legacy_edition.has_value() && *plan.legacy_edition == "1.0.351");
    REQUIRE(render3d_has_analytical_geo(plan));
  }

  for (const std::string pragma : {"1", "1.5", "1.5.46"}) {
    const auto plan = renderer.compile(
        "search synth3d, render\nshaders " + pragma +
        "\nnoise3d().render3d().write(o0)\nrender(o0)\n");
    REQUIRE(plan.shaders_pragma.has_value() && *plan.shaders_pragma == pragma);
    REQUIRE(plan.legacy_edition.has_value() && *plan.legacy_edition == "1.5.46");
    REQUIRE(!render3d_has_analytical_geo(plan));
  }

  // Unavailable exact versions and unmapped lines must fail closed.
  for (const std::string missing : {"1.12.400", "1.0.353", "1.0.999", "1.2"}) {
    expect_legacy_unavailable(
        renderer,
        "search synth\nshaders " + missing + "\nnoise().write(o0)\nrender(o0)\n");
  }

  // Compiling legacy 1.0 must never leak into subsequent 2.x compiles.
  const auto plan_2x = renderer.compile(
      "search synth3d, render\nnoise3d().render3d().write(o0)\nrender(o0)\n");
  REQUIRE(!plan_2x.shaders_pragma.has_value());
  REQUIRE(!plan_2x.legacy_edition.has_value());
  REQUIRE(!render3d_has_analytical_geo(plan_2x));
}

TEST(host_legacy_provider_succeeds_when_complete_and_fails_closed_when_definitions_only) {
  Renderer renderer;
  const auto authentic_10 = noisemaker::effects::resolve_bundled_legacy_edition("1.0.351");
  REQUIRE(authentic_10.has_value());

  // Definitions-only provider (no compiled routes) must fail closed.
  renderer.set_legacy_edition_provider(
      [&](std::string_view requested, std::string_view path_segment)
          -> std::optional<LegacyEditionBundle> {
        if (requested != "1.0.353" || path_segment != "/1.0.353/") return std::nullopt;
        LegacyEditionBundle defs_only;
        defs_only.version = "1.0.353";
        defs_only.catalog = authentic_10->catalog;
        return defs_only;
      });
  expect_legacy_unavailable(
      renderer, "search synth\nshaders 1.0.353\nnoise().write(o0)\nrender(o0)\n");

  // Complete provider succeeds and executes its supplied edition routes.
  renderer.set_legacy_edition_provider(
      [&](std::string_view requested, std::string_view path_segment)
          -> std::optional<LegacyEditionBundle> {
        if (requested != "1.0.353" || path_segment != "/1.0.353/") return std::nullopt;
        LegacyEditionBundle complete = *authentic_10;
        complete.version = "1.0.353";
        return complete;
      });
  const auto plan = renderer.compile(
      "search synth3d, render\nshaders 1.0.353\nnoise3d().render3d().write(o0)\nrender(o0)\n");
  REQUIRE(plan.legacy_edition.has_value() && *plan.legacy_edition == "1.0.353");
  REQUIRE(render3d_has_analytical_geo(plan));

  // Unmatched version on custom provider fails closed (no rolling fallback).
  expect_legacy_unavailable(
      renderer, "search synth\nshaders 1.0.999\nnoise().write(o0)\nrender(o0)\n");
}

TEST(legacy_edition_renders_distinct_authentic_1_0_351_and_1_5_46_pixels) {
  Renderer renderer;
  RenderOptions opts;
  opts.width = 32;
  opts.height = 16;
  opts.time = 0.0;

  // Non-square heightmap3d + renderLandscape3d genuinely differs in pixel output
  // between 1.0.351 (f8c79a4, pre-frame-proportion terrain) and 1.5.46 (72d8bff).
  const auto rgba_10 = renderer.render(
      "search synth, synth3d, render\nshaders 1.0\n"
      "noise(seed: 1).write(o1)\n"
      "heightmap3d(heightTex: read(o1)).renderLandscape3d().write(o0)\nrender(o0)\n",
      opts).to_rgba8();
  const auto rgba_10351 = renderer.render(
      "search synth, synth3d, render\nshaders 1.0.351\n"
      "noise(seed: 1).write(o1)\n"
      "heightmap3d(heightTex: read(o1)).renderLandscape3d().write(o0)\nrender(o0)\n",
      opts).to_rgba8();
  const auto rgba_15 = renderer.render(
      "search synth, synth3d, render\nshaders 1.5\n"
      "noise(seed: 1).write(o1)\n"
      "heightmap3d(heightTex: read(o1)).renderLandscape3d().write(o0)\nrender(o0)\n",
      opts).to_rgba8();
  const auto rgba_1 = renderer.render(
      "search synth, synth3d, render\nshaders 1\n"
      "noise(seed: 1).write(o1)\n"
      "heightmap3d(heightTex: read(o1)).renderLandscape3d().write(o0)\nrender(o0)\n",
      opts).to_rgba8();
  const auto rgba_1546 = renderer.render(
      "search synth, synth3d, render\nshaders 1.5.46\n"
      "noise(seed: 1).write(o1)\n"
      "heightmap3d(heightTex: read(o1)).renderLandscape3d().write(o0)\nrender(o0)\n",
      opts).to_rgba8();

  REQUIRE(rgba_10.size() == 32U * 16U * 4U);
  REQUIRE(rgba_10 == rgba_10351);
  REQUIRE(rgba_15 == rgba_1);
  REQUIRE(rgba_15 == rgba_1546);
  REQUIRE(rgba_10 != rgba_15);
}

TEST(legacy_edition_skips_f11_s016_while_2x_enforces_it) {
  Renderer renderer;

  // 2.x enforces F11 S016 for |value| >= 2^24 before range validation.
  bool threw_2x_s016 = false;
  try {
    (void)renderer.compile(
        "search synth\nnoise(seed: 16777216).write(o0)\nrender(o0)\n");
  } catch (const DslError& error) {
    threw_2x_s016 = true;
    REQUIRE(error.code.has_value() && *error.code == "S016");
  }
  REQUIRE(threw_2x_s016);

  // 2.x F11 rounds finite fractional floats to discrete integers (1.5 -> 2).
  const auto plan_2x_rounded = renderer.compile(
      "search synth\nnoise(seed: 1.5).write(o0)\nrender(o0)\n");
  REQUIRE(!plan_2x_rounded.legacy_edition.has_value());

  // Legacy 1.x editions opt out of F11 S016 and keep 1.x integer validation.
  for (std::string_view pragma : {"1.0", "1.5"}) {
    bool threw_legacy_range = false;
    try {
      (void)renderer.compile(
          "search synth\nshaders " + std::string(pragma) +
          "\nnoise(seed: 16777216).write(o0)\nrender(o0)\n");
    } catch (const DslError& error) {
      threw_legacy_range = true;
      REQUIRE(!error.code.has_value() || *error.code != "S016");
      REQUIRE(std::string(error.what()).find("at most 100") != std::string::npos);
    }
    REQUIRE(threw_legacy_range);

    bool threw_legacy_frac = false;
    try {
      (void)renderer.compile(
          "search synth\nshaders " + std::string(pragma) +
          "\nnoise(seed: 1.5).write(o0)\nrender(o0)\n");
    } catch (const DslError& error) {
      threw_legacy_frac = true;
      REQUIRE(!error.code.has_value() || *error.code != "S016");
      REQUIRE(std::string(error.what()).find("must be an integer") != std::string::npos);
    }
    REQUIRE(threw_legacy_frac);
  }
}
