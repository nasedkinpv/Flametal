// Native TQIA 16x16 full-colour decoder body (implementation stage after the
// fresh574 semantic RED gate). C++17, integer-only, stdlib only; calls the
// accepted detail kernels only. Validation precedence in this body: null / short
// prefix span / stride<64 / insufficient writable extent / address wrap ->
// InvalidSpan; declared input/output span overlap (exact or partial alias) ->
// OverlappingSpans (disjoint adjacency legal); fixed-prefix dims/profile ->
// UnsupportedProfile. Every rejection publishes nothing and reports 0 bytes;
// success is a single publish phase of exactly 1024 data bytes. Apache-2.0 portable core.

#include "TqiaTextureDecoder.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>

#include "TqiaAcCoefficients.h"
#include "TqiaColorOpaque.h"
#include "TqiaDcPredictor.h"
#include "TqiaIdct8.h"

namespace dk2 {
namespace native_texture {
namespace {

constexpr std::size_t kPrefixBytes = 8;        // bitstream starts at payload+8
constexpr std::size_t kDataBytesPerRow = 64;   // full 16-pixel BGRA output row
constexpr std::size_t kTotalDataBytes = 1024;  // full 16x16 frame of data

// Canonical AC quantization matrix: source 0x6C10C0 (*8) -> runtime 0x7982F0,
// consumed by original AC 659608/6597F4. Source-proven algorithm constants,
// runtime573-confirmed across all 64 words; the first actual word is 65536.
constexpr std::array<std::uint32_t, 64> kAcQuant = {{
    65536,  47248,  50160,  55736,  65536,  83408, 121096, 237536,
    47248,  34064,  36160,  40184,  47248,  60136,  87304, 171256,
    50160,  36160,  38392,  42656,  50160,  63840,  92680, 181800,
    55736,  40184,  42656,  47400,  55736,  70936, 102984, 202008,
    65536,  47248,  50160,  55736,  65536,  83408, 121096, 237536,
    83408,  60136,  63840,  70936,  83408, 106160, 154128, 302328,
    121096,  87304,  92680, 102984, 121096, 154128, 223752, 438912,
    237536, 171256, 181800, 202008, 237536, 302328, 438912, 860952,
}};

// Physical byte of the little-endian-DWORD stream carrying logical bit b
// (MSB-first). Callers must bounds-check the returned index before loading.
constexpr std::size_t bitByte(std::uint32_t bit) noexcept {
    return static_cast<std::size_t>(bit / 32u) * 4u + (3u - (bit % 32u) / 8u);
}

// Bounds-checked single logical-bit peek; false means the byte is outside the
// declared stream span -- no speculative out-of-span load is ever performed.
bool peekBit(const std::uint8_t* stream, std::size_t streamBytes, std::uint32_t bit,
             std::uint32_t* value) noexcept {
    const std::size_t byte = bitByte(bit);
    if (byte >= streamBytes) {
        return false;
    }
    *value = (static_cast<std::uint32_t>(stream[byte]) >> (7u - (bit % 8u))) & 1u;
    return true;
}

}  // namespace

TextureDecodeResult decodeTqia16Argb32(const std::uint8_t* payload, std::size_t payloadBytes,
                                       std::uint8_t* output, std::size_t outputBytes,
                                       std::size_t rowStrideBytes) noexcept {
    constexpr auto kInvalidSpan = TextureDecodeStatus::InvalidSpan;
    constexpr auto kUnsupported = TextureDecodeStatus::UnsupportedProfile;

    // --- Validation before any dereference or publication -----------------------
    if (payload == nullptr || output == nullptr) { return {kInvalidSpan, 0}; }
    if (payloadBytes < kPrefixBytes) { return {kInvalidSpan, 0}; }
    if (rowStrideBytes < kDataBytesPerRow) { return {kInvalidSpan, 0}; }

    // Checked uintptr span endpoints over the full declared lengths (no fabricated
    // pointer+length arithmetic; wrap rejected).
    const std::uintptr_t pBase = reinterpret_cast<std::uintptr_t>(payload);
    const std::uintptr_t oBase = reinterpret_cast<std::uintptr_t>(output);
    constexpr std::uintptr_t kAddrMax = std::numeric_limits<std::uintptr_t>::max();
    constexpr std::size_t kSizeMax = std::numeric_limits<std::size_t>::max();
    if (payloadBytes > kAddrMax - pBase || outputBytes > kAddrMax - oBase) {
        return {kInvalidSpan, 0};
    }
    // Writable extent 15*stride + 64 computed without overflow; the last row's
    // trailing padding need not exist.
    if (rowStrideBytes > (kSizeMax - kDataBytesPerRow) / 15u) { return {kInvalidSpan, 0}; }
    if (15u * rowStrideBytes + kDataBytesPerRow > outputBytes) { return {kInvalidSpan, 0}; }

    // Declared input/output span overlap: exact or partial aliases rejected;
    // disjoint adjacency (pEnd == oBase and mirror) is legal.
    if (pBase < oBase + outputBytes && oBase < pBase + payloadBytes) {
        return {TextureDecodeStatus::OverlappingSpans, 0};
    }

    // Fixed profile from the native fixed prefix: LE16 dims 16/16 in the first
    // four bytes and (payload[4] & 0x91) == 0x11. Other modes make no claim here.
    if (payload[0] != 0x10u || payload[1] != 0x00u || payload[2] != 0x10u ||
        payload[3] != 0x00u || (payload[4] & 0x91u) != 0x11u) {
        return {kUnsupported, 0};
    }

    // --- Decode into a local full 16x16 BGRA staging buffer ----------------------
    const std::uint8_t* stream = payload + kPrefixBytes;
    const std::size_t streamBytes = payloadBytes - kPrefixBytes;
    std::uint32_t cursor = 0u;                          // global bit cursor, reset once
    std::array<std::uint32_t, 3> predictor = {{0u, 0u, 0u}};  // retained per plane
    std::array<std::uint8_t, kTotalDataBytes> staging{};

    for (int tileY = 0; tileY < 2; ++tileY) {
        for (int tileX = 0; tileX < 2; ++tileX) {
            detail::ColorPlanes8x8 planes{};
            for (int plane = 0; plane < 3; ++plane) {
                const detail::DcDecodeResult dc =
                    detail::decodeDcPredictor(stream, streamBytes, cursor, predictor[plane]);
                if (dc.status != detail::DcDecodeStatus::Decoded) { return {kInvalidSpan, 0}; }
                cursor = dc.next_bit;
                const std::uint32_t dcWord = dc.dc_word;
                predictor[plane] = dcWord;              // retained for this plane's next block

                std::uint32_t hiBit = 0u;
                std::uint32_t loBit = 0u;
                if (!peekBit(stream, streamBytes, cursor, &hiBit) ||
                    !peekBit(stream, streamBytes, cursor + 1u, &loBit)) {
                    return {kInvalidSpan, 0};
                }
                if (hiBit * 2u + loBit == 2u) {
                    // Original 65C120 fast broadcast: consume the marker bits only.
                    cursor += 2u;                       // unsigned consumption
                    planes[plane].fill(static_cast<std::uint32_t>(dcWord << 16));
                } else {
                    // Normal branch never bypasses accepted AC + IDCT; the marker
                    // itself is NOT consumed here -- AC advances the cursor itself.
                    const detail::AcDecodeResult ac = detail::decodeAcCoefficients(
                        stream, streamBytes, cursor, dcWord, kAcQuant, planes[plane]);
                    if (ac.status == detail::AcDecodeStatus::InvalidInput) {
                        return {kInvalidSpan, 0};
                    }
                    if (ac.status != detail::AcDecodeStatus::Decoded) {
                        return {kUnsupported, 0};       // unsupported AC code / reserved
                    }
                    cursor = ac.next_bit;
                    if (!detail::inverseDctBlock8x8(planes[plane], planes[plane])) {
                        return {kUnsupported, 0};       // accepted-kernel failure is impossible here
                    }
                }
            }

            std::array<std::uint32_t, 64> colors{};
            const detail::OpaqueColorStatus color = detail::convertOpaqueBgra8x8(planes, colors);
            if (color != detail::OpaqueColorStatus::Converted) { return {kUnsupported, 0}; }

            for (int py = 0; py < 8; ++py) {
                const std::size_t srow = static_cast<std::size_t>(tileY) * 8u + py;
                for (int px = 0; px < 8; ++px) {
                    const std::size_t off = srow * kDataBytesPerRow +
                                            static_cast<std::size_t>(tileX) * 32u +
                                            static_cast<std::size_t>(px) * 4u;
                    // Serialize 0xFFRRGGBB low byte first -- portable LE BGRA, never
                    // a host-endian reinterpretation.
                    const std::uint32_t w = colors[static_cast<std::size_t>(py) * 8u + px];
                    staging[off + 0] = static_cast<std::uint8_t>(w & 0xFFu);
                    staging[off + 1] = static_cast<std::uint8_t>((w >> 8) & 0xFFu);
                    staging[off + 2] = static_cast<std::uint8_t>((w >> 16) & 0xFFu);
                    staging[off + 3] = static_cast<std::uint8_t>((w >> 24) & 0xFFu);
                }
            }
        }
    }

    // --- Single publish phase after all four tiles succeed ------------------------
    for (int row = 0; row < 16; ++row) {
        std::memcpy(output + static_cast<std::size_t>(row) * rowStrideBytes,
                    staging.data() + static_cast<std::size_t>(row) * kDataBytesPerRow,
                    kDataBytesPerRow);
    }
    return {TextureDecodeStatus::Decoded, kTotalDataBytes};
}

}  // namespace native_texture
}  // namespace dk2
