#pragma once
// Native TQIA IDCT8 kernel unit: 8 signed 32-bit word bitpatterns -> 8 words.
// Header is contract only: no predicted outputs, no constants, no tables.
// - Input words are the original 0x659A90 call-site bitpatterns as observed
//   under original x87 PC64/RNE (FPCW 0x37F); no DC fast branch.
// - Caller owns both arrays; disjoint form: input stays immutable.
// - Exact in-place aliasing (input === output) is supported: the kernel must
//   fully read input before publishing any output word.
// - Publishes the 8 output words only; the full-pixel contract and x87
//   caller FP state restoration belong to the caller, not to this unit.
// - False: reserved unimplemented status, no output writes.
//   True: all 8 output words published.
// No allocation, files, PE/SDK globals or retained pointers.
// The native body must preserve the host FP environment and must not depend
// on host rounding mode (exact integer fixed point from binary32 constant
// data is allowed only after proof).
#include <array>
#include <cstdint>

namespace dk2::native_texture::detail {
bool inverseDct8(const std::array<std::uint32_t, 8>& input,
                 std::array<std::uint32_t, 8>& output) noexcept;
// Two logical passes over an 8x8 coefficient block, in original B-call row order.
// The first pass is transposed before the second; original stride-9 scratch and
// stride-64 destination padding are not part of this canonical 64-word result.
// Exact in-place aliasing is supported; false publishes no output words.
bool inverseDctBlock8x8(const std::array<std::uint32_t, 64>& input,
                        std::array<std::uint32_t, 64>& output) noexcept;
}  // namespace dk2::native_texture::detail
