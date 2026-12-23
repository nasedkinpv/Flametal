#include "dk2_game/World.h"

#include "dk2_game/Defences.h"

#include "dk2_game/Rules.h"
#include "dk2_game/Systems.h"

#include <array>

namespace dk2::game {
namespace {

constexpr std::size_t kRoomTerrainOffset = 0x394;  // Rooms.kwd: terrain id of the room's tiles

}  // namespace

Player* World::player(PlayerId id) {
    for (Player& p : players)
        if (p.id == id) return &p;
    return nullptr;
}

const PlayerMessageRule& World::messageRule(std::uint8_t message) const {
    const auto mod = messageOverrides_.find(message);
    return mod == messageOverrides_.end() ? defaultPlayerMessage(message) : mod->second;
}

void World::addNotice(PlayerId to, std::uint8_t message, std::uint16_t subject, std::int32_t tile) {
    if (notices.size() >= 64) return;
    if (messageRule(message).repeatGap == PlayerMessageRule::kUntilCleared) {  // a state's: once until cleared
        std::uint64_t& last = noticeAt[std::uint32_t(to) << 24 | std::uint32_t(message) << 16 | subject];
        if (last != 0) return;
        last = tick + 1;
        notices.push_back({to, message, subject, tile});
        return;
    }
    const std::uint64_t gap = secondsToTicks(messageRule(message).repeatGap);
    if (gap != 0) {
        std::uint64_t& last = noticeAt[std::uint32_t(to) << 24 | std::uint32_t(message) << 16 | subject];
        if (last != 0 && tick < last + gap) return;
        last = tick + 1;
    }
    notices.push_back({to, message, subject, tile});
}

void World::clearNotice(PlayerId to, std::uint8_t message, std::uint16_t subject) {
    noticeAt.erase(std::uint32_t(to) << 24 | std::uint32_t(message) << 16 | subject);
}

bool World::fromLevel(const data::GameDefinitions& defs, const data::LevelData& level, World& w,
                      std::string& error) {
    w = World{};
    w.width = level.width;
    w.height = level.height;
    w.tiles.resize(level.tiles.size());
    const TerrainRules rules(defs);
    std::array<std::uint8_t, 256> terrainIds;
    for (unsigned i = 0; i < terrainIds.size(); ++i) terrainIds[i] = static_cast<std::uint8_t>(i);
    for (const auto& [slot, name] : level.terrainNames) {
        const auto* d = defs.terrain().findByName(name);
        if (!d || d->id > 255) { error = level.name + ": missing terrain '" + name + "' (check enabled mods)"; return false; }
        terrainIds[slot] = static_cast<std::uint8_t>(d->id);
    }
    for (std::size_t i = 0; i < level.tiles.size(); ++i) {
        const data::MapTile& t = level.tiles[i];
        const auto terrain = terrainIds[t.terrain];
        if (defs.terrain().find(terrain) == nullptr) {
            error = level.name + ": tile " + std::to_string(i) + " has unknown terrain " + std::to_string(t.terrain);
            return false;
        }
        const TerrainRule& r = rules[terrain];
        w.tiles[i] = Tile{terrain, t.player, t.flags, -1, r.startingHealth, 0, 0};
    }
    for (const data::LevelPlayer& p : level.players) {
        Player player;
        player.id = p.id;
        player.name = p.name;
        player.gold = p.startingGold;
        player.triggerId = p.triggerId;
        player.computer.settings = ComputerKeeperSettings::from(p.raw);
        player.computer.on = player.computer.settings.enabled && p.id >= kFirstKeeper;
        w.players.push_back(std::move(player));
    }

    const auto placed = [&](int x, int y, const char* what) {
        if (w.inside(x, y)) return true;
        error = level.name + ": " + what + " outside the map at " + std::to_string(x) + "," + std::to_string(y);
        return false;
    };
    for (const data::CreaturePlacement& c : level.creatures) {
        if (defs.creatures().find(c.creatureId) == nullptr) {
            error = level.name + ": unknown creature id " + std::to_string(c.creatureId);
            return false;
        }
        if (!placed(c.x, c.y, "creature")) return false;
        Creature e;
        e.id = w.nextId_++;
        e.definition = c.creatureId;
        e.owner = c.player;
        e.position = tileCenter(c.x, c.y);
        e.previous = e.position;
        e.level = c.level;
        e.healthPercent = c.initialHealth;
        e.goldCarried = c.gold;
        e.hero = c.tag == data::ThingTag::GoodCreature;
        e.objective = c.objective;
        e.objectiveActionPoint = c.objectiveActionPoint;
        e.objectivePlayer = c.objectivePlayer;
        e.heroFlags = c.flags;
        e.triggerId = c.triggerId;
        e.home = (e.position.y / kTile) * w.width + e.position.x / kTile;
        e.toolbox = e.hero && (c.flags2 & 0x02) != 0;
        e.mercenary = e.hero && (c.flags2 & 0x08) != 0;  // 0x520844
        w.creatures.push_back(e);
    }
    for (const data::ObjectPlacement& o : level.objects) {
        if (defs.objects().find(o.objectId) == nullptr) { error = level.name + ": unknown object id " + std::to_string(o.objectId); return false; }
        if (!placed(o.x, o.y, "object")) return false;
        {
            Object obj;
            obj.id = w.nextId_++;
            obj.definition = o.objectId;
            obj.owner = o.player;
            obj.position = tileCenter(o.x, o.y);
            obj.gold = o.money;
            // What it holds, as the level loader fills +0x14A/+0x14E (0x520CE5):
            // a spell book (Objects.kwd flag 0x8) its keeper spell; a crate
            // (0x10) the door or trap whose crate object it is.
            const data::Definition* def = defs.objects().find(o.objectId);
            const std::uint32_t flags = def->raw.size() >= 0x348 ? data::le32(def->raw.data() + 0x344) : 0;
            if ((flags & 0x8u) && o.keeperSpellId != 0) obj.book = {4, static_cast<std::uint8_t>(o.keeperSpellId)};
            if (flags & 0x10u) {
                for (const data::Definition& d : defs.bank(data::DefinitionKind::Doors).all())
                    if (DoorRule::from(d).crateObject == o.objectId) obj.crate = {true, std::uint8_t(DefenceKind::Door), std::uint8_t(d.id)};
                for (const data::Definition& d : defs.bank(data::DefinitionKind::Traps).all())
                    if (TrapRule::from(d).crateObject == o.objectId) obj.crate = {true, std::uint8_t(DefenceKind::Trap), std::uint8_t(d.id)};
            }
            w.objects.push_back(obj);
        }
    }
    for (const data::TrapPlacement& t : level.traps) {
        if (defs.bank(data::DefinitionKind::Traps).find(t.trapId) == nullptr) { error = level.name + ": unknown trap id " + std::to_string(t.trapId); return false; }
        if (!placed(t.x, t.y, "trap")) return false;
        Trap trap;
        trap.id = w.nextId_++;
        trap.definition = t.trapId;
        trap.owner = t.player;
        trap.x = t.x;
        trap.y = t.y;
        trap.health = TrapRule::from(*defs.bank(data::DefinitionKind::Traps).find(t.trapId)).health;
        trap.hidden = TrapRule::from(*defs.bank(data::DefinitionKind::Traps).find(t.trapId)).invisible();  // as an armed crate (0x4A7A18)
        trap.blueprint = t.shots == 0;  // its "shots" only say armed (0x520ED8): none, a blueprint the Workshop arms
        w.traps.push_back(trap);
    }
    for (const data::DoorPlacement& d : level.doors) {
        if (defs.bank(data::DefinitionKind::Doors).find(d.doorId) == nullptr) { error = level.name + ": unknown door id " + std::to_string(d.doorId); return false; }
        if (!placed(d.x, d.y, "door")) return false;
        Door door;
        door.id = w.nextId_++;
        door.definition = d.doorId;
        door.owner = d.player;
        door.x = d.x;
        door.y = d.y;
        door.locked = (d.flags & 1u) != 0;
        const DoorRule rule = DoorRule::from(*defs.bank(data::DefinitionKind::Doors).find(d.doorId));
        door.health = rule.health;
        door.barricade = rule.barricade();
        door.hidden = rule.secret();
        w.doors.push_back(door);
    }
    w.actionPoints = level.actionPoints;
    w.heroParties = level.heroParties;
    w.variables = level.variables;
    w.scriptData.parse(level.triggers);
    w.levelTrigger = level.triggerId;

    w.rebuildRooms(defs);
    return true;
}


void World::rebuildRooms(const data::GameDefinitions& defs) {
    World& w = *this;
    std::vector<Room> old = std::move(w.rooms);
    std::vector<std::int32_t> oldIndex(w.tiles.size());
    for (std::size_t i = 0; i < w.tiles.size(); ++i) oldIndex[i] = w.tiles[i].roomIndex;
    w.rooms.clear();
    for (Tile& t : w.tiles) t.roomIndex = -1;
    // Rooms: 4-connected regions of one room terrain and one owner.
    std::array<std::uint16_t, 256> roomByTerrain{};
    for (const data::Definition& r : defs.rooms().all())
        roomByTerrain[r.raw[kRoomTerrainOffset]] = r.id;
    std::vector<std::int32_t> stack;
    for (int y = 0; y < w.height; ++y) {
        for (int x = 0; x < w.width; ++x) {
            Tile& start = w.tile(x, y);
            if (start.roomIndex >= 0 || roomByTerrain[start.terrain] == 0) continue;
            Room room;
            room.definition = roomByTerrain[start.terrain];
            room.terrain = start.terrain;
            room.owner = start.owner;
            const std::int32_t index = static_cast<std::int32_t>(w.rooms.size());
            start.roomIndex = index;
            stack.assign(1, y * w.width + x);
            while (!stack.empty()) {
                const std::int32_t t = stack.back();
                stack.pop_back();
                room.tiles.push_back(t);
                const int tx = t % w.width, ty = t / w.width;
                const int nx[4] = {tx + 1, tx - 1, tx, tx}, ny[4] = {ty, ty, ty + 1, ty - 1};
                for (int k = 0; k < 4; ++k) {
                    if (!w.inside(nx[k], ny[k])) continue;
                    Tile& n = w.tile(nx[k], ny[k]);
                    if (n.roomIndex >= 0 || n.terrain != room.terrain || n.owner != room.owner) continue;
                    n.roomIndex = index;
                    stack.push_back(ny[k] * w.width + nx[k]);
                }
            }
            // Keep the timers of the old room this one grew from (same kind and owner).
            if (const std::int32_t o = oldIndex[room.tiles.front()]; o >= 0 && old[o].definition == room.definition &&
                                                                     old[o].owner == room.owner) {
                room.nextSpawn = old[o].nextSpawn;
                room.spawned = old[o].spawned;
                room.decomposed = old[o].decomposed;
                room.captureDamage = old[o].captureDamage;
                room.portalAttempt = old[o].portalAttempt;
                room.portalArrivals = old[o].portalArrivals;
                room.offerings = old[o].offerings;
                room.open = old[o].open;
                room.rigged = old[o].rigged;
                room.takings = old[o].takings;
                room.discoUntil = old[o].discoUntil;
                room.nextFirework = old[o].nextFirework;
                room.doorOpenedAt = old[o].doorOpenedAt;
                room.doorClosedAt = old[o].doorClosedAt;
                room.doorImpAt = old[o].doorImpAt;
            }
            // The spark goes on where it was if its tile is still this room's, else from the
            // first tile's west side (resetSparkSlab 0x4E7CA0; NATIVE POLICY on a room that changed).
            for (const std::int32_t t : room.tiles)
                if (const std::int32_t o = oldIndex[t]; o >= 0 && old[o].spark.tile == t && old[o].owner == room.owner) { room.spark = old[o].spark; break; }
            if (room.spark.tile < 0) room.spark = {room.tiles.front(), 3, 0};
            w.rooms.push_back(std::move(room));
        }
    }
    // A Dungeon Heart's inner 3x3 (offsets 1..3 from its top-left, CRoom
    // 0x4DA150): off the walk graph and refused to drops.
    for (Tile& t : w.tiles) t.heartCore = false;
    const data::Definition* heart = defs.rooms().findByName("Dungeon Heart");
    for (const Room& r : w.rooms) {
        if (heart == nullptr || r.definition != heart->id || r.tiles.empty()) continue;
        int x0 = w.width, y0 = w.height;
        for (const std::int32_t t : r.tiles) { x0 = std::min(x0, t % w.width); y0 = std::min(y0, t / w.width); }
        for (const std::int32_t t : r.tiles) {
            const int dx = t % w.width - x0, dy = t / w.width - y0;
            if (dx >= 1 && dx <= 3 && dy >= 1 && dy <= 3) w.tiles[std::size_t(t)].heartCore = true;
        }
    }
}

}  // namespace dk2::game
