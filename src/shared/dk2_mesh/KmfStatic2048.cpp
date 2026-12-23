#include "KmfStatic2048.h"
#include "KmfObject2048.h"
#include "StaticKmfResource.h"
#include "StaticKmfParser.h"

#include <cstddef>
#include <cstdint>
#include <limits>
#include <new>
#include <stdexcept>
#include <utility>

namespace dk2::native_mesh {
namespace {

template <class Mesh>
struct FixedSink {
    Mesh& out;

    KmfStatus root(const detail::MeshHead& head) {
        out.surfaceCount = head.surfaceCount;
        out.geometryCount = head.geometryCount;
        out.lodCount = head.lodCount;
        out.scaleWord = head.scaleWord;
        out.positionWords = head.positionWords;
        if(head.surfaceCount!=1 || !head.geometryCount || head.geometryCount>out.geometryWords.size() || head.lodCount!=out.triangleCounts.size()) return KmfStatus::Unsupported;
        return KmfStatus::Decoded;
    }
    KmfStatus controls(const std::uint32_t count) {
        return count != 0u ? KmfStatus::Unsupported
                           : KmfStatus::Decoded;
    }
    void control(const std::uint32_t, const std::array<std::uint32_t, 2>&) {}
    KmfStatus surface(const std::uint32_t,
                              const detail::SurfaceHead& sh) {
        out.triangleCounts = sh.triangleCounts;
        out.extendedVertexCount = sh.extendedVertexCount;
        out.surfaceFactorWord = sh.surfaceFactorWord;
        if (sh.extendedVertexCount == 0u ||
            sh.extendedVertexCount > out.extendedVertexWords.size())
            return KmfStatus::Unsupported;
        for (std::size_t lod = 0; lod < out.triangleCounts.size(); ++lod) {
            if (sh.triangleCounts[lod] > out.triangleIndices[lod].size()/3u)
                return KmfStatus::Unsupported;
        }
        return KmfStatus::Decoded;
    }
    void material(const std::uint32_t, const std::uint32_t ordinal) {
        out.materialOrdinal = ordinal;
    }
    void index(const std::uint32_t, const std::size_t lod,
               const std::size_t offset, const std::uint8_t value) {
        out.triangleIndices[lod][offset] = value;
    }
    void vertex(const std::uint32_t, const std::uint32_t index,
                const std::array<std::uint32_t, 5>& words) {
        out.extendedVertexWords[index] = words;
    }
    void geometry(const std::uint32_t index,
                  const std::array<std::uint32_t, 3>& words) {
        out.geometryWords[index] = words;
    }
};

template <class Result>
Result decodeFixed(const std::uint8_t* const data, const std::size_t n) noexcept {
    Result r{};
    FixedSink<decltype(r.mesh)> sink{r.mesh};
    const KmfStatus s = detail::parseStaticKmf(data, n, 2048u, sink);
    if (s != KmfStatus::Decoded) return Result{s,{}};
    r.status = s;
    return r;
}

struct CountSink {
    std::size_t cost = 32;
    bool overflow = false;

    void addMul(const std::size_t n, const std::size_t stride) {
        if (overflow) return;
        if (n > (std::numeric_limits<std::size_t>::max() - cost) / stride) {
            overflow = true;
            return;
        }
        cost += n * stride;
    }

    KmfStatus root(const detail::MeshHead& head) {
        if (head.geometryCount == 0u || head.surfaceCount == 0u ||
            head.lodCount != 16u)
            return KmfStatus::Unsupported;
        addMul(head.geometryCount, 12u);
        addMul(head.surfaceCount, 76u);
        return KmfStatus::Decoded;
    }
    KmfStatus controls(const std::uint32_t count) {
        addMul(count, 8u);
        return KmfStatus::Decoded;
    }
    void control(const std::uint32_t, const std::array<std::uint32_t, 2>&) {}
    KmfStatus surface(const std::uint32_t,
                              const detail::SurfaceHead& sh) {
        if (sh.extendedVertexCount == 0u) return KmfStatus::Unsupported;
        addMul(sh.extendedVertexCount, 20u);
        for (std::size_t lod = 0; lod < sh.triangleCounts.size(); ++lod)
            addMul(sh.triangleCounts[lod], 3u);
        return KmfStatus::Decoded;
    }
    void material(const std::uint32_t, const std::uint32_t) {}
    void index(const std::uint32_t, const std::size_t, const std::size_t,
               const std::uint8_t) {}
    void vertex(const std::uint32_t, const std::uint32_t,
                const std::array<std::uint32_t, 5>&) {}
    void geometry(const std::uint32_t, const std::array<std::uint32_t, 3>&) {}
};

struct FillSink {
    OwnedStaticKmfResource& out;

    KmfStatus root(const detail::MeshHead& head) {
        out.lodCount = head.lodCount;
        out.scaleWord = head.scaleWord;
        out.positionWords = head.positionWords;
        out.geometryWords.resize(head.geometryCount);
        out.surfaces.resize(head.surfaceCount);
        return KmfStatus::Decoded;
    }
    KmfStatus controls(const std::uint32_t count) {
        out.controlWordPairs.resize(count);
        return KmfStatus::Decoded;
    }
    void control(const std::uint32_t index,
                 const std::array<std::uint32_t, 2>& words) {
        out.controlWordPairs[index] = words;
    }
    KmfStatus surface(const std::uint32_t i,
                              const detail::SurfaceHead& sh) {
        StaticKmfSurface& s = out.surfaces[i];
        s.triangleCounts = sh.triangleCounts;
        s.surfaceFactorWord = sh.surfaceFactorWord;
        s.extendedVertexWords.resize(sh.extendedVertexCount);
        for (std::size_t lod = 0; lod < s.triangleIndices.size(); ++lod) {
            const std::size_t count = sh.triangleCounts[lod];
            if (count > s.triangleIndices[lod].max_size() / 3u)
                throw std::length_error("projected index vector extent");
            s.triangleIndices[lod].resize(count * 3u);
        }
        return KmfStatus::Decoded;
    }
    void material(const std::uint32_t surface, const std::uint32_t ordinal) {
        out.surfaces[surface].materialOrdinal = ordinal;
    }
    void index(const std::uint32_t surface, const std::size_t lod,
               const std::size_t offset, const std::uint8_t value) {
        out.surfaces[surface].triangleIndices[lod][offset] = value;
    }
    void vertex(const std::uint32_t surface, const std::uint32_t index,
                const std::array<std::uint32_t, 5>& words) {
        out.surfaces[surface].extendedVertexWords[index] = words;
    }
    void geometry(const std::uint32_t index,
                  const std::array<std::uint32_t, 3>& words) {
        out.geometryWords[index] = words;
    }
};

constexpr StaticKmfResourceStatus converted(const KmfStatus s) noexcept {
    switch (s) {
    case KmfStatus::Decoded: return StaticKmfResourceStatus::Decoded;
    case KmfStatus::InvalidSpan: return StaticKmfResourceStatus::InvalidSpan;
    case KmfStatus::InvalidFormat: return StaticKmfResourceStatus::InvalidFormat;
    case KmfStatus::Unsupported: return StaticKmfResourceStatus::Unsupported;
    case KmfStatus::NotImplemented: return StaticKmfResourceStatus::NotImplemented;
    }
    return StaticKmfResourceStatus::NotImplemented;
}

} // namespace

static_assert(static_cast<std::uint32_t>(StaticKmfResourceStatus::Decoded) == 0u,
              "decoded value");
static_assert(static_cast<std::uint32_t>(StaticKmfResourceStatus::InvalidSpan) == 1u,
              "span value");
static_assert(static_cast<std::uint32_t>(StaticKmfResourceStatus::InvalidFormat) == 2u,
              "format value");
static_assert(static_cast<std::uint32_t>(StaticKmfResourceStatus::Unsupported) == 3u,
              "unsupported value");
static_assert(static_cast<std::uint32_t>(StaticKmfResourceStatus::NotImplemented) == 6u,
              "notimplemented value");

KmfResult decodeStaticKmf2048(const std::uint8_t* const data,
                               const std::size_t n) noexcept {
    return decodeFixed<KmfResult>(data, n);
}

ObjectKmfResult decodeObjectKmf2048(const std::uint8_t* const data,
                                     const std::size_t n) noexcept {
    return decodeFixed<ObjectKmfResult>(data, n);
}

StaticKmfResourceResult decodeStaticKmfResource(
    const std::uint8_t* const data, const std::size_t n,
    const std::size_t max_projected_bytes, const bool allowUnlitNormals) noexcept {
    CountSink count;
    KmfStatus cs = detail::parseStaticKmf(data, n,
                                                   std::numeric_limits<std::size_t>::max(),
                                                   count, allowUnlitNormals);
    if (cs != KmfStatus::Decoded)
        return StaticKmfResourceResult{converted(cs), {}};
    if (count.overflow || count.cost > max_projected_bytes)
        return StaticKmfResourceResult{StaticKmfResourceStatus::BudgetExceeded, {}};

    StaticKmfResourceResult r{};
    try {
        FillSink sink{r.mesh};
        cs = detail::parseStaticKmf(data, n,
                                    std::numeric_limits<std::size_t>::max(), sink, allowUnlitNormals);
        if (cs != KmfStatus::Decoded)
            return StaticKmfResourceResult{converted(cs), {}};
        r.status = StaticKmfResourceStatus::Decoded;
        return r;
    } catch (const std::bad_alloc&) {
        return StaticKmfResourceResult{StaticKmfResourceStatus::AllocationFailed,{}};
    } catch (const std::length_error&) {
        return StaticKmfResourceResult{StaticKmfResourceStatus::AllocationFailed,{}};
    }
}

} // namespace dk2::native_mesh
