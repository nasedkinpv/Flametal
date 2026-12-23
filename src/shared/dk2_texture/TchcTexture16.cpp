#include "dk2_texture/TchcTexture16.h"
#include "dk2_texture/TqiaTextureDecoder.h"

// Bounded TCHCv4 resource-frontend body: real bytes only, accepted native
// payload decoder called, no registry/heap/files/FP/mutable globals.
#include <cstring>
#include <limits>

namespace dk2::native_texture {
namespace {

constexpr std::size_t kHeaderBytes = 16;
constexpr std::size_t kRecordHeader = 12;
constexpr std::size_t kMinRecord = 5;   // declared-count bound per header contract
constexpr std::size_t kMaxName = 255;
constexpr std::uint32_t kVersion4 = 4;

std::uint32_t loadLe32(const std::uint8_t* p) noexcept {
    return static_cast<std::uint32_t>(p[0]) | (static_cast<std::uint32_t>(p[1]) << 8) |
           (static_cast<std::uint32_t>(p[2]) << 16) | (static_cast<std::uint32_t>(p[3]) << 24);
}

std::uint16_t loadLe16(const std::uint8_t* p) noexcept {
    return static_cast<std::uint16_t>(static_cast<std::uint32_t>(p[0]) |
                                      (static_cast<std::uint32_t>(p[1]) << 8));
}

bool spanReadable(const void* p, std::size_t n) noexcept {
    const std::uintptr_t a = reinterpret_cast<std::uintptr_t>(p);
    return a <= std::numeric_limits<std::uintptr_t>::max() - n;
}

}  // namespace

CacheTexture16Result acquireTchcTexture16(const std::uint8_t* index, std::size_t indexBytes,
    const std::uint8_t* data, std::size_t dataBytes, const char* exactName,
    std::size_t nameBytes) noexcept {
    using St = CacheTexture16Status;

    // 1. Spans: null anywhere is InvalidSpan even when empty; query name shape.
    if (index == nullptr || data == nullptr || exactName == nullptr) {
        return {St::InvalidSpan, {}};
    }
    if (nameBytes < 1 || nameBytes > kMaxName) {
        return {St::InvalidSpan, {}};
    }
    // Reject wrapping ranges before reading even the query's first byte.
    if (!spanReadable(index, indexBytes) || !spanReadable(data, dataBytes) ||
        !spanReadable(exactName, nameBytes)) {
        return {St::InvalidSpan, {}};
    }
    for (std::size_t i = 0; i < nameBytes; ++i) {
        if (exactName[i] == '\0') {
            return {St::InvalidSpan, {}};
        }
    }

    // 2. Full structural INDEX parse to EXACT EOF before any resource exists.
    if (indexBytes < kHeaderBytes) {
        return {St::InvalidIndex, {}};
    }
    if (index[0] != 0x54u || index[1] != 0x43u || index[2] != 0x48u ||
        index[3] != 0x43u) {  // "TCHC" bytes, opaque compare
        return {St::InvalidIndex, {}};
    }
    if (loadLe32(index + 4) != indexBytes) {
        return {St::InvalidIndex, {}};
    }
    if (loadLe32(index + 8) != kVersion4) {
        return {St::InvalidIndex, {}};
    }
    const std::size_t count = loadLe32(index + 12);
    if (count > (indexBytes - kHeaderBytes) / kMinRecord) {
        return {St::InvalidIndex, {}};
    }
    bool selected = false;  // offset 0 in DATA can be a valid record
    std::size_t selNamePos = 0;
    std::size_t selNameLen = 0;
    std::uint32_t selOffset = 0;
    std::size_t pos = kHeaderBytes;
    for (std::size_t i = 0; i < count; ++i) {
        if (pos >= indexBytes) {
            return {St::InvalidIndex, {}};
        }
        const std::size_t nameStart = pos;
        while (pos < indexBytes && index[pos] != 0u) {
            ++pos;
        }
        if (pos >= indexBytes) {
            return {St::InvalidIndex, {}};  // unterminated name
        }
        const std::size_t nameLen = pos - nameStart;
        if (nameLen == 0u || nameLen > kMaxName) {
            return {St::InvalidIndex, {}};  // empty or too-long name
        }
        ++pos;  // consume the NUL terminator
        if (pos > indexBytes - 4u) {
            return {St::InvalidIndex, {}};  // short record offset field
        }
        const std::uint32_t recOffset = loadLe32(index + pos);
        pos += 4u;
        // 3. Exact opaque byte-name compare; only the selected key is deduped.
        if (nameLen == nameBytes && std::memcmp(index + nameStart, exactName, nameBytes) == 0) {
            if (selected) {
                return {St::InvalidIndex, {}};  // duplicate selected key
            }
            selected = true;
            selNamePos = nameStart;
            selNameLen = nameLen;
            selOffset = recOffset;
        }
    }
    if (pos != indexBytes) {
        return {St::InvalidIndex, {}};  // count/EOF mismatch
    }
    if (!selected) {
        return {St::NotFound, {}};
    }

    // 4. Selected DATA record bounds (size_t arithmetic, subtraction form).
    const std::size_t off = static_cast<std::size_t>(selOffset);
    if (off > dataBytes) {
        return {St::InvalidIndex, {}};
    }
    const std::size_t remaining = dataBytes - off;
    if (remaining < kRecordHeader) {
        return {St::InvalidIndex, {}};
    }
    const std::uint32_t width = loadLe32(data + off);
    const std::uint32_t height = loadLe32(data + off + 4u);
    const std::uint32_t payloadBytes = loadLe32(data + off + 8u);
    if (payloadBytes > remaining - kRecordHeader) {
        return {St::InvalidIndex, {}};
    }

    // 5. Supported current profile only; other profiles get zero resource.
    const std::uint8_t* payload = data + off + kRecordHeader;
    if (width != 16u || height != 16u || payloadBytes < 8u || loadLe16(payload) != 16u ||
        loadLe16(payload + 2u) != 16u || (payload[4] & 0x91u) != 0x11u) {
        return {St::UnsupportedTexture, {}};
    }

    // 6. Owned value: zero-initialised, filled, published only on decoder success.
    CacheTexture16Result result{St::Acquired, {}};
    std::memcpy(result.resource.name.data(), index + selNamePos, selNameLen);
    result.resource.name_bytes = selNameLen;
    result.resource.record_offset = selOffset;
    result.resource.payload_bytes = payloadBytes;
    result.resource.width = width;
    result.resource.height = height;
    const TextureDecodeResult decoded =
        decodeTqia16Argb32(payload, payloadBytes, result.resource.pixels.data(), 1024u, 64u);
    if (decoded.status != TextureDecodeStatus::Decoded || decoded.bytes_written != 1024u) {
        return {St::DecodeRejected, {}};  // fully zero resource on late failure
    }
    return result;
}

}  // namespace dk2::native_texture
