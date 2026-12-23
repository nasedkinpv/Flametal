#pragma once

#include "dk2_game/SystemContext.h"

namespace dk2::game {

void runBattles(SystemContext& ctx);   // who fights where (world +0x9C50): music, the battle cue and button

void runCombat(SystemContext& ctx);    // fights, creature spells, fear and fleeing; the dead are removed

std::int32_t meleeWithCrypt(const SystemContext& ctx, PlayerId attacker, std::int32_t damage);
void receiveFear(const SystemContext& ctx, Creature& target, std::int32_t share);

// Whether two players fight each other (heroes and keepers not allied; never
// neutrals) and whether a creature can act in a fight (systems/Combat.cpp).
bool hostile(const SystemContext& ctx, PlayerId a, PlayerId b);
bool hostile(const World& w, PlayerId a, PlayerId b);

bool canFight(const Creature& c, std::uint64_t now);

// Makes a creature run away from tile (x, y) (a tremor, 0x4764a0).
void fleeFrom(SystemContext& ctx, Creature& c, int x, int y);

// Open tiles all along the straight line between two tile centres (native
// line of sight; the original's 0x4512F0 is finer).
bool clearLine(const SystemContext& ctx, int x0, int y0, int x1, int y1);

// A shot's effect on a creature (systems/Shots.cpp): by the Shots.kwd
// process, with the numbers of whatever fired it (a creature spell's data,
// a trap's shot data). `caster` may be null.
void applyShot(SystemContext& ctx, const ShotRule& shot, std::int32_t data1, std::int32_t data2, Creature* caster,
               Creature& target);

void runShotEffects(SystemContext& ctx);  // poison, once a second

// A creature's spell shot at `target`: flies when its Shots.kwd speed says so
// (and hits whatever it meets first), else acts at once (systems/Shots.cpp).
void launchShot(SystemContext& ctx, const ShotRule& shot, std::int32_t data1, std::int32_t data2, Creature& caster,
                Creature& target, std::int64_t range);

// A shot with no creature behind it (traps: `from` its muzzle, z its height), or a creature's cast with
// `lead`: aimed where the target will be (0x498870: its last turn's move x whole tiles of distance x 3/2).
void launchShotFrom(SystemContext& ctx, const ShotRule& shot, std::int32_t data1, std::int32_t data2, PlayerId owner, EntityId caster,
                    Fixed3 from, Creature& target, std::int64_t range, bool lead = false);
// A flying shot with nothing to aim at: level, the way its caster faces (a possessed creature's).
// False for a shot that only lands on a target (an instant one, one without speed).
bool launchShotAhead(SystemContext& ctx, const ShotRule& shot, std::int32_t data1, std::int32_t data2, Creature& caster, std::int64_t range);

void runShots(SystemContext& ctx);

// Raise Dead (shot process 18, 0x4ae880): every body on the tile rises as a
// creature of type `creature` for `owner`, the body gone; how many rose.
int raiseBodies(SystemContext& ctx, PlayerId owner, std::uint16_t creature, int x, int y);

// A shot fired by `owner` from `at` at `target` (null for none), shaped by its
// Shots.kwd area (square, fading circle, the target only) or acting by its
// process (boulder, alarm, Jack in the Box); fear pushed onto the enemies of
// `owner` that see `at` within rangeTiles (0x4B32A0); rolling boulders.
// A standing shot at `at` (an area that strikes every turn it lives; Shots.cpp).
void spawnShot(SystemContext& ctx, const ShotRule& shot, std::int32_t data1, std::int32_t data2, PlayerId owner, EntityId caster, Fixed3 at);

void fireShot(SystemContext& ctx, const ShotRule& shot, std::int32_t data1, std::int32_t data2, PlayerId owner, Creature* target,
              Fixed3 at);

void pushFear(SystemContext& ctx, PlayerId owner, Fixed3 at, std::int32_t rangeTiles, std::int32_t amount);

void runBoulders(SystemContext& ctx);

// Teleport or haste as it sets off for `tile` (systems/Combat.cpp, 0x4651a0);
// true when it teleported there.
bool moveSpells(SystemContext& ctx, Creature& c, std::int32_t tile);

void runDefences(SystemContext& ctx);  // doors and traps in play (systems/Defences.cpp)

// An intact door on tile (x, y) that `mover`'s creatures may not pass: an enemy's, or its own keeper's
// locked one or barricade (systems/Defences.cpp).
bool doorBlocks(const World& w, int x, int y, PlayerId mover);

// A possessed creature's blow at the nearest enemy in front within reach (systems/Combat.cpp).
void possessedStrike(SystemContext& ctx, Creature& c);

// The possessed creature casts the spell in `slot` (0..2) if it has it at its
// level and it has recharged: on itself or a hurt ally (defensive), else at
// the nearest enemy in front within the spell's range. False: nothing cast.
bool possessedCast(SystemContext& ctx, Creature& c, int slot);

}  // namespace dk2::game
