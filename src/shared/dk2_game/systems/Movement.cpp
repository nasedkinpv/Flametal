// Walks creatures along their paths with the original's pilot (creature
// +0x124, stepped by 0x4D4760 from 0x470CF5): a velocity steered by the sum of
// weighted behaviours (0x4D56E0): avoid_walls 0.6 (0x4D35C0), repel_obstacle
// 0.4 (0x4D31D0), follow_path 0.35 (0x4D3C40) and separation 0.13
// (0x4D2DF0). Each is clamped to the pilot's top force (+0xDE = 1.5 tiles a
// turn, 0x4D5B30), their sum is added to the velocity, the velocity clamped to
// its speed (+0xE2 = the creature's speed, 0x487AF6) and the step taken where
// the ground lets it (both axes, one, or the step turned a quarter, 0x4D4760).
// follow_path seeks its waypoint with a desired velocity of (1.02 - crowd) x
// the way to it (1.82 - crowd for a worker; 0x4D15E0's crowd), on the last
// one (not a worker) it arrives: toward it at min(speed, distance / 2) a turn.
// It walks only while facing its waypoint: turning (0x4B2AE0, at its turn
// rate), it brakes (steer = -velocity). When a path ends the creature becomes
// Idle; whoever gave it the path (a job, the wander behaviour) sees that on its
// next run.
// The waypoints are the original's gates (0x4CF490): along the way's portals
// between navigation regions (Navigation.h), the portal where the next one is
// no longer wholly seen from both apexes is a gate, its middle a waypoint
// (0x4D0240 at 0x2000 of 0x4000), its ends the apexes from then on; the way's
// end is the last. NATIVE POLICY: the regions are the original's rectangles
// without its triangulation, the route is the tile path (Pathfinding.h), not
// its best-first search over triangles (0x4CD000, costed by the class of the
// ground), and the gates are worked out afresh each tick from where the
// creature stands rather than five at a time (0x4D5100).
// The escaping pilot's wall-following term (avoid_walls, +0x10F & 2) is
// decoded: a push along the wall, to the side its next tiles leave open - but
// of 2 in 1/65536 tile (no shift to whole tiles), so nothing; not ported.
// The "blocker" in separation (0x4D2DF0 via 0x460F60/0x460F90): a push from
// the thing at creature +0x537 (timed by +0x539) within its +0x77B tiles and
// the creature's radius, 1/r - 1 like the separation; what sets +0x537 is not
// decoded, so it is not ported.
// The velocity is kept (CreatureMotion::velocityX/Y, a turn's way) and
// stepped once a turn as the original's: it gathers speed over a few turns
// and, braking, loses 35% of it a turn; between its turns a creature walks a
// turn's velocity spread over the turn's ticks. NATIVE POLICY
// (walk_brake_percent, 75): braking sheds 75% a turn and a walk's velocity
// ends with it - at the original's 35 creatures glide like skaters.
// Creatures do not collide; they are pushed apart where their bodies overlap
// (separation), so a crowd spreads instead of standing in one spot.
// Room furniture is in the way (0x4D12B0): a piece with Objects.kwd flag
// 0x4000 pushes a creature out of reach (half its width and half the
// creature's), one with 0x2000000 too does not let it in at all (walking, the
// pilot slides it along such a piece, 0x4D3020's contacts); a waypoint
// inside a piece's reach moves to its edge (0x4D1BC0), so a path through a
// furnished room goes round the pieces instead of into them; a walk to a
// work spot goes to the spot, not through the centre of its last tile.
#include "dk2_game/RoomFurniture.h"
#include "dk2_game/CreatureGrid.h"
#include "dk2_game/systems/CombatSystems.h"
#include "dk2_game/systems/CreaturesSystems.h"
#include "dk2_game/systems/RoomsSystems.h"

#include <algorithm>
#include <cmath>
#include <unordered_map>
#include <vector>

namespace dk2::game {

// A possessed creature walks where its keeper steers it: along its heading
// and sideways, sliding along walls, stopped by solid ground and doors it
// may not pass. NATIVE POLICY: the first-person control is ours.
void steer(SystemContext& ctx, Creature& c) {
    World& w = ctx.world;
    if (c.steer.forward == 0 && c.steer.side == 0) return;
    const double speed = static_cast<double>(ctx.statsOf(c).speed) * (10 + cryptPower(ctx,c.owner,CryptPower::Speed)) / 10 * c.speedPercent(w.tick) / 100 / kTicksPerSecond;
    const double h = c.motion.heading, f = c.steer.forward / 1000.0, s = c.steer.side / 1000.0;
    const double dx = (det::cos(h) * f - det::sin(h) * s) * speed, dy = (det::sin(h) * f + det::cos(h) * s) * speed;
    const auto open = [&](std::int32_t x, std::int32_t y) {
        const int tx = x / kTile, ty = y / kTile;
        return w.inside(tx, ty) && !ctx.rules[w.tile(tx, ty).terrain].solid && !doorBlocks(w, tx, ty, c.owner);
    };
    const std::int32_t nx = c.position.x + std::int32_t(std::lround(dx)), ny = c.position.y + std::int32_t(std::lround(dy));
    if (open(nx, c.position.y)) c.position.x = nx;  // each axis alone: it slides along a wall
    if (open(c.position.x, ny)) c.position.y = ny;
}

// Its walking speed: its own, or its party's (the slowest member's); half on water, half again on
// lava (0x48ABB0), not for those that fly (flag 0x2000).
// Walking, a party at its slowest's pace; running (fighting, or told to by ALTER_SPEED) at its
// RunSpeed (Creatures 0xEB8; 0x4887D0).
double walkSpeed(const SystemContext& ctx, const Creature& c) {
    const CreatureStats& s = ctx.statsOf(c);
    const std::int32_t own = s.speed;
    double speed = (c.running || c.inCombat() || c.job.kind == JobKind::ReportDanger) && s.runSpeed > 0 ? double(s.runSpeed)
                                                                  : static_cast<double>(c.partySpeed > 0 ? std::min(own, c.partySpeed) : own);
    const World& w = ctx.world;
    const int x = c.position.x / kTile, y = c.position.y / kTile;
    if (!(ctx.statsOf(c).flags & 0x2000u) && w.inside(x, y)) {
        const TerrainRule& r = ctx.rules[w.tile(x, y).terrain];
        if (r.water()) speed *= 0.5;
        else if (r.lava()) speed *= 1.5;
    }
    return speed * (10 + cryptPower(ctx, c.owner, CryptPower::Speed)) / 10;  // 0x4898B3
}

// The ground's harm, a turn at a time (0x488930): a creature that does not fly (0x2000), not down,
// on terrain with a damage d (Terrain.kwd 0x194: lava and water 100, a Hero Lair -67) takes d from
// the tile's owner - none on lava for the fire-proof (0x20), none on water for those it spares
// (0x10: all but vampires); a negative d heals.
void groundHarm(SystemContext& ctx) {
    World& w = ctx.world;
    if (!beginsTurn(w.tick, ctx.balance.workPeriodTicks)) return;
    for (Creature& c : w.creatures) {
        if (c.carriedBy != 0 || c.life.health < 1 || c.down(w.tick)) continue;
        const std::uint32_t flags = ctx.statsOf(c).flags;
        if (flags & 0x2000u) continue;
        const int x = c.position.x / kTile, y = c.position.y / kTile;
        if (!w.inside(x, y)) continue;
        const TerrainRule& r = ctx.rules[w.tile(x, y).terrain];
        const std::int32_t d = std::int16_t(r.damage);
        // The flags spare a creature the harm; a ground that heals (a mod's hot spring) heals them all.
        if (d == 0 || (d > 0 && ((r.lava() && (flags & 0x20u)) || (r.water() && (flags & 0x10u))))) continue;
        if (d > 0) hurtCreature(ctx, c, d, w.tile(x, y).owner);
        else c.life.health = std::min(c.life.health - d, ctx.statsOf(c).hp);
    }
}

namespace {

// Any overlap pushes at the full force (the original's product lacks its >> 16 at 0x4D2DB6, so it
// saturates): 1.5 x 0.13 against the path's 0.35 - a sideways step of 0.557 of its walk.
constexpr double kSeparationShare = 1.5 * 0.13 / 0.35;

// The pilot's behaviours and their weights (0x4D56E0: 0x9999, 0x5999, 0x2147 of 0x10000); its top
// force, 1.5 tiles a turn (+0xDE = 0x18000, 0x4D5B30). Velocities below are in units a turn.
constexpr double kWallsWeight = 0.6, kPathWeight = 0.35, kSeparationWeight = 0.13;  // repel_obstacle 0x6666 (0.4): see runMovement
constexpr double kMaxForce = 1.5 * kTile;

// The original's distance (0x4D4570): the longer side and half the shorter.
double octagonal(double dx, double dy) {
    const double ax = std::abs(dx), ay = std::abs(dy);
    return std::max(ax, ay) + std::min(ax, ay) / 2;
}

void clampLength(double& x, double& y, double most) {
    const double len = std::sqrt(x * x + y * y);
    if (len > most && len > 0) { x *= most / len; y *= most / len; }
}

// Whether the ground lets a creature of `owner` stand in tile (x, y) (the pilot's 0x6A11D0 test).
bool openTile(const SystemContext& ctx, int x, int y, PlayerId owner) {
    const World& w = ctx.world;
    return w.inside(x, y) && !ctx.rules[w.tile(x, y).terrain].solid && !w.tile(x, y).heartCore && !doorBlocks(w, x, y, owner);
}

// The avoid_walls behaviour (0x4D35C0) for a walk at (vx, vy) a turn: the point a turn ahead, pushed
// back twice as far as it goes past a wall's face less the creature's radius - the walls beside its
// tile in the way it is going, or, where only the tile diagonally ahead is solid, that corner: the
// ray's first touch of a circle of its radius round the corner (0x4D20F0) and its normal, the push
// twice the look-ahead's depth along it, less the velocity.
// NATIVE POLICY: the escaping pilot's wall-following term (+0x10F & 2) is not ported.
void wallsForce(const SystemContext& ctx, const Creature& c, double vx, double vy, double r, double& fx, double& fy) {
    fx = fy = 0;
    const int tx = c.position.x / kTile, ty = c.position.y / kTile;
    const double px = c.position.x, py = c.position.y, lx = px + vx, ly = py + vy;
    const int sx = vx < 0 ? -1 : 1, sy = vy < 0 ? -1 : 1;
    const bool openY = openTile(ctx, tx, ty + sy, c.owner), openXY = openTile(ctx, tx + sx, ty + sy, c.owner),
               openX = openTile(ctx, tx + sx, ty, c.owner);
    if (!openXY && openX && openY) {
        const double speed = std::sqrt(vx * vx + vy * vy);
        if (speed <= 0 || r <= 0) return;
        const double cx = double(tx + (sx > 0)) * kTile, cy = double(ty + (sy > 0)) * kTile;
        const double ux = vx / speed, uy = vy / speed, ox = px - cx, oy = py - cy;
        const double b = ox * ux + oy * uy, disc = b * b - (ox * ox + oy * oy - r * r);
        if (disc <= 0) return;
        const double t = -b - std::sqrt(disc);
        if (t <= 0 || t > speed) return;
        const double hx = px + ux * t, hy = py + uy * t, nx = (hx - cx) / r, ny = (hy - cy) / r;
        const double depth = (hx - lx) * nx + (hy - ly) * ny;
        fx = nx * 2 * depth - vx;
        fy = ny * 2 * depth - vy;
        return;
    }
    if (!openX) {
        const double face = sx < 0 ? double(tx) * kTile + r : double(tx + 1) * kTile - r;
        if (sx < 0 ? lx < face : lx > face) fx = (face - lx) * 2;
    }
    if (!openY) {
        const double face = sy < 0 ? double(ty) * kTile + r : double(ty + 1) * kTile - r;
        if (sy < 0 ? ly < face : ly > face) fy = (face - ly) * 2;
    }
}

// Someone else stands on the waypoint (0x4D2850: a thing within the walker's radius of it, by the
// octagonal distance): it moves on to the next one from 0.8 tile instead of 1.2 radii.
bool occupied(const World& w, const CreatureGrid& grid, const Creature& c, const Fixed3& at, double r) {
    bool found = false;
    grid.near(w, at.x, at.y, std::int32_t(std::ceil(r)) + 1, [&](const Creature& o) {
        if (!found && o.id != c.id && o.carriedBy == 0 && o.life.health > 0 && octagonal(o.position.x - at.x, o.position.y - at.y) <= r) found = true;
    });
    return found;
}

// The push on `c` from every creature whose body overlaps its own (0x4D2B80):
// none beyond the sum of the radii, growing as 1/sqrt(d/R) - 1 toward the
// centre, stronger from those ahead of it, and shared by size (table
// 0x6ED420, about other / (self + other)). In units of full force.
bool separation(const SystemContext& ctx, const CreatureGrid& grid, const Creature& c, double& fx, double& fy) {
    const World& w = ctx.world;
    const CreatureStats& mine = ctx.statsOf(c);
    fx = fy = 0;
    if (mine.flags & creature_flag::kHornedReaper) return false;
    grid.near(w, c.position.x, c.position.y, kTile, [&](const Creature& o) {
        if (o.id == c.id || o.life.health < 1 || o.carriedBy != 0) return;
        const std::int32_t ix = c.position.x - o.position.x, iy = c.position.y - o.position.y;
        if (std::abs(ix) > kTile || std::abs(iy) > kTile) return;
        const CreatureStats& theirs = ctx.statsOf(o);
        const double reach = (mine.width + theirs.width) / 2.0;
        const double ax = std::abs(ix), ay = std::abs(iy);
        const double d = std::max(ax, ay) + std::min(ax, ay) / 2;  // the original's octagonal distance
        if (reach <= 0 || d > reach) return;
        // Away from it; on one point each leaves on a bearing of its own (the golden angle by id).
        double ux = ix, uy = iy;
        if (ix == 0 && iy == 0) { ux = det::cos(c.id * 2.399963); uy = det::sin(c.id * 2.399963); }
        const double len = std::sqrt(ux * ux + uy * uy);
        ux /= len;
        uy /= len;
        const double ratio = d / reach;
        const double force = ratio < 0.01 ? 1.0 : std::min(1.0 / std::sqrt(ratio) - 1.0, 1.0);
        // Strongest from those behind it, 0.2 from those ahead (+away . its way, 0x4D2B80).
        const double ahead = (ux * det::cos(c.motion.heading) + uy * det::sin(c.motion.heading) + 1) / 2 + 0.2;
        const double share = double(theirs.sizeClass) / double(mine.sizeClass + theirs.sizeClass);
        fx += ux * force * ahead * share;
        fy += uy * force * ahead * share;
    });
    return fx != 0 || fy != 0;
}

// A piece of room furniture in the way: where, its half width, hard or not.
struct Obstacle { Fixed3 at; std::int32_t half = 0; bool hard = false; };
constexpr std::uint32_t kObjectPushes = 0x4000, kObjectSolid = 0x2000000;

// This tick's furniture by tile (RoomFurniture.h places it).
// ponytail: rebuilt every tick from the rooms; cache on rebuildRooms if a large map's rooms ever cost a frame.
std::unordered_map<std::int32_t, Obstacle> obstacles(const SystemContext& ctx) {
    std::unordered_map<std::int32_t, Obstacle> out;
    const World& w = ctx.world;
    for (const Room& r : w.rooms) {
        const data::Definition* def = ctx.defs.rooms().find(r.definition);
        if (def == nullptr) continue;
        for (const Furniture& f : roomFurniture(w, ctx.rules, *def, r)) {
            const data::Definition* o = ctx.defs.objects().find(f.object);
            if (o == nullptr || o->raw.size() < 0x348) continue;
            const std::uint32_t flags = data::le32(o->raw.data() + 0x344);
            if (!(flags & kObjectPushes)) continue;
            out[f.tile] = {World::tileCenter(f.tile % w.width, f.tile / w.width), data::les32(o->raw.data() + 0x32C) / 2, (flags & kObjectSolid) != 0};
        }
    }
    return out;
}

// Out of the furniture's reach (0x4D3020): a hard piece puts it on the edge
// at once, a soft one pushes it a step (0.4 of the path's 0.35) a tick.
void keepClear(const SystemContext& ctx, Creature& c, const std::unordered_map<std::int32_t, Obstacle>& in, double step);

// Steps `c` by (dx, dy) where the ground lets it: both, else one axis (0x48A27F). The tile it
// stands in never stops it (one born in its heart walks out of it). Returns what it took: 1 both,
// 2 x alone, 3 y alone, 0 the turned step or none.
enum : int { kSlidTurned = 0, kSlidBoth = 1, kSlidX = 2, kSlidY = 3 };
int slide(const SystemContext& ctx, Creature& c, double dx, double dy) {
    const World& w = ctx.world;
    const int hx = c.position.x / kTile, hy = c.position.y / kTile;
    const auto open = [&](std::int32_t x, std::int32_t y) {
        const int tx = x / kTile, ty = y / kTile;
        if (x < 0 || y < 0 || !w.inside(tx, ty)) return false;
        return (tx == hx && ty == hy) ||
               (!ctx.rules[w.tile(tx, ty).terrain].solid && !w.tile(tx, ty).heartCore && !doorBlocks(w, tx, ty, c.owner));
    };
    const std::int32_t nx = c.position.x + std::int32_t(std::lround(dx)), ny = c.position.y + std::int32_t(std::lround(dy));
    if (open(nx, ny)) { c.position.x = nx; c.position.y = ny; return kSlidBoth; }
    if (open(nx, c.position.y)) { c.position.x = nx; return kSlidX; }
    if (open(c.position.x, ny)) { c.position.y = ny; return kSlidY; }
    // the same step turned a quarter one way, then the other (0x4D4760)
    const std::int32_t rx = std::int32_t(std::lround(-dy)), ry = std::int32_t(std::lround(dx));
    if (open(c.position.x + rx, c.position.y + ry)) { c.position.x += rx; c.position.y += ry; }
    else if (open(c.position.x - rx, c.position.y - ry)) { c.position.x -= rx; c.position.y -= ry; }
    return kSlidTurned;
}

void keepClear(const SystemContext& ctx, Creature& c, const std::unordered_map<std::int32_t, Obstacle>& in, double step) {
    const World& w = ctx.world;
    const int tx = c.position.x / kTile, ty = c.position.y / kTile;
    for (int dy = -1; dy <= 1; ++dy)
        for (int dx = -1; dx <= 1; ++dx) {
            const auto it = in.find((ty + dy) * w.width + tx + dx);
            if (!w.inside(tx + dx, ty + dy) || it == in.end()) continue;
            const Obstacle& o = it->second;
            // The piece on its job's tile lets it near, on the way and at work (go-to flag 4: no obstacles near the target).
            if (it->first == c.job.tile || it->first == c.job.standTile) continue;
            const double reach = o.half + ctx.statsOf(c).width / 2.0;
            double ux = c.position.x - o.at.x, uy = c.position.y - o.at.y;
            const double d = std::sqrt(ux * ux + uy * uy);
            if (d >= reach - 1) continue;
            if (d < 1) { ux = det::cos(c.id * 2.399963); uy = det::sin(c.id * 2.399963); } else { ux /= d; uy /= d; }
            // NATIVE POLICY: beside the pilot's push and slide (runMovement), a step out of a piece's
            // reach - at once for a hard one - keeps every creature out of it.
            const double by = o.hard ? reach - d : std::min(reach - d, step * (0.4 / 0.35));
            Creature& self = const_cast<Creature&>(c);
            slide(ctx, self, ux * by, uy * by);
            // Walking on, it goes round the piece on the side of where it is
            // heading, not straight back into it (NATIVE POLICY: the half step).
            if (c.motion.activity == Activity::Walking && c.motion.next < c.motion.path.size()) {
                const std::int32_t t = c.motion.path[c.motion.next];
                const double hx = (t % w.width + 0.5) * kTile - c.position.x, hy = (t / w.width + 0.5) * kTile - c.position.y;
                double side = -uy * hx + ux * hy;
                if (side == 0) side = (c.id & 1) ? 1 : -1;
                const double k = (side > 0 ? 1.0 : -1.0) * step * 0.5;
                slide(ctx, self, -uy * k, ux * k);
            }
        }
}

// `target` (a waypoint) out of any piece's reach: false when no edge point will do.
bool edgeOfFurniture(const SystemContext& ctx, const Creature& c, const std::unordered_map<std::int32_t, Obstacle>& in, Fixed3& target) {
    const World& w = ctx.world;
    const CreatureMotion& m = c.motion;
    const double mine = ctx.statsOf(c).width / 2.0;
    const auto inside = [&](double x, double y, std::int32_t except, bool own) {  // within a piece's reach (`own`: the job's too)
        const int tx = int(x) / kTile, ty = int(y) / kTile;
        for (int dy = -1; dy <= 1; ++dy)
            for (int dx = -1; dx <= 1; ++dx) {
                const std::int32_t t = (ty + dy) * w.width + tx + dx;
                const auto it = w.inside(tx + dx, ty + dy) ? in.find(t) : in.end();
                if (it == in.end() || t == except || (!own && (t == c.job.tile || t == c.job.standTile))) continue;
                if (det::hypot(x - it->second.at.x, y - it->second.at.y) < it->second.half + mine) return t;
            }
        return std::int32_t(-1);
    };
    for (int round = 0; round < 3; ++round) {  // a piece's edge may lie in a neighbour's reach
        const std::int32_t hit = inside(target.x, target.y, -1, false);
        if (hit < 0) return true;
        const Obstacle& o = in.at(hit);
        const double reach = o.half + mine + 1;
        const Fixed3 next = m.next + 1 < m.path.size() ? World::tileCenter(m.path[m.next + 1] % w.width, m.path[m.next + 1] / w.width) : c.position;
        const double ax = c.position.x, ay = c.position.y, bx = next.x, by = next.y;
        double sx = bx - ax, sy = by - ay;
        const double sl = std::max(1.0, std::sqrt(sx * sx + sy * sy));
        sx /= sl;
        sy /= sl;
        const double dirs[4][2] = {{bx - o.at.x, by - o.at.y}, {ax - o.at.x, ay - o.at.y}, {-sy, sx}, {sy, -sx}};
        double best = 1e18;
        Fixed3 chosen = target;
        for (const auto& d : dirs) {
            const double len = std::sqrt(d[0] * d[0] + d[1] * d[1]);
            if (len < 1) continue;
            const double px = o.at.x + d[0] / len * reach, py = o.at.y + d[1] / len * reach;
            const int tx = int(px) / kTile, ty = int(py) / kTile;
            if (px < 0 || py < 0 || !w.inside(tx, ty) || ctx.rules[w.tile(tx, ty).terrain].solid || inside(px, py, hit, true) >= 0) continue;
            // Not through the piece: the way from the creature passes outside its reach.
            const double vx = px - ax, vy = py - ay, vl = vx * vx + vy * vy;
            const double k = vl > 0 ? std::clamp(((o.at.x - ax) * vx + (o.at.y - ay) * vy) / vl, 0.0, 1.0) : 0.0;
            if (det::hypot(ax + vx * k - o.at.x, ay + vy * k - o.at.y) < reach - kTile / 8.0) continue;
            const double cost = std::sqrt(vl) + det::hypot(bx - px, by - py);
            if (cost < best) { best = cost; chosen = {std::int32_t(std::lround(px)), std::int32_t(std::lround(py)), target.z}; }
        }
        if (best == 1e18) return false;
        target = chosen;
    }
    return inside(target.x, target.y, -1, false) < 0;
}

// The waypoints ahead of `c` (0x4CF490, 0x4D0240): the creature's way, as the navigation regions
// it crosses (Navigation.h), is a row of portals - the shared sides of one region and the next
// (where the path steps diagonally past a corner, through the region of a tile beside it). From two
// apexes, at first both the creature, a portal is let pass while the next one lies wholly inside
// the wedges both apexes see through it; where it does not, that portal is a gate: its middle is a
// waypoint (0x4D0240 at 0x2000 of 0x4000) and its ends are the apexes from then on. The way's end
// (its go-to target) is the last, a portal of one point. Writes up to `most` waypoints, the last
// the end if `end` comes back true. 0 when it stands outside the regions.
// NATIVE POLICY: the gates are not cut (0x4CFC50 keeps 15 tiles of a gate from its corner end,
// 0x4CFDA0 16 round where the triangle route crosses it: both only for gates of 8 tiles and more).
int gatesAhead(const SystemContext& ctx, const Navigation& nav, const Creature& c, const Fixed3& goal, double out[][2], int most, bool& end) {
    const World& w = ctx.world;
    const CreatureMotion& m = c.motion;
    end = false;
    std::int32_t prev = (c.position.y / kTile) * w.width + c.position.x / kTile;
    std::int32_t cur = nav.rectAt(prev);
    if (cur < 0 || most < 1) return 0;
    double lx = c.position.x, ly = c.position.y, rx = lx, ry = ly;  // the apexes
    double ax = 0, ay = 0, bx = 0, by = 0;                          // the portal let pass last
    bool portal = false;
    int written = 0;
    const auto inside = [](double ox, double oy, double px, double py, double qx, double qy, double tx, double ty) {
        return (px - ox) * (ty - oy) - (py - oy) * (tx - ox) >= 0 && (qx - ox) * (ty - oy) - (qy - oy) * (tx - ox) <= 0;
    };
    // The next portal (P, Q): false once `most` waypoints are written.
    const auto pass = [&](double px, double py, double qx, double qy) {
        if (portal && !(inside(lx, ly, ax, ay, bx, by, px, py) && inside(lx, ly, ax, ay, bx, by, qx, qy) &&
                        inside(rx, ry, ax, ay, bx, by, px, py) && inside(rx, ry, ax, ay, bx, by, qx, qy))) {
            out[written][0] = (ax + bx) / 2;
            out[written][1] = (ay + by) / 2;
            if (++written == most) return false;
            lx = ax; ly = ay; rx = bx; ry = by;
        }
        ax = px; ay = py; bx = qx; by = qy;
        portal = true;
        return true;
    };
    // The shared side of regions r -> s, its ends ordered for the wedge test (left of the way first).
    const auto side = [&](std::int32_t r, std::int32_t s, double& px, double& py, double& qx, double& qy) {
        const NavRect& a = nav.rect(r);
        const NavRect& b = nav.rect(s);
        if (a.x1 == b.x0 || b.x1 == a.x0) {
            const int y0 = std::max(a.y0, b.y0), y1 = std::min(a.y1, b.y1);
            if (y1 <= y0) return false;
            const double x = double(a.x1 == b.x0 ? a.x1 : a.x0) * kTile;
            const bool east = a.x1 == b.x0;
            px = qx = x;
            py = double(east ? y0 : y1) * kTile;
            qy = double(east ? y1 : y0) * kTile;
            return true;
        }
        if (a.y1 == b.y0 || b.y1 == a.y0) {
            const int x0 = std::max(a.x0, b.x0), x1 = std::min(a.x1, b.x1);
            if (x1 <= x0) return false;
            const double y = double(a.y1 == b.y0 ? a.y1 : a.y0) * kTile;
            const bool south = a.y1 == b.y0;
            py = qy = y;
            px = double(south ? x1 : x0) * kTile;
            qx = double(south ? x0 : x1) * kTile;
            return true;
        }
        return false;
    };
    double fx = goal.x, fy = goal.y;
    bool whole = true;
    const NavRect& start = nav.rect(cur);
    const int ex = m.path.back() % w.width, ey = m.path.back() / w.width;
    const bool within = ex >= start.x0 && ex < start.x1 && ey >= start.y0 && ey < start.y1;  // its end in its region: straight there
    for (std::size_t k = within ? m.path.size() : m.next, portals = 0; k < m.path.size(); ++k) {
        const std::int32_t t = m.path[k];
        const NavRect& in = nav.rect(cur);
        const int tx = t % w.width, ty = t / w.width;
        if (tx >= in.x0 && tx < in.x1 && ty >= in.y0 && ty < in.y1) { prev = t; continue; }  // still in its region
        const std::int32_t r = nav.rectAt(t);
        const auto stop = [&] { fx = (t % w.width + 0.5) * kTile; fy = (t / w.width + 0.5) * kTile; whole = false; };
        if (r < 0 || ++portals > 48) { stop(); break; }
        if (r == cur) { prev = t; continue; }
        double px, py, qx, qy;
        if (side(cur, r, px, py, qx, qy)) {
            if (!pass(px, py, qx, qy)) return written;
        } else {  // a diagonal step past a corner: through the region of a tile beside it
            const std::int32_t sides[2] = {(prev / w.width) * w.width + t % w.width, (t / w.width) * w.width + prev % w.width};
            bool through = false;
            for (const std::int32_t o : sides) {
                const std::int32_t ro = nav.rectAt(o);
                double sx, sy, ux, uy;
                if (ro < 0 || !side(cur, ro, px, py, qx, qy) || !side(ro, r, sx, sy, ux, uy)) continue;
                if (!pass(px, py, qx, qy) || !pass(sx, sy, ux, uy)) return written;
                through = true;
                break;
            }
            if (!through) { stop(); break; }
        }
        cur = r;
        prev = t;
    }
    if (!pass(fx, fy, fx, fy)) return written;
    out[written][0] = fx;
    out[written][1] = fy;
    end = whole;
    return written + 1;
}

}  // namespace

void runMovement(SystemContext& ctx) {
    World& w = ctx.world;
    groundHarm(ctx);
    const std::unordered_map<std::int32_t, Obstacle> furniture = obstacles(ctx);
    // The regions, covered again where the ground changed (every tick: a world restored between two
    // turns sees the same regions as one that ran on).
    std::vector<std::int32_t> pieces;
    for (const auto& [tile, piece] : furniture)
        if (piece.hard) pieces.push_back(tile);
    std::sort(pieces.begin(), pieces.end());
    const Navigation& nav = ctx.paths.navigation(w, pieces);
    CreatureGrid grid;  // who is near, kept as each one moves (the questions' answers as before, faster)
    grid.build(w);
    struct Regrid {  // at the end of a creature's turn, however it ends
        CreatureGrid& grid;
        const World& w;
        std::size_t i;
        ~Regrid() { grid.moved(w, i); }
    };
    for (std::size_t index = 0; index < w.creatures.size(); ++index) {
        Creature& c = w.creatures[index];
        const Regrid regrid{grid, w, index};
        // Falling from the hand (state 0x4C): GRAVITY_CONSTANT a turn^2 (0x4B2030), about two turns from 2
        // tiles; on the floor a thud, then what the drop gave it to do.
        if (c.position.z > 0 && c.carriedBy == 0 && c.captive.place != Creature::Captivity::Place::Torture) {
            c.life.fallSpeed += std::max(1, ctx.balance.variables.misc(data::Misc::GRAVITY_CONSTANT, 240) * 256 / 16 / 25);
            c.position.z = std::max(c.position.z - c.life.fallSpeed, 0);
            if (c.position.z == 0) {
                c.life.fallSpeed = 0;
                w.addSound(data::DefinitionKind::Creatures, c.definition, SoundEvent::Drop, c.position);
            }
            continue;
        }
        if (c.inCombat()) c.running = false;  // a fight's end sets it walking (0x47A980)
        CreatureMotion& m = c.motion;
        // Possessed, its keeper walks it, not the pilot: none of the pilot's way is left on its release.
        // NATIVE POLICY (the first-person control is ours).
        if (c.possessed) { m.velocityX = m.velocityY = 0; if (!c.frozen(w.tick)) steer(ctx, c); continue; }
        if (c.frozen(w.tick)) continue;
        if (m.activity != Activity::Walking) {
            // Standing to fight, its pilot starts afresh (0x488930 resets it at 0x48A422 as it takes up
            // a fight); a walk's last velocity is otherwise kept for the next (0x4D59A0 keeps it).
            if (c.inCombat() || ctx.balance.policy.walkBrakePercent > 35) m.velocityX = m.velocityY = 0;  // NATIVE: not above the original's brake
            if (c.job.atSpot && c.position.x == c.job.spot.x && c.position.y == c.job.spot.y)  // at work: it faces its furniture
                m.heading = static_cast<float>(det::atan2(double(c.job.faces.y - c.position.y), double(c.job.faces.x - c.position.x)));
            // Standing with nothing to do, or standing to fight (not a worker: the original steers imps only on
            // their way): it makes room - a crowd round one foe spreads instead of striking from inside each other.
            double fx = 0, fy = 0;
            if ((c.job.kind == JobKind::None || c.job.kind == JobKind::Fight) && c.life.health > 0 && c.carriedBy == 0 && !(isWorker(ctx, c) && c.owner >= kFirstKeeper) &&
                c.captive.place == Creature::Captivity::Place::None && !c.helpless(w.tick) && separation(ctx, grid, c, fx, fy)) {
                const double step = walkSpeed(ctx, c) * c.speedPercent(w.tick) / 100 / kTicksPerSecond * kSeparationShare;
                const double len = std::sqrt(fx * fx + fy * fy);
                slide(ctx, c, fx / len * step, fy / len * step);
            }
            continue;
        }
        const CreatureStats& stats = ctx.statsOf(c);
        const bool worker = (stats.flags & 0x1u) != 0;
        const double radius = stats.width / 2.0;
        const double budget = walkSpeed(ctx, c) * c.speedPercent(w.tick) / 100 / kTicksPerSecond;
        const std::uint32_t turnTicks = turnPeriod(ctx.balance.workPeriodTicks);
        const double top = budget * turnTicks;  // the pilot's speed, a turn (+0xE2)
        m.blockedBy = 0;
        // A turn's way made or not (0x4D4760): stuck at 5 of 15, it plans again and escapes; out at 2.
        // NATIVE POLICY: way made toward its waypoint - one shoved back and forth between a piece of
        // furniture and its waypoint moved every turn, yet got nowhere and never escaped.
        if (beginsTurn(w.tick, ctx.balance.workPeriodTicks)) {
            bool moved = std::abs(c.position.x - m.lastTurnAt.x) + std::abs(c.position.y - m.lastTurnAt.y) > kTile / 64;
            if (moved && m.next < m.path.size()) {
                const std::int32_t t = m.path[m.next];
                const Fixed3 wp = c.job.atSpot && m.next + 1 == m.path.size() ? c.job.spot : World::tileCenter(t % w.width, t / w.width);
                const double tx = wp.x - m.lastTurnAt.x, ty = wp.y - m.lastTurnAt.y, tl = std::sqrt(tx * tx + ty * ty);
                const double along = tl > 0 ? ((c.position.x - m.lastTurnAt.x) * tx + (c.position.y - m.lastTurnAt.y) * ty) / tl : 0.0;
                moved = tl <= kTile / 64 || along > kTile / 64;
            }
            m.stuck = std::uint16_t(((m.stuck << 1) | (moved ? 0 : 1)) & 0x7FFF);
            m.lastTurnAt = c.position;
            const int count = __builtin_popcount(m.stuck);
            if (count >= 5 && !m.escaping && !m.path.empty()) {
                m.escaping = true;
                const std::int32_t goal = m.path.back();
                std::vector<std::int32_t> again;
                if (ctx.paths.find(w, c.position.x / kTile, c.position.y / kTile, goal % w.width, goal / w.width, c.owner, again, 6000, ctx.statsOf(c).flags)) {
                    m.path = std::move(again);
                    m.next = 0;
                }
            } else if (count <= 2) {
                m.escaping = false;
            }
        }
        // Its way's end: its job's spot on its last tile (a sub-tile go-to target, 0x471890), else
        // the last tile's middle. NATIVE POLICY: a walk to its spot is the original's go-to with
        // flags 0x68 (pilot flags 1 | 4 | 8: reached within 0.1 radius, set on it when a step would
        // pass it, no separation near it); the decoded go-tos are not tied to Flametal's jobs.
        const bool precise = c.job.atSpot;
        const auto waypoint = [&](std::size_t i) {
            const std::int32_t t = m.path[i];
            return precise && i + 1 == m.path.size() ? c.job.spot : World::tileCenter(t % w.width, t / w.width);
        };
        // Its way so far: past the tiles of its path in the region it stands in (it walks straight
        // across a region; the last tile stays until it is there).
        {
            const std::int32_t here = nav.rectAt((c.position.y / kTile) * w.width + c.position.x / kTile);
            const std::size_t until = std::min<std::size_t>(m.next + 8, m.path.empty() ? 0 : m.path.size() - 1);
            for (std::size_t k = m.next; k < until && here >= 0; ++k)
                if (nav.rectAt(m.path[k]) == here) m.next = std::uint32_t(k + 1);
        }
        Fixed3 target{};
        bool steering = false, last = false;
        if (m.next < m.path.size()) {
            const std::int32_t t = m.path[m.next];
            // An enemy door stops it at the tile edge until it is broken; its own keeper's or an ally's locked one
            // (locked after this way was planned) ends the way there, to be planned again.
            if (doorBlocks(w, t % w.width, t / w.width, c.owner)) {
                bool own = false;
                for (const Door& d : w.doors)
                    if (d.x == t % w.width && d.y == t / w.width && !d.blueprint) { m.blockedBy = d.id; own = allied(w, d.owner, c.owner); }
                if (own) {
                    m.blockedBy = 0;
                    m.path.clear();
                    m.next = 0;
                    m.activity = Activity::Idle;
                }
            } else {
                double ahead[3][2];
                bool end = false;
                const Fixed3 goal = waypoint(m.path.size() - 1);
                const int count = gatesAhead(ctx, nav, c, goal, ahead, 3, end);
                int at = 0;
                const auto pick = [&](int i) {
                    if (count == 0) {  // outside the regions: the next tile's middle (its spot on the last)
                        target = waypoint(m.next);
                        last = m.next + 1 == m.path.size();
                    } else {
                        target = {std::int32_t(std::lround(ahead[i][0])), std::int32_t(std::lround(ahead[i][1])), c.position.z};
                        last = end && i + 1 == count;
                    }
                };
                pick(0);
                // A waypoint inside a piece's reach (not its own work's) moves to
                // its edge (0x4D1BC0: centre + direction * (its radius + the
                // creature's)). NATIVE POLICY on the direction: of the points
                // toward the next waypoint, toward the creature and to either side,
                // the shortest way round that is open ground, clear of other
                // pieces and not through this one; none: on to the next waypoint.
                const auto clearOfFurniture = [&] {
                    const bool spot = precise && last;  // its work's own place: beside a piece by design
                    return spot || m.escaping || edgeOfFurniture(ctx, c, furniture, target);
                };
                if (!clearOfFurniture() && at + 1 < count) {
                    pick(++at);
                    clearOfFurniture();
                }
                const double near = octagonal(target.x - c.position.x, target.y - c.position.y);
                // On to the next waypoint once near this one (0x4D3C40): a worker within half a tile, the
                // rest within 1.2 radii, or 0.8 tile when someone stands on it (0x4D2850). The last is
                // reached within 0.1 tile (a worker) or, below 0.38 tile a turn, half its radius (the rest;
                // a tenth of it with go-to flag 1).
                if (!last) {
                    if (at + 1 < count && (worker ? near < kTile / 2.0 : near < 1.2 * radius || (near < 0.8 * kTile && occupied(w, grid, c, target, radius)))) {
                        pick(++at);
                        if (!clearOfFurniture() && at + 1 < count) {
                            pick(++at);
                            clearOfFurniture();
                        }
                    }
                    steering = true;
                } else if (worker ? near < kTile / 10.0
                                  : near < radius * (precise ? 0.1 : 0.5) && det::hypot(double(m.velocityX), double(m.velocityY)) < 0.38 * kTile) {
                    m.next = std::uint32_t(m.path.size());
                } else {
                    steering = true;
                }
            }
        }
        // follow_path's desired velocity (0x4D3C40), a turn: toward the waypoint while it faces it.
        double vx = 0, vy = 0;
        bool desired = false;
        if (steering) {
            const double dx = target.x - c.position.x, dy = target.y - c.position.y;
            const double dist = std::sqrt(dx * dx + dy * dy);
            bool facing = true;
            // It faces its waypoint before it walks on (0x4B2AE0): turning at its own rate; still
            // turning, it brakes.
            if (dist > kTile / 16.0) {
                const double want = det::atan2(dy, dx);
                const double diff = std::remainder(want - m.heading, 6.283185307179586);
                const double turn = stats.turnRate * (3.14159265358979 / 1024.0) / kTicksPerSecond;
                if (std::abs(diff) > turn) {
                    m.heading = static_cast<float>(m.heading + (diff > 0 ? turn : -turn));
                    facing = false;
                } else {
                    m.heading = static_cast<float>(want);
                }
            }
            if (facing && dist > 0) {
                desired = true;
                if (!worker && last) {  // arrival: min(speed, distance / 2) a turn
                    const double speed = std::min(top, dist / 2);
                    vx = dx / dist * speed;
                    vy = dy / dist * speed;
                } else {
                    // Seek: 1.02 (a worker 1.82) less the crowd at the waypoint times the way to it
                    // (0x4D15E0: the radii, in tiles, of those within 0.475 tile of it, to 1).
                    double crowd = 0;
                    grid.near(w, target.x, target.y, kTile * 475 / 1000, [&](const Creature& o) {
                        if (o.id != c.id && o.carriedBy == 0 && o.life.health > 0 && std::abs(o.position.x - target.x) <= kTile * 475 / 1000 &&
                            std::abs(o.position.y - target.y) <= kTile * 475 / 1000)
                            crowd += ctx.statsOf(o).width / 2.0 / kTile;
                    });
                    const double k = (worker ? 1.82 : 1.02) - std::min(crowd, 1.0);
                    vx = dx * k;
                    vy = dy * k;
                }
            }
        }
        if (m.next < m.path.size() && c.life.health > 0) {
            // The pilot's step, once a turn (0x4D4760): each behaviour clamped to the top force,
            // weighted, summed and clamped again, added to the velocity, the velocity clamped to its
            // speed. NATIVE POLICY: a creature's turn falls on its own tick of the turn (by id), so
            // the crowd's steering is spread over the turn's ticks.
            if ((w.tick + c.id) % turnTicks == 0) {
                const double ux = m.velocityX, uy = m.velocityY;
                // follow_path: the desired velocity less the velocity; -velocity (it brakes) when it
                // may not walk on - turning to its waypoint, at a door, out of waypoints.
                double px = (desired ? vx : 0) - ux, py = (desired ? vy : 0) - uy;
                clampLength(px, py, kMaxForce);
                // avoid_walls, looking a turn ahead at its velocity.
                double wx = 0, wy = 0;
                wallsForce(ctx, c, ux, uy, radius, wx, wy);
                clampLength(wx, wy, kMaxForce);
                // separation, at the top force (see kSeparationShare), except on the last stretch
                // to its goal (within its radius + half a tile: path flag 8), where several may stand
                // on one work point.
                const Fixed3 goal = World::tileCenter(m.path.back() % w.width, m.path.back() / w.width);
                const double gx = goal.x - c.position.x, gy = goal.y - c.position.y;
                const double clear = radius + kTile / 2.0;
                double fx = 0, fy = 0, sx = 0, sy = 0;
                if (gx * gx + gy * gy > clear * clear && separation(ctx, grid, c, fx, fy)) {
                    const double len = std::sqrt(fx * fx + fy * fy);
                    sx = fx / len * kMaxForce;
                    sy = fy / len * kMaxForce;
                }
                // repel_obstacle (0x4D31D0, 0.4): room furniture within its reach (the piece's half width
                // and the creature's, 0x4D3020): a soft piece pushes it off at the top force, a hard one
                // (Objects.kwd 0x2000000) is a contact, at most 12; none on the last stretch (its last
                // waypoint within its radius and a tile) nor escaping. Its own work's pieces let it near.
                // NATIVE POLICY: the soft push is keepClear's step (below), not this force: with the
                // pieces outside the regions a waypoint behind one would hold it there.
                double contacts[12][2];
                int touching = 0;
                if (!m.escaping && !(last && octagonal(target.x - c.position.x, target.y - c.position.y) <= radius + kTile)) {
                    const int cx = c.position.x / kTile, cy = c.position.y / kTile;
                    for (int dy = -1; dy <= 1; ++dy)
                        for (int dx = -1; dx <= 1; ++dx) {
                            if (!w.inside(cx + dx, cy + dy)) continue;
                            const auto it = furniture.find((cy + dy) * w.width + cx + dx);
                            if (it == furniture.end() || it->first == c.job.tile || it->first == c.job.standTile) continue;
                            const Obstacle& o = it->second;
                            double nx = c.position.x - o.at.x, ny = c.position.y - o.at.y;
                            const double d = std::sqrt(nx * nx + ny * ny);
                            if (d > o.half + radius) continue;
                            if (d < 1) { nx = det::cos(c.id * 2.399963); ny = det::sin(c.id * 2.399963); } else { nx /= d; ny /= d; }
                            if (o.hard && touching < 12) { contacts[touching][0] = nx; contacts[touching][1] = ny; ++touching; }
                        }
                }
                // NATIVE POLICY (walk_brake_percent): braking - it may not walk on - sheds that much a turn,
                // not the path weight's 35% (the creature glides on as on ice).
                const double pathWeight = desired ? kPathWeight : std::clamp(ctx.balance.policy.walkBrakePercent, 0, 100) / 100.0;
                double tx = pathWeight * px + kWallsWeight * wx + kSeparationWeight * sx,
                       ty = pathWeight * py + kWallsWeight * wy + kSeparationWeight * sy;
                // At a hard piece (0x4D4760, the contacts last to first): going into it (steering and
                // velocity along its normal under 0.05 tile a turn), both lose that part and it slides
                // along the piece, the way it was going, at the top force.
                double vx0 = ux, vy0 = uy, slideX = 0, slideY = 0;
                for (int i = touching - 1; i >= 0; --i) {
                    const double nx = contacts[i][0], ny = contacts[i][1];
                    if ((tx + vx0) * nx + (ty + vy0) * ny >= 0.05 * kTile) continue;
                    const double ts = tx * nx + ty * ny, vs = vx0 * nx + vy0 * ny;
                    tx -= nx * ts; ty -= ny * ts;
                    vx0 -= nx * vs; vy0 -= ny * vs;
                    double gx = -ny, gy = nx;
                    if ((tx + vx0) * gx + (ty + vy0) * gy < 0) { gx = -gx; gy = -gy; }
                    slideX += gx * kMaxForce;
                    slideY += gy * kMaxForce;
                }
                tx += slideX;
                ty += slideY;
                clampLength(tx, ty, kMaxForce);
                double nx = vx0 + tx, ny = vy0 + ty;
                clampLength(nx, ny, top);
                m.velocityX = static_cast<float>(nx);
                m.velocityY = static_cast<float>(ny);
            }
            // Go-to flag 4 (0x4D4760): on its last waypoint, a step that would pass it sets it there
            // and stops it.
            const double stepX = m.velocityX / turnTicks, stepY = m.velocityY / turnTicks;
            if (precise && last && steering &&
                octagonal(target.x - c.position.x, target.y - c.position.y) < octagonal(stepX, stepY)) {
                c.position.x = target.x;
                c.position.y = target.y;
                m.velocityX = m.velocityY = 0;
            }
            // A turn's velocity over its ticks; a wall across one axis takes that axis's velocity.
            if (m.velocityX != 0 || m.velocityY != 0) {
                const int took = slide(ctx, c, m.velocityX / turnTicks, m.velocityY / turnTicks);
                if (took == kSlidX) m.velocityY = 0;
                else if (took == kSlidY) m.velocityX = 0;
            }
        }
        // Its job's own spot in the last tile: on to it, straight (0x471890 with a sub-tile target).
        if (m.blockedBy == 0 && m.next >= m.path.size() && c.job.atSpot && budget > 0.0) {
            const double dx = c.job.spot.x - c.position.x, dy = c.job.spot.y - c.position.y;
            const double dist = std::sqrt(dx * dx + dy * dy);
            if (dist > budget) {
                c.position.x += static_cast<std::int32_t>(std::lround(dx / dist * budget));
                c.position.y += static_cast<std::int32_t>(std::lround(dy / dist * budget));
                m.heading = static_cast<float>(det::atan2(dy, dx));
                continue;
            }
            c.position.x = c.job.spot.x;
            c.position.y = c.job.spot.y;
            m.heading = static_cast<float>(det::atan2(double(c.job.faces.y - c.position.y), double(c.job.faces.x - c.position.x)));  // turns to it (0x4B2AE0)
        }
        if (m.blockedBy == 0 && m.next >= m.path.size()) {
            m.activity = Activity::Idle;
            m.path.clear();
            m.next = 0;
            m.idleUntil = w.tick + static_cast<std::uint64_t>(w.rng.range(1, 4)) * kTicksPerSecond;
        }
    }
    // Room furniture keeps them out (not one lying on a wheel or carried; the
    // piece a creature works at lets it near, keepClear).
    for (Creature& c : w.creatures) {
        if (c.carriedBy != 0 || c.life.health < 1 || c.captive.place == Creature::Captivity::Place::Torture ||
            (c.job.kind == JobKind::Torture && !c.job.atSpot) || c.frozen(w.tick) || c.motion.escaping)
            continue;
        keepClear(ctx, c, furniture, walkSpeed(ctx, c) * c.speedPercent(w.tick) / 100 / kTicksPerSecond);
    }
}

}  // namespace dk2::game
