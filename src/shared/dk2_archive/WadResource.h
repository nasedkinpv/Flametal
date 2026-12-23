#pragma once
#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>
namespace dk2::native_archive {
enum class WadResourceStatus:std::uint32_t {
 Acquired=0, InvalidSpan=1, InvalidArchive=2, NotFound=3, Unsupported=4,
 DecodeRejected=5, NotImplemented=6, BudgetExceeded=7, AllocationFailed=8
};
struct OwnedWadResource {
 std::array<char,256> name{};
 std::size_t name_bytes=0;
 std::vector<std::uint8_t> bytes{};
 std::uint32_t entry_ordinal=0, stored_offset=0, stored_bytes=0, declared_bytes=0, encoding=0;
};
struct WadResourceResult {
 WadResourceStatus status=WadResourceStatus::NotImplemented;
 OwnedWadResource resource{};
};
// General counted resource, no pilot payload ceiling. Explicit budget limits
// logical returned decoded bytes, NOT exact allocator bookkeeping/capacity.
// Same whole DWFBv2 structural validation/exact case-sensitive query policy;
// type0 decoded_size0 returns stored bytes; type4 basic10FB returns decoded
// bytes. Unknown encodings/optional header unsupported, no guessed policy.
// Borrowed spans checked before any dereference; complete validation/decode
// before publishing metadata/name/content. Failures return wholly zero metadata
// and empty bytes. Allocation refusal is reported, never terminate/fallback.
// Budget0 is a valid no-payload budget; no file/query/SHA/fixture dispatch.
WadResourceResult acquireWadResource(const std::uint8_t*,std::size_t,
 const char*,std::size_t,std::size_t max_decoded_bytes) noexcept;
}
