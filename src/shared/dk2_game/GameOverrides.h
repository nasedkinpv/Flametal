#pragma once
// What mods and config files change on top of the original data, as read from their game.toml
// (native_game/GameConfig.cpp) and applied in two places: the new definitions they add go into
// the game's banks before a game is made (ModDefinitions.h), the rest when the Simulation is
// made from them (Simulation.cpp). Unknown names are reported, not fatal.
#include "dk2_game/CreatureStats.h"
#include "dk2_game/WorkerPriorities.h"
#include "dk2_game/World.h"

#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace dk2::game {

// Changes on top of the original data, from mods or config files: named
// variables (dk2_data/VariableTypes.h Misc names) and creature fields
// (CreatureStats.h registry keys). Unknown names are reported, not fatal.
struct GameOverrides {
    // A new record's id from its name (ModDefinitions.cpp planIds): the same whatever else the mods add
    // and in whatever order. Off: the first free id as the records come - what games saved before
    // 2026-11-29 were made with, and are loaded with.
    bool idsByName = true;
    std::vector<std::pair<std::string, std::int32_t>> variables;
    std::vector<StatOverride> creatures;
    std::vector<std::pair<std::string, std::int32_t>> policy;  // Policy keys, policyFields()
    WorkerPriorities workerPriorities;
    // Skirmish difficulty presets (ComputerKeeperPresets.h): level name or "*", setting key, value.
    struct AiOverride { std::string level, key; std::int32_t value = 0; PlayerId player = 0; };  // player 0: every computer keeper
    std::vector<AiOverride> ai;
    std::vector<std::pair<std::uint32_t, std::string>> text;  // Text.str id -> string
    // [shots.<name>] / [creature_spells.<name>]: a record's field (setShotField, setCreatureSpellField).
    struct RuleOverride {
        std::string bank, name, key;
        std::int32_t value = 0;
        std::string ref;  // a shot by name
        PlayerId player = 0;  // ai_* tables: one keeper's (0: every computer keeper's)
        RuleOverride(std::string b, std::string n, std::string k, std::int32_t v, std::string r = {})
            : bank(std::move(b)), name(std::move(n)), key(std::move(k)), value(v), ref(std::move(r)) {}
    };
    std::vector<RuleOverride> rules;
    // [new_creatures.<name>]: a creature copied from `base` (its record, art
    // and animations), changed by the same keys as [creatures.*]; `pool` of
    // them may come to every keeper.
    struct NewCreature {
        std::string name, base;
        std::int32_t pool = 0;
        // Its own meshes: art_from in its ArtResource names becomes art_to
        // (Data/Meshes/<name>.kmf in a mod); a mesh not shipped falls back
        // to the base's (CreatureModels::addArtFallback).
        std::string artFrom, artTo;
        // Its name in the game (Creatures.kwd 3876 holds a Text.str id): a
        // mod string id the config gives it (with the [text] string), 0 the base's.
        std::uint32_t titleText = 0;
        // Its pictures: the panel's square icon (Creatures.kwd 0xC44) and tall portrait (0xD40), by
        // EngineTextures name; a mod's textures/ can hold a picture under a new name. Empty: the base's.
        std::string icon, portrait;
        // Its voice: a sound category (Creatures.kwd 0xF56, "CREATURE_WIZARD": Sfx/Global's
        // creature_wizardSFX.map) - every sound it makes. Empty: the base's.
        std::string sound;
    };
    std::vector<NewCreature> newCreatures;
    // [creatures.*] / [new_creatures.*] model = "plague-doctor": the creature is drawn by a mod's skinned
    // model, Data/Models/<model>.glb (glTF 2.0 binary; native_game/GltfModel.h), not by its art.
    std::vector<std::pair<std::string, std::string>> creatureModels;  // (creature's name, model)
    // [creatures.*] portrait / icon = "gui\\creatures\\evil\\modern-mistress-bg": an existing creature's
    // cards (a new one's are NewCreature::portrait / icon). Only pictures: its play is not changed.
    struct CreatureCard { std::string creature; bool portrait = false; std::string name; };
    std::vector<CreatureCard> creatureCards;
    // [new_rooms.<name>]: a room copied from `base` - its record, its pieces, and a copy of the
    // terrain its tiles are, so the two are told apart on the map. Every keeper may build it.
    // What it does is what the rules that name it say ([needs.*], attractions) and its own
    // [rooms.*] keys, which start as the base's; the base's own work (a Library's research ...)
    // stays the base's. `tint` (a [rooms.*] key) tells its pieces and its picture from the base's.
    struct NewRoom {
        std::string name, base;
        std::uint32_t titleText = 0;  // its name in the game (Rooms.kwd 886: a Text.str id), 0 the base's
        std::int32_t cost = -1;       // gold a tile, -1 the base's
        std::string icon;             // its panel picture, an EngineTextures name (a mod's textures/ can add one); empty: the base's
        // `works`: it does its base's own work too (a second Library is researched in, a second
        // Training Room trained in): Balance::kindOf. Otherwise only what its keys and needs say.
        bool works = false;
        // Its own pieces: art_from at the start of its ArtResource names becomes art_to
        // (Data/Meshes/<name>.kmf in a mod); a piece not shipped falls back to the base's.
        std::string artFrom, artTo;
    };
    std::vector<NewRoom> newRooms;
    // [new_objects.<name>]: an object copied from `base` (Objects.kwd), drawn with `mesh` (a mesh name:
    // Data/Meshes/<mesh>.kmf in a mod) - a room's centrepiece ([rooms.*] ritual_object), ...
    struct NewObject { std::string name, base, mesh; };
    std::vector<NewObject> newObjects;
    // [new_doors.<name>] / [new_traps.<name>]: a door or trap made from another's record (its crate
    // too: a crate knows what it holds), every keeper may make it. Its name (a mod string id, 0 the
    // base's), panel picture, own meshes (art_from at the start of its ArtResource names becomes
    // art_to) and numbers of its record by key (ModDefinitions.cpp kDefenceKeys; a trap's `shot` by name).
    struct NewDefence {
        bool door = false;
        std::string name, base, icon, artFrom, artTo;
        std::uint32_t titleText = 0;
        std::vector<std::pair<std::string, std::string>> keys;
    };
    std::vector<NewDefence> newDefences;
    // [rooms.<name>] / [new_rooms.<name>] around_centre = [["Bar Counter", dx, dy, yaw], ...].
    struct RoomPlacement { std::string room, object; float dx = 0, dy = 0, yaw = 0; bool alongWalls = false; };
    std::vector<RoomPlacement> roomPlacements;
    // [creature_animations.<creature>] <key> = "<mesh>" (or { mesh = "...", fps = 20 }): a clip of a
    // mod's (Data/Meshes/<mesh>.kmf, made with kmf_tool anim-from-obj) a need plays by its key.
    struct CreatureClip { std::string creature, key, mesh; std::int32_t fps = 20; };
    std::vector<CreatureClip> creatureClips;
    // [new_terrain.<name>]: a terrain copied from `base` (its record: flags, art, light), with
    // `id` (0: the first free; a mod's map refers to it by its id). Its other keys, and those
    // of [terrain.<name>] for any terrain, are `terrainKeys` (ModDefinitions.h terrainKeyNames()).
    struct NewTerrain { std::string name, base; std::int32_t id = 0; };
    std::vector<NewTerrain> newTerrains;
    struct TerrainKey {
        std::string terrain, key;
        std::vector<std::int32_t> numbers;  // one, or [r, g, b]
        std::string text;                   // an art name, or a terrain by name
    };
    std::vector<TerrainKey> terrainKeys;
    // [new_shots.<name>] / [new_creature_spells.<name>]: a record copied from
    // `base`, changed by `rules` keys under its new name.
    struct NewRecord { std::string bank, name, base; };
    std::vector<NewRecord> newRecords;
    // [unique_creatures.<creature>]: its room pattern (UniqueCreatures.h),
    // replacing the original's for that creature or added.
    struct Unique { std::string creature; std::uint16_t keyRoom = 0; std::uint32_t keyTiles = 0; std::vector<std::vector<std::uint8_t>> grid; };
    std::vector<Unique> uniques;
    // [needs.<key>]: a rule of the needs table (Needs.h) changed, or a new one. Numbers by key
    // (enabled, order, percent, retry_turns, every_seconds, stay_seconds, heal_percent, calm,
    // anger_per_turn, animation, drunk_percent, drunk_seconds), the room and creatures by name, the jobs it interrupts by name.
    struct Need {
        std::string key, room, animationName;
        std::vector<std::pair<std::string, std::int32_t>> numbers;
        std::vector<std::string> interrupts, creatures;
        bool hasInterrupts = false, hasCreatures = false;
    };
    std::vector<Need> needs;
    // [factions.<name>]: a side a keeper takes at a skirmish's set-up. Its portal brings only
    // `creatures` (name, how many; any creature, heroes too); of rooms, spells, traps and doors
    // (`only`, by "rooms" ...) only those listed are ever its own - a list left out keeps them all.
    struct Faction {
        std::string name, title;
        std::vector<std::pair<std::string, std::int32_t>> creatures;
        std::vector<std::pair<std::string, std::vector<std::string>>> only;
    };
    std::vector<Faction> factions;
    // Not a mod's: who takes which, from the session's set-up ("3:Heroes").
    std::vector<std::pair<PlayerId, std::string>> playerFactions;
};

}  // namespace dk2::game
