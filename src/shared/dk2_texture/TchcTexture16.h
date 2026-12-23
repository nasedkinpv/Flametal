#pragma once
// Cycle 592 resource-acquisition boundary: actual TCHCv4 INDEX + DATA bytes +
// one exact cache name in, one OWNED named 16x16 opaque pixel resource value
// out, composed with the ACCEPTED native payload decoder (that
// accepted code stays protected; this API never re-implements it). It removes
// the Python selected-payload extraction. Format/frontend boundary over real
// bytes only — no ABI claim, no equivalence claim about the unread original
// lazy loader. This parser does not implement SHA/name whitelists.
//
// Callers (the file owner that may read .dir/.dat into byte spans) keep
// ownership; buffers are BORROWED only during the call. The returned value is
// self-contained: no guest pointers, no persistent global map, no new
// registry/world/renderer/launcher. Input buffers are read-only. No heap, no
// files, no global mutable state and no FP operations inside acquisition.
//
// Resource contract: observed/valid ONLY when status == Acquired. The resource owns
// name_bytes of the exact opaque name with the array remainder NUL-filled, and
// 1024 LE BGRA pixel bytes (256 pixels), stride 64. Every failure returns COMPLETELY zero
// resource fields/arrays.
//
// Bounded format contract:
// - INDEX >= 16 bytes; magic "TCHC" at 0; LE declared extent at 4 matches
//   indexBytes; version 4 at 8; count at 12; count bounded by the remaining
//   minimum record (5). From offset 16, entries are non-empty NUL-terminated
//   names (<= 255 bytes) + LE uint32 DATA offset. Parse the declared count
//   EXACTLY to the index end, no unchecked loads; a duplicate SELECTED key is
//   InvalidIndex.
// - Exact opaque byte-name comparison; caller name 1..255 bytes, no embedded
//   NUL; no MM/case/path normalization. Spans/null/overflow checked safely.
// - ALL index structural validation happens before publishing the selected
//   record; unrelated trailing DATA is allowed. Selected DATA record: 12-byte
//   header (LE width, height, payloadBytes), payload extent inside data;
//   supported LE 16x16 with flags (p4 & 0x91) == 0x11 -> accepted decode
//   TQIA16 ARGB32 into the resource pixels.
// - Boundaries: missing name -> NotFound; malformed index/selected-record
//   bounds -> InvalidIndex; bad span -> InvalidSpan; other texture profile ->
//   UnsupportedTexture; decoder rejection -> DecodeRejected.
// NotImplemented is reserved for the isolated missing-body verification control.
#include <array>
#include <cstddef>
#include <cstdint>

namespace dk2::native_texture {

enum class CacheTexture16Status : std::uint32_t {
    Acquired = 0, InvalidSpan = 1, InvalidIndex = 2, NotFound = 3,
    UnsupportedTexture = 4, DecodeRejected = 5, NotImplemented = 6
};

struct CacheTexture16Resource {
    std::uint32_t record_offset;
    std::uint32_t payload_bytes;
    std::uint32_t width;
    std::uint32_t height;
    std::size_t name_bytes;
    std::array<char, 256> name;
    std::array<std::uint8_t, 1024> pixels;
};

struct CacheTexture16Result { CacheTexture16Status status; CacheTexture16Resource resource; };

CacheTexture16Result acquireTchcTexture16(const std::uint8_t* index, std::size_t indexBytes,
    const std::uint8_t* data, std::size_t dataBytes, const char* exactName,
    std::size_t nameBytes) noexcept;

}  // namespace dk2::native_texture
