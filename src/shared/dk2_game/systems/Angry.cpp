// What angry creatures do to their keeper beyond leaving (DKII-DX.exe,
// angry jobs from setJobId 0x478800; target keeper 0x462660 / 0x50ea20):
//   target    the keeper it holds a grudge against: the one with the most
//             creature strength, its own keeper included (no filter);
//   rooms     (job 11, states b3-b5, action 0xb 0x497df0) the nearest room
//             tile of the target; each turn ATTACK_ROOM_HEALTH / 4 x 0.8 off
//             the tile's health; at nothing the tile is no room any more and
//             the attacker's; then the next tile;
//   walls     (job 12, b7-b9, action 9 0x498bb0) a wall of the target's
//             within 7 tiles of one of its rooms, from an open tile beside
//             it; DIG_ENEMY_WALL_HEALTH / 4 a turn; broken, it is ground;
//   rebels    (job 16, 0x475170 / state 0x10f) leave through a portal; with
//             none to reach they go over to the heroes.
// Stealing (13, 14, 17) only ever completes for hero thieves and attacking
// the heart (18, 19) only walks there: keepers' creatures never pick them.
// The grudge is 0x50EA20's strongest player (strongestPlayer: Creatures.kwd
// strength 0xF4C, every player, its own keeper and the heroes included); rooms
// are those with Rooms.kwd flag 0x80. NATIVE POLICY: the tile a room tile or
// wall turns into is its terrain's destroyed type; the rebel defects at once.
#include "dk2_game/systems/CreaturesSystems.h"

#include <algorithm>
#include <climits>
#include <cstdlib>

namespace dk2::game {
namespace {

constexpr std::int32_t kJobAttackRooms = 11, kJobAttackWalls = 12, kJobRebel = 16;
constexpr int kWallRings = 7;

PlayerId grudge(const SystemContext& ctx, Creature& c) {
    if (c.grudge != 0) return c.grudge;  // kept for good (0x48BE20)
    return c.grudge = strongestPlayer(ctx);
}

bool attackable(const SystemContext& ctx, const Room& r, PlayerId owner) {
    if (r.owner != owner || r.tiles.empty()) return false;
    const data::Definition* d = ctx.defs.rooms().find(r.definition);
    return d != nullptr && (RoomRule::from(*d).flags & 0x80u) != 0;  // Rooms.kwd flag 0x80 (0x4C60E0): the keepers' working rooms
}

bool attackRooms(SystemContext& ctx, Creature& c) {
    const World& w = ctx.world;
    const PlayerId t = grudge(ctx, c);
    const int cx = c.position.x / kTile, cy = c.position.y / kTile;
    std::int32_t best = -1;
    int bestD = INT_MAX;
    for (const Room& r : w.rooms) {
        if (!attackable(ctx, r, t)) continue;
        for (const std::int32_t tile : r.tiles) {
            const int d = std::abs(tile % w.width - cx) + std::abs(tile / w.width - cy);
            if (d < bestD) { bestD = d; best = tile; }
        }
    }
    return best >= 0 && walkTo(ctx, c, JobKind::AttackRoom, best);
}

bool attackWalls(SystemContext& ctx, Creature& c) {
    World& w = ctx.world;
    const PlayerId t = grudge(ctx, c);
    std::vector<const Room*> rooms;
    for (const Room& r : w.rooms)
        if (r.owner == t && !r.tiles.empty()) rooms.push_back(&r);
    if (rooms.empty()) return false;
    const Room& r = *rooms[w.rng.below(std::uint32_t(rooms.size()))];
    const std::int32_t centre = r.tiles[r.tiles.size() / 2];
    const int ox = centre % w.width, oy = centre / w.width;
    for (int ring = 1; ring <= kWallRings; ++ring)
        for (int dy = -ring; dy <= ring; ++dy)
            for (int dx = -ring; dx <= ring; ++dx) {
                if (std::max(std::abs(dx), std::abs(dy)) != ring) continue;
                const int x = ox + dx, y = oy + dy;
                if (!w.inside(x, y)) continue;
                const Tile& wall = w.tile(x, y);
                const TerrainRule& rule = ctx.rules[wall.terrain];
                if (wall.owner != t || !rule.solid || !rule.owned || rule.fixedHealth) continue;
                static constexpr int kSides[4][2] = {{1, 0}, {-1, 0}, {0, 1}, {0, -1}};
                for (const auto& s : kSides) {
                    const int sx = x + s[0], sy = y + s[1];
                    if (!w.inside(sx, sy) || ctx.rules[w.tile(sx, sy).terrain].solid || w.tile(sx, sy).owner != t) continue;
                    if (!walkTo(ctx, c, JobKind::AttackWall, sy * w.width + sx)) continue;
                    c.job.target = EntityId(y * w.width + x);  // the wall
                    return true;
                }
            }
    return false;
}

// The tile is no longer what it was: its terrain's destroyed type, owned by `owner`.
void breakTile(SystemContext& ctx, std::int32_t t, PlayerId owner) {
    World& w = ctx.world;
    Tile& tile = w.tiles[std::size_t(t)];
    const std::uint8_t to = ctx.rules[tile.terrain].destroyedType;
    if (!ctx.rules[to].known) return;
    tile.terrain = to;
    tile.owner = owner;
    tile.health = ctx.rules[to].startingHealth;
    tile.gold = 0;
    w.rebuildRooms(ctx.defs);
}

}  // namespace

bool startAngryJob(SystemContext& ctx, Creature& c, std::int32_t type) {
    switch (type) {
    case kJobAttackRooms: return attackRooms(ctx, c);
    case kJobAttackWalls: return attackWalls(ctx, c);
    case kJobRebel: c.owner = 1; c.hero = true; c.job = Job{}; return true;  // no portal to reach: over to the heroes
    default: return false;
    }
}

bool serveAngry(SystemContext& ctx, Creature& c) {
    World& w = ctx.world;
    if (!beginsTurn(w.tick, ctx.balance.workPeriodTicks)) return true;
    if (c.job.kind == JobKind::AttackRoom) {
        Tile& tile = w.tiles[std::size_t(c.job.tile)];
        if (tile.roomIndex < 0) return attackRooms(ctx, c);  // gone: the next one
        constexpr int kRoomDamageDivisor = 5;  // one fifth of the quantized ATTACK_ROOM_HEALTH
        const std::int32_t damage = -ctx.balance.variables.misc(data::Misc::ATTACK_ROOM_HEALTH, -1500) /
                                   kTurnsPerSecond * kTurnsPerSecond / kRoomDamageDivisor;
        tile.health -= std::max(damage, 1);
        if (tile.health <= 0) breakTile(ctx, c.job.tile, c.owner);
        return true;
    }
    if (c.job.kind == JobKind::AttackWall) {
        const std::int32_t t = std::int32_t(c.job.target);
        Tile& wall = w.tiles[std::size_t(t)];
        if (!ctx.rules[wall.terrain].solid) return attackWalls(ctx, c);
        wall.health -= std::max(-ctx.balance.variables.misc(data::Misc::DIG_ENEMY_WALL_HEALTH, -8) / 4, 1);
        if (wall.health <= 0) breakTile(ctx, t, 0);
        return true;
    }
    return false;
}

}  // namespace dk2::game
