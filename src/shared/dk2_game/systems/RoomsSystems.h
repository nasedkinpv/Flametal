#pragma once

#include "dk2_game/SystemContext.h"

namespace dk2::game {

inline bool interiorRoomTile(const World& w, int t) {
    const int x = t % w.width, y = t / w.width;
    for (int dy = -1; dy <= 1; ++dy)
        for (int dx = -1; dx <= 1; ++dx)
            if (!w.inside(x + dx, y + dy) || w.tile(x + dx, y + dy).roomIndex != w.tiles[t].roomIndex) return false;
    return true;
}

// 0x4E4590: CRoom+0x2B/+0x2C (for book/body delivery, not the shelf/grave itself).
int deliveryRoomAnchor(const SystemContext& ctx, const Room& room);

inline bool canCarryTo(const SystemContext& ctx, const Creature& c, int tile) {
    std::vector<int> path;
    return ctx.paths.find(ctx.world, c.position.x / kTile, c.position.y / kTile, tile % ctx.world.width, tile / ctx.world.width, c.owner, path, 4000,
                          ctx.statsOf(c).flags);
}

void runHatcheries(SystemContext& ctx); // chickens appear in hatcheries
void runWildlife(SystemContext& ctx);   // rats, bats and map-placed piranhas

int chickenCooldownSeconds(int hatcheryTiles);

// Dungeon Hearts (systems/Heart.cpp): regeneration, defenders called in,
// a keeper's defeat; the points creatures hit a heart at (its three proxy
// objects, 0x4DB700) and the hit itself (0x4DA200).
void runHearts(SystemContext& ctx);
bool heartCollapseRunning(const World& world);

std::vector<Fixed3> heartTargets(const SystemContext& ctx, PlayerId keeper);

void damageHeart(SystemContext& ctx, PlayerId keeper, std::int32_t damage, PlayerId attacker);

// Portals (systems/Portals.cpp): who comes through, when; a creature that
// walked out keeps its kind away for a while.
void runPortals(SystemContext& ctx);

void creatureLeft(SystemContext& ctx, const Creature& c);

// Temples and Combat Pits (systems/Temple.cpp): whether a tile is a keeper's
// Temple pool or Pit arena, offerings there, the pits' fighters.
bool templePool(const SystemContext& ctx, PlayerId keeper, int x, int y);

bool pitArena(const SystemContext& ctx, PlayerId keeper, int x, int y);
bool seatPitSpectator(SystemContext& ctx, Creature& c, int x, int y);

void sacrifice(SystemContext& ctx, PlayerId keeper, const Creature& c, int x, int y);
void sacrificeObject(SystemContext& ctx, PlayerId keeper, const Object& object, int x, int y);

void offerSpell(SystemContext& ctx, PlayerId keeper, std::uint8_t spell, int x, int y);

void runCombatPits(SystemContext& ctx);

enum class CryptPower : int { Speed = 2, Courage = 3, Threat = 4, ThreatGate = 5,
                              Strike = 6, GreaterStrike = 7, Work = 10, Armour = 11 };
int cryptPower(const SystemContext& ctx, PlayerId owner, CryptPower power);
inline int cryptWorkBonus(const SystemContext& ctx, PlayerId owner) { return 205 * cryptPower(ctx, owner, CryptPower::Work); } // x4096, 0x489602
bool startCryptJob(SystemContext& ctx, Creature& c, int tile);
void runCrypts(SystemContext& ctx);

}  // namespace dk2::game
