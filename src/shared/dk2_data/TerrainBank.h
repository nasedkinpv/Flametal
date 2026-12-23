#pragma once
// One validated reader for Terrain.kwd (the editor/level terrain definition
// bank). Typed fields only; new consumers should read terrain definitions
// through this instead of re-parsing the 56-byte header and 552-byte records
// by hand. Layout follows libs/kwd/src/Terrain.h (TerrainBlock, packed).
//
// Portable: no Apple, no Wine, no globals. Inputs are caller bytes.
#include <array>
#include <cstddef>
#include <cstdint>

namespace dk2::data {

struct TerrainDefinition {
    bool present = false;
    std::uint8_t id = 0;
    char name[32] = {};
    std::uint32_t flags = 0;          // TerrainBlock::flags (0x190)
    std::uint32_t lightHeight = 0;    // fixed 4096 = one cell (0x18c)
    std::uint8_t terrainLight[3] = {};  // 0x1db
    std::uint8_t ambientLight[3] = {};  // 0x201
    std::uint16_t startingHealth = 0;
    std::uint16_t maxHealth = 0;
    std::uint16_t goldValue = 0;

    // Flag bits observed on every lit/ambient entry of the GOG 1.7 bank:
    // every type with a nonzero terrainLight has bit 28, every type with a
    // nonzero ambientLight has bit 29 (Rock/Fog/Edge have neither).
    static constexpr std::uint32_t kFlagTerrainLight = 0x10000000u;
    static constexpr std::uint32_t kFlagAmbientLight = 0x20000000u;
    bool emitsLight() const noexcept { return (flags & kFlagTerrainLight) != 0u; }
    bool hasAmbient() const noexcept { return (flags & kFlagAmbientLight) != 0u; }
};

class TerrainBank {
public:
    static constexpr std::size_t kHeaderBytes = 56u;
    static constexpr std::size_t kRecordBytes = 552u;

    // Validates the KWD section tags and record size, then copies typed
    // fields. Returns false (and leaves the bank empty) on any mismatch.
    bool parse(const std::uint8_t* bytes, std::size_t size) noexcept;
    // One more record (a mod's terrain, made after the file was read); false if its id is taken,
    // unless `replace` (a mod's keys changed an original record).
    bool add(const std::uint8_t* record, std::size_t size, bool replace = false) noexcept;

    const TerrainDefinition* find(std::uint8_t id) const noexcept {
        return byId_[id].present ? &byId_[id] : nullptr;
    }
    std::size_t count() const noexcept { return count_; }

private:
    std::array<TerrainDefinition, 256> byId_{};
    std::size_t count_ = 0;
};

}  // namespace dk2::data
