#ifndef DK2_NATIVE_ARCHIVE_WAD_MEMBER_2048_H
#define DK2_NATIVE_ARCHIVE_WAD_MEMBER_2048_H
// Bounded declared contract, not a general original loader.
// Goal: genuine Terrain.kwd art names lead to compressed .kmf resources in
// Meshes.WAD. Acquisition precedes real mesh material/geometry use by the
// EXISTING scene/renderer; no arbitrary texture for material7, no new
// renderer, no original runtime dependency.
// Contract: non-null nonwrapping spans; query 1..255 non-NUL opaque
// case-sensitive bytes. DWFBv2 header88 with count@72/namesOffset@76/
// namesBytes@80 and 40B rows from 88. Full table/name/data extents validated
// before publication; names bounded by the names region, one terminal NUL,
// no embedded NUL, full names region ends at archive EOF. Selected duplicate
// is rejected; offset 0 is not a found sentinel. Unrelated valid entries may
// exceed output capacity. Selected type4, basic 10FB (no optional extended
// header); decoded headerBE24 matches the row declared size and is <=2048;
// bounds-safe literal/backref reconstruction with exact input/output
// completion. No buffers published on failure. Returns the exact selected
// name plus all bytes by value: no files/heap/globals/PE/fixtures/borrowed
// pointers/FP. Unsupported formats and capacity overruns are reported
// explicitly as bounded failures. All fields/arrays are zero on any failure.
// No asset names, hashes, offsets or golden output in production code.
#include <array>
#include <cstddef>
#include <cstdint>

namespace dk2::native_archive {
enum class WadMemberStatus : std::uint32_t { Acquired=0, InvalidSpan=1, InvalidArchive=2, NotFound=3, Unsupported=4, DecodeRejected=5, NotImplemented=6 };
struct WadMember2048 { std::array<char,256> name{}; std::size_t name_bytes{}; std::array<std::uint8_t,2048> bytes{}; std::size_t byte_count{}; std::uint32_t entry_ordinal{}, stored_offset{}, stored_bytes{}, declared_bytes{}; };
struct WadMemberResult { WadMemberStatus status; WadMember2048 member; };
WadMemberResult acquireWadMember2048(const std::uint8_t* archive, std::size_t archive_bytes, const char* exact_name, std::size_t name_bytes) noexcept;
// Additive raw/stored profile: same full DWFBv2 validation and owned2048B result.
// Selected type0, decoded_size field0, stored_size1..2048, verbatim bytes.
// Existing compressed-only API and refusal policy remain unchanged.
WadMemberResult acquireStoredWadMember2048(const std::uint8_t* archive, std::size_t archive_bytes, const char* exact_name, std::size_t name_bytes) noexcept;
}

#endif
