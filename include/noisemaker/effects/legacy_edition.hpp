#pragma once

#include "noisemaker/effects/catalog.hpp"
#include "noisemaker/generated/catalog.hpp"

#include <functional>
#include <optional>
#include <span>
#include <string>
#include <string_view>

namespace noisemaker::effects {

inline constexpr std::string_view kErrLegacyEditionUnavailable =
    "ERR_LEGACY_EDITION_UNAVAILABLE";

struct LegacyEditionBundle {
  std::string version = {};
  std::string noisemaker_commit = {};
  std::string port_commit = {};
  const EffectCatalog* catalog = nullptr;
  std::span<const generated::FactoryRoute> routes = {};
  std::span<const generated::FactoryRouteMrt> routes_mrt = {};
};

using LegacyEditionProvider = std::function<std::optional<LegacyEditionBundle>(
    std::string_view requested, std::string_view path_segment)>;

/// Resolve a `shaders 1*` pragma version (`"1"`, `"1.0"`, `"1.5"`, `"1.0.351"`,
/// `"1.5.46"`) to its exact bundled authentic 1.x edition.
/// Fails closed (`std::nullopt`) for any unavailable exact release or unmapped
/// line — never relabels the rolling 2.x catalog as a 1.x edition.
[[nodiscard]] std::optional<LegacyEditionBundle> resolve_bundled_legacy_edition(
    std::string_view requested);

/// Returns true iff `catalog` is one of the immutable bundled 1.x catalog
/// singletons (`1.0.351` or `1.5.46`).
[[nodiscard]] bool is_bundled_legacy_catalog(const EffectCatalog* catalog) noexcept;

/// Returns the authentic `render/meshRender:render` whole-pass contract row for
/// bundled legacy edition `1.0.351`.
[[nodiscard]] const std::vector<std::pair<std::string, Value>>&
legacy_1_0_351_mesh_contract_expected_row();

/// Validates that a `LegacyEditionBundle` carries both a non-null catalog and
/// matching compiled routes for every `typed_emitter` canonical program
/// (refusing definitions-only or incomplete host providers).
[[nodiscard]] bool validate_legacy_edition_bundle(const LegacyEditionBundle& bundle,
                                                  std::string* reason = nullptr);

}  // namespace noisemaker::effects
