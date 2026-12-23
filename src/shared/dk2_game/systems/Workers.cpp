// Workers (imps): dig tiles their keeper tagged, claim unowned ground next to
// their territory, and carry mined gold to the nearest store (Treasury or Dungeon Heart).
//
// Rules come from data: tile health, transitions (destroyedType,
// maxHealthType), gold in a tile and solidity from Terrain.kwd; cargo limit
// from Creatures.kwd; work amounts and period from Balance (level variables).
// Reinforcing and repairing walls follow the original (0x453DC0 CanReinforce,
// 0x46AEA0 stand, 0x497960/0x497AC0 work steps): the lowest-priority jobs.
// Reinforcement takes one imp per wall face; an ordinary hand drop requests
// the two-tile search (0x46402C, 0x469240). Another player's floor next to the keeper's
// ground is attacked (ATTACK_TILE_HEALTH) into nobody's bare ground, which
// the same imp then claims; walls left without their owner's ground revert
// to their destroyedType, neutral (0x455030). Another player's room is worn
// down as one (CONVERT_ROOM_HEALTH against startingHealth x its size) and
// changes hands whole.
// Job choice follows the original dispatcher 0x463DF0 (findWork below).
#include "dk2_game/systems/CombatSystems.h"
#include "dk2_game/systems/CreaturesSystems.h"
#include "dk2_game/systems/EconomySystems.h"
#include "dk2_game/systems/LevelSystems.h"
#include "dk2_game/systems/PlayerSystems.h"
#include "dk2_game/systems/RoomsSystems.h"
#include "dk2_game/WorkerTrace.h"

#include <algorithm>
#include <climits>
#include <cstdio>
#include <cmath>
#include <cstdlib>
#include <functional>
#include <initializer_list>

namespace dk2::game {
namespace {


int tx(const World& w, std::int32_t t) { return t % w.width; }
int ty(const World& w, std::int32_t t) { return t / w.width; }

// Who has a job on which tile, for reservedByOther - asked for every tile a searching worker looks at, and
// a look through every creature each time. (Measured, 200 imps among 1000 creatures: a few hundredths of the
// workers' tick - their searches' cost is the look over the map's tiles and the ways found, not this.) Made
// when runWorkers begins: each creature with a job, under its job's tile; kept as the workers take jobs in
// it (noteJob). An entry is a hint only - the creature's job is read as it is now - so one that has
// stopped or changed costs a look and nothing else. The same answers: DK2_CHECK_RESERVED=1 asks both ways
// and stops on a difference.
struct Reservations {
    bool on = false;
    std::vector<std::vector<std::uint32_t>> byTile;  // a tile: the creatures (their places in World::creatures) that had or took a job there
    std::vector<std::int32_t> used;                  // the tiles with any, to empty them again
};
Reservations reservations;

void noteJob(const World& w, const Creature& c) {
    if (!reservations.on || c.job.kind == JobKind::None || c.job.tile < 0 || std::size_t(c.job.tile) >= reservations.byTile.size()) return;
    std::vector<std::uint32_t>& at = reservations.byTile[std::size_t(c.job.tile)];
    if (at.empty()) reservations.used.push_back(c.job.tile);
    at.push_back(std::uint32_t(&c - w.creatures.data()));
}

bool reservedByLooking(const World& w, const Creature& self, JobKind kind, std::int32_t tile) {
    for (const Creature& c : w.creatures)
        if (c.id != self.id && c.owner == self.owner && c.job.kind == kind && c.job.tile == tile) return true;
    return false;
}

bool reservedByOther(const World& w, const Creature& self, JobKind kind, std::int32_t tile) {
    if (!reservations.on || tile < 0 || std::size_t(tile) >= reservations.byTile.size()) return reservedByLooking(w, self, kind, tile);
    bool reserved = false;
    for (const std::uint32_t i : reservations.byTile[std::size_t(tile)]) {
        if (i >= w.creatures.size()) continue;
        const Creature& c = w.creatures[i];
        if (c.id != self.id && c.owner == self.owner && c.job.kind == kind && c.job.tile == tile) { reserved = true; break; }
    }
    static const bool kCheck = std::getenv("DK2_CHECK_RESERVED") != nullptr;
    if (kCheck && reserved != reservedByLooking(w, self, kind, tile)) {
        std::fprintf(stderr, "reservedByOther(creature %u, job %d, tile %d) at tick %llu: %d by the tiles' lists, %d by looking at all\n", unsigned(self.id), int(kind),
                     int(tile), static_cast<unsigned long long>(w.tick), int(reserved), int(!reserved));
        std::abort();
    }
    return reserved;
}

// A worker's decision into the tick's trace, when one is asked for (WorkerTrace.h).
void note(const SystemContext& ctx, const Creature& c, WorkerEvent event, JobKind kind = JobKind::None, std::int32_t tile = -1,
          std::int32_t stand = -1, EntityId other = 0, int rank = -1, int of = 0) {
    WorkerTrace* t = ctx.workerTrace;
    if (t != nullptr && t->wants(c.id))  // one that lost its spot was not searching: no step of its own
        t->entries.push_back({c.id, event, event == WorkerEvent::LostSlot ? "" : t->step, kind, tile, stand, rank, of, other});
}

template <class V, class F> void eraseIf(V& v, F gone) { v.erase(std::remove_if(v.begin(), v.end(), gone), v.end()); }

void stop(Creature& c) {
    if (c.job.kind != JobKind::None) c.lastJob = c.job.kind;  // kept until the next job (worker +0x98)
    c.job = Job{};
    c.motion.activity = Activity::Idle;
    c.motion.path.clear();
    c.motion.next = 0;
}

// Sends `c` to `stand` for a job on `tile`; no assignment when unreachable.
bool assign(SystemContext& ctx, Creature& c, JobKind kind, std::int32_t tile, std::int32_t stand) {
    World& w = ctx.world;
    const int cx = c.position.x / kTile, cy = c.position.y / kTile;
    const bool atStand = cx == tx(w, stand) && cy == ty(w, stand);
    if (!atStand && !ctx.paths.find(w, cx, cy, tx(w, stand), ty(w, stand), c.owner, c.motion.path, 4000, ctx.statsOf(c).flags)) {
        c.job = Job{};
        return false;
    }
    c.job = Job{kind, tile, stand, w.tick};
    noteJob(w, c);
    c.motion.fidget = CreatureMotion::Still; // this assignment replaces any idle hop
    if (atStand) {
        c.motion.path.clear();
        c.motion.next = 0;
        c.motion.activity = Activity::Idle;
        return true;
    }
    if (moveSpells(ctx, c, stand)) return true;
    c.motion.next = 0;
    c.motion.activity = Activity::Walking;
    return true;
}

// One tile job a search can find: the test of a tile (setting where to
// stand) and whether imps share it (walls: they pick a free face).
using TilePick = std::function<bool(std::int32_t, std::int32_t&)>;
struct TileJob { JobKind kind; TilePick pick; bool shared = false; };

// Both the search and the work state exclude oversized loose piles strictly
// inside this third of a slab (0x46A175, 0x46A819, 0x4659EB).
bool goldBlocksSpot(const SystemContext& ctx, Fixed3 pos) {
    constexpr int third = 0x555;
    const auto lower = [](int p) {
        const int rem = p % kTile;
        return p - rem + (rem <= third ? 0 : rem < 2*third ? third : 2*third);
    };
    const int x = lower(pos.x), y = lower(pos.y);
    const auto limit = std::uint32_t(ctx.balance.variables.misc(data::Misc::MAX_GOLD_PILE_OUTSIDE_TREASURY, 2000));
    return std::any_of(ctx.world.objects.begin(), ctx.world.objects.end(), [&](const Object& o) {
        return !o.carriedBy && o.definition == ctx.balance.ids.gold && o.gold > 0 && std::uint32_t(o.gold) > limit &&
               x < o.position.x && o.position.x < x + third && y < o.position.y && o.position.y < y + third;
    });
}

// 0x4805F0 picks the first face towards the worker and the rotation direction.
// 0x46A550 tries three sub-tile positions on each routable face (0x698A80).
bool digSpot(SystemContext& ctx, Creature& c, int tile, bool take, bool local) {
    World& w = ctx.world;
    const int x = tx(w, tile), y = ty(w, tile);
    const bool fog = !w.exploredBy(tile, c.owner);
    const bool global = !local && !fog;
    const int prev = global && c.lastJob == JobKind::Dig ? c.lastMineTile : -1;
    const int dx = (prev >= 0 ? tx(w, prev) : c.position.x / kTile) - x;
    const int dy = (prev >= 0 ? ty(w, prev) : c.position.y / kTile) - y;
    const bool vertical = dx == 0 || std::abs(dy) > std::abs(dx);
    const int first = vertical ? (dy > 0 ? 2 : 0) : (dx > 0 ? 1 : 3);
    const int turn = dx && dy && (vertical ? (dx > 0) == (dy > 0) : (dx > 0) != (dy > 0)) ? -1 : 1;
    constexpr int xs[] = {0, 1, 0, -1}, ys[] = {-1, 0, 1, 0}, offsets[] = {682, 2047, 3412};
    const bool mine = !fog && ctx.rules[w.tiles[tile].terrain].mineable();
    const Fixed3 target = World::tileCenter(x, y);
    // Global search remembers the last replaceable slot, but prefers the
    // first empty one. Retry occupied slots in reverse order so a failed
    // route never cancels the old job or masks an earlier reachable slot.
    int visits = 4;
    for (int i = 0; i < visits; ++i) {
        const bool replacing = i >= 4;
        const int face = (first + (replacing ? 7-i : i) * turn + 4) % 4, sx = x + xs[face], sy = y + ys[face];
        if (!ctx.paths.walkable(w, sx, sy, c.owner)) continue;
        const int stand = sy * w.width + sx;
        for (int slot = 0; slot < 3; ++slot) {
            if (fog && slot != 1) continue; // unknown tag, list 11 (0x46CB80): middle slot only
            const int offset = offsets[replacing ? 2-slot : slot];
            Fixed3 spot{sx * kTile + (xs[face] ? offsets[1 - xs[face]] : offset), sy * kTile + (ys[face] ? offsets[1 - ys[face]] : offset), 0};
            if (mine && goldBlocksSpot(ctx, spot)) continue;
            auto holder = std::find_if(w.creatures.begin(), w.creatures.end(), [&](const Creature& o) {
                return o.id != c.id && o.owner == c.owner && o.job.kind == JobKind::Dig && o.job.tile == tile && o.job.standTile == stand &&
                       (!o.job.atSpot || (o.job.spot.x == spot.x && o.job.spot.y == spot.y));
            });
            if (holder != w.creatures.end()) {
                if (!holder->job.atSpot || holder->life.health <= 0 || holder->helpless(w.tick) || holder->inCombat() ||
                    holder->carriedBy || holder->captive.place != Creature::Captivity::Place::None) continue;
                const Fixed3 anchor = !global ? spot : mine ? Fixed3{sx*kTile, sy*kTile, 0} : World::tileCenter(sx, sy);
                if (distanceSquaredQ12(c.position, global && !mine ? target : anchor) >=
                    distanceSquaredQ12(holder->position, anchor) + (global ? 0 : 0x32)) continue;
                if (take && global && !replacing) { visits = 8; continue; }
            } else if (replacing) continue;
            if (!take) return true;
            if (!assign(ctx, c, JobKind::Dig, tile, stand)) { // same tile route for all three slots
                note(ctx, c, WorkerEvent::NoRoute, JobKind::Dig, tile, stand);
                break;
            }
            if (holder != w.creatures.end()) {
                note(ctx, c, WorkerEvent::TookSlot, JobKind::Dig, tile, stand, holder->id);
                note(ctx, *holder, WorkerEvent::LostSlot, JobKind::Dig, tile, stand, c.id);
                stop(*holder);
            }
            c.lastMineTile = mine ? tile : -1;
            c.job.atSpot = true;
            c.job.spot = spot;
            c.job.faces = target;
            c.motion.activity = Activity::Walking;
            return true;
        }
    }
    return false;
}

// The original's tile searches (0x468D10, 0x469240): the nearest tile with
// any of `jobs` wins, the jobs' order breaking ties on one tile; the first
// reachable of the 8 nearest is taken. Distance: Manhattan rings, or
// straight-line squared (`euclid`, the dig/mine search 0x469AF0).
// `radius` limits it to that Manhattan distance (-1: the whole map).
bool chooseFirst(SystemContext& ctx, Creature& c, const std::vector<TileJob>& jobs, int radius = -1, bool euclid = false) {
    World& w = ctx.world;
    const int cx = c.position.x / kTile, cy = c.position.y / kTile;
    struct Option { std::int64_t d; std::size_t k; std::int32_t tile, stand; };
    std::vector<Option> options;
    const int x0 = radius < 0 ? 0 : std::max(0, cx - radius), x1 = radius < 0 ? w.width - 1 : std::min(w.width - 1, cx + radius);
    const int y0 = radius < 0 ? 0 : std::max(0, cy - radius), y1 = radius < 0 ? w.height - 1 : std::min(w.height - 1, cy + radius);
    for (int y = y0; y <= y1; ++y)
        for (int x = x0; x <= x1; ++x) {
            const int dx = std::abs(x - cx), dy = std::abs(y - cy);
            if (radius >= 0 && dx + dy > radius) continue;
            const std::int32_t t = y * w.width + x;
            for (std::size_t k = 0; k < jobs.size(); ++k) {
                std::int32_t stand = -1;
                if (!jobs[k].pick || !jobs[k].pick(t, stand) || (!jobs[k].shared && reservedByOther(w, c, jobs[k].kind, t))) continue;
                if (jobs[k].kind == JobKind::Dig && !digSpot(ctx, c, t, false, radius >= 0)) continue;
                const bool previousSeam = euclid && c.lastJob == JobKind::Dig && c.lastMineTile >= 0 && ctx.rules[w.tiles[t].terrain].mineable();
                const auto from = previousSeam ? World::tileCenter(tx(w, c.lastMineTile), ty(w, c.lastMineTile)) : c.position;
                options.push_back({euclid ? distanceSquaredQ12(from, World::tileCenter(x, y)) : dx + dy, k, t, stand});
                break;
            }
        }
    std::sort(options.begin(), options.end(), [&](const Option& a, const Option& b) {
        if (a.d != b.d) return a.d < b.d;
        if (a.k != b.k) return a.k < b.k;
        if (euclid) { // 0x469AF0 scans list 1 before list 2 and only accepts a strictly nearer target.
            const bool mineA = ctx.rules[w.tiles[a.tile].terrain].mineable(), mineB = ctx.rules[w.tiles[b.tile].terrain].mineable();
            if (mineA != mineB) return !mineA;
        }
        return a.tile < b.tile;
    });
    // The global dig/mine list (0x469AF0) compares reachable candidates
    // across the list. Eight disconnected tags must not hide a reachable one.
    for (std::size_t i = 0; i < options.size() && (euclid || i < 8); ++i) {
        const Option& o = options[i];
        const JobKind kind = jobs[o.k].kind;
        if (kind == JobKind::Dig ? digSpot(ctx, c, o.tile, true, radius >= 0) : assign(ctx, c, kind, o.tile, o.stand)) {
            note(ctx, c, WorkerEvent::Chose, kind, o.tile, c.job.standTile, 0, int(i) + 1, int(options.size()));
            return true;
        }
        if (kind != JobKind::Dig) note(ctx, c, WorkerEvent::NoRoute, kind, o.tile, o.stand);  // digSpot notes its own
    }
    return false;
}

template <class Pick>
bool chooseNearest(SystemContext& ctx, Creature& c, JobKind kind, Pick pick, int radius = -1, bool shared = false) {
    return chooseFirst(ctx, c, {{kind, pick, shared}}, radius);
}

// Whether any of the keeper's stores has room for gold.
bool storageFree(const SystemContext& ctx, PlayerId owner) {
    const World& w = ctx.world;
    for (std::int32_t t = 0; t < std::int32_t(w.tiles.size()); ++t)
        if (w.tiles[t].owner == owner && w.tiles[t].gold < tileGoldCapacity(ctx, t)) return true;
    return false;
}

}  // namespace

// 0x4510C0: same tile AND within 0x40 on each axis, otherwise a new pile at the drop point.
void dropGoldPile(SystemContext& ctx, Fixed3 at, std::int32_t gold, PlayerId owner) {
    World& w = ctx.world;
    if (gold <= 0) return;
    const int x = at.x / kTile, y = at.y / kTile;
    for (Object& o : w.objects)
        if (!o.carriedBy && o.definition == ctx.balance.ids.gold && o.gold > 0 && o.position.x / kTile == x && o.position.y / kTile == y &&
            std::abs(o.position.x-at.x) < 0x40 && std::abs(o.position.y-at.y) < 0x40) { o.gold += gold; return; }
    Object pile;
    pile.id = w.newId();
    pile.definition = ctx.balance.ids.gold;
    pile.owner = owner;
    pile.position = at;
    pile.gold = gold;
    w.objects.push_back(pile);
}

namespace {

// Every store full: the worker leaves its gold in a pile where it stands and
// works on; piles are fetched again once a store has room (NATIVE POLICY: the
// original's choice here is unresolved; holding the gold forever stalled
// digging when a room site lay behind gold).
void dropGold(SystemContext& ctx, Creature& c) {
    dropGoldPile(ctx, c.position, c.goldCarried, c.owner);
    c.goldCarried = 0;
    c.mustHaul = false;
}

bool findDeposit(SystemContext& ctx, Creature& c) {
    const World& w = ctx.world;
    return chooseNearest(ctx, c, JobKind::Deposit, [&](std::int32_t t, std::int32_t& stand) {
        const Tile& tile = w.tiles[t];
        if (tile.owner != c.owner || tile.gold >= tileGoldCapacity(ctx, t)) return false;
        stand = t;
        return true;
    });
}

bool activeDigOrder(const SystemContext& ctx, PlayerId owner, const Tile& tile) {
    if (!(tile.tagged & (1u << owner))) return false;
    const TerrainRule& r = ctx.rules[tile.terrain];
    return r.canDig() || r.mineable();
}

TileJob digJob(SystemContext& ctx, Creature& c, bool fog = false) {
    return {JobKind::Dig, [&ctx, &c, fog](std::int32_t t, std::int32_t& stand) {
        const World& w = ctx.world;
        const Tile& tile = w.tiles[t];
        if (!activeDigOrder(ctx, c.owner, tile)) return false;
        if (w.exploredBy(t, c.owner) == fog) return false;  // seen tags (lists 1/2) or, fog, those in the fog (list 11)
        if (c.mustHaul && ctx.rules[tile.terrain].goldValue > 0) return false;
        stand = t; // the reachable approach is selected when this candidate is tried
        return true;
    }, true};
}

bool claimable(const SystemContext& ctx, const Tile& tile) {
    const TerrainRule& r = ctx.rules[tile.terrain];
    return r.known && !r.solid && !r.owned && !r.fixedHealth && r.maxHealthType != tile.terrain &&
           ctx.rules[r.maxHealthType].owned;
}

TileJob claimJob(SystemContext& ctx, Creature& c) {
    return {JobKind::Claim, [&ctx, &c](std::int32_t t, std::int32_t& stand) {
        const World& w = ctx.world;
        if (!claimable(ctx, w.tiles[t])) return false;
        const int x = tx(w, t), y = ty(w, t);
        const int nx[4] = {x + 1, x - 1, x, x}, ny[4] = {y, y, y + 1, y - 1};
        for (int k = 0; k < 4; ++k) {
            if (!w.inside(nx[k], ny[k])) continue;
            const Tile& n = w.tile(nx[k], ny[k]);
            if (n.owner == c.owner && ctx.rules[n.terrain].owned && !ctx.rules[n.terrain].solid) {
                stand = t;  // imps claim the tile they stand on
                return true;
            }
        }
        return false;
    }};
}

constexpr std::uint32_t kTerrainAttackable = 0x20;

// Whether `owner`'s imps may take the room of `tile` (0x454040): not its own
// or an ally's; a Dungeon Heart, or room ground without the attackable flag
// (Hero Gates), only once its keeper is beaten.
bool capturable(const SystemContext& ctx, const Tile& tile, PlayerId owner) {
    const World& w = ctx.world;
    if (tile.roomIndex < 0 || tile.owner == owner || ctx.rules[tile.terrain].solid) return false;
    if (tile.owner != kNeutralPlayer && !hostile(ctx, owner, tile.owner)) return false;
    const Room& room = w.rooms[std::size_t(tile.roomIndex)];
    if (ctx.balance.kindOf(room.definition) == ctx.balance.heartRoom || !(ctx.rules[tile.terrain].flags & kTerrainAttackable)) {
        const Player* p = w.player(tile.owner);
        return p != nullptr && tile.owner >= kFirstKeeper && !p->playing();
    }
    return true;
}

// Another keeper's or a neutral room: a tile of it next to the worker's own
// walkable, ownable ground (0x46AB50, 0x453B30). One imp a border tile.
TileJob convertJob(SystemContext& ctx, Creature& c) {
    return {JobKind::ConvertRoom, [&ctx, &c](std::int32_t t, std::int32_t& stand) {
        const World& w = ctx.world;
        if (!capturable(ctx, w.tiles[t], c.owner)) return false;
        const int x = tx(w, t), y = ty(w, t);
        const int nx[4] = {x + 1, x - 1, x, x}, ny[4] = {y, y, y + 1, y - 1};
        for (int k = 0; k < 4; ++k) {
            if (!w.inside(nx[k], ny[k])) continue;
            const Tile& n = w.tile(nx[k], ny[k]);
            if (n.owner == c.owner && !ctx.rules[n.terrain].solid && ctx.rules[n.terrain].owned) {
                stand = t;
                return true;
            }
        }
        return false;
    }};
}

constexpr std::uint32_t kTerrainImpenetrable = 0x2;
constexpr int kDx4[4] = {0, 1, 0, -1}, kDy4[4] = {-1, 0, 1, 0};  // N, E, S, W

// A face of wall `t` an imp of `owner` can stand at: a neighbour that is the
// owner's non-solid, ownable ground (claimed path or room floor), not taken
// by another worker on this wall when `self` is given; -1 if none.
std::int32_t wallFace(const SystemContext& ctx, std::int32_t t, PlayerId owner, const Creature* self = nullptr) {
    const World& w = ctx.world;
    for (int d = 0; d < 4; ++d) {
        const int x = tx(w, t) + kDx4[d], y = ty(w, t) + kDy4[d];
        if (!w.inside(x, y)) continue;
        const Tile& n = w.tile(x, y);
        const TerrainRule& r = ctx.rules[n.terrain];
        if (n.owner != owner || r.solid || !r.owned) continue;
        const std::int32_t face = y * w.width + x;
        if (self != nullptr && std::any_of(w.creatures.begin(), w.creatures.end(), [&](const Creature& o) {
                return o.id != self->id && o.job.tile == t && o.job.standTile == face && o.job.kind != JobKind::None;
            }))
            continue;
        return face;
    }
    return -1;
}

// 0x453DC0: neutral solid, not impenetrable, no gold, not yet at full health,
// touching the keeper's ground; tiles ordered dug are dug instead.
bool canReinforce(const SystemContext& ctx, const Tile& tile, std::int32_t t, PlayerId owner) {
    const TerrainRule& r = ctx.rules[tile.terrain];
    if (!r.solid || (r.flags & kTerrainImpenetrable) || tile.owner != kNeutralPlayer || r.goldValue != 0) return false;
    if (tile.health == r.maxHealth || r.maxHealthType == tile.terrain || (tile.tagged & (1u << owner))) return false;
    return wallFace(ctx, t, owner) >= 0;
}

// 0x453E90: the keeper's own walls below half health.
bool canRepair(const SystemContext& ctx, const Tile& tile, std::int32_t t, PlayerId owner) {
    const TerrainRule& r = ctx.rules[tile.terrain];
    return r.solid && r.owned && tile.owner == owner && tile.health < r.maxHealth / 2 && wallFace(ctx, t, owner) >= 0;
}

TileJob wallJob(SystemContext& ctx, Creature& c, bool repair) {
    return {repair ? JobKind::RepairWall : JobKind::Reinforce,
            [&ctx, &c, repair](std::int32_t t, std::int32_t& stand) {
                const Tile& tile = ctx.world.tiles[t];
                if (!(repair ? canRepair(ctx, tile, t, c.owner) : canReinforce(ctx, tile, t, c.owner))) return false;
                stand = wallFace(ctx, t, c.owner, &c);
                return stand >= 0;
            },
            true};
}

// 0x455030, after tile `t` left its owner. Each wall of a player beside it
// (4 neighbours) that no longer touches any ownable ground of its owner falls
// back to its destroyedType, neutral. The four diagonal walls (table
// 0x697A30) fall the same way unless two walls hold the corner: N+W, N+E or
// W+S of it both owned, whole and without gold.
void revertOrphanWalls(SystemContext& ctx, std::int32_t t) {
    World& w = ctx.world;
    const auto wholeWall = [&](int x, int y) {
        if (!w.inside(x, y)) return false;
        const Tile& n = w.tile(x, y);
        const TerrainRule& r = ctx.rules[n.terrain];
        return r.solid && r.owned && n.owner != kNeutralPlayer && n.owner != 0 && r.goldValue == 0 && n.health >= r.maxHealth;
    };
    const auto fall = [&](int x, int y, bool corner) {
        if (!w.inside(x, y)) return;
        Tile& wall = w.tile(x, y);
        const TerrainRule& r = ctx.rules[wall.terrain];
        if (!r.solid || !r.owned || wall.owner == kNeutralPlayer || wall.owner == 0) return;
        if (wallFace(ctx, y * w.width + x, wall.owner) >= 0) return;
        if (corner) {
            if (!wholeWall(x, y)) return;
            const bool n = wholeWall(x, y - 1), e = wholeWall(x + 1, y), s = wholeWall(x, y + 1), west = wholeWall(x - 1, y);
            if ((n && west) || (n && e) || (west && s)) return;
        }
        wall.terrain = r.destroyedType;
        wall.owner = kNeutralPlayer;
        wall.health = ctx.rules[wall.terrain].startingHealth;
    };
    static constexpr int kDiagX[4] = {-1, 1, 1, -1}, kDiagY[4] = {-1, -1, 1, 1};
    for (int d = 0; d < 4; ++d) fall(tx(w, t) + kDx4[d], ty(w, t) + kDy4[d], false);
    for (int d = 0; d < 4; ++d) fall(tx(w, t) + kDiagX[d], ty(w, t) + kDiagY[d], true);
}

// Another player's claimed floor (not rooms) next to the worker's ground
// (0x454000): ownable, attackable, no door on it; never an ally's.
TileJob attackJob(SystemContext& ctx, Creature& c) {
    if (ctx.balance.attackFloorPerWork >= 0) return {JobKind::AttackFloor, nullptr};
    return {JobKind::AttackFloor, [&ctx, &c](std::int32_t t, std::int32_t& stand) {
        const World& w = ctx.world;
        const Tile& tile = w.tiles[t];
        const TerrainRule& r = ctx.rules[tile.terrain];
        if (r.solid || !r.owned || !(r.flags & kTerrainAttackable) || r.room || tile.roomIndex >= 0 || tile.owner == c.owner ||
            !hostile(ctx, c.owner, tile.owner))
            return false;
        if (std::any_of(w.doors.begin(), w.doors.end(), [&](const Door& d) { return !d.blueprint && d.y * w.width + d.x == t; })) return false;
        for (int d = 0; d < 4; ++d) {
            const int x = tx(w, t) + kDx4[d], y = ty(w, t) + kDy4[d];
            if (w.inside(x, y) && w.tile(x, y).owner == c.owner && !ctx.rules[w.tile(x, y).terrain].solid &&
                ctx.rules[w.tile(x, y).terrain].owned) {
                stand = t;
                return true;
            }
        }
        return false;
    }};
}

void finish(Creature& c) { stop(c); }

// Tile work multiplies the blow by the work factor (0x496E00–0x497D04).
int tileWork(const SystemContext& ctx, const Creature& c, int amount) {
    return int(std::int64_t(amount) * (4096 + cryptWorkBonus(ctx, c.owner)) / 4096);
}

// ATTACK_TILE_HEALTH/4 a turn off an enemy's floor (0x497670). At zero it is
// nobody's bare ground (destroyedType, state 20 at 0x465F20): the walls it
// held up fall, the traps and blueprints on it go, and the same imp claims it.
void workAttack(SystemContext& ctx, Creature& c) {
    World& w = ctx.world;
    Tile& tile = w.tiles[c.job.tile];
    const TerrainRule& r = ctx.rules[tile.terrain];
    if (r.solid || !r.owned || tile.owner == c.owner || tile.roomIndex >= 0 || !hostile(ctx, c.owner, tile.owner)) { stop(c); return; }
    tile.health += tileWork(ctx, c, ctx.balance.attackFloorPerWork);
    if (tile.health > 0) return;
    const std::int32_t t = c.job.tile;
    w.addEffect(r.destroyedEffect, World::tileCenter(t % w.width, t / w.width), c.owner);
    tile.terrain = r.destroyedType;
    tile.owner = kNeutralPlayer;
    tile.health = ctx.rules[tile.terrain].owned ? ctx.rules[tile.terrain].startingHealth : 1;
    revertOrphanWalls(ctx, t);
    eraseIf(w.traps, [&](const Trap& trap) { return trap.y * w.width + trap.x == t; });
    eraseIf(w.doors, [&](const Door& d) { return d.y * w.width + d.x == t; });
    if (claimable(ctx, tile)) { c.job.kind = JobKind::Claim; noteJob(w, c); }  // on with it, where it stands
    else finish(c);
}

// One reinforce step: REINFORCE_WALL_HEALTH/4 a turn; at maxHealth the tile
// becomes maxHealthType (Rock -> Reinforced Wall) owned by the keeper (0x452F60).
void workReinforce(SystemContext& ctx, Creature& c) {
    Tile& tile = ctx.world.tiles[c.job.tile];
    if (!canReinforce(ctx, tile, c.job.tile, c.owner) || ctx.balance.reinforcePerWork <= 0) { stop(c); return; }
    const TerrainRule& r = ctx.rules[tile.terrain];
    tile.health = std::min(tile.health + tileWork(ctx, c, ctx.balance.reinforcePerWork), 32000);
    if (tile.health < r.maxHealth) return;
    ctx.world.addEffect(r.maxHealthEffect, World::tileCenter(c.job.tile % ctx.world.width, c.job.tile / ctx.world.width), c.owner);
    tile.terrain = r.maxHealthType;
    tile.owner = c.owner;
    tile.health = ctx.rules[tile.terrain].startingHealth;
    finish(c);
}

void workRepair(SystemContext& ctx, Creature& c) {
    Tile& tile = ctx.world.tiles[c.job.tile];
    const TerrainRule& r = ctx.rules[tile.terrain];
    if (!r.solid || tile.owner != c.owner || ctx.balance.repairWallPerWork <= 0) { stop(c); return; }
    tile.health = std::min<std::int32_t>(tile.health + tileWork(ctx, c, ctx.balance.repairWallPerWork), r.maxHealth);
    if (tile.health >= r.maxHealth) finish(c);
}

}  // namespace

std::int32_t digRate(const SystemContext& ctx, const Tile& tile, const TerrainRule& r, PlayerId digger, bool imp) {
    if (r.goldValue > 0) return ctx.balance.digGoldPerWork;
    // Any other digger (a Dwarf) wears every wall alike: DIG_OWN_WALL x 6 (0x496E00) - rock slower than an
    // Imp, an enemy's reinforced wall far faster.
    if (!imp) return ctx.balance.digOwnedWallPerWork * 6;
    // Another player's wall wears slowly (DIG_ENEMY_WALL_HEALTH, 0x496E00); its own faster.
    if (r.owned && tile.owner != kNeutralPlayer && tile.owner != 0)
        return tile.owner == digger ? ctx.balance.digOwnedWallPerWork : ctx.balance.digEnemyWallPerWork;
    return ctx.balance.digRockPerWork;
}

namespace {

// One dig step (0x452F60 / 0x4530C8 / 0x44FC40 as ported by the old scene;
// mining 0x4971d0): damage by tile kind; gold yield = worth before - worth
// after; gems give GOLD_MINED_FROM_GEMS a step and never wear down; what the
// worker cannot carry drops at its feet as gold (0x4510c0) and it goes to
// haul; at zero health the tile becomes destroyedType, owned by the digger if
// that type is owned.
void workDig(SystemContext& ctx, Creature& c) {
    World& w = ctx.world;
    Tile& tile = w.tiles[c.job.tile];
    const TerrainRule& r = ctx.rules[tile.terrain];
    if (r.mineable() && goldBlocksSpot(ctx, c.position)) { stop(c); return; }
    const bool gems = r.gems();
    const std::int32_t rate = gems ? 0 : tileWork(ctx, c, digRate(ctx, tile, r, c.owner, c.definition == ctx.balance.workerCreature));
    if (!gems && rate <= 0) { stop(c); return; }
    const std::int32_t after = tile.health - rate;
    if (ticksToTurns(w.tick, ctx.balance.workPeriodTicks) % 2 == 0)  // every other blow (policy: 4 a second is a drone)
        w.addSound(data::DefinitionKind::Terrain, tile.terrain, SoundEvent::DigHit, World::tileCenter(c.job.tile % w.width, c.job.tile / w.width));
    const std::int32_t yield = gems ? ctx.balance.variables.misc(data::Misc::GOLD_MINED_FROM_GEMS, 25)
                                    : r.goldWorth(tile.health) - r.goldWorth(after);
    const std::int32_t room = std::max(ctx.statsOf(c).maxGoldHeld - std::int32_t(c.goldCarried), 0);
    if (Player* p = w.player(c.owner)) p->goldMined += yield;
    c.goldCarried = static_cast<std::uint16_t>(c.goldCarried + std::min(yield, room));
    if (yield > room) {  // the rest at its feet; full, it hauls next
        dropGoldPile(ctx, c.position, yield - room, c.owner);
        c.mustHaul = true;
    }
    if (gems) return;  // the seam stays as it is
    if (after > 0) {
        tile.health = after;
        return;
    }
    const TerrainRule& next = ctx.rules[r.destroyedType];
    if (r.mineable() && c.owner == kFirstKeeper)  // a gold slab dug out: My Pet Dungeon's score (MPD_SCORE_GOLD_SLABS_MINED)
        petScore(ctx, data::Misc::MPD_SCORE_GOLD_SLABS_MINED);
    ctx.world.addEffect(r.destroyedEffect, World::tileCenter(c.job.tile % ctx.world.width, c.job.tile / ctx.world.width), c.owner);
    ctx.world.addSound(data::DefinitionKind::Terrain, tile.terrain, SoundEvent::Destroyed, World::tileCenter(c.job.tile % ctx.world.width, c.job.tile / ctx.world.width));
    tile.terrain = r.destroyedType;
    tile.owner = next.owned ? c.owner : kNeutralPlayer;
    tile.health = next.startingHealth;
    tile.roomIndex = -1;
    if (!next.canDig()) {  // e.g. wall -> rock keeps the order, rock -> floor ends it
        tile.tagged = 0;
        finish(c);
    }
}

void workClaim(SystemContext& ctx, Creature& c) {
    Tile& tile = ctx.world.tiles[c.job.tile];
    if (!claimable(ctx, tile)) { stop(c); return; }
    tile.health += tileWork(ctx, c, ctx.balance.claimPerWork);
    const TerrainRule& r = ctx.rules[tile.terrain];
    if (tile.health >= r.maxHealth) {
        ctx.world.addEffect(r.maxHealthEffect, World::tileCenter(c.job.tile % ctx.world.width, c.job.tile / ctx.world.width), c.owner);
        tile.terrain = r.maxHealthType;
        tile.owner = c.owner;
        tile.health = ctx.rules[tile.terrain].startingHealth;
        ctx.world.addSound(data::DefinitionKind::Creatures, c.definition, SoundEvent::Claim, c.position);
        finish(c);
    }
}

// The whole room changes hands (CRoom 0x4E5650): every tile to `owner`, the
// old owner's walls around it fall where nothing of its holds them, a
// Treasury's gold goes with it, the beds of a Lair go and their sleepers
// look for another. NATIVE POLICY: what else is inside stays as it is (the
// original's per-room callbacks, table 0x6A1E9F, are read for the Treasury,
// Prison and Lair only; the Prison's is not understood).
void captureRoom(SystemContext& ctx, std::int32_t roomIndex, PlayerId owner) {
    World& w = ctx.world;
    const Room room = w.rooms[std::size_t(roomIndex)];
    std::int64_t gold = 0;
    for (const std::int32_t t : room.tiles) {
        Tile& tile = w.tiles[std::size_t(t)];
        gold += tile.gold;
        tile.owner = owner;
        tile.health = ctx.rules[tile.terrain].startingHealth;
        w.addEffect(ctx.rules[tile.terrain].maxHealthEffect, World::tileCenter(t % w.width, t / w.width), owner);
    }
    for (const std::int32_t t : room.tiles) revertOrphanWalls(ctx, t);
    if (Player* from = w.player(room.owner)) from->gold -= gold;
    if (Player* to = w.player(owner)) to->gold += gold;
    for (Creature& c : w.creatures) {
        if (c.life.lairTile < 0 || std::find(room.tiles.begin(), room.tiles.end(), c.life.lairTile) == room.tiles.end()) continue;
        const std::int32_t lair = c.life.lairTile;
        c.life.lairTile = -1;
        eraseIf(w.objects, [&](const Object& o) { return o.belongsTo == c.id && (o.position.y / kTile) * w.width + o.position.x / kTile == lair; });
    }
    w.rebuildRooms(ctx.defs);
    w.addSound(data::DefinitionKind::Creatures, ctx.balance.workerCreature, SoundEvent::Claim,
               World::tileCenter(room.tiles.front() % w.width, room.tiles.front() / w.width));
}

// CONVERT_ROOM_HEALTH (a neutral room: CONVERT_NEUTRAL_ROOM_HEALTH) a step
// off the room's one health, startingHealth x its tiles (CRoom +0x35,
// 0x497BF0 -> 0x4E5300): every imp on its border wears the same room, and at
// zero all of it is the worker's keeper's.
void workConvert(SystemContext& ctx, Creature& c) {
    World& w = ctx.world;
    const Tile& tile = w.tiles[c.job.tile];
    if (!capturable(ctx, tile, c.owner)) { stop(c); return; }
    const std::int32_t rate = tile.owner == kNeutralPlayer ? ctx.balance.convertNeutralRoomPerWork : ctx.balance.convertRoomPerWork;
    if (rate <= 0) { stop(c); return; }
    Room& room = w.rooms[std::size_t(tile.roomIndex)];
    room.captureDamage += tileWork(ctx, c, rate);
    if (std::int64_t(room.captureDamage) < std::int64_t(ctx.rules[tile.terrain].startingHealth) * std::int64_t(room.tiles.size())) return;
    const std::int32_t index = tile.roomIndex;
    for (Creature& other : w.creatures)  // everyone on this room is done
        if (other.id != c.id && other.job.kind == JobKind::ConvertRoom && w.tiles[other.job.tile].roomIndex == index) finish(other);
    if (Player* p = w.player(c.owner); p != nullptr && w.rooms[std::size_t(index)].owner != kNeutralPlayer) {  // 0x4E5650: bridges aside
        const data::Definition* d = ctx.defs.rooms().find(w.rooms[std::size_t(index)].definition);
        if (d != nullptr && d->name.find("Bridge") == std::string::npos) {
            ++p->roomsTakenOver;
            p->roomExtraPoints += std::int64_t(w.rooms[std::size_t(index)].tiles.size()) * RoomRule::from(*d).cost / 100;
        }
    }
    captureRoom(ctx, index, c.owner);
    finish(c);
}

void workDeposit(SystemContext& ctx, Creature& c) {
    World& w = ctx.world;
    Tile& tile = w.tiles[c.job.tile];
    const std::int32_t space = tileGoldCapacity(ctx, c.job.tile) - tile.gold;
    const std::int32_t amount = std::min<std::int32_t>(c.goldCarried, std::max(space, 0));
    tile.gold += amount;
    if (amount > 0 && tile.roomIndex >= 0)  // Coin Spill (Treasury) / Present to Dungeon Heart
        w.addEffect(recordEffect(ctx.defs.rooms().find(w.rooms[tile.roomIndex].definition),
                                 ctx.balance.kindOf(w.rooms[tile.roomIndex].definition) == ctx.balance.heartRoom ? 898 : 898 + 2),
                    World::tileCenter(c.job.tile % w.width, c.job.tile / w.width), c.owner);
    c.goldCarried = static_cast<std::uint16_t>(c.goldCarried - amount);
    if (Player* p = w.player(c.owner)) p->gold += amount;
    if (amount > 0) w.addSound(data::DefinitionKind::Objects, 1, SoundEvent::Drop, c.position);  // gold set down (OBJECT_GOLD 196)
    if (c.goldCarried == 0) c.mustHaul = false;
    stop(c);  // the next run finds another treasury tile if gold is left
}

// Gold piles (level gold, Create Gold) on ground the worker can walk to.
TileJob goldPileJob(SystemContext& ctx, Creature& c) {
    const World& w = ctx.world;
    if (c.mustHaul || c.goldCarried >= ctx.statsOf(c).maxGoldHeld || !storageFree(ctx, c.owner)) return {JobKind::CollectGold, nullptr};
    // NATIVE POLICY: piles on its own keeper's ground, or on nobody's ground beside it (as a claim
    // reaches), never an ally's. Every pile of the map was a candidate, and the eight nearest
    // unreachable ones (another keeper's, across the map) took every search: walls were never
    // reinforced (chooseFirst tries eight).
    const auto ours = [&](int x, int y) { return w.inside(x, y) && w.tile(x, y).owner == c.owner; };
    std::vector<std::int32_t> piles;
    for (const Object& o : w.objects) {
        if (o.gold <= 0) continue;
        const int x = o.position.x / kTile, y = o.position.y / kTile;
        const PlayerId ground = w.tile(x, y).owner;
        const bool beside = ours(x + 1, y) || ours(x - 1, y) || ours(x, y + 1) || ours(x, y - 1);
        if (ground != c.owner && !((ground == kNeutralPlayer || ground == 0) && beside)) continue;
        if (o.owner != c.owner && o.owner >= kFirstKeeper && allied(w, o.owner, c.owner)) continue;
        piles.push_back(y * w.width + x);
    }
    if (piles.empty()) return {JobKind::CollectGold, nullptr};
    std::sort(piles.begin(), piles.end());
    return {JobKind::CollectGold, [&ctx, &c, piles](std::int32_t t, std::int32_t& stand) {
        const World& w = ctx.world;
        if (!std::binary_search(piles.begin(), piles.end(), t)) return false;
        if (!ctx.paths.walkable(w, tx(w, t), ty(w, t), c.owner)) return false;
        stand = t;
        return true;
    }};
}

// Picks up as much of the piles on its tile as it can carry.
void workCollectGold(SystemContext& ctx, Creature& c) {
    World& w = ctx.world;
    const std::int32_t room = ctx.statsOf(c).maxGoldHeld - c.goldCarried;
    std::int32_t taken = 0;
    std::vector<EntityId> emptied;
    for (Object& o : w.objects)
        if (o.gold > 0 && (o.position.y / kTile) * w.width + o.position.x / kTile == c.job.tile && taken < room) {
            const std::int32_t amount = std::min(o.gold, room - taken);
            o.gold -= amount;
            taken += amount;
            if (o.gold == 0) emptied.push_back(o.id);
        }
    w.objects.erase(std::remove_if(w.objects.begin(), w.objects.end(),
                                   [&](const Object& o) {
                                       return std::find(emptied.begin(), emptied.end(), o.id) != emptied.end();
                                   }),
                    w.objects.end());
    c.goldCarried = static_cast<std::uint16_t>(c.goldCarried + taken);
    finish(c);
}

// Job 8 (0x46B9C0): a loose neutral object on the keeper's ground, taken
// home: a book to a free Library shelf (it joins there, 0x4e1890), a crate
// (taken as the keeper's) to a blueprint of its type, else into a Workshop.
// NATIVE POLICY: books, specials and crates stand for the object flags 8/4 and 0x10.
// Specials (flag 0x4) go to a Library shelf too (0x466F30), where the hand still uses them.
bool shelved(const Object& o) { return o.book.kind != 0 || isSpecialObject(o.definition); }
bool looseThing(const Object& o) { return o.carriedBy == 0 && o.owner == kNeutralPlayer && (shelved(o) || o.crate.is); }

TileJob pickupJob(JobKind kind, std::vector<int> tiles) {
    if (tiles.empty()) return {kind, nullptr};
    std::sort(tiles.begin(), tiles.end());
    return {kind, [tiles = std::move(tiles)](int t, int& stand) {
                stand = t;
                return std::binary_search(tiles.begin(), tiles.end(), t);
            }};
}

TileJob looseJob(SystemContext& ctx, Creature& c) {
    const World& w = ctx.world;
    std::vector<std::int32_t> tiles;
    // Only what has somewhere to go (0x46B9C0 asks 0x4C6610 first): no Library
    // with a free shelf, no book is touched; a crate needs a blueprint or a Workshop.
    bool checkedLibrary = false, hasShelf = false;
    for (const Object& o : w.objects) {
        if (!looseThing(o)) continue;
        const std::int32_t t = (o.position.y / kTile) * w.width + o.position.x / kTile;
        if (w.tiles[std::size_t(t)].owner != c.owner) continue;
        if (shelved(o)) {
            if (!checkedLibrary) {
                hasShelf = canFetchLibraryObject(ctx, c);
                checkedLibrary = true;
            }
            if (!hasShelf) continue;
        } else {
            bool blueprint = false;
            if (looseCrateDestination(ctx, o, c.owner, tx(w, t), ty(w, t), blueprint) < 0) continue;
        }
        tiles.push_back(t);
    }
    if (tiles.empty()) return {JobKind::FetchObject, nullptr};
    std::sort(tiles.begin(), tiles.end());
    return {JobKind::FetchObject, [&ctx, &c, tiles](std::int32_t t, std::int32_t& stand) {
        if (!std::binary_search(tiles.begin(), tiles.end(), t) || !ctx.paths.walkable(ctx.world, tx(ctx.world, t), ty(ctx.world, t), c.owner))
            return false;
        stand = t;
        return true;
    }};
}

void workFetchObject(SystemContext& ctx, Creature& c) {
    World& w = ctx.world;
    for (Object& o : w.objects) {
        if (!looseThing(o) || (o.position.y / kTile) * w.width + o.position.x / kTile != c.job.tile) continue;
        bool blueprint = false;
        const std::int32_t to = shelved(o) ? libraryShelf(ctx, c.owner, &c)
                                                 : looseCrateDestination(ctx, o, c.owner, tx(w, c.job.tile), ty(w, c.job.tile), blueprint);
        if (to < 0) continue;
        const EntityId id = o.id;
        if (o.crate.is) o.owner = c.owner;  // the keeper's crate now
        if (!assign(ctx, c, blueprint ? JobKind::DeliverCrate : JobKind::DeliverObject, to, to)) {
            for (Object& back : w.objects) if (back.id == id && back.crate.is) back.owner = kNeutralPlayer;
            break;
        }
        c.job.target = id;
        for (Object& held : w.objects) if (held.id == id) held.carriedBy = c.id;
        return;
    }
    stop(c);
}

void workDeliverObject(SystemContext& ctx, Creature& c) {
    World& w = ctx.world;
    for (Object& o : w.objects)
        if (o.id == c.job.target && o.carriedBy == c.id) {
            o.position = World::tileCenter(tx(w, c.job.tile), ty(w, c.job.tile));
            if (isSpecialObject(o.definition) && canShelveHere(ctx,c.owner,c.job.tile))
                o.owner = c.owner;  // arrival checks the library again (0x466F30 / 0x4E1A10)
            o.carriedBy = 0;
        }
    finish(c);
}

// Carried objects follow their worker; dropped when it stops carrying. A dropped crate that lands on
// an unarmed blueprint of its type arms it (object state 1, 0x49EF90).
void followCarriers(SystemContext& ctx) {
    World& w = ctx.world;
    std::vector<EntityId> landed;
    for (Object& o : w.objects) {
        if (o.carriedBy == 0) continue;
        const auto carrier = std::find_if(w.creatures.begin(), w.creatures.end(), [&](const Creature& c) { return c.id == o.carriedBy; });
        if (carrier == w.creatures.end() ||
            (carrier->job.kind != JobKind::DeliverCrate && carrier->job.kind != JobKind::DeliverObject) || carrier->job.target != o.id) {
            o.carriedBy = 0;
            if (o.crate.is) landed.push_back(o.id);
            continue;
        }
        o.position = carrier->position;
    }
    for (const EntityId id : landed)
        for (const Object& o : w.objects)
            if (o.id == id) { armWithCrate(ctx, o, o.position.x / kTile, o.position.y / kTile); break; }
}

// Each worker job's per-turn step. A new job is one row (and, if it is
// searched for, a place in findWork below).
struct WorkerJob {
    JobKind kind;
    void (*work)(SystemContext&, Creature&);
};
const WorkerJob kWorkerJobs[] = {
    {JobKind::FetchCrate, workFetchCrate},  // Workshop.cpp: job 9
    {JobKind::DeliverCrate, workDeliverCrate},
    {JobKind::Dig, workDig},
    {JobKind::Deposit, workDeposit},
    {JobKind::Claim, workClaim},
    {JobKind::ConvertRoom, workConvert},
    {JobKind::AttackFloor, workAttack},
    {JobKind::FetchCaptive, workFetchCaptive},  // Defeated.cpp: job 13
    {JobKind::DeliverCaptive, workDeliverCaptive},
    {JobKind::FetchBody, workFetchBody},  // job 12
    {JobKind::DeliverBody, workDeliverBody},
    {JobKind::Reinforce, workReinforce},
    {JobKind::CollectGold, workCollectGold},
    {JobKind::RepairWall, workRepair},
    {JobKind::FetchObject, workFetchObject},  // job 8
    {JobKind::DeliverObject, workDeliverObject},
};

// Both configured priorities and the DK2 search groups use the same eligibility,
// reachability and reservation checks. A search task is not a delivery/work state.
TileJob workerCandidate(SystemContext& ctx, Creature& c, WorkerTask task) {
    using T = WorkerTask;
    switch (task) {
    case T::Dig:         return digJob(ctx, c);
    case T::FogDig:      return digJob(ctx, c, true);
    case T::Claim:       return claimJob(ctx, c);
    case T::ConvertRoom: return convertJob(ctx, c);
    case T::AttackFloor: return attackJob(ctx, c);
    case T::Crate:       return pickupJob(JobKind::FetchCrate, findCrateTiles(ctx, c));
    case T::Rescue:      return pickupJob(JobKind::FetchCaptive, findCaptiveTiles(ctx, c));
    case T::Corpse:      return pickupJob(JobKind::FetchBody, findBodyTiles(ctx, c));
    case T::Reinforce:   return wallJob(ctx, c, false);
    case T::Repair:      return wallJob(ctx, c, true);
    case T::Gold:        return goldPileJob(ctx, c);
    case T::LooseObject: return looseJob(ctx, c);
    }
    return {JobKind::None, nullptr};
}

// An idle worker's search (0x463DF0):
//   1. after digging or mining, dig again anywhere, then take carried gold
//      home (job 0xF); after claiming, claim again anywhere (table 0x6986A0:
//      only jobs 1-3 repeat; NATIVE POLICY: after a gold pile, home with it);
//   2. dropped by its keeper's hand (flag +0x99, set only in state 0xB,
//      0x463DD9 - not after a job): within 2 tiles the nearest tile with any
//      job, dig/mine, claim/convert/attack, crate, the unconscious, wall,
//      gold pile, loose object, body, fog tag on one tile in that order
//      (0x469240);
//   3. anywhere, in order (byte list 0x698658): loose objects (job 8),
//      crates (first feasible),
//      dig/mine by straight-line distance, claim/convert/attack (one job, 3),
//      captives, bodies;
//   4. anywhere, by rings (0x469580): walls (reinforce before repair), gold piles.
// Gates (0x463E18): a worker not just dropped is one of at most 4 full
// searches per keeper a turn; past that it goes idle (state 0xC, to look
// again as below). The original's clock is one tick a game turn, 4 a second (0x526B9E,
// pacer 0x521BA0). Job 0xB: tiles tagged in the fog (list 11, 0x512D20), dug
// as any other, last of all. NATIVE POLICY: captives, bodies and crates take
// the nearest; idle time and waking idle workers on a new order (below).
bool findWork(SystemContext& ctx, Creature& c) {
    using T = WorkerTask;
    constexpr int global = -1, nearby = 2;
    const auto& prefs = ctx.balance.workerPriorities;
    // A failed preference need not scan the map again in the fallback at the same radius.
    const WorkerPriorities::Order *triedGlobal = nullptr, *triedNearby = nullptr;
    const auto search = [&](const char* step, std::initializer_list<T> tasks, int radius = -1 /* global: a local may not be a default argument */) {
        if (ctx.workerTrace) ctx.workerTrace->step = step;
        const auto* tried = radius == nearby ? triedNearby : triedGlobal;
        std::vector<TileJob> jobs;
        for (const T task : tasks) {
            if (tried && std::find(tried->begin(), tried->end(), task) != tried->end()) continue;
            auto candidate = workerCandidate(ctx, c, task);
            if (candidate.pick) jobs.push_back(std::move(candidate));
        }
        const bool seamSearch = radius == global && tasks.size() == 1 && *tasks.begin() == T::Dig;
        return !jobs.empty() && chooseFirst(ctx, c, jobs, radius, seamSearch);
    };
    const auto prefer = [&](const WorkerPriorities::Order& order, int radius) {
        if (order.empty()) // compatibility: rescue-first probes the whole map even on a drop
            return ctx.balance.policy.workersRescueFirst && (search("rescue first", {T::Rescue}) || search("rescue first", {T::Corpse}));
        for (const T task : order)
            if (search(radius == nearby ? "drop priorities" : "idle priorities", {task}, radius)) return true;
        (radius == nearby ? triedNearby : triedGlobal) = &order;
        return false;
    };
    if (prefer(c.justWorked ? prefs.drop : prefs.idle, c.justWorked ? nearby : global)) {
        if (!prefs.drop.empty()) c.justWorked = false; // an explicit local order consumes the drop
        return true;
    }
    const auto land = {T::Claim, T::ConvertRoom, T::AttackFloor};
    const JobKind last = c.lastJob;
    if (last == JobKind::Dig) {
        if (search("dig again", {T::Dig})) return true;
        if (ctx.workerTrace) ctx.workerTrace->step = "home with gold";
        if (c.goldCarried > 0 && findDeposit(ctx, c)) return true;
    }
    // A gold pile picked up goes home too (job 7 deposits through 0x464360(1); NATIVE POLICY: any amount).
    if (ctx.workerTrace) ctx.workerTrace->step = "home with gold";
    if (last == JobKind::CollectGold && c.goldCarried > 0 && findDeposit(ctx, c)) return true;
    // A store that took only part of its gold: on to the next with the rest (as workDeposit's stop()
    // promises; the trace step above still reads "home with gold"). NATIVE POLICY: not decoded.
    if (last == JobKind::Deposit && c.goldCarried > 0 && findDeposit(ctx, c)) return true;
    if ((last == JobKind::Claim || last == JobKind::ConvertRoom || last == JobKind::AttackFloor) && search("claim again", land)) return true;
    if (c.justWorked) {
        c.justWorked = false;
        if (search("near the drop", {T::Dig, T::Claim, T::ConvertRoom, T::AttackFloor, T::Crate, T::Rescue, T::Reinforce,
                                     T::Repair, T::Gold, T::LooseObject, T::Corpse, T::FogDig}, nearby)) return true;
        // No work near the hand: use the normal global priorities. Without overrides
        // the compatibility rescue probe already ran above.
        if ((!prefs.drop.empty() || !prefs.idle.empty()) && prefer(prefs.idle, global)) return true;
    }
    return search("loose objects", {T::LooseObject}) || search("crates", {T::Crate}) || search("dig", {T::Dig}) ||
           search("claim", land) || search("rescue", {T::Rescue}) || search("bodies", {T::Corpse}) ||
           search("walls and gold", {T::Reinforce, T::Repair, T::Gold}) ||
           search("fog tags", {T::FogDig}); // job 0xB: tags in the fog, last (0x46CB80)
}

}  // namespace

void droppedWorker(SystemContext& ctx, Creature& c, int tile) {
    // 0x46F152 -> state 0x0B / 0x463DB0, for keeper workers, not just Imps.
    c.lastJob = JobKind::None;
    c.lastMineTile = -1;
    c.justWorked = true;
    const Tile& onto = ctx.world.tiles[tile];
    if (c.definition != ctx.balance.workerCreature || onto.owner != c.owner || onto.roomIndex < 0) return;
    const auto room = ctx.world.rooms[onto.roomIndex].definition;
    // Species 1 has room-specific orders before the normal local search.
    if ((room == ctx.balance.treasuryRoom || room == ctx.balance.heartRoom) && c.goldCarried && findDeposit(ctx, c)) {
        c.justWorked = false;
    } else if (room == ctx.balance.workshopRoom) {
        auto tiles = findCrateTiles(ctx, c);
        eraseIf(tiles, [&](int t) { return ctx.world.tiles[t].roomIndex != onto.roomIndex; });
        if (!tiles.empty() && chooseFirst(ctx, c, {pickupJob(JobKind::FetchCrate, std::move(tiles))})) c.justWorked = false;
    }
}

bool assignWorker(SystemContext& ctx, Creature& worker, JobKind kind, std::int32_t tile, std::int32_t stand) {
    return assign(ctx, worker, kind, tile, stand);
}
void stopWorker(Creature& worker) { stop(worker); }
void wakeWorkers(SystemContext& ctx, PlayerId keeper) {
    if (ctx.balance.policy.wakeWorkersOnOrder == 0) return;
    for (Creature& c : ctx.world.creatures)
        if (c.owner == keeper && isWorker(ctx, c) && c.job.kind == JobKind::None) {
            c.job.nextWork = std::min(c.job.nextWork, ctx.world.tick);
            if (c.motion.activity == Activity::Walking && c.motion.fidget == CreatureMotion::Hop) {  // an idle stroll too
                c.motion.path.clear();
                c.motion.next = 0;
                c.motion.activity = Activity::Idle;
                c.motion.fidget = CreatureMotion::Still;
            }
        }
}
void finishWorker(Creature& worker) { finish(worker); }

void runWorkers(SystemContext& ctx) {
    World& w = ctx.world;
    // The tiles' job holders for this run (Reservations): made here, let go when it ends - whoever asks
    // outside it looks at all.
    struct Held {
        explicit Held(const World& w) {
            reservations.byTile.resize(w.tiles.size());
            reservations.on = true;
            for (const Creature& c : w.creatures) noteJob(w, c);
        }
        ~Held() {
            for (const std::int32_t t : reservations.used) reservations.byTile[std::size_t(t)].clear();
            reservations.used.clear();
            reservations.on = false;
        }
    } held(w);
    followCarriers(ctx);
    if (beginsTurn(w.tick, ctx.balance.workPeriodTicks))
        for (Player& p : w.players) p.workerSearches = 0;  // a new turn (0x4B9EC0)
    for (Creature& c : w.creatures) {
        if (!isWorker(ctx, c) || c.owner < kFirstKeeper || c.hero || c.life.health < 1) continue;
        if (ctx.workerTrace) ctx.workerTrace->step = "";
        if (c.helpless(w.tick) || c.inCombat()) continue;
        // Another digger or an untag can remove the order while this imp is still on its way.
        if (c.job.kind == JobKind::Dig && !activeDigOrder(ctx, c.owner, w.tiles[c.job.tile])) {
            note(ctx, c, WorkerEvent::OrderGone, JobKind::Dig, c.job.tile, c.job.standTile);
            stop(c);
        }
        if (c.motion.activity == Activity::Walking) continue;
        if (c.job.kind != JobKind::None) {
            const int cx = c.position.x / kTile, cy = c.position.y / kTile;
            if (cx != tx(w, c.job.standTile) || cy != ty(w, c.job.standTile)) {
                note(ctx, c, WorkerEvent::OffStand, c.job.kind, c.job.tile, c.job.standTile);
                stop(c);
                continue;
            }
            if (w.tick < c.job.nextWork) continue;
            // Slapped, a worker works ~10% faster for 25 s (CreatureLife::workingFaster).
            // NATIVE, for mods: and near one with a work aura (systems/Auras.cpp).
            const std::int32_t faster = (c.life.workingFaster(w.tick) ? kSlapWorkPercent : 0) + auraWorkPercent(ctx, c);
            c.job.nextWork = w.tick + (faster > 0 ? std::max<std::uint32_t>(1, ctx.balance.workPeriodTicks * 100 / (100 + faster))
                                                  : ctx.balance.workPeriodTicks);
            const int x = tx(w, c.job.tile), y = ty(w, c.job.tile);
            if (x != cx || y != cy)
                c.motion.heading = static_cast<float>(det::atan2(double(y - cy), double(x - cx)));
            addExperience(ctx, c, ctx.balance.workerExpPerSecond / 4);  // IMP_EXPERIENCE_GAIN_PER_SECOND per turn
            for (const WorkerJob& job : kWorkerJobs)
                if (job.kind == c.job.kind) { job.work(ctx, c); break; }
            continue;
        }
        if (w.tick < c.job.nextWork) continue;  // without a job, nextWork is the next search
        if (!c.justWorked) {  // the keeper's searches this turn (0x463E18)
            Player* p = w.player(c.owner);
            if (p != nullptr && p->workerSearches >= 4) {
                // The original idles it (state 0xC, wake in 20 + rand(80) turns), but that state
                // wanders at once and every wander leg ends in this search again (0x4775FE).
                // NATIVE POLICY: a leg taken as 1-2 s (its length is not decoded).
                c.job.nextWork = w.tick + kTicksPerSecond + w.rng.below(kTicksPerSecond);
                note(ctx, c, WorkerEvent::Throttled);
                continue;
            }
            if (p != nullptr) ++p->workerSearches;
        }
        const bool full = c.mustHaul || c.goldCarried >= ctx.statsOf(c).maxGoldHeld;
        if (ctx.workerTrace) ctx.workerTrace->step = "full";
        if (full && findDeposit(ctx, c)) continue;
        if (full && !storageFree(ctx, c.owner)) dropGold(ctx, c);
        if (findWork(ctx, c)) continue;
        if (ctx.workerTrace) ctx.workerTrace->step = "";
        note(ctx, c, WorkerEvent::NoWork);
        // Nothing to do: idle (state 0xC), which wanders at once, and every wander leg ends in this
        // search again (generic idle 0x4773D0 sends a worker back to 0xA, 0x4775FE). Ours looks again
        // when it next stands between two legs, a second on at the least. NATIVE POLICY on the second;
        // IMP_IDLE_DELAY_BEFORE_REEVALUATION_SECONDS is not what paces it there.
        c.job.nextWork = w.tick + kTicksPerSecond;
    }
}

}  // namespace dk2::game
