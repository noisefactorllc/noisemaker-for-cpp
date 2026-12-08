#include "noisemaker/effects/legacy_edition.hpp"

#include <unordered_set>

namespace noisemaker::legacy_1x::v1_5_46 {
const effects::EffectCatalog& effect_catalog();
std::span<const generated::FactoryRoute> canonical_routes() noexcept;
std::span<const generated::FactoryRouteMrt> canonical_routes_mrt() noexcept;
}  // namespace noisemaker::legacy_1x::v1_5_46

namespace noisemaker::legacy_1x::v1_0_351 {
const effects::EffectCatalog& effect_catalog();
std::span<const generated::FactoryRoute> canonical_routes() noexcept;
std::span<const generated::FactoryRouteMrt> canonical_routes_mrt() noexcept;
const std::vector<std::pair<std::string, effects::Value>>& mesh_contract_expected_row();
}  // namespace noisemaker::legacy_1x::v1_0_351

namespace noisemaker::effects {

std::optional<LegacyEditionBundle> resolve_bundled_legacy_edition(
    std::string_view requested) {
  if (requested == "1" || requested == "1.5" || requested == "1.5.46") {
    return LegacyEditionBundle{
        .version = "1.5.46",
        .noisemaker_commit = "0c96a71abdf2808309865741390d8dec71b87ba4",
        .port_commit = "72d8bff",
        .catalog = &legacy_1x::v1_5_46::effect_catalog(),
        .routes = legacy_1x::v1_5_46::canonical_routes(),
        .routes_mrt = legacy_1x::v1_5_46::canonical_routes_mrt(),
    };
  }
  if (requested == "1.0" || requested == "1.0.351") {
    return LegacyEditionBundle{
        .version = "1.0.351",
        .noisemaker_commit = "b631fc2c37d75f4cedbdc5e760486f7ecd3a2ca8",
        .port_commit = "f8c79a4",
        .catalog = &legacy_1x::v1_0_351::effect_catalog(),
        .routes = legacy_1x::v1_0_351::canonical_routes(),
        .routes_mrt = legacy_1x::v1_0_351::canonical_routes_mrt(),
    };
  }
  return std::nullopt;
}

bool is_bundled_legacy_catalog(const EffectCatalog* catalog) noexcept {
  return catalog != nullptr &&
         (catalog == &legacy_1x::v1_5_46::effect_catalog() ||
          catalog == &legacy_1x::v1_0_351::effect_catalog());
}

const std::vector<std::pair<std::string, Value>>&
legacy_1_0_351_mesh_contract_expected_row() {
  return legacy_1x::v1_0_351::mesh_contract_expected_row();
}

bool validate_legacy_edition_bundle(const LegacyEditionBundle& bundle,
                                    std::string* reason) {
  if (bundle.catalog == nullptr) {
    if (reason != nullptr) *reason = "missing legacy edition catalog";
    return false;
  }
  if (bundle.catalog->definitions.empty()) {
    if (reason != nullptr) *reason = "legacy edition catalog contains no definitions";
    return false;
  }
  if (bundle.routes.empty() && bundle.routes_mrt.empty()) {
    if (reason != nullptr) *reason = "definitions-only legacy edition bundle has no compiled kernel routes";
    return false;
  }
  std::unordered_set<std::string_view> route_keys;
  route_keys.reserve(bundle.routes.size() + bundle.routes_mrt.size());
  for (const auto& route : bundle.routes) {
    if (route.bind == nullptr) {
      if (reason != nullptr) *reason = "legacy edition route has null bind function";
      return false;
    }
    route_keys.insert(route.key);
  }
  for (const auto& route : bundle.routes_mrt) {
    if (route.bind == nullptr) {
      if (reason != nullptr) *reason = "legacy edition MRT route has null bind function";
      return false;
    }
    route_keys.insert(route.key);
  }
  for (const auto& compat : bundle.catalog->canonical_programs) {
    if (compat.program_key == "render/meshRender:render") continue;
    if (!route_keys.count(compat.program_key)) {
      if (reason != nullptr) {
        *reason = "legacy edition bundle is missing compiled kernel route for " + compat.program_key;
      }
      return false;
    }
  }
  return true;
}

}  // namespace noisemaker::effects
