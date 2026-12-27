#include "noisemaker/effects/registry.hpp"
#include "noisemaker/dsl/compiler.hpp"
#include "noisemaker/dsl/migration.hpp"

#include "test_harness.hpp"
#include "noisemaker/renderer.hpp"

#include <array>
#include <cmath>

#include <algorithm>
#include <utility>

using noisemaker::effects::EffectDefinition;
using noisemaker::effects::EffectRegistry;
using noisemaker::effects::ParameterDefinition;
using noisemaker::effects::ParameterArgument;
using noisemaker::effects::Value;
using noisemaker::graph::PlanValue;

namespace {
EffectDefinition source_effect() {
  EffectDefinition effect;
  effect.id = "fixture/source";
  effect.name_space = "fixture";
  effect.function = "source";
  effect.kind = "generator";
  effect.domain = "image";
  ParameterDefinition amount;
  amount.name = "amount";
  amount.type = "float";
  amount.default_value = Value::number_value(2.0);
  amount.min = Value::number_value(0.0);
  amount.max = Value::number_value(4.0);
  effect.parameters.push_back(amount);
  ParameterDefinition color;
  color.name = "color";
  color.type = "color";
  color.default_value = Value::array_value({Value::number_value(0.0), Value::number_value(0.0), Value::number_value(0.0)});
  effect.parameters.push_back(color);
  noisemaker::effects::PassDefinition pass;
  pass.name = "main";
  pass.program = "source";
  effect.passes.push_back(pass);
  return effect;
}
}

TEST(effect_registry_normalizes_storage_and_published_output_names) {
  auto effect = source_effect();
  auto& pass = effect.passes.front();
  pass.storage_textures = {{"second", "velocity"}, {"first", "positions"}};
  auto explicit_output = pass;
  explicit_output.outputs = {{"fragColor", "image"}};
  effect.passes.push_back(explicit_output);
  effect.output_tex = "image";
  EffectRegistry registry({effect});
  const auto& passes = registry.get("fixture", "source")->passes;
  REQUIRE(passes[0].outputs == passes[0].storage_textures);
  REQUIRE(passes[1].outputs == explicit_output.outputs);
  REQUIRE(effect.passes[0].outputs.empty());
  effect.output_geo = "\u00a0\ufeff";
  REQUIRE_THROWS_AS(EffectRegistry({effect}), std::invalid_argument);
}

TEST(effect_registry_resolves_in_search_order_and_normalizes_defaults) {
  EffectRegistry registry;
  registry.register_effect(source_effect());
  const auto* found = registry.resolve("source", {"missing", "fixture"});
  REQUIRE(found != nullptr);
  const auto normalized = registry.normalize(*found, {{"amount", PlanValue::number_value(3.0)}});
  REQUIRE(normalized.values.size() == 2);
  REQUIRE(normalized.values[0].name == "amount");
  REQUIRE(normalized.values[0].value.number == 3.0);
  REQUIRE(normalized.values[1].name == "color");
}

TEST(perlin_registry_defaults) {
  const EffectRegistry registry(noisemaker::effects::effect_catalog());
  const auto* perlin = registry.get("synth", "perlin");
  REQUIRE(perlin != nullptr);
  const auto defaults = registry.normalize(*perlin, {});
  const auto plan = noisemaker::dsl::compile(
      "search synth\n"
      "perlin().write(o0)\n"
      "perlin(scale: 42, octaves: 3).write(o1)\n", registry);
  REQUIRE(plan.chains.size() == 2U);
  const auto& omitted = std::get<noisemaker::graph::EffectStep>(plan.chains[0].steps.at(0));
  const auto& supplied = std::get<noisemaker::graph::EffectStep>(plan.chains[1].steps.at(0));
  REQUIRE(omitted.effect.id == perlin->id && supplied.effect.id == perlin->id);

  const auto number = [](const auto& bindings, std::string_view name) {
    const auto found = std::find_if(bindings.begin(), bindings.end(),
        [name](const auto& binding) { return binding.name == name; });
    REQUIRE(found != bindings.end());
    REQUIRE(found->value.kind == PlanValue::Kind::number);
    return found->value.number;
  };
  REQUIRE(number(omitted.params, "scale") == number(defaults.values, "scale"));
  REQUIRE(number(omitted.params, "octaves") == number(defaults.values, "octaves"));
  REQUIRE(number(supplied.params, "scale") == 42.0);
  REQUIRE(number(supplied.params, "octaves") == 3.0);
  REQUIRE(number(supplied.params, "scale") != number(omitted.params, "scale"));
  REQUIRE(number(supplied.params, "octaves") != number(omitted.params, "octaves"));
}

// definition.js normalizeArguments: a deprecated alias migrates its value to
// the canonical name, the canonical name wins when both are supplied, an
// alias with no value is consumed, and the canonical range still applies.
TEST(effect_registry_resolves_deprecated_aliases_and_rejects_out_of_range_values) {
  auto effect = source_effect();
  effect.parameter_aliases.push_back({"strength", "amount"});
  EffectRegistry registry({effect});
  const auto* found = registry.get("fixture", "source");
  REQUIRE(found != nullptr);
  const auto migrated = registry.normalize(*found, {{"strength", PlanValue::number_value(3.0)}});
  REQUIRE(migrated.values[0].name == "amount");
  REQUIRE(migrated.values[0].value.number == 3.0);
  const auto canonical_after = registry.normalize(*found, {{"strength", PlanValue::number_value(1.0)},
                                                           {"amount", PlanValue::number_value(4.0)}});
  REQUIRE(canonical_after.values[0].value.number == 4.0);
  const auto canonical_before = registry.normalize(*found, {{"amount", PlanValue::number_value(4.0)},
                                                            {"strength", PlanValue::number_value(1.0)}});
  REQUIRE(canonical_before.values[0].value.number == 4.0);
  const auto consumed = registry.normalize(*found, {{"strength", PlanValue::null()}});
  REQUIRE(consumed.values[0].value.number == 2.0);
  REQUIRE_THROWS_AS(registry.normalize(*found, {{"strength", PlanValue::number_value(5.0)}}), std::invalid_argument);
  const auto normalized = registry.normalize(*found, {{"amount", PlanValue::number_value(4.0)}});
  REQUIRE(normalized.values[0].name == "amount");
  REQUIRE(normalized.values[0].value.number == 4.0);
  REQUIRE_THROWS_AS(registry.normalize(*found, {{"amount", PlanValue::number_value(5.0)}}), std::invalid_argument);
  REQUIRE_THROWS_AS(registry.normalize(*found, {{"amount2", PlanValue::number_value(1.0)}}), std::invalid_argument);
}

TEST(effect_registry_rejects_each_omitted_typed_compatibility_fact) {
  const std::vector<std::string> fields = {"capabilities", "uniforms", "samplers", "outputs", "output_abi", "source", "factory", "semantic", "authority_pass", "draw_mode", "dimensionality"};
  for (const auto& omitted : fields) {
    auto catalog = noisemaker::effects::effect_catalog();
    auto& row = catalog.canonical_programs.front();
    row.raw.erase(std::remove_if(row.raw.begin(), row.raw.end(), [&](const auto& item) { return item.first == omitted; }), row.raw.end());
    REQUIRE_THROWS_AS(EffectRegistry(catalog), std::invalid_argument);
  }
}

TEST(effect_registry_rejects_typed_compatibility_value_mutants) {
  const auto mutate = [](auto&& function) {
    auto catalog = noisemaker::effects::effect_catalog();
    function(catalog.canonical_programs.front());
    REQUIRE_THROWS_AS(EffectRegistry(catalog), std::invalid_argument);
  };
  const auto raw_field = [](auto& row, const std::string& name) -> Value* {
    for (auto& item : row.raw) if (item.first == name) return &item.second;
    return nullptr;
  };
  const auto object_field = [](Value& value, const std::string& name) -> Value* {
    for (auto& item : value.object) if (item.first == name) return &item.second;
    return nullptr;
  };
  mutate([&](auto& row) { row.raw.push_back({"capabilities", Value::array_value({})}); });
  mutate([&](auto& row) { raw_field(row, "source")->string = "sources/../forged.glsl"; });
  mutate([&](auto& row) { raw_field(row, "old_raw_sha256")->string = std::string(64, 'A'); });
  mutate([&](auto& row) { raw_field(row, "reasons")->array.push_back(Value::object_value({{"code", Value::string_value("unexpected")}, {"detail", Value::string_value("value")}})); });
  mutate([&](auto& row) { object_field(*raw_field(row, "semantic"), "new_token_sha256")->string = std::string(64, '0'); });
  mutate([&](auto& row) { object_field(*raw_field(row, "output_abi"), "canonical_slots")->array[0].number = 2; });
  mutate([&](auto& row) {
    auto* extent = object_field(*raw_field(row, "output_abi"), "extent");
    object_field(*extent, "format")->string = "rgba8-invalid";
  });
  mutate([&](auto& row) { object_field(*raw_field(row, "authority_pass"), "blend")->boolean = true; });
  mutate([&](auto& row) { object_field(*object_field(*raw_field(row, "factory"), "route"), "factory")->string = "wrong"; });
  mutate([&](auto& row) { object_field(raw_field(row, "uniforms")->array.front(), "source")->string = "forged_source"; });
  mutate([&](auto& row) { raw_field(row, "capabilities")->array.front().string = "foreign-capability"; });
}

TEST(effect_registry_admits_only_authenticated_scope_and_spectrum_audio_arrays) {
  EffectRegistry registry(noisemaker::effects::effect_catalog());
  noisemaker::Renderer renderer;
  for (const auto effect : {"scope", "spectrum"}) {
    const auto* definition = registry.get("synth", effect);
    REQUIRE(definition != nullptr);
    const auto admission = registry.admission(*definition, 0U);
    const std::string name = std::string(effect) == "scope" ? "audioWaveform" : "audioSpectrum";
    const auto binding = std::find_if(admission.uniforms.begin(), admission.uniforms.end(),
        [&](const auto& value) { return value.name == name; });
    REQUIRE(binding != admission.uniforms.end());
    REQUIRE(binding->type == "float[128]");
    REQUIRE(binding->cpp_type == "glsl::AudioUniform128");
    REQUIRE(binding->source == "reserved_runtime_state");
    REQUIRE(binding->source_name == name);

    const auto plan = renderer.compile(std::string("search synth\n") + effect + "().write(o0)\nrender(o0)\n");
    const auto& step = std::get<noisemaker::graph::EffectStep>(plan.chains.front().steps.front());
    REQUIRE(noisemaker::graph::authenticate_factory_route(step, admission) != nullptr);
    for (const auto field : {"name", "type", "cpp_type", "source", "source_name", "program"}) {
      auto forged = admission;
      auto& audio = forged.uniforms[static_cast<std::size_t>(binding - admission.uniforms.begin())];
      const std::string mutation = field;
      if (mutation == "name") audio.name = "foreignAudio";
      if (mutation == "type") audio.type = "float[127]";
      if (mutation == "cpp_type") audio.cpp_type = "glsl::Vec4";
      if (mutation == "source") audio.source = "effect_parameter";
      if (mutation == "source_name") audio.source_name = "foreignAudio";
      if (mutation == "program") forged.identity.program_key = "synth/shape:shape";
      REQUIRE_THROWS_AS(noisemaker::graph::authenticate_factory_route(step, forged), noisemaker::graph::GraphError);
    }
  }
}

TEST(effect_registry_joins_repeated_reference_keys_by_structural_identity) {
  EffectRegistry registry(noisemaker::effects::effect_catalog());
  const auto* temporal = registry.get("filter", "temporalAberration");
  REQUIRE(temporal != nullptr);
  std::vector<std::size_t> indexes;
  for (std::size_t index = 0; index < temporal->passes.size(); ++index) {
    if (temporal->passes[index].program == "delayShift") indexes.push_back(registry.admission(*temporal, index).identity.index);
  }
  REQUIRE(indexes.size() == 8);
  for (std::size_t index = 0; index < indexes.size(); ++index) REQUIRE(indexes[index] == index + 1);
  const auto* physarum = registry.get("points", "physarum");
  REQUIRE(physarum != nullptr);
  REQUIRE(registry.admission(*physarum, 2).identity.program_key == "points/physarum:passthrough");
  REQUIRE(registry.admission(*physarum, 4).identity.program_key == "points/physarum:passthrough");
  const auto* loop_end = registry.get("render", "loopEnd");
  REQUIRE(loop_end != nullptr);
  REQUIRE(registry.admission(*loop_end, 0).identity.program_key == "render/loopEnd:copy");
  REQUIRE(registry.admission(*loop_end, 1).identity.program_key == "render/loopEnd:copy");
  const auto* billboard = registry.get("render", "pointsBillboardRender");
  REQUIRE(billboard != nullptr);
  REQUIRE(registry.admission(*billboard, 31).identity.program_key == "render/pointsBillboardRender:deposit");
  REQUIRE(registry.admission(*billboard, 34).identity.program_key == "render/pointsBillboardRender:deposit");
  const auto defocus = registry.admission(*billboard, 27);
  const auto additive = registry.admission(*billboard, 31);
  const auto alpha = registry.admission(*billboard, 34);
  REQUIRE(defocus.status == noisemaker::graph::AvailabilityStatus::scatter);
  REQUIRE(defocus.scatter.has_value());
  REQUIRE(defocus.scatter->outputs[0].logical_route == "defocus");
  REQUIRE(additive.scatter.has_value());
  REQUIRE(additive.scatter->outputs[0].logical_route == "global_billboard_trail");
  REQUIRE(alpha.scatter.has_value());
  REQUIRE(alpha.scatter->outputs[0].logical_route == "global_billboard_trail");
  REQUIRE(additive.authority_pass.blend_kind == "boolean");
  REQUIRE(additive.authority_pass.blend);
  REQUIRE(alpha.authority_pass.blend_kind == "factors");
  REQUIRE(alpha.authority_pass.blend_factors[0] == "ONE");
  REQUIRE(alpha.authority_pass.blend_factors[1] == "ONE_MINUS_SRC_ALPHA");
  REQUIRE(additive.authority_pass.inputs == alpha.authority_pass.inputs);
  REQUIRE(additive.authority_pass.outputs == alpha.authority_pass.outputs);
}

TEST(effect_registry_owns_authenticated_production_provenance_and_scatter_contract) {
  const auto& registry = EffectRegistry(noisemaker::effects::effect_catalog());
  const auto& provenance = registry.provenance();
  REQUIRE(registry.manifest_backed());
  REQUIRE(provenance.backend_schema == "noisemaker-cpp.backend-compatibility.v1");
  REQUIRE(provenance.corpus_revision == "50d8877f11a9870994274e0213eebb9b06729733");
  REQUIRE(provenance.cpu_package_sha256.size() == 64);
  REQUIRE(provenance.upstream_package_lock_sha256.size() == 64);
  const auto* wormhole = registry.get("filter", "wormhole");
  REQUIRE(wormhole != nullptr);
  const auto scatter = registry.admission(*wormhole, 1);
  REQUIRE(scatter.status == noisemaker::graph::AvailabilityStatus::scatter);
  REQUIRE(scatter.scatter.has_value());
  REQUIRE(scatter.scatter->adapter == "noisemaker::scatter::wormhole::adapter");
  REQUIRE(scatter.scatter->uniforms.size() == 4);
  REQUIRE(scatter.scatter->outputs.size() == 1);
  REQUIRE(scatter.scatter->outputs[0].logical_route == "wormhole_accum");
}

TEST(effect_registry_binds_each_particle_family_scatter_contract_to_its_own_row) {
  const auto& registry = EffectRegistry(noisemaker::effects::effect_catalog());
  struct Expected { const char* name_space; const char* function; const char* program; const char* adapter; const char* route; };
  const std::vector<Expected> expected = {
      {"points", "physarum", "deposit", "noisemaker::scatter::physarum::adapter", "global_physarum_pheromone"},
      {"points", "dla", "depositGrid", "noisemaker::scatter::dla::adapter", "global_dla_grid"},
      {"points", "lenia", "deposit", "noisemaker::scatter::lenia::adapter", "global_lenia_density"},
      {"filter3d", "flow3d", "deposit", "noisemaker::scatter::flow3d::adapter", "global_flow3d_trail"},
      {"render", "pointsRender", "deposit", "noisemaker::scatter::points_render::adapter", "global_points_trail"},
      {"render", "pointsBillboardRender", "deposit", "noisemaker::scatter::points_billboard_render::adapter", "defocus"},
  };
  for (const auto& [name_space, function, program, adapter, route] : expected) {
    const auto* effect = registry.get(name_space, function);
    REQUIRE(effect != nullptr);
    bool found = false;
    for (std::size_t index = 0; index < effect->passes.size(); ++index) {
      if (effect->passes[index].program != program) continue;
      found = true;
      const auto admission = registry.admission(*effect, index);
      REQUIRE(admission.identity.program_key == std::string(name_space) + "/" + function + ":" + program);
      REQUIRE(admission.status == noisemaker::graph::AvailabilityStatus::scatter);
      REQUIRE(admission.scatter.has_value());
      REQUIRE(admission.scatter->adapter == adapter);
      REQUIRE(admission.scatter->outputs.size() == 1);
      REQUIRE(admission.scatter->outputs[0].physical_name == "fragColor");
      REQUIRE(admission.scatter->outputs[0].logical_route ==
              (std::string(name_space) == "render" && std::string(function) == "pointsBillboardRender"
                   ? effect->passes[index].outputs[0].second : route));
      REQUIRE(admission.scatter->outputs[0].cpp_type == "glsl::Vec4");
    }
    REQUIRE(found);
  }
}

TEST(effect_registry_rejects_forged_reference_metadata_and_provenance) {
  auto metadata = noisemaker::effects::effect_catalog();
  metadata.reference_passes[0].authority_pass.name = "forged";
  REQUIRE_THROWS_AS(EffectRegistry(metadata), std::invalid_argument);
  auto provenance = noisemaker::effects::effect_catalog();
  provenance.provenance.corpus_revision = "forged";
  REQUIRE_THROWS_AS(EffectRegistry(provenance), std::invalid_argument);
  auto scatter = noisemaker::effects::effect_catalog();
  scatter.scatter->outputs[0].logical_route = "forged";
  REQUIRE_THROWS_AS(EffectRegistry(scatter), std::invalid_argument);
}

TEST(effect_registry_preserves_complete_alias_census) {
  const auto& catalog = noisemaker::effects::effect_catalog();
  std::size_t aliases = 0;
  for (const auto& effect : catalog.definitions) {
    auto expected = noisemaker::dsl::renamed_input_aliases_for(effect.id);
    if (effect.id == "points/dla" || effect.id == "points/flow" || effect.id == "points/physarum") {
      expected.emplace_back("fieldTex", "heightTex");
    }
    REQUIRE(effect.parameter_aliases == expected);
    aliases += expected.size();
  }
  REQUIRE(catalog.definitions.size() == 203);
  REQUIRE(aliases == 48);
}

TEST(effect_registry_rejects_duplicate_reference_triple_and_order_mutation) {
  auto duplicate = noisemaker::effects::effect_catalog();
  duplicate.reference_passes.push_back(duplicate.reference_passes.front());
  REQUIRE_THROWS_AS(EffectRegistry(duplicate), std::invalid_argument);
  auto swapped = noisemaker::effects::effect_catalog();
  std::swap(swapped.reference_passes[0], swapped.reference_passes[1]);
  REQUIRE_THROWS_AS(EffectRegistry(swapped), std::invalid_argument);
}

TEST(effect_registry_rejects_copied_production_catalog_without_private_capability) {
  auto copied = noisemaker::effects::effect_catalog();
  REQUIRE_THROWS_AS(EffectRegistry(copied), std::invalid_argument);

  noisemaker::effects::EffectCatalog assigned;
  assigned = noisemaker::effects::effect_catalog();
  REQUIRE_THROWS_AS(EffectRegistry(assigned), std::invalid_argument);
}

TEST(effect_registry_rejects_copied_catalog_parameter_mutation) {
  auto parameter_name = noisemaker::effects::effect_catalog();
  parameter_name.definitions.front().parameters.front().name = "forged_parameter";
  REQUIRE_THROWS_AS(EffectRegistry(parameter_name), std::invalid_argument);

  auto parameter_default = noisemaker::effects::effect_catalog();
  parameter_default.definitions.front().parameters.front().default_value = Value::number_value(999.0);
  REQUIRE_THROWS_AS(EffectRegistry(parameter_default), std::invalid_argument);
}

TEST(effect_registry_rejects_copied_catalog_pass_and_texture_mutation) {
  auto pass = noisemaker::effects::effect_catalog();
  pass.definitions.front().passes.front().raw.push_back({"forged", Value::boolean_value(true)});
  REQUIRE_THROWS_AS(EffectRegistry(pass), std::invalid_argument);

  auto texture = noisemaker::effects::effect_catalog();
  const auto texture_effect = std::find_if(texture.definitions.begin(), texture.definitions.end(),
                                           [](const auto& effect) { return !effect.textures.empty(); });
  REQUIRE(texture_effect != texture.definitions.end());
  texture_effect->textures.front().name = "forged_texture";
  REQUIRE_THROWS_AS(EffectRegistry(texture), std::invalid_argument);
}

TEST(effect_registry_binds_depth_keys_from_each_authenticated_pass_define) {
  EffectRegistry registry(noisemaker::effects::effect_catalog());
  const auto* effect = registry.get("render", "pointsBillboardRender");
  REQUIRE(effect != nullptr);
  for (std::size_t index = 0; index < 2U; ++index) {
    const auto& pass = effect->passes[index];
    const auto admission = registry.admission(*effect, index);
    REQUIRE(admission.identity.program_key == "render/pointsBillboardRender:depthKeys");
    REQUIRE(admission.authority_pass.defines.has_value());
    const auto binding = std::find_if(admission.uniforms.begin(), admission.uniforms.end(),
        [](const auto& item) { return item.name == "VIEW_MODE"; });
    REQUIRE(binding != admission.uniforms.end());
    REQUIRE(binding->source == "pass_derived");
    REQUIRE(binding->source_name == "typed_pass_define");
    noisemaker::glsl::UniformValue value;
    const noisemaker::graph::EffectStep step;
    const noisemaker::graph::BindingMaterializationContext context;
    REQUIRE(noisemaker::graph::resolve_authenticated_pass_derived(
        nullptr, "typed_pass_define", "VIEW_MODE", step, admission, pass, context, value));
    REQUIRE(std::get<std::int32_t>(value) == static_cast<std::int32_t>(index + 1U));
    auto forged = pass;
    forged.defines = Value::object_value({{"VIEW_MODE", Value::number_value(3.0)}});
    REQUIRE(!noisemaker::graph::resolve_authenticated_pass_derived(
        nullptr, "typed_pass_define", "VIEW_MODE", step, admission, forged, context, value));
    forged = pass;
    forged.defines.reset();
    REQUIRE(!noisemaker::graph::resolve_authenticated_pass_derived(
        nullptr, "typed_pass_define", "VIEW_MODE", step, admission, forged, context, value));
    auto foreign = admission;
    foreign.identity.program_key = "foreign:depthKeys";
    REQUIRE(!noisemaker::graph::resolve_authenticated_pass_derived(
        nullptr, "typed_pass_define", "VIEW_MODE", step, foreign, pass, context, value));
  }
}

TEST(effect_registry_rejects_missing_scatter_pass_defines) {
  auto catalog = noisemaker::effects::effect_catalog();
  const auto row = std::find_if(catalog.reference_passes.begin(), catalog.reference_passes.end(),
      [](const auto& item) {
        return item.effect_id == "render/pointsRender" && item.pass_name == "deposit_0";
      });
  REQUIRE(row != catalog.reference_passes.end());
  REQUIRE(row->authority_pass.defines.has_value());
  row->authority_pass.defines.reset();
  REQUIRE_THROWS_AS(EffectRegistry(catalog), std::invalid_argument);
}

TEST(effect_registry_authenticates_viewport_presence_and_value) {
  const auto reference = [](auto& catalog) {
    return std::find_if(catalog.reference_passes.begin(), catalog.reference_passes.end(),
        [](const auto& row) { return row.effect_id == "synth3d/noise3d" && row.pass_name == "precompute"; });
  };
  const auto& catalog = noisemaker::effects::effect_catalog();
  const auto row = reference(catalog);
  REQUIRE(row != catalog.reference_passes.end());
  REQUIRE(row->authority_pass.viewport.has_value());
  EffectRegistry registry(catalog);
  const auto* effect = registry.get("synth3d", "noise3d");
  REQUIRE(effect != nullptr);
  const auto admission = registry.admission(*effect, 0U);
  REQUIRE(admission.authority_pass.viewport.has_value());
  REQUIRE(admission.authority_pass.viewport->kind == noisemaker::effects::ValueKind::object);
  REQUIRE(admission.authority_pass.viewport->object.size() == 2U);

  auto omitted = noisemaker::effects::effect_catalog();
  reference(omitted)->authority_pass.viewport.reset();
  REQUIRE_THROWS_AS(EffectRegistry(omitted), std::invalid_argument);
  auto forged = noisemaker::effects::effect_catalog();
  reference(forged)->authority_pass.viewport = Value::object_value({{"width", Value::string_value("screen")}});
  REQUIRE_THROWS_AS(EffectRegistry(forged), std::invalid_argument);

  auto omitted_canonical = noisemaker::effects::effect_catalog();
  const auto canonical = std::find_if(omitted_canonical.canonical_programs.begin(),
      omitted_canonical.canonical_programs.end(), [](const auto& item) {
        return item.program_key == "synth3d/noise3d:precompute";
      });
  REQUIRE(canonical != omitted_canonical.canonical_programs.end());
  for (auto& field : canonical->raw) {
    if (field.first != "authority_pass") continue;
    field.second.object.erase(std::remove_if(field.second.object.begin(), field.second.object.end(),
        [](const auto& item) { return item.first == "viewport"; }), field.second.object.end());
  }
  REQUIRE_THROWS_AS(EffectRegistry(omitted_canonical), std::invalid_argument);
}

TEST(effect_registry_default_catalog_moves_remain_custom) {
  noisemaker::effects::EffectCatalog original;
  original.definitions.push_back(source_effect());
  noisemaker::effects::EffectCatalog moved(std::move(original));
  EffectRegistry move_registry(moved);
  REQUIRE(!move_registry.manifest_backed());

  noisemaker::effects::EffectCatalog assigned;
  assigned = std::move(moved);
  EffectRegistry assignment_registry(assigned);
  REQUIRE(!assignment_registry.manifest_backed());
}

TEST(effect_registry_accepts_every_repaired_dither_palette) {
  EffectRegistry registry(noisemaker::effects::effect_catalog());
  const auto* effect = registry.get("filter", "dither");
  REQUIRE(effect != nullptr);
  for (int palette = 0; palette <= 9; ++palette) {
    const auto normalized = registry.normalize(*effect, {{"palette", PlanValue::number_value(palette)}});
    const auto found = std::find_if(normalized.values.begin(), normalized.values.end(),
        [](const auto& value) { return value.name == "palette"; });
    REQUIRE(found != normalized.values.end());
    REQUIRE(found->value.number == palette);
  }
}

TEST(effect_registry_resolves_declared_float_rotation_choices) {
  EffectRegistry registry(noisemaker::effects::effect_catalog());
  const std::array<std::pair<const char*, const char*>, 5> effects{{
      {"filter", "palette"}, {"filter", "historicPalette"},
      {"filter", "tetraColorArray"}, {"filter", "tetraCosine"},
      {"filter3d", "palette3d"}}};
  const std::array<std::pair<const char*, double>, 3> choices{{
      {"none", 0.0}, {"fwd", 1.0}, {"back", -1.0}}};
  for (const auto& [name_space, function] : effects) {
    const auto* effect = registry.get(name_space, function);
    REQUIRE(effect != nullptr);
    for (const auto& [name, expected] : choices) {
      const auto named = registry.normalize(
          *effect, {{"rotation", PlanValue::string_value(name)}});
      const auto numeric = registry.normalize(
          *effect, {{"rotation", PlanValue::number_value(expected)}});
      const auto rotation = [](const auto& arguments) -> const PlanValue& {
        const auto found = std::find_if(arguments.values.begin(), arguments.values.end(),
            [](const auto& argument) { return argument.name == "rotation"; });
        REQUIRE(found != arguments.values.end());
        return found->value;
      };
      REQUIRE(rotation(named).kind == PlanValue::Kind::number);
      REQUIRE(rotation(named).number == expected);
      REQUIRE(rotation(named).number == rotation(numeric).number);
    }
    REQUIRE_THROWS_AS(registry.normalize(
        *effect, {{"rotation", PlanValue::string_value("unknown")}}), std::invalid_argument);
    REQUIRE_THROWS_AS(registry.normalize(
        *effect, {{"rotation", PlanValue::boolean_value(true)}}), std::invalid_argument);
  }
}

TEST(dither_palette_endpoints_match_repaired_cpu_authority_and_repeat) {
  // Captured from immutable CPU 26d6f42be38da7172f602373e844f85a8155356f.
  // White/black nearest palette colors at threshold +/-0.5, 3x2 pixels.
  constexpr std::array<std::array<std::array<unsigned char, 4>, 2>, 9> endpoints{{
      {{{{255, 255, 255, 255}}, {{0, 0, 0, 255}}}},
      {{{{156, 189, 15, 255}}, {{15, 56, 15, 255}}}},
      {{{{255, 153, 0, 255}}, {{0, 0, 0, 255}}}},
      {{{{255, 241, 232, 255}}, {{0, 0, 0, 255}}}},
      {{{{255, 255, 255, 255}}, {{0, 0, 0, 255}}}},
      {{{{255, 255, 255, 255}}, {{0, 0, 0, 255}}}},
      {{{{255, 255, 255, 255}}, {{0, 0, 0, 255}}}},
      {{{{255, 255, 255, 255}}, {{0, 0, 0, 255}}}},
      {{{{255, 255, 255, 255}}, {{0, 0, 0, 255}}}}
  }};
  noisemaker::Renderer renderer;
  noisemaker::graph::ExecutionInputs options;
  options.width = 3U;
  options.height = 2U;
  for (int palette = 1; palette <= 9; ++palette) {
    for (const int color : {1, 0, 1, 0}) {
      const std::string source = "search synth, filter\nsolid(color: [" +
          std::to_string(color) + ", " + std::to_string(color) + ", " +
          std::to_string(color) + "]).dither(palette: " + std::to_string(palette) +
          ", threshold: " + (color ? "0.5" : "-0.5") + ").write(o0)\nrender(o0)\n";
      const auto result = renderer.render(source, options, "dither-palette-endpoints.dsl");
      for (const auto value : result.surface().data()) REQUIRE(std::isfinite(value));
      const auto bytes = result.to_rgba8();
      REQUIRE(bytes.size() == 24U);
      const auto& expected = endpoints[static_cast<std::size_t>(palette - 1)][color ? 0U : 1U];
      for (std::size_t lane = 0; lane < bytes.size(); ++lane) REQUIRE(bytes[lane] == expected[lane % 4U]);
    }
  }
}
