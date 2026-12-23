// Heroes follow their party objective, as the original's hero jobs run
// (idle 0x4773D0 -> state 0x5A 0x477850 -> setJobId 0x478800; the objective
// values are those job ids):
//   11 / 12   destroy rooms / walls, as angry creatures do (systems/Angry.cpp);
//   13/14/17  thieves: the keeper's gold, spell books (0x482760 -> 0x482880:
//             the keeper loses what it gave unless it has another copy) or
//             crates, home with the loot (states a3..a9; gold up to their
//             maximum, the keeper loses it all, the thief keeps half, 0x4824e0);
//   18        kill creatures (0x462310): the first creature of the keeper's
//             it can reach, then a random one of them each time it arrives
//             (0x462560); none: the keeper's heart;
//   19        kill a player (0x462490): to its Dungeon Heart, again on arrival;
//   22        wait (0xB0): stands;
//   23        go to an action point (0xAD..0xAF): a random tile of it, then
//             after its wait delay on to its next waypoint (patrol routes);
//             none: it stays;
//   24        explore (0x45A290): a random neutral open tile it can reach.
// The keeper of 11, 18 and 19 when none was named is the one with the most
// creature strength (0x50EA20), kept for good. It plans again on arrival,
// or 12 ticks after a plan failed. Followers (flag 4, state 0xDE 0x461F00)
// stand max(1, positionInParty / 2) tiles from their leader in a direction
// set by its heading (the original's dir0 is unreachable, a bug kept), turning
// off solid tiles; a downed leader hands over to its first follower, which
// takes the objective (processTakeDamage 0x4B2FCB). A hero with flag 0x10
// retreats to the first hero-lair action point (flag 1) and stays until its
// health is full (0x4611D0 / state 0x10A). Fighting is the combat system's.
// NATIVE POLICY: targets by straight line where the original measures so
// too, a path check only for job 18's first pick; the follower spot is
// recomputed whenever it stands; a party with no way to its goal has its
// digger (flag 0x1) cut a tunnel (0x485B80: open 1, rock 3 per tile), the
// others waiting; a stolen book leaves with the thief.
#include "dk2_game/systems/CreaturesSystems.h"
#include "dk2_game/systems/EconomySystems.h"
#include "dk2_game/systems/LevelSystems.h"

#include <algorithm>
#include <queue>
#include <cmath>
#include <map>

#include <climits>
#include <cstdlib>

namespace dk2::game {
namespace {

std::int32_t nearestTile(const World& w, const Creature& c, bool (*keep)(const SystemContext&, const World&, std::int32_t),
                         const SystemContext& ctx) {
    const int cx = c.position.x / kTile, cy = c.position.y / kTile;
    std::int32_t best = -1;
    int bestD = INT_MAX;
    for (std::int32_t t = 0; t < static_cast<std::int32_t>(w.tiles.size()); ++t) {
        if (!keep(ctx, w, t)) continue;
        const int d = std::abs(t % w.width - cx) + std::abs(t / w.width - cy);
        if (d < bestD) { bestD = d; best = t; }
    }
    return best;
}

bool heartTile(const SystemContext& ctx, const World& w, std::int32_t t) {
    const Tile& tile = w.tiles[t];
    return !tile.heartCore && tile.roomIndex >= 0 && tile.owner >= kFirstKeeper && ctx.balance.kindOf(w.rooms[tile.roomIndex].definition) == ctx.balance.heartRoom;
}

bool goldTile(const SystemContext& ctx, const World& w, std::int32_t t) {
    return w.tiles[t].owner >= kFirstKeeper && w.tiles[t].gold > 0 && tileGoldCapacity(ctx, t) > 0;
}

}  // namespace

// The player with the most creature strength (0x50EA20): every player in
// order - Good, Neutral and the asker's own included - by the sum of its
// creatures' strength (0x4BCB20, Creatures.kwd 0xF4C); the first of equals.
// It may be the heroes themselves (Alcatraz): then there is no heart to go
// for and the job does nothing (0x462490 returns 0).
PlayerId strongestPlayer(const SystemContext& ctx) {
    const World& w = ctx.world;
    std::map<PlayerId, std::int64_t> strength;
    for (const Creature& o : w.creatures)
        if (o.life.health > 0) strength[o.owner] += ctx.statsOf(o).strength;
    PlayerId best = 0;
    std::int64_t most = 0;
    for (const Player& p : w.players)
        if (strength[p.id] > most) { most = strength[p.id]; best = p.id; }
    return best;
}

namespace {

// A tile of the keeper's heart to stand on: its ring's tile nearest to `c`
// (the core is not walked, 0x4DA150).
std::int32_t heartOf(const SystemContext& ctx, PlayerId keeper, const Creature& c) {
    const World& w = ctx.world;
    std::int32_t best = -1;
    int bestD = INT_MAX;
    for (const Room& r : w.rooms) {
        if (r.owner != keeper || ctx.balance.kindOf(r.definition) != ctx.balance.heartRoom) continue;
        for (const std::int32_t t : r.tiles) {
            if (w.tiles[std::size_t(t)].heartCore) continue;
            const int d = std::abs(t % w.width - c.position.x / kTile) + std::abs(t / w.width - c.position.y / kTile);
            if (d < bestD) { bestD = d; best = t; }
        }
    }
    return best;
}

const data::ActionPoint* actionPoint(const World& w, std::int32_t id) {
    for (const data::ActionPoint& ap : w.actionPoints) if (ap.id == id) return &ap;
    return nullptr;
}

std::int32_t target(SystemContext& ctx, Creature& c) {
    World& w = ctx.world;
    const auto open = [&](int x, int y) { return w.inside(x, y) && !ctx.rules[w.tile(x, y).terrain].solid; };
    switch (c.objective) {
    case 22:
        return -1;
    case 23: {  // a random tile of the action point, 4 tries (0x471EB0)
        const data::ActionPoint* ap = actionPoint(w, c.objectiveActionPoint);
        if (ap == nullptr) return -1;
        for (int k = 0; k < 4; ++k) {
            const int x = ap->x1 + std::int32_t(w.rng.below(std::uint32_t(std::max(ap->x2 - ap->x1 + 1, 1))));
            const int y = ap->y1 + std::int32_t(w.rng.below(std::uint32_t(std::max(ap->y2 - ap->y1 + 1, 1))));
            if (open(x, y)) return y * w.width + x;
        }
        return ((ap->y1 + ap->y2) / 2) * w.width + (ap->x1 + ap->x2) / 2;
    }
    case 24:  // explore: a random neutral open tile it can reach, 20 tries
        for (int k = 0; k < 20; ++k) {
            const int x = std::int32_t(w.rng.below(std::uint32_t(w.width))), y = std::int32_t(w.rng.below(std::uint32_t(w.height)));
            if (open(x, y) && w.tile(x, y).owner == kNeutralPlayer) return y * w.width + x;
        }
        return -1;
    case 18: {  // the keeper's creatures: the first it can reach, then a random one
        std::vector<const Creature*> theirs;
        for (const Creature& o : w.creatures)
            if (o.owner == c.objectivePlayer && o.life.health > 0 && o.captive.place == Creature::Captivity::Place::None) theirs.push_back(&o);
        if (theirs.empty()) return heartOf(ctx, c.objectivePlayer, c);
        const int cx = c.position.x / kTile, cy = c.position.y / kTile;
        if (!c.huntStarted) {
            std::vector<std::int32_t> path;
            for (const Creature* o : theirs)
                if (ctx.paths.find(w, cx, cy, o->position.x / kTile, o->position.y / kTile, c.owner, path, 8000, ctx.statsOf(c).flags))
                    return (o->position.y / kTile) * w.width + o->position.x / kTile;
            return heartOf(ctx, c.objectivePlayer, c);
        }
        const Creature* o = theirs[w.rng.below(std::uint32_t(theirs.size()))];
        return (o->position.y / kTile) * w.width + o->position.x / kTile;
    }
    case 13: {
        const std::int32_t g = nearestTile(w, c, goldTile, ctx);
        return g >= 0 ? g : nearestTile(w, c, heartTile, ctx);
    }
    default: {  // kill a player (19) and the rest: its heart, else the nearest
        const std::int32_t h = c.objectivePlayer >= kFirstKeeper ? heartOf(ctx, c.objectivePlayer, c) : -1;
        return h >= 0 ? h : nearestTile(w, c, heartTile, ctx);
    }
    }
}

// The keeper an objective is against: the one named, else for thieves the nearest heart's.
PlayerId victim(SystemContext& ctx, const Creature& c) {
    if (c.objectivePlayer >= kFirstKeeper) return c.objectivePlayer;
    const std::int32_t h = nearestTile(ctx.world, c, heartTile, ctx);
    return h >= 0 ? ctx.world.tiles[std::size_t(h)].owner : 0;
}

// Where a follower stands (state 0xDE, 0x461F00): max(1, position / 2) tiles
// from its leader, the direction set by the leader's heading in the
// original's 2048ths (0x100..0x300 west, 0x300..0x500 north, else east;
// dir0 south is unreachable there), turning off solid tiles up to 5 times.
std::int32_t followerSpot(const SystemContext& ctx, const Creature& lead, std::uint8_t position) {
    const World& w = ctx.world;
    static constexpr int kDir[4][2] = {{0, 1}, {-1, 0}, {0, -1}, {1, 0}};
    const int a = int(std::lround(double(lead.motion.heading) / 6.283185307 * 2048.0)) & 0x7FF;
    int dir = a > 0x100 && a < 0x300 ? 1 : a > 0x300 && a < 0x500 ? 2 : 3;
    int x = lead.position.x / kTile, y = lead.position.y / kTile;
    const int steps = std::max(1, position / 2);
    for (int s = 0, turns = 0; s < steps && turns < 5;) {
        const int nx = x + kDir[dir][0], ny = y + kDir[dir][1];
        if (!w.inside(nx, ny) || ctx.rules[w.tile(nx, ny).terrain].solid) { dir = (dir + 3) & 3; ++turns; continue; }
        x = nx; y = ny; ++s;
    }
    return y * w.width + x;
}

// A downed or fallen leader's first follower takes over: the leader flag,
// its objective, the others following it, renumbered (0x4B2FCB).
void handOver(World& w) {
    for (Creature& lead : w.creatures) {
        if (!lead.hero || !(lead.heroFlags & 0x2) || lead.life.health > 0) continue;
        Creature* next = nullptr;
        for (Creature& f : w.creatures)
            if (f.leader == lead.id && f.life.health > 0) { next = &f; break; }
        lead.heroFlags = std::uint8_t(lead.heroFlags & ~0x6);
        if (next == nullptr) continue;
        next->heroFlags = std::uint8_t((next->heroFlags | 0x2) & ~0x4);
        next->leader = 0;
        next->objective = lead.objective;
        next->objectiveActionPoint = lead.objectiveActionPoint;
        next->objectivePlayer = lead.objectivePlayer;
        next->job = Job{};
        std::uint8_t n = 0;
        for (Creature& f : w.creatures)
            if (f.leader == lead.id && &f != next) { f.leader = next->id; f.positionInParty = ++n; }
        next->positionInParty = n;
        lead.leader = 0;
    }
}

// A thief's loot: a Treasury tile of the victim holding gold, or one of its crates.
bool startSteal(SystemContext& ctx, Creature& c, PlayerId from) {
    World& w = ctx.world;
    const int cx = c.position.x / kTile, cy = c.position.y / kTile;
    std::int32_t best = -1;
    EntityId crate = 0;
    int bestD = INT_MAX;
    if (c.objective == 13) {
        for (std::int32_t t = 0; t < std::int32_t(w.tiles.size()); ++t)
            if (w.tiles[std::size_t(t)].owner == from && goldTile(ctx, w, t))
                if (const int d = std::abs(t % w.width - cx) + std::abs(t / w.width - cy); d < bestD) { bestD = d; best = t; }
    } else {
        for (const Object& o : w.objects)
            if (o.owner == from && (c.objective == 14 ? o.book.kind == 4 : o.crate.is && o.carriedBy == 0)) {
                const std::int32_t t = (o.position.y / kTile) * w.width + o.position.x / kTile;
                if (const int d = std::abs(t % w.width - cx) + std::abs(t / w.width - cy); d < bestD) { bestD = d; best = t; crate = o.id; }
            }
    }
    if (best < 0 || !walkTo(ctx, c, JobKind::Steal, best)) return false;
    c.job.target = crate;
    return true;
}

// At the loot: gold up to what it can carry (the keeper loses all it takes,
// the thief keeps half), or the crate; then home.
void steal(SystemContext& ctx, Creature& c) {
    World& w = ctx.world;
    if (c.job.target != 0) {
        const auto it = std::find_if(w.objects.begin(), w.objects.end(), [&](const Object& o) { return o.id == c.job.target; });
        if (it == w.objects.end()) return;
        const Object taken = *it;
        w.objects.erase(it);
        if (taken.book.kind != 0) loseBook(ctx, taken.owner, taken.book);
        c.carriesCrate = true;  // loot in hand
    } else {
        const Tile& at = w.tiles[std::size_t(c.job.tile)];
        if (at.roomIndex < 0) return;
        const std::int32_t cap = std::max(ctx.statsOf(c).maxGoldHeld - std::int32_t(c.goldCarried), 0);
        std::int32_t taken = 0;
        for (const std::int32_t t : w.rooms[std::size_t(at.roomIndex)].tiles) {
            Tile& tile = w.tiles[std::size_t(t)];
            const std::int32_t take = std::min(tile.gold, cap - taken);
            tile.gold -= take;
            taken += take;
        }
        if (Player* p = w.player(at.owner)) p->gold -= taken;
        c.goldCarried = std::uint16_t(std::min<std::int32_t>(c.goldCarried + taken / 2, 0xFFFF));
    }
    raiseCreatureEvent(w, c, std::uint8_t(data::TriggerCondition::CreatureSteals));
    if (c.home >= 0) walkTo(ctx, c, JobKind::Escape, c.home);
}

// A route that may cut through rock (open 1, diggable rock 3), for a hero
// digger; false when even digging cannot reach.
bool tunnelRoute(const SystemContext& ctx, std::int32_t from, std::int32_t to, std::vector<std::int32_t>& path) {
    const World& w = ctx.world;
    std::vector<int> cost(w.tiles.size(), INT_MAX);
    std::vector<std::int32_t> prev(w.tiles.size(), -1);
    using Item = std::pair<int, std::int32_t>;
    std::priority_queue<Item, std::vector<Item>, std::greater<Item>> open;
    cost[std::size_t(from)] = 0;
    open.push({0, from});
    static constexpr int kD[4][2] = {{1, 0}, {-1, 0}, {0, 1}, {0, -1}};
    while (!open.empty()) {
        const auto [c, t] = open.top();
        open.pop();
        if (t == to) break;
        if (c != cost[std::size_t(t)]) continue;
        for (const auto& d : kD) {
            const int nx = t % w.width + d[0], ny = t / w.width + d[1];
            if (!w.inside(nx, ny)) continue;
            const std::int32_t n = ny * w.width + nx;
            const TerrainRule& r = ctx.rules[w.tiles[std::size_t(n)].terrain];
            const int step = !r.solid ? 1 : r.canDig() || n == to ? std::max(ctx.balance.policy.tunnelRockCost, 1) : -1;
            if (step < 0 || c + step >= cost[std::size_t(n)]) continue;
            cost[std::size_t(n)] = c + step;
            prev[std::size_t(n)] = t;
            open.push({c + step, n});
        }
    }
    if (cost[std::size_t(to)] == INT_MAX) return false;
    path.clear();
    for (std::int32_t t = to; t != -1; t = prev[std::size_t(t)]) path.push_back(t);
    std::reverse(path.begin(), path.end());
    return true;
}

// The digger's next step (0x485B80 / state 0xE0): the first solid tile on
// its route, dug from the open tile before it; false when it has a way.
bool tunnelStep(SystemContext& ctx, Creature& c) {
    World& w = ctx.world;
    const std::int32_t here = (c.position.y / kTile) * w.width + c.position.x / kTile;
    if (walkTo(ctx, c, JobKind::HeroMove, c.tunnelGoal)) { c.tunnelGoal = -1; return false; }  // through: walk on
    std::vector<std::int32_t> route;
    if (!tunnelRoute(ctx, here, c.tunnelGoal, route)) { c.tunnelGoal = -1; return false; }
    for (std::size_t i = 1; i < route.size(); ++i)
        if (ctx.rules[w.tiles[std::size_t(route[i])].terrain].solid) {
            if (!walkTo(ctx, c, JobKind::AttackWall, route[i - 1])) return false;
            c.job.target = EntityId(route[i]);  // the rock it digs
            return true;
        }
    c.tunnelGoal = -1;
    return false;
}

// Its party's digger (Creatures.kwd flag 0x1, a worker such as the Dwarf):
// itself, else its first follower that digs (0x485B80).
Creature* partyDigger(SystemContext& ctx, Creature& c) {
    constexpr std::uint32_t kDigs = 0x1;
    if (ctx.statsOf(c).flags & kDigs) return &c;
    for (Creature& f : ctx.world.creatures)
        if (f.leader == c.id && f.life.health > 0 && (ctx.statsOf(f).flags & kDigs)) return &f;
    return nullptr;
}

}  // namespace

// In an enemy's torture chamber or prison holding its side's captives: to one of them
// (0x4E8660, state 0x86); false when there is none or no way.
bool goRescue(SystemContext& ctx, Creature& c) {
    World& w = ctx.world;
    const std::int32_t here = (c.position.y / kTile) * w.width + c.position.x / kTile;
    const std::int32_t ri = w.tiles[std::size_t(here)].roomIndex;
    if (ri < 0) return false;
    const Room& room = w.rooms[std::size_t(ri)];
    if (room.owner == c.owner || (ctx.balance.kindOf(room.definition) != ctx.balance.tortureRoom && ctx.balance.kindOf(room.definition) != ctx.balance.prisonRoom)) return false;
    std::int32_t to = -1;
    for (const Creature& v : w.creatures)
        if (v.owner == c.owner && v.id != c.id && v.captive.place != Creature::Captivity::Place::None && v.carriedBy == 0) {
            const std::int32_t t = (v.position.y / kTile) * w.width + v.position.x / kTile;
            if (w.tiles[std::size_t(t)].roomIndex == ri) { to = t; break; }
        }
    if (to < 0 || (to != here && !walkTo(ctx, c, JobKind::Rescue, to))) return false;
    c.job.kind = JobKind::Rescue;
    c.job.tile = to;
    c.job.nextWork = 0;  // its half second starts on arrival
    return true;
}

// At its side's captives (0x484950): half a second on, every one on the tile goes free. True while waiting.
bool rescueAt(SystemContext& ctx, Creature& c) {
    World& w = ctx.world;
    if (c.job.nextWork == 0) { c.job.nextWork = w.tick + kTicksPerSecond / 2; return true; }
    if (w.tick < c.job.nextWork) return true;
    const std::int32_t here = (c.position.y / kTile) * w.width + c.position.x / kTile;
    for (Creature& v : w.creatures)
        if (v.owner == c.owner && v.id != c.id && v.captive.place != Creature::Captivity::Place::None &&
            (v.position.y / kTile) * w.width + v.position.x / kTile == here) {
            v.captive = {};
            v.position.z = 0;
            v.previous = v.position;
        }
    return false;
}

void runHeroes(SystemContext& ctx) {
    World& w = ctx.world;
    std::vector<EntityId> escaped;
    handOver(w);
    const std::uint64_t kRetryTicks = std::uint64_t(std::max(ctx.balance.policy.heroReplanTicks, 1));  // state 4 after a failed setJobId (0x477850)
    for (Creature& c : w.creatures) {
        if (!c.hero || c.inCombat() || c.life.health < 1 || c.helpless(w.tick)) continue;
        if (c.job.kind == JobKind::TollBell || c.job.kind == JobKind::CryptDance) continue;
        if (c.carriedBy != 0 || c.captive.place != Creature::Captivity::Place::None) continue;
        if (c.motion.activity == Activity::Walking) continue;
        const std::int32_t here = (c.position.y / kTile) * w.width + c.position.x / kTile;
        // Back at its hero lair: it stays until its health is full (state 0x10A).
        if (c.healing) {
            if (c.life.health < ctx.statsOf(c).hp) continue;
            c.healing = false;
            c.job = Job{};
        }
        // Work under way: rooms and walls, a theft, the way home.
        if ((c.job.kind == JobKind::AttackRoom || c.job.kind == JobKind::AttackWall) && here == c.job.tile && c.tunnelGoal < 0) {
            if (!serveAngry(ctx, c)) c.job = Job{};
            continue;
        }
        if (c.job.kind == JobKind::Steal && here == c.job.tile) { steal(ctx, c); continue; }
        // At its side's captives (0x484950): half a second on, every one on the tile goes free.
        if (c.job.kind == JobKind::Rescue && here == c.job.tile) { if (!rescueAt(ctx, c)) c.job = Job{}; continue; }
        if (c.job.kind != JobKind::Rescue && goRescue(ctx, c)) continue;
        if (c.job.kind == JobKind::Escape && here == c.job.tile) { escaped.push_back(c.id); continue; }
        // Arrived on its route: wait there, then on to the next waypoint (0x472150).
        if (c.job.kind == JobKind::HeroMove && here == c.job.tile && c.objective == 23 && c.leader == 0) {
            const data::ActionPoint* ap = actionPoint(w, c.objectiveActionPoint);
            c.job = Job{};
            // f40F = the next waypoint (0: the end of its route, it stays, state 0xE3)
            c.objectiveActionPoint = ap != nullptr ? ap->nextWaypoint : 0;
            if (ap != nullptr) c.job.nextWork = w.tick + ap->waitDelay;
            continue;
        }
        // A digger at its rock digs it, a turn at a time, as imps dig (0x4620F0).
        if (c.tunnelGoal >= 0 && c.job.kind == JobKind::AttackWall && here == c.job.tile) {
            if (!beginsTurn(w.tick, ctx.balance.workPeriodTicks)) continue;
            Tile& rock = w.tiles[std::size_t(c.job.target)];
            const TerrainRule& r = ctx.rules[rock.terrain];
            if (r.solid) {
                rock.health -= std::max(digRate(ctx, rock, r, c.owner, c.definition == ctx.balance.workerCreature), 1);
                if (rock.health > 0) continue;
                w.addEffect(r.destroyedEffect, World::tileCenter(std::int32_t(c.job.target) % w.width, std::int32_t(c.job.target) / w.width), c.owner);
                rock.terrain = r.destroyedType;
                rock.owner = kNeutralPlayer;
                rock.health = ctx.rules[rock.terrain].startingHealth;
            }
            c.job = Job{};
            tunnelStep(ctx, c);
            continue;
        }
        if (c.tunnelGoal >= 0 && c.job.kind != JobKind::AttackWall) {  // on its way through: the next step
            if (!tunnelStep(ctx, c) && c.tunnelGoal >= 0) c.job.nextWork = w.tick + kRetryTicks;
            continue;
        }
        const bool arrived = c.job.kind == JobKind::HeroMove && here == c.job.tile;
        if (!arrived && w.tick < c.job.nextWork) continue;
        c.job = Job{};
        c.job.nextWork = w.tick + kRetryTicks;  // if this plan fails
        // A follower keeps its place beside the leader while the leader stands.
        if (c.leader != 0) {
            const Creature* lead = nullptr;
            for (const Creature& o : w.creatures)
                if (o.id == c.leader && o.life.health > 0 && o.owner == c.owner && o.captive.place == Creature::Captivity::Place::None) lead = &o;
            if (lead == nullptr) {
                c.leader = 0;
            } else {
                const std::int32_t spot = followerSpot(ctx, *lead, c.positionInParty);
                if (spot != here && !walkTo(ctx, c, JobKind::HeroMove, spot)) c.job.nextWork = w.tick + kRetryTicks;
                continue;
            }
        }
        if ((c.objective == 11 || c.objective == 18 || c.objective == 19) && c.objectivePlayer == 0)
            c.objectivePlayer = strongestPlayer(ctx);  // kept for good (0x48BE20, only while +0x40D is 0)
        if (c.objective == 11 || c.objective == 12) {  // destroy rooms / walls
            c.grudge = victim(ctx, c);
            if (startAngryJob(ctx, c, c.objective)) continue;
        }
        const bool thief = c.objective == 13 || c.objective == 14 || c.objective == 17;
        if (thief && (c.goldCarried > 0 || c.carriesCrate) && c.home >= 0) {
            if (walkTo(ctx, c, JobKind::Escape, c.home)) continue;  // loot in hand: home
        } else if (thief && startSteal(ctx, c, victim(ctx, c))) {
            continue;
        }
        const std::int32_t goal = target(ctx, c);
        if (c.objective == 18) c.huntStarted = true;
        if (goal < 0 || goal == here) continue;
        if (walkTo(ctx, c, JobKind::HeroMove, goal)) continue;
        c.job.nextWork = w.tick + kRetryTicks;
        // No way there: its party's digger tunnels towards it (0x485B80).
        if (Creature* digger = partyDigger(ctx, c); digger != nullptr && digger->tunnelGoal < 0) {
            digger->tunnelGoal = goal;
            digger->job = Job{};
        }
    }
    // Thieves home with their loot leave the map with it (state a9).
    w.creatures.erase(std::remove_if(w.creatures.begin(), w.creatures.end(), [&](const Creature& c) {
                          return std::find(escaped.begin(), escaped.end(), c.id) != escaped.end();
                      }),
                      w.creatures.end());
}

}  // namespace dk2::game
