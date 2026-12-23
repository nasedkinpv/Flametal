#ifndef DK2_NATIVE_MESH_KMF_MATERIAL2048_H
#define DK2_NATIVE_MESH_KMF_MATERIAL2048_H

// Explicit, bounded owned logical-material profile.
//
// Implemented contract:
//   - Caller supplies a readable, live, non-wrapping span of at most 2048 bytes.
//   - Operates on the accepted static geometry profile only.
//   - Expects 1..16 MAT2 records; the selected ordinal comes from the accepted
//     native geometry. All records must complete preflight.
//   - Every CString is NUL-terminated within 128 bytes. The material label and
//     environment MAY be empty; 1..8 textureNames MUST be non-empty and
//     <= 127 bytes. Actual opaque name bytes/casing are preserved by
//     value — no suffix stripping, normalization, or deduplication.
//   - Two floatWords are the finite binary32 RAW bits (including negative
//     zero); no shader semantics are assigned here.
//   - rawFlags is the preserved u32; descriptorFlags maps through the
//     original reader with | 0x4000. The caller word is an explicit input,
//     NOT a recovered asset field.
//   - On failure: return an all-zero owned material. No partially filled
//     selected record may survive a malformed tail.
//   - This new strict material profile does NOT narrow the old geometry's
//     opaque MAT2 framing admission.
//
// No claims here about: physical registry, TCHC, cache keys, mip/frame 0,
// animation, native scene binding, GPU, the full original loader, ABI,
// lighting. No ownership of transformed geometry.

#include <array>
#include <cstddef>
#include <cstdint>

namespace dk2::native_mesh {

inline constexpr std::size_t kKmfMaterialNameCapacity = 128;
inline constexpr std::size_t kKmfMaterialTextureCapacity = 8;
inline constexpr std::size_t kKmfMaterialRecordLimit = 16;

enum class KmfMaterialProfileStatus : std::uint32_t {
    Decoded = 0,
    InvalidSpan = 1,
    GeometryRejected = 2,
    UnsupportedProfile = 3,
    InvalidMaterial = 4,
    NotImplemented = 5,
};

struct OwnedKmfMaterialProfile {
    std::array<char, kKmfMaterialNameCapacity> name{};
    std::size_t nameBytes = 0;

    std::array<std::array<char, kKmfMaterialNameCapacity>, kKmfMaterialTextureCapacity> textureNames{};
    std::array<std::size_t, kKmfMaterialTextureCapacity> textureNameBytes{};

    std::array<char, kKmfMaterialNameCapacity> environmentName{};
    std::size_t environmentNameBytes = 0;

    std::uint32_t textureCount = 0;
    std::uint32_t materialOrdinal = 0;
    std::uint32_t rawFlags = 0;
    std::uint32_t descriptorFlags = 0;
    std::array<std::uint32_t, 2> floatWords{};
    std::uint32_t opaqueCallerWord = 0;
};

struct KmfMaterialProfileResult {
    KmfMaterialProfileStatus status = KmfMaterialProfileStatus::NotImplemented;
    OwnedKmfMaterialProfile material{};
};

KmfMaterialProfileResult decodeKmfMaterial2048(
    const std::uint8_t* data,
    std::size_t size,
    std::uint32_t opaqueCallerWord) noexcept;

}  // namespace dk2::native_mesh

#endif  // DK2_NATIVE_MESH_KMF_MATERIAL2048_H
