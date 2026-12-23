#pragma once
// Typed views of the definition fields the simulation reads (creatures:
// CreatureStats.h). Offsets are file
// offsets inside the original records (libs/kwd comments agree where checked);
// tests/game_core pins them with known values (Imp: 500 hp, 1400 max gold,
// speed 7536). Read through these, never with ad-hoc offsets in systems.
#include "dk2_data/Definitions.h"
#include "dk2_game/CreatureStats.h"

#include <algorithm>
#include <array>
#include <cstdint>

namespace dk2::game {

// Rooms.kwd record fields (offsets as OpenKeeper's KwdFile reads them):
// flags at 0x370 (placeable on water 0x1, on lava 0x2, on land 0x4: the
// bridges carry 0x1083, every other keeper room 0x4), cost per tile at
// 0x378, the room's terrain id at 0x394.
struct RoomRule {
    std::uint16_t id = 0;
    std::uint16_t cost = 0;
    std::uint8_t terrain = 0;
    std::uint32_t flags = 0;
    static RoomRule from(const data::Definition& d) {
        return {d.id, data::le16(d.raw.data() + 0x378), d.raw[0x394], data::le32(d.raw.data() + 0x370)};
    }
    bool onWater() const { return flags & 0x1; }
    bool onLava() const { return flags & 0x2; }
    bool onLand() const { return flags & 0x4; }
};

// Terrain.kwd record fields and flag bits. Bit meanings are read off the
// shipped bank (tests/game_core pins them): 0 solid, 1 indestructible (gems,
// water, impenetrable rock), 2 belongs to a player (claimed, rooms, walls),
// 3 diggable, 4 room. Diggable work needs solid + diggable + not indestructible.
struct TerrainRule {
    bool known = false;
    std::uint32_t flags = 0;
    bool solid = false;
    bool fixedHealth = false;
    bool owned = false;
    bool diggable = false;
    bool room = false;
    std::uint16_t damage = 0;          // to creatures standing on it, a turn (signed: lava, water 100; a Hero Lair -67 heals)
    std::uint16_t goldValue = 0;       // worth of a full tile (Gold, Gems), see goldWorth()
    std::uint16_t manaGain = 0;        // per second to the owner (claimed path 1, mana vault 100)
    std::uint16_t maxManaGain = 0;     // raises the owner's mana income cap (vault 100)
    std::uint16_t startingHealth = 0;  // health of a fresh tile
    std::uint16_t maxHealth = 0;       // reaching it turns the tile into maxHealthType; also the worth denominator
    std::uint8_t maxHealthType = 0;    // claiming dirt -> claimed path, reinforcing rock -> wall
    std::uint8_t destroyedType = 0;    // digging rock/gold -> dirt path
    std::uint16_t maxHealthEffect = 0; // Effects.kwd id as it turns maxHealthType (Claim Land, Reinforce Wall)
    std::uint16_t destroyedEffect = 0; // ... and as it turns destroyedType (Dig Rock, Dig Gold)

    bool canDig() const { return solid && diggable && !fixedHealth; }
    bool water() const { return flags & 0x80; }   // Terrain.kwd flags (the AI's tunnel 0x4FDC50 tests the same bits)
    bool lava() const { return flags & 0x100; }
    // Gold can be mined from it (0x453d80: solid with gold; indestructible
    // gems too, which never run out).
    bool mineable() const { return solid && goldValue > 0; }
    bool gems() const { return mineable() && fixedHealth; }
    // Fog of war (systems/Visibility.cpp): explored for everyone from the
    // start; seen through the fog once perceived (gold, gems, water, lava,
    // impenetrable rock).
    static constexpr std::uint32_t kAlwaysExplored = 0x200, kRevealThroughFog = 0x1000000;
    bool alwaysExplored() const { return (flags & kAlwaysExplored) != 0; }
    bool revealThroughFog() const { return (flags & kRevealThroughFog) != 0; }
    // Gold still in a tile at `health` (0x497255): truncated proportion of the
    // full worth; mining yields the difference before/after a step.
    std::int32_t goldWorth(std::int32_t health) const {
        if (goldValue == 0 || maxHealth == 0 || health <= 0) return 0;
        return static_cast<std::int32_t>(static_cast<std::int64_t>(health) * goldValue / maxHealth);
    }
};

// Per terrain id, built once from the (level's) Terrain bank.
class TerrainRules {
public:
    explicit TerrainRules(const data::GameDefinitions& defs) {
        for (const data::Definition& d : defs.terrain().all()) {
            const std::uint8_t* r = d.raw.data();
            TerrainRule& t = rules_[d.id & 0xFF];
            t.known = true;
            t.flags = data::le32(r + 0x190);
            t.solid = (t.flags & 0x01u) != 0u;
            t.fixedHealth = (t.flags & 0x02u) != 0u;
            t.owned = (t.flags & 0x04u) != 0u;
            t.diggable = (t.flags & 0x08u) != 0u;
            t.room = (t.flags & 0x10u) != 0u;
            t.damage = data::le16(r + 0x194);
            t.goldValue = data::le16(r + 0x19a);
            t.manaGain = data::le16(r + 0x19c);
            t.maxManaGain = data::le16(r + 0x19e);
            t.startingHealth = data::le16(r + 0x1d7);
            t.maxHealthType = r[0x1d9];
            t.destroyedType = r[0x1da];
            t.maxHealthEffect = data::le16(r + 420);
            t.destroyedEffect = data::le16(r + 422);
            t.maxHealth = data::le16(r + 0x1ff);
        }
    }
    const TerrainRule& operator[](std::uint8_t terrain) const { return rules_[terrain]; }

private:
    std::array<TerrainRule, 256> rules_{};
};

}  // namespace dk2::game
