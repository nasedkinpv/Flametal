#pragma once
#include "WadMember2048.h"

namespace dk2::native_archive {
// Additive owned stored-member profile for native image inputs larger than 2 KiB.
// Same complete DWFBv2 validation and exact-name selection as the 2048 APIs.
// Selected type0, declared decoded size0, stored size1..32768; verbatim owned
// bytes and exact row metadata. Both existing 2048 policies stay unchanged.
// This API neither recognizes nor decodes PNG, and does not choose VFS paths.
struct StoredWadMember32768 {
    std::array<char, 256> name{};
    std::size_t name_bytes = 0;
    std::array<std::uint8_t, 32768> bytes{};
    std::size_t byte_count = 0;
    std::uint32_t entry_ordinal = 0;
    std::uint32_t stored_offset = 0;
    std::uint32_t stored_bytes = 0;
    std::uint32_t declared_bytes = 0;
};
struct StoredWadMemberResult32768 {
    WadMemberStatus status = WadMemberStatus::NotImplemented;
    StoredWadMember32768 member{};
};
StoredWadMemberResult32768 acquireStoredWadMember32768(
    const std::uint8_t* archive, std::size_t archive_bytes,
    const char* exact_name, std::size_t name_bytes) noexcept;
}  // namespace dk2::native_archive
