#pragma once
// Named texture access to the original engine texture cache
// (DK2TextureCache/EngineTextures.dir = TCHC v4 index, .dat = records).
// One parse of the index; lookups fold ASCII case and treat '/' as '\\', as
// the engine does. Records decode through the shared general TQIA decoder at
// their stored size (no 16x16 restriction). Keys are "<name>MM<mip>".
//
// Portable: no Apple, no Wine, no globals. The caller owns the file bytes and
// must keep the data span alive while calling acquire().
#include "dk2_texture/TqiaTextureResource.h"

#include <cstddef>
#include <cstdint>
#include <string>
#include <unordered_map>

namespace dk2::data {

class TextureCache {
public:
    // Validates the TCHC header and every index entry. False leaves it empty.
    bool parseIndex(const std::uint8_t* index, std::size_t bytes);

    bool contains(const std::string& name, std::uint32_t mip) const;

    // Decodes "<name>MM<mip>"; when absent, tries larger mips up to 3 (smaller
    // images) before giving up. `usedMip` reports which one was found.
    bool acquire(const std::uint8_t* data, std::size_t dataBytes, const std::string& name,
                 std::uint32_t mip, dk2::native_texture::OwnedTqiaTexture& out,
                 std::uint32_t* usedMip = nullptr,
                 std::size_t maxPixelBytes = 4u * 1024u * 1024u) const;

    std::size_t size() const { return offsets_.size(); }

    static std::string canonical(const std::string& name);

private:
    std::unordered_map<std::string, std::uint32_t> offsets_;
};

}  // namespace dk2::data
