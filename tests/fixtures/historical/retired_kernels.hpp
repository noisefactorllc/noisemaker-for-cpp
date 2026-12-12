#pragma once

#include "noisemaker/kernel.hpp"
#include "noisemaker/effects/legacy_edition.hpp"

#include <algorithm>
#include <stdexcept>

// Direct entry points for comparing the archived kernels to their public routes.
namespace noisemaker::legacy_1x::v1_5_46 {
[[nodiscard]] BoundKernel bind_classicNoisedeck_caustic_caustic(const glsl::Bindings& bindings);
[[nodiscard]] BoundKernel bind_classicNoisedeck_moodscape_moodscape(const glsl::Bindings& bindings);
[[nodiscard]] BoundKernel bind_classicNoisedeck_noise_noise(const glsl::Bindings& bindings);
[[nodiscard]] BoundKernel bind_classicNoisedeck_noise3d_noise3d(const glsl::Bindings& bindings);
[[nodiscard]] BoundKernel bind_classicNoisedeck_shapes_shapes(const glsl::Bindings& bindings);
[[nodiscard]] BoundKernel bind_classicNoisedeck_splat_splat(const glsl::Bindings& bindings);

}  // namespace noisemaker::legacy_1x::v1_5_46

namespace noisemaker::historical_generated {

[[nodiscard]] BoundKernel bind_filter_bc_bc(const glsl::Bindings& bindings);
[[nodiscard]] BoundKernel bind_filter_corrupt_corrupt(const glsl::Bindings& bindings);
[[nodiscard]] BoundKernel bind_filter_hs_hs(const glsl::Bindings& bindings);

[[nodiscard]] inline std::span<const generated::FactoryRoute> bundled_routes() {
  static const auto edition = effects::resolve_bundled_legacy_edition("1.5.46").value();
  return edition.routes;
}

[[nodiscard]] inline BoundKernel bind_bundled(std::string_view key, const glsl::Bindings& bindings) {
  const auto routes = bundled_routes();
  const auto route = std::find_if(routes.begin(), routes.end(),
                                  [key](const auto& entry) { return entry.key == key; });
  if (route == routes.end() || !route->bind) throw std::invalid_argument(std::string(key));
  return route->bind(bindings);
}

}  // namespace noisemaker::historical_generated
