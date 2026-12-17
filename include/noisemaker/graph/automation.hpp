#pragma once

#include "noisemaker/effects/catalog_types.hpp"
#include "noisemaker/graph/execution_plan.hpp"

#include <cstddef>
#include <optional>

namespace noisemaker::graph {

// The consumer range an automation value scales into, and whether the consumer
// rounds to an integer: upstream's expander.js uniformSpecs entry.
struct AutomationSpec {
  std::optional<double> min;
  std::optional<double> max;
  bool integer = false;
  bool legacy_round = false;
};

// Returns true when `value` is an oscillator or a vector array containing at
// least one oscillator component (automation.js isBoundValue).
[[nodiscard]] bool is_bound_value(const PlanValue& value) noexcept;

// Current int uniforms use discrete rounding and bounds. Edition one only
// rounds selectors, and preserves fractional automation on plain integers.
[[nodiscard]] std::optional<AutomationSpec> automation_spec(
    const effects::ParameterDefinition* parameter, bool legacy1x = false);

// Per-component range for vector parameters with bound components
// (automation.js componentRange).
[[nodiscard]] std::optional<AutomationSpec> component_automation_spec(
    const effects::ParameterDefinition* parameter, std::size_t index);

// Evaluates an oscillator automation value at the normalized 0..1 loop time,
// scaled into `spec` (automation.js evaluateAutomation + resolveAutomationUniform).
[[nodiscard]] double resolve_automation(const PlanValue& value, double normalized_time,
                                        const std::optional<AutomationSpec>& spec);

// Resolves a scalar oscillator or a vector array with oscillator components
// for the current render time (automation.js resolveAutomationUniform).
[[nodiscard]] PlanValue resolve_automation_value(
    const PlanValue& value, double normalized_time,
    const effects::ParameterDefinition* parameter, bool legacy1x = false);

}  // namespace noisemaker::graph
