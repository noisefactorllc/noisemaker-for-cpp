#pragma once

#include <string_view>

#include "noisemaker/glsl_types.hpp"

namespace noisemaker::default_view {

// camera-contract.js defaultProgramCamera and renderer.js evaluateProgramViewGlobals.
// The default look-at frame has identity axes and a translation along Z.
inline constexpr float eye_z = 5.0F;
inline constexpr float ortho_height = 2.0F;
inline constexpr float near_plane = 0.1F;
inline constexpr float far_plane = 1000.0F;
inline constexpr double tan_half_fov = 0.5773502691896257;  // Math.tan((60 * Math.PI / 180) * 0.5)
inline constexpr float view_tan = static_cast<float>(tan_half_fov);
inline constexpr glsl::Vec3 position{0.0F, 0.0F, eye_z};
inline constexpr glsl::Mat4 matrix{
    glsl::Vec4(1, 0, 0, 0), glsl::Vec4(0, 1, 0, 0), glsl::Vec4(0, 0, 1, 0),
    glsl::Vec4(-0.0F, -0.0F, -eye_z, 1.0F)};

// ViewContext.latch projects with the unrounded aspect and FOV. The CPU
// adapter then uses the rounded projection, aspect and view globals.
struct Projection {
  double aspect;
  double x;
  double y;

  explicit Projection(double ratio) noexcept
      : aspect(static_cast<float>(ratio)),
        x(static_cast<float>((1.0 / tan_half_fov) / ratio)),
        y(static_cast<float>(1.0 / tan_half_fov)) {}
};

constexpr bool point_deposit(std::string_view key) noexcept {
  return key == "render/pointsRender:deposit" || key == "render/pointsBillboardRender:deposit";
}

constexpr bool view_shader(std::string_view key) noexcept {
  return key == "render/pointsBillboardRender:depthKeys" ||
         key == "render/renderLandscape3d:landscape" ||
         key == "render/renderLit3d:renderLit3d";
}

constexpr std::string_view scatter_type(std::string_view key, std::string_view name) noexcept {
  return point_deposit(key) && (name == "rotation" || name == "translation") ? "glsl::DVec3" : "double";
}

}  // namespace noisemaker::default_view
