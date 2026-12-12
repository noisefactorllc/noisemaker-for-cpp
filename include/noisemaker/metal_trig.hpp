#pragma once

// Apple M4 Metal sin/cos and rotation-matrix lowering, ported from the CPU
// authority's src/csl/glsl-runtime.js quarter-turn helpers.
//
// Metal's fast-math sin/cos lowers to a multi-term float32 FMA quarter-turn
// reduction `x * (2/pi) - q` followed by the hardware `sin_pt_2` product
// `y * P(y)` with UQ0.23 input truncation and accumulator bias. The authority
// reproduces those bit patterns in JavaScript so CPU rendering matches the
// recorded Apple M4 ANGLE Metal WebGL2 readbacks; this file mirrors that
// JavaScript (fma32, metalSinPt2Product, metalReduceQuarterTurn,
// metalQuarterTurnSin/Cos, metalRotateMat2Vec2) operation for operation.

#include <cmath>
#include <cstdint>
#include <limits>
#include <bit>

#include "noisemaker/fdlibm.hpp"
#include "noisemaker/numeric.hpp"

namespace noisemaker::metal {

// ECMAScript Math.round: floor(x + 1/2), with values in (-0.5, -0] rounding to
// -0 rather than +0.
[[nodiscard]] inline double js_round(double value) noexcept {
  if (!std::isfinite(value)) return value;
  const double rounded = std::floor(value + 0.5);
  if (rounded == 0.0 && std::signbit(value)) return -0.0;
  return rounded;
}

// Exactly rounded float32 fused multiply-add of float32 operands, mirroring
// the authority's software fma32 (Boldo-Melquiond-style error term plus
// nearest-neighbor rounding decision).
[[nodiscard]] inline double fma32(double a, double b, double c) noexcept {
  const double product = a * b;
  const double sum = product + c;
  const double back = sum - product;
  const double error = (product - (sum - back)) + (c - back);
  const double rounded = noisemaker::f32(sum);
  if (error == 0.0 || rounded == sum) return rounded;
  const double toward_sum = sum > rounded ? 1.0 : -1.0;
  double neighbor;
  if (rounded == 0.0) {
    // The authority writes bit pattern 1 into the Float32Array view: the
    // smallest positive subnormal.
    neighbor = toward_sum
        * static_cast<double>(std::numeric_limits<float>::denorm_min());
  } else {
    std::uint32_t bits = std::bit_cast<std::uint32_t>(static_cast<float>(rounded));
    if ((rounded > 0.0) == (toward_sum > 0.0)) {
      bits += 1U;
    } else {
      bits -= 1U;
    }
    neighbor = static_cast<double>(std::bit_cast<float>(bits));
  }
  if ((rounded + neighbor) / 2.0 != sum) return rounded;
  return error > 0.0 ? std::max(rounded, neighbor) : std::min(rounded, neighbor);
}

// The hardware `sin_pt_2` product `y * P(y)` with UQ0.23 input truncation and
// the 2^-26 accumulator bias.
[[nodiscard]] inline double metal_sin_pt2_unrounded(double y) noexcept {
  if (y == 0.0) return 0.0;
  constexpr double kUq0_23Scale = 8388608.0;
  constexpr double kHalfPi = 1.5707963267948966;  // Math.PI / 2
  constexpr double kSinPt2Bias = 1.4901161193847656e-8;  // 2 ** -26
  const double yq = std::floor(y * kUq0_23Scale) / kUq0_23Scale;
  const double quotient = (yq == 0.0)
      ? kHalfPi
      : noisemaker::fdlibm::sin(yq * kHalfPi) / yq;
  return y * noisemaker::f32(quotient - kSinPt2Bias);
}

[[nodiscard]] inline double metal_sin_pt2_product(double y) noexcept {
  return noisemaker::f32(metal_sin_pt2_unrounded(y));
}

// Multi-term float32 FMA quarter-turn reduction `x * (2/pi) - q`.
struct QuarterTurn {
  double q;
  double t;
};

[[nodiscard]] inline QuarterTurn metal_reduce_quarter_turn(double value) noexcept {
  constexpr double kTwoOverPi = 0.6366197723675814;  // 2 / Math.PI
  const double x = noisemaker::f32(value);
  const double q = js_round(x * kTwoOverPi);
  QuarterTurn turn{};
  turn.q = q;
  if (std::fabs(q) <= 8388608.0) {  // 2 ** 23
    const double hi = noisemaker::f32(kTwoOverPi);
    const double lo = noisemaker::f32(kTwoOverPi - hi);
    const double lo2 = noisemaker::f32((kTwoOverPi - hi) - lo);
    turn.t = fma32(x, lo2, fma32(x, lo, fma32(x, hi, -q)));
  } else {
    turn.t = noisemaker::f32(x * kTwoOverPi - q);
  }
  return turn;
}

[[nodiscard]] inline float metal_quarter_turn_sin(double value) noexcept {
  if (!std::isfinite(value)) return std::numeric_limits<float>::quiet_NaN();
  if (value == 0.0) return static_cast<float>(value);
  const QuarterTurn turn = metal_reduce_quarter_turn(value);
  const double quad = std::fmod(std::fmod(turn.q, 4.0) + 4.0, 4.0);
  const double ys = std::fabs(turn.t);
  const bool t_negative = turn.t < 0.0
      || (turn.t == 0.0 && std::signbit(turn.t));  // Object.is(t, -0)
  double magnitude;
  bool negative;
  if (static_cast<std::int32_t>(quad) & 1) {
    magnitude = metal_sin_pt2_product(noisemaker::f32(1.0 - ys));
    negative = quad == 3.0;
  } else {
    magnitude = metal_sin_pt2_product(ys);
    negative = (quad == 2.0) != t_negative;
  }
  return static_cast<float>(negative ? -magnitude : magnitude);
}

[[nodiscard]] inline double metal_cos_product(double value) noexcept {
  if (!std::isfinite(value)) return std::numeric_limits<float>::quiet_NaN();
  if (value == 0.0) return 1.0f;
  const QuarterTurn turn = metal_reduce_quarter_turn(value);
  const double quad = std::fmod(std::fmod(turn.q, 4.0) + 4.0, 4.0);
  const double ys = std::fabs(turn.t);
  const bool t_negative = turn.t < 0.0
      || (turn.t == 0.0 && std::signbit(turn.t));  // Object.is(t, -0)
  double magnitude;
  bool negative;
  if (static_cast<std::int32_t>(quad) & 1) {
    magnitude = metal_sin_pt2_unrounded(ys);
    negative = (quad == 1.0) != t_negative;
  } else {
    magnitude = metal_sin_pt2_unrounded(noisemaker::f32(1.0 - ys));
    negative = quad == 2.0;
  }
  return negative ? -magnitude : magnitude;
}

[[nodiscard]] inline float metal_quarter_turn_cos(double value) noexcept {
  return noisemaker::f32(metal_cos_product(value));
}

// Keep the final product unrounded until the subtraction, as in metalCosineWeight.
[[nodiscard]] inline float metal_cosine_weight(double value) noexcept {
  return noisemaker::f32(0.5 - 0.5 * metal_cos_product(value));
}

}  // namespace noisemaker::metal
