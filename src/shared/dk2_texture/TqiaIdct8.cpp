// Native IDCT-B kernel for the TQIA 0x659A90 leaf: pure integer model of the
// original x87 stage under PC64/RNE (FCW 0x037F), NOT the caller's 0x027F.
// The three binary32 constants are exact rationals c3C=9079764/2^24,
// c40=10960245/2^23, c44=12840725/2^25; every intermediate numerator magnitude
// stays < 2^58 for all signed32 A/B, so the original PC64 arithmetic is exact
// and the leaf runs on int64 fixed point with no host FP, no rounding-mode
// dependence and no floating types.  No allocation, no files, no PE globals;
// the disjoint input stays immutable and exact in-place aliasing works because
// every input word is snapshotted into locals before any output word is
// published.  All ADD/SUB/LEA/doublings use uint32 wrap; the only signed math
// is the bounded rational numerators and high32's safe int64 product.
#include "dk2_texture/TqiaIdct8.h"

namespace dk2::native_texture::detail {
namespace {
using std::int64_t;
using std::uint32_t;
using std::uint64_t;

constexpr int64_t kNA44 = 12840725;           // c44 numerator over 2^25
constexpr int64_t kNA = 2 * 9079764;          // c3C numerator scaled to 2^25
constexpr int64_t kNB = 4 * 10960245;         // c40 numerator scaled to 2^25
constexpr int64_t kImulMagic = 1518500250LL;  // IMUL dword const 0x5a82799a

constexpr uint32_t kIndef = 0x80000000u;      // masked-invalid FISTP word

// No implementation-defined unsigned->signed32 conversion: widen explicitly.
int64_t s32(uint32_t w) { return w < 0x80000000u ? int64_t(w) : int64_t(w) - 4294967296LL; }

// High 32 bits of signed IMUL(w, m32const); signed shift avoided entirely.
uint32_t high32(uint32_t w) { return uint32_t(uint64_t(s32(w) * kImulMagic) >> 32); }

// RNE of n/2^25 on the magnitude; rounded value outside signed32 -> 0x80000000.
uint32_t rne25(int64_t n) {
    const bool neg = n < 0;               // |n| < 2^58, so -n cannot overflow
    const uint64_t mag = neg ? uint64_t(-n) : uint64_t(n);
    uint64_t q = mag >> 25;
    const uint64_t rem = mag & ((1ULL << 25) - 1ULL);
    if (rem > (1ULL << 24) || (rem == (1ULL << 24) && (q & 1ULL) != 0ULL)) { ++q; }
    const int64_t rounded = neg ? -int64_t(q) : int64_t(q);
    if (rounded < -2147483648LL || rounded > 2147483647LL) { return kIndef; }
    return uint32_t(rounded);             // two's-complement modulo cast
}

}  // namespace

bool inverseDct8(const std::array<std::uint32_t, 8>& input,
                 std::array<std::uint32_t, 8>& output) noexcept {
    // Snapshot every input word first: this supports exact in-place aliasing.
    uint32_t x[8];
    for (unsigned i = 0; i < 8u; ++i) { x[i] = input[i]; }

    // Odd stage (FILD ints A/B; integer datapath wraps as uint32).
    const uint32_t odd35 = x[3] + x[5];
    const uint32_t odd17 = x[7] + x[1];
    const int64_t A = s32(x[5] - x[3]);
    const int64_t B = s32(x[1] - x[7]);
    const int64_t AB = A + B;
    const uint32_t u = rne25(kNA * A + kNA44 * AB);   // FISTP -> [0x7af020]
    const uint32_t v = rne25(kNB * B - kNA44 * AB);   // FISTP -> [0x7af028]
    uint32_t dOdd = high32(odd17 - odd35);
    dOdd += dOdd;
    const uint32_t t24 = u + dOdd;
    const uint32_t t28 = v + dOdd;
    const uint32_t t2c = v + odd35 + odd17;           // [0x7af02c] slot

    // Even stage (dEven = doubled IMUL-high of x2-x6; LEA/SUB wrap).
    const uint32_t eeSum = x[0] + x[4];
    const uint32_t eeDiff = x[0] - x[4];
    uint32_t dEven = high32(x[2] - x[6]);
    dEven += dEven;
    const uint32_t sum26 = x[6] + x[2] + dEven;
    const uint32_t p1 = eeDiff + dEven;
    const uint32_t p2 = eeDiff - dEven;
    const uint32_t p0 = sum26 + eeSum;
    const uint32_t p3 = eeSum - sum26;

    // Assemble in a local result array, then publish the 8 words at the end.
    const uint32_t result[8] = {p0 + t2c, p1 + t28, p2 + t24, p3 + u,
                                p3 - u, p2 - t24, p1 - t28, p0 - t2c};
    for (unsigned i = 0; i < 8u; ++i) { output[i] = result[i]; }
    return true;  // all 8 words published
}

bool inverseDctBlock8x8(const std::array<std::uint32_t, 64>& input,
                        std::array<std::uint32_t, 64>& output) noexcept {
    // Two-pass composition of the accepted native 1-D kernel; the original
    // scratch stride/padding is not part of the canonical 64-word result.
    // output stays untouched until both passes complete, so an exact in-place
    // alias is safe: the first pass fully consumes input via row locals.
    std::array<std::uint32_t, 64> transposed{};
    std::array<std::uint32_t, 64> result{};
    std::array<std::uint32_t, 8> row{};
    std::array<std::uint32_t, 8> transformed{};

    // Pass 1: gather each input row, run inverseDct8, scatter column-wise.
    for (unsigned r = 0; r < 8u; ++r) {
        for (unsigned c = 0; c < 8u; ++c) { row[c] = input[r * 8u + c]; }
        if (!inverseDct8(row, transformed)) { return false; }
        for (unsigned c = 0; c < 8u; ++c) { transposed[c * 8u + r] = transformed[c]; }
    }

    // Pass 2 runs only after ALL first-pass input is consumed.
    for (unsigned r = 0; r < 8u; ++r) {
        for (unsigned c = 0; c < 8u; ++c) { row[c] = transposed[r * 8u + c]; }
        if (!inverseDct8(row, transformed)) { return false; }
        for (unsigned c = 0; c < 8u; ++c) { result[r * 8u + c] = transformed[c]; }
    }

    // Commit: publish the whole block only after both passes finish.
    output = result;
    return true;
}

}  // namespace dk2::native_texture::detail
