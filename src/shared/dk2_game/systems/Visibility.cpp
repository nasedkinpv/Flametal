// Fog of war, as DKII-DX.exe keeps it: a sticky "explored" bit per tile
// (MyMapElement +9 & 0x20) and a sticky "perceived" bit (+0xB & 0x40);
// nothing is "currently visible" - an explored tile always shows what is
// there now. What explores:
//   start     (0x451FD0) each keeper's own tiles, and the 4 neighbours of
//             its open ones; ALWAYS_EXPLORED terrain; action points with
//             flag 0x10 (0x50C083); then the map border is cleared;
//   heart     (0x49D150) REVEAL_THROUGH_FOG_OF_WAR terrain within
//             DUNGEON_HEART_CLAIM_SCAN_RADIUS_TILES of the heart's centre;
//   land      (tickSlab 0x44FC40) a tile becoming a keeper's is explored;
//   sight     (0x48CC90) on entering a tile, a keeper's creature explores
//             what the cast (0x44E920) reaches in the square of radius
//             clamp(sight, 2, 7) tiles around it: never more than 5 tiles,
//             walls and shut doors seen and then hiding what is behind;
//             one tile of a Portal or Dungeon Heart shows the room;
//   scripts   RevealActionPoint {action point, 0 reveal / else conceal} (0x518AD0 case at 0x519257).
// Sight of Evil only lights a window for the eye (systems/Spells.cpp).
//   perceive (0x48CC90) each look also marks every tile whose centre is nearer than the creature's
//             perception (Creatures.kwd 0xD01, 6 tiles for all) as perceived, through walls: display
//             only - an unexplored perceived tile of REVEAL_THROUGH_FOG_OF_WAR terrain is drawn as
//             it is (native_game/FogOfWar.cpp).
// NATIVE POLICY: bits per keeper (the original keeps the local player's); the heart
// scan is at once (the original's 7 growing steps sit in a branch that, read
// statically, never runs at 4 turns a second - not confirmed in play).
// Decode notes: .cache/agent-fog/report.md.
#include "dk2_game/systems/CombatSystems.h"
#include "dk2_game/systems/LevelSystems.h"

#include "dk2_jobs/JobPool.h"

#include <algorithm>
#include <cmath>

namespace dk2::game {
namespace {

void explore(World& w, std::int32_t t, PlayerId p) { w.explored[t] |= std::uint8_t(1u << p); }

void exploreKeepers(World& w, std::int32_t t) {
    for (const Player& p : w.players)
        if (p.id >= kFirstKeeper) explore(w, t, p.id);
}

void seed(SystemContext& ctx) {
    World& w = ctx.world;
    for (std::int32_t t = 0; t < std::int32_t(w.tiles.size()); ++t) {
        const Tile& tile = w.tiles[t];
        const TerrainRule& r = ctx.rules[tile.terrain];
        if (r.alwaysExplored()) exploreKeepers(w, t);
        if (tile.owner < kFirstKeeper) continue;
        explore(w, t, tile.owner);
        if (r.solid || !w.skirmish) continue;  // the ring round them: skirmish and multiplayer only (0x451FD0, game types 2/3)
        const int x = t % w.width, y = t / w.width;
        for (const auto& [dx, dy] : {std::pair{1, 0}, {-1, 0}, {0, 1}, {0, -1}})
            if (w.inside(x + dx, y + dy)) explore(w, (y + dy) * w.width + x + dx, tile.owner);
    }
    for (const data::ActionPoint& ap : w.actionPoints)
        if (ap.flags & 0x10)
            for (int y = ap.y1; y <= ap.y2; ++y)
                for (int x = ap.x1; x <= ap.x2; ++x)
                    if (w.inside(x, y)) exploreKeepers(w, y * w.width + x);
    const int radius = ctx.balance.variables.misc(data::Misc::DUNGEON_HEART_CLAIM_SCAN_RADIUS_TILES, 15);
    for (const Room& r : w.rooms) {
        if (ctx.balance.kindOf(r.definition) != ctx.balance.heartRoom || r.owner < kFirstKeeper || r.tiles.empty()) continue;
        long sx = 0, sy = 0;
        for (const std::int32_t t : r.tiles) { sx += t % w.width; sy += t / w.width; }
        const int cx = int(sx / long(r.tiles.size())), cy = int(sy / long(r.tiles.size()));
        for (int y = cy - radius; y <= cy + radius; ++y)
            for (int x = cx - radius; x <= cx + radius; ++x)
                if (w.inside(x, y) && (x - cx) * (x - cx) + (y - cy) * (y - cy) <= radius * radius &&
                    ctx.rules[w.tile(x, y).terrain].revealThroughFog())
                    explore(w, y * w.width + x, r.owner);
    }
    for (int x = 0; x < w.width; ++x) w.explored[x] = w.explored[(w.height - 1) * w.width + x] = 0;
    for (int y = 0; y < w.height; ++y) w.explored[y * w.width] = w.explored[y * w.width + w.width - 1] = 0;
    w.fogSeeded = true;
}

// The sight cast's cells, nearest first, each with the arc of the 256 directions it covers and shuts
// when it blocks (CMap +0x124, built at 0x44EB94 and sorted by distance; read out of the executable -
// three cells at distance 5 are missing from it, as there).
struct CastCell { std::int8_t dx, dy; std::uint8_t first, last; };
constexpr CastCell kCast[] = {
  { 0, 0,  0,  0}, { 1, 0, 32, 96}, { 0, 1,224, 32}, { 0,-1, 96,160}, {-1, 0,160,224}, {-1, 1,205,243},
  { 1, 1, 13, 51}, {-1,-1,141,179}, { 1,-1, 77,115}, { 2, 0, 51, 77}, { 0,-2,115,141}, { 0, 2,243, 13},
  {-2, 0,179,205}, {-2, 1,200,224}, {-1, 2,224,248}, { 1, 2,  8, 32}, { 2, 1, 32, 56}, {-2,-1,160,184},
  { 2,-1, 72, 96}, { 1,-2, 96,120}, {-1,-2,136,160}, {-2, 2,213,234}, { 2, 2, 21, 42}, {-2,-2,149,170},
  { 2,-2, 85,106}, { 0,-3,120,136}, {-3, 0,184,200}, { 3, 0, 56, 72}, { 0, 3,248,  8}, {-3,-1,170,186},
  { 3,-1, 69, 85}, {-1, 3,234,250}, { 1, 3,  5, 21}, {-1,-3,133,149}, { 1,-3,106,122}, {-3, 1,197,213},
  { 3, 1, 42, 58}, {-3,-2,160,175}, {-2, 3,224,239}, { 2, 3, 16, 32}, { 3,-2, 80, 96}, { 2,-3, 96,111},
  {-2,-3,144,160}, {-3, 2,208,224}, { 3, 2, 32, 47}, { 0, 4,250,  5}, {-4, 0,186,197}, { 4, 0, 58, 69},
  { 0,-4,122,133}, {-4, 1,196,208}, { 4, 1, 47, 59}, {-4,-1,175,187}, {-1, 4,239,251}, { 1, 4,  4, 16},
  { 4,-1, 68, 80}, { 1,-4,111,123}, {-1,-4,132,144}, { 3,-3, 89,102}, {-3, 3,217,230}, { 3, 3, 25, 38},
  {-3,-3,153,166}, {-4, 2,205,217}, { 4, 2, 38, 51}, {-2, 4,230,243}, { 2, 4, 13, 25}, {-4,-2,166,179},
  { 4,-2, 77, 89}, {-2,-4,141,153}, { 2,-4,102,115}, { 4, 3, 32, 43}, { 0, 5,251,  4}, {-3, 4,224,235},
  { 3, 4, 20, 32}, {-4,-3,160,171}, { 4,-3, 84, 96}, { 0,-5,123,132}, {-5, 0,187,196}, { 5, 0, 59, 68},
};

// Explored for p; one tile of a Portal, Hero Portal or Dungeon Heart shows the whole room (0x454B80,
// rooms of tile construction 3, 4, 8).
void exploreSeen(SystemContext& ctx, std::int32_t t, PlayerId p) {
    World& w = ctx.world;
    if (w.explored[t] >> p & 1u) return;
    explore(w, t, p);
    const std::int32_t ri = w.tiles[std::size_t(t)].roomIndex;
    if (ri < 0) return;
    const Room& r = w.rooms[std::size_t(ri)];
    if (ctx.balance.kindOf(r.definition) == ctx.balance.portalRoom || ctx.balance.kindOf(r.definition) == ctx.balance.heartRoom ||
        (ctx.balance.heroPortalRoom != 0 && ctx.balance.kindOf(r.definition) == ctx.balance.heroPortalRoom))
        for (const std::int32_t o : r.tiles) explore(w, o, p);
}

// What a creature sees from its tile (0x48CC90, cast 0x44E920 / 0x44E7F0): the cells of the table in
// order, each seen if any direction of its arc is still open; solid ground and a shut door (not a
// barricade, not a blueprint - 0x4511A0) are seen and then shut their arc, as does the map's edge.
// Standing in a shut door it sees nothing.
// What a creature sees from where it stands, as an intent: the tiles its owner perceives (within its
// reach) and the tiles it sees (by the cast, nearest first) - read from the world as it is, nothing
// written. The looks of a tick are worked out side by side (the simulation's first parallel phase:
// each reads the frozen world and writes its own list) and then applied one creature after another
// in w.creatures order, which is what looking one after another did: a look reads the tiles, the
// doors and the creature, never what another look explored.
struct Looked {
    std::vector<std::int32_t> perceived, seen;
};
// `perceive(tile)` and `see(tile)` take what it finds, in the order it finds it: written straight into
// the world (one creature after another), or into its list (side by side).
template <class Perceive, class See> void look(const SystemContext& ctx, const Creature& c, Perceive&& perceive, See&& see) {
    const World& w = ctx.world;
    const int r = std::clamp(ctx.statsOf(c).sightTiles, 2, 7);
    const int cx = c.position.x / kTile, cy = c.position.y / kTile;
    const auto shutDoor = [&](int x, int y) {
        for (const Door& d : w.doors)
            if (d.x == x && d.y == y && !d.open && !d.blueprint && !d.barricade) return true;
        return false;
    };
    if (shutDoor(cx, cy)) return;
    if (const data::Definition* d = ctx.defs.creatures().find(c.definition); d != nullptr && d->raw.size() >= 0xD05 && c.owner < 8) {
        const std::int64_t reach = data::les32(d->raw.data() + 0xD01);  // 4096 a tile
        const int span = int(reach / kTile) + 1;
        for (int y = cy - span; y <= cy + span; ++y)
            for (int x = cx - span; x <= cx + span; ++x) {
                if (!w.inside(x, y)) continue;
                const std::int64_t dx = World::tileCenter(x, y).x - c.position.x, dy = World::tileCenter(x, y).y - c.position.y;
                if (dx * dx + dy * dy < reach * reach) perceive(y * w.width + x);
            }
    }
    bool open[256];
    std::fill(std::begin(open), std::end(open), true);
    see(cy * w.width + cx);
    for (std::size_t i = 1; i < std::size(kCast); ++i) {
        const CastCell& e = kCast[i];
        const int x = cx + e.dx, y = cy + e.dy;
        const auto arc = [&](auto&& each) {
            for (std::uint8_t a = e.first;; ++a) { each(a); if (a == e.last) break; }
        };
        if (!w.inside(x, y)) { arc([&](std::uint8_t a) { open[a] = false; }); continue; }
        bool seen = false;
        arc([&](std::uint8_t a) { seen = seen || open[a]; });
        if (seen && std::abs(e.dx) <= r && std::abs(e.dy) <= r) see(y * w.width + x);
        if (ctx.rules[w.tile(x, y).terrain].solid || shutDoor(x, y)) arc([&](std::uint8_t a) { open[a] = false; });
    }
}

}  // namespace

void revealActionPoint(SystemContext& ctx, std::uint8_t id, bool reveal) {
    World& w = ctx.world;
    if (!w.fogOfWar || w.explored.size() != w.tiles.size()) return;
    for (const data::ActionPoint& ap : w.actionPoints) {
        if (ap.id != id) continue;
        for (int y = ap.y1; y <= ap.y2; ++y)
            for (int x = ap.x1; x <= ap.x2; ++x)
                if (w.inside(x, y)) {
                    if (reveal) exploreKeepers(w, y * w.width + x);
                    else w.explored[y * w.width + x] = 0;
                }
    }
}

void runVisibility(SystemContext& ctx) {
    World& w = ctx.world;
    if (!w.fogOfWar) return;
    if (w.explored.size() != w.tiles.size()) {
        w.explored.assign(w.tiles.size(), 0);
        w.perceived.assign(w.tiles.size(), 0);
        w.fogSeeded = false;
    }
    if (!w.fogSeeded) seed(ctx);
    if (beginsTurn(w.tick, ctx.balance.workPeriodTicks)) {
        for (std::int32_t t = 0; t < std::int32_t(w.tiles.size()); ++t)
            if (w.tiles[t].owner >= kFirstKeeper) explore(w, t, w.tiles[t].owner);
        // NATIVE POLICY (allies_share_sight): what one ally has explored the other has too, each turn.
        // The original's allies share nothing (fog decode).
        if (ctx.balance.policy.alliesShareSight != 0)
            for (const auto& [a, b] : w.alliances) {
                if (a >= 8 || b >= 8) continue;
                const std::uint8_t both = std::uint8_t(1u << a | 1u << b);
                for (std::uint8_t& e : w.explored)
                    if (e & both) e |= both;
            }
    }
    // Tags put into the fog (list 11) meet what the tile is once it is seen:
    // one that cannot be dug loses its tag (the list's check of the tile,
    // 0x46CB80; NATIVE POLICY: once a second).
    if (beginsSecond(w.tick))
        for (std::int32_t t = 0; t < std::int32_t(w.tiles.size()); ++t) {
            Tile& tile = w.tiles[t];
            if (tile.tagged == 0) continue;
            const TerrainRule& r = ctx.rules[tile.terrain];
            if (r.canDig() || r.mineable()) continue;
            for (const Player& p : w.players)
                if (p.id >= kFirstKeeper && (tile.tagged >> p.id & 1u) && w.exploredBy(t, p.id))
                    tile.tagged = std::uint8_t(tile.tagged & ~(1u << p.id));
        }
    std::vector<Creature*> lookers;
    for (Creature& c : w.creatures) {
        if (c.owner < kFirstKeeper || c.hero || c.life.health < 1 || c.carriedBy != 0 ||
            c.captive.place != Creature::Captivity::Place::None)
            continue;
        // On a new tile; the original also looks each time its idle state runs (0x4773D0), which is how
        // a door that has opened is seen through. NATIVE POLICY: once a second in its place.
        const std::int32_t t = (c.position.y / kTile) * w.width + c.position.x / kTile;
        if (t == c.sightTile && (w.tick + c.id) % kTicksPerSecond != 0) continue;
        c.sightTile = t;
        lookers.push_back(&c);
    }
    // The looks. A crowd's are worked out side by side, each into its own list from the world as it
    // stands, and the lists applied in the creatures' order; fewer are made one after another on this
    // thread, straight into the world. Side by side only where it is a tick's worth (a crowd let loose
    // at once): for an ordinary tick's hundred looks it saved 0.06 ms of Level10's 0.29 and now and
    // then cost a tick of 5-15 ms - a worker asleep, or put aside mid-chunk, is waited for. The same
    // world either way: a look reads tiles, doors and its creature.
    constexpr std::size_t kSideBySide = 256;
    const bool together = lookers.size() > kSideBySide;
    std::vector<Looked> looked(together ? lookers.size() : 0);
    const SystemContext& frozen = ctx;
    if (together)
        jobs::pool().forEach(lookers.size(), 64, [&](std::size_t begin, std::size_t end) {
            for (std::size_t i = begin; i < end; ++i)
                look(frozen, *lookers[i], [&](std::int32_t p) { looked[i].perceived.push_back(p); }, [&](std::int32_t t) { looked[i].seen.push_back(t); });
        });
    for (std::size_t i = 0; i < lookers.size(); ++i) {
        Creature& c = *lookers[i];
        const std::int32_t t = c.sightTile;
        const auto perceive = [&](std::int32_t p) { w.perceived[std::size_t(p)] |= std::uint8_t(1u << c.owner); };
        const auto see = [&](std::int32_t seen) { exploreSeen(ctx, seen, c.owner); };
        if (together) {
            for (const std::int32_t p : looked[i].perceived) perceive(p);
            for (const std::int32_t seen : looked[i].seen) see(seen);
        } else {
            look(frozen, c, perceive, see);
        }
        if (c.life.shownLooks > 0 && c.life.shownTo < 8) {  // given away under torture: radius 1 to its torturer
            --c.life.shownLooks;
            const int x = t % w.width, y = t / w.width;
            for (int dy = -1; dy <= 1; ++dy)
                for (int dx = -1; dx <= 1; ++dx)
                    if (w.inside(x + dx, y + dy)) explore(w, (y + dy) * w.width + x + dx, c.life.shownTo);
        }
    }
}

}  // namespace dk2::game
