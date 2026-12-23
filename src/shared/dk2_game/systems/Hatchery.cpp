// Hatcheries breed chickens (food objects), one per tile at most.
//
// Timing as OpenKeeper reads the original (ChickenSpawnSystem, DKII.EXE
// 0x4DE0E0): a new hatchery waits CHICKEN_GENERATION_TIME_PER_HATCHERY seconds
// for its first chicken; after that 15/13/12 s for 1-3/4-6/7-9 tiles, then
// 21 - tiles (at least 4) and 3 s from 20 tiles. A full hatchery waits for room.
//
// Chickens follow the original's object states (DKII.EXE, dispatcher 0x49EED0,
// one step per original turn): Wander (0x4A1F30) picks one of the four
// neighbouring tiles of its own hatchery at random (else its own tile) and a
// random point in it, kept 0x500 from sides that leave the room; Move
// (0x49F880/0x49FA50) first turns in place by at most 45 degrees a turn, then
// walks straight at the Objects.kwd speed; Peck (0x4A24A0) pecks 8 + rand(16)
// turns, turning +-45 degrees every 4th turn, then wanders again. A chicken a
// creature picked stands scared for 32 turns (0x463500).
// Hatcheries lay eggs (Objects.kwd 47, spawner 0x4de620) on a random tile,
// +-0x400 off its centre; an egg hatches (state 0x20, 0x4a1cf0) into a
// chicken of its owner: wandering on its owner's hatchery, else loose. A loose
// chicken (state 0xa, 0x4a26d0) walks its owner's open ground tile by tile,
// a room only when three other tries failed, to a random point 0x555 in, and
// is gone when its keeper is beaten. A sold hatchery's chickens go loose.
// A full hatchery lays at a random coop instead, while its keeper has fewer than
// MAX_FREE_RANGE_CHICKENS_PER_PLAYER loose chickens; that egg hatches loose (0x4de620).
// NATIVE POLICY: an egg takes kHatchSeconds (the original plays its hatch
// animations); a loose chicken is one off its keeper's hatcheries (the original:
// one in no hatchery's list).
#include "dk2_game/RoomFurniture.h"
#include "dk2_game/systems/RoomsSystems.h"

#include <algorithm>
#include <cmath>

namespace dk2::game {

int chickenCooldownSeconds(int tiles) {
    static constexpr int kSmall[3] = {15, 13, 12};
    if (tiles < 1 || tiles >= 20) return 3;
    if (tiles <= 9) return kSmall[(tiles - 1) / 3];
    return std::max(4, 21 - tiles);
}

namespace {

constexpr std::size_t kObjectSpeed = 0x338;   // Objects.kwd: speed, units per second
constexpr std::uint64_t kHatchSeconds = 2;
constexpr float kTurnPerTurn = 3.14159265f / 4;  // maxAngle 256 of 2048 (def +0x102)

bool ownHatchery(const SystemContext& ctx, const Object& o, int x, int y) {
    const World& w = ctx.world;
    if (!w.inside(x, y) || w.tile(x, y).roomIndex < 0) return false;
    const Room& r = w.rooms[static_cast<std::size_t>(w.tile(x, y).roomIndex)];
    return ctx.balance.kindOf(r.definition) == ctx.balance.hatcheryRoom && r.owner == o.owner;
}

void startPeck(World& w, std::uint32_t turn, Object& o) {
    o.state = Object::State::Peck;
    o.timer = static_cast<std::int32_t>((8 + w.rng.below(16)) * turn);
}

// A possessed chicken goes where its keeper steers it, at its own speed,
// stopped by solid ground (as a possessed creature, systems/Movement.cpp).
void steerChicken(SystemContext& ctx, std::int32_t speed, Object& o) {
    World& w = ctx.world;
    if (o.steer.forward == 0 && o.steer.side == 0) return;
    const double h = o.heading, f = o.steer.forward / 1000.0, s = o.steer.side / 1000.0;
    const std::int32_t nx = o.position.x + std::int32_t(std::lround((det::cos(h) * f - det::sin(h) * s) * speed));
    const std::int32_t ny = o.position.y + std::int32_t(std::lround((det::sin(h) * f + det::cos(h) * s) * speed));
    const auto open = [&](std::int32_t x, std::int32_t y) {
        return w.inside(x / kTile, y / kTile) && !ctx.rules[w.tile(x / kTile, y / kTile).terrain].solid;
    };
    if (open(nx, o.position.y)) o.position.x = nx;
    if (open(o.position.x, ny)) o.position.y = ny;
}

void chicken(SystemContext& ctx, std::int32_t speed, Object& o) {
    World& w = ctx.world;
    if (o.possessed) { steerChicken(ctx, speed, o); return; }
    const std::uint32_t turn = turnPeriod(ctx.balance.workPeriodTicks);
    const int tx = o.position.x / kTile, ty = o.position.y / kTile;
    switch (o.state) {
    case Object::State::Move: {
        const std::int32_t dx = o.target.x - o.position.x, dy = o.target.y - o.position.y;
        const double dist = std::sqrt(double(dx) * dx + double(dy) * dy);
        const float want = static_cast<float>(det::atan2(dy, dx));
        float diff = std::remainder(want - o.heading, 2 * 3.14159265f);
        const float step = kTurnPerTurn / float(turn);
        if (dist > 0 && std::abs(diff) > step) {  // turn in place first
            o.heading += diff > 0 ? step : -step;
            return;
        }
        if (dist > 0) o.heading = want;
        if (dist <= speed) {
            o.position.x = o.target.x;
            o.position.y = o.target.y;
            startPeck(w, turn, o);
            return;
        }
        o.position.x += static_cast<std::int32_t>(dx * speed / dist);
        o.position.y += static_cast<std::int32_t>(dy * speed / dist);
        return;
    }
    case Object::State::Peck:
        if (o.timer > 0) {
            if (!o.reserved && o.timer % static_cast<std::int32_t>(4 * turn) == 0)
                o.heading += w.rng.below(2) ? kTurnPerTurn : -kTurnPerTurn;
            --o.timer;
            return;
        }
        o.reserved = false;
        o.state = Object::State::Wander;
        return;
    case Object::State::Loose: {  // off its hatchery: one of the four neighbours of its owner's open ground
        if (ownHatchery(ctx, o, tx, ty)) { o.state = Object::State::Wander; return; }
        static constexpr int kDx[4] = {0, 1, 0, -1}, kDy[4] = {-1, 0, 1, 0};
        const std::uint32_t r = w.rng.below(4);
        for (std::uint32_t i = 0; i < 4; ++i) {
            const int nx = tx + kDx[(r + i) & 3], ny = ty + kDy[(r + i) & 3];
            if (!w.inside(nx, ny) || ctx.rules[w.tile(nx, ny).terrain].solid || w.tile(nx, ny).owner != o.owner) continue;
            if (w.tile(nx, ny).roomIndex >= 0 && i < 3) continue;  // rooms only on the last try
            o.target.x = nx * kTile + 0x555 + std::int32_t(w.rng.below(0x555));
            o.target.y = ny * kTile + 0x555 + std::int32_t(w.rng.below(0x555));
            o.state = Object::State::Move;
            return;
        }
        startPeck(w, turn, o);
        return;
    }
    case Object::State::Hatch:
        return;  // eggs: runHatcheries
    case Object::State::Wander:
    case Object::State::None: {
        if (!ownHatchery(ctx, o, tx, ty)) { o.state = Object::State::Loose; return; }
        static constexpr int kDx[4] = {0, 1, 0, -1}, kDy[4] = {-1, 0, 1, 0};
        int nx = tx, ny = ty;
        const std::uint32_t r = w.rng.below(4);
        for (std::uint32_t i = 0; i < 4; ++i) {
            const int d = static_cast<int>((r + i) & 3);
            if (ownHatchery(ctx, o, tx + kDx[d], ty + kDy[d])) { nx = tx + kDx[d]; ny = ty + kDy[d]; break; }
        }
        const auto coord = [&](int t, bool lowOpen, bool highOpen) {
            const std::int32_t lo = lowOpen ? 0x100 : 0x500, hi = highOpen ? 0xF00 : 0xB00;
            return t * kTile + lo + static_cast<std::int32_t>(w.rng.below(static_cast<std::uint32_t>(hi - lo)));
        };
        o.target.x = coord(nx, ownHatchery(ctx, o, nx - 1, ny), ownHatchery(ctx, o, nx + 1, ny));
        o.target.y = coord(ny, ownHatchery(ctx, o, nx, ny - 1), ownHatchery(ctx, o, nx, ny + 1));
        o.state = Object::State::Move;
        return;
    }
    default: return;  // non-chicken state
    }
}

}  // namespace

void runHatcheries(SystemContext& ctx) {
    World& w = ctx.world;
    if (ctx.balance.chickenObject == 0 || ctx.balance.hatcheryRoom == 0 || ctx.balance.ids.egg == kNoDefinition) return;
    if (const data::Definition* def = ctx.defs.objects().find(ctx.balance.chickenObject);
        def != nullptr && def->raw.size() >= kObjectSpeed + 4) {
        const std::int32_t speed = std::max(1, data::les32(def->raw.data() + kObjectSpeed) / kTicksPerSecond);
        for (Object& o : w.objects)
            if (o.definition == ctx.balance.chickenObject) chicken(ctx, speed, o);
    }
    // Eggs hatch; chickens of a beaten keeper are gone.
    std::vector<Object> hatched;
    for (Object& o : w.objects) {
        if (o.definition != ctx.balance.ids.egg || w.tick < std::uint64_t(o.timer)) continue;
        Object c;
        c.id = w.newId();
        c.definition = ctx.balance.chickenObject;
        c.owner = o.owner;
        c.position = o.position;
        c.heading = float(w.rng.below(628)) / 100.0f;
        c.state = o.state != Object::State::Loose && ownHatchery(ctx, c, o.position.x / kTile, o.position.y / kTile)
                      ? Object::State::Wander : Object::State::Loose;
        hatched.push_back(c);
        w.addEffect(recordEffect(ctx.defs.rooms().find(ctx.balance.hatcheryRoom), 898), c.position, c.owner);  // hatching
        o.definition = 0;  // the shell: removed below
    }
    w.objects.erase(std::remove_if(w.objects.begin(), w.objects.end(), [&](const Object& o) {
                        if (o.definition == kNoDefinition && o.gold == 0 && !o.crate.is) return true;
                        if (o.definition != ctx.balance.chickenObject) return false;
                        const Player* p = w.player(o.owner);
                        return p != nullptr && !p->playing();
                    }),
                    w.objects.end());
    w.objects.insert(w.objects.end(), hatched.begin(), hatched.end());
    for (std::size_t ri = 0; ri < w.rooms.size(); ++ri) {
        Room& room = w.rooms[ri];
        if (ctx.balance.kindOf(room.definition) != ctx.balance.hatcheryRoom || room.owner < kFirstKeeper) continue;
        if (room.nextSpawn == 0)
            room.nextSpawn = w.tick + static_cast<std::uint64_t>(std::max(ctx.balance.firstChickenSeconds, 1)) * kTicksPerSecond;
        if (w.tick < room.nextSpawn) continue;
        // At most one chicken per tile: they wander, so count them, and put
        // the new one on a tile none stands on (any tile if all are walked on).
        std::vector<std::int32_t> free;
        std::size_t inRoom = 0;
        for (const std::int32_t t : room.tiles) {
            const std::size_t here = static_cast<std::size_t>(std::count_if(w.objects.begin(), w.objects.end(), [&](const Object& o) {
                return o.definition == ctx.balance.chickenObject && (o.position.y / kTile) * w.width + o.position.x / kTile == t;
            }));
            inRoom += here;
            if (here == 0) free.push_back(t);
        }
        Object egg;  // an egg, near the tile's centre (0x4de620)
        egg.id = w.newId();
        egg.definition = ctx.balance.ids.egg;
        egg.owner = room.owner;
        if (inRoom >= room.tiles.size()) {
            // Full: at one of its coops, while its keeper has fewer loose chickens than
            // MAX_FREE_RANGE_CHICKENS_PER_PLAYER; what hatches there goes loose (state Loose on the egg).
            const std::int64_t loose = std::count_if(w.objects.begin(), w.objects.end(), [&](const Object& o) {
                return o.definition == ctx.balance.chickenObject && o.owner == room.owner &&
                       !ownHatchery(ctx, o, o.position.x / kTile, o.position.y / kTile);
            });
            const data::Definition* def = ctx.defs.rooms().find(room.definition);
            std::vector<RoomObject> coops = def ? roomObjects(w, ctx.rules, *def, room) : std::vector<RoomObject>{};
            if (coops.empty() || loose >= ctx.balance.variables.misc(data::Misc::MAX_FREE_RANGE_CHICKENS_PER_PLAYER, 12)) continue;
            const RoomObject& coop = coops[w.rng.below(static_cast<std::uint32_t>(coops.size()))];
            egg.position = {std::int32_t(coop.x * kTile), std::int32_t(coop.y * kTile), 0};
            egg.state = Object::State::Loose;
        } else {
            if (free.empty()) free = room.tiles;
            const std::int32_t t = free[w.rng.below(static_cast<std::uint32_t>(free.size()))];
            egg.position = World::tileCenter(t % w.width, t / w.width);
            egg.position.x += std::int32_t(w.rng.below(0x800)) - 0x400;
            egg.position.y += std::int32_t(w.rng.below(0x800)) - 0x400;
            egg.state = Object::State::Hatch;
        }
        egg.timer = std::int32_t(w.tick + kHatchSeconds * kTicksPerSecond);
        w.objects.push_back(egg);
        room.spawned = true;
        room.nextSpawn = w.tick + static_cast<std::uint64_t>(chickenCooldownSeconds(static_cast<int>(room.tiles.size()))) * kTicksPerSecond;
    }
}

}  // namespace dk2::game
