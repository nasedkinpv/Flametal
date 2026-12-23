#pragma once
// Doors and traps as Doors.kwd (616-byte records) and Traps.kwd (579-byte
// records) define them; offsets checked against DKII-DX.exe's loaders (door
// 0x4A7100, trap 0x4AA440). A mod's new door or trap is a new record.
#include "dk2_data/Definitions.h"

#include <cstdint>

namespace dk2::game {

// What a manufacture order or crate is (MyManufactureList kind byte).
enum class DefenceKind : std::uint8_t { Door = 0, Trap = 1 };

struct DoorRule {
    std::uint8_t id = 0;
    std::int32_t health = 0, healthPerSecond = 0;
    std::int32_t goldCost = 0;
    std::int32_t manufacturePoints = 0;  // to build its crate
    std::uint16_t crateObject = 0;       // Objects.kwd id of its crate
    std::uint16_t keyObject = 0;         // Doors.kwd 0x247: the display object while the door is locked
    std::uint32_t flags = 0;             // 0x20 secret, 0x40 barricade
    bool barricade() const { return (flags & 0x40u) != 0; }
    bool secret() const { return (flags & 0x20u) != 0; }

    static DoorRule from(const data::Definition& d) {
        DoorRule r;
        const std::uint8_t* p = d.raw.data();
        if (d.raw.size() < 0x248) return r;
        r.id = p[0x244];
        r.healthPerSecond = data::le16(p + 0x21c);
        r.flags = data::le32(p + 0x228);
        r.health = data::le16(p + 0x22c);
        r.goldCost = data::le16(p + 0x22e);
        r.manufacturePoints = data::le16(p + 0x234);
        r.crateObject = p[0x246];
        r.keyObject = p[0x247];
        return r;
    }
};

// Trap trigger (0x20B): line of sight within triggerData tiles, an enemy
// on its tile, or a trigger trap's wave.
enum class TrapTrigger : std::uint8_t { None = 0, LineOfSight = 1, Pressure = 2, Trigger = 3 };

struct TrapRule {
    std::uint8_t id = 0;
    TrapTrigger trigger = TrapTrigger::None;
    std::int32_t triggerTiles = 0;          // 0x1DC
    std::int32_t rechargeTicksX4096 = 0;    // 0x1C8, seconds in 1/4096
    std::int32_t manaPerShot = 0;           // 0x1D4, taken per shot when REQUIRE_MANA
    std::int32_t health = 0, healthPerSecond = 0;
    std::int32_t goldCost = 0;
    std::int32_t manufacturePoints = 0;
    std::uint8_t shot = 0;                  // Shots.kwd id
    std::int32_t data1 = 0, data2 = 0;      // 0x1E0/0x1E4: the numbers its shot fires with (0x4A80E0)
    std::int32_t threat = 0;                // 0x1EA: fear it radiates once it has fired (systems/Defences.cpp)
    std::int32_t manaUpkeep = 0;            // 0x202: mana a second while armed (0x4C1B60)
    std::uint16_t crateObject = 0;
    std::uint32_t flags = 0;                // 0x2 revealed when fired, 0x20 invisible, 0x80 track nearest, 0x100 requires mana
    std::int32_t muzzle[3] = {0, 0, 0};     // 0x231/0x235/0x239: where its shot starts - across, back (forward is -), up -
                                            // turned by the trap's angle (0x4A80E0)

    static TrapRule from(const data::Definition& d) {
        TrapRule r;
        const std::uint8_t* p = d.raw.data();
        if (d.raw.size() < 0x243) return r;
        r.rechargeTicksX4096 = data::les32(p + 0x1c8);
        r.manaPerShot = data::les32(p + 0x1d4);
        r.triggerTiles = data::les32(p + 0x1dc);
        r.flags = data::le32(p + 0x1ec);
        r.data1 = data::les32(p + 0x1e0);
        r.data2 = data::les32(p + 0x1e4);
        r.threat = data::le16(p + 0x1ea);
        r.manaUpkeep = data::le16(p + 0x202);
        r.health = data::le16(p + 0x1f0);
        r.goldCost = data::le16(p + 0x1f2);
        r.manufacturePoints = data::le16(p + 0x1fa);
        r.trigger = static_cast<TrapTrigger>(p[0x20b]);
        r.id = p[0x20c];
        r.shot = p[0x20d];
        r.crateObject = p[0x20e];
        r.healthPerSecond = data::le16(p + 0x241);
        for (int k = 0; k < 3; ++k) r.muzzle[k] = data::les32(p + 0x231 + 4 * k);
        return r;
    }
    bool requiresMana() const { return (flags & 0x100u) != 0; }
    bool invisible() const { return (flags & 0x20u) != 0; }
    bool revealedWhenFired() const { return (flags & 0x2u) != 0; }
};

// The part of a Shots.kwd record (239 bytes, id 0xBE) the systems use: its
// numbers (data1 0x98, data2 0x9C; traps use these, creature spells their
// own), whom it is for (0xC6: 1 own side, 2 enemies, 4 bodies) and what it
// does (process 0xC7, systems/Shots.cpp).
struct ShotRule {
    std::uint8_t id = 0;
    std::int32_t data1 = 0, data2 = 0;
    std::uint8_t target = 0;
    std::uint8_t area = 0;     // 0xC5 damage shape: 1 a square, 2 a circle fading out, 7 a missile, 0 the target only
    std::uint8_t process = 0;
    // Effects.kwd ids: while it flies, as it is fired, as it hits a creature.
    std::uint16_t flyEffect = 0, createEffect = 0, hitEffect = 0;
    std::uint16_t wallEffect = 0, deathEffect = 0;  // on striking a wall (0xB4), on running out (0xB0)
    // Flight (0x4ab180): speed in tiles a turn (0x94), flags 0xa8 (1 ends on a
    // wall, 2 ends on the creature it hits).
    std::int32_t speedX4096 = 0;
    std::uint32_t flags = 0;
    std::uint32_t stages = 0;    // 0xA0: when its process runs - 0x40 created, 0x02 every turn, 0x04 striking, 0x08 stopping, 0x80 ending
    std::uint8_t deathShot = 0;  // 0xbf: the shot it becomes as it ends (Skeleton Army -> Create Creature)
    std::uint8_t wallShot = 0, hitShot = 0;  // 0xC1 / 0xC4: born where it strikes a wall / a creature (Firebomb -> 34)
    std::int32_t radius = 0;     // 0xA4: its half width (a creature is struck within it + half the creature's)
    std::int32_t mass = 0;       // 0x90: falls (the grenade)
    std::int32_t life = 1;       // 0xBC: turns it lasts with flag 4
    std::uint8_t category = 0;   // 0xC8: its attack category (4 fire; 7 spares doors and traps in a radial area)
    static constexpr std::uint32_t kEndsOnWall = 0x1, kEndsOnHit = 0x2, kAges = 0x4, kBounces = 0x8;

    static ShotRule from(const data::Definition& d) {
        ShotRule r;
        const std::uint8_t* p = d.raw.data();
        if (d.raw.size() < 0xC8) return r;
        r.id = p[0xBE];
        r.data1 = data::les32(p + 0x98);
        r.data2 = data::les32(p + 0x9C);
        r.target = p[0xC6];
        r.area = p[0xC5];
        r.process = p[0xC7];
        r.stages = data::le32(p + 0xA0);
        if (d.raw.size() >= 188) {
            r.flyEffect = data::le16(p + 172);
            r.createEffect = data::le16(p + 174);
            r.hitEffect = data::le16(p + 186);
            r.wallEffect = data::le16(p + 0xB4);
            r.deathEffect = data::le16(p + 0xB0);
        }
        r.speedX4096 = data::les32(p + 0x94);
        r.flags = data::le32(p + 0xA8);
        r.deathShot = p[0xBF];
        r.wallShot = p[0xC1];
        r.hitShot = p[0xC4];
        r.radius = data::les32(p + 0xA4);
        r.mass = data::les32(p + 0x90);
        r.life = data::le16(p + 0xBC);
        r.category = p[0xC8];
        return r;
    }
};

}  // namespace dk2::game
