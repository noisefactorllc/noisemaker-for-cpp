#include "noisemaker/numeric.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <limits>

namespace noisemaker {

float f32(double value) noexcept {
  return static_cast<float>(value);
}

bool is_valid_discrete_int_bound(double value) noexcept {
  return std::isfinite(value) && std::trunc(value) == value &&
         std::fabs(value) < kDiscreteIntLimit;
}

DiscreteIntResult coerce_discrete_int(double raw, std::optional<double> min,
                                      std::optional<double> max) noexcept {
  DiscreteIntResult result;
  if (!std::isfinite(raw)) {
    result.error = DiscreteIntError::non_finite;
    return result;
  }
  if (std::fabs(raw) >= kDiscreteIntLimit) {
    result.error = DiscreteIntError::out_of_precision;
    return result;
  }
  const double lower = std::floor(raw);
  double rounded = (raw - lower >= 0.5) ? (lower + 1.0) : lower;
  if (std::fabs(rounded) >= kDiscreteIntLimit) {
    result.error = DiscreteIntError::out_of_precision;
    return result;
  }
  if (rounded == 0.0) rounded = 0.0;

  double clamped = rounded;
  if (min.has_value() && std::isfinite(*min) && clamped < *min) clamped = *min;
  if (max.has_value() && std::isfinite(*max) && clamped > *max) clamped = *max;
  if (clamped == 0.0) clamped = 0.0;

  result.ok = true;
  result.rounded = rounded;
  result.value = clamped;
  result.out_of_range = clamped != rounded;
  return result;
}

double fma32(double a, double b, double c) noexcept {
  const double product = a * b;
  const double sum = product + c;
  const double back = sum - product;
  const double error = (product - (sum - back)) + (c - back);
  const double rounded = static_cast<double>(f32(sum));
  if (error == 0.0 || rounded == sum) return rounded;
  const double toward_sum = sum > rounded ? 1.0 : -1.0;
  double neighbor;
  if (rounded == 0.0) {
    neighbor = toward_sum * static_cast<double>(std::bit_cast<float>(std::uint32_t{1}));
  } else {
    const std::uint32_t bits = std::bit_cast<std::uint32_t>(static_cast<float>(rounded));
    const bool same_direction = (rounded > 0.0) == (toward_sum > 0.0);
    neighbor = static_cast<double>(std::bit_cast<float>(same_direction ? bits + 1U : bits - 1U));
  }
  if ((rounded + neighbor) / 2.0 != sum) return rounded;
  return error > 0.0 ? std::max(rounded, neighbor) : std::min(rounded, neighbor);
}

double glsl_mod(double x, double y) noexcept {
  return x - y * std::floor(x / y);
}

double glsl_round(double value) noexcept {
  const double lower = std::floor(value);
  double result = value - lower >= 0.5 ? lower + 1.0 : lower;
  if (result == 0.0 && std::signbit(value)) {
    result = -0.0;
  }
  return result;
}

std::uint32_t umul(std::uint32_t a, std::uint32_t b) noexcept {
  return a * b;
}

std::uint32_t hash_uint32(std::uint32_t value) noexcept {
  value ^= value >> 16U;
  value = umul(value, 0x7feb352dU);
  value ^= value >> 15U;
  value = umul(value, 0x846ca68bU);
  value ^= value >> 16U;
  return value;
}

std::uint32_t hash_uint32_lcg(std::uint32_t value) noexcept {
  const std::uint32_t state = umul(value, 747796405U) + 2891336453U;
  const std::uint32_t word = umul((state >> ((state >> 28U) + 4U)) ^ state, 277803737U);
  return (word >> 22U) ^ word;
}

std::array<std::uint32_t, 3> pcg3d(std::array<std::uint32_t, 3> value) noexcept {
  for (std::uint32_t& component : value) {
    component = umul(component, 1664525U) + 1013904223U;
  }
  value[0] += umul(value[1], value[2]);
  value[1] += umul(value[2], value[0]);
  value[2] += umul(value[0], value[1]);
  for (std::uint32_t& component : value) {
    component ^= component >> 16U;
  }
  value[0] += umul(value[1], value[2]);
  value[1] += umul(value[2], value[0]);
  value[2] += umul(value[0], value[1]);
  return value;
}

std::uint32_t nm_hash_u32(std::uint32_t value) noexcept {
  return hash_uint32_lcg(value);
}

std::uint32_t nm_hash_uvec2(std::array<std::uint32_t, 2> value) noexcept {
  return nm_hash_u32(value[0] ^ nm_hash_u32(value[1]));
}

std::uint32_t nm_hash_uvec3(std::array<std::uint32_t, 3> value) noexcept {
  return nm_hash_u32(value[0] ^ nm_hash_u32(value[1] ^ nm_hash_u32(value[2])));
}

std::uint32_t nm_hash_uvec4(std::array<std::uint32_t, 4> value) noexcept {
  return nm_hash_u32(value[0] ^
                     nm_hash_u32(value[1] ^ nm_hash_u32(value[2] ^ nm_hash_u32(value[3]))));
}

std::array<std::uint32_t, 3> nm_pcg3d(std::array<std::uint32_t, 3> value) noexcept {
  return pcg3d(value);
}

float nm_hash_to_unorm(std::uint32_t hash) noexcept {
  return static_cast<float>(hash >> 8U) * (1.0f / 16777216.0f);
}

std::uint32_t nm_seed_u32(std::int32_t seed) noexcept {
  return static_cast<std::uint32_t>(seed);
}

std::uint32_t nm_rand_u32(std::uint32_t seed, std::uint32_t index) noexcept {
  return nm_hash_uvec2({seed, index});
}

float nm_rand_f32(std::uint32_t seed, std::uint32_t index) noexcept {
  return nm_hash_to_unorm(nm_rand_u32(seed, index));
}

std::int32_t nm_lattice_i32(float x) noexcept {
  return static_cast<std::int32_t>(std::floor(x));
}

std::array<std::int32_t, 2> nm_lattice_ivec2(std::array<float, 2> point) noexcept {
  return {nm_lattice_i32(point[0]), nm_lattice_i32(point[1])};
}

std::array<std::int32_t, 3> nm_lattice_ivec3(std::array<float, 3> point) noexcept {
  return {nm_lattice_i32(point[0]), nm_lattice_i32(point[1]), nm_lattice_i32(point[2])};
}

std::uint32_t nm_cell_hash2(std::array<std::int32_t, 2> cell, std::uint32_t seed) noexcept {
  return nm_hash_uvec3(
      {static_cast<std::uint32_t>(cell[0]), static_cast<std::uint32_t>(cell[1]), seed});
}

std::uint32_t nm_cell_hash3(std::array<std::int32_t, 3> cell, std::uint32_t seed) noexcept {
  return nm_hash_uvec4({static_cast<std::uint32_t>(cell[0]), static_cast<std::uint32_t>(cell[1]),
                        static_cast<std::uint32_t>(cell[2]), seed});
}

std::uint32_t float_bits_to_uint(float value) noexcept {
  return std::bit_cast<std::uint32_t>(value);
}

float uint_bits_to_float(std::uint32_t value) noexcept {
  return std::bit_cast<float>(value);
}

// Semantics-exact transcription of the JS CPU authority's `floatToHalf`
// (noisemaker-for-cpu/src/csl/glsl-runtime.js:61-81), which is what
// `packHalf2x16` calls there. This is NOT IEEE round-to-nearest-even: the
// authority adds 0x1000 unconditionally (round-half-UP, away from zero), it
// pre-truncates subnormals by shifting the restored significand before the
// same unconditional bias, and it returns the canonical positive quiet NaN
// 0x7e00 for every NaN regardless of sign. Bit-exact parity with the
// authority is the contract, so the authority's rule is the correct rule
// here; do not "correct" it toward IEEE ties-to-even. The name says `_js`
// precisely because it is not RTE.
std::uint16_t float_to_half_js(float value) noexcept {
  // if (Number.isNaN(value)) return 0x7e00
  if (std::isnan(value)) {
    return static_cast<std::uint16_t>(0x7e00U);
  }
  // if (value === Number.POSITIVE_INFINITY) return 0x7c00
  if (value == std::numeric_limits<float>::infinity()) {
    return static_cast<std::uint16_t>(0x7c00U);
  }
  // if (value === Number.NEGATIVE_INFINITY) return 0xfc00
  if (value == -std::numeric_limits<float>::infinity()) {
    return static_cast<std::uint16_t>(0xfc00U);
  }

  // const bits = new Uint32Array(new Float32Array([value]).buffer)[0]
  const std::uint32_t bits = float_bits_to_uint(value);
  // const sign = (bits >>> 16) & 0x8000
  const std::uint32_t sign = (bits >> 16U) & 0x8000U;
  // let exponent = ((bits >>> 23) & 0xff) - 127 + 15
  std::int32_t exponent = static_cast<std::int32_t>((bits >> 23U) & 0xffU) - 127 + 15;
  // let fraction = bits & 0x7fffff
  std::uint32_t fraction = bits & 0x7fffffU;

  if (exponent <= 0) {
    // if (exponent < -10) return sign
    if (exponent < -10) {
      return static_cast<std::uint16_t>(sign);
    }
    // fraction = (fraction | 0x800000) >>> (1 - exponent)
    fraction = (fraction | 0x800000U) >> static_cast<unsigned>(1 - exponent);
    // return sign | ((fraction + 0x1000) >>> 13)
    return static_cast<std::uint16_t>(sign | ((fraction + 0x1000U) >> 13U));
  }
  // if (exponent >= 31) return sign | 0x7c00
  if (exponent >= 31) {
    return static_cast<std::uint16_t>(sign | 0x7c00U);
  }
  // fraction += 0x1000
  fraction += 0x1000U;
  // if (fraction & 0x800000) { fraction = 0; exponent += 1; ... }
  if ((fraction & 0x800000U) != 0U) {
    fraction = 0U;
    exponent += 1;
    if (exponent >= 31) {
      return static_cast<std::uint16_t>(sign | 0x7c00U);
    }
  }
  // return sign | (exponent << 10) | (fraction >>> 13)
  return static_cast<std::uint16_t>(sign | (static_cast<std::uint32_t>(exponent) << 10U) |
                                    (fraction >> 13U));
}

// Semantics-exact transcription of the JS CPU authority's `halfToFloat`
// (noisemaker-for-cpu/src/csl/glsl-runtime.js:52-59), which is what
// `unpackHalf2x16` calls there (:420-425). The authority computes in double
// and the caller stores the result into the Float32Array that `alloc()` hands
// back (:120-124), so the observable value is the float32 narrowing of that
// double -- which is what `f32()` does here.
//
// The one behaviour that is easy to get wrong: EVERY half NaN code collapses
// to `Number.NaN`. Sign and payload are discarded, because the authority never
// looks at them on that branch. Preserving them (as an IEEE-minded
// implementation would) diverges on 2045 of the 65536 codes.
float half_to_float(std::uint16_t value) noexcept {
  // const sign = (value & 0x8000) ? -1 : 1
  const double sign = (value & 0x8000U) != 0U ? -1.0 : 1.0;
  // const exponent = (value >>> 10) & 0x1f
  const std::uint32_t exponent = (static_cast<std::uint32_t>(value) >> 10U) & 0x1fU;
  // const fraction = value & 0x3ff
  const std::uint32_t fraction = static_cast<std::uint32_t>(value) & 0x3ffU;

  // if (exponent === 0) return sign * Math.pow(2, -14) * (fraction / 1024)
  if (exponent == 0U) {
    return f32(sign * 0x1p-14 * (static_cast<double>(fraction) / 1024.0));
  }
  // if (exponent === 0x1f) return fraction ? Number.NaN : sign * Number.POSITIVE_INFINITY
  if (exponent == 0x1fU) {
    if (fraction != 0U) {
      // `Number.NaN` narrowed to float32 is 0x7fc00000: positive, quiet, no
      // payload. Spelled as a bit pattern rather than a NaN literal so no
      // compiler's choice of quiet-NaN encoding can drift it.
      return uint_bits_to_float(0x7fc00000U);
    }
    return f32(sign * std::numeric_limits<double>::infinity());
  }
  // return sign * Math.pow(2, exponent - 15) * (1 + fraction / 1024)
  return f32(sign * std::ldexp(1.0, static_cast<int>(exponent) - 15) *
             (1.0 + static_cast<double>(fraction) / 1024.0));
}

float float16_truncate(float value) noexcept {
  const std::uint32_t bits = float_bits_to_uint(value);
  const std::uint16_t sign = static_cast<std::uint16_t>((bits >> 16U) & 0x8000U);
  const std::uint32_t source_exponent = (bits >> 23U) & 0xffU;
  const std::uint32_t fraction = bits & 0x7fffffU;
  if (source_exponent == 0xffU) {
    if (fraction == 0U) {
      return sign == 0U ? std::numeric_limits<float>::infinity()
                        : -std::numeric_limits<float>::infinity();
    }
    return std::numeric_limits<float>::quiet_NaN();
  }

  const int exponent = static_cast<int>(source_exponent) - 127 + 15;
  std::uint16_t half_bits = 0;
  if (exponent >= 31) {
    half_bits = static_cast<std::uint16_t>(sign | 0x7bffU);
  } else if (exponent <= 0) {
    if (exponent < -10) {
      half_bits = sign;
    } else {
      const std::uint32_t significand = fraction | 0x800000U;
      half_bits = static_cast<std::uint16_t>(sign | ((significand >> (1 - exponent)) >> 13U));
    }
  } else {
    half_bits = static_cast<std::uint16_t>(sign | (static_cast<std::uint16_t>(exponent) << 10U) |
                                           (fraction >> 13U));
  }
  return half_to_float(half_bits);
}

}  // namespace noisemaker
