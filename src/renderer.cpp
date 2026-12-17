#include "noisemaker/renderer.hpp"

#include "noisemaker/dsl/compiler.hpp"
#include "noisemaker/effects/catalog.hpp"

#include <utility>

namespace noisemaker {
namespace {

// The reference expander refuses control flow before any passes execute: it
// compiles the statements into plans but does not run them.
void refuse_control_flow(const graph::ExecutionPlan& plan) {
  for (const auto& entry : plan.chains) {
    if (entry.kind == graph::ExecutionChain::Kind::chain) continue;
    const char* keyword = entry.kind == graph::ExecutionChain::Kind::branch ? "if"
                          : entry.kind == graph::ExecutionChain::Kind::return_statement ? "return"
                          : entry.kind == graph::ExecutionChain::Kind::break_statement ? "break" : "continue";
    throw graph::GraphError(graph::GraphErrorCode::execution_failure,
                            std::string("The runtime does not yet execute control flow ('") + keyword + "')");
  }
}

}  // namespace

Renderer::Renderer() : registry_(effects::effect_catalog()) {}

Renderer::Renderer(effects::EffectRegistry registry)
    : registry_(std::move(registry)) {}

Renderer::Renderer(Renderer&&) noexcept = default;

Renderer& Renderer::operator=(Renderer&&) noexcept = default;

Renderer::~Renderer() = default;

graph::ExecutionPlan Renderer::compile(std::string_view source,
                                       std::string_view source_name) const {
  return dsl::compile(source, registry_, {}, source_name);
}

RenderResult Renderer::render(std::string_view source,
                              const RenderOptions& options,
                              std::string_view source_name) const {
  auto plan = dsl::compile(source, registry_, {.require_executable = true}, source_name);
  return render(plan, options);
}

RenderResult Renderer::render(const graph::ExecutionPlan& plan,
                              const RenderOptions& options) const {
  refuse_control_flow(plan);
  graph::GraphExecutor executor;
  auto result = executor.execute(plan, options);
  return RenderResult(std::move(result.surface), std::move(result.final_route),
                      result.pass_count);
}

}  // namespace noisemaker
