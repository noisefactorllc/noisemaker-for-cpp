#include "test_harness.hpp"

#include "noisemaker/dsl/compiler.hpp"
#include "noisemaker/effects/registry.hpp"
#include "noisemaker/graph/execution_plan.hpp"
#include "noisemaker/renderer.hpp"

#include <string>
#include <vector>

namespace {

using noisemaker::effects::CooperatingGroupDefinition;
using noisemaker::effects::EffectDefinition;
using noisemaker::effects::EffectRegistry;
using noisemaker::effects::PassDefinition;
using noisemaker::effects::TextureDefinition;
using noisemaker::graph::StepStateScope;

EffectDefinition make_stateful(const std::string& ns, const std::string& fn,
                               const std::string& kind, const std::string& domain,
                               const std::string& global_tex,
                               std::vector<CooperatingGroupDefinition> groups = {},
                               bool has_input = false) {
  EffectDefinition def;
  def.id = ns + "/" + fn;
  def.name_space = ns;
  def.function = fn;
  def.kind = kind;
  def.domain = domain;
  def.cooperating_groups = std::move(groups);
  if (!global_tex.empty()) {
    TextureDefinition tex;
    tex.name = global_tex;
    def.textures.push_back(tex);
  }
  PassDefinition pass;
  pass.name = "main";
  pass.program = fn;
  if (has_input) pass.inputs = {{"inputTex", "inputTex"}};
  if (!global_tex.empty()) {
    pass.inputs.push_back({"stateTex", global_tex});
    pass.outputs.push_back({"stateOut", global_tex});
  }
  pass.outputs.push_back({"fragColor", "outputTex"});
  def.passes.push_back(pass);
  return def;
}

std::string find_key(const std::vector<std::pair<std::string, std::string>>& list,
                     std::string_view name) {
  for (const auto& [k, v] : list) {
    if (k == name) return v;
  }
  return {};
}

}  // namespace

TEST(element_state_key_uses_id_at_resolved_namespaced_op) {
  REQUIRE(noisemaker::graph::element_state_key("rd1", "synth.reactionDiffusion") ==
          "id_rd1@synth.reactionDiffusion");
  REQUIRE(noisemaker::graph::element_state_key("ca", "synth3d.cellularAutomata3d") ==
          "id_ca@synth3d.cellularAutomata3d");
}

TEST(private_globals_never_share_by_name_match_alone_in_2x) {
  // 2D and 3D cellular automata declaring the same private `global_ca_state` texture
  // must keep isolated state scopes in one chain (never shared by name match alone).
  auto ca2d = make_stateful("synth", "ca2d", "generator", "image", "global_ca_state");
  auto ca3d = make_stateful("synth3d", "ca3d", "filter", "image", "global_ca_state", {}, true);
  EffectRegistry registry({ca2d, ca3d});

  const auto plan = noisemaker::dsl::compile(
      "search synth, synth3d\nca2d().ca3d().write(o0)\n", registry);
  const auto scopes = noisemaker::graph::resolve_state_scopes(plan);
  REQUIRE(scopes.size() == 2U);
  const std::string key0 = find_key(scopes[0].own_state, "global_ca_state");
  const std::string key1 = find_key(scopes[1].own_state, "global_ca_state");
  REQUIRE(key0 == "global_ca_state_chain_0");
  REQUIRE(key1 == "global_ca_state_chain_0_node_1");
  REQUIRE(key0 != key1);
  REQUIRE(scopes[0].shared_state.empty());
  REQUIRE(scopes[1].shared_state.empty());
}

TEST(element_id_keys_own_state_and_replacement_op_gets_distinct_key) {
  auto rd = make_stateful("synth", "rd", "generator", "image", "global_state");
  auto ca = make_stateful("synth", "ca", "generator", "image", "global_state");
  EffectRegistry registry({rd, ca});

  const auto plan_rd = noisemaker::dsl::compile(
      "search synth\nrd(_id: \"slot\").write(o0)\n", registry);
  const auto plan_ca = noisemaker::dsl::compile(
      "search synth\nca(_id: \"slot\").write(o0)\n", registry);
  const auto scopes_rd = noisemaker::graph::resolve_state_scopes(plan_rd);
  const auto scopes_ca = noisemaker::graph::resolve_state_scopes(plan_ca);
  REQUIRE(scopes_rd.size() == 1U && scopes_ca.size() == 1U);
  REQUIRE(scopes_rd[0].element_key == "id_slot@synth.rd");
  REQUIRE(scopes_ca[0].element_key == "id_slot@synth.ca");
  REQUIRE(find_key(scopes_rd[0].own_state, "global_state") == "global_state_id_slot@synth.rd");
  REQUIRE(find_key(scopes_ca[0].own_state, "global_state") == "global_state_id_slot@synth.ca");
  REQUIRE(find_key(scopes_rd[0].own_state, "global_state") !=
          find_key(scopes_ca[0].own_state, "global_state"));
}

TEST(cooperating_groups_share_declared_resources_and_key_by_owner_id) {
  CooperatingGroupDefinition mesh_owner{"mesh", "host-filled", {{"global_mesh_pos", "host-filled"}}};
  CooperatingGroupDefinition mesh_reader{"mesh", "reader", {{"global_mesh_pos", "read"}}};
  auto loader = make_stateful("render", "meshLoad", "generator", "image", "global_mesh_pos", {mesh_owner});
  auto renderer = make_stateful("render", "meshDraw", "filter", "image", "", {mesh_reader}, true);
  renderer.passes[0].inputs.push_back({"meshPos", "global_mesh_pos"});
  EffectRegistry registry({loader, renderer});

  const auto plan = noisemaker::dsl::compile(
      "search render\nmeshLoad(_id: \"m0\").meshDraw().write(o0)\n", registry);
  const auto scopes = noisemaker::graph::resolve_state_scopes(plan);
  REQUIRE(scopes.size() == 2U);
  REQUIRE(find_key(scopes[0].own_state, "global_mesh_pos") ==
          "global_mesh_pos_id_m0@render.meshLoad");
  REQUIRE(find_key(scopes[1].shared_state, "global_mesh_pos") ==
          "global_mesh_pos_id_m0@render.meshLoad");
  REQUIRE(scopes[1].own_state.empty());
}

TEST(particle_pipelines_scope_to_owning_emitter_and_reset_on_second_emitter) {
  CooperatingGroupDefinition p_owner{"particles", "owner", {{"global_xyz", "write"}}};
  CooperatingGroupDefinition p_rw{"particles", "reader-writer", {{"global_xyz", "read-write"}}};
  auto emit = make_stateful("render", "emit", "generator", "image", "global_xyz", {p_owner});
  auto step = make_stateful("points", "step", "filter", "image", "", {p_rw}, true);
  step.passes[0].inputs.push_back({"xyzTex", "global_xyz"});
  step.passes[0].outputs.push_back({"xyzOut", "global_xyz"});
  auto emit2 = make_stateful("render", "emit2", "filter", "image", "global_xyz", {p_owner}, true);
  EffectRegistry registry({emit, step, emit2});

  const auto plan = noisemaker::dsl::compile(
      "search render, points\nemit(_id: \"e1\").step().emit2(_id: \"e2\").step().write(o0)\n",
      registry);
  const auto scopes = noisemaker::graph::resolve_state_scopes(plan);
  REQUIRE(scopes.size() == 4U);
  REQUIRE(find_key(scopes[0].own_state, "global_xyz") == "global_xyz_id_e1@render.emit");
  REQUIRE(find_key(scopes[1].shared_state, "global_xyz") == "global_xyz_id_e1@render.emit");
  REQUIRE(find_key(scopes[2].own_state, "global_xyz") == "global_xyz_id_e2@render.emit2");
  REQUIRE(find_key(scopes[3].shared_state, "global_xyz") == "global_xyz_id_e2@render.emit2");
}

TEST(catalog_particle_renderer_shares_emitter_state_across_an_inline_solid) {
  const EffectRegistry registry(noisemaker::effects::effect_catalog());
  for (const std::string middle : {"", ".solid()"}) {
    const auto plan = noisemaker::dsl::compile(
        "search synth, render\nnoise().pointsEmit(stateSize: x64)" + middle +
            ".pointsRender().write(o0)\nrender(o0)\n",
        registry);
    const auto scopes = noisemaker::graph::resolve_state_scopes(plan);
    REQUIRE(scopes.size() == (middle.empty() ? 3U : 4U));
    const auto& emitter = scopes.at(1);
    const auto& renderer = scopes.back();
    REQUIRE(emitter.effect_id == "render/pointsEmit");
    REQUIRE(renderer.effect_id == "render/pointsRender");
    if (!middle.empty()) REQUIRE(scopes.at(2).effect_id == "synth/solid");
    for (const std::string texture : {"global_xyz", "global_rgba"}) {
      const auto owner = find_key(emitter.own_state, texture);
      REQUIRE(owner == texture + "_chain_0_node_1");
      REQUIRE(find_key(renderer.shared_state, texture) == owner);
      REQUIRE(find_key(renderer.own_state, texture).empty());
    }
  }
}

TEST(program_seed_draws_follow_particle_ids_and_preserve_owner_routes) {
  const EffectRegistry registry(noisemaker::effects::effect_catalog());
  const auto check = [&](std::string directive, std::string emitter, int noise_seed,
                         int emitter_seed, int matrix_seed, const std::string& suffix) {
    const auto plan = noisemaker::dsl::compile(
        "search synth, points, render\n" + directive + "noise().pointsEmit(" + emitter +
            ").life().pointsRender().write(o0)\nrender(o0)\n",
        registry);
    const auto& steps = plan.chains.at(0).steps;
    const auto value = [&](std::size_t index, std::string_view name) {
      const auto& effect = std::get<noisemaker::graph::EffectStep>(steps.at(index));
      for (const auto& param : effect.params) {
        if (param.name == name) {
          REQUIRE(param.value.kind == noisemaker::graph::PlanValue::Kind::number);
          return param.value.number;
        }
      }
      throw std::runtime_error("missing seed parameter");
    };
    REQUIRE(value(0, "seed") == noise_seed);
    REQUIRE(value(1, "seed") == emitter_seed);
    REQUIRE(value(2, "matrixSeed") == matrix_seed);
    const auto scopes = noisemaker::graph::resolve_state_scopes(plan);
    REQUIRE(scopes.size() == 4U);
    for (const std::string texture : {"global_xyz", "global_vel", "global_rgba"}) {
      const auto key = texture + suffix;
      REQUIRE(find_key(scopes[1].own_state, texture) == key);
      REQUIRE(find_key(scopes[2].shared_state, texture) == key);
      if (texture != "global_vel") REQUIRE(find_key(scopes[3].shared_state, texture) == key);
    }
  };
  check("", "", 1, 0, 42, "_chain_0_node_1");
  check("seed 7\n", "", 8, 93, 210, "_chain_0_node_1");
  check("seed 7\n", "_id: \"emit\"", 8, 39, 210, "_id_emit@render.pointsEmit");
  check("seed 7\n", "seed: 12", 8, 12, 210, "_chain_0_node_1");
  check("seed 0;\n", "", 88, 19, 950, "_chain_0_node_1");
  check("seed 4294967295\n", "", 67, 100, 946, "_chain_0_node_1");
}

TEST(program_seed_matches_inherited_noise_fixture_through_render) {
  const noisemaker::Renderer renderer;
  auto plan = renderer.compile("search synth\nseed 9\nnoise().write(o0)\nrender(o0)");
  auto& noise = std::get<noisemaker::graph::EffectStep>(plan.chains.at(0).steps.at(0));
  REQUIRE(noise.explicit_params.empty());
  REQUIRE(noise.inherited_seeds == std::vector<std::string>{"seed"});
  REQUIRE(noisemaker::graph::validate_execution_plan(plan));
  // seeded-agreement.json: synth.noise@noise_1/seed/inherit draws 1129961430.
  noisemaker::RenderOptions opts;
  opts.width = opts.height = 8U;
  opts.seed = 17;
  const auto inherited = renderer.render(plan, opts).to_rgba8();
  REQUIRE(inherited == renderer.render("search synth\nnoise(seed: 31).write(o0)", opts).to_rgba8());
  const auto unseeded = renderer.render("search synth\nnoise().write(o0)", opts).to_rgba8();
  REQUIRE(unseeded == renderer.render("search synth\nnoise(seed: 17).write(o0)", opts).to_rgba8());
  REQUIRE(inherited != unseeded);
  REQUIRE(unseeded == renderer.render("search synth\nseed 9\nnoise(seed: 17).write(o0)", opts).to_rgba8());
  noise.inherited_seeds.clear();
  REQUIRE(!noisemaker::graph::validate_execution_plan(plan));
}

TEST(program_seed_reserves_labels_and_counts_repeated_calls) {
  const noisemaker::Renderer renderer;
  const auto check = [&](const std::string& calls, const std::string& code, int first, int second) {
    const auto plan = renderer.compile("search synth\nseed 5\n" + calls + "\nnoise().write(o0)\n");
    REQUIRE(plan.diagnostics.size() == 1U);
    REQUIRE(plan.diagnostics.front().code == code);
    std::vector<double> seeds;
    for (const auto& chain : plan.chains) {
      const auto& step = std::get<noisemaker::graph::EffectStep>(chain.steps.at(0));
      for (const auto& param : step.params) {
        if (param.name == "seed") seeds.push_back(param.value.number);
      }
    }
    REQUIRE(seeds.size() == 3U);
    REQUIRE(seeds[0] == first);
    REQUIRE(seeds[1] == second);
    REQUIRE(seeds[2] == 69);
  };
  check("noise().write(o1)\nnoise(_id: \"noise_1\").write(o2)", "S014", 64, 84);
  check("noise(_id: \"one\").write(o1)\nnoise(_id: \"one\").write(o2)", "S010", 32, 42);
}

TEST(program_seed_rejects_invalid_values_and_placement_with_p011) {
  const EffectRegistry registry(noisemaker::effects::effect_catalog());
  const auto reject = [&](const std::string& prefix, std::size_t line, std::size_t column) {
    try {
      static_cast<void>(noisemaker::dsl::compile(prefix + "\nnoise().write(o0)\n", registry));
    } catch (const noisemaker::dsl::DslError& error) {
      REQUIRE(error.code == "P011");
      REQUIRE(error.line == line);
      REQUIRE(error.column == column);
      return;
    }
    throw std::runtime_error("expected invalid seed directive");
  };
  reject("seed 7\nsearch synth", 1, 1);
  reject("search synth\nseed 1\nseed 2", 3, 1);
  reject("search synth\nnoise().write(o1)\nseed 7", 3, 1);
  reject("search synth\nseed 7.5", 2, 6);
  reject("search synth\nseed -1", 2, 6);
  reject("search synth\nseed 4294967296", 2, 6);
}

TEST(cellular_automata_2d_and_3d_render_with_isolated_state_in_one_program) {
  const noisemaker::Renderer renderer;
  noisemaker::RenderOptions opts;
  opts.width = 8U;
  opts.height = 8U;
  opts.time = 0.25;
  opts.seed = 1.0;
  const auto combined = renderer.render(
      "search synth, synth3d, render, mixer\n"
      "cellularAutomata3d(volumeSize: x16).render3d().write(o1)\n"
      "cellularAutomata(zoom: x8).blendMode(tex: read(o1)).write(o0)\n"
      "render(o0)\n",
      opts);
  REQUIRE(combined.to_rgba8().size() == 8U * 8U * 4U);
}

TEST(feedback_history_follows_label_across_inserted_output) {
  const EffectRegistry registry(noisemaker::effects::effect_catalog());
  const auto history = [&](const std::string& source, std::size_t index) {
    const auto plan = noisemaker::dsl::compile(source, registry);
    const auto scopes = noisemaker::graph::resolve_state_scopes(plan);
    REQUIRE(!scopes.empty());
    const auto& scope = scopes.back();
    REQUIRE(scope.effect_id == "filter/feedback");
    const auto& step = std::get<noisemaker::graph::EffectStep>(
        plan.chains.at(scope.chain_index).steps.at(scope.step_index));
    REQUIRE(step.step_index == index);
    REQUIRE(step.state_key.has_value());
    REQUIRE(step.state_key == scope.element_key);
    const auto& passes = plan.effects.at(step.snapshot_index).definition.passes;
    REQUIRE(passes.size() == 2U);
    const auto read = find_key(passes[0].inputs, "selfTex");
    const auto write = find_key(passes[1].outputs, "fragColor");
    REQUIRE(read == "_selfTex");
    REQUIRE(write == read);
    return std::pair{*step.state_key, read};
  };

  const auto hero = history(
      "search synth, filter\nnoise().feedback(_id: \"hero\").write(o0)\nrender(o0)\n", 1U);
  const auto moved = history(
      "search synth, filter\nnoise().write(o1)\nnoise().feedback(_id: \"hero\").write(o0)\nrender(o0)\n", 3U);
  const auto other = history(
      "search synth, filter\nnoise().write(o1)\nnoise().feedback(_id: \"other\").write(o0)\nrender(o0)\n", 3U);
  REQUIRE(hero.first == "id_hero@filter.feedback");
  REQUIRE(moved == hero);
  REQUIRE(other.first == "id_other@filter.feedback");
  REQUIRE(other != moved);
}

TEST(duplicate_element_id_keys_only_first_stateful_element) {
  const EffectRegistry registry(noisemaker::effects::effect_catalog());

  // Duplicate _id across two chains: first reactionDiffusion keeps the key,
  // second falls back to chain_1 positional state scope.
  {
    const auto plan = noisemaker::dsl::compile(
        "search synth\n"
        "reactionDiffusion(_id: \"rd\").write(o0)\n"
        "reactionDiffusion(_id: \"rd\").write(o1)\n"
        "render(o0)\n",
        registry);
    const auto scopes = noisemaker::graph::resolve_state_scopes(plan);
    REQUIRE(scopes.size() == 2U);
    REQUIRE(scopes[0].identity == "rd");
    REQUIRE(scopes[0].element_key == "id_rd@synth.reactionDiffusion");
    REQUIRE(find_key(scopes[0].own_state, "global_rd_state") ==
            "global_rd_state_id_rd@synth.reactionDiffusion");
    REQUIRE(!scopes[1].identity.has_value());
    REQUIRE(!scopes[1].element_key.has_value());
    REQUIRE(find_key(scopes[1].own_state, "global_rd_state") == "global_rd_state_chain_1");
  }

  // Three cellularAutomata instances sharing one _id in the same chain all get
  // distinct state scopes (first keyed, second chain_0, third chain_0_node_2).
  {
    const auto plan = noisemaker::dsl::compile(
        "search synth\n"
        "cellularAutomata(_id: \"ca\").cellularAutomata(_id: \"ca\").cellularAutomata(_id: \"ca\").write(o0)\n"
        "render(o0)\n",
        registry);
    const auto scopes = noisemaker::graph::resolve_state_scopes(plan);
    REQUIRE(scopes.size() == 3U);
    REQUIRE(scopes[0].identity == "ca");
    REQUIRE(scopes[0].element_key == "id_ca@synth.cellularAutomata");
    REQUIRE(find_key(scopes[0].own_state, "global_ca_state") ==
            "global_ca_state_id_ca@synth.cellularAutomata");
    REQUIRE(!scopes[1].identity.has_value());
    REQUIRE(!scopes[1].element_key.has_value());
    REQUIRE(find_key(scopes[1].own_state, "global_ca_state") == "global_ca_state_chain_0");
    REQUIRE(!scopes[2].identity.has_value());
    REQUIRE(!scopes[2].element_key.has_value());
    REQUIRE(find_key(scopes[2].own_state, "global_ca_state") == "global_ca_state_chain_0_node_2");
  }

  // Duplicate _id on filter/feedback across two chains keys only the first.
  {
    const auto plan = noisemaker::dsl::compile(
        "search synth, filter\n"
        "noise().feedback(_id: \"fb\").write(o1)\n"
        "noise().feedback(_id: \"fb\").write(o0)\n"
        "render(o0)\n",
        registry);
    const auto scopes = noisemaker::graph::resolve_state_scopes(plan);
    REQUIRE(scopes.size() == 4U);
    REQUIRE(scopes[1].identity == "fb");
    REQUIRE(scopes[1].element_key == "id_fb@filter.feedback");
    REQUIRE(!scopes[3].identity.has_value());
    REQUIRE(!scopes[3].element_key.has_value());
  }

  // Legacy 1.x edition still keys only the first claimant of a duplicate _id.
  {
    const auto plan = noisemaker::dsl::compile(
        "search synth\n"
        "shaders 1\n"
        "reactionDiffusion(_id: \"rd\").write(o0)\n"
        "reactionDiffusion(_id: \"rd\").write(o1)\n"
        "render(o0)\n",
        registry);
    const auto scopes = noisemaker::graph::resolve_state_scopes(plan);
    REQUIRE(scopes.size() == 2U);
    REQUIRE(scopes[0].identity == "rd");
    REQUIRE(scopes[0].element_key == "id_rd@synth.reactionDiffusion");
    REQUIRE(find_key(scopes[0].own_state, "global_rd_state") ==
            "global_rd_state_id_rd@synth.reactionDiffusion");
    REQUIRE(!scopes[1].identity.has_value());
    REQUIRE(!scopes[1].element_key.has_value());
    REQUIRE(find_key(scopes[1].own_state, "global_rd_state") == "global_rd_state_chain_1");
  }

  // Legacy 1.x duplicate stateful filter in one chain isolates the second
  // instance under chain_0_node_2 (matching pinned CPU oracle).
  {
    const auto plan = noisemaker::dsl::compile(
        "search synth, filter\n"
        "shaders 1\n"
        "noise().watercolor(_id: \"w\").watercolor(_id: \"w\").write(o0)\n"
        "render(o0)\n",
        registry);
    const auto scopes = noisemaker::graph::resolve_state_scopes(plan);
    REQUIRE(scopes.size() == 3U);
    REQUIRE(scopes[1].identity == "w");
    REQUIRE(scopes[1].element_key == "id_w@filter.watercolor");
    REQUIRE(find_key(scopes[1].own_state, "global_wc_state") ==
            "global_wc_state_id_w@filter.watercolor");
    REQUIRE(!scopes[2].identity.has_value());
    REQUIRE(!scopes[2].element_key.has_value());
    REQUIRE(find_key(scopes[2].own_state, "global_wc_state") == "global_wc_state_chain_0_node_2");
  }
}

TEST(duplicate_element_id_claimed_by_io_or_inline_chain_leaves_later_stateful_effect_unkeyed) {
  const EffectRegistry registry(noisemaker::effects::effect_catalog());

  // read() claims _id before reactionDiffusion().
  {
    const auto plan = noisemaker::dsl::compile(
        "search synth\n"
        "noise().write(o1)\n"
        "read(o1, _id: \"x\").write(o2)\n"
        "reactionDiffusion(_id: \"x\").write(o0)\n"
        "render(o0)\n",
        registry);
    const auto scopes = noisemaker::graph::resolve_state_scopes(plan);
    REQUIRE(scopes.size() == 2U);
    REQUIRE(!scopes[1].identity.has_value());
    REQUIRE(!scopes[1].element_key.has_value());
    REQUIRE(find_key(scopes[1].own_state, "global_rd_state") == "global_rd_state_chain_2");
  }

  // write() claims _id before reactionDiffusion().
  {
    const auto plan = noisemaker::dsl::compile(
        "search synth\n"
        "noise().write(o1, _id: \"x\")\n"
        "reactionDiffusion(_id: \"x\").write(o0)\n"
        "render(o0)\n",
        registry);
    const auto scopes = noisemaker::graph::resolve_state_scopes(plan);
    REQUIRE(scopes.size() == 2U);
    REQUIRE(!scopes[1].identity.has_value());
    REQUIRE(!scopes[1].element_key.has_value());
    REQUIRE(find_key(scopes[1].own_state, "global_rd_state") == "global_rd_state_chain_1");
  }

  // write3d() claims _id before cellularAutomata3d().
  {
    const auto plan = noisemaker::dsl::compile(
        "search synth3d, render\n"
        "noise3d().write3d(vol0, geo0, _id: \"x\")\n"
        "cellularAutomata3d(_id: \"x\").render3d().write(o0)\n"
        "render(o0)\n",
        registry);
    const auto scopes = noisemaker::graph::resolve_state_scopes(plan);
    REQUIRE(scopes.size() == 3U);
    REQUIRE(!scopes[1].identity.has_value());
    REQUIRE(!scopes[1].element_key.has_value());
    REQUIRE(find_key(scopes[1].own_state, "global_ca_state") == "global_ca_state_chain_1");
  }

  // read3d() claims _id before reactionDiffusion().
  {
    const auto plan = noisemaker::dsl::compile(
        "search synth, synth3d, render\n"
        "noise3d().write3d(vol0, geo0)\n"
        "read3d(vol0, geo0, _id: \"x\").render3d().write(o1)\n"
        "reactionDiffusion(_id: \"x\").write(o0)\n"
        "render(o0)\n",
        registry);
    const auto scopes = noisemaker::graph::resolve_state_scopes(plan);
    REQUIRE(scopes.size() == 3U);
    REQUIRE(!scopes[2].identity.has_value());
    REQUIRE(!scopes[2].element_key.has_value());
    REQUIRE(find_key(scopes[2].own_state, "global_rd_state") == "global_rd_state_chain_2");
  }

  // Inline chain element claims _id before a later top-level reactionDiffusion().
  {
    const auto plan = noisemaker::dsl::compile(
        "search synth, mixer\n"
        "noise().blendMode(blendTex: noise(_id: \"a\")).write(o1)\n"
        "reactionDiffusion(_id: \"a\").write(o0)\n"
        "render(o0)\n",
        registry);
    const auto scopes = noisemaker::graph::resolve_state_scopes(plan);
    REQUIRE(scopes.size() == 3U);
    REQUIRE(!scopes[2].identity.has_value());
    REQUIRE(!scopes[2].element_key.has_value());
    REQUIRE(find_key(scopes[2].own_state, "global_rd_state") == "global_rd_state_chain_1");
  }

  // Inline chain argument compiles before its enclosing step, so the inner
  // reactionDiffusion keeps _id: "a" and the outer blendMode is unkeyed.
  {
    const auto plan = noisemaker::dsl::compile(
        "search synth, mixer\n"
        "noise().blendMode(_id: \"a\", blendTex: reactionDiffusion(_id: \"a\")).write(o0)\n"
        "render(o0)\n",
        registry);
    const auto scopes = noisemaker::graph::resolve_state_scopes(plan);
    REQUIRE(scopes.size() == 2U);
    REQUIRE(!scopes[1].identity.has_value());
    REQUIRE(!scopes[1].element_key.has_value());
  }
}

TEST(duplicate_element_id_on_cooperating_group_owner_falls_back_to_positional_scope) {
  // Mesh cooperating group: duplicate owner _id falls back to chain_1 for both
  // owner and reader, and a second owner in chain_1 does not hijack the group.
  {
    CooperatingGroupDefinition mesh_owner{"mesh", "host-filled", {{"global_mesh_pos", "host-filled"}}};
    CooperatingGroupDefinition mesh_reader{"mesh", "reader", {{"global_mesh_pos", "read"}}};
    auto loader = make_stateful("render", "meshLoad", "generator", "image", "global_mesh_pos", {mesh_owner});
    auto loader2 = make_stateful("render", "meshLoad2", "filter", "image", "global_mesh_pos", {mesh_owner}, true);
    auto renderer = make_stateful("render", "meshDraw", "filter", "image", "", {mesh_reader}, true);
    renderer.passes[0].inputs.push_back({"meshPos", "global_mesh_pos"});
    EffectRegistry registry({loader, loader2, renderer});

    const auto plan = noisemaker::dsl::compile(
        "search render\n"
        "meshLoad(_id: \"m0\").write(o1)\n"
        "meshLoad(_id: \"m0\").meshLoad2(_id: \"m1\").meshDraw().write(o0)\n"
        "render(o0)\n",
        registry);
    const auto scopes = noisemaker::graph::resolve_state_scopes(plan);
    REQUIRE(scopes.size() == 4U);
    REQUIRE(scopes[0].identity == "m0");
    REQUIRE(scopes[0].element_key == "id_m0@render.meshLoad");
    REQUIRE(find_key(scopes[0].own_state, "global_mesh_pos") ==
            "global_mesh_pos_id_m0@render.meshLoad");
    REQUIRE(!scopes[1].identity.has_value());
    REQUIRE(!scopes[1].element_key.has_value());
    REQUIRE(find_key(scopes[1].own_state, "global_mesh_pos") == "global_mesh_pos_chain_1");
    REQUIRE(scopes[2].identity == "m1");
    REQUIRE(scopes[2].element_key == "id_m1@render.meshLoad2");
    REQUIRE(find_key(scopes[2].own_state, "global_mesh_pos") == "global_mesh_pos_chain_1");
    REQUIRE(find_key(scopes[3].shared_state, "global_mesh_pos") == "global_mesh_pos_chain_1");
  }

  // Particle cooperating group: duplicate emitter _id uses chain_1_node_<globalStepIndex>.
  {
    CooperatingGroupDefinition p_owner{"particles", "owner", {{"global_xyz", "write"}}};
    CooperatingGroupDefinition p_rw{"particles", "reader-writer", {{"global_xyz", "read-write"}}};
    auto emit = make_stateful("render", "emit", "generator", "image", "global_xyz", {p_owner});
    auto step = make_stateful("points", "step", "filter", "image", "", {p_rw}, true);
    step.passes[0].inputs.push_back({"xyzTex", "global_xyz"});
    step.passes[0].outputs.push_back({"xyzOut", "global_xyz"});
    EffectRegistry registry({emit, step});

    const auto plan = noisemaker::dsl::compile(
        "search render, points\n"
        "emit(_id: \"e1\").write(o1)\n"
        "emit(_id: \"e1\").step().write(o0)\n"
        "render(o0)\n",
        registry);
    const auto scopes = noisemaker::graph::resolve_state_scopes(plan);
    REQUIRE(scopes.size() == 3U);
    REQUIRE(scopes[0].identity == "e1");
    REQUIRE(find_key(scopes[0].own_state, "global_xyz") == "global_xyz_id_e1@render.emit");
    REQUIRE(!scopes[1].identity.has_value());
    REQUIRE(!scopes[1].element_key.has_value());
    REQUIRE(find_key(scopes[1].own_state, "global_xyz") == "global_xyz_chain_1_node_2");
    REQUIRE(find_key(scopes[2].shared_state, "global_xyz") == "global_xyz_chain_1_node_2");
  }

  // Loop cooperating group: duplicate loopEnd writer _id falls back to chain_1.
  {
    CooperatingGroupDefinition l_reader{"loop", "reader", {{"global_accum", "read"}}};
    CooperatingGroupDefinition l_writer{"loop", "writer", {{"global_accum", "write"}}};
    auto src = make_stateful("synth", "src", "generator", "image", "");
    auto lb = make_stateful("render", "lb", "filter", "image", "", {l_reader}, true);
    lb.passes[0].inputs.push_back({"accumTex", "global_accum"});
    auto le = make_stateful("render", "le", "filter", "image", "global_accum", {l_writer}, true);
    EffectRegistry registry({src, lb, le});

    const auto plan = noisemaker::dsl::compile(
        "search synth, render\n"
        "src().lb().le(_id: \"lp\").write(o1)\n"
        "src().lb().le(_id: \"lp\").write(o0)\n"
        "render(o0)\n",
        registry);
    const auto scopes = noisemaker::graph::resolve_state_scopes(plan);
    REQUIRE(scopes.size() == 6U);
    REQUIRE(find_key(scopes[1].shared_state, "global_accum") == "global_accum_id_lp@render.le");
    REQUIRE(find_key(scopes[2].own_state, "global_accum") == "global_accum_id_lp@render.le");
    REQUIRE(scopes[2].identity == "lp");
    REQUIRE(find_key(scopes[4].shared_state, "global_accum") == "global_accum_chain_1");
    REQUIRE(find_key(scopes[5].own_state, "global_accum") == "global_accum_chain_1");
    REQUIRE(!scopes[5].identity.has_value());
    REQUIRE(!scopes[5].element_key.has_value());
  }
}
