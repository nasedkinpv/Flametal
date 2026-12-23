#pragma once
// The debug tab: buttons for testing mods - gold, full stores, full mana, a level for every creature,
// the whole map - and one for every creature kind of the game (a mod's too) to spawn it for the
// keeper where the view looks. A mod turns it on as any tab, with a "debug:*" selector:
//
//   [[hud.tab]]                      # mods/debug/game.toml
//   key = "debug"
//   title = "Debug"
//   items = ["debug:*"]
//
// The buttons are not tools: each carries debug commands (dk2_game/DebugCommands.h) that the
// session submits to the simulation like any of the player's, so the world stays the one canonical
// state and a save replays them. Without such a tab nothing makes them.
#include "PanelModel.h"

#include <vector>

namespace native_game {

void debugItems(const PanelContext& ctx, std::vector<PanelItem>& out);

}  // namespace native_game
