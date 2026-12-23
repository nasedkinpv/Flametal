#pragma once

#include "dk2_game/SystemContext.h"

namespace dk2::game {

// A creature's starting health, once: its record's at its level times the
// percent it was placed with. The one place for it - whoever makes a creature
// the scripts may read this turn (triggers) calls it; the tick's start
// catches the rest. 0 or less later means down, never "not set".
inline void initHealth(const SystemContext& ctx, Creature& c) {
    if (c.life.healthSet) return;
    c.life.health = std::max(1, ctx.statsOf(c).hp * std::max(c.healthPercent, 1) / 100);
    c.life.healthSet = true;
}

// The room kind a creature makes its home in: the Lair, or its own (CreatureStats::lairRoom, a mod's lair_room - a
// dragon's bed on the gold of a Treasury). NATIVE, for mods: the original's lairs are all in the Lair.
inline std::uint16_t lairRoomOf(const SystemContext& ctx, const Creature& c) {
    const std::int32_t own = ctx.statsOf(c).lairRoom;
    return own > 0 ? std::uint16_t(own) : ctx.balance.lairRoom;
}

void interrogate(SystemContext& ctx, const Creature& victim, PlayerId torturer);  // a victim talks (Defeated.cpp)

void respawnToolboxHero(SystemContext& ctx, std::uint16_t type, std::int32_t home, int level);  // My Pet Dungeon (Defeated.cpp)

bool goRescue(SystemContext& ctx, Creature& c);  // to its side's captive in an enemy chamber (Heroes.cpp)

bool rescueAt(SystemContext& ctx, Creature& c);  // there: frees them; true while it waits

PlayerId strongestPlayer(const SystemContext& ctx);

struct NeedTrace;
void runCreatures(SystemContext& ctx, NeedTrace* trace = nullptr); // keeper creatures: lair, sleep, pay
bool celebrateMeal(const SystemContext& ctx, Creature& c);  // state D3, distinct from combat victory

void runHeroes(SystemContext& ctx);    // heroes walk to their party objective

// A creature set down in one of its keeper's rooms takes up that room's work
// (0x4E8DA0); false when the room has none for it. `stun` tells the hand
// whether the room has no work at all (it lands dazed, as off the rooms).
bool droppedInRoom(SystemContext& ctx, Creature& c, std::int32_t tile, bool& stun);

bool walkTo(SystemContext& ctx, Creature& c, JobKind kind, std::int32_t tile);  // systems/Creatures.cpp

// The needs pass (systems/Needs.cpp, the table Needs.h): true when a need took the creature from
// what it did. serveNeed: a mod's need at its room, false when its stay is over.
bool runNeeds(SystemContext& ctx, Creature& c, NeedTrace* trace = nullptr);
bool serveNeed(SystemContext& ctx, Creature& c);
// The drunk walk (animation 34) for `seconds`, for a kind that has it (systems/Work.cpp).
void getDrunk(SystemContext& ctx, Creature& c, std::int32_t seconds);
// The original's four needs: when each is due and how it is gone about (systems/Creatures.cpp).
bool hungry(SystemContext& ctx, Creature& c, std::int32_t percent);
bool tired(SystemContext& ctx, Creature& c, std::int32_t percent);
bool hurt(SystemContext& ctx, Creature& c, std::int32_t percent);
bool owedPay(SystemContext& ctx, Creature& c);
bool goEat(SystemContext& ctx, Creature& c);
bool goSleep(SystemContext& ctx, Creature& c);
bool goCollectPay(SystemContext& ctx, Creature& c);
bool roomUsable(const SystemContext& ctx, PlayerId owner, std::uint16_t room);  // its keeper may build it or has one

// Angry jobs: attacking rooms or walls, or defecting to rebel.
bool startAngryJob(SystemContext& ctx, Creature& c, std::int32_t type);

bool serveAngry(SystemContext& ctx, Creature& c);

void runDefeated(SystemContext& ctx);  // downed, bodies, prison, torture, graveyard (systems/Defeated.cpp)

// Stunned (state 0xff, 0x4810e0) for its stun length, effect 0x65 over it.
// A worker (Creatures.kwd 0xEFC & 1: the Imp, the Dwarf): a keeper's runs the worker jobs (state 10,
// 0x4773D0 -> 0x463DF0), ignores Call To Arms and creature needs here; the Imp's own counters (its
// upkeep, Create Imp's cost, free imps, low-mana popping) still count Imps only.
bool isWorker(const SystemContext& ctx, const Creature& c);
void stun(SystemContext& ctx, Creature& c);

// A downed creature set down where it recovers: up with some health, and an
// enemy of `keeper` its prisoner in `place` (not None).
void recoverDowned(SystemContext& ctx, Creature& victim, PlayerId keeper, Creature::Captivity::Place place);

// A captive now stands on prison tile `tile`: an overfull prison may break (0x4e5c4a).
void imprisoned(SystemContext& ctx, std::int32_t tile);
// The prisoners of prison room `index` (`only` nonzero: just that keeper's creatures) walk out through its
// door (0x4E2E70); `notify` tells the jailer of each (a jail break, 0x42).
void releasePrisoners(SystemContext& ctx, std::int32_t index, bool notify, PlayerId only);
// The prison room with prisoners on the tile in front of `c` (or its own), -1 none: where a possessed
// creature's jail break key opens (0x4059E4; any keeper's prison, no owner check, 0x514420).
std::int32_t prisonAhead(const World& w, const Balance& b, const Creature& c);
void rescuers(SystemContext& ctx);  // Things flag 0x20 rescuers in enemy prisons (systems/Defeated.cpp)

// Health loss through the original's rules (0x4b2ce0): below 1 a creature is
// downed or dies; downed ones ignore damage. resolveDeaths removes the dead
// (leaving bodies); every system that hurts creatures goes through these.
void hurtCreature(SystemContext& ctx, Creature& c, std::int32_t damage, PlayerId by = 0);

void resolveDeaths(SystemContext& ctx);

// Worker jobs other systems define (registered in Workers.cpp's job table):
// search within `radius` tiles (-1 the map), then one step per turn on arrival.
std::vector<std::int32_t> findCaptiveTiles(SystemContext& ctx, const Creature& worker);

void workFetchCaptive(SystemContext& ctx, Creature& worker);

void workDeliverCaptive(SystemContext& ctx, Creature& worker);

std::vector<std::int32_t> findBodyTiles(SystemContext& ctx, const Creature& worker);

void workFetchBody(SystemContext& ctx, Creature& worker);

void workDeliverBody(SystemContext& ctx, Creature& worker);

void runWander(SystemContext& ctx);    // placeholder idle behaviour
// Auras (a mod's creatures: CreatureStats::auraTiles): once a second, the health and anger each
// gives its keeper's others in reach. auraWorkPercent: how much faster `c` works for those near it.
void runAuras(SystemContext& ctx);
std::int32_t auraWorkPercent(const SystemContext& ctx, const Creature& c);
void runReaperStomps(SystemContext& ctx);
bool runReaperVictory(SystemContext& ctx);  // true while the finale owns this tick

void runMovement(SystemContext& ctx);  // walk along paths

}  // namespace dk2::game
