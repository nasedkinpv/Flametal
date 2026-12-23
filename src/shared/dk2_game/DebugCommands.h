#pragma once
// Debug commands: what the panel's debug tab (mods/debug) asks of the game - a creature, gold, mana,
// a level for every creature, the whole map. They are player commands like any other: submitted to
// Simulation, applied at the start of the next tick, logged, saved and replayed. Only the debug tab
// makes them, and the tab is there only when a mod's [hud] gives it (a "debug:*" selector,
// native_game/DebugTab.h).
//
// NATIVE POLICY: a testing aid; the original has no such commands (its cheats are not traced). The
// kinds sit past Command::Kind's own entries, in its underlying byte, well clear of them.
#include "dk2_game/Simulation.h"

#include <cstdint>

namespace dk2::game {

struct SystemContext;

namespace debug_command {

// room: the Creatures.kwd id; x, y: the tile asked for - the nearest open, dry tile to it is used.
inline constexpr Command::Kind kSpawnCreature = Command::Kind(0xD0);
// x: gold into the keeper's stores; what does not fit lies in piles by its heart (as --gold).
inline constexpr Command::Kind kAddGold = Command::Kind(0xD1);
// The keeper's stores filled to the brim; nothing is piled outside them.
inline constexpr Command::Kind kFillStores = Command::Kind(0xD2);
inline constexpr Command::Kind kFullMana = Command::Kind(0xD3);
// Every creature of the keeper one level up, health full (as the Increase Level box).
inline constexpr Command::Kind kLevelUp = Command::Kind(0xD4);
// The whole map explored by the keeper (as the Reveal Map box).
inline constexpr Command::Kind kRevealMap = Command::Kind(0xD5);

inline constexpr std::uint8_t kFirst = 0xD0, kLast = 0xD5;
inline bool is(Command::Kind kind) { return std::uint8_t(kind) >= kFirst && std::uint8_t(kind) <= kLast; }

}  // namespace debug_command

// Applies one of the kinds above (systems/Debug.cpp); other commands are not its business.
void applyDebugCommand(SystemContext& ctx, const Command& command);

}  // namespace dk2::game
