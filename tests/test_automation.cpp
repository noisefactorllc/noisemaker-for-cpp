#include "test_harness.hpp"

#include <array>
#include <bit>
#include <cstdint>
#include <optional>
#include <string_view>

#include "noisemaker/graph/automation.hpp"

namespace {

using noisemaker::graph::AutomationSpec;
using noisemaker::graph::PlanValue;

PlanValue n(double value) { return PlanValue::number_value(value); }

PlanValue osc(int type, PlanValue min = n(0), PlanValue max = n(1), PlanValue speed = n(1),
              PlanValue offset = n(0), PlanValue seed = n(1)) {
  return PlanValue::oscillator_value(type, std::move(min), std::move(max), std::move(speed),
                                     std::move(offset), std::move(seed));
}

AutomationSpec range(double min, double max) { return AutomationSpec{min, max, false}; }

struct AutomationCase {
  std::string_view name;
  PlanValue value;
  std::optional<AutomationSpec> spec;
  std::array<std::uint64_t, 3> bits;  // at t = 0, 0.37, 0.91
};

}  // namespace

// Bit patterns from the CPU authority's src/runtime/automation.js
// (resolveAutomationUniform) at noisemaker-for-cpu 8ae8e2a.
TEST(automation_matches_the_cpu_authority_bit_for_bit) {
  const std::array<AutomationCase, 9> cases{{
      {"sine", osc(0, n(0.2), n(0.8), n(2), n(0.1), n(7)), range(1, 20),
       {0x40178dedfabd54e2ULL, 0x401dc87c752ec78eULL, 0x4016052c54dd26f2ULL}},
      {"tri-fm", osc(1, n(0), n(1), osc(5, n(0.25), n(0.75))), range(-180, 180),
       {0xc066800000000000ULL, 0x404d3d1c96f66fe8ULL, 0xc06308d8174ed3f0ULL}},
      {"saw-nested", osc(2, n(0), osc(0), n(3), n(-0.3), n(9)), range(0, 100),
       {0x0000000000000000ULL, 0x40510e5899ea6b26ULL, 0x400ac68d834585edULL}},
      {"sawInv", osc(3, n(0.1), n(0.9), n(-3), n(0.5)), range(0, 1),
       {0x3fe0000000000000ULL, 0x3fe2d0e560418937ULL, 0x3fd22d0e56041894ULL}},
      {"square-int", osc(4), AutomationSpec{std::nullopt, std::nullopt, true},
       {0x0000000000000000ULL, 0x0000000000000000ULL, 0x3ff0000000000000ULL}},
      {"noise", osc(5, n(0.3), n(0.6), n(1), n(0), n(5)), range(1, 100),
       {0x4049b956d9ef138cULL, 0x4042ec99fa7466ddULL, 0x40458b4293015640ULL}},
      {"noise2d", osc(6, n(0), n(1), n(1.5), n(0), n(42)), range(-5, 5),
       {0xbfe9a8f93d948878ULL, 0x400db6c876e62d74ULL, 0x40113584736436d8ULL}},
      {"noise2d-fm", osc(6, n(0), n(1), osc(1, n(0.2), n(0.9), n(2)), n(0.25), n(3)),
       AutomationSpec{0, 7, true},
       {0x4008000000000000ULL, 0x4014000000000000ULL, 0x401c000000000000ULL}},
      {"deep-fm", osc(0, n(0), n(1), osc(1, n(0), n(1), osc(2, n(0), n(1), osc(3)))), std::nullopt,
       {0x0000000000000000ULL, 0x3fd45cc244814f0cULL, 0x3fd92699698c4d0aULL}},
  }};
  constexpr std::array<double, 3> times{0.0, 0.37, 0.91};
  for (const auto& item : cases) {
    for (std::size_t index = 0; index < times.size(); ++index) {
      const double resolved = noisemaker::graph::resolve_automation(item.value, times[index], item.spec);
      if (std::bit_cast<std::uint64_t>(resolved) != item.bits[index]) {
        throw std::runtime_error(std::string(item.name) + " diverges from the authority at t=" +
                                 std::to_string(times[index]));
      }
    }
  }
}

TEST(automation_spec_follows_the_parameter_declaration) {
  using noisemaker::effects::ParameterDefinition;
  using noisemaker::effects::Value;
  ParameterDefinition plain{};
  plain.type = "float";
  auto spec = noisemaker::graph::automation_spec(&plain);
  REQUIRE(spec.has_value() && spec->min == 0.0 && spec->max == 100.0 && !spec->integer);
  ParameterDefinition bounded{};
  bounded.type = "int";
  bounded.min = Value::number_value(-5);
  bounded.max = Value::number_value(5);
  spec = noisemaker::graph::automation_spec(&bounded);
  REQUIRE(spec.has_value() && spec->min == -5.0 && spec->max == 5.0 && spec->integer);
  using noisemaker::graph::resolve_automation;
  REQUIRE(resolve_automation(osc(1, n(0.25), n(0.25)), 0, spec) == -2.0);
  REQUIRE(resolve_automation(osc(1, n(0.75), n(0.75)), 0, spec) == 3.0);
  const double zero = resolve_automation(osc(1, n(0.49), n(0.49)), 0, spec);
  REQUIRE(zero == 0.0 && !std::signbit(zero));
  const auto legacy = noisemaker::graph::automation_spec(&bounded, true);
  REQUIRE(legacy.has_value() && !legacy->integer);
  REQUIRE(resolve_automation(osc(1, n(0.25), n(0.25)), 0, legacy) == -2.5);
  const AutomationSpec unsafe{0.0, 16777216.0, true};
  REQUIRE_THROWS_AS(resolve_automation(osc(1, n(1), n(1)), 0, unsafe), std::range_error);
  ParameterDefinition choices{};
  choices.type = "int";
  choices.choices = {{"a", Value::number_value(0)}, {"b", Value::number_value(1)}};
  spec = noisemaker::graph::automation_spec(&choices);
  REQUIRE(spec.has_value() && !spec->min.has_value() && !spec->max.has_value() && spec->integer);
  const auto selector = noisemaker::graph::automation_spec(&choices, true);
  REQUIRE(resolve_automation(osc(1, n(0.5), n(0.5)), 0, selector) == 1.0);
  ParameterDefinition color{};
  color.type = "color";
  REQUIRE(!noisemaker::graph::automation_spec(&color).has_value());
  REQUIRE(!noisemaker::graph::automation_spec(nullptr).has_value());
}

TEST(bound_vector_automation_resolves_components_across_times) {
  using noisemaker::effects::ParameterDefinition;
  using noisemaker::effects::Value;
  using noisemaker::graph::is_bound_value;
  using noisemaker::graph::PlanValue;
  using noisemaker::graph::resolve_automation_value;

  const PlanValue plain_vec = PlanValue::array_value({n(1.0), n(2.0)});
  REQUIRE(!is_bound_value(plain_vec));

  // vec2 with per-component array min/max bounds (sine: 0 at t=0, 0.5 at t=0.25, 1 at t=0.5).
  ParameterDefinition v2_param{};
  v2_param.type = "vec2";
  v2_param.min = Value::array_value({Value::number_value(-10.0), Value::number_value(0.0)});
  v2_param.max = Value::array_value({Value::number_value(10.0), Value::number_value(100.0)});
  const PlanValue v2_bound = PlanValue::array_value({osc(0, n(0.0), n(1.0)), n(42.0)});
  REQUIRE(is_bound_value(v2_bound));
  const auto v2_t0 = resolve_automation_value(v2_bound, 0.0, &v2_param);
  const auto v2_t25 = resolve_automation_value(v2_bound, 0.25, &v2_param);
  const auto v2_t50 = resolve_automation_value(v2_bound, 0.5, &v2_param);
  REQUIRE(v2_t0.kind == PlanValue::Kind::array && v2_t0.array.size() == 2U);
  REQUIRE(std::fabs(v2_t0.array[0].number - (-10.0)) < 1e-12);
  REQUIRE(v2_t0.array[1].number == 42.0);
  REQUIRE(std::fabs(v2_t25.array[0].number - 0.0) < 1e-12);
  REQUIRE(std::fabs(v2_t50.array[0].number - 10.0) < 1e-12);

  // vec3 with scalar min/max bounds across render times.
  ParameterDefinition v3_param{};
  v3_param.type = "vec3";
  v3_param.min = Value::number_value(-180.0);
  v3_param.max = Value::number_value(180.0);
  const PlanValue v3_bound = PlanValue::array_value({osc(0, n(0.0), n(1.0)), n(10.0), n(20.0)});
  REQUIRE(is_bound_value(v3_bound));
  const auto v3_t0 = resolve_automation_value(v3_bound, 0.0, &v3_param);
  const auto v3_t50 = resolve_automation_value(v3_bound, 0.5, &v3_param);
  REQUIRE(std::fabs(v3_t0.array[0].number - (-180.0)) < 1e-12);
  REQUIRE(v3_t0.array[1].number == 10.0 && v3_t0.array[2].number == 20.0);
  REQUIRE(std::fabs(v3_t50.array[0].number - 180.0) < 1e-12);

  // vec4 without min/max uses unscaled oscillator output [min..max].
  ParameterDefinition v4_param{};
  v4_param.type = "vec4";
  const PlanValue v4_bound = PlanValue::array_value(
      {osc(0, n(0.25), n(0.75)), n(0.1), osc(0, n(0.0), n(1.0)), n(1.0)});
  REQUIRE(is_bound_value(v4_bound));
  const auto v4_t0 = resolve_automation_value(v4_bound, 0.0, &v4_param);
  const auto v4_t50 = resolve_automation_value(v4_bound, 0.5, &v4_param);
  REQUIRE(std::fabs(v4_t0.array[0].number - 0.25) < 1e-12);
  REQUIRE(v4_t0.array[1].number == 0.1);
  REQUIRE(std::fabs(v4_t0.array[2].number - 0.0) < 1e-12);
  REQUIRE(v4_t0.array[3].number == 1.0);
  REQUIRE(std::fabs(v4_t50.array[0].number - 0.75) < 1e-12);
  REQUIRE(std::fabs(v4_t50.array[2].number - 1.0) < 1e-12);
}
