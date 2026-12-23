#include "dk2_data/TextureCache.h"

namespace dk2::data {
namespace {

std::uint32_t le32(const std::uint8_t* p) {
    return std::uint32_t(p[0]) | std::uint32_t(p[1]) << 8 | std::uint32_t(p[2]) << 16 | std::uint32_t(p[3]) << 24;
}

}  // namespace

std::string TextureCache::canonical(const std::string& name) {
    std::string out = name;
    for (char& c : out) {
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
        else if (c == '/') c = '\\';
    }
    return out;
}

bool TextureCache::parseIndex(const std::uint8_t* index, std::size_t bytes) {
    offsets_.clear();
    if (index == nullptr || bytes < 16 || index[0] != 'T' || index[1] != 'C' || index[2] != 'H' || index[3] != 'C')
        return false;
    if (le32(index + 4) != bytes || le32(index + 8) != 4u) return false;
    const std::uint32_t count = le32(index + 12);
    std::unordered_map<std::string, std::uint32_t> next;
    next.reserve(count);
    std::size_t off = 16;
    for (std::uint32_t i = 0; i < count; ++i) {
        std::size_t end = off;
        while (end < bytes && index[end] != 0) ++end;
        if (end == off || end - off > 255 || bytes - end < 5) return false;
        const std::string name(reinterpret_cast<const char*>(index + off), end - off);
        next[canonical(name)] = le32(index + end + 1);
        off = end + 5;
    }
    if (off != bytes) return false;
    offsets_.swap(next);
    return true;
}

bool TextureCache::contains(const std::string& name, std::uint32_t mip) const {
    return offsets_.count(canonical(name + "MM" + std::to_string(mip))) != 0;
}

bool TextureCache::acquire(const std::uint8_t* data, std::size_t dataBytes, const std::string& name,
                           std::uint32_t mip, dk2::native_texture::OwnedTqiaTexture& out,
                           std::uint32_t* usedMip, std::size_t maxPixelBytes) const {
    out = {};
    if (data == nullptr) return false;
    for (std::uint32_t m = mip; m <= 3u; ++m) {
        const auto it = offsets_.find(canonical(name + "MM" + std::to_string(m)));
        if (it == offsets_.end()) continue;
        const std::size_t off = it->second;
        if (off > dataBytes || dataBytes - off < 12) return false;
        const std::size_t payload = le32(data + off + 8);
        if (payload > dataBytes - off - 12) return false;
        auto result = dk2::native_texture::decodeTqiaArgb32(data + off + 12, payload, maxPixelBytes);
        if (result.status != dk2::native_texture::TqiaResourceStatus::Decoded) return false;
        out = std::move(result.resource);
        if (usedMip != nullptr) *usedMip = m;
        return true;
    }
    return false;
}

}  // namespace dk2::data
