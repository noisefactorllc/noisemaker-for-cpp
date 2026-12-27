#include "test_harness.hpp"

#include "noisemaker/dsl/compiler.hpp"
#include "noisemaker/dsl/parser.hpp"
#include "noisemaker/effects/registry.hpp"
#include "noisemaker/graph/execution_plan.hpp"

#include <string>
#include <vector>

namespace {

using noisemaker::dsl::DslError;
using noisemaker::effects::EffectDefinition;
using noisemaker::effects::EffectRegistry;
using noisemaker::effects::PassDefinition;

EffectRegistry fixture_registry() {
  EffectDefinition src;
  src.id = "fixture/solid";
  src.name_space = "fixture";
  src.function = "solid";
  src.kind = "generator";
  src.domain = "image";
  PassDefinition pass;
  pass.name = "main";
  pass.program = "solid";
  pass.outputs = {{"color", "outputTex"}};
  src.passes.push_back(pass);

  EffectDefinition shaders_fn = src;
  shaders_fn.id = "fixture/shaders";
  shaders_fn.function = "shaders";
  shaders_fn.passes[0].program = "shaders";

  return EffectRegistry({src, shaders_fn});
}

void expect_p014(const std::string& source) {
  bool threw = false;
  try {
    (void)noisemaker::dsl::parse(source);
  } catch (const DslError& error) {
    threw = true;
    REQUIRE(error.code.has_value() && *error.code == "P014");
  }
  REQUIRE(threw);
}

}  // namespace

TEST(shaders_pragma_parses_1x_major_minor_and_patch_versions) {
  const auto registry = fixture_registry();
  {
    const auto ast = noisemaker::dsl::parse("search fixture\nshaders 1\nsolid().write(o0)\n");
    REQUIRE(ast.shaders.has_value() && ast.shaders->value == "1");
    const auto plan = noisemaker::dsl::compile("search fixture\nshaders 1\nsolid().write(o0)\n", registry);
    REQUIRE(plan.shaders_pragma.has_value() && *plan.shaders_pragma == "1");
    REQUIRE(noisemaker::graph::is_legacy_1x_edition(plan));
    REQUIRE(noisemaker::graph::validate_execution_plan(plan));
    const auto parsed = noisemaker::graph::parse_shaders_pragma("1");
    REQUIRE(parsed.has_value() && parsed->precision == "major" && parsed->path_segment == "/1/");
  }
  {
    const auto plan = noisemaker::dsl::compile("search fixture\nshaders 1.0\nsolid().write(o0)\n", registry);
    REQUIRE(plan.shaders_pragma.has_value() && *plan.shaders_pragma == "1.0");
    REQUIRE(noisemaker::graph::is_legacy_1x_edition(plan));
    const auto parsed = noisemaker::graph::parse_shaders_pragma("1.0");
    REQUIRE(parsed.has_value() && parsed->precision == "minor" && parsed->path_segment == "/1.0/");
  }
  {
    const auto plan = noisemaker::dsl::compile("search fixture\nshaders 1.0.353\nsolid().write(o0)\n", registry);
    REQUIRE(plan.shaders_pragma.has_value() && *plan.shaders_pragma == "1.0.353");
    REQUIRE(noisemaker::graph::is_legacy_1x_edition(plan));
    const auto parsed = noisemaker::graph::parse_shaders_pragma("1.0.353");
    REQUIRE(parsed.has_value() && parsed->precision == "patch" && parsed->path_segment == "/1.0.353/");
  }
  {
    const auto plan_2x = noisemaker::dsl::compile("search fixture\nsolid().write(o0)\n", registry);
    const auto plan_1x = noisemaker::dsl::compile("search fixture\nshaders 1\nsolid().write(o0)\n", registry);
    REQUIRE(!plan_2x.shaders_pragma.has_value());
    REQUIRE(!noisemaker::graph::is_legacy_1x_edition(plan_2x));
    REQUIRE(plan_2x.provenance.plan_payload_sha256 != plan_1x.provenance.plan_payload_sha256);
  }
}

TEST(shaders_pragma_rejects_invalid_versions_and_placement_with_p014) {
  const std::vector<std::string> invalid_sources = {
      "shaders 1\nsearch fixture\nsolid().write(o0)\n",
      "search fixture\nshaders 1\nshaders 1.0\nsolid().write(o0)\n",
      "search fixture\nlet a = 1\nshaders 1\nsolid().write(o0)\n",
      "search fixture\nsolid().write(o0)\nshaders 1\n",
      "search fixture\nshaders 2\nsolid().write(o0)\n",
      "search fixture\nshaders 0\nsolid().write(o0)\n",
      "search fixture\nshaders 1.01\nsolid().write(o0)\n",
      "search fixture\nshaders 1.0.01\nsolid().write(o0)\n",
      "search fixture\nshaders 1.0.0.1\nsolid().write(o0)\n",
      "search fixture\nshaders 1.\nsolid().write(o0)\n",
      "search fixture\nshaders 1 .0\nsolid().write(o0)\n",
      "search fixture\nshaders 1 extra\nsolid().write(o0)\n",
      "search fixture\nshaders\n1\nsolid().write(o0)\n",
      "search fixture\nshaders foo\nsolid().write(o0)\n",
  };
  for (const auto& source : invalid_sources) {
    expect_p014(source);
  }
  REQUIRE(!noisemaker::graph::is_valid_shaders_pragma("2"));
  REQUIRE(!noisemaker::graph::is_valid_shaders_pragma("1.01"));
  REQUIRE(!noisemaker::graph::parse_shaders_pragma("2.0").has_value());
}

TEST(shader_edition_unsupported_location) {
  const auto registry = fixture_registry();
  const std::string source = "search fixture\nshaders 99\nbogus().write(o0)\n";
  const auto expect_version_error = [](auto run) {
    try {
      run();
      REQUIRE(false);
    } catch (const DslError& error) {
      REQUIRE(error.code.has_value() && *error.code == "P014");
      REQUIRE(error.line == 2 && error.column == 9);
      REQUIRE(error.location().line == error.line && error.location().column == error.column);
    }
  };
  expect_version_error([&] { (void)noisemaker::dsl::parse(source); });
  expect_version_error([&] { (void)noisemaker::dsl::compile(source, registry); });

  try {
    (void)noisemaker::dsl::compile("search fixture\nbogus().write(o0)\n", registry);
    REQUIRE(false);
  } catch (const DslError& error) {
    REQUIRE(error.code.has_value() && *error.code == "S001");
  }
}

TEST(shaders_identifier_call_is_not_treated_as_pragma) {
  const auto registry = fixture_registry();
  const auto plan = noisemaker::dsl::compile("search fixture\nshaders().write(o0)\n", registry);
  REQUIRE(!plan.shaders_pragma.has_value());
  REQUIRE(!noisemaker::graph::is_legacy_1x_edition(plan));
}
