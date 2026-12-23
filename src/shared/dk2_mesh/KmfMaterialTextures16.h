#ifndef DK2_NATIVE_MESH_KMF_MATERIAL_TEXTURES16_H
#define DK2_NATIVE_MESH_KMF_MATERIAL_TEXTURES16_H

// Explicit owned material -> ALL named frame textures profile.
//
// Implemented contract (actual healthy prebody RED preceded the body):
//   - Input spans are readable, live, non-wrapping: KMF <= 2048 bytes,
//     INDEX <= 8 MiB, DATA <= 128 MiB. queryVariantFlag (0/1) and mipLevel
//     (0..7) are explicit caller inputs; they are NOT an original animation
//     frame choice, an original LOD selection, or an original default.
//   - Reuses the accepted decodeKmfMaterial2048 (actual geometry
//     materialOrdinal) and selects ALL of the material's textureNames, in
//     order, non-empty 1..8. No frame-0 shortcut.
//   - Per-texture query key = (queryVariantFlag ? literal "unique_" : empty)
//     + actual opaque textureName + literal "MM" + single mip digit. The
//     original raw literal "%sMM%d" is statically evidenced at 590EC0; this
//     is not a claim about original renderer selection.
//   - Full TCHCv4 index preflight: exact count, end, records non-empty,
//     names 1..255 bytes followed by NUL. Lookup applies ASCII A-Z casefold and backslash/slash alias
//     (case aliases dynamically evidenced in accepted 807; slash alias
//     statically evidenced at 58DF40). A duplicate normalized selected key is
//     InvalidIndex.
//   - The ACTUAL stored canonical name is returned to the existing
//     acquireTchcTexture16, whose exact opaque API stays unchanged; it
//     validates the DATA selected record and decodes only its already
//     accepted 16x16 profile. No new decoder.
//   - ALL named frame resources are staged. Any failure, including a later
//     frame, returns ALL assets zero (including material and earlier pixels).
//     The owned material and caller options are staged into the result only
//     after ALL frames are acquired; unused texture slots stay zero.
//   - Unsupported texture profile / malformed selected record ->
//     TextureRejected. No PNG, VFS, fallback: this is an explicit cache-only
//     native profile.
//   - No heap, files, global/registry/world/renderer state, no transformed
//     geometry mirror. Existing material/geometry/texture decoder admission
//     is unchanged.
//
// NOT a general original full-KMF/file loader, original cache map, mutable
// loader, animation, GPU, or ABI equivalence claim. NotImplemented is reserved
// for the isolated missing-body verification control.

#include <array>
#include <cstddef>
#include <cstdint>

#include "KmfMaterial2048.h"
#include "dk2_texture/TchcTexture16.h"

namespace dk2::native_mesh {

enum class KmfMaterialTextures16Status : std::uint32_t {
    Acquired = 0,
    InvalidSpan = 1,
    MaterialRejected = 2,
    InvalidIndex = 3,
    NotFound = 4,
    TextureRejected = 5,
    UnsupportedProfile = 6,
    NotImplemented = 7,
};

struct OwnedKmfMaterialTextures16 {
    OwnedKmfMaterialProfile material{};
    std::uint32_t queryVariantFlag = 0;
    std::uint32_t mipLevel = 0;
    std::array<dk2::native_texture::CacheTexture16Resource,
               kKmfMaterialTextureCapacity> textures{};
};

struct KmfMaterialTextures16Result {
    KmfMaterialTextures16Status status = KmfMaterialTextures16Status::NotImplemented;
    OwnedKmfMaterialTextures16 assets{};
};

KmfMaterialTextures16Result acquireKmfMaterialTextures16(
    const std::uint8_t* kmf, std::size_t kmfBytes,
    const std::uint8_t* index, std::size_t indexBytes,
    const std::uint8_t* data, std::size_t dataBytes,
    std::uint32_t opaqueCallerWord,
    std::uint32_t queryVariantFlag, std::uint32_t mipLevel) noexcept;

}  // namespace dk2::native_mesh

#endif  // DK2_NATIVE_MESH_KMF_MATERIAL_TEXTURES16_H
