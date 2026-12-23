#ifndef DK2_TEXTURE_TQIA_AC_COEFFICIENTS_H
#define DK2_TEXTURE_TQIA_AC_COEFFICIENTS_H

// FROZEN internal API for the native AC coefficient decode helper (cycle 486).
// C++17, stdlib only. NOT a launcher/world/renderer/registry component and NOT
// public wiring; intended internal helper of the same decoder unit. Apache-2.0
// (project portable core); no external GPL codec code copied.
//
// The original 659608 routine has ALREADY decoded the DC word and positioned
// the bit cursor when this helper is entered. It writes exactly 64 fixed
// coefficient words, including DC * quant[0] modulo 2^32 at index 0. Bit
// ordering is the actual observed SHLD behaviour: little-endian DWORD words,
// MSB-first bit consumption; the returned next cursor is per the original.
//
// Contract of this bounded implementation:
//  - caller-owned byte stream is real and immutable; typed actual arrays only,
//    no forged spans (no fabricated original tail beyond the given stream);
//    no allocation, no files, no globals;
//  - output coefficients are decoded into a temp then published; a rejection
//    preserves quant, the stream, and the ENTIRE coefficient output, and the
//    returned next cursor equals inputBit; overlapping/invalid input is
//    REJECTED, never repaired by altering borrowed input;
//  - bound-check consumed bits and safely zero-extend speculative word peeks
//    -- no unreadable 4-byte-suffix precondition.

#include <array>
#include <cstddef>
#include <cstdint>
#include <type_traits>

namespace dk2 {
namespace native_texture {
namespace detail {

enum class AcDecodeStatus : std::uint32_t {
    Decoded = 0,
    InvalidInput = 1,
    UnsupportedCode = 2,
    NotImplemented = 3,
};

struct AcDecodeResult {
    AcDecodeStatus status;
    std::uint32_t next_bit;
};

static_assert(std::is_standard_layout<AcDecodeResult>::value, "probe guard object");
static_assert(std::is_trivially_copyable<AcDecodeResult>::value, "probe guard object");

// Decode one AC block's 64 coefficient words from the caller's live stream span.
AcDecodeResult decodeAcCoefficients(const std::uint8_t* stream, std::size_t streamBytes,
                                    std::uint32_t inputBit, std::uint32_t dcWord,
                                    const std::array<std::uint32_t, 64>& quant,
                                    std::array<std::uint32_t, 64>& coefficients) noexcept;

}  // namespace detail
}  // namespace native_texture
}  // namespace dk2

#endif  // DK2_TEXTURE_TQIA_AC_COEFFICIENTS_H
