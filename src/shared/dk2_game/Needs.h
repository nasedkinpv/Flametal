#pragma once
// What a keeper's creature needs, as a table (the original's needs pass, 0x477C20, runs its four in
// this order every turn: hunger, sleep, pay, low health). Each rule says when the need is due, what
// the creature does about it and what it may be taken from. Mods change the rules or add their own
// (game.toml [needs.<key>], mods/README.md): a need of a mod's is due every so many seconds and sends
// the creature to a room of its keeper's for a while.
#include "dk2_game/World.h"

#include <cstdint>
#include <string>
#include <vector>

namespace dk2::game {

struct NeedRule {
    enum class Due : std::uint8_t { Hunger, Tired, PayOwed, Hurt, Timer };
    enum class Act : std::uint8_t { Eat, Sleep, CollectPay, VisitRoom };

    std::string key;
    Due due = Due::Timer;
    Act act = Act::VisitRoom;
    bool enabled = true;
    std::int32_t order = 0;        // the pass tries them lowest first
    std::int32_t percent = 100;    // of the creature's own measure: time between meals, time awake, the health it sleeps below
    std::int32_t retryTurns = 4;   // game turns between tries of a need that is due (the original's 4, per need)
    std::uint64_t interrupts = 0;  // a bit per JobKind it takes a creature from (one with nothing to do is always taken)
    // A mod's own need (Due::Timer / Act::VisitRoom).
    std::int32_t everySeconds = 0;   // due this long after it was last met (or the creature came)
    std::uint16_t room = 0;          // Rooms.kwd id: a free tile of its keeper's
    std::int32_t staySeconds = 10;
    std::int32_t healPercent = 0;    // of its full health, over the stay
    std::int32_t calm = 0;           // taken off each of its angers when met
    std::int32_t drunkPercent = 0;   // chance, when met, of the drunk walk (as a drink at the casino's barrels can)
    std::int32_t drunkSeconds = 45;  // ... for this long
    std::int32_t angerPerTurn = 0;   // added (Anger::Other) each turn it is due and cannot be met - if its keeper may build the room or has one
    std::int32_t animation = 20;     // the creature's animation slot while there (20 idle 1, 23 praying, 12 sleeping ...)
    std::int32_t interior = 0;       // 1: an inner tile of the room (all eight neighbours it) when there is one - in the pool
    std::int32_t centre = 0;         // 1: the centre of the room's first 5x5 first (its centrepiece: a pole, a fountain)
    // A clip of a mod's for it there, by key (`clip = "<key>"`; [creature_animations.<creature>]
    // <key> = "<mesh>"); a creature without one plays `animation`. Presentation only (native_game).
    std::string animationName;
    std::vector<std::uint16_t> creatures;  // Creatures.kwd ids it applies to; empty: all

    bool takesFrom(JobKind k) const { return k == JobKind::None || (interrupts >> unsigned(k) & 1u) != 0; }
    bool applies(std::uint16_t definition) const {
        if (creatures.empty()) return true;
        for (const std::uint16_t id : creatures) if (id == definition) return true;
        return false;
    }
    static constexpr std::uint64_t bit(JobKind k) { return std::uint64_t(1) << unsigned(k); }
};

// The original's four, in its order. A need takes a creature from the state classes its class may
// replace (mask 0x800A3C3B at 0x699688: idle, research, manufacture, sulking, guarding, praying,
// training, the casino, cheering) - not from a walk to a room, a meal, sleep, its pay, a fight or the hand.
inline std::vector<NeedRule> originalNeeds() {
    const std::uint64_t work = NeedRule::bit(JobKind::Research) | NeedRule::bit(JobKind::Manufacture) | NeedRule::bit(JobKind::Sulk) |
                               NeedRule::bit(JobKind::Guard) | NeedRule::bit(JobKind::Pray) | NeedRule::bit(JobKind::Train) |
                               NeedRule::bit(JobKind::Gamble) | NeedRule::bit(JobKind::Cheer);
    const auto rule = [&](const char* key, NeedRule::Due due, NeedRule::Act act, int order) {
        NeedRule r;
        r.key = key; r.due = due; r.act = act; r.order = order; r.interrupts = work;
        return r;
    };
    std::vector<NeedRule> needs = {rule("hunger", NeedRule::Due::Hunger, NeedRule::Act::Eat, 10), rule("sleep", NeedRule::Due::Tired, NeedRule::Act::Sleep, 20),
                                   rule("pay", NeedRule::Due::PayOwed, NeedRule::Act::CollectPay, 30), rule("health", NeedRule::Due::Hurt, NeedRule::Act::Sleep, 40)};
    needs.back().retryTurns = 0;  // one tired and badly hurt does not wait between tries (0x488840)
    return needs;
}

// The jobs a rule's `interrupts` list may name (game.toml).
struct NeedJobName { const char* name; JobKind kind; };
inline constexpr NeedJobName kNeedJobNames[] = {
    {"research", JobKind::Research}, {"manufacture", JobKind::Manufacture}, {"train", JobKind::Train}, {"pray", JobKind::Pray},
    {"gamble", JobKind::Gamble}, {"guard", JobKind::Guard}, {"torture", JobKind::Torture}, {"sulk", JobKind::Sulk},
    {"cheer", JobKind::Cheer}, {"explore", JobKind::Explore}, {"sleep", JobKind::Sleep}, {"eat", JobKind::Eat}, {"need", JobKind::Need},
};

}  // namespace dk2::game
