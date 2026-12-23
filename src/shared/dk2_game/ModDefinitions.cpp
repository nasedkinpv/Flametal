#include "dk2_game/ModDefinitions.h"

#include <set>
#include <map>
#include <algorithm>

namespace dk2::game {
namespace {

// Terrain.kwd record (dk2_data/TerrainBank.cpp, Rules.h): art names, light, flags, worth.
constexpr std::size_t kArtComplete = 0x20, kArtSide = 0x74, kArtTop = 0xC8, kArtTagged = 0x11C;
constexpr std::size_t kLightHeight = 0x18c, kFlags = 0x190, kDamage = 0x194, kGold = 0x19a, kMana = 0x19c, kMaxMana = 0x19e;
constexpr std::size_t kHealth = 0x1d7, kTurnsInto = 0x1d9, kDugInto = 0x1da, kLight = 0x1db, kMaxHealth = 0x1ff, kAmbient = 0x201;
constexpr std::uint32_t kLightFlag = 1u << 28, kAmbientFlag = 1u << 29;  // TerrainBank: lit / ambient entries
// Doors.kwd and Traps.kwd (Defences.h DoorRule/TrapRule read the same places): their ArtResources from
// 0x20 (the mesh, then the panel picture at 116), their name's Text.str id, and the numbers a mod may set.
constexpr std::size_t kDefenceArt = 0x20, kDefenceIcon = 116, kDoorArts = 6, kTrapArts = 5, kDoorName = 572, kTrapName = 510;
struct DefenceKey { const char* key; std::size_t at; int bytes; };
constexpr DefenceKey kDoorKeys[] = {
    {"health", 0x22c, 2}, {"gold_cost", 0x22e, 2}, {"manufacture_points", 0x234, 2}, {"health_per_second", 0x21c, 2}};
constexpr DefenceKey kTrapKeys[] = {
    {"health", 0x1f0, 2}, {"gold_cost", 0x1f2, 2}, {"manufacture_points", 0x1fa, 2}, {"health_per_second", 0x241, 2},
    {"recharge_x4096", 0x1c8, 4}, {"mana_per_shot", 0x1d4, 4}, {"trigger_tiles", 0x1dc, 4}, {"data1", 0x1e0, 4},
    {"data2", 0x1e4, 4}, {"threat", 0x1ea, 2}, {"mana_upkeep", 0x202, 2}};
constexpr std::size_t kTrapShot = 0x20d, kDoorMesh = 0x248;
// Rooms.kwd: its ArtResources (0x20, 84 bytes each: the icon, then the pieces), the terrain its tiles are.
constexpr std::size_t kRoomArt = 0x20, kRoomArts = 10, kRoomTerrain = 0x394;

void put16(std::vector<std::uint8_t>& raw, std::size_t at, std::int32_t v) {
    raw[at] = std::uint8_t(v & 0xFF);
    raw[at + 1] = std::uint8_t((v >> 8) & 0xFF);
}
void put32(std::vector<std::uint8_t>& raw, std::size_t at, std::uint32_t v) {
    for (int k = 0; k < 4; ++k) raw[at + std::size_t(k)] = std::uint8_t(v >> (8 * k));
}
void putName(std::vector<std::uint8_t>& raw, std::size_t at, const std::string& name, std::size_t field = 64) {
    std::fill(raw.begin() + std::ptrdiff_t(at), raw.begin() + std::ptrdiff_t(at + field), 0);
    std::copy(name.begin(), name.end(), raw.begin() + std::ptrdiff_t(at));
}
// ArtResource names starting `from` start `to` instead (a mod's own meshes).
void renameArt(std::vector<std::uint8_t>& raw, std::size_t first, std::size_t count, const std::string& from, const std::string& to) {
    if (from.empty() || to.empty()) return;
    for (std::size_t k = 0; k < count && first + 84 * (k + 1) <= raw.size(); ++k) {
        const std::size_t at = first + 84 * k;
        const std::string art = data::fixedString(raw.data() + at, 64);
        if (art.rfind(from, 0) != 0 || to.size() + art.size() - from.size() >= 64) continue;
        putName(raw, at, to + art.substr(from.size()));
    }
}

// One terrain key onto its record; false: not a key of ours.
bool applyTerrainKey(data::GameDefinitions& defs, std::uint16_t id, const GameOverrides::TerrainKey& k, std::string& error) {
    const std::string& key = k.key;
    const std::int32_t v = k.numbers.empty() ? 0 : k.numbers.front();
    if (key == "tint") return true;  // how it is drawn: terrainTints()
    bool known = true;
    std::uint16_t other = 0;  // turns_into / dug_into: a terrain by name
    if (key == "turns_into" || key == "dug_into") {
        const data::Definition* d = defs.terrain().findByName(k.text);
        if (d == nullptr) { error = "no terrain named " + k.text + " (" + k.terrain + "." + key + ")"; return false; }
        other = d->id;
    }
    defs.editRaw(data::DefinitionKind::Terrain, id, [&](std::vector<std::uint8_t>& raw) {
        std::uint32_t flags = data::le32(raw.data() + kFlags);
        const auto bit = [&](std::uint32_t b) { flags = v != 0 ? flags | b : flags & ~b; };
        const auto rgb = [&](std::size_t at, std::uint32_t flag) {
            for (std::size_t c = 0; c < 3; ++c) raw[at + c] = std::uint8_t(std::clamp(c < k.numbers.size() ? k.numbers[c] : 0, 0, 255));
            flags = (raw[at] | raw[at + 1] | raw[at + 2]) != 0 ? flags | flag : flags & ~flag;
        };
        if (key == "damage") put16(raw, kDamage, v);  // a turn, to whoever stands on it (below 0: heals)
        else if (key == "gold") put16(raw, kGold, v);
        else if (key == "mana") put16(raw, kMana, v);
        else if (key == "max_mana") put16(raw, kMaxMana, v);
        else if (key == "health") put16(raw, kHealth, v);
        else if (key == "max_health") put16(raw, kMaxHealth, v);
        else if (key == "light") rgb(kLight, kLightFlag);
        else if (key == "ambient") rgb(kAmbient, kAmbientFlag);
        else if (key == "light_height_percent") put32(raw, kLightHeight, std::uint32_t(std::max(v, 0)) * 4096u / 100u);
        else if (key == "flags") flags = std::uint32_t(v);
        else if (key == "solid") bit(0x1);
        else if (key == "indestructible") bit(0x2);
        else if (key == "diggable") bit(0x8);
        else if (key == "water") bit(0x80);
        else if (key == "lava") bit(0x100);
        else if (key == "top") putName(raw, kArtTop, k.text);
        else if (key == "side") putName(raw, kArtSide, k.text);
        else if (key == "complete") putName(raw, kArtComplete, k.text);
        else if (key == "tagged") putName(raw, kArtTagged, k.text);
        else if (key == "turns_into") raw[kTurnsInto] = std::uint8_t(other);
        else if (key == "dug_into") raw[kDugInto] = std::uint8_t(other);
        else known = false;
        put32(raw, kFlags, flags);
    });
    return known;
}

}  // namespace

const std::vector<TerrainKeyName>& terrainKeyNames() {
    static const std::vector<TerrainKeyName> names = {
        {"damage", "to a creature standing on it, a turn (below 0: heals it)"},
        {"gold", "worth of a full tile"},
        {"mana", "mana a second to its owner"},
        {"max_mana", "raises its owner's mana cap"},
        {"health", "a fresh tile's health"},
        {"max_health", "health at which it turns into turns_into (claimed, reinforced)"},
        {"light", "[r, g, b] 0..255: the light it gives (0, 0, 0: none)"},
        {"ambient", "[r, g, b] 0..255: the ambient light on it"},
        {"light_height_percent", "its light's height over the floor, percent of a tile"},
        {"flags", "the whole Terrain.kwd flag word"},
        {"solid", "1: a block"},
        {"indestructible", "1: cannot be dug or damaged"},
        {"diggable", "1: workers may dig it"},
        {"water", "1: water (creatures wade, fire goes out)"},
        {"lava", "1: lava"},
        {"top", "its top's art (an EngineTextures or mesh name)"},
        {"side", "its side's art"},
        {"complete", "its whole piece's art (floors, liquids)"},
        {"tagged", "its top's art when tagged for digging (kept, not drawn: the native overlay marks a tag)"},
        {"turns_into", "the terrain it becomes at max_health, by name"},
        {"dug_into", "the terrain it becomes dug out, by name"},
        {"tint", "0xRRGGBB: its pieces drawn in this colour"},
    };
    return names;
}

// Every new record's id, from its name: within a bank the free ids (not the last: 0xFF and 0xFFFF read as
// "none" in places) are a ring, and a name's place on it is its hash; two names on one place - the later by
// name takes the next free. So an id does not depend on the order the mods come in, nor on what other
// records they add or drop, save for the rare shared place (NATIVE POLICY; a save from before keeps the
// first-free ids it was made with: GameOverrides::idsByName).
using IdPlan = std::map<std::pair<data::DefinitionKind, std::string>, std::uint16_t>;
IdPlan planIds(const data::GameDefinitions& defs, const GameOverrides& overrides) {
    IdPlan plan;
    if (!overrides.idsByName) return plan;
    std::map<data::DefinitionKind, std::set<std::string>> names;
    std::map<data::DefinitionKind, std::set<std::uint16_t>> taken;
    const auto want = [&](data::DefinitionKind kind, const std::string& name) {
        if (defs.bank(kind).findByName(name) == nullptr) names[kind].insert(name);
    };
    for (const GameOverrides::NewRecord& r : overrides.newRecords) want(r.bank == "shots" ? data::DefinitionKind::Shots : data::DefinitionKind::CreatureSpells, r.name);
    for (const GameOverrides::NewTerrain& n : overrides.newTerrains) {
        if (n.id != 0) taken[data::DefinitionKind::Terrain].insert(std::uint16_t(n.id));  // a map's own number for it
        else want(data::DefinitionKind::Terrain, n.name);
    }
    for (const GameOverrides::NewRoom& n : overrides.newRooms) { want(data::DefinitionKind::Terrain, n.name); want(data::DefinitionKind::Rooms, n.name); }
    for (const GameOverrides::NewObject& n : overrides.newObjects) want(data::DefinitionKind::Objects, n.name);
    for (const GameOverrides::NewDefence& n : overrides.newDefences) want(n.door ? data::DefinitionKind::Doors : data::DefinitionKind::Traps, n.name);
    for (const GameOverrides::NewCreature& n : overrides.newCreatures) want(data::DefinitionKind::Creatures, n.name);
    for (const auto& [kind, wanted] : names) {
        std::vector<std::uint16_t> ring;
        for (std::uint32_t id = 1; id < data::GameDefinitions::idLimit(kind); ++id)
            if (defs.bank(kind).find(std::uint16_t(id)) == nullptr && taken[kind].count(std::uint16_t(id)) == 0) ring.push_back(std::uint16_t(id));
        std::vector<bool> used(ring.size(), false);
        std::size_t left = ring.size();
        for (const std::string& name : wanted) {  // (a set: by name)
            if (left == 0) break;  // none free: derive() says so
            std::uint64_t h = 14695981039346656037ull;
            for (const char c : name) h = (h ^ std::uint8_t(c)) * 1099511628211ull;
            std::size_t at = std::size_t(h % ring.size());
            while (used[at]) at = (at + 1) % ring.size();
            used[at] = true;
            --left;
            plan[{kind, name}] = ring[at];
        }
    }
    return plan;
}

bool addNewDefinitions(data::GameDefinitions& defs, const GameOverrides& overrides, std::string& error, std::vector<std::string>* unknown) {
    const IdPlan plan = planIds(defs, overrides);
    const auto planned = [&](data::DefinitionKind kind, const std::string& name) {
        const auto it = plan.find({kind, name});
        return it != plan.end() ? it->second : std::uint16_t(0);
    };
    for (const GameOverrides::NewRecord& r : overrides.newRecords) {  // shots before the spells that fire them
        const data::DefinitionKind kind = r.bank == "shots" ? data::DefinitionKind::Shots : data::DefinitionKind::CreatureSpells;
        if (defs.bank(kind).findByName(r.name) == nullptr && defs.derive(kind, r.base, r.name, error, planned(kind, r.name)) == 0) return false;
    }
    // Terrain before the rooms (a room may stand on a mod's terrain).
    for (const GameOverrides::NewTerrain& n : overrides.newTerrains) {
        if (defs.terrain().findByName(n.name) != nullptr) continue;
        if (n.id < 0 || n.id > 255) { error = "a terrain id is 1..255: " + n.name; return false; }
        if (defs.derive(data::DefinitionKind::Terrain, n.base, n.name, error, n.id != 0 ? std::uint16_t(n.id) : planned(data::DefinitionKind::Terrain, n.name)) == 0) return false;
    }
    for (const GameOverrides::NewRoom& n : overrides.newRooms) {
        if (defs.rooms().findByName(n.name) != nullptr) continue;
        const data::Definition* base = defs.rooms().findByName(n.base);
        if (base == nullptr || base->raw.size() <= kRoomTerrain) { error = "no Rooms.kwd record named " + n.base; return false; }
        const data::Definition* ground = defs.terrain().find(base->raw[kRoomTerrain]);  // the terrain its tiles are
        if (ground == nullptr) { error = n.base + " has no terrain of its own"; return false; }
        const std::uint16_t terrain = defs.derive(data::DefinitionKind::Terrain, ground->name, n.name, error, planned(data::DefinitionKind::Terrain, n.name));
        if (terrain == 0) return false;
        const std::uint16_t id = defs.derive(data::DefinitionKind::Rooms, n.base, n.name, error, planned(data::DefinitionKind::Rooms, n.name));
        if (id == 0) return false;
        defs.editRaw(data::DefinitionKind::Rooms, id, [&](std::vector<std::uint8_t>& raw) {
            raw[kRoomTerrain] = std::uint8_t(terrain);
            if (n.cost >= 0) put16(raw, 0x378, n.cost);
            if (n.titleText != 0 && raw.size() >= 888) put16(raw, 886, std::int32_t(n.titleText));
            if (!n.icon.empty() && n.icon.size() < 64) putName(raw, kRoomArt, n.icon);  // its GUI ArtResource
            renameArt(raw, kRoomArt + 84, kRoomArts - 1, n.artFrom, n.artTo);       // its pieces
        });
    }
    // The terrain keys last: a new room's terrain (named as the room) takes them too.
    for (const GameOverrides::TerrainKey& k : overrides.terrainKeys) {
        const data::Definition* d = defs.terrain().findByName(k.terrain);
        if (d == nullptr) { error = "no terrain named " + k.terrain; return false; }
        std::string bad;
        if (!applyTerrainKey(defs, d->id, k, bad)) {
            if (!bad.empty()) { error = bad; return false; }
            if (unknown) unknown->push_back("terrain." + k.terrain + "." + k.key);
        }
    }
    for (const GameOverrides::NewObject& n : overrides.newObjects) {
        if (defs.objects().findByName(n.name) != nullptr) continue;
        const std::uint16_t id = defs.derive(data::DefinitionKind::Objects, n.base, n.name, error, planned(data::DefinitionKind::Objects, n.name));
        if (id == 0) return false;
        if (!n.mesh.empty() && n.mesh.size() < 64)
            defs.editRaw(data::DefinitionKind::Objects, id, [&](std::vector<std::uint8_t>& raw) {
                putName(raw, 0x20, n.mesh);  // its mesh ArtResource (Objects.kwd 0x20)
                raw[0x20 + 80] = 5;          // a static mesh
            });
    }
    for (const GameOverrides::NewDefence& n : overrides.newDefences) {
        const data::DefinitionKind kind = n.door ? data::DefinitionKind::Doors : data::DefinitionKind::Traps;
        if (defs.bank(kind).findByName(n.name) != nullptr) continue;
        const std::uint16_t id = defs.derive(kind, n.base, n.name, error, planned(kind, n.name));
        if (id == 0) return false;
        std::string bad;
        defs.editRaw(kind, id, [&](std::vector<std::uint8_t>& raw) {
            const std::size_t nameAt = n.door ? kDoorName : kTrapName;
            if (n.titleText != 0 && raw.size() >= nameAt + 2) put16(raw, nameAt, std::int32_t(n.titleText));
            if (!n.icon.empty() && n.icon.size() < 64 && raw.size() >= kDefenceIcon + 64) putName(raw, kDefenceIcon, n.icon);
            renameArt(raw, kDefenceArt, n.door ? kDoorArts : kTrapArts, n.artFrom, n.artTo);
            if (n.door && !n.artFrom.empty() && !n.artTo.empty() && raw.size() >= kDoorMesh + 32) {  // a door's mesh: a 32-byte name of its own
                const std::string mesh = data::fixedString(raw.data() + kDoorMesh, 32);
                if (mesh.rfind(n.artFrom, 0) == 0 && n.artTo.size() + mesh.size() - n.artFrom.size() < 32) {
                    const std::string renamed = n.artTo + mesh.substr(n.artFrom.size());
                    std::fill(raw.begin() + std::ptrdiff_t(kDoorMesh), raw.begin() + std::ptrdiff_t(kDoorMesh + 32), 0);
                    std::copy(renamed.begin(), renamed.end(), raw.begin() + std::ptrdiff_t(kDoorMesh));
                }
            }
            for (const auto& [key, value] : n.keys) {
                if (!n.door && key == "shot") {  // the shot it fires, by name (a mod's [new_shots.*] too)
                    const data::Definition* shot = defs.bank(data::DefinitionKind::Shots).findByName(value);
                    if (shot == nullptr) { bad = n.name + ": no shot named " + value; continue; }
                    if (raw.size() > kTrapShot) raw[kTrapShot] = std::uint8_t(shot->id);
                    continue;
                }
                const DefenceKey* found = nullptr;
                for (const DefenceKey* k = n.door ? std::begin(kDoorKeys) : std::begin(kTrapKeys); k != (n.door ? std::end(kDoorKeys) : std::end(kTrapKeys)); ++k)
                    if (key == k->key) found = k;
                if (found == nullptr) {
                    if (unknown) unknown->push_back(std::string(n.door ? "new_doors." : "new_traps.") + n.name + "." + key);
                    continue;
                }
                std::int64_t v = 0;
                try { v = std::stoll(value); } catch (...) { bad = n.name + "." + key + ": not a number"; continue; }
                if (raw.size() < found->at + std::size_t(found->bytes)) continue;
                if (found->bytes == 2) put16(raw, found->at, std::int32_t(v));
                else put32(raw, found->at, std::uint32_t(v));
            }
        });
        if (!bad.empty()) { error = bad; return false; }
    }
    for (const GameOverrides::NewCreature& n : overrides.newCreatures) {
        if (defs.creatures().findByName(n.name) != nullptr) continue;
        const std::uint16_t id = defs.derive(data::DefinitionKind::Creatures, n.base, n.name, error, planned(data::DefinitionKind::Creatures, n.name));
        if (id == 0) return false;
        defs.editRaw(data::DefinitionKind::Creatures, id, [&](std::vector<std::uint8_t>& raw) {
            if (n.titleText != 0 && raw.size() >= 3878) put16(raw, 3876, std::int32_t(n.titleText));  // its own name: a Text.str id
            for (const auto& [at, name] : {std::pair<std::size_t, const std::string*>{0xC44, &n.icon}, {0xD40, &n.portrait}})
                if (!name->empty() && name->size() < 64 && raw.size() >= at + 64) putName(raw, at, *name);
            if (!n.sound.empty() && n.sound.size() < 32 && raw.size() >= 0xF56 + 32) putName(raw, 0xF56, n.sound, 32);  // its sound category
            renameArt(raw, 0x20, 39, n.artFrom, n.artTo);  // its 39 ArtResources
        });
    }
    for (const GameOverrides::CreatureCard& k : overrides.creatureCards) {  // an existing creature's cards (a new one's too)
        const data::Definition* d = defs.creatures().findByName(k.creature);
        if (d == nullptr) { if (unknown) unknown->push_back("creatures." + k.creature + (k.portrait ? ".portrait" : ".icon")); continue; }
        const std::size_t at = k.portrait ? 0xD40 : 0xC44;
        if (k.name.empty() || k.name.size() >= 64) continue;
        defs.editRaw(data::DefinitionKind::Creatures, d->id, [&](std::vector<std::uint8_t>& raw) {
            if (raw.size() >= at + 64) putName(raw, at, k.name);
        });
    }
    return true;
}

std::vector<std::pair<std::uint8_t, std::uint8_t>> derivedTerrains(const data::GameDefinitions& defs, const GameOverrides& overrides) {
    std::vector<std::pair<std::uint8_t, std::uint8_t>> out;
    for (const GameOverrides::NewTerrain& n : overrides.newTerrains)
        if (const data::Definition *d = defs.terrain().findByName(n.name), *b = defs.terrain().findByName(n.base); d && b)
            out.emplace_back(std::uint8_t(d->id), std::uint8_t(b->id));
    for (const GameOverrides::NewRoom& n : overrides.newRooms)
        if (const data::Definition *d = defs.terrain().findByName(n.name), *r = defs.rooms().findByName(n.base); d && r && r->raw.size() > kRoomTerrain)
            out.emplace_back(std::uint8_t(d->id), r->raw[kRoomTerrain]);
    return out;
}

std::vector<std::pair<std::uint8_t, std::int32_t>> terrainTints(const data::GameDefinitions& defs, const GameOverrides& overrides) {
    std::vector<std::pair<std::uint8_t, std::int32_t>> out;
    for (const GameOverrides::TerrainKey& k : overrides.terrainKeys)
        if (const data::Definition* d = defs.terrain().findByName(k.terrain); d && k.key == "tint" && !k.numbers.empty())
            out.emplace_back(std::uint8_t(d->id), k.numbers.front() & 0xFFFFFF);
    return out;
}

}  // namespace dk2::game
