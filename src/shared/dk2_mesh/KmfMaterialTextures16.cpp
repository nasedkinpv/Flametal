#include "KmfMaterialTextures16.h"

// Native body for the owned material -> ALL named frame textures profile.
// Reuses the accepted decodeKmfMaterial2048 (actual geometry materialOrdinal,
// ALL material records preflighted) and the accepted acquireTchcTexture16
// per frame. Cache-only: no PNG/VFS fallback, no silent mip demotion, no
// heap, no files, no global state. Input spans are borrowed only during the
// call; every failure path returns a fresh all-zero result plus its status.
#include <cstring>
#include <limits>

namespace dk2::native_mesh {
namespace {

constexpr std::size_t kMaxKmfSpanBytes = 2048u;
constexpr std::size_t kMaxIndexSpanBytes = 8u * 1024u * 1024u;
constexpr std::size_t kMaxDataSpanBytes = 128u * 1024u * 1024u;

constexpr std::size_t kIndexHeaderBytes = 16u;
constexpr std::size_t kIndexMinRecordBytes = 5u;
constexpr std::size_t kIndexMaxNameBytes = 255u;
constexpr std::uint32_t kIndexVersion4 = 4u;

using QueryKeyBuffers =
    std::array<std::array<char, 256>, kKmfMaterialTextureCapacity>;
using QueryKeyLengths = std::array<std::size_t, kKmfMaterialTextureCapacity>;
using CanonicalNameBuffers =
    std::array<std::array<char, 256>, kKmfMaterialTextureCapacity>;
using CanonicalNameLengths = std::array<std::size_t, kKmfMaterialTextureCapacity>;

std::uint32_t loadLe32(const std::uint8_t* const p) noexcept {
    return static_cast<std::uint32_t>(p[0]) | (static_cast<std::uint32_t>(p[1]) << 8) |
           (static_cast<std::uint32_t>(p[2]) << 16) | (static_cast<std::uint32_t>(p[3]) << 24);
}

bool spanRepresentable(const void* const p, const std::size_t n) noexcept {
    const std::uintptr_t a = reinterpret_cast<std::uintptr_t>(p);
    return a <= std::numeric_limits<std::uintptr_t>::max() - n;
}

// ASCII-only canonicalization: A-Z -> a-z, backslash -> slash, all other
// bytes opaque and unchanged. Length-preserving; no locale, no unicode.
char canonicalByte(const char c) noexcept {
    if (c >= 'A' && c <= 'Z') return static_cast<char>(c - 'A' + 'a');
    if (c == '\\') return '/';
    return c;
}

bool canonicalEqual(const char* const a, const std::size_t aLen,
                    const std::uint8_t* const b, const std::size_t bLen) noexcept {
    if (aLen != bLen) return false;
    for (std::size_t i = 0; i < aLen; ++i) {
        if (canonicalByte(a[i]) != canonicalByte(static_cast<char>(b[i]))) return false;
    }
    return true;
}

KmfMaterialTextures16Result failWith(const KmfMaterialTextures16Status status) noexcept {
    KmfMaterialTextures16Result result{};  // fresh, fully zero assets
    result.status = status;
    return result;
}

}  // namespace

KmfMaterialTextures16Result acquireKmfMaterialTextures16(
    const std::uint8_t* const kmf, const std::size_t kmfBytes,
    const std::uint8_t* const index, const std::size_t indexBytes,
    const std::uint8_t* const data, const std::size_t dataBytes,
    const std::uint32_t opaqueCallerWord,
    const std::uint32_t queryVariantFlag, const std::uint32_t mipLevel) noexcept {
    using St = KmfMaterialTextures16Status;

    // 1. Span admissibility before any load: non-null, non-empty, non-wrapping,
    //    bounded. Arithmetic representability, not an OS readability proof.
    if (kmf == nullptr || index == nullptr || data == nullptr) {
        return failWith(St::InvalidSpan);
    }
    if (kmfBytes == 0u || indexBytes == 0u || dataBytes == 0u) {
        return failWith(St::InvalidSpan);
    }
    if (kmfBytes > kMaxKmfSpanBytes || indexBytes > kMaxIndexSpanBytes ||
        dataBytes > kMaxDataSpanBytes) {
        return failWith(St::InvalidSpan);
    }
    if (!spanRepresentable(kmf, kmfBytes) || !spanRepresentable(index, indexBytes) ||
        !spanRepresentable(data, dataBytes)) {
        return failWith(St::InvalidSpan);
    }
    // Explicit preview inputs; no hidden default/frame/mip selection.
    if (queryVariantFlag > 1u || mipLevel > 7u) {
        return failWith(St::UnsupportedProfile);
    }

    // 2. Accepted material decode: geometry ordinal and ALL material records
    //    validated by the accepted helper; its owned material is preserved.
    const KmfMaterialProfileResult decoded =
        decodeKmfMaterial2048(kmf, kmfBytes, opaqueCallerWord);
    if (decoded.status != KmfMaterialProfileStatus::Decoded) {
        return failWith(St::MaterialRejected);
    }
    const OwnedKmfMaterialProfile& material = decoded.material;
    if (material.textureCount == 0u ||
        material.textureCount > kKmfMaterialTextureCapacity) {
        return failWith(St::UnsupportedProfile);
    }

    // 3. Query keys for ALL textureCount textures (1..8), fixed local buffers,
    //    no std::string/heap/snprintf:
    //    (flag ? "unique_" : empty) + exact textureName bytes + "MM" + digit.
    //    Names keep original order, duplicates and casing. Descriptor flags are
    //    not shader flags and not the query variant word.
    QueryKeyBuffers queryKeys{};
    QueryKeyLengths queryKeyLengths{};
    for (std::uint32_t t = 0u; t < material.textureCount; ++t) {
        const std::size_t ti = static_cast<std::size_t>(t);
        std::size_t len = 0u;
        if (queryVariantFlag == 1u) {
            static constexpr char kUniquePrefix[7] = {'u', 'n', 'i', 'q', 'u', 'e', '_'};
            for (const char c : kUniquePrefix) queryKeys[ti][len++] = c;
        }
        const std::size_t nameLen = material.textureNameBytes[ti];
        for (std::size_t k = 0u; k < nameLen; ++k) {
            queryKeys[ti][len++] = material.textureNames[ti][k];
        }
        queryKeys[ti][len++] = 'M';
        queryKeys[ti][len++] = 'M';
        queryKeys[ti][len++] = static_cast<char>('0' + static_cast<int>(mipLevel));
        queryKeyLengths[ti] = len;
        if (len > 255u) return failWith(St::UnsupportedProfile);
    }

    // 4. FULL TCHCv4 INDEX preflight before any resource publication.
    if (indexBytes < kIndexHeaderBytes) return failWith(St::InvalidIndex);
    if (index[0] != 0x54u || index[1] != 0x43u || index[2] != 0x48u ||
        index[3] != 0x43u) {  // "TCHC"
        return failWith(St::InvalidIndex);
    }
    if (loadLe32(index + 4) != indexBytes) return failWith(St::InvalidIndex);
    if (loadLe32(index + 8) != kIndexVersion4) return failWith(St::InvalidIndex);
    const std::size_t count = loadLe32(index + 12);
    if (count > (indexBytes - kIndexHeaderBytes) / kIndexMinRecordBytes) {
        return failWith(St::InvalidIndex);
    }

    // count 0 is a valid empty index; every query then falls to NotFound.
    // Parsed per-record: nonempty NUL-terminated NAME (1..255 bytes; the
    // terminator may follow 255 bytes), then its 4-byte DATA offset. No
    // unchecked LE loads, no size underflow; the loaded offset stays opaque
    // when unselected — the selected resource callee validates that record.
    std::array<bool, kKmfMaterialTextureCapacity> found{};
    CanonicalNameBuffers canonicalNames{};    // zero-initialised, NUL tail
    CanonicalNameLengths canonicalLengths{};  // zero-initialised
    std::size_t pos = kIndexHeaderBytes;
    for (std::size_t i = 0u; i < count; ++i) {
        if (pos >= indexBytes) return failWith(St::InvalidIndex);
        const std::size_t nameStart = pos;
        while (pos < indexBytes && index[pos] != 0u) ++pos;
        if (pos >= indexBytes) return failWith(St::InvalidIndex);  // unterminated NAME
        const std::size_t nameLen = pos - nameStart;
        if (nameLen == 0u || nameLen > kIndexMaxNameBytes) return failWith(St::InvalidIndex);
        ++pos;  // consume the NUL terminator
        if (pos > indexBytes - 4u) return failWith(St::InvalidIndex);  // offset field fits
        const std::uint32_t recordOffset = loadLe32(index + pos);
        pos += 4u;
        (void)recordOffset;  // opaque for unselected records

        // Match this stored NAME against ALL queries: canonical ASCII
        // A-Z -> a-z and backslash -> slash, every other byte opaque; equal
        // length required before comparison. Each selected normalized key may
        // occur ONLY ONCE (exact-name, case-alias and slash-alias duplicates
        // are InvalidIndex). Repeated queries hitting this same record are
        // allowed and select each slot independently.
        for (std::size_t q = 0u; q < material.textureCount; ++q) {
            if (!canonicalEqual(queryKeys[q].data(), queryKeyLengths[q],
                                index + nameStart, nameLen)) {
                continue;
            }
            if (found[q]) return failWith(St::InvalidIndex);  // duplicate selected key
            found[q] = true;
            canonicalLengths[q] = nameLen;
            // Copy the ACTUAL stored record name bytes by value (original
            // casing), not a normalized surrogate or the query casing.
            std::memcpy(canonicalNames[q].data(), index + nameStart, nameLen);
        }
    }
    if (pos != indexBytes) return failWith(St::InvalidIndex);  // exact INDEX end, no tail

    // Finish ALL records before checking found/publication.
    for (std::size_t q = 0u; q < material.textureCount; ++q) {
        if (!found[q]) return failWith(St::NotFound);
    }

    // 5. Acquire EVERY selected material frame through the UNCHANGED exact
    //    opaque API. Any non-Acquired (including a later frame after earlier
    //    good pixels) is TextureRejected with COMPLETE zero assets. Only the
    //    accepted 16x16 profile decodes; genuine Mip 0/1/2 may reject and
    //    there is no silent demotion to Mip 3.
    std::array<dk2::native_texture::CacheTexture16Resource,
               kKmfMaterialTextureCapacity> staged{};
    for (std::uint32_t t = 0u; t < material.textureCount; ++t) {
        const std::size_t ti = static_cast<std::size_t>(t);
        const dk2::native_texture::CacheTexture16Result acquired =
            dk2::native_texture::acquireTchcTexture16(
                index, indexBytes, data, dataBytes,
                canonicalNames[ti].data(), canonicalLengths[ti]);
        if (acquired.status != dk2::native_texture::CacheTexture16Status::Acquired) {
            return failWith(St::TextureRejected);
        }
        staged[ti] = acquired.resource;  // owned full-slot copy into fixed array
    }

    // 6. Only after ALL frames acquired: commit the owned material, the
    //    caller options and the actual owned textures. Unused texture slots
    //    stay fully zero; no source pointers survive in the result.
    KmfMaterialTextures16Result result{};
    result.status = St::Acquired;
    result.assets.material = material;
    result.assets.queryVariantFlag = queryVariantFlag;
    result.assets.mipLevel = mipLevel;
    result.assets.textures = staged;
    return result;
}

}  // namespace dk2::native_mesh

// Mechanically specialized from the accepted legacy fullINDEX selection loop.
// Actual caller span ONLY; no synthesized INDEX, no alternate DATA offsets.
namespace dk2::native_mesh { namespace {
dk2::native_texture::CacheTexture16Status countedSelectCanonicalName(
 const std::uint8_t* index,std::size_t indexBytes,const char* query,std::size_t queryBytes,
 std::array<char,256>& canonical,std::size_t& canonicalBytes,
 std::uint32_t* selectedOffset=nullptr) noexcept {
 using Cs=dk2::native_texture::CacheTexture16Status;
 canonical={};canonicalBytes=0;
 if(selectedOffset)*selectedOffset=0;std::uint32_t candidateOffset=0;
 if(indexBytes<kIndexHeaderBytes)return Cs::InvalidIndex;
 if(index[0]!=0x54u||index[1]!=0x43u||index[2]!=0x48u||index[3]!=0x43u||
    loadLe32(index+4)!=indexBytes||loadLe32(index+8)!=kIndexVersion4)return Cs::InvalidIndex;
 const std::size_t count=loadLe32(index+12);
 if(count>(indexBytes-kIndexHeaderBytes)/kIndexMinRecordBytes)return Cs::InvalidIndex;
 bool found=false;std::size_t pos=kIndexHeaderBytes;
 for(std::size_t i=0;i<count;++i){
  if(pos>=indexBytes)return Cs::InvalidIndex;
  const auto start=pos;while(pos<indexBytes&&index[pos]!=0)++pos;
  if(pos>=indexBytes)return Cs::InvalidIndex;
  const auto bytes=pos-start;
  if(bytes==0||bytes>kIndexMaxNameBytes)return Cs::InvalidIndex;
  ++pos;if(pos>indexBytes-4)return Cs::InvalidIndex;
  const auto offset=loadLe32(index+pos);pos+=4;(void)offset;
  if(!canonicalEqual(query,queryBytes,index+start,bytes))continue;
  if(found)return Cs::InvalidIndex;found=true;canonicalBytes=bytes;candidateOffset=offset;
  std::memcpy(canonical.data(),index+start,bytes);
 }
 if(pos!=indexBytes)return Cs::InvalidIndex;
 if(found&&selectedOffset)*selectedOffset=candidateOffset;
 return found?Cs::Acquired:Cs::NotFound;
}
} }

// Guarded counted material/frame texture ownership orchestration
// for cycle 1567. Consumes accepted decodeKmfMaterialResource (whole bank),
// validates queries, precomputes overflow-safe texture logical budget, stages
// full frame tables via countedSelectCanonicalName (provided INDEX helper)
// and unchanged acquireTchcTexture16 on the ORIGINAL caller INDEX/DATA spans
// with the ACTUAL canonical index name. No new parsers, no whitelists, no
// synthetic records; fresh-empty resource with retained diagnostics on every
// failure path.
#include "KmfMaterialTextureResource.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <charconv>
#include <cstring>
#include <limits>
#include <new>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace dk2::native_mesh {
namespace {

constexpr std::size_t kCountedTextureOuterBytes = 4u;
constexpr std::size_t kCountedTextureRowBytes = 4u;
constexpr std::size_t kCountedTextureFrameFixedBytes = 24u + 1024u;

inline bool countedCheckedMul(std::size_t a, std::size_t b, std::size_t& out) noexcept {
    if (a != 0u && b > (std::numeric_limits<std::size_t>::max)() / a) return false;
    out = a * b;
    return true;
}

inline bool countedCheckedAdd(std::size_t a, std::size_t b, std::size_t& out) noexcept {
    if (b > (std::numeric_limits<std::size_t>::max)() - a) return false;
    out = a + b;
    return true;
}

inline bool countedCheckedSub(std::size_t a, std::size_t b, std::size_t& out) noexcept {
    if (b > a) return false;
    out = a - b;
    return true;
}

inline KmfMaterialTextureResourceStatus countedMapCache(
    dk2::native_texture::CacheTexture16Status c) noexcept {
    using S = KmfMaterialTextureResourceStatus;
    switch (c) {
        case dk2::native_texture::CacheTexture16Status::Acquired: return S::Acquired;
        case dk2::native_texture::CacheTexture16Status::InvalidSpan: return S::InvalidSpan;
        case dk2::native_texture::CacheTexture16Status::InvalidIndex: return S::InvalidIndex;
        case dk2::native_texture::CacheTexture16Status::NotFound: return S::NotFound;
        case dk2::native_texture::CacheTexture16Status::UnsupportedTexture: return S::UnsupportedTexture;
        case dk2::native_texture::CacheTexture16Status::DecodeRejected: return S::DecodeRejected;
        case dk2::native_texture::CacheTexture16Status::NotImplemented: return S::NotImplemented;
    }
    return S::NotImplemented;
}

inline KmfMaterialTextureResourceStatus countedMapMaterial(
    KmfMaterialResourceStatus m) noexcept {
    using S = KmfMaterialTextureResourceStatus;
    switch (m) {
        case KmfMaterialResourceStatus::BudgetExceeded: return S::BudgetExceeded;
        case KmfMaterialResourceStatus::AllocationFailed: return S::AllocationFailed;
        default: return S::MaterialRejected;
    }
}

// Fresh empty result with explicit diagnostics (no captured lvalue copy).
inline KmfMaterialTextureResourceResult countedFail(
    KmfMaterialTextureResourceStatus status,
    KmfMaterialResourceStatus materialStatus,
    dk2::native_texture::CacheTexture16Status cacheStatus) noexcept {
    KmfMaterialTextureResourceResult r{};
    r.status = status;
    r.materialStatus = materialStatus;
    r.cacheStatus = cacheStatus;
    return r;
}

}  // namespace

KmfMaterialTextureResourceResult acquireKmfMaterialTextureResource(
    const std::uint8_t* kmf, std::size_t kmfSize,
    const std::uint8_t* index, std::size_t indexBytes,
    const std::uint8_t* data, std::size_t dataBytes,
    std::uint32_t opaqueCallerWord,
    const KmfMaterialTextureQuery* queries, std::size_t queryCount,
    std::size_t maxMaterials, std::size_t maxTextures) noexcept {
    using Rs = KmfMaterialTextureResourceStatus;
    using Ms = KmfMaterialResourceStatus;
    using Cs = dk2::native_texture::CacheTexture16Status;

    Ms materialDiag = Ms::NotImplemented;
    try {
        // 1) Span discipline: non-null, non-empty, non-wrapping. Null with
        // count 0 is an allowed pointer value; queryCount>0 with null is a
        // bad span. sizeof-multiply overflow checked BEFORE any multiply.
        if (index == nullptr || indexBytes == 0u || !spanRepresentable(index, indexBytes))
            return countedFail(Rs::InvalidSpan, materialDiag, Cs::NotImplemented);
        if (data == nullptr || dataBytes == 0u || !spanRepresentable(data, dataBytes))
            return countedFail(Rs::InvalidSpan, materialDiag, Cs::NotImplemented);
        if (kmf == nullptr || kmfSize == 0u || !spanRepresentable(kmf, kmfSize))
            return countedFail(Rs::InvalidSpan, materialDiag, Cs::NotImplemented);
        if (queries == nullptr && queryCount > 0u)
            return countedFail(Rs::InvalidSpan, materialDiag, Cs::NotImplemented);
        std::size_t queryBytes=0;
        if (!countedCheckedMul(queryCount,sizeof(KmfMaterialTextureQuery),queryBytes) ||
            !spanRepresentable(queries, queryBytes))
            return countedFail(Rs::InvalidSpan, materialDiag, Cs::NotImplemented);

        // 2) Accepted decoder: whole bank, exact MATL order, opaque word.
        KmfMaterialResourceResult decoded =
            decodeKmfMaterialResource(kmf, kmfSize, opaqueCallerWord, maxMaterials);
        materialDiag = decoded.status;
        if (decoded.status != Ms::Decoded)
            return countedFail(countedMapMaterial(decoded.status), decoded.status,
                               Cs::NotImplemented);
        auto& bank = decoded.resource;

        // Query contract: exactly one query per MATL record, variant 0/1,
        // mip full u32 range. Deref only after validated span above.
        if (queryCount != bank.materials.size())
            return countedFail(Rs::InvalidQuery, Ms::Decoded, Cs::NotImplemented);
        for (std::size_t i = 0; i < queryCount; ++i) {
            if (queries[i].queryVariantFlag > 1u)
                return countedFail(Rs::InvalidQuery, Ms::Decoded, Cs::NotImplemented);
        }

        // 3) Texture logical budget precheck, size_t, checked mul/add,
        // minimum canonical key length per (row, frame); NOT peak RAM/CPU.
        std::size_t fixedCost=kCountedTextureOuterBytes;
        for(const auto& material:bank.materials) {
            std::size_t framesCost=0,rowCost=0;
            if(!countedCheckedMul(material.textureNames.size(),kCountedTextureFrameFixedBytes,framesCost)||
               !countedCheckedAdd(kCountedTextureRowBytes,framesCost,rowCost)||
               !countedCheckedAdd(fixedCost,rowCost,fixedCost))
                return countedFail(Rs::BudgetExceeded,Ms::Decoded,Cs::NotImplemented);
        }
        if(fixedCost>maxTextures)
            return countedFail(Rs::BudgetExceeded,Ms::Decoded,Cs::NotImplemented);

        // 4-6) Stage full frame tables (all materials, all frames, source
        // order). No pilot caps, no source identity whitelists.
        OwnedKmfMaterialTextureResource owned{};
        owned.projectedTextureBytes = fixedCost;
        owned.textures.resize(bank.materials.size());
        for (std::size_t i = 0; i < bank.materials.size(); ++i)
            owned.textures[i].frames.resize(bank.materials[i].textureNames.size());

        char keyBuf[256];
        std::array<char, 256> canonicalArr{};
        std::size_t canonicalBytes = 0u;

        for (std::size_t i = 0; i < bank.materials.size(); ++i) {
            const KmfMaterialTextureQuery& q = queries[i];
            const std::size_t prefixLen = q.queryVariantFlag ? 7u : 0u;
            for (std::size_t j = 0; j < bank.materials[i].textureNames.size(); ++j) {
                const std::string& texName = bank.materials[i].textureNames[j];
                char mipText[10];
                const auto mrc = std::to_chars(mipText, mipText + 10, q.mipLevel);
                if (mrc.ec != std::errc())
                    return countedFail(Rs::UnsupportedTexture, Ms::Decoded, Cs::NotImplemented);
                const std::size_t mipLen = static_cast<std::size_t>(mrc.ptr - mipText);
                const std::size_t fixedTail = prefixLen + 2u + mipLen;
                // Subtraction guard against 255 BEFORE copying/appending any bytes.
                std::size_t nameRoom = 0u;
                if (!countedCheckedSub(255u, fixedTail, nameRoom) || texName.size() > nameRoom)
                    return countedFail(Rs::UnsupportedTexture, Ms::Decoded, Cs::NotImplemented);
                const std::size_t keyLen = prefixLen + texName.size() + 2u + mipLen;
                std::size_t p = 0u;
                if (prefixLen != 0u) { std::memcpy(keyBuf, "unique_", prefixLen); p = prefixLen; }
                std::memcpy(keyBuf + p, texName.data(), texName.size()); p += texName.size();
                keyBuf[p++] = 'M';
                keyBuf[p++] = 'M';
                std::memcpy(keyBuf + p, mipText, mipLen); p += mipLen;
                keyBuf[keyLen] = '\0';

                // Full INDEX scan per frame on the ORIGINAL caller index span.
                const Cs sel = countedSelectCanonicalName(
                    index, indexBytes, keyBuf, keyLen, canonicalArr, canonicalBytes);
                if (sel != Cs::Acquired)
                    return countedFail(countedMapCache(sel), Ms::Decoded, sel);

                // Fixed frame cost was precharged; actual canonical bytes now.
                if(!countedCheckedAdd(owned.projectedTextureBytes,canonicalBytes,
                                      owned.projectedTextureBytes)||
                   owned.projectedTextureBytes>maxTextures)
                    return countedFail(Rs::BudgetExceeded,Ms::Decoded,Cs::NotImplemented);

                // Original index/data spans + ACTUAL canonical name; validates
                // selected DATA and real 16x16 pixels, no resize/mip demotion.
                const auto acq = dk2::native_texture::acquireTchcTexture16(
                    index, indexBytes, data, dataBytes,
                    canonicalArr.data(), canonicalBytes);
                if (acq.status != Cs::Acquired)
                    return KmfMaterialTextureResourceResult{
                        countedMapCache(acq.status), Ms::Decoded, acq.status, {}};
                owned.textures[i].frames[j] = std::move(acq.resource);
            }
        }

        // 7) Single move-once publication: bank, staged frames, exact
        // projected cost; implicit move return, no captured lvalue copy.
        owned.materials = std::move(bank);
        return KmfMaterialTextureResourceResult{
            Rs::Acquired, Ms::Decoded, Cs::Acquired, std::move(owned)};
    } catch (const std::bad_alloc&) {
        return countedFail(Rs::AllocationFailed, materialDiag, Cs::NotImplemented);
    } catch (const std::length_error&) {
        return countedFail(Rs::AllocationFailed, materialDiag, Cs::NotImplemented);
    }
}

}  // namespace dk2::native_mesh

namespace dk2::native_mesh {
namespace {
inline KmfMaterialPixelResourceResult failPixel(
    KmfMaterialTextureResourceStatus s,
    KmfMaterialResourceStatus ms,
    dk2::native_texture::TqiaResourceStatus ps) noexcept {
  return {s, ms, ps, {}};
}
} // anon
KmfMaterialPixelResourceResult acquireKmfMaterialPixelResource(
    const std::uint8_t* kmf, std::size_t kmfBytes,
    const std::uint8_t* index, std::size_t indexBytes,
    const std::uint8_t* data, std::size_t dataBytes,
    std::uint32_t word,
    const KmfMaterialTextureQuery* queries, std::size_t queryCount,
    std::size_t maxMaterials, std::size_t maxTextures) noexcept {
  using TS = KmfMaterialTextureResourceStatus;
  using MS = KmfMaterialResourceStatus;
  using PS = dk2::native_texture::TqiaResourceStatus;
  using C16 = dk2::native_texture::CacheTexture16Status;
  if (!index || !indexBytes || !spanRepresentable(index, indexBytes))
    return failPixel(TS::InvalidSpan, MS::NotImplemented, PS::NotImplemented);
  if (!data || !dataBytes || !spanRepresentable(data, dataBytes))
    return failPixel(TS::InvalidSpan, MS::NotImplemented, PS::NotImplemented);
  if (!kmf || !kmfBytes || !spanRepresentable(kmf, kmfBytes))
    return failPixel(TS::InvalidSpan, MS::NotImplemented, PS::NotImplemented);
  if (queryCount > 0 && !queries)
    return failPixel(TS::InvalidSpan, MS::NotImplemented, PS::NotImplemented);
  std::size_t qb{};
  if (!countedCheckedMul(queryCount, sizeof(KmfMaterialTextureQuery), qb) ||
      !spanRepresentable(queries, qb))
    return failPixel(TS::InvalidSpan, MS::NotImplemented, PS::NotImplemented);
  auto matRes = decodeKmfMaterialResource(kmf, kmfBytes, word, maxMaterials);
  MS mDiag = matRes.status;
  if (mDiag != MS::Decoded)
    return failPixel(countedMapMaterial(mDiag), mDiag, PS::NotImplemented);
  auto& bank = matRes.resource;
  if (queryCount != bank.materials.size())
    return failPixel(TS::InvalidQuery, mDiag, PS::NotImplemented);
  for (std::size_t i = 0; i < queryCount; ++i)
    if (queries[i].queryVariantFlag > 1u)
      return failPixel(TS::InvalidQuery, mDiag, PS::NotImplemented);
  struct FK { std::array<char,256> canon{}; std::size_t nLen{}; std::uint32_t off{}; C16 selection{C16::NotImplemented}; };
  std::vector<FK> keys;
  std::vector<std::size_t> fc;
  std::size_t tc{4};
  try {
    if (tc > maxTextures) return failPixel(TS::BudgetExceeded, mDiag, PS::NotImplemented);
    keys.reserve(bank.materials.size());
    fc.reserve(bank.materials.size());
    for (std::size_t m = 0; m < bank.materials.size(); ++m) {
      auto& mat = bank.materials[m];
      std::size_t nf = mat.textureNames.size();
      fc.push_back(nf);
      for (std::size_t f = 0; f < nf; ++f) {
        auto& sn = mat.textureNames[f];
        char mb[10]{};
        auto [ep, ec] = std::to_chars(mb, mb + 10, queries[m].mipLevel);
        if (ec != std::errc{})
          return failPixel(TS::UnsupportedTexture, mDiag, PS::NotImplemented);
        std::size_t ml = static_cast<std::size_t>(ep - mb);
        std::size_t tail = (queries[m].queryVariantFlag == 1u ? 7u : 0u) + 2u + ml;
        std::size_t room = 255 - tail;
        if (sn.size() > room)
          return failPixel(TS::UnsupportedTexture, mDiag, PS::NotImplemented);
        char key[256]{};
        std::size_t p = 0;
        if (queries[m].queryVariantFlag == 1u) { std::memcpy(key, "unique_", 7); p = 7; }
        std::memcpy(key + p, sn.data(), sn.size()); p += sn.size();
        std::memcpy(key + p, "MM", 2); p += 2;
        std::memcpy(key + p, mb, ml); p += ml;
        std::array<char,256> cn{};
        std::size_t cl = 0;
        std::uint32_t so = 0;
        FK fk;
        fk.selection = countedSelectCanonicalName(index, indexBytes, key, p, cn, cl, &so);
        fk.canon = cn; fk.nLen = cl; fk.off = so;
        keys.push_back(std::move(fk));
      }
    }
    std::size_t ki = 0;
    for (std::size_t m = 0; m < fc.size(); ++m) {
      if (!countedCheckedAdd(tc, 4, tc))
        return failPixel(TS::BudgetExceeded, mDiag, PS::NotImplemented);
      for (std::size_t f = 0; f < fc[m]; ++f, ++ki) {
        auto& fk = keys[ki];
        if (fk.selection != C16::Acquired) return failPixel(countedMapCache(fk.selection), mDiag, PS::NotImplemented);
        std::size_t off = fk.off;
        if (off > dataBytes) return failPixel(TS::InvalidIndex, mDiag, PS::NotImplemented);
        std::size_t rem = dataBytes - off;
        if (rem < 12) return failPixel(TS::InvalidIndex, mDiag, PS::NotImplemented);
        std::size_t pb = loadLe32(data + off + 8);
        if (pb > rem - 12) return failPixel(TS::InvalidIndex, mDiag, PS::NotImplemented);
        if (pb < 8) return failPixel(TS::UnsupportedTexture, mDiag, PS::NotImplemented);
        std::uint32_t w = loadLe32(data + off), h = loadLe32(data + off + 4);
        const std::uint8_t* pp = data + off + 12;
        std::uint16_t pw = static_cast<std::uint16_t>(pp[0]) | (static_cast<std::uint16_t>(pp[1]) << 8);
        std::uint16_t ph = static_cast<std::uint16_t>(pp[2]) | (static_cast<std::uint16_t>(pp[3]) << 8);
        std::uint16_t fl = static_cast<std::uint16_t>(pp[4]) | (static_cast<std::uint16_t>(pp[5]) << 8);
        if (pw != w || ph != h) return failPixel(TS::UnsupportedTexture, mDiag, PS::NotImplemented);
        if (!w || !h || (w & 7u) || (h & 7u))
          return failPixel(TS::UnsupportedTexture, mDiag, PS::NotImplemented);
        if ((fl & 0x11u) != 0x11u) return failPixel(TS::UnsupportedTexture, mDiag, PS::NotImplemented);
        std::size_t st{}, pxb{};
        if (!countedCheckedMul(static_cast<std::size_t>(w), 4u, st) ||
            !countedCheckedMul(st, static_cast<std::size_t>(h), pxb))
          return failPixel(TS::BudgetExceeded, mDiag, PS::NotImplemented);
        std::size_t chg = 24;
        if (!countedCheckedAdd(chg, fk.nLen, chg) ||
            !countedCheckedAdd(chg, pxb, chg))
          return failPixel(TS::BudgetExceeded, mDiag, PS::NotImplemented);
        if (!countedCheckedAdd(tc, chg, tc))
          return failPixel(TS::BudgetExceeded, mDiag, PS::NotImplemented);
      }
    }
    if (tc > maxTextures) return failPixel(TS::BudgetExceeded, mDiag, PS::NotImplemented);
    OwnedKmfMaterialPixelResource owned;
    owned.textures.resize(bank.materials.size());
    ki = 0;
    for (std::size_t m = 0; m < fc.size(); ++m) {
      auto& fr = owned.textures[m].frames;
      fr.reserve(fc[m]);
      for (std::size_t f = 0; f < fc[m]; ++f, ++ki) {
        auto& fk = keys[ki];
        std::size_t pb = loadLe32(data + fk.off + 8);
        std::uint32_t w = loadLe32(data + fk.off), h = loadLe32(data + fk.off + 4);
        const std::uint8_t* pp = data + fk.off + 12;
        std::size_t st{}, pxb{};
        countedCheckedMul(static_cast<std::size_t>(w), 4u, st);
        countedCheckedMul(st, static_cast<std::size_t>(h), pxb);
        auto pxR = dk2::native_texture::decodeTqiaArgb32(pp, pb, pxb);
        PS pd = pxR.status;
        TS mt = TS::NotImplemented;
        if (pd == PS::Decoded) mt = TS::Acquired;
        else if (pd == PS::InvalidSpan) mt = TS::DecodeRejected;
        else if (pd == PS::UnsupportedProfile) mt = TS::UnsupportedTexture;
        else if (pd == PS::BudgetExceeded) mt = TS::BudgetExceeded;
        else if (pd == PS::AllocationFailure) mt = TS::AllocationFailed;
        if (mt != TS::Acquired) return failPixel(mt, mDiag, pd);
        KmfMaterialPixelFrame pf{};
        pf.record_offset = fk.off;
        pf.payload_bytes = static_cast<std::uint32_t>(pb);
        pf.name_bytes = fk.nLen;
        pf.name = std::move(fk.canon);
        pf.texture = std::move(pxR.resource);
        fr.push_back(std::move(pf));
      }
    }
    owned.materials = std::move(bank);
    owned.projectedTextureBytes = tc;
    return {TS::Acquired, MS::Decoded, PS::Decoded, std::move(owned)};
  } catch (const std::bad_alloc&) {
    return failPixel(TS::AllocationFailed, mDiag, PS::NotImplemented);
  } catch (const std::length_error&) {
    return failPixel(TS::AllocationFailed, mDiag, PS::NotImplemented);
  }
}
} // namespace dk2::native_mesh
// END ENTRY
