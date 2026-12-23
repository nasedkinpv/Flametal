#pragma once
// Integer-only opaque 32-bit colour stage for a fixed observed profile.
// No original-code dependency, expected outputs or host FP arithmetic.
// - Input planes 0/1/2 in order: canonical IDCT row-major 8x8 signed-32-bit
//   patterns (post-IDCT words).
// - Output: 64 packed words 0xFFRRGGBB, serialized LE as BGRA.
// - The original PC64/RNE biased-binary64 store + low-word SAR16/LUT domain
//   [-384,639] per computed channel index is the only supported domain;
//   unsupported inputs MUST publish nothing. No SHA/case whitelists.
// - Supported conversion publishes all 64 words exactly once. Input is
//   read-only unless selected as output; output may exactly alias ONE input plane
//   (read all input before publishing any output word).
// - No heap, files, PE/SDK globals, test references, host FP environment
//   changes or host rounding-mode dependence.
#include <array>
#include <cstdint>

namespace dk2::native_texture::detail {
using ColorPlanes8x8 = std::array<std::array<std::uint32_t, 64>, 3>;

enum class OpaqueColorStatus : std::uint32_t {
    Converted = 0,
    UnsupportedInput = 1,
    NotImplemented = 2
};

OpaqueColorStatus convertOpaqueBgra8x8(const ColorPlanes8x8& input,
                                       std::array<std::uint32_t, 64>& output) noexcept;
}  // namespace dk2::native_texture::detail
