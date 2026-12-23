#ifndef DK2_TEXTURE_TQIA_DC_PREDICTOR_H
#define DK2_TEXTURE_TQIA_DC_PREDICTOR_H

// Portable DC predictor step, C++17 stdlib only. Caller span real and
// immutable; one fixed original DC lookup prefix/amplitude and modulo-32
// predictor step ONLY; LE DWORD words, MSB-first bits like accepted AC; NO
// AC-marker consumption here; no AC/IDCT/color/quant/parser/world/renderer.
// All 256 table cases (incl. zero-consumption 0xFF) supported when consumed
// physical bytes exist; insufficient PHYSICAL consumed bits -> InvalidInput
// with next_bit=inputBit, dc_word=predictorWord unchanged. Peeks may safely
// zero-extend, never consume a missing byte; no read-beyond-span suffix
// precondition; null+nonzero span invalid; no allocations/files/globals/
// SDK/PE/test refs; no host FP state/roundmode dependence; result BY VALUE
// (no output buffer/alias destination); no original ABI/x87 flag claim.

#include <cstddef>
#include <cstdint>
#include <type_traits>

namespace dk2 {
namespace native_texture {
namespace detail {
enum class DcDecodeStatus : std::uint32_t {
    Decoded = 0,
    InvalidInput = 1,
    NotImplemented = 2,
};

struct DcDecodeResult {
    DcDecodeStatus status;
    std::uint32_t next_bit;
    std::uint32_t dc_word;
};

static_assert(std::is_standard_layout<DcDecodeResult>::value, "probe guard object");
static_assert(std::is_trivially_copyable<DcDecodeResult>::value, "probe guard object");

DcDecodeResult decodeDcPredictor(const std::uint8_t* stream, std::size_t streamBytes,
                                 std::uint32_t inputBit, std::uint32_t predictorWord) noexcept;

}  // namespace detail
}  // namespace native_texture
}  // namespace dk2

#endif  // DK2_TEXTURE_TQIA_DC_PREDICTOR_H
