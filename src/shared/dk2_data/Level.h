#pragma once
// One original level: Data/editor/maps/<Name>.kwd (level info) plus
// <Name>Map/Players/Things/Variables/Triggers.kld. Typed placements carry
// the fields the game needs; every record also keeps its raw bytes so later
// systems can read more without reloading. Field offsets are checked over all
// shipped levels by tests/game_core (ids resolve, positions are on the map).
#include "dk2_data/DataFiles.h"
#include "dk2_data/Definitions.h"
#include "dk2_data/Kwd.h"

#include <cstdint>
#include <functional>
#include <string>
#include <utility>
#include <vector>

namespace dk2::data {

struct MapTile {
    std::uint8_t terrain = 0;  // Terrain.kwd id
    std::uint8_t player = 0;   // owner player id
    std::uint8_t flags = 0;
    std::uint8_t extra = 0;
};

struct LevelPlayer {
    std::uint8_t id = 0;              // 1-based, file order
    std::string name;
    std::int32_t startingGold = 0;    // word 0
    std::uint16_t triggerId = 0;      // +0xa6: root of the player's script
    std::vector<std::uint8_t> raw;
};

// Thing record tags in <Level>Things.kld.
enum class ThingTag : std::uint32_t {
    Object = 194, Trap = 195, Door = 196, ActionPoint = 197, NeutralCreature = 198,
    GoodCreature = 199, KeeperCreature = 200, HeroParty = 201, DeadBody = 202,
    EffectGenerator = 203, Room = 204, Camera = 205,
};

struct CreaturePlacement {
    ThingTag tag = ThingTag::KeeperCreature;  // neutral / good (hero) / keeper
    std::int32_t x = 0, y = 0, z = 0;         // tile coordinates
    std::uint16_t creatureId = 0;
    std::uint8_t player = 0;                  // keeper: owner; neutral: 0; good: 1
    std::uint8_t level = 1;
    std::uint8_t flags = 0;
    std::int32_t initialHealth = 100;         // percent
    std::uint16_t gold = 0;
    std::uint16_t triggerId = 0;
    std::int32_t objectiveActionPoint = 0;    // good/keeper
    std::uint8_t objective = 0;               // good
    std::uint8_t objectivePlayer = 0;         // good: the keeper its objective is against, 0 chosen in play
    std::uint8_t flags2 = 0;                  // good, byte 31: 0x02 a My Pet Dungeon toolbox hero (+0x3EA 0x100, 0x48E0B0)
};

struct ObjectPlacement {
    std::int32_t x = 0, y = 0, z = 0;
    std::uint16_t objectId = 0;
    std::uint8_t player = 0;
    std::int32_t keeperSpellId = 0;
    std::int32_t money = 0;
    std::uint16_t triggerId = 0;
};

struct TrapPlacement {
    std::int32_t x = 0, y = 0;
    std::uint16_t trapId = 0;
    std::uint8_t player = 0;
    std::uint8_t shots = 0;  // nonzero: placed armed (0x520ED8), not a count (traps fire for good)
};
struct DoorPlacement { std::int32_t x = 0, y = 0; std::uint16_t doorId = 0; std::uint8_t player = 0; std::uint8_t flags = 0; std::uint16_t triggerId = 0; };
struct RoomPlacement { std::int32_t x = 0, y = 0; std::uint8_t terrain = 0; std::uint8_t player = 0; };
// A hero party template (Things tag 201, 555 bytes): created by the
// CREATE_HERO_PARTY script action. Objective values as OpenKeeper names them:
// 0 none, 11 destroy rooms, 12 destroy walls, 13 steal gold, 14 steal spells,
// 17 steal crates, 18 kill creatures, 19 kill player, 22 wait, 23 go to
// action point, 27 jail break.
struct HeroParty {
    std::string name;
    std::uint16_t triggerId = 0;
    std::uint8_t id = 0;
    std::vector<CreaturePlacement> members;  // valid entries only (creature id != 0)
};

struct ActionPoint {
    std::int32_t x1 = 0, y1 = 0, x2 = 0, y2 = 0;  // inclusive tile rectangle
    std::uint8_t id = 0;
    std::uint16_t triggerId = 0;  // root of the action point's script
    std::uint16_t flags = 0;      // +18: 0x10 revealed through the fog of war at the start, 0x1 a hero lair
    std::uint16_t waitDelay = 0;  // +16: ticks a hero waits here before its next waypoint
    std::uint8_t nextWaypoint = 0;  // +23: the next action point of a hero's route, 0 none
    std::string name;
};

struct LevelThing {  // every record, in file order (placements below are views)
    ThingTag tag;
    std::vector<std::uint8_t> raw;
};

class LevelData {
public:
    // mapsDir = <game>/Data/editor/maps, name = "Level1", "Alcatraz", ...
    bool load(const std::string& mapsDir, const std::string& name, std::string& error);
    // The same through mods laid over the game (Data/editor/maps/<name>...).
    bool load(const DataFiles& files, const std::string& name, std::string& error);

    std::string name;
    int width = 0, height = 0;
    std::vector<MapTile> tiles;  // row-major, y * width + x
    // Optional Flametal "FTNM" section in Map.kld: map-local tile byte -> terrain bank name.
    static constexpr std::uint32_t terrainNamesTag = 0x4d4e5446;
    std::vector<std::pair<std::uint8_t, std::string>> terrainNames;
    std::vector<LevelPlayer> players;
    std::vector<VariableRecord> variables;
    std::vector<LevelThing> things;
    std::vector<CreaturePlacement> creatures;
    std::vector<ObjectPlacement> objects;
    std::vector<TrapPlacement> traps;
    std::vector<DoorPlacement> doors;
    std::vector<RoomPlacement> rooms;
    std::vector<ActionPoint> actionPoints;
    std::vector<HeroParty> heroParties;
    std::vector<KwdRecord> triggers;     // raw script records: tag 213 trigger, 214 action (not interpreted yet)
    std::vector<std::uint8_t> info;      // raw level-info section (220)
    std::uint16_t triggerId = 0;          // info +0x1180: root of the level's script
    std::uint16_t ticksPerSecond = 0;     // info +0x1182: original turns per second (4)
    // info +0x63CB, +0x63D3: up to eight creature types and the level's speech line that introduces each
    // (the original's "Level Intro Override"); no script speaks these lines.
    std::vector<std::pair<std::uint8_t, std::uint16_t>> introductions;
    bool hasGlobals = false;             // <Name>Globals.kld exists: level-specific definitions

    // The definitions this level plays with: `base` overlaid with the level's
    // Globals.kld when it has one.
    bool definitions(const std::string& mapsDir, const GameDefinitions& base, GameDefinitions& out,
                     std::string& error) const;

    const MapTile& tile(int x, int y) const { return tiles[static_cast<std::size_t>(y) * width + x]; }
    std::string globalsPath;  // where its Globals.kld was looked for

private:
    bool loadFrom(const std::function<std::string(const std::string&)>& pathOf, const std::string& name, std::string& error);
};

// Level names present in mapsDir (those with a <Name>Map.kld), sorted.
std::vector<std::string> listLevels(const std::string& mapsDir);

}  // namespace dk2::data
