// Keeper creatures with nothing to do, as the original idles them (state 3 0x477680 / 0x4776C0, wander
// state 0x57 0x4808E0, picker 0x480A00): after each hop a quarter wander on at once, half play idle 1
// once, a quarter idle 2, then wander; there is no rest and no lair idling. A hop goes to a tile of a
// square ring 4..7 tiles off (the first that will do from a random start to the ring's end, then one
// tile nearer, down to 1): its own ground, not solid, not a heart's core; one time in eight to a tile
// of the last of its keeper's rooms that takes strollers (types 1, 2, 4, 6, 7, 9..16, 26).
// NATIVE POLICY: an idle animation lasts kFidgetSeconds (the original waits for the animation's end,
// which the simulation does not know); obstacle objects (flag 0x4000) are not tested; the arrival
// point is the tile's centre (the original picks one of nine points in it). Heroes have their own jobs
// (systems/Heroes.cpp); neutral creatures wait in place.
#include "dk2_game/systems/CreaturesSystems.h"
#include "dk2_jobs/JobPool.h"

#include <cstddef>
#include <vector>

namespace dk2::game {
namespace {

constexpr std::uint64_t kFidgetSeconds = 3;

bool strollRoom(std::uint16_t d) { return d == 1 || d == 2 || d == 4 || d == 6 || d == 7 || (d >= 9 && d <= 16) || d == 26; }

// Where its next hop goes, -1 nowhere.
std::int32_t hopTarget(SystemContext& ctx, const Creature& c) {
    World& w = ctx.world;
    const int cx = c.position.x / kTile, cy = c.position.y / kTile;
    const auto good = [&](int x, int y) {
        if (!w.inside(x, y)) return false;
        const Tile& t = w.tile(x, y);
        return t.owner == c.owner && !ctx.rules[t.terrain].solid && !t.heartCore;
    };
    if (w.rng.below(8) == 0) {
        const Room* room = nullptr;
        for (const Room& r : w.rooms) if (r.owner == c.owner && !r.tiles.empty() && strollRoom(r.definition)) room = &r;
        if (room != nullptr) {
            const std::int32_t t = room->tiles[w.rng.below(std::uint32_t(room->tiles.size()))];
            if (good(t % w.width, t / w.width)) return t;
        }
    }
    for (int r = 4 + int(w.rng.below(4)); r >= 1; --r)
        for (int i = int(w.rng.below(std::uint32_t(8 * r))); i < 8 * r; ++i) {  // top, right, bottom, left; no wrap
            const int side = i / (2 * r), k = i % (2 * r);
            const int x = side == 0 ? cx - r + k : side == 1 ? cx + r : side == 2 ? cx - r + 1 + k : cx - r;
            const int y = side == 0 ? cy - r : side == 1 ? cy - r + k : side == 2 ? cy + r : cy - r + 1 + k;
            if (good(x, y)) return y * w.width + x;
        }
    return -1;
}

}  // namespace

void runWander(SystemContext& ctx) {
    World& w = ctx.world;
    struct Hop { Creature* creature; std::int32_t to; bool found; };
    std::vector<Hop> hops;
    for (Creature& c : w.creatures) {
        CreatureMotion& m = c.motion;
        if (m.activity != Activity::Idle || c.job.kind != JobKind::None || c.hero || c.owner < kFirstKeeper || c.life.health < 1 ||
            c.helpless(w.tick) || c.carriedBy != 0 || c.pitTile >= 0 || c.captive.place != Creature::Captivity::Place::None) {
            if (m.fidget != CreatureMotion::Hop || m.activity != Activity::Walking) m.fidget = CreatureMotion::Still;
            continue;
        }
        // Workers run before wander. A released job is due for dispatch next tick;
        // only start an idle walk once the worker dispatcher actually deferred it.
        if (isWorker(ctx, c) && c.job.nextWork <= w.tick) continue;
        // A hop's arrival is not rested after; anything else waits its time out.
        if (m.fidget != CreatureMotion::Hop && w.tick < m.idleUntil) continue;
        if (m.fidget == CreatureMotion::Hop) {  // just arrived: wander on, or an idle animation first
            const std::uint32_t r = isWorker(ctx, c) ? 0 : w.rng.below(100);  // a worker's idle (state 0xC) only wanders
            m.fidget = r < 25 ? CreatureMotion::Still : r < 75 ? CreatureMotion::Idle1 : CreatureMotion::Idle2;
            if (m.fidget != CreatureMotion::Still) {
                m.idleUntil = w.tick + kFidgetSeconds * kTicksPerSecond;
                continue;
            }
        }
        m.fidget = CreatureMotion::Still;
        const std::int32_t to = hopTarget(ctx, c);
        const int cx = c.position.x / kTile, cy = c.position.y / kTile;
        if (to >= 0 && to != cy * w.width + cx) hops.push_back({&c, to, false});
        else m.idleUntil = w.tick + kTicksPerSecond;
    }
    // The ways there, side by side: where each hops to (and the dice it took) is settled above, one
    // creature after another; a way is a matter of the tiles and doors alone and goes into the
    // creature's own path - a crowd let loose at once is a thousand searches in one tick. A few are
    // searched here with the simulation's own finder, as before.
    const auto search = [&](Pathfinder& paths, Hop& h) {
        Creature& c = *h.creature;
        h.found = paths.find(w, c.position.x / kTile, c.position.y / kTile, h.to % w.width, h.to / w.width, c.owner, c.motion.path, 400,
                             ctx.statsOf(c).flags);
    };
    constexpr std::size_t kGrain = 64;
    if (hops.size() <= kGrain) {
        for (Hop& h : hops) search(ctx.paths, h);
    } else {
        jobs::pool().forEach(hops.size(), kGrain, [&](std::size_t begin, std::size_t end) {
            Pathfinder paths(ctx.rules);  // a chunk's own: a finder's working arrays are one search's at a time
            for (std::size_t i = begin; i < end; ++i) search(paths, hops[i]);
        });
    }
    for (const Hop& h : hops) {  // and taken up in the creatures' order
        CreatureMotion& m = h.creature->motion;
        if (h.found) {
            m.next = 0;
            m.activity = Activity::Walking;
            m.fidget = CreatureMotion::Hop;
        } else {
            m.idleUntil = w.tick + kTicksPerSecond;
        }
    }
}

}  // namespace dk2::game
