#pragma once
// What mods add to the game's definition banks, before a game is made from them: new shots and
// creature spells, rooms, terrain and creatures, each derived from an original record, and the
// terrain keys that change a record in place ([terrain.*]). One place for every kind of content
// a mod brings; a new kind goes here and into GameOverrides.h (its keys: native_game/GameConfig.cpp).
#include "dk2_data/Definitions.h"
#include "dk2_game/GameOverrides.h"

#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace dk2::game {

// Adds the overrides' new definitions to `defs` and applies their terrain keys; false and
// `error` on a bad base, name or key. Unknown terrain keys go to `unknown` (not fatal).
bool addNewDefinitions(data::GameDefinitions& defs, const GameOverrides& overrides, std::string& error,
                       std::vector<std::string>* unknown = nullptr);

// The terrain a mod derived, with the one it was derived from (a new terrain's base, a new
// room's base room's), for what draws by terrain id - the render layer's lights and liquids.
std::vector<std::pair<std::uint8_t, std::uint8_t>> derivedTerrains(const data::GameDefinitions& defs, const GameOverrides& overrides);

// The colour a terrain is drawn in (0xRRGGBB, 0xFFFFFF: as its art is), from the `tint` keys.
std::vector<std::pair<std::uint8_t, std::int32_t>> terrainTints(const data::GameDefinitions& defs, const GameOverrides& overrides);

// The [terrain.*] / [new_terrain.*] keys, for the mod guide and the config parser's checks.
struct TerrainKeyName { const char* key; const char* meaning; };
const std::vector<TerrainKeyName>& terrainKeyNames();

}  // namespace dk2::game
