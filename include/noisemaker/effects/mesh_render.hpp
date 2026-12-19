#pragma once

#include <array>
#include <cstddef>
#include <optional>
#include <utility>
#include <vector>

namespace noisemaker {
class Surface;
namespace glsl { class Bindings; }
namespace graph { struct MeshData; }
namespace effects {
struct PassDefinition;

// Depth targets persist between passes, keyed by viewport size like the
// authority's depth-texture cache. A batched mesh pass that declares
// clear:false keeps the depth an earlier pass stored at the same size; a
// clearing pass starts again from 1.0. Least recently used sizes are evicted
// past the fixed bound.
class MeshDepthCache final {
 public:
  static constexpr std::size_t kSizeLimit = 4;
  [[nodiscard]] std::vector<float>& target(std::size_t width, std::size_t height,
                                           bool clear);
  void clear() noexcept { entries_.clear(); }

 private:
  std::vector<std::pair<std::pair<std::size_t, std::size_t>, std::vector<float>>> entries_;
};

// Full-pass CPU mesh adapter. Scalar bindings retain JS Number precision;
// colors/light use DVec3 and optional fullResolution uses DVec2. Mesh texels
// are RGBA32F in upload order. Missing texel lanes are read as NaN.
[[nodiscard]] std::size_t render_triangles(const graph::MeshData& mesh,
                                          const glsl::Bindings& bindings,
                                          Surface& destination);
// input_extent is the extent of the bound meshPositions sampler, falling
// back to inputTex when absent. With neither sampler an extent count draws
// one triangle, subject to the number of complete position texels. A pass
// keeps the depth a previous pass stored at the same viewport size when it
// carries clear:false, using depth_targets when the caller supplies a cache.
[[nodiscard]] std::size_t render_triangles(
    const graph::MeshData& mesh, const glsl::Bindings& bindings,
    Surface& destination, const PassDefinition& pass,
    std::optional<std::array<std::size_t, 2>> input_extent,
    MeshDepthCache* depth_targets = nullptr);
}  // namespace effects
}  // namespace noisemaker
