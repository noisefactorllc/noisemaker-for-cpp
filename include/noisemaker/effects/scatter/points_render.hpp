#pragma once

// C++ port of `pointsRenderDepositAdapter` (noisemaker-for-cpu:
// src/effects/cpu/points-deposit.js) -- the scatter half of
// `render/pointsRender:deposit`. Golden-ratio density cull (evaluated
// BEFORE reading agent state, same order as upstream), then alive check,
// then the shared flat/ortho/perspective clip-center transform
// (`points_deposit::compute_clip_center`). Agent color is deposited
// unscaled (pointsRender has no `deposit` uniform).
//
// The cull and projection use float32 inputs at the JS rounding boundaries.

#include <cstddef>

#include "noisemaker/surface.hpp"
#include "noisemaker/effects/scatter/points_deposit_support.hpp"

namespace noisemaker::scatter::points_render {

struct Uniforms : points_deposit::ClipCenterUniforms {
  double density = 0.0;
};

// `xyz_tex`/`rgba_tex` mirror JS `inputs.xyzTex`/`rgbaTex`.
[[nodiscard]] std::size_t run_deposit(const Surface& xyz_tex, const Surface& rgba_tex, const Uniforms& uniforms,
                                       Surface& destination);

// Registers "render/pointsRender:deposit". Called from
// register_builtin_scatter_adapters().
void register_adapter();

}  // namespace noisemaker::scatter::points_render
