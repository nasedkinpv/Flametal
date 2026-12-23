#include "dk2_texture/TqiaDcPredictor.h"

#include <cstddef>
#include <cstdint>

namespace dk2 {
namespace native_texture {
namespace detail {
namespace {

struct DcPeCode {
    std::uint32_t prefixBits;
    std::uint32_t amplitudeBits;
};

// Fixed-original PE intervals (table 7AF4E0, SHA f0c3d55d7fb5ebd9c764aa8f
// 0342118dc5e553d0007e937dc1ee3fdaef812664), all 256 bytes; code = high
// nibble amplitude n, low nibble prefix p. Pure function; no mutable table,
// no runtime reference to the original PE data.
constexpr DcPeCode peCode(std::uint8_t codeByte) noexcept {
    if (codeByte < 0x40u) return {2u, 0u};
    if (codeByte < 0x80u) return {2u, 1u};
    if (codeByte < 0xC0u) return {2u, 2u};
    if (codeByte < 0xE0u) return {3u, 3u};
    if (codeByte < 0xF0u) return {4u, 4u};
    if (codeByte < 0xF8u) return {5u, 5u};
    if (codeByte < 0xFCu) return {6u, 6u};
    if (codeByte < 0xFEu) return {7u, 7u};
    if (codeByte == 0xFEu) return {8u, 8u};
    return {0u, 0u};  // 0xFF: zero-consumption, cursor and predictor unchanged.
}

// LE DWORD read from up to 4 ACTUAL bytes, zero-filled beyond the real span;
// dereference happens only when the byte index is inside the span.
std::uint32_t readWord(std::uint64_t base, const std::uint8_t* stream,
                       std::size_t streamBytes) noexcept {
    std::uint32_t word = 0u;
    for (unsigned j = 0u; j < 4u; ++j) {
        if (base + j < streamBytes) {
            const std::uint32_t byteVal = stream[static_cast<std::size_t>(base + j)];
            word |= byteVal << (j * 8u);
        }
    }
    return word;
}

// MSB-first 32-bit window at logical bit cursor; s==0 returns the first word
// unchanged (SHLD count 0, no shift-by-32 UB).
std::uint32_t peek(std::uint32_t cursor, const std::uint8_t* stream,
                   std::size_t streamBytes) noexcept {
    const std::uint64_t base = static_cast<std::uint64_t>(cursor >> 5u) * 4u;
    const unsigned s = cursor & 31u;
    const std::uint32_t first = readWord(base, stream, streamBytes);
    if (s == 0u) {
        return first;
    }
    return (first << s) | (readWord(base + 4u, stream, streamBytes) >> (32u - s));
}

// Every CONSUMED logical bit must land on a real byte: MSB-first bits inside
// LE dwords -> physical (b/32)*4 + 3 - ((b%32)/8) < streamBytes. count 0
// (the 0xFF path) is vacuously true. Unwrapped uint64 b here; peek may
// zero-fill a next dword, only consumed bits are gated, not all 8 peek bits.
bool canConsume(std::uint32_t cursor, std::uint32_t count, std::size_t streamBytes) noexcept {
    for (std::uint64_t i = 0u; i < count; ++i) {
        const std::uint64_t b = static_cast<std::uint64_t>(cursor) + i;
        if ((b / 32u) * 4u + 3u - ((b % 32u) / 8u) >= streamBytes) {
            return false;
        }
    }
    return true;
}

}  // namespace

DcDecodeResult decodeDcPredictor(const std::uint8_t* stream, std::size_t streamBytes,
                                 std::uint32_t inputBit, std::uint32_t predictorWord) noexcept {
    if (stream == nullptr && streamBytes != 0u) {
        return {DcDecodeStatus::InvalidInput, inputBit, predictorWord};
    }
    const std::uint8_t codeByte = static_cast<std::uint8_t>(peek(inputBit, stream, streamBytes) >> 24u);
    const DcPeCode code = peCode(codeByte);
    if (!canConsume(inputBit, code.prefixBits, streamBytes)) {
        return {DcDecodeStatus::InvalidInput, inputBit, predictorWord};
    }
    std::uint32_t cursor =
        static_cast<std::uint32_t>(static_cast<std::uint64_t>(inputBit) + code.prefixBits);
    std::uint32_t diffWord = 0u;
    if (code.amplitudeBits != 0u) {
        if (!canConsume(cursor, code.amplitudeBits, streamBytes)) {
            return {DcDecodeStatus::InvalidInput, inputBit, predictorWord};
        }
        const std::uint32_t amplitude =
            peek(cursor, stream, streamBytes) >> (32u - code.amplitudeBits);
        if ((amplitude & (1u << (code.amplitudeBits - 1u))) == 0u) {
            diffWord = static_cast<std::uint32_t>(amplitude - ((1u << code.amplitudeBits) - 1u));
        } else {
            diffWord = amplitude;
        }
        cursor =
            static_cast<std::uint32_t>(static_cast<std::uint64_t>(cursor) + code.amplitudeBits);
    }
    return {DcDecodeStatus::Decoded, cursor,
            static_cast<std::uint32_t>(static_cast<std::uint64_t>(predictorWord) + diffWord)};
}

}  // namespace detail
}  // namespace native_texture
}  // namespace dk2
