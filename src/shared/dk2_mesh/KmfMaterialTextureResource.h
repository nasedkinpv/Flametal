// Counted material/frame ownership over the existing named 16x16 cache profile.
#pragma once
#include "KmfMaterialResource.h"
#include "dk2_texture/TchcTexture16.h"
namespace dk2::native_mesh {
struct KmfMaterialTextureQuery { std::uint32_t queryVariantFlag{}, mipLevel{}; };
enum class KmfMaterialTextureResourceStatus : std::uint32_t {
 Acquired=0, InvalidSpan=1, InvalidIndex=2, NotFound=3, UnsupportedTexture=4,
 DecodeRejected=5, NotImplemented=6, BudgetExceeded=7, AllocationFailed=8,
 MaterialRejected=9, InvalidQuery=10
};
struct KmfMaterialTextureFrames { std::vector<dk2::native_texture::CacheTexture16Resource> frames; };
struct OwnedKmfMaterialTextureResource {
 OwnedKmfMaterialResource materials;
 std::vector<KmfMaterialTextureFrames> textures;
 std::size_t projectedTextureBytes{};
};
struct KmfMaterialTextureResourceResult {
 KmfMaterialTextureResourceStatus status=KmfMaterialTextureResourceStatus::NotImplemented;
 KmfMaterialResourceStatus materialStatus=KmfMaterialResourceStatus::NotImplemented;
 dk2::native_texture::CacheTexture16Status cacheStatus=dk2::native_texture::CacheTexture16Status::NotImplemented;
 OwnedKmfMaterialTextureResource resource;
};
// Whole counted material bank + ALL source frame names. One explicit query per
// MATL record, same query variant/mip applied to that record's frames. No cap on
// material/frame counts. Actual cache profile stays named16x16 BGRA stride64;
// other dimensions UnsupportedTexture, not fake scaling. No original LOD claim.
// queryVariantFlag0/1 -> no prefix / unique_; mip is u32 decimal suffix MM<mip>.
// Existing ASCII case/slash matching selects actual canonical index name; do
// not normalize the owned MAT2 names. Full index and duplicate-selected query
// validation before publication. No source/caller/query/index/data retained.
// queryCount==bank.materials.size(); all query buffers live immutable in call.
// Material logical budget as existing bank. Texture logical cost:
// 4+sum(4+sum(24+canonicalNameBytes+1024)) [rows,frames]; not aggregate RAM/CPU.
// Every failure returns BOTH whole resource owners empty/0; diagnostics remain.
KmfMaterialTextureResourceResult acquireKmfMaterialTextureResource(
 const std::uint8_t*,std::size_t,const std::uint8_t*,std::size_t,
 const std::uint8_t*,std::size_t,std::uint32_t,
 const KmfMaterialTextureQuery*,std::size_t,std::size_t,std::size_t) noexcept;
}

#include "dk2_texture/TqiaTextureResource.h"
namespace dk2::native_mesh {
struct KmfMaterialPixelFrame { std::uint32_t record_offset{},payload_bytes{}; std::size_t name_bytes{}; std::array<char,256> name{}; dk2::native_texture::OwnedTqiaTexture texture{}; };
struct KmfMaterialPixelFrames { std::vector<KmfMaterialPixelFrame> frames; };
struct OwnedKmfMaterialPixelResource { OwnedKmfMaterialResource materials; std::vector<KmfMaterialPixelFrames> textures; std::size_t projectedTextureBytes{}; };
struct KmfMaterialPixelResourceResult { KmfMaterialTextureResourceStatus status=KmfMaterialTextureResourceStatus::NotImplemented; KmfMaterialResourceStatus materialStatus=KmfMaterialResourceStatus::NotImplemented; dk2::native_texture::TqiaResourceStatus pixelStatus=dk2::native_texture::TqiaResourceStatus::NotImplemented; OwnedKmfMaterialPixelResource resource{}; };
// Additive whole-MATL bank; one explicit query per MATL applies to ALL its frames.
// Full canonical ASCII case/slash INDEX scan and selected-duplicate refusal.
// Original DATA record bounds + width/height matching payload, accepted generic decoder.
// Budget4+sum(4+sum(24+canonicalNameBytes+width*height*4)); separate old material budget.
// Every failure publishes empty materials/textures and BOTH projected costs zero.
// Old public structures/functions/ABIs unchanged. No IO/retained source/world/cache.
KmfMaterialPixelResourceResult acquireKmfMaterialPixelResource(
 const std::uint8_t*,std::size_t,const std::uint8_t*,std::size_t,
 const std::uint8_t*,std::size_t,std::uint32_t,
 const KmfMaterialTextureQuery*,std::size_t,std::size_t,std::size_t) noexcept
 ;
}
