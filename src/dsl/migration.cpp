#include "noisemaker/dsl/migration.hpp"

#include <algorithm>
#include <array>

namespace noisemaker::dsl {
namespace {

constexpr std::array<MigrationEntry, 55> kEntries{{
    {1, "rule", "", "camera", ""},
    {2, "rule", "", "moveEffects", ""},
    {2, "renameEffect", "", "classicNoisedeck.cellRefract", "filter.cellRefract"},
    {2, "renameEffect", "", "classicNoisedeck.coalesce", "mixer.coalesce"},
    {2, "renameEffect", "", "classicNoisedeck.composite", "mixer.composite"},
    {2, "renameEffect", "", "classicNoisedeck.kaleido", "filter.kaleido"},
    {2, "renameEffect", "", "classicNoisedeck.refract", "filter.refract"},
    {3, "rule", "", "discreteInts", ""},
    {4, "rule", "", "inputTextures", ""},
    {4, "renameParam", "filter.lighting", "heightMap", "heightTex"},
    {4, "renameParam", "filter.parallax", "heightMap", "heightTex"},
    {4, "renameParam", "mixer.alphaMask", "tex", "blendTex"},
    {4, "renameParam", "mixer.applyMode", "tex", "blendTex"},
    {4, "renameParam", "mixer.blendMode", "tex", "blendTex"},
    {4, "renameParam", "mixer.cellSplit", "tex", "blendTex"},
    {4, "renameParam", "mixer.centerMask", "tex", "blendTex"},
    {4, "renameParam", "mixer.coalesce", "tex", "blendTex"},
    {4, "renameParam", "mixer.composite", "tex", "blendTex"},
    {4, "renameParam", "mixer.distortion", "tex", "displacementTex"},
    {4, "renameParam", "mixer.focusBlur", "tex", "depthTex"},
    {4, "renameParam", "mixer.mashup", "source", "baseTex"},
    {4, "renameParam", "mixer.mashup", "layer0_tex", "layer0Tex"},
    {4, "renameParam", "mixer.mashup", "layer1_tex", "layer1Tex"},
    {4, "renameParam", "mixer.mashup", "layer2_tex", "layer2Tex"},
    {4, "renameParam", "mixer.mashup", "layer3_tex", "layer3Tex"},
    {4, "renameParam", "mixer.mashup", "layer4_tex", "layer4Tex"},
    {4, "renameParam", "mixer.mashup", "layer5_tex", "layer5Tex"},
    {4, "renameParam", "mixer.mashup", "layer6_tex", "layer6Tex"},
    {4, "renameParam", "mixer.mashup", "layer7_tex", "layer7Tex"},
    {4, "renameParam", "mixer.patternMix", "tex", "blendTex"},
    {4, "renameParam", "mixer.shadow", "tex", "blendTex"},
    {4, "renameParam", "mixer.shapeMask", "tex", "blendTex"},
    {4, "renameParam", "mixer.split", "tex", "blendTex"},
    {4, "renameParam", "mixer.thresholdMix", "tex", "blendTex"},
    {4, "renameParam", "mixer.uvRemap", "tex", "uvTex"},
    {4, "renameParam", "render.pointsBillboardRender", "tex", "spriteTex"},
    {4, "renameParam", "synth.cellularAutomata", "tex", "seedTex"},
    {4, "renameParam", "synth.mnca", "tex", "seedTex"},
    {4, "renameParam", "synth.navierStokes", "tex", "forceTex"},
    {4, "renameParam", "synth.reactionDiffusion", "tex", "seedTex"},
    {4, "renameParam", "synth.remap", "zone0_tex", "zone0Tex"},
    {4, "renameParam", "synth.remap", "zone1_tex", "zone1Tex"},
    {4, "renameParam", "synth.remap", "zone2_tex", "zone2Tex"},
    {4, "renameParam", "synth.remap", "zone3_tex", "zone3Tex"},
    {4, "renameParam", "synth.remap", "zone4_tex", "zone4Tex"},
    {4, "renameParam", "synth.remap", "zone5_tex", "zone5Tex"},
    {4, "renameParam", "synth.remap", "zone6_tex", "zone6Tex"},
    {4, "renameParam", "synth.remap", "zone7_tex", "zone7Tex"},
    {4, "renameParam", "synth.subdivide", "tex", "colorTex"},
    {4, "renameParam", "synth3d.cellularAutomata3d", "source", "seedVol"},
    {4, "renameParam", "synth3d.cellularAutomata3d", "geoSource", "seedGeo"},
    {4, "renameParam", "synth3d.heightmap3d", "tex", "colorTex"},
    {4, "renameParam", "synth3d.reactionDiffusion3d", "source", "seedVol"},
    {4, "renameParam", "synth3d.reactionDiffusion3d", "geoSource", "seedGeo"},
    {5, "rule", "", "meshAndLitCamera", ""},
}};

bool is_effect_rename(const MigrationEntry& entry) noexcept {
  return entry.kind == "renameEffect" || entry.kind == "mergeEffect";
}

std::string to_dotted(std::string_view value) {
  std::string out(value);
  std::replace(out.begin(), out.end(), '/', '.');
  return out;
}

std::vector<std::string> op_chain(std::string_view op) {
  std::vector<std::string> chain{to_dotted(op)};
  for (;;) {
    const std::string& current = chain.back();
    const MigrationEntry* match = nullptr;
    std::size_t count = 0;
    for (const auto& entry : kEntries) {
      if (is_effect_rename(entry) && entry.to == current) {
        match = &entry;
        ++count;
      }
    }
    if (count != 1U || match == nullptr) return chain;
    std::string prior(match->from);
    if (std::find(chain.begin(), chain.end(), prior) != chain.end()) return chain;
    chain.push_back(std::move(prior));
  }
}

}  // namespace

std::span<const MigrationEntry> migration_entries() noexcept {
  return kEntries;
}

std::string draw_key_effect_name(std::string_view op) {
  return op_chain(op).back();
}

std::string draw_key_param_name(std::string_view op, std::string_view param) {
  const auto ops = op_chain(op);
  std::string current(param);
  std::vector<std::string> seen{current};
  for (;;) {
    const MigrationEntry* match = nullptr;
    std::size_t count = 0;
    for (const auto& entry : kEntries) {
      if (entry.kind != "renameParam" || entry.to != current) continue;
      if (std::find(ops.begin(), ops.end(), std::string(entry.op)) == ops.end()) continue;
      match = &entry;
      ++count;
    }
    if (count != 1U || match == nullptr) return current;
    std::string prior(match->from);
    if (std::find(seen.begin(), seen.end(), prior) != seen.end()) return current;
    current = std::move(prior);
    seen.push_back(current);
  }
}

std::optional<std::string> moved_effect_target(std::string_view effect_id) {
  const bool slash_form = effect_id.find('/') != std::string_view::npos;
  const std::string dotted = to_dotted(effect_id);
  for (const auto& entry : kEntries) {
    if (entry.kind == "renameEffect" && entry.from == dotted) {
      std::string target(entry.to);
      if (slash_form) std::replace(target.begin(), target.end(), '.', '/');
      return target;
    }
  }
  return std::nullopt;
}

std::vector<std::pair<std::string, std::string>>
renamed_input_aliases_for(std::string_view effect_id) {
  const auto ops = op_chain(effect_id);
  std::vector<std::pair<std::string, std::string>> aliases;
  for (const auto& entry : kEntries) {
    if (entry.kind != "renameParam") continue;
    if (std::find(ops.begin(), ops.end(), std::string(entry.op)) == ops.end()) continue;
    aliases.emplace_back(std::string(entry.from), std::string(entry.to));
  }
  return aliases;
}

}  // namespace noisemaker::dsl
