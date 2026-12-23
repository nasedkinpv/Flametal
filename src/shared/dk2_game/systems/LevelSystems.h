#pragma once

#include "dk2_game/SystemContext.h"

namespace dk2::game {

// My Pet Dungeon scoring (0x511650, never below 0): the Misc value for an event
// added to the level score (flag 128) when the world is a pet dungeon.
void petScore(SystemContext& ctx, data::Misc event, std::int32_t times = 1);

void runPetDungeon(SystemContext& ctx);  // the keeper's land, +-LAND_OWNED a tile (0x455A7B)

void runTriggers(SystemContext& ctx);   // level scripts, once per original turn

// Script events (systems/Triggers.cpp): raised where they happen, run against
// the creature's own tree or the player's (TriggerCondition ids).
void raiseCreatureEvent(World& w, const Creature& c, std::uint8_t type);

void raisePlayerEvent(World& w, PlayerId player, std::uint8_t type, std::uint8_t a = 0, std::uint8_t b = 0);

void runComputerKeepers(SystemContext& ctx);

// Fog of war (systems/Visibility.cpp): what each keeper has explored;
// scripts reveal or conceal an action point's rectangle.
void runVisibility(SystemContext& ctx);

void revealActionPoint(SystemContext& ctx, std::uint8_t id, bool reveal);

}  // namespace dk2::game
