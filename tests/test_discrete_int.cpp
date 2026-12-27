#include "test_harness.hpp"

#include "noisemaker/dsl/compiler.hpp"
#include "noisemaker/effects/registry.hpp"
#include "noisemaker/graph/automation.hpp"
#include "noisemaker/numeric.hpp"

#include <bit>
#include <cmath>
#include <cstdint>
#include <limits>
#include <stdexcept>

namespace {

using noisemaker::DiscreteIntError;
using noisemaker::coerce_discrete_int;
using noisemaker::is_valid_discrete_int_bound;
using noisemaker::effects::EffectDefinition;
using noisemaker::effects::EffectRegistry;
using noisemaker::effects::ParameterDefinition;
using noisemaker::effects::PassDefinition;
using noisemaker::effects::Value;
using noisemaker::graph::AutomationSpec;
using noisemaker::graph::EffectStep;
using noisemaker::graph::PlanValue;

EffectDefinition int_effect(std::optional<double> min_v = std::nullopt,
                            std::optional<double> max_v = std::nullopt) {
  EffectDefinition effect;
  effect.id = "fixture/intop";
  effect.name_space = "fixture";
  effect.function = "intop";
  effect.kind = "generator";
  effect.domain = "image";
  ParameterDefinition count;
  count.name = "count";
  count.type = "int";
  count.default_value = Value::number_value(1.0);
  if (min_v.has_value()) count.min = Value::number_value(*min_v);
  if (max_v.has_value()) count.max = Value::number_value(*max_v);
  effect.parameters.push_back(count);
  PassDefinition pass;
  pass.name = "main";
  pass.program = "intop";
  pass.outputs = {{"color", "outputTex"}};
  effect.passes.push_back(pass);
  return effect;
}

const PlanValue& param_of(const noisemaker::graph::ExecutionPlan& plan, std::string_view name) {
  const auto& step = std::get<EffectStep>(plan.chains.at(0).steps.at(0));
  for (const auto& binding : step.params) {
    if (binding.name == name) return binding.value;
  }
  throw std::runtime_error("missing parameter");
}

}  // namespace

TEST(discrete_int_coercion_matches_exact_f32_rounding_and_bounds) {
  REQUIRE(noisemaker::kDiscreteIntLimit == 16777216.0);
  REQUIRE(is_valid_discrete_int_bound(0.0));
  REQUIRE(is_valid_discrete_int_bound(16777215.0));
  REQUIRE(is_valid_discrete_int_bound(-16777215.0));
  REQUIRE(!is_valid_discrete_int_bound(16777216.0));
  REQUIRE(!is_valid_discrete_int_bound(-16777216.0));
  REQUIRE(!is_valid_discrete_int_bound(1.5));
  REQUIRE(!is_valid_discrete_int_bound(std::numeric_limits<double>::quiet_NaN()));
  REQUIRE(!is_valid_discrete_int_bound(std::numeric_limits<double>::infinity()));

  // Binary64 Math.round ties toward +Infinity
  {
    const auto r = coerce_discrete_int(2.5);
    REQUIRE(r.ok && r.rounded == 3.0 && r.value == 3.0 && !r.out_of_range);
  }
  {
    const auto r = coerce_discrete_int(-2.5);
    REQUIRE(r.ok && r.rounded == -2.0 && r.value == -2.0 && !r.out_of_range);
  }
  {
    const auto r = coerce_discrete_int(-0.5);
    REQUIRE(r.ok && r.rounded == 0.0 && r.value == 0.0 && !std::signbit(r.rounded) &&
            !std::signbit(r.value));
  }
  {
    const auto r = coerce_discrete_int(-0.0);
    REQUIRE(r.ok && r.value == 0.0 && !std::signbit(r.value));
  }
  // Exact boundary: |n| < 2^24 before AND after rounding
  {
    const auto r = coerce_discrete_int(16777215.0);
    REQUIRE(r.ok && r.value == 16777215.0);
  }
  {
    const auto r = coerce_discrete_int(-16777215.5);
    REQUIRE(r.ok && r.rounded == -16777215.0 && r.value == -16777215.0);
  }
  {
    const auto r = coerce_discrete_int(16777215.5);
    REQUIRE(!r.ok && r.error == DiscreteIntError::out_of_precision);
  }
  {
    const auto r = coerce_discrete_int(16777216.0);
    REQUIRE(!r.ok && r.error == DiscreteIntError::out_of_precision);
  }
  {
    const auto r = coerce_discrete_int(-16777216.0);
    REQUIRE(!r.ok && r.error == DiscreteIntError::out_of_precision);
  }
  {
    const auto r = coerce_discrete_int(16777215.5, 0.0, 10.0);
    REQUIRE(!r.ok && r.error == DiscreteIntError::out_of_precision);
  }
  {
    const auto r = coerce_discrete_int(std::numeric_limits<double>::quiet_NaN(), 0.0, 10.0);
    REQUIRE(!r.ok && r.error == DiscreteIntError::non_finite);
  }
  {
    const auto r = coerce_discrete_int(std::numeric_limits<double>::infinity(), 0.0, 10.0);
    REQUIRE(!r.ok && r.error == DiscreteIntError::non_finite);
  }
  // Round before clamp
  {
    const auto r = coerce_discrete_int(-0.4, 0.0, 5.0);
    REQUIRE(r.ok && r.rounded == 0.0 && r.value == 0.0 && !r.out_of_range && !std::signbit(r.value));
  }
  {
    const auto r = coerce_discrete_int(-0.6, 0.0, 5.0);
    REQUIRE(r.ok && r.rounded == -1.0 && r.value == 0.0 && r.out_of_range && !std::signbit(r.value));
  }
  {
    const auto r = coerce_discrete_int(5.4, 0.0, 5.0);
    REQUIRE(r.ok && r.rounded == 5.0 && r.value == 5.0 && !r.out_of_range);
  }
  {
    const auto r = coerce_discrete_int(5.5, 0.0, 5.0);
    REQUIRE(r.ok && r.rounded == 6.0 && r.value == 5.0 && r.out_of_range);
  }
}

TEST(dsl_compiler_coerces_discrete_ints_and_rejects_s016_with_source_location) {
  EffectRegistry registry({int_effect(-10.0, 10.0)});
  {
    const auto plan = noisemaker::dsl::compile("search fixture\nintop(count: 2.5).write(o0)\n", registry);
    REQUIRE(param_of(plan, "count").number == 3.0);
  }
  {
    const auto plan = noisemaker::dsl::compile("search fixture\nintop(count: -2.5).write(o0)\n", registry);
    REQUIRE(param_of(plan, "count").number == -2.0);
  }
  {
    const auto plan = noisemaker::dsl::compile("search fixture\nintop(count: -0.5).write(o0)\n", registry);
    const double val = param_of(plan, "count").number;
    REQUIRE(val == 0.0 && !std::signbit(val));
  }
  {
    const auto plan = noisemaker::dsl::compile(
        "search fixture\nintop(count: 10.5).write(o0)\n", registry);
    REQUIRE(param_of(plan, "count").number == 10.0);
  }
  // Post-round overflow 16777215.5 -> 16777216 must fail closed with S016, never clamp
  for (const std::string bad_expr : {"16777215.5", "16777216", "-16777216", "1 / 0", "0 / 0"}) {
    bool threw = false;
    try {
      (void)noisemaker::dsl::compile(
          "search fixture\nintop(count: " + bad_expr + ").write(o0)\n", registry);
    } catch (const noisemaker::dsl::DslError& error) {
      threw = true;
      REQUIRE(error.code.has_value() && *error.code == "S016");
      REQUIRE(error.line == 2U);
    }
    REQUIRE(threw);
  }
  {
    const auto tie = noisemaker::dsl::compile(
        "search fixture\nintop(count: -16777215.5).write(o0)\n", registry);
    const auto boundary = noisemaker::dsl::compile(
        "search fixture\nintop(count: -16777215).write(o0)\n", registry);
    REQUIRE(param_of(boundary, "count").number == -10.0);
    REQUIRE(param_of(tie, "count").number == param_of(boundary, "count").number);
  }
}

TEST(automation_integer_rounding_canonicalizes_negative_zero) {
  const auto osc = PlanValue::oscillator_value(
      0, PlanValue::number_value(0.0), PlanValue::number_value(1.0),
      PlanValue::number_value(1.0), PlanValue::number_value(0.0), PlanValue::number_value(1.0));
  const double resolved = noisemaker::graph::resolve_automation(
      osc, 0.0, AutomationSpec{-0.25, 0.25, true});
  REQUIRE(resolved == 0.0);
  REQUIRE(std::bit_cast<std::uint64_t>(resolved) == 0x0000000000000000ULL);
}
