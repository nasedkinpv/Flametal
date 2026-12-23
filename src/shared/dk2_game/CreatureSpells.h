#pragma once
// Creatures' own spells as CreatureSpells.kwd defines them (266-byte records,
// tag 0xA2; DKII-DX.exe loaders 0x56A560 / 0x4F7860). A creature has up to
// three of them (Creatures.kwd 0xDC4, CreatureStats::spells), each unlocked
// at a level. A mod's new creature spell is a new record.
#include "dk2_data/Definitions.h"

#include <cstdint>

namespace dk2::game {

struct CreatureSpellRule {
    // Flags (0xD4), as the fight code reads them (0x45CB00, 0x4651A0).
    static constexpr std::uint32_t kAttack = 0x01;     // at an enemy
    static constexpr std::uint32_t kUtility = 0x02;    // at a body (Raise Dead)
    static constexpr std::uint32_t kDefensive = 0x04;  // buffs an ally or itself
    static constexpr std::uint32_t kCreaturesOnly = 0x08;
    static constexpr std::uint32_t kTeleport = 0x20;   // used while moving far
    static constexpr std::uint32_t kSelfWhileMoving = 0x40;
    static constexpr std::uint32_t kSelfOnly = 0x80;

    std::uint8_t id = 0;
    std::int32_t data1 = 0, data2 = 0;   // the shot's numbers (damage, seconds, percent...)
    std::int32_t rangeX4096 = 0;         // tiles in 1/4096
    std::uint32_t flags = 0;
    std::uint8_t shot = 0;               // Shots.kwd id
    std::int32_t rechargeX4096 = 0;      // seconds in 1/4096

    bool has(std::uint32_t f) const { return (flags & f) != 0; }

    static CreatureSpellRule from(const data::Definition& d) {
        CreatureSpellRule r;
        const std::uint8_t* p = d.raw.data();
        if (d.raw.size() < 0xEE) return r;
        r.data1 = data::les32(p + 0xC8);
        r.data2 = data::les32(p + 0xCC);
        r.rangeX4096 = data::les32(p + 0xD0);
        r.flags = data::le32(p + 0xD4);
        r.id = p[0xE6];
        r.shot = p[0xE7];
        r.rechargeX4096 = data::les32(p + 0xEA);
        return r;
    }
};

}  // namespace dk2::game
