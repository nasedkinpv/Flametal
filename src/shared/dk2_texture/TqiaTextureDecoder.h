#ifndef DK2_TEXTURE_TQIA_TEXTURE_DECODER_H
#define DK2_TEXTURE_TQIA_TEXTURE_DECODER_H

// Native CPU TQIA fixed-profile texture decoder; original cycle480 API retained.
// C++17, stdlib only. One decoder unit -- NOT a launcher/world/renderer/registry
// component. Apache-2.0 (project portable core); no external GPL codec code copied.
//
// Fixed profile: 16x16 pixels, full 8-bit ARGB, selected by flag mask
// (p[4] & 0x91) == 0x11 on a structurally compatible TQIA payload AFTER the
// 12-byte entry header, INCLUDING its 8-byte prefix, which is what the native
// API consumes. The test oracle pins a 204-byte sample and its measured pixels;
// neither its hash nor its exact byte length is a production identity check.
// First 4 payload bytes are LE 16/16. The
// bitstream starts at payload+8 (authentic: 5B26F0 calls 659580 with param1+8).
// Output pixels use BGRA byte order under the declared packed-LE ARGB masks;
// rowStrideBytes is a caller argument (verified original row stride: 80 bytes
// for a 64-byte data row). Future unsupported profiles must be REJECTED without
// writing -- no pretending to be a general JPEG decoder.
//
// Contract of this bounded native entry:
//  - caller-owned spans, unaligned byte buffers, no allocation, no files, no
//    global pointers; input read-only in full, output row padding preserved;
//  - every rejection leaves output unchanged; checked span/stride/arithmetic/
//    aliasing/profile/bitstream bounds; decode into a temp buffer and
//    publish to output only on success; exactly 1024 bytes written on success;
//  - must bound-check consumed bits and safely zero-extend peeks -- never rely
//    on out-of-bounds tail bytes beyond the payload (four distinct readable-tail
//    fixtures produced identical pixels; the strict-payload-only original read
//    past end at 476; bitreader word-pair lookahead 659809 is statically verified);
//  - this API reports the PIXEL RESULT only, not the whole-original ABI: no CRT
//    side effects, destination-address dithering, 16-bit-mode behaviour or
//    material mapping claimed (profile-32 rand/5B2950 XOR EAX discards its
//    return; destination/random-palette work lives in the 16-bit branch).

#include <cstddef>
#include <cstdint>

namespace dk2 {
namespace native_texture {

enum class TextureDecodeStatus : std::uint32_t {
    Decoded = 0,
    InvalidSpan = 1,
    UnsupportedProfile = 2,
    OverlappingSpans = 3,
    NotImplemented = 4,
};

struct TextureDecodeResult {
    TextureDecodeStatus status;
    std::size_t bytes_written;
};

// Decode one fixed-profile 16x16 TQIA payload into a caller-owned output span.
TextureDecodeResult decodeTqia16Argb32(const std::uint8_t* payload, std::size_t payloadBytes,
                                       std::uint8_t* output, std::size_t outputBytes,
                                       std::size_t rowStrideBytes) noexcept;

}  // namespace native_texture
}  // namespace dk2

#endif  // DK2_TEXTURE_TQIA_TEXTURE_DECODER_H
