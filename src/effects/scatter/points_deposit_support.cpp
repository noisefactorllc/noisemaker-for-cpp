#include "noisemaker/effects/scatter/points_deposit_support.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>

#include "noisemaker/fdlibm.hpp"
#include "../default_view.hpp"

namespace noisemaker::scatter::points_deposit {

double js_min(double a, double b) noexcept {
  if (std::isnan(a)) return a;
  if (std::isnan(b)) return b;
  if (a == 0.0 && b == 0.0) return (std::signbit(a) || std::signbit(b)) ? -0.0 : 0.0;
  return b < a ? b : a;
}

double js_max(double a, double b) noexcept {
  if (std::isnan(a)) return a;
  if (std::isnan(b)) return b;
  if (a == 0.0 && b == 0.0) return (!std::signbit(a) || !std::signbit(b)) ? 0.0 : -0.0;
  return a < b ? b : a;
}

std::int32_t to_int32_or_zero(double value) noexcept {
  if (!std::isfinite(value)) return 0;
  const double truncated = std::trunc(value);
  double modded = std::fmod(truncated, 4294967296.0);  // 2^32
  if (modded < 0) modded += 4294967296.0;
  const auto u = static_cast<std::uint32_t>(modded);
  std::int32_t signed_value;
  std::memcpy(&signed_value, &u, sizeof(signed_value));
  return signed_value;
}

Rgba texel_fetch_agent(const Surface& surface, std::int64_t sx, std::int64_t sy) noexcept {
  const auto width = static_cast<std::int64_t>(surface.width());
  const auto height = static_cast<std::int64_t>(surface.height());
  const std::int64_t x = sx < 0 ? 0 : (sx >= width ? width - 1 : sx);
  const std::int64_t shader_y = sy < 0 ? 0 : (sy >= height ? height - 1 : sy);
  const std::int64_t y = height - 1 - shader_y;
  const auto offset = static_cast<std::size_t>((y * width + x) * 4);
  const auto data = surface.data();
  return {data[offset], data[offset + 1], data[offset + 2], data[offset + 3]};
}

std::optional<std::size_t> scatter_point_pixel(double clip_x, double clip_y, double clip_w, std::int64_t dest_width,
                                                std::int64_t dest_height) noexcept {
  if (!(clip_w > 0.0)) return std::nullopt;
  const double ndc_x = clip_x / clip_w;
  const double ndc_y = clip_y / clip_w;
  const double gl_col = std::floor((ndc_x * 0.5 + 0.5) * static_cast<double>(dest_width));
  const double gl_row = std::floor((ndc_y * 0.5 + 0.5) * static_cast<double>(dest_height));
  if (!std::isfinite(gl_col) || !std::isfinite(gl_row)) return std::nullopt;
  if (gl_col < 0.0 || gl_col >= static_cast<double>(dest_width) || gl_row < 0.0 ||
      gl_row >= static_cast<double>(dest_height)) {
    return std::nullopt;
  }
  const double storage_row = static_cast<double>(dest_height) - 1.0 - gl_row;
  const double offset = (storage_row * static_cast<double>(dest_width) + gl_col) * 4.0;
  return static_cast<std::size_t>(offset);
}

std::optional<ClipCenter> compute_clip_center(double x, double y, double z, const ClipCenterUniforms& uniforms,
                                               std::int64_t dest_width, std::int64_t dest_height) noexcept {
  const std::int32_t view_mode = to_int32_or_zero(uniforms.view_mode);
  if (view_mode == 0) {
    return ClipCenter{x * 2.0 - 1.0, y * 2.0 - 1.0, 0.0, 0.0, 1.0};
  }

  const bool is_2d_system =
      view_mode == 1 && std::fabs(z) < 1.0 && x >= 0.0 && x <= 1.0 && y >= 0.0 && y <= 1.0;
  double px = x;
  double py = y;
  double pz = z;
  if (is_2d_system) {
    px = x - 0.5;
    py = y - 0.5;
    pz = 0.0;
  }

  px /= 40.0;
  py /= 40.0;
  pz /= 40.0;
  const double cos_x = fdlibm::cos(uniforms.rotation[0]);
  const double sin_x = fdlibm::sin(uniforms.rotation[0]);
  const double x1 = px;
  const double y1 = py * cos_x - pz * sin_x;
  const double z1 = py * sin_x + pz * cos_x;

  const double cos_y = fdlibm::cos(uniforms.rotation[1]);
  const double sin_y = fdlibm::sin(uniforms.rotation[1]);
  const double x2 = x1 * cos_y + z1 * sin_y;
  const double y2 = y1;
  const double z2 = -x1 * sin_y + z1 * cos_y;

  const double cos_z = fdlibm::cos(uniforms.rotation[2]);
  const double sin_z = fdlibm::sin(uniforms.rotation[2]);
  const double vx = x2 * cos_z - y2 * sin_z + uniforms.translation[0];
  const double vy = x2 * sin_z + y2 * cos_z + uniforms.translation[1];
  const double vz = z2 + uniforms.translation[2] - default_view::eye_z;
  const double camera_depth = -vz;
  const double camera_distance = std::sqrt(vx * vx + vy * vy + vz * vz);
  const double aspect = static_cast<float>(static_cast<double>(dest_width) / static_cast<double>(dest_height));
  double projected_scale = 1.0;
  double ndc_x;
  double ndc_y;
  if (view_mode == 2) {
    if (camera_depth <= 0.0025) return std::nullopt;
    ndc_x = vx / (camera_depth * default_view::view_tan * aspect);
    ndc_y = vy / (camera_depth * default_view::view_tan);
    projected_scale = (2.0 * uniforms.zoom) / (default_view::view_tan * 1.732050808 * camera_depth);
  } else {
    const double view_x = is_2d_system ? vx * 140.0 : vx;
    const double view_y = is_2d_system ? vy * 140.0 : vy;
    ndc_x = (2.0 * view_x) / (default_view::ortho_height * aspect);
    ndc_y = (2.0 * view_y) / default_view::ortho_height;
  }
  return ClipCenter{ndc_x * uniforms.zoom, ndc_y * uniforms.zoom, camera_depth, camera_distance, projected_scale};
}

double get_number_or(const glsl::Bindings& bindings, std::string_view name, double fallback) {
  try {
    return bindings.get_number(name);
  } catch (const glsl::KernelBindingError&) {
    return fallback;
  }
}

}  // namespace noisemaker::scatter::points_deposit
