#pragma once

#include "noisemaker/effects/catalog_types.hpp"
#include "noisemaker/graph/execution_plan.hpp"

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

// Current int uniforms use discrete rounding and bounds. Edition one only
// rounds selectors, and preserves fractional automation on plain integers.
[[nodiscard]] std::optional<AutomationSpec> automation_spec(
    const effects::ParameterDefinition* parameter, bool legacy1x = false);

// Evaluates an oscillator automation value at the normalized 0..1 loop time,
// scaled into `spec` (automation.js evaluateAutomation + resolveAutomationUniform).
[[nodiscard]] double resolve_automation(const PlanValue& value, double normalized_time,
                                        const std::optional<AutomationSpec>& spec);

}  // namespace noisemaker::graph
