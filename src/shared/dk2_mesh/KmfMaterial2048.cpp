#include "KmfMaterial2048.h"
#include "KmfStatic2048.h"
#include <limits>

namespace dk2::native_mesh {
namespace {

constexpr std::uint32_t tag(const char* s) noexcept {
    return std::uint32_t(static_cast<unsigned char>(s[0])) |
        (std::uint32_t(static_cast<unsigned char>(s[1])) << 8) |
        (std::uint32_t(static_cast<unsigned char>(s[2])) << 16) |
        (std::uint32_t(static_cast<unsigned char>(s[3])) << 24);
}

struct Reader {
    const std::uint8_t* data;
    std::size_t at, end;
    bool good = true;
    std::size_t remaining() const noexcept { return good && at <= end ? end - at : 0; }
    bool done() const noexcept { return good && at == end; }
    std::uint8_t byte() noexcept {
        if (!remaining()) { good = false; return 0; }
        return data[at++];
    }
    std::uint32_t le32() noexcept {
        if (remaining() < 4) { good = false; return 0; }
        std::uint32_t v = 0;
        for (unsigned i = 0; i < 4; ++i) v |= std::uint32_t(byte()) << (8 * i);
        return v;
    }
    Reader chunk(const char* name) noexcept {
        const auto begin = at;
        const auto kind = le32(); const auto size = le32();
        if (!good || kind != tag(name) || size < 8 || size > end - begin) {
            good = false; return {data, end, end, false};
        }
        at = begin + size;
        return {data, begin + 8, begin + size, true};
    }
    bool string128(std::array<char, kKmfMaterialNameCapacity>& out, std::size_t& outLen) noexcept {
        for (std::size_t len = 0; len < kKmfMaterialNameCapacity; ++len) {
            const auto value = byte();
            if (!good) return false;
            if (value == 0) {
                outLen = len;
                return true;
            }
            out[len] = static_cast<char>(value);
        }
        good = false;
        return false;
    }
};

bool finite(std::uint32_t bits) noexcept { return (bits & 0x7f800000u) != 0x7f800000u; }

KmfMaterialProfileResult fail(KmfMaterialProfileStatus s) noexcept {
    KmfMaterialProfileResult r{};
    r.status = s;
    return r;
}

} // namespace

KmfMaterialProfileResult decodeKmfMaterial2048(
    const std::uint8_t* data, std::size_t size, std::uint32_t opaqueCallerWord) noexcept {
    const auto address = reinterpret_cast<std::uintptr_t>(data);
    if (!data || !size || size > 2048 || size > std::numeric_limits<std::uintptr_t>::max() - address)
        return fail(KmfMaterialProfileStatus::InvalidSpan);

    const auto geometry = decodeStaticKmf2048(data, size);
    if (geometry.status != KmfStatus::Decoded)
        return fail(KmfMaterialProfileStatus::GeometryRejected);
    const std::uint32_t selectedOrdinal = geometry.mesh.materialOrdinal;

    Reader root{data, 0, size};
    root.at = 12; // validated root preamble; MATL located by walking actual chunk sizes
    Reader matlChunk{data, size, size, false};
    bool foundMatl = false;
    while (root.remaining() != 0) {
        if (root.remaining() < 8) return fail(KmfMaterialProfileStatus::InvalidMaterial);
        const auto begin = root.at;
        const auto kind = root.le32(); const auto chunkSize = root.le32();
        if (!root.good || chunkSize < 8 || chunkSize > root.end - begin)
            return fail(KmfMaterialProfileStatus::InvalidMaterial);
        if (kind == tag("MATL")) {
            matlChunk = Reader{data, begin + 8, begin + chunkSize, true};
            foundMatl = true;
            break;
        }
        root.at = begin + chunkSize;
    }
    if (!foundMatl) return fail(KmfMaterialProfileStatus::InvalidMaterial);

    Reader matlRecords = matlChunk;
    const std::uint32_t materialCount = matlRecords.le32();
    if (!matlRecords.good) return fail(KmfMaterialProfileStatus::InvalidMaterial);
    if (materialCount == 0 || materialCount > kKmfMaterialRecordLimit)
        return fail(KmfMaterialProfileStatus::UnsupportedProfile);
    if (selectedOrdinal >= materialCount)
        return fail(KmfMaterialProfileStatus::InvalidMaterial);

    OwnedKmfMaterialProfile selected{};
    bool selectedFound = false;
    for (std::uint32_t i = 0; i < materialCount; ++i) {
        OwnedKmfMaterialProfile rec{};
        rec.materialOrdinal = i;
        rec.opaqueCallerWord = opaqueCallerWord;
        auto record = matlRecords.chunk("MAT2");
        if (!record.good) return fail(KmfMaterialProfileStatus::InvalidMaterial);

        if (!record.string128(rec.name, rec.nameBytes))
            return fail(KmfMaterialProfileStatus::InvalidMaterial);

        rec.textureCount = record.le32();
        if (!record.good) return fail(KmfMaterialProfileStatus::InvalidMaterial);
        if (rec.textureCount == 0 || rec.textureCount > kKmfMaterialTextureCapacity)
            return fail(KmfMaterialProfileStatus::UnsupportedProfile);
        for (std::uint32_t t = 0; t < rec.textureCount; ++t) {
            if (!record.string128(rec.textureNames[t], rec.textureNameBytes[t]))
                return fail(KmfMaterialProfileStatus::InvalidMaterial);
            if (rec.textureNameBytes[t] == 0)
                return fail(KmfMaterialProfileStatus::InvalidMaterial);
        }

        rec.rawFlags = record.le32();
        rec.floatWords[0] = record.le32();
        rec.floatWords[1] = record.le32();
        if (!record.string128(rec.environmentName, rec.environmentNameBytes))
            return fail(KmfMaterialProfileStatus::InvalidMaterial);
        if (!record.done()) return fail(KmfMaterialProfileStatus::InvalidMaterial);

        for (const auto w : rec.floatWords)
            if (!finite(w)) return fail(KmfMaterialProfileStatus::InvalidMaterial);

        rec.descriptorFlags = 0x4000u |
            (rec.rawFlags & 1u ? 1u : 0u) |
            (rec.rawFlags & 4u ? 0x30u : 0u) |
            (rec.rawFlags & 8u ? 2u : 0u) |
            (rec.rawFlags & 16u ? 4u : 0u) |
            (rec.rawFlags & 32u ? 8u : 0u) |
            (rec.rawFlags & 64u ? 0x200u : 0u);

        if (i == selectedOrdinal) {
            selected = rec;
            selectedFound = true;
        }
    }
    if (!matlRecords.done() || !selectedFound)
        return fail(KmfMaterialProfileStatus::InvalidMaterial);
    KmfMaterialProfileResult out{};
    out.status = KmfMaterialProfileStatus::Decoded;
    out.material = selected;
    return out;
}

} // namespace dk2::native_mesh

// General counted material-bank body fragment, appended after the legacy
// KmfMaterial2048.cpp namespace close. Parent removes the inert inline
// header definition; this provides the real definition via the canonical
// whole-file KMSH17 parser with an optional materialRecord observation hook.
#include "KmfMaterialResource.h"
#include "StaticKmfParser.h"
#include "AnimatedKmfFrame.h"
namespace dk2::native_mesh::detail {
AnimatedKmfFrameStatus validateAnimatedKmfSourceStructure(const std::uint8_t*,std::size_t) noexcept;
}
#include <limits>
#include <new>
#include <stdexcept>
#include <utility>

namespace dk2::native_mesh {
namespace {

// Uniquely named helpers; legacy Reader/tag/finite/fail names stay untouched.

// Bounded scan: consumes bytes through the NUL, reports the byte count
// before the NUL (excludes NUL). Never reads past r.end; unterminated -> false.
bool scanBoundedCString(detail::Reader& r, std::size_t& outLen) noexcept {
    const auto start = r.at;
    for (;;) {
        if (!r.remaining()) { r.good = false; return false; }
        if (r.byte() == 0) { outLen = r.at - start - 1; return true; }
    }
}

// Exact legacy descriptor mapping; raw scalar bits, no FP interpretation.
std::uint32_t kmfMapLegacyDescriptorFlags(const std::uint32_t rawFlags) noexcept {
    return 0x4000u |
        (rawFlags & 1u ? 1u : 0u) |
        (rawFlags & 4u ? 0x30u : 0u) |
        (rawFlags & 8u ? 2u : 0u) |
        (rawFlags & 16u ? 4u : 0u) |
        (rawFlags & 32u ? 8u : 0u) |
        (rawFlags & 64u ? 0x200u : 0u);
}

struct KmfCountedMaterialBankSink {
    KmfMaterialResourceResult staged{}; // private bank; projectedBytes starts at 4.
    std::uint32_t opaqueCallerWord{};
    std::size_t maxProjectedBytes{};
    KmfMaterialResourceStatus error{KmfMaterialResourceStatus::Decoded};

    // Geometry source-domain enforcement, same as the general geometry CountSink.
    KmfStatus root(const detail::MeshHead& h) noexcept {
        if (!h.surfaceCount || !h.geometryCount || h.lodCount != 16)
            return KmfStatus::Unsupported;
        return KmfStatus::Decoded;
    }
    KmfStatus controls(std::uint32_t) noexcept { return KmfStatus::Decoded; }
    void control(std::uint32_t, const std::array<std::uint32_t, 2>&) noexcept {}
    KmfStatus surface(std::uint32_t, const detail::SurfaceHead& s) noexcept {
        if (!s.extendedVertexCount) return KmfStatus::Unsupported;
        return KmfStatus::Decoded;
    }
    void material(std::uint32_t, std::uint32_t) noexcept {}
    void index(std::uint32_t, std::size_t, std::size_t, std::uint8_t) noexcept {}
    void vertex(std::uint32_t, std::uint32_t, const std::array<std::uint32_t, 5>&) noexcept {}
    void geometry(std::uint32_t, const std::array<std::uint32_t, 3>&) noexcept {}

    // Budget: charge delta against the running projected total BEFORE allocating.
    // Over budget or wrapped arithmetic -> BudgetExceeded.
    bool chargeProjectedBytes(const std::size_t delta) {
        auto& projected = staged.resource.projectedBytes;
        if (projected > maxProjectedBytes || delta > maxProjectedBytes - projected) {
            error = KmfMaterialResourceStatus::BudgetExceeded;
            return false;
        }
        projected += delta;
        return true;
    }

    // Hook: parse one framed MAT2 payload with the exact legacy grammar,
    // dynamically owned. Sink KmfStatus has no material/budget enumerators,
    // so the real status lands in sink.error and NotImplemented is the stop sentinel.
    KmfStatus materialRecord(const std::uint32_t ordinal, const detail::Reader& framed) {
        if (ordinal != staged.resource.materials.size()) {
            error = KmfMaterialResourceStatus::InvalidMaterial;
            return KmfStatus::NotImplemented;
        }
        detail::Reader r = framed; // bounded copy; caller bytes stay immutable.
        OwnedKmfMaterialRecord rec{};
        rec.materialOrdinal = ordinal;
        rec.opaqueCallerWord = opaqueCallerWord;
        std::size_t nameLen = 0;
        std::size_t envLen = 0;
        std::uint32_t textureCount = 0;

        // Fixed scalar schema (36: ordinal, caller word, rawFlags, descriptorFlags,
        // two float words, texture count, name/env length words) plus the name bytes,
        // charged before the name is allocated.
        if (!scanBoundedCString(r, nameLen)) {
            error = KmfMaterialResourceStatus::InvalidMaterial;
            return KmfStatus::NotImplemented;
        }
        if (nameLen > std::numeric_limits<std::size_t>::max() - 36u) {
            error = KmfMaterialResourceStatus::BudgetExceeded;
            return KmfStatus::NotImplemented;
        }
        if (!chargeProjectedBytes(36u + nameLen)) return KmfStatus::NotImplemented;
        rec.name.assign(reinterpret_cast<const char*>(r.data + r.at - nameLen - 1), nameLen);

        textureCount = r.word();
        if (!r.good) {
            error = KmfMaterialResourceStatus::InvalidMaterial;
            return KmfStatus::NotImplemented;
        }
        if (textureCount == 0) {
            error = KmfMaterialResourceStatus::Unsupported;
            return KmfStatus::NotImplemented;
        }
        // Each texture CString needs at least one payload byte; bound the count
        // before reserving so a giant declared count cannot force a giant table.
        if (textureCount > r.remaining()) {
            error = KmfMaterialResourceStatus::Unsupported;
            return KmfStatus::NotImplemented;
        }
        if (staged.resource.projectedBytes > maxProjectedBytes ||
            static_cast<std::size_t>(textureCount) >
             (maxProjectedBytes-staged.resource.projectedBytes)/4u) {
            error=KmfMaterialResourceStatus::BudgetExceeded; return KmfStatus::NotImplemented;
        }
        if (!chargeProjectedBytes(static_cast<std::size_t>(textureCount)*4u))
            return KmfStatus::NotImplemented;
        rec.textureNames.reserve(textureCount);
        for (std::uint32_t t = 0; t < textureCount; ++t) {
            std::size_t texLen = 0;
            if (!scanBoundedCString(r, texLen)) {
                error = KmfMaterialResourceStatus::InvalidMaterial;
                return KmfStatus::NotImplemented;
            }
            if (texLen > std::numeric_limits<std::size_t>::max() - 4u) {
                error = KmfMaterialResourceStatus::BudgetExceeded;
                return KmfStatus::NotImplemented;
            }
            if (!chargeProjectedBytes(texLen)) return KmfStatus::NotImplemented;
            if (texLen == 0) {
                error = KmfMaterialResourceStatus::InvalidMaterial;
                return KmfStatus::NotImplemented;
            }
            rec.textureNames.emplace_back(
                reinterpret_cast<const char*>(r.data + r.at - texLen - 1), texLen);
        }

        rec.rawFlags = r.word();
        rec.floatWords[0] = r.word();
        rec.floatWords[1] = r.word();
        if (!r.good) {
            error = KmfMaterialResourceStatus::InvalidMaterial;
            return KmfStatus::NotImplemented;
        }

        if (!scanBoundedCString(r, envLen)) {
            error = KmfMaterialResourceStatus::InvalidMaterial;
            return KmfStatus::NotImplemented;
        }
        if (!chargeProjectedBytes(envLen)) return KmfStatus::NotImplemented;
        rec.environmentName.assign(
            reinterpret_cast<const char*>(r.data + r.at - envLen - 1), envLen);

        // EXACT MAT2 tail: the framed payload must be fully consumed.
        if (!r.done()) {
            error = KmfMaterialResourceStatus::InvalidMaterial;
            return KmfStatus::NotImplemented;
        }
        for (const auto w : rec.floatWords)
            if (!detail::finite(w)) {
                error = KmfMaterialResourceStatus::InvalidMaterial;
                return KmfStatus::NotImplemented;
            }

        rec.descriptorFlags = kmfMapLegacyDescriptorFlags(rec.rawFlags);
        staged.resource.materials.push_back(std::move(rec));
        return KmfStatus::Decoded;
    }
};

} // namespace

KmfMaterialResourceResult decodeKmfMaterialResource(
    const std::uint8_t* data,
    const std::size_t size,
    const std::uint32_t opaqueCallerWord,
    const std::size_t maxProjectedBytes, const bool allowUnlitNormals) noexcept {
    KmfMaterialResourceResult result{};
    const auto address = reinterpret_cast<std::uintptr_t>(data);
    if (!data || !size || size > std::numeric_limits<std::uintptr_t>::max() - address) {
        result.status = KmfMaterialResourceStatus::InvalidSpan;
        return result;
    }
    if (maxProjectedBytes < 4) {
        result.status = KmfMaterialResourceStatus::BudgetExceeded;
        return result;
    }
    // KMSH preamble 12 + HEAD chunk header 8 => type word at offset 20.
    // Safe probe: Reader clamps to span; malformed magic/header-one/framing are
    // fully validated by the accepted parseAnim path below.
    detail::Reader kindProbe{data, 20, size};
    const bool animated = size >= 24 && kindProbe.word() == 2;
    try {
        KmfCountedMaterialBankSink sink{};
        sink.opaqueCallerWord = opaqueCallerWord;
        sink.maxProjectedBytes = maxProjectedBytes;
        sink.staged.resource.projectedBytes = 4; // public formula base.
        KmfStatus parsed = KmfStatus::Decoded;
        if (!animated) {
            // Full canonical KMSH17 static-source domain (incl. legacy kind 1):
            // root preamble/SPHD headers/CTRL/geometry/tails, unchanged.
            parsed = detail::parseStaticKmf(
                data, size, std::numeric_limits<std::size_t>::max(), sink, allowUnlitNormals);
        } else {
            // Structural ANIM admission BEFORE any material allocation: full
            // nested framing/counts/MATL/normal/ITAB bounds via parseAnim.
            // NOT an all-frame evaluation; frame eval keeps its own contract.
            const auto structural = detail::validateAnimatedKmfSourceStructure(data, size);
            if (structural != AnimatedKmfFrameStatus::Decoded) {
                // Numerically compatible canonical status; default empty bank.
                result.status = static_cast<KmfMaterialResourceStatus>(
                    static_cast<std::uint32_t>(structural));
                return result;
            }
            // Re-walk the accepted MAT2 records (source ordinal order) through
            // the same sink: exact grammar/budget-before-alloc/ownership/flags.
            detail::Reader root{data, 12, size};
            auto head = root.chunk("HEAD");
            const auto kind = head.word();
            const auto one = head.word();
            if (!head.good || !head.done() || kind != 2 || one != 1) {
                result.status = KmfMaterialResourceStatus::InvalidFormat;
                return result;
            }
            auto matl = root.chunk("MATL");
            const std::uint32_t materialCount = matl.word();
            if (!matl.good || !materialCount || materialCount > matl.remaining() / 8) {
                result.status = KmfMaterialResourceStatus::InvalidFormat;
                return result;
            }
            for (std::uint32_t i = 0; i < materialCount; ++i) {
                const auto record = matl.chunk("MAT2");
                if (!record.good) {
                    parsed = KmfStatus::InvalidFormat;
                    break;
                }
                const auto materialStatus = sink.materialRecord(i, record);
                if (materialStatus != KmfStatus::Decoded) {
                    // Stop sentinel; the true status lives in sink.error,
                    // which takes priority below. Source bytes stay immutable.
                    parsed = materialStatus;
                    break;
                }
            }
            if (parsed == KmfStatus::Decoded && (!matl.good || !matl.done()))
                parsed = KmfStatus::InvalidFormat;
        }
        if (sink.error != KmfMaterialResourceStatus::Decoded) {
            // Real material/budget failure: report it; staged bank stays private.
            result.status = sink.error;
            return result;
        }
        if (parsed == KmfStatus::Decoded) {
            // Success moves the fully staged local bank; no lvalue copy after guard.
            sink.staged.status = KmfMaterialResourceStatus::Decoded;
            return std::move(sink.staged);
        }
        // Canonical statuses share the declared numeric values; map directly.
        result.status = static_cast<KmfMaterialResourceStatus>(
            static_cast<std::uint32_t>(parsed));
        return result;
    } catch (const std::bad_alloc&) {
        result.status = KmfMaterialResourceStatus::AllocationFailed;
        result.resource = OwnedKmfMaterialResource{}; // empty bank, projectedBytes 0.
        return result;
    } catch (const std::length_error&) {
        result.status = KmfMaterialResourceStatus::AllocationFailed;
        result.resource = OwnedKmfMaterialResource{};
        return result;
    }
}

} // namespace dk2::native_mesh
