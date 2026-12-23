#include "dk2_data/TerrainBank.h"

#include <cstring>

namespace dk2::data {
namespace {

std::uint32_t u32(const std::uint8_t* p) noexcept {
    return std::uint32_t(p[0]) | std::uint32_t(p[1]) << 8 |
           std::uint32_t(p[2]) << 16 | std::uint32_t(p[3]) << 24;
}
std::uint16_t u16(const std::uint8_t* p) noexcept {
    return static_cast<std::uint16_t>(p[0] | p[1] << 8);
}

// TerrainBlock offsets (libs/kwd/src/Terrain.h).
constexpr std::size_t kName = 0x000;
constexpr std::size_t kLightHeight = 0x18c;
constexpr std::size_t kFlags = 0x190;
constexpr std::size_t kGoldValue = 0x19a;
constexpr std::size_t kId = 0x1d6;
constexpr std::size_t kStartingHealth = 0x1d7;
constexpr std::size_t kTerrainLight = 0x1db;
constexpr std::size_t kMaxHealth = 0x1ff;
constexpr std::size_t kAmbientLight = 0x201;

}  // namespace

bool TerrainBank::parse(const std::uint8_t* b, std::size_t size) noexcept {
    *this = TerrainBank{};
    if (b == nullptr || size < kHeaderBytes) return false;
    const std::uint32_t count = u32(b + 20);
    // Section 110 (terrain) / header tag 111 / data tag 112, as checked by
    // the existing per-binding parsers and libs/kwd KWD.cpp.
    if (u32(b) != 110u || u32(b + 12) != 111u || u32(b + 48) != 112u) return false;
    if (count == 0u || count > 256u) return false;
    if (u32(b + 52) != count * kRecordBytes || size != kHeaderBytes + count * kRecordBytes) return false;

    TerrainBank next;
    for (std::uint32_t i = 0; i < count; ++i)
        if (!next.add(b + kHeaderBytes + std::size_t(i) * kRecordBytes, kRecordBytes)) return false;  // duplicate id: reject bank
    *this = next;
    return true;
}

bool TerrainBank::add(const std::uint8_t* r, std::size_t size, bool replace) noexcept {
    if (r == nullptr || size < kRecordBytes || (byId_[r[kId]].present && !replace)) return false;
    const bool fresh = !byId_[r[kId]].present;
    TerrainDefinition d;
    d.present = true;
    d.id = r[kId];
    std::memcpy(d.name, r + kName, sizeof d.name);
    d.name[sizeof d.name - 1] = '\0';
    d.flags = u32(r + kFlags);
    d.lightHeight = u32(r + kLightHeight);
    std::memcpy(d.terrainLight, r + kTerrainLight, 3);
    std::memcpy(d.ambientLight, r + kAmbientLight, 3);
    d.startingHealth = u16(r + kStartingHealth);
    d.maxHealth = u16(r + kMaxHealth);
    d.goldValue = u16(r + kGoldValue);
    byId_[d.id] = d;
    count_ += fresh ? 1u : 0u;
    return true;
}

}  // namespace dk2::data
