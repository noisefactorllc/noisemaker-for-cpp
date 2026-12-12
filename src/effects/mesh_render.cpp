#include "noisemaker/effects/mesh_render.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <limits>
#include <numbers>
#include <stdexcept>
#include <vector>

#include "default_view.hpp"
#include "noisemaker/fdlibm.hpp"
#include "noisemaker/effects/catalog_types.hpp"
#include "noisemaker/glsl_runtime.hpp"
#include "noisemaker/graph/executor.hpp"
#include "noisemaker/js_number.hpp"
#include "noisemaker/numeric.hpp"
#include "noisemaker/surface.hpp"

// Operation-for-operation port of src/effects/cpu/mesh-render.js.
// All arithmetic locals stay double; r() marks exactly Math.fround calls.
namespace noisemaker::effects {
namespace {
using V3 = std::array<double, 3>;
using M3 = std::array<double, 9>;
[[nodiscard]] double r(double value) noexcept { return static_cast<double>(noisemaker::f32(value)); }
[[nodiscard]] V3 vec(double x, double y, double z) noexcept { return {r(x), r(y), r(z)}; }
[[nodiscard]] double max_zero(double x) noexcept { return x == 0 ? 0 : std::max(x, 0.0); }
[[nodiscard]] double length_squared(const V3& v) noexcept {
  return r(r(r(v[0] * v[0]) + r(v[1] * v[1])) + r(v[2] * v[2]));
}
[[nodiscard]] V3 normalize(const V3& v) noexcept {
  const double len_sq = length_squared(v);
  if (len_sq == 0) return {0, 0, 0};
  const double inv_len = r(1 / std::sqrt(len_sq));
  return vec(r(v[0] * inv_len), r(v[1] * inv_len), r(v[2] * inv_len));
}
[[nodiscard]] M3 multiply(const M3& a, const M3& b) noexcept {
  M3 out{};
  for (std::size_t col = 0; col < 3; ++col) {
    for (std::size_t row = 0; row < 3; ++row) {
      out[col * 3 + row] = r(r(a[row] * b[col * 3]) + r(a[3 + row] * b[col * 3 + 1]) + r(a[6 + row] * b[col * 3 + 2]));
    }
  }
  return out;
}
[[nodiscard]] V3 apply_matrix(const M3& m, const V3& v) noexcept {
  return vec(r(r(m[0] * v[0]) + r(m[3] * v[1]) + r(m[6] * v[2])),
             r(r(m[1] * v[0]) + r(m[4] * v[1]) + r(m[7] * v[2])),
             r(r(m[2] * v[0]) + r(m[5] * v[1]) + r(m[8] * v[2])));
}
[[nodiscard]] V3 vector_binding(const glsl::Bindings& b, const char* name) {
  const auto v = b.get<glsl::DVec3>(name);
  return {v[0], v[1], v[2]};
}
struct SinCos { double sine, cosine; };

// The mesh vertex shader reduces angles in degrees before its f32 polynomial.
[[nodiscard]] SinCos sin_cos_degrees(double degrees) noexcept {
  const double q = std::floor(r(r(degrees * r(1.0 / 90)) + 0.5));
  const double x = r(r(degrees - r(q * 90)) * r(std::numbers::pi / 180));
  const double z = r(x * x);
  double p = r(r(r(-1.9515295891e-4) * z) + r(8.3321608736e-3));
  p = r(r(p * z) - r(1.6666654611e-1));
  const double s = r(r(p * r(z * x)) + x);
  p = r(r(r(2.443315711809948e-5) * z) - r(1.388731625493765e-3));
  p = r(r(p * z) + r(4.166664568298827e-2));
  const double c = r(r(r(p * r(z * z)) - r(0.5 * z)) + 1);
  const double quadrant = q - 4 * std::floor(q / 4);
  if (quadrant == 1) return {c, -s};
  if (quadrant == 2) return {-s, -c};
  if (quadrant == 3) return {-c, s};
  return {s, c};
}

struct Uniforms {
  bool current;
  double mesh_scale;
  V3 offset, rotation, translation;
  double zoom, aspect;
  double diffuse_intensity, specular_intensity, shininess, rim_power, rim_intensity, wireframe;
  V3 light_dir, half_dir, mesh_color, ambient_color, diffuse_color, specular_color;
};
struct Vertex { double px, py, z; V3 normal; };

struct MeshTransform {
  SinCos rx, ry, rz;
  default_view::Projection projection;

  [[nodiscard]] V3 rotate(const V3& v) const noexcept {
    const auto [sx, cx] = rx;
    const auto [sy, cy] = ry;
    const auto [sz, cz] = rz;
    const double y1 = r(r(v[1] * cx) - r(v[2] * sx));
    const double z1 = r(r(v[1] * sx) + r(v[2] * cx));
    const double x2 = r(r(v[0] * cy) + r(z1 * sy));
    const double z2 = r(r(z1 * cy) - r(v[0] * sy));
    return vec(r(x2 * cz) - r(y1 * sz), r(x2 * sz) + r(y1 * cz), z2);
  }

  [[nodiscard]] Vertex vertex(const V3& input, const V3& normal, const Uniforms& u,
                              double width, double height) const noexcept {
    V3 scaled{};
    for (std::size_t i = 0; i < 3; ++i) scaled[i] = r(r(input[i] * u.mesh_scale) + u.offset[i]);
    V3 position = rotate(scaled);
    for (std::size_t i = 0; i < 3; ++i) position[i] = r(position[i] + u.translation[i]);
    // The default view has identity axes. Its depth translation precedes
    // the orthographic mapping and imageToClip projection.
    const double view_z = r(position[2] - default_view::eye_z);
    const double ndc_x = r(r(2 * position[0] / r(default_view::ortho_height * u.aspect)) * u.zoom);
    const double ndc_y = r(r(2 * position[1] / default_view::ortho_height) * u.zoom);
    const double clip_x = r(projection.x * (ndc_x * u.aspect * default_view::view_tan));
    const double clip_y = r(projection.y * (ndc_y * default_view::view_tan));
    const double near_z = default_view::near_plane, far_z = default_view::far_plane;
    const double z_gl = r(r(-2 * view_z - r(far_z + near_z)) / r(far_z - near_z));
    return {r(r(r(clip_x + 1) * 0.5) * width), r(r(r(clip_y + 1) * 0.5) * height),
            r((z_gl + 1) * 0.5), rotate(normal)};
  }
};

[[nodiscard]] Vertex legacy_vertex(const V3& input_position, const V3& input_normal,
                                   const Uniforms& u, double width, double height) noexcept {
  V3 position = vec(input_position[0], input_position[1], input_position[2]);
  const V3 normal = vec(input_normal[0], input_normal[1], input_normal[2]);
  position = vec(r(position[0] * u.mesh_scale), r(position[1] * u.mesh_scale), r(position[2] * u.mesh_scale));
  position = vec(r(position[0] + u.offset[0]), r(position[1] + u.offset[1]), r(position[2] + u.offset[2]));
  const double deg2rad = r(3.14159265 / 180.0);
  const double rx = r(u.rotation[0] * deg2rad), ry = r(u.rotation[1] * deg2rad), rz = r(u.rotation[2] * deg2rad);
  const double cx = r(fdlibm::cos(rx)), sx = r(fdlibm::sin(rx));
  const double cy = r(fdlibm::cos(ry)), sy = r(fdlibm::sin(ry));
  const double cz = r(fdlibm::cos(rz)), sz = r(fdlibm::sin(rz));
  const M3 rot_x{1, 0, 0, 0, cx, sx, 0, -sx, cx};
  const M3 rot_y{cy, 0, sy, 0, 1, 0, -sy, 0, cy};
  const M3 rot_z{cz, -sz, 0, sz, cz, 0, 0, 0, 1};
  const M3 rotation = multiply(multiply(rot_z, rot_y), rot_x);
  V3 rotated_pos = apply_matrix(rotation, position);
  const V3 rotated_normal = apply_matrix(rotation, normal);
  rotated_pos[0] = r(rotated_pos[0] + u.translation[0]);
  rotated_pos[1] = r(rotated_pos[1] + u.translation[1]);
  double clip_x = r(rotated_pos[0] * u.zoom);
  const double clip_y = r(rotated_pos[1] * u.zoom);
  clip_x = r(clip_x / u.aspect);
  const double ndc_z = r(r(rotated_pos[2] - -10.0) / r(10.0 - -10.0));
  return {r(r(r(clip_x + 1) * 0.5) * width), r(r(r(clip_y + 1) * 0.5) * height), ndc_z, rotated_normal};
}
[[nodiscard]] bool fragment(const V3& v_normal, const Uniforms& u,
                            const V3& ndx, const V3& ndy, V3& color) noexcept {
  const V3 normal = normalize(v_normal);
  const auto& light_dir = u.light_dir;
  const V3 view_dir = vec(0, 0, 1);
  const V3 mesh_color = vec(u.mesh_color[0], u.mesh_color[1], u.mesh_color[2]);
  const V3 ambient = vec(r(u.ambient_color[0] * mesh_color[0]), r(u.ambient_color[1] * mesh_color[1]), r(u.ambient_color[2] * mesh_color[2]));
  const double diffuse_factor = max_zero(r(normal[0] * light_dir[0] + normal[1] * light_dir[1] + normal[2] * light_dir[2]));
  V3 diffuse{};
  for (std::size_t i = 0; i < 3; ++i) diffuse[i] = r(r(u.diffuse_color[i] * diffuse_factor) * mesh_color[i] * u.diffuse_intensity);
  const auto& half_dir = u.half_dir;
  const double spec_angle = max_zero(r(half_dir[0] * normal[0] + half_dir[1] * normal[1] + half_dir[2] * normal[2]));
  const double specular_factor = u.current && spec_angle <= 0 ? 0 : fdlibm::pow(spec_angle, u.shininess);
  V3 specular{};
  for (std::size_t i = 0; i < 3; ++i) specular[i] = r(r(u.specular_color[i] * r(specular_factor)) * u.specular_intensity);
  const double rim_base = r(1 - max_zero(r(normal[0] * view_dir[0] + normal[1] * view_dir[1] + normal[2] * view_dir[2])));
  const double rim = u.current && rim_base <= 0 ? 0 : fdlibm::pow(rim_base, u.rim_power);
  const V3 rim_light = vec(r(rim * u.rim_intensity), r(rim * u.rim_intensity), r(rim * u.rim_intensity));
  for (std::size_t i = 0; i < 3; ++i) color[i] = r(r(ambient[i] + diffuse[i]) + r(specular[i] + rim_light[i]));
  if (u.wireframe == 1) {
    const double normal_edge = r(r(fdlibm::hypot(r(ndx[0]), r(ndx[1]), r(ndx[2])) + fdlibm::hypot(r(ndy[0]), r(ndy[1]), r(ndy[2]))));
    if (normal_edge < 0.1) return false;
    color = vec(mesh_color[0], mesh_color[1], mesh_color[2]);
  }
  const double gamma = r(1 / 2.2);
  for (double& channel : color) channel = r(fdlibm::pow(u.current ? max_zero(channel) : channel, gamma));
  return true;
}
[[nodiscard]] double lane(const std::vector<float>& data, std::size_t index) noexcept {
  return index < data.size() ? static_cast<double>(data[index]) : std::numeric_limits<double>::quiet_NaN();
}

// Math.min coerces a string count through ECMAScript Number. Negative,
// invalid and whitespace-only counts all draw zero vertices.
[[nodiscard]] double string_vertex_count(std::string_view text) {
  static constexpr std::string_view whitespace[] = {
      " ", "\t", "\n", "\r", "\v", "\f", "\u00a0", "\u1680", "\u2000", "\u2001",
      "\u2002", "\u2003", "\u2004", "\u2005", "\u2006", "\u2007", "\u2008",
      "\u2009", "\u200a", "\u2028", "\u2029", "\u202f", "\u205f", "\u3000", "\ufeff"};
  std::size_t previous_size;
  do {
    previous_size = text.size();
    for (auto space : whitespace) {
      if (text.starts_with(space)) text.remove_prefix(space.size());
      if (text.ends_with(space)) text.remove_suffix(space.size());
    }
  } while (text.size() != previous_size);

  if (text.size() >= 2 && text.front() == '0') {
    int radix = 0;
    switch (text[1]) {
      case 'x': case 'X': radix = 16; break;
      case 'o': case 'O': radix = 8; break;
      case 'b': case 'B': radix = 2; break;
    }
    if (radix != 0) {
      std::uint64_t integer = 0;
      const char* end = text.data() + text.size();
      const auto parsed = std::from_chars(text.data() + 2, end, integer, radix);
      if (parsed.ptr != end || parsed.ec == std::errc::invalid_argument) return 0;
      // Beyond uint64_t the draw always clips to the available position data.
      if (parsed.ec == std::errc::result_out_of_range) return std::numeric_limits<double>::infinity();
      return static_cast<double>(integer);
    }
  }
  if (text.starts_with('+')) text.remove_prefix(1);
  if (text == "Infinity") return std::numeric_limits<double>::infinity();
  if (text.empty() || (text.front() != '.' && (text.front() < '0' || text.front() > '9'))) return 0;
  const char* end = text.data() + text.size();
  double number = 0;
  const auto parsed = std::from_chars(text.data(), end, number);
  if (parsed.ptr != end || parsed.ec == std::errc::invalid_argument) return 0;
  if (parsed.ec == std::errc::result_out_of_range) return js_number_parse_exact(std::string(text));
  return number;
}

[[nodiscard]] double vertex_count(const PassDefinition& pass, const glsl::Bindings& bindings,
                                  std::optional<std::array<std::size_t, 2>> input_extent) {
  for (const auto& [key, value] : pass.raw) {
    if (key == "countUniform" && value.kind == ValueKind::string) {
      const auto count = bindings.find_number(value.string);
      if (count && *count > 0) return *count;
      break;
    }
  }
  if (!pass.count) return 3;
  const auto& count = *pass.count;
  if (count.kind == ValueKind::number) return count.number == 0 || std::isnan(count.number) ? 3 : count.number;
  if (count.kind == ValueKind::string) {
    if (count.string.empty()) return 3;
    if (count.string == "auto" || count.string == "input" || count.string == "screen") {
      return input_extent ? static_cast<double>((*input_extent)[0]) * static_cast<double>((*input_extent)[1]) : 3;
    }
    return string_vertex_count(count.string);
  }
  return count.kind == ValueKind::null_value || (count.kind == ValueKind::boolean && !count.boolean) ? 3 : 0;
}
}  // namespace

std::size_t render_triangles(const graph::MeshData& mesh, const glsl::Bindings& bindings, Surface& destination) {
  if (mesh.tex_width != 0 && mesh.tex_height > std::numeric_limits<std::size_t>::max() / mesh.tex_width / 4) {
    throw std::invalid_argument("mesh texture dimensions overflow");
  }
  PassDefinition pass;
  pass.count = Value::string_value("input");
  return render_triangles(mesh, bindings, destination, pass, std::array{mesh.tex_width, mesh.tex_height});
}

std::size_t render_triangles(const graph::MeshData& mesh, const glsl::Bindings& bindings,
                             Surface& destination, const PassDefinition& pass,
                             std::optional<std::array<std::size_t, 2>> input_extent) {
  const double width = static_cast<double>(destination.width()), height = static_cast<double>(destination.height());
  const auto full_resolution = bindings.get_or<glsl::DVec2>("fullResolution", glsl::DVec2(width, height));
  const bool current = bindings.find_number("zoom").has_value();
  const auto light_value = vector_binding(bindings, "lightDirection");
  const V3 light = vec(light_value[0], light_value[1], light_value[2]);
  const V3 light_dir = current && length_squared(light) <= 0.000001 ? vec(0, 1, 0) : normalize(light);
  const V3 half = vec(light_dir[0], light_dir[1], light_dir[2] + 1);
  const V3 half_dir = current && length_squared(half) <= 0.000001 ? vec(0, 0, 0) : normalize(half);
  const Uniforms u{
      current, bindings.get_number("meshScale"),
      current ? vector_binding(bindings, "meshOffset")
              : V3{bindings.get_number("meshOffsetX"), bindings.get_number("meshOffsetY"), bindings.get_number("meshOffsetZ")},
      current ? vector_binding(bindings, "rotation")
              : V3{bindings.get_number("rotateX"), bindings.get_number("rotateY"), bindings.get_number("rotateZ")},
      current ? vector_binding(bindings, "translation")
              : V3{bindings.get_number("posX"), bindings.get_number("posY"), 0},
      bindings.get_number(current ? "zoom" : "viewScale"), r(full_resolution[0] / full_resolution[1]),
      bindings.get_number("diffuseIntensity"), bindings.get_number("specularIntensity"), bindings.get_number("shininess"),
      bindings.get_number("rimPower"), bindings.get_number("rimIntensity"), bindings.get_or<double>("wireframe", 0),
      light_dir, half_dir, vector_binding(bindings, "meshColor"), vector_binding(bindings, "ambientColor"),
      vector_binding(bindings, "diffuseColor"), vector_binding(bindings, "specularColor")};
  const MeshTransform transform{sin_cos_degrees(u.rotation[0]), sin_cos_degrees(u.rotation[1]),
                                sin_cos_degrees(u.rotation[2]), default_view::Projection(width / height)};
  std::vector<float> depth(destination.width() * destination.height(), 1.0F);
  std::size_t covered = 0;
  const double requested = vertex_count(pass, bindings, input_extent);
  const std::size_t available = mesh.position_data.size() / 4;
  const std::size_t vertices = requested > 0
      ? static_cast<std::size_t>(std::min(requested, static_cast<double>(available))) : 0U;
  const std::size_t triangle_count = vertices / 3U;
  for (std::size_t tri = 0; tri < triangle_count; ++tri) {
    std::array<Vertex, 3> verts{};
    bool all_invalid = true;
    for (std::size_t v = 0; v < 3; ++v) {
      const std::size_t pi = (tri * 3 + v) * 4;
      if (lane(mesh.position_data, pi + 3) != 0) all_invalid = false;
      const V3 position{lane(mesh.position_data, pi), lane(mesh.position_data, pi + 1), lane(mesh.position_data, pi + 2)};
      const V3 normal{lane(mesh.normal_data, pi), lane(mesh.normal_data, pi + 1), lane(mesh.normal_data, pi + 2)};
      verts[v] = current ? transform.vertex(position, normal, u, width, height)
                         : legacy_vertex(position, normal, u, width, height);
    }
    if (all_invalid) continue;
    const auto& v0 = verts[0]; const auto& v1 = verts[1]; const auto& v2 = verts[2];
    const double area = r(r(r(v1.px - v0.px) * r(v2.py - v0.py)) - r(r(v2.px - v0.px) * r(v1.py - v0.py)));
    if (!(area > 0)) continue;
    const double det = r(r(r(v0.px * r(v1.py - v2.py)) + r(v1.px * r(v2.py - v0.py))) + r(v2.px * r(v0.py - v1.py)));
    V3 ndx{0, 0, 0}, ndy{0, 0, 0};
    if (u.wireframe == 1 && det != 0) {
      for (std::size_t c = 0; c < 3; ++c) {
        ndx[c] = r((r(r(v0.normal[c] * r(v1.py - v2.py)) + r(v1.normal[c] * r(v2.py - v0.py))) + r(v2.normal[c] * r(v0.py - v1.py))) / det);
        ndy[c] = r((r(r(v0.normal[c] * r(v2.px - v1.px)) + r(v1.normal[c] * r(v0.px - v2.px))) + r(v2.normal[c] * r(v1.px - v0.px))) / det);
      }
    }
    const double min_x = std::max(0.0, std::floor(std::min({v0.px, v1.px, v2.px}) - 0.5));
    const double max_x = std::min(width - 1, std::ceil(std::max({v0.px, v1.px, v2.px}) - 0.5));
    const double min_y = std::max(0.0, std::floor(std::min({v0.py, v1.py, v2.py}) - 0.5));
    const double max_y = std::min(height - 1, std::ceil(std::max({v0.py, v1.py, v2.py}) - 0.5));
    for (double py_gl = min_y; py_gl <= max_y; ++py_gl) {
      const double row = height - 1 - py_gl;
      const double cy = r(py_gl + 0.5);
      for (double px_gl = min_x; px_gl <= max_x; ++px_gl) {
        const double cx = r(px_gl + 0.5);
        const double edge01 = r(r(r(v1.px - v0.px) * r(cy - v0.py)) - r(r(v1.py - v0.py) * r(cx - v0.px))) / area;
        const double edge12 = r(r(r(v2.px - v1.px) * r(cy - v1.py)) - r(r(v2.py - v1.py) * r(cx - v1.px))) / area;
        const double edge20 = 1 - r(edge01 + edge12);
        // Current weights belong to the opposite vertex. Edition 1 keeps its original order.
        const double b0 = current ? edge12 : edge01;
        const double b1 = current ? edge20 : edge12;
        const double b2 = current ? edge01 : edge20;
        if (!(b0 >= 0 && b1 >= 0 && b2 >= 0)) continue;
        const double z = r(r(r(b0 * v0.z) + r(b1 * v1.z)) + r(b2 * v2.z));
        const auto depth_index = static_cast<std::size_t>(row) * destination.width() + static_cast<std::size_t>(px_gl);
        if ((current && z < 0) || !(z < depth[depth_index])) continue;
        depth[depth_index] = static_cast<float>(z);
        V3 normal{};
        for (std::size_t c = 0; c < 3; ++c) normal[c] = r(r(r(b0 * v0.normal[c]) + r(b1 * v1.normal[c])) + r(b2 * v2.normal[c]));
        V3 color{};
        if (!fragment(normal, u, ndx, ndy, color)) continue;
        for (std::size_t c = 0; c < 3; ++c) destination.data()[depth_index * 4 + c] = static_cast<float>(color[c]);
        destination.data()[depth_index * 4 + 3] = 1;
        ++covered;
      }
    }
  }
  return covered;
}
}  // namespace noisemaker::effects
