#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

#include "noisemaker/effects/catalog_types.hpp"
#include "noisemaker/kernel.hpp"
#include "noisemaker/surface.hpp"

namespace noisemaker {

// renderer.js runPass/runCanonicalMrtPass `viewport` (attachment-pixel box).
// Authored origins resolve with a 0 minimum and omitted origins are 0, so the
// box is always well formed by the time the pixel loop sees it.
struct PassViewportBox {
  std::size_t x = 0;
  std::size_t y = 0;
  std::size_t w = 0;
  std::size_t h = 0;
};

// renderer.js restorePassBackdrop (38a0ffa) as the runner applies it: a
// destination the pass does not fully repaint starts transparent black when
// the pass declares `clear`, otherwise it keeps the equal-length previous
// content of its resource (and starts cleared when that is absent).
struct PassBackdropRestore {
  bool clear = false;
  const Surface* previous = nullptr;
};

// Composite a fragment attachment before storage-format conversion. When
// `viewport` is non-null, only texels inside the viewport box are blended and
// restored texels outside the box remain untouched.
void blend_pass_output(const effects::BlendDefinition& blend, Surface& source,
                       const Surface* previous,
                       const PassViewportBox* viewport = nullptr);

[[nodiscard]] Surface run_pass(const BoundKernel& kernel, std::size_t width,
                               std::size_t height, float time = 0.0f,
                               float seed = 1.0f, std::uint32_t frame = 0,
                               float delta_time = 0.0f,
                               const PassViewportBox* viewport = nullptr,
                               const PassBackdropRestore* backdrop = nullptr);

// The generic multi-render-target pass runner: mirrors the JS authority's
// `runCanonicalMrtPass`/`Async` (src/runtime/renderer.js:450-490) exactly --
// one shared per-pixel loop calls `kernel` ONCE per pixel, producing every
// one of `kernel.output_count()` outputs atomically into one scratch
// buffer, then scatters each output's 4 lanes into its own destination
// Surface. Every returned Surface shares this one `width`/`height`, by
// construction -- exactly like `run_pass`'s single Surface.
//
// This mirrors `runCanonicalMrtPass` itself, which also takes one
// `width`/`height` (derived from `destinations[0]`) and does not re-check
// the other destinations. The dimension-agreement check belongs one layer
// up, where JS puts it: `canonicalMrtDestinations`/`groupMrtDestinations`
// (renderer.js:519-533,806-814) independently resolve each output's own
// texture spec to a size and call `assertMrtDestinationsShareDimensions`
// BEFORE this pixel loop ever runs -- the C++ analog is the executor's own
// destination-resolution step (mirroring `canonicalMrtDestinations`), which
// must perform that same assertion before calling `run_mrt_pass` with the
// now-agreed single size.
//
// The returned surfaces are raw float32, in the same "quantize off-route"
// convention as `run_pass`: storage layout, coordinate convention (bottom-
// left origin, `fragCoord=(x+0.5, height-y-0.5)`), and quantization are
// identical to the single-output path -- callers quantize each returned
// Surface exactly as they would run_pass's result, via the same
// `quantize_texture`.
[[nodiscard]] std::vector<Surface> run_mrt_pass(
    const BoundKernelMrt& kernel, std::size_t width, std::size_t height,
    float time = 0.0f, float seed = 1.0f, std::uint32_t frame = 0,
    float delta_time = 0.0f, const PassViewportBox* viewport = nullptr);

namespace detail {
// Run the multi-output shader with the destinations selected by the graph.
// `backdrops` (when given with a viewport) holds one entry per attachment and
// is applied to the freshly created results before the pixel loop, exactly
// like renderer.js restoring every boxed destination before
// runCanonicalMrtPass.
[[nodiscard]] std::vector<Surface> run_fragment_attachments(
    const BoundKernelMrt& kernel, std::size_t width, std::size_t height,
    float time, float seed, std::uint32_t frame, float delta_time,
    std::size_t attachment_count, const PassViewportBox* viewport = nullptr,
    const std::vector<PassBackdropRestore>* backdrops = nullptr);
}  // namespace detail

}  // namespace noisemaker
