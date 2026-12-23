#pragma once
// Keeper spells as KeeperSpells.kwd defines them (406-byte records, offsets
// as OpenKeeper's KwdFile reads them, the ones the game uses checked in
// DKII-DX.exe: cost 0x11c, drain 0xe2, recharge 0xcc, shot data). A mod's
// new spell is a new record; its effect comes from the handler for its id
// (systems/Spells.cpp), so a new effect is one more handler.
#include "dk2_data/Definitions.h"

#include <cstdint>

namespace dk2::game {

// Who a spell can be cast on (targetRule, 0xda).
enum class SpellTarget : std::uint8_t { None = 0, OwnCreature = 1, EnemyCreature = 2, AnyCreature = 3, Land = 4, All = 5, Possession = 6 };
// Where (castRule, 0xef).
enum class SpellGround : std::uint8_t { None = 0, OwnLand = 1, OwnOrNeutralLand = 2, EnemyLand = 3, AnyLand = 4, Anywhere = 5 };

struct KeeperSpellRule {
    std::uint8_t id = 0;
    SpellTarget target = SpellTarget::None;
    SpellGround ground = SpellGround::None;
    std::int32_t manaCost = 0;
    std::int32_t manaDrainPerSecond = 0;
    std::int32_t rechargeSeconds = 0;   // 0xcc is 1/4096 s
    std::uint8_t shot = 0, bonusShot = 0;
    std::int32_t data1 = 0, data2 = 0;  // shot parameters; bonus* once upgraded
    std::int32_t bonusData1 = 0, bonusData2 = 0;

    static KeeperSpellRule from(const data::Definition& d) {
        KeeperSpellRule r;
        const std::uint8_t* p = d.raw.data();
        if (d.raw.size() < 0x120) return r;
        r.id = p[0xee];
        r.target = static_cast<SpellTarget>(p[0xda]);
        r.ground = static_cast<SpellGround>(p[0xef]);
        r.manaCost = data::les32(p + 0x11c);
        r.manaDrainPerSecond = data::le16(p + 0xe2);
        r.rechargeSeconds = data::les32(p + 0xcc) / 4096;
        r.shot = p[0xf0];
        r.bonusShot = p[0x113];
        r.data1 = data::les32(p + 0xd0);
        r.data2 = data::les32(p + 0xd4);
        r.bonusData1 = data::les32(p + 0x114);
        r.bonusData2 = data::les32(p + 0x118);
        return r;
    }
    std::int32_t param1(bool upgraded) const { return upgraded ? bonusData1 : data1; }
    std::int32_t param2(bool upgraded) const { return upgraded ? bonusData2 : data2; }
};

// Spell ids in the shipped bank (KeeperSpells.kwd 0xee).
namespace spell {
inline constexpr std::uint8_t kSightOfEvil = 1, kPossession = 2, kCallToArms = 3, kCreateImp = 4, kSummonHorny = 5,
                              kThunderbolt = 6, kTurncoat = 7, kTremor = 8, kInferno = 9, kHeal = 10, kChicken = 11,
                              kCreateGold = 13, kOneShotReaper = 14;
}

}  // namespace dk2::game
