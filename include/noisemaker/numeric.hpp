#pragma once

#include <array>
#include <cstdint>
#include <optional>

namespace noisemaker {

// Exact f32-representable integer boundary for discrete `type: "int"` parameters.
inline constexpr double kDiscreteIntLimit = 16777216.0;

enum class DiscreteIntError { none, non_finite, out_of_precision };

struct DiscreteIntResult {
  bool ok = false;
  DiscreteIntError error = DiscreteIntError::none;
  double rounded = 0.0;
  double value = 0.0;
  bool out_of_range = false;
};

[[nodiscard]] bool is_valid_discrete_int_bound(double value) noexcept;
[[nodiscard]] DiscreteIntResult coerce_discrete_int(
    double raw, std::optional<double> min = std::nullopt,
    std::optional<double> max = std::nullopt) noexcept;

[[nodiscard]] float f32(double value) noexcept;
// The authority's fma32 (src/effects/adapters/crt.js): the exactly rounded
// float32 fused multiply-add of float32 operands. The double product is
// exact; TwoSum recovers the addition error, so a float32 tie produced by the
// double sum resolves toward the exact result. Returns a float32 value.
[[nodiscard]] double fma32(double a, double b, double c) noexcept;
[[nodiscard]] double glsl_mod(double x, double y) noexcept;
[[nodiscard]] double glsl_round(double value) noexcept;
[[nodiscard]] std::uint32_t umul(std::uint32_t a, std::uint32_t b) noexcept;
[[nodiscard]] std::uint32_t hash_uint32(std::uint32_t value) noexcept;
// The LCG-seeded `uint hash_uint(uint)` body of the points agents, pointsEmit
// init and flow3d (the authority's stdlib.hashUintLcg).
[[nodiscard]] std::uint32_t hash_uint32_lcg(std::uint32_t value) noexcept;
[[nodiscard]] std::array<std::uint32_t, 3>
pcg3d(std::array<std::uint32_t, 3> value) noexcept;

// Bit-exact shared hash, random, and lattice helpers (shared/hash.glsl).
[[nodiscard]] std::uint32_t nm_hash_u32(std::uint32_t value) noexcept;
[[nodiscard]] std::uint32_t nm_hash_uvec2(std::array<std::uint32_t, 2> value) noexcept;
[[nodiscard]] std::uint32_t nm_hash_uvec3(std::array<std::uint32_t, 3> value) noexcept;
[[nodiscard]] std::uint32_t nm_hash_uvec4(std::array<std::uint32_t, 4> value) noexcept;
[[nodiscard]] std::array<std::uint32_t, 3>
nm_pcg3d(std::array<std::uint32_t, 3> value) noexcept;
[[nodiscard]] float nm_hash_to_unorm(std::uint32_t hash) noexcept;
[[nodiscard]] std::uint32_t nm_seed_u32(std::int32_t seed) noexcept;
[[nodiscard]] std::uint32_t nm_rand_u32(std::uint32_t seed, std::uint32_t index) noexcept;
[[nodiscard]] float nm_rand_f32(std::uint32_t seed, std::uint32_t index) noexcept;
[[nodiscard]] std::int32_t nm_lattice_i32(float x) noexcept;
[[nodiscard]] std::array<std::int32_t, 2>
nm_lattice_ivec2(std::array<float, 2> point) noexcept;
[[nodiscard]] std::array<std::int32_t, 3>
nm_lattice_ivec3(std::array<float, 3> point) noexcept;
[[nodiscard]] std::uint32_t nm_cell_hash2(std::array<std::int32_t, 2> cell,
                                          std::uint32_t seed) noexcept;
[[nodiscard]] std::uint32_t nm_cell_hash3(std::array<std::int32_t, 3> cell,
                                          std::uint32_t seed) noexcept;
[[nodiscard]] std::uint32_t float_bits_to_uint(float value) noexcept;
[[nodiscard]] float uint_bits_to_float(std::uint32_t value) noexcept;
// Converts float32 to an IEEE half BIT PATTERN using the JS CPU authority's
// `floatToHalf` rule (glsl-runtime.js:61-81): unconditional +0x1000 round-
// half-up, the authority's subnormal pre-truncation, and canonical 0x7e00 for
// every NaN. This is deliberately NOT IEEE round-to-nearest-even; see
// src/numeric.cpp for the line-by-line transcription.
[[nodiscard]] std::uint16_t float_to_half_js(float value) noexcept;
// Expands an IEEE half BIT PATTERN using the JS CPU authority's `halfToFloat`
// rule (glsl-runtime.js:52-59): every NaN code collapses to the canonical
// 0x7fc00000, sign and payload discarded.
[[nodiscard]] float half_to_float(std::uint16_t value) noexcept;
[[nodiscard]] float float16_truncate(float value) noexcept;

}  // namespace noisemaker
