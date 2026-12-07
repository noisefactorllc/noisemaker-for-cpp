#pragma once

#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace noisemaker::dsl {

// Hard removal date for deprecated parameter aliases (paramAliases.js ALIAS_EOL_DATE).
inline constexpr std::string_view kAliasEolDate = "2028-06-01";

// Current forward-migration revision (migration-entries.js MIGRATION_REVISION).
inline constexpr int kMigrationRevision = 5;

struct MigrationEntry {
  int revision = 0;
  std::string_view kind;
  std::string_view op;
  std::string_view from;
  std::string_view to;
};

[[nodiscard]] std::span<const MigrationEntry> migration_entries() noexcept;

// First name of an op across rename/merge entries (the key used for seeded draws).
[[nodiscard]] std::string draw_key_effect_name(std::string_view op);

// First name of an input across renameParam entries for `op`'s op-chain
// (the key used for seeded draws).
[[nodiscard]] std::string draw_key_param_name(std::string_view op, std::string_view param);

// Target effect ID for a moved effect (`classicNoisedeck/kaleido` -> `filter/kaleido`
// or dotted `classicNoisedeck.kaleido` -> `filter.kaleido`), or std::nullopt.
[[nodiscard]] std::optional<std::string> moved_effect_target(std::string_view effect_id);

// Deprecated input aliases `{old_name, new_name}` registered by forward migration
// for a given effect ID (`mixer/blendMode` or `mixer.blendMode`).
[[nodiscard]] std::vector<std::pair<std::string, std::string>>
renamed_input_aliases_for(std::string_view effect_id);

}  // namespace noisemaker::dsl
