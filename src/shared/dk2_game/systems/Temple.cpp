// Temple sacrifices and the Combat Pit, as DKII-DX.exe runs them:
//   sacrifice  a creature dropped on a Temple's pool (0x472930) is gone, no
//              body; a physical object (0x49F600) or a keeper spell
//              (0x5133FD) goes into the same recipe queue;
//              the room keeps the last three offerings; recipes (Variable
//              kind 43, GlobalVariables + level) are tried in order and the
//              first whose items equal the newest offerings, oldest first,
//              wins (0x4F1660): a creature of the matched creatures' mean
//              level, an object (neutral), gold or mana, and the offerings
//              are cleared (0x4F1780); no match keeps them;
//   pit        a creature dropped on a Combat Pit's arena fights there
//              (flag 0x8000, 0x457A70): only other fighters in that pit,
//              whoever owns them (0x4D8100); it takes PIT_PERCENTAGE_DAMAGE_
//              TAKEN_OF_NORMAL_COMBAT % of damage (0x4B2ED4), never flees,
//              gains no experience at COMBAT_PIT_MAX_EXPERIENCE_LEVEL and
//              leaves the pit there (0x457B40); alone it wanders the arena
//              angry at no work and never leaves by itself; the victor's anger
//              falls by MODIFY_ANGER_OF_COMBAT_PIT_VICTOR (0x457CF0,
//              systems/Combat.cpp). The pit's kill chance, solitary anger and
//              melee modifier variables (148, 133, 225) are never read.
// NATIVE POLICY: the pool and the arena are the rooms' interior tiles (the
// original has separate height/marked-tile tests); reward creatures are
// spawned at the given level, not levelled up one by one. Special boxes are
// ordinary neutral reward objects and use systems/Specials.cpp when clicked.
#include "dk2_game/systems/EconomySystems.h"
#include "dk2_game/systems/RoomsSystems.h"

#include <algorithm>
#include <cmath>

namespace dk2::game {
namespace {

bool interior(const World& w, int x, int y) {
    if (!w.inside(x, y) || w.tile(x, y).roomIndex < 0) return false;
    const std::int32_t room = w.tile(x, y).roomIndex;
    for (int dy = -1; dy <= 1; ++dy)
        for (int dx = -1; dx <= 1; ++dx)
            if (!w.inside(x + dx, y + dy) || w.tile(x + dx, y + dy).roomIndex != room) return false;
    return true;
}

bool roomOfKind(const SystemContext& ctx, int x, int y, std::uint16_t kind, PlayerId owner) {
    const World& w = ctx.world;
    if (kind == 0 || !w.inside(x, y) || w.tile(x, y).roomIndex < 0) return false;
    const Room& r = w.rooms[w.tile(x, y).roomIndex];
    return ctx.balance.isRoom(r.definition, kind) && r.owner == owner;
}

void reward(SystemContext& ctx, PlayerId keeper, const data::SacrificeRecipe& recipe, int level, int x, int y) {
    World& w = ctx.world;
    switch (recipe.reward) {
    case 1:
        w.spawnCreature(static_cast<std::uint16_t>(recipe.value), keeper, std::clamp(level, 1, 10), x, y);
        break;
    case 2: {
        Object o;
        o.id = w.newId();
        o.definition = static_cast<std::uint16_t>(recipe.value);
        o.owner = kNeutralPlayer;
        o.position = World::tileCenter(x, y);
        for (const auto& [id, r] : ctx.balance.traps)  // a trap or door crate
            if (r.crateObject == o.definition) o.crate = {true, std::uint8_t(DefenceKind::Trap), id};
        for (const auto& [id, r] : ctx.balance.doors)
            if (r.crateObject == o.definition) o.crate = {true, std::uint8_t(DefenceKind::Door), id};
        w.objects.push_back(o);
        break;
    }
    case 3: storeGold(ctx, keeper, recipe.value); break;
    case 4:
        if (Player* p = w.player(keeper)) p->mana = std::min<std::int64_t>(p->mana + recipe.value, ctx.balance.maxMana);
        break;
    default: break;
    }
    w.script.events.push_back({data::TriggerAction::Information, 0x47, recipe.speech, 0});  // message 0x47
}

void offer(SystemContext& ctx, PlayerId keeper, int x, int y, Room::Offering o) {
    World& w = ctx.world;
    Room& room = w.rooms[w.tile(x, y).roomIndex];
    room.offerings.push_back(o);
    if (room.offerings.size() > 3) room.offerings.erase(room.offerings.begin());
    for (const data::SacrificeRecipe& r : ctx.balance.variables.sacrifices()) {
        if (r.count > room.offerings.size()) continue;
        const std::size_t first = room.offerings.size() - r.count;
        bool match = true;
        int levels = 0, creatures = 0;
        for (std::size_t i = 0; i < r.count && match; ++i) {
            const Room::Offering& got = room.offerings[first + i];
            match = got.kind == r.kinds[i] && got.id == r.ids[i];
            if (got.kind == 1) { levels += got.level; ++creatures; }
        }
        if (!match) continue;
        room.offerings.clear();
        // Original 0x4F1780 gets a position from the room, not the offering.
        // Use the nearest pool tile to the room centroid (an irregular room
        // may have no pool tile at its centroid).
        std::int64_t sx = 0, sy = 0, best = INT64_MAX;
        for (const int t : room.tiles) { sx += t % w.width; sy += t / w.width; }
        const auto n = std::int64_t(room.tiles.size());
        for (const int t : room.tiles) {
            const int tx = t % w.width, ty = t / w.width;
            if (!interior(w, tx, ty)) continue;
            const auto dx = tx - sx / n, dy = ty - sy / n, d = dx * dx + dy * dy;
            if (d < best) { best = d; x = tx; y = ty; }
        }
        reward(ctx, keeper, r, creatures > 0 ? levels / creatures : 1, x, y);
        return;
    }
}

}  // namespace

bool templePool(const SystemContext& ctx, PlayerId keeper, int x, int y) {
    return roomOfKind(ctx, x, y, ctx.balance.templeRoom, keeper) && interior(ctx.world, x, y);
}

bool pitArena(const SystemContext& ctx, PlayerId keeper, int x, int y) {
    return roomOfKind(ctx, x, y, ctx.balance.combatPitRoom, keeper) && interior(ctx.world, x, y);
}

bool seatPitSpectator(SystemContext& ctx, Creature& c, int x, int y) {
    World& w = ctx.world;
    if (!roomOfKind(ctx, x, y, ctx.balance.combatPitRoom, c.owner) || interior(w, x, y)) return false;
    const int room = w.tile(x, y).roomIndex, tile = y * w.width + x;
    const auto& r = w.rooms[room];
    const auto atTile = [&](const Creature& other) { return other.position.x / kTile == x && other.position.y / kTile == y; };
    if (std::any_of(w.creatures.begin(), w.creatures.end(), atTile)) return false;
    Fixed3 centre{};
    for (const int t : r.tiles) {
        centre.x += t % w.width;
        centre.y += t / w.width;
    }
    c.motion.heading = det::atan2(double(centre.y) / r.tiles.size() - y, double(centre.x) / r.tiles.size() - x);
    c.motion.path.clear();
    c.motion.activity = Activity::Idle;
    c.job = Job{JobKind::Cheer, tile, -1, w.tick + 4 * kTicksPerSecond};
    c.job.atSpot = w.rng.range(0, 99) <= 30;  // 0x46 instead of 0x45; native uses Happy instead of Idle
    return true;
}

void sacrifice(SystemContext& ctx, PlayerId keeper, const Creature& c, int x, int y) {
    offer(ctx, keeper, x, y, {1, static_cast<std::uint8_t>(c.definition), c.level});
}

void sacrificeObject(SystemContext& ctx, PlayerId keeper, const Object& o, int x, int y) {
    offer(ctx, keeper, x, y, {2, static_cast<std::uint8_t>(o.definition), 0});
}

void offerSpell(SystemContext& ctx, PlayerId keeper, std::uint8_t spell, int x, int y) {
    offer(ctx, keeper, x, y, {3, spell, 0});
}

void runCombatPits(SystemContext& ctx) {
    World& w = ctx.world;
    if (!beginsTurn(w.tick, ctx.balance.workPeriodTicks)) return;
    for (Creature& c : w.creatures) {
        if (c.job.kind == JobKind::Cheer) {
            const int x = c.position.x / kTile, y = c.position.y / kTile;
            const int room = w.inside(x, y) ? w.tile(x, y).roomIndex : -1;
            if (!roomOfKind(ctx, x, y, ctx.balance.combatPitRoom, c.owner) || c.job.tile != y * w.width + x) {
                c.job = {};
                continue;
            }
            int fighters = 0;
            for (const Creature& other : w.creatures)
                fighters += other.pitTile >= 0 && other.life.health > 0 && w.tiles[other.pitTile].roomIndex == room;
            if (fighters >= 2) {
                c.job.nextWork = w.tick + 4 * kTicksPerSecond;
                const int anger = ctx.balance.variables.misc(data::Misc::MODIFY_ANGER_OF_PIT_SPECTATOR_PER_SECOND, -275);
                c.life.addAnger(Anger::Other, anger / 4);
            } else if (w.tick >= c.job.nextWork) c.job = {};
            continue;
        }
        if (c.pitTile < 0) continue;
        const int x = c.position.x / kTile, y = c.position.y / kTile;
        const bool inPit = w.inside(x, y) && w.tile(x, y).roomIndex >= 0 &&
                           w.tile(x, y).roomIndex == w.tiles[c.pitTile].roomIndex;
        // Out of the pit, or levelled to its cap in it (0x48B2E7): done with it (0x457A00). One dropped in
        // at the cap stays, looking for nobody (0x457B40).
        const bool capped = c.level >= ctx.balance.pitMaxLevel;
        if (!inPit || (capped && c.pitLevel < ctx.balance.pitMaxLevel) || c.life.health < 1) {
            if (c.life.health >= 1) c.pitTile = -1;
            continue;
        }
        bool opponent = false;
        for (const Creature& o : w.creatures)
            opponent |= !capped && o.id != c.id && o.pitTile >= 0 && o.life.health > 0 &&
                        w.tiles[o.pitTile].roomIndex == w.tiles[c.pitTile].roomIndex;
        if (opponent || c.job.kind == JobKind::Fight || c.motion.activity == Activity::Walking) continue;
        // Nobody to fight: angry at no work (Creatures.kwd 0xF2E / 4, at least 1, on General and NoWork), it
        // walks to a random spot of the arena, and again; it never leaves by itself (0x457B40).
        const std::int32_t anger = ctx.statsOf(c).angerNoWork / 4;
        const std::int32_t step = anger != 0 ? anger : (ctx.statsOf(c).angerNoWork < 0 ? -1 : 1);
        c.life.addAnger(Anger::General, step);
        c.life.addAnger(Anger::NoWork, step);
        const std::vector<std::int32_t>& tiles = w.rooms[std::size_t(w.tiles[c.pitTile].roomIndex)].tiles;
        const std::int32_t to = tiles[w.rng.below(std::uint32_t(tiles.size()))];
        if (pitArena(ctx, c.owner, to % w.width, to / w.width) && to != y * w.width + x &&
            ctx.paths.find(w, x, y, to % w.width, to / w.width, c.owner, c.motion.path, 400, ctx.statsOf(c).flags)) {
            c.motion.next = 0;
            c.motion.activity = Activity::Walking;
        }
    }
}

}  // namespace dk2::game
