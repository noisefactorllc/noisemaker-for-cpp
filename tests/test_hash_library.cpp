#include "test_harness.hpp"

#include "noisemaker/glsl_runtime.hpp"
#include "noisemaker/numeric.hpp"

#include <array>
#include <cstdint>

namespace {

using noisemaker::float_bits_to_uint;

TEST(hash_library_matches_bitexact_fixture_vectors) {
  // hash_u32 + hash_to_unorm
  struct HashU32Case { std::uint32_t input; std::uint32_t output; float unorm; };
  const std::array<HashU32Case, 8> hash_u32_cases{{
      {0U, 129708002U, 0.030199944972991943f},
      {1U, 2831084092U, 0.6591631174087524f},
      {42U, 1223963391U, 0.28497612476348877f},
      {1337U, 3761346165U, 0.8757566213607788f},
      {2147483647U, 3919530446U, 0.9125867486000061f},
      {2147483648U, 566699590U, 0.13194501399993896f},
      {3735928559U, 1730779506U, 0.40297847986221313f},
      {4294967295U, 3861530882U, 0.8990827202796936f},
  }};
  for (const auto& c : hash_u32_cases) {
    const std::uint32_t got = noisemaker::nm_hash_u32(c.input);
    REQUIRE(got == c.output);
    REQUIRE(noisemaker::glsl::nm_hash_u32(c.input) == c.output);
    REQUIRE(float_bits_to_uint(noisemaker::nm_hash_to_unorm(got)) == float_bits_to_uint(c.unorm));
    REQUIRE(float_bits_to_uint(noisemaker::glsl::nm_hash_to_unorm(got)) == float_bits_to_uint(c.unorm));
  }

  // hash_uvec2
  struct HashU2Case { std::array<std::uint32_t, 2> input; std::uint32_t output; };
  const std::array<HashU2Case, 5> hash_u2_cases{{
      {{0U, 0U}, 817759070U},
      {{1U, 2U}, 2112726488U},
      {{42U, 99U}, 2495159676U},
      {{4294967295U, 2147483648U}, 2323923399U},
      {{123456U, 789012U}, 731245721U},
  }};
  for (const auto& c : hash_u2_cases) {
    REQUIRE(noisemaker::nm_hash_uvec2(c.input) == c.output);
    REQUIRE(noisemaker::glsl::nm_hash_uvec2(noisemaker::glsl::UVec2(c.input[0], c.input[1])) == c.output);
  }

  // hash_uvec3
  struct HashU3Case { std::array<std::uint32_t, 3> input; std::uint32_t output; };
  const std::array<HashU3Case, 4> hash_u3_cases{{
      {{0U, 0U, 0U}, 2145236065U},
      {{1U, 2U, 3U}, 1493219802U},
      {{17U, 31U, 63U}, 3736070669U},
      {{4294967295U, 305419896U, 2596069104U}, 2744203245U},
  }};
  for (const auto& c : hash_u3_cases) {
    REQUIRE(noisemaker::nm_hash_uvec3(c.input) == c.output);
    REQUIRE(noisemaker::glsl::nm_hash_uvec3(noisemaker::glsl::UVec3(c.input[0], c.input[1], c.input[2])) == c.output);
  }

  // hash_uvec4
  struct HashU4Case { std::array<std::uint32_t, 4> input; std::uint32_t output; };
  const std::array<HashU4Case, 4> hash_u4_cases{{
      {{0U, 0U, 0U, 0U}, 2368882721U},
      {{1U, 2U, 3U, 4U}, 4257183816U},
      {{10U, 20U, 30U, 40U}, 2443925079U},
      {{4294967295U, 0U, 2147483648U, 1U}, 604163281U},
  }};
  for (const auto& c : hash_u4_cases) {
    REQUIRE(noisemaker::nm_hash_uvec4(c.input) == c.output);
    REQUIRE(noisemaker::glsl::nm_hash_uvec4(noisemaker::glsl::UVec4(c.input[0], c.input[1], c.input[2], c.input[3])) == c.output);
  }

  // pcg3d
  struct Pcg3dCase { std::array<std::uint32_t, 3> input; std::array<std::uint32_t, 3> output; };
  const std::array<Pcg3dCase, 4> pcg_cases{{
      {{0U, 0U, 0U}, {2611992518U, 2833812075U, 1058359340U}},
      {{1U, 2U, 3U}, {4204755366U, 1223881804U, 1500469937U}},
      {{7U, 19U, 41U}, {2746097713U, 466482052U, 1646601669U}},
      {{4294967295U, 2147483648U, 2147483647U}, {1742533250U, 1239973399U, 268536087U}},
  }};
  for (const auto& c : pcg_cases) {
    REQUIRE(noisemaker::nm_pcg3d(c.input) == c.output);
    const auto g = noisemaker::glsl::nm_pcg3d(noisemaker::glsl::UVec3(c.input[0], c.input[1], c.input[2]));
    REQUIRE(g[0] == c.output[0] && g[1] == c.output[1] && g[2] == c.output[2]);
  }

  // cell_hash2
  struct Cell2Case { std::array<std::int32_t, 2> cell; std::uint32_t seed; std::uint32_t output; };
  const std::array<Cell2Case, 4> cell2_cases{{
      {{0, 0}, 0U, 2145236065U},
      {{-1, -1}, 1U, 1372802765U},
      {{-123, 456}, 42U, 944083597U},
      {{1024, -2048}, 3735928559U, 3714232730U},
  }};
  for (const auto& c : cell2_cases) {
    REQUIRE(noisemaker::nm_cell_hash2(c.cell, c.seed) == c.output);
    REQUIRE(noisemaker::glsl::nm_cell_hash2(noisemaker::glsl::IVec2(c.cell[0], c.cell[1]), c.seed) == c.output);
  }

  // cell_hash3
  struct Cell3Case { std::array<std::int32_t, 3> cell; std::uint32_t seed; std::uint32_t output; };
  const std::array<Cell3Case, 3> cell3_cases{{
      {{0, 0, 0}, 0U, 2368882721U},
      {{-1, -2, -3}, 7U, 2712296320U},
      {{15, -31, 63}, 99U, 1736753617U},
  }};
  for (const auto& c : cell3_cases) {
    REQUIRE(noisemaker::nm_cell_hash3(c.cell, c.seed) == c.output);
    REQUIRE(noisemaker::glsl::nm_cell_hash3(noisemaker::glsl::IVec3(c.cell[0], c.cell[1], c.cell[2]), c.seed) == c.output);
  }

  // lattice_floor2
  struct Lattice2Case { std::array<float, 2> coord; std::array<std::int32_t, 2> cell; std::uint32_t seed; std::uint32_t output; };
  const std::array<Lattice2Case, 4> lattice2_cases{{
      {{0.0f, 0.0f}, {0, 0}, 7U, 3767225587U},
      {{-0.25f, 1.75f}, {-1, 1}, 7U, 2803433137U},
      {{-3.99f, -0.01f}, {-4, -1}, 7U, 3620266538U},
      {{12.5f, 0.5f}, {12, 0}, 7U, 2006847133U},
  }};
  for (const auto& c : lattice2_cases) {
    const auto cell = noisemaker::nm_lattice_ivec2(c.coord);
    REQUIRE(cell == c.cell);
    REQUIRE(noisemaker::nm_cell_hash2(cell, c.seed) == c.output);
    const auto gcell = noisemaker::glsl::nm_lattice_ivec2(noisemaker::glsl::Vec2(c.coord[0], c.coord[1]));
    REQUIRE(gcell[0] == c.cell[0] && gcell[1] == c.cell[1]);
    REQUIRE(noisemaker::glsl::nm_cell_hash2(gcell, c.seed) == c.output);
  }

  // seed_u32
  struct SeedCase { std::int32_t input; std::uint32_t output; };
  const std::array<SeedCase, 6> seed_cases{{
      {-2147483647 - 1, 2147483648U},
      {-42, 4294967254U},
      {-1, 4294967295U},
      {0, 0U},
      {1, 1U},
      {12345, 12345U},
  }};
  for (const auto& c : seed_cases) {
    REQUIRE(noisemaker::nm_seed_u32(c.input) == c.output);
    REQUIRE(noisemaker::glsl::nm_seed_u32(c.input) == c.output);
  }

  // rand_u32
  struct RandU32Case { std::uint32_t seed; std::uint32_t index; std::uint32_t output; };
  const std::array<RandU32Case, 4> rand_u32_cases{{
      {0U, 0U, 817759070U},
      {1U, 0U, 1583546800U},
      {42U, 7U, 2386313513U},
      {4294967295U, 1337U, 1924706804U},
  }};
  for (const auto& c : rand_u32_cases) {
    REQUIRE(noisemaker::nm_rand_u32(c.seed, c.index) == c.output);
    REQUIRE(noisemaker::glsl::nm_rand_u32(c.seed, c.index) == c.output);
  }

  // rand_f32
  struct RandF32Case { std::uint32_t seed; std::uint32_t index; std::uint32_t f32_bits; };
  const std::array<RandF32Case, 4> rand_f32_cases{{
      {0U, 0U, 1044576268U},
      {1U, 0U, 1052558850U},
      {42U, 7U, 1057897537U},
      {4294967295U, 1337U, 1055224162U},
  }};
  for (const auto& c : rand_f32_cases) {
    REQUIRE(float_bits_to_uint(noisemaker::nm_rand_f32(c.seed, c.index)) == c.f32_bits);
    REQUIRE(float_bits_to_uint(noisemaker::glsl::nm_rand_f32(c.seed, c.index)) == c.f32_bits);
  }

  // lattice_i32
  struct Lattice1Case { float input; std::int32_t output; std::uint32_t u32_bits; };
  const std::array<Lattice1Case, 5> lattice1_cases{{
      {-2.1f, -3, 4294967293U},
      {-1.0f, -1, 4294967295U},
      {-0.01f, -1, 4294967295U},
      {0.0f, 0, 0U},
      {3.75f, 3, 3U},
  }};
  for (const auto& c : lattice1_cases) {
    const std::int32_t got = noisemaker::nm_lattice_i32(c.input);
    REQUIRE(got == c.output);
    REQUIRE(static_cast<std::uint32_t>(got) == c.u32_bits);
    REQUIRE(noisemaker::glsl::nm_lattice_i32(c.input) == c.output);
  }

  // lattice_ivec3
  struct Lattice3Case { std::array<float, 3> coord; std::uint32_t seed; std::array<std::int32_t, 3> cell; std::uint32_t output; };
  const std::array<Lattice3Case, 3> lattice3_cases{{
      {{-1.25f, 0.5f, -0.01f}, 99U, {-2, 0, -1}, 1468301898U},
      {{3.75f, -2.0f, 4.99f}, 99U, {3, -2, 4}, 2497827351U},
      {{0.0f, -0.5f, 100.25f}, 99U, {0, -1, 100}, 747315264U},
  }};
  for (const auto& c : lattice3_cases) {
    const auto cell = noisemaker::nm_lattice_ivec3(c.coord);
    REQUIRE(cell == c.cell);
    REQUIRE(noisemaker::nm_cell_hash3(cell, c.seed) == c.output);
    const auto gcell = noisemaker::glsl::nm_lattice_ivec3(noisemaker::glsl::Vec3(c.coord[0], c.coord[1], c.coord[2]));
    REQUIRE(gcell[0] == c.cell[0] && gcell[1] == c.cell[1] && gcell[2] == c.cell[2]);
    REQUIRE(noisemaker::glsl::nm_cell_hash3(gcell, c.seed) == c.output);
  }
}

}  // namespace
