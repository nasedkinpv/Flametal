// One validated DWFB selector and basic 10FB grammar serve legacy bounded
// adapters and counted acquisition under an explicit decoded-byte budget.
#include "WadMember2048.h"
#include "StoredWadMember32768.h"
#include "WadResource.h"
#include <cstring>
#include <limits>
#include <cstddef>
#include <cstdint>
#include <stdexcept>
#include <type_traits>
#include <vector>
#include <new>
#include <utility>

namespace dk2::native_archive {
namespace {

std::uint32_t LE32(const std::uint8_t* p) noexcept {
    return static_cast<std::uint32_t>(p[0]) | (static_cast<std::uint32_t>(p[1]) << 8) |
           (static_cast<std::uint32_t>(p[2]) << 16) | (static_cast<std::uint32_t>(p[3]) << 24);
}

bool sameIgnoringCase(const std::uint8_t* a, const char* b, std::size_t n) noexcept {  // ASCII letters only
    const auto lower = [](unsigned c) { return c >= 'A' && c <= 'Z' ? c + 32u : c; };
    for (std::size_t i = 0; i < n; ++i)
        if (lower(a[i]) != lower(static_cast<unsigned char>(b[i]))) return false;
    return true;
}

bool wrap(const std::uint8_t* p, std::size_t len) noexcept {
    const std::uintptr_t a = reinterpret_cast<std::uintptr_t>(p);
    return a <= (std::numeric_limits<std::uintptr_t>::max)() - len;
}

struct Row {
    std::uint32_t name_offset, name_len, data_offset, stored_size, type, decoded_size;
};

// ---- shared enum conversion: legacy WadMemberStatus values 0..6 correspond
// to WadResourceStatus values 0..6. BudgetExceeded(7)/AllocationFailed(8) are
// new-API-only and never produced for legacy results.
template <typename Result>
struct StatusFor;
template <>
struct StatusFor<WadMemberResult> {
    using type = WadMemberStatus;
};
template <>
struct StatusFor<StoredWadMemberResult32768> { using type = WadMemberStatus; };
template <>
struct StatusFor<WadResourceResult> {
    using type = WadResourceStatus;
};
template <typename Result>
constexpr typename StatusFor<Result>::type ConvertStatus(WadMemberStatus s) noexcept {
    if constexpr (!std::is_same_v<Result, WadResourceResult>) {
        return s;
    } else {
        return static_cast<WadResourceStatus>(static_cast<std::uint32_t>(s));
    }
}

template <typename Result>
constexpr typename StatusFor<Result>::type ConvertStatus(WadResourceStatus s) noexcept {
    if constexpr (std::is_same_v<Result,WadResourceResult>) return s;
    else return WadMemberStatus::Unsupported; // allocation/budget paths unreachable for arrays
}
static_assert(static_cast<unsigned>(WadMemberStatus::Acquired)==static_cast<unsigned>(WadResourceStatus::Acquired));
static_assert(static_cast<unsigned>(WadMemberStatus::InvalidSpan)==static_cast<unsigned>(WadResourceStatus::InvalidSpan));
static_assert(static_cast<unsigned>(WadMemberStatus::InvalidArchive)==static_cast<unsigned>(WadResourceStatus::InvalidArchive));
static_assert(static_cast<unsigned>(WadMemberStatus::NotFound)==static_cast<unsigned>(WadResourceStatus::NotFound));
static_assert(static_cast<unsigned>(WadMemberStatus::Unsupported)==static_cast<unsigned>(WadResourceStatus::Unsupported));
static_assert(static_cast<unsigned>(WadMemberStatus::DecodeRejected)==static_cast<unsigned>(WadResourceStatus::DecodeRejected));
static_assert(static_cast<unsigned>(WadMemberStatus::NotImplemented)==static_cast<unsigned>(WadResourceStatus::NotImplemented));
template <typename Result> auto& memberOf(Result& r) noexcept { return r.member; }
OwnedWadResource& memberOf(WadResourceResult& r) noexcept { return r.resource; }

// ---- member-shape adapters: legacy fixed arrays vs new counted vector.
template <typename Member>
void SetByteCount(Member& m, std::size_t n) noexcept { m.byte_count = n; }
inline void SetByteCount(OwnedWadResource&, std::size_t) noexcept {}

template <typename Member>
void SetEncoding(Member&, std::uint32_t) noexcept {}
inline void SetEncoding(OwnedWadResource& m, std::uint32_t e) noexcept { m.encoding = e; }

// Fixed-capacity refusal for legacy array members; vector members are uncapped.
template <typename Member>
bool WithinMemberCapacity(const Member& bytes, std::uint32_t n) noexcept {
    if constexpr (std::is_same_v<std::decay_t<decltype(bytes)>, std::vector<std::uint8_t>>) {
        static_cast<void>(bytes); static_cast<void>(n);
        return true;  // no pilot 2048/32768 cap for the counted resource
    } else {
        return n <= bytes.size();
    }
}

// Payload allocation for the counted vector; legacy members need nothing.
template <typename Member>
bool AllocatePayload(Member&, std::size_t) noexcept { return true; }
bool AllocatePayload(std::vector<std::uint8_t>& bytes, std::size_t n) noexcept {
    if (n > bytes.max_size()) return false;
    try {
        bytes.resize(n);
    } catch (const std::bad_alloc&) {
        return false;
    } catch (const std::length_error&) {
        return false;
    }
    return true;
}

// Budget only applies to the counted resource (legacy passes SIZE_MAX).
template <typename Result>
bool BudgetExceeds(std::size_t payload, std::size_t max_decoded_bytes) noexcept {
    if constexpr (std::is_same_v<Result, WadResourceResult>) {
        return payload > max_decoded_bytes;
    } else {
        static_cast<void>(payload); static_cast<void>(max_decoded_bytes);
        return false;
    }
}

// Shared whole-archive validator + selection. stored_profile selects the
// raw/stored (type0) acceptance rules; the compressed (type4) rules are verbatim.
template <typename Result>
Result acquireProfile(const std::uint8_t* archive, std::size_t archive_bytes,
                      const char* exact_name, std::size_t name_bytes,
                      bool stored_profile, std::size_t max_decoded_bytes) noexcept {
    Result result{};
    auto& member = memberOf(result);
    if (archive == nullptr || exact_name == nullptr) return {ConvertStatus<Result>(WadMemberStatus::InvalidSpan), {}};
    if (name_bytes < 1 || name_bytes > 255) return {ConvertStatus<Result>(WadMemberStatus::InvalidSpan), {}};
    if (!wrap(archive, archive_bytes) || !wrap(reinterpret_cast<const std::uint8_t*>(exact_name), name_bytes))
        return {ConvertStatus<Result>(WadMemberStatus::InvalidSpan), {}};
    for (std::size_t i = 0; i < name_bytes; ++i)
        if (exact_name[i] == '\0') return {ConvertStatus<Result>(WadMemberStatus::InvalidSpan), {}};
    if (archive_bytes < 88) return {ConvertStatus<Result>(WadMemberStatus::InvalidArchive), {}};

    const std::uint8_t* hdr = archive;
    if (std::memcmp(hdr, "DWFB", 4) != 0) return {ConvertStatus<Result>(WadMemberStatus::InvalidArchive), {}};
    if (LE32(hdr + 4) != 2u) return {ConvertStatus<Result>(WadMemberStatus::InvalidArchive), {}};
    const std::uint32_t count = LE32(hdr + 72);
    const std::uint32_t names_start = LE32(hdr + 76);
    const std::uint32_t names_bytes = LE32(hdr + 80);

    const std::size_t kRow = 40;
    if (static_cast<std::size_t>(count) > (archive_bytes - 88) / kRow) return {ConvertStatus<Result>(WadMemberStatus::InvalidArchive), {}};
    const std::size_t index_end = 88 + kRow * count;
    if (names_start < index_end || names_start > archive_bytes) return {ConvertStatus<Result>(WadMemberStatus::InvalidArchive), {}};
    if (static_cast<std::size_t>(names_bytes) != archive_bytes - names_start) return {ConvertStatus<Result>(WadMemberStatus::InvalidArchive), {}};

    bool found = false;
    std::uint32_t selected_ordinal = 0;
    Row sel{};
    std::uint32_t folded = 0, folded_ordinal = 0;  // members whose name matches but for case
    Row folded_row{};
    for (std::uint32_t i = 0; i < count; ++i) {
        const std::uint8_t* r = archive + 88 + kRow * i;
        Row row;
        row.name_offset = LE32(r + 4);
        row.name_len = LE32(r + 8);
        row.data_offset = LE32(r + 12);
        row.stored_size = LE32(r + 16);
        row.type = LE32(r + 20);
        row.decoded_size = LE32(r + 24);

        if (row.name_len < 2 || row.name_len > 256) return {ConvertStatus<Result>(WadMemberStatus::InvalidArchive), {}};
        if (row.name_offset < names_start || row.name_offset > archive_bytes) return {ConvertStatus<Result>(WadMemberStatus::InvalidArchive), {}};
        if (row.name_len > archive_bytes - row.name_offset) return {ConvertStatus<Result>(WadMemberStatus::InvalidArchive), {}};
        const std::uint8_t* nraw = archive + row.name_offset;
        if (nraw[row.name_len - 1] != '\0') return {ConvertStatus<Result>(WadMemberStatus::InvalidArchive), {}};
        for (std::uint32_t k = 0; k + 1 < row.name_len; ++k)
            if (nraw[k] == '\0') return {ConvertStatus<Result>(WadMemberStatus::InvalidArchive), {}};

        if (row.data_offset < index_end || row.data_offset > names_start) return {ConvertStatus<Result>(WadMemberStatus::InvalidArchive), {}};
        if (row.stored_size > names_start - row.data_offset) return {ConvertStatus<Result>(WadMemberStatus::InvalidArchive), {}};

        const std::size_t cmp_len = row.name_len - 1;
        bool match = (cmp_len == name_bytes) && (std::memcmp(nraw, exact_name, cmp_len) == 0);
        if (match) {
            if (found) return {ConvertStatus<Result>(WadMemberStatus::InvalidArchive), {}};
            found = true;
            selected_ordinal = i;
            sel = row;
        } else if (cmp_len == name_bytes && sameIgnoringCase(nraw, exact_name, cmp_len) && folded++ == 0) {
            folded_ordinal = i;
            folded_row = row;
        }
    }
    // The game names members without regard to case (Rooms.kwd's "heroportal" is Meshes.WAD's HeroPortal0.kmf):
    // the exact name first, else the one member that differs from it only in case.
    if (!found && folded == 1) {
        found = true;
        selected_ordinal = folded_ordinal;
        sel = folded_row;
    }

    if (!found) return {ConvertStatus<Result>(WadMemberStatus::NotFound), {}};

    // Common publication of exact selected name/metadata for all profiles.
    member.name_bytes = sel.name_len - 1;
    for (std::size_t k = 0; k < member.name_bytes; ++k) member.name[k] = static_cast<char>(archive[sel.name_offset + k]);
    member.name[member.name_bytes] = '\0';
    member.entry_ordinal = selected_ordinal;
    member.stored_offset = sel.data_offset;
    member.stored_bytes = sel.stored_size;

    auto doRaw = [&]() -> Result {
        if (sel.type != 0u || sel.decoded_size != 0u)
            return {ConvertStatus<Result>(WadMemberStatus::Unsupported), {}};
        if (sel.stored_size < 1u)
            return {ConvertStatus<Result>(WadMemberStatus::Unsupported), {}};
        if (!WithinMemberCapacity(member.bytes, sel.stored_size))
            return {ConvertStatus<Result>(WadMemberStatus::Unsupported), {}};
        const std::size_t payload = sel.stored_size;
        if (BudgetExceeds<Result>(payload, max_decoded_bytes))
            return {ConvertStatus<Result>(WadResourceStatus::BudgetExceeded), {}};
        if (!AllocatePayload(member.bytes, payload))
            return {ConvertStatus<Result>(WadResourceStatus::AllocationFailed), {}};
        std::memcpy(member.bytes.data(), archive + sel.data_offset, sel.stored_size);
        SetByteCount(member, sel.stored_size);
        SetEncoding(member, 0u);
        member.declared_bytes = 0u;
        result.status = ConvertStatus<Result>(WadMemberStatus::Acquired);
        return std::move(result);
    };

    auto doCompressed = [&]() -> Result {
        if (sel.type != 4u || sel.decoded_size == 0u)
            return {ConvertStatus<Result>(WadMemberStatus::Unsupported), {}};
        if constexpr (!std::is_same_v<Result, WadResourceResult>) {
            if (sel.decoded_size > 2048u) return {ConvertStatus<Result>(WadMemberStatus::Unsupported), {}};
        }
        if (sel.stored_size < 5) return {ConvertStatus<Result>(WadMemberStatus::DecodeRejected), {}};

        const std::uint8_t* blob = archive + sel.data_offset;
        if (blob[0] == 0x11 && blob[1] == 0xFB) return {ConvertStatus<Result>(WadMemberStatus::Unsupported), {}};
        if (blob[0] != 0x10 || blob[1] != 0xFB) return {ConvertStatus<Result>(WadMemberStatus::DecodeRejected), {}};
        const std::uint32_t be24 = (static_cast<std::uint32_t>(blob[2]) << 16) | (static_cast<std::uint32_t>(blob[3]) << 8) | blob[4];
        if (be24 != sel.decoded_size) return {ConvertStatus<Result>(WadMemberStatus::DecodeRejected), {}};

        const std::size_t decoded = sel.decoded_size;
        if (BudgetExceeds<Result>(decoded, max_decoded_bytes))
            return {ConvertStatus<Result>(WadResourceStatus::BudgetExceeded), {}};
        if (!AllocatePayload(member.bytes, decoded))
            return {ConvertStatus<Result>(WadResourceStatus::AllocationFailed), {}};

        std::size_t src = 5;
        std::size_t produced = 0;
        bool seen_terminal = false;
        const std::size_t stored = sel.stored_size;
        auto take = [&](std::size_t n) -> bool {
            if (src > stored) return false;
            if (n > stored - src) return false;
            src += n;
            return true;
        };
        while (!seen_terminal) {
            if (src >= stored) break;
            const std::uint8_t t = blob[src++];
            std::size_t lit = 0, dist = 0, blen = 0;
            if (t < 0x80) {
                if (!take(1)) break;
                lit = t & 3u;
                dist = ((static_cast<std::size_t>(t) & 0x60u) << 3) + blob[src - 1] + 1u;
                blen = ((static_cast<std::size_t>(t) >> 2) & 7u) + 3u;
            } else if (t < 0xC0) {
                if (!take(2)) break;
                const std::uint8_t b1 = blob[src - 2], b2 = blob[src - 1];
                lit = b1 >> 6u;
                dist = ((static_cast<std::size_t>(b1) & 0x3Fu) << 8) + b2 + 1u;
                blen = (static_cast<std::size_t>(t) & 0x3Fu) + 4u;
            } else if (t < 0xE0) {
                if (!take(3)) break;
                const std::uint8_t b1 = blob[src - 3], b2 = blob[src - 2], b3 = blob[src - 1];
                lit = t & 3u;
                dist = ((static_cast<std::size_t>(t) & 0x10u) << 12) + (static_cast<std::size_t>(b1) << 8) + b2 + 1u;
                blen = ((static_cast<std::size_t>(t) & 0x0Cu) << 6) + b3 + 5u;
            } else if (t < 0xFC) {
                lit = ((static_cast<std::size_t>(t) & 0x1Fu) << 2) + 4u;
            } else {
                lit = t & 3u;
                seen_terminal = true;
            }
            if (lit > stored - src || lit > decoded - produced)
                return {ConvertStatus<Result>(WadMemberStatus::DecodeRejected), {}};
            for (std::size_t k = 0; k < lit; ++k) member.bytes[produced++] = blob[src++];
            if (blen != 0) {
                if (dist == 0 || dist > produced) break;
                if (blen > decoded - produced) break;
                for (std::size_t k = 0; k < blen; ++k) {
                    member.bytes[produced] = member.bytes[produced - dist];
                    ++produced;
                }
            }
            if (seen_terminal) break;
        }

        if (!(seen_terminal && src == stored && produced == decoded))
            return {ConvertStatus<Result>(WadMemberStatus::DecodeRejected), {}};

        SetByteCount(member, produced);
        SetEncoding(member, 4u);
        member.declared_bytes = sel.decoded_size;
        result.status = ConvertStatus<Result>(WadMemberStatus::Acquired);
        return std::move(result);
    };

    if (stored_profile) return doRaw();
    if (sel.type == 4u) return doCompressed();
    if constexpr (std::is_same_v<Result, WadResourceResult>) {
        if (sel.type == 0u && sel.decoded_size == 0u) return doRaw();
    }
    return {ConvertStatus<Result>(WadMemberStatus::Unsupported), {}};
}

}  // namespace

WadMemberResult acquireWadMember2048(const std::uint8_t* archive, std::size_t archive_bytes,
                                     const char* exact_name, std::size_t name_bytes) noexcept {
    return acquireProfile<WadMemberResult>(archive, archive_bytes, exact_name, name_bytes, false,
                                           (std::numeric_limits<std::size_t>::max)());
}

WadMemberResult acquireStoredWadMember2048(const std::uint8_t* archive, std::size_t archive_bytes,
                                           const char* exact_name, std::size_t name_bytes) noexcept {
    return acquireProfile<WadMemberResult>(archive, archive_bytes, exact_name, name_bytes, true,
                                           (std::numeric_limits<std::size_t>::max)());
}

StoredWadMemberResult32768 acquireStoredWadMember32768(
    const std::uint8_t* archive, std::size_t archive_bytes,
    const char* exact_name, std::size_t name_bytes) noexcept {
    return acquireProfile<StoredWadMemberResult32768>(archive, archive_bytes, exact_name, name_bytes, true,
                                                      (std::numeric_limits<std::size_t>::max)());
}

WadResourceResult acquireWadResource(const std::uint8_t* archive, std::size_t archive_bytes,
                                     const char* exact_name, std::size_t name_bytes,
                                     std::size_t max_decoded_bytes) noexcept {
    return acquireProfile<WadResourceResult>(archive, archive_bytes, exact_name, name_bytes, false,
                                             max_decoded_bytes);
}

}  // namespace dk2::native_archive
