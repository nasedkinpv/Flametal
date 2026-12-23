// Native post-IDCT colour stage for the observed opaque-32 profile: pure
// integer model of the original PC64/RNE (FCW 0x037F) arithmetic, no host FP,
// no fenv, no heap, no files, no PE/SDK globals, no reference hashes.  The
// original sequence is preserved: exact integer times binary32-coefficient products,
// FADD magic double BEFORE the chroma adds with the first PC64/Q11 RNE round,
// the second PC64/Q11 RNE round on the finished channel sums, THEN the FSTP64
// RNE-integer store and the LOW-DWORD SAR16 index extraction.  Two staged
// rounds before the store are load-bearing and are NOT collapsed into one
// combined YUV round.  All pre-bias numerators are < 2^58 for every signed32
// word, so every intermediate stays inside int64 and no implementation-defined
// signed32 cast is used.  Input is read-only; output may exactly alias one
// input plane, so all 64 words are computed into a local array and published
// only at the end.  The supported domain is the source 1024-entry LUT window
// [-384, 639] per channel index; an out-of-window index publishes nothing.
#include "dk2_texture/TqiaColorOpaque.h"

namespace dk2::native_texture::detail {
namespace {
using std::int64_t;
using std::uint32_t;
using std::uint64_t;

// Common DEN 2^25 factors and channel offsets of the original constants.
constexpr int64_t kYFactor = 39225132;        // Y luma term
constexpr int64_t kGreenCr = -27279754;       // green Cr term
constexpr int64_t kGreenCb = -13119783;       // green Cb term
constexpr int64_t kRedCr = 53754200;          // red single-chroma term
constexpr int64_t kBlueCb = 67947728;         // blue single-chroma term
constexpr int64_t kYOffset = 1048576;         // luma bias word
constexpr int64_t kChromaOffset = 8388608;    // chroma bias word
constexpr uint64_t kMagicLow32 = 32776;       // even low dword of magic double

// No implementation-defined unsigned->signed32 conversion: widen explicitly.
int64_t s32(uint32_t w) { return w < 0x80000000u ? int64_t(w) : int64_t(w) - 4294967296LL; }

// RNE of n/2^shift on the magnitude; |n| < 2^58 so the negation is safe.
// Only shift 14 (PC64/Q11 rounds) and shift 11 (FSTP integer store) are used.
int64_t rneShift(int64_t n, unsigned shift) {
    const bool neg = n < 0;
    const uint64_t mag = neg ? uint64_t(-n) : uint64_t(n);
    uint64_t q = mag >> shift;
    const uint64_t rem = mag & ((1ULL << shift) - 1ULL);
    const uint64_t half = 1ULL << (shift - 1);
    if (rem > half || (rem == half && (q & 1ULL) != 0ULL)) { ++q; }
    return neg ? -int64_t(q) : int64_t(q);
}

// Exact LOW-DWORD SAR16 index extraction: the magnitude-rounded store value
// wraps into uint32, the biased low dword's high half is read unsigned and the
// dword sign bit adjusts by one 16-bit window.  No saturation, no FISTP logic.
int64_t indexFromDword(int64_t stored) {
    const uint32_t low = uint32_t(stored + int64_t(kMagicLow32));
    const uint32_t high = low >> 16;
    return int64_t(high) - ((low & 0x80000000u) != 0u ? 65536 : 0);
}

}  // namespace

OpaqueColorStatus convertOpaqueBgra8x8(const ColorPlanes8x8& input,
                                       std::array<std::uint32_t, 64>& output) noexcept {
    std::array<std::uint32_t, 64> result{};  // local; published only at the end

    for (unsigned i = 0; i < 64u; ++i) {
        const int64_t y = s32(input[0][i]) - kYOffset;
        const int64_t cb = s32(input[1][i]) - kChromaOffset;
        const int64_t cr = s32(input[2][i]) - kChromaOffset;

        // First staged round: exact Y product, magic add, Q11 RNE.
        const int64_t yQ11 = rneShift(y * kYFactor, 14u);
        const int64_t base = yQ11 * 16384;  // signed multiply, not a negative shift

        // Second staged round: chroma terms, biased-Y add, Q11 RNE.
        const int64_t gQ11 = rneShift(base + cr * kGreenCr + cb * kGreenCb, 14u);
        const int64_t rQ11 = rneShift(base + cr * kRedCr, 14u);
        const int64_t bQ11 = rneShift(base + cb * kBlueCb, 14u);

        // Store round then low-dword SAR16: the actual LUT index.
        const int64_t rIndex = indexFromDword(rneShift(rQ11, 11u));
        const int64_t gIndex = indexFromDword(rneShift(gQ11, 11u));
        const int64_t bIndex = indexFromDword(rneShift(bQ11, 11u));

        // Source 1024-entry LUT domain: anything outside publishes nothing.
        if (rIndex < -384 || rIndex > 639 || gIndex < -384 || gIndex > 639 ||
            bIndex < -384 || bIndex > 639) {
            return OpaqueColorStatus::UnsupportedInput;  // output untouched
        }

        // In-window indices clamp to the byte range and pack as 0xFFRRGGBB.
        auto clampByte = [](int64_t v) -> uint32_t { return uint32_t(v < 0 ? 0 : (v > 255 ? 255 : v)); };
        result[i] = 0xFF000000u | (clampByte(rIndex) << 16) | (clampByte(gIndex) << 8) | clampByte(bIndex);
    }

    output = result;  // all 64 words published at once
    return OpaqueColorStatus::Converted;
}
}  // namespace dk2::native_texture::detail
