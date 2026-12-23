// Creatures arriving through portals, as DKII-DX.exe runs it
// (tickEntranceOrHeroPortal 0x4DBBE0, choice 0x4DBF90, spawn 0x4DC9A0):
//   timer     each owned portal of a keeper still playing (neutral portals do
//             nothing until claimed) tries every (n^2 + ENTRANCE_GENERATION_
//             SPEED_SECONDS) seconds, n = creatures it has brought, and
//             restarts whether or not one came;
//   limit     CREATURES_SUPPORTED_BY_FIRST_PORTAL + (portals - 1) x
//             PER_ADDITIONAL_PORTAL creatures that came through a portal;
//   who       types in the keeper's pool (count > 0) that arrive by portal
//             (Creatures.kwd flag 0x400, not 0x8000000) and whose attractions
//             hold (0x4DC810: room tiles, gold, mana; the creature rule is
//             computed and ignored); weight (1/4096): a Lair-loving type 1.0,
//             else the total capacity of its favourite room's rooms minus 1.0
//             per such creature already owned; a newly eligible type (not
//             loving the Lair, after the first tick) x200 once, then x9 .. x1;
//             a type that just left weight 0, then /9 .. /1; drawn in
//             proportion; after each attempt with candidates the multipliers
//             and divisors fall by 1.0 (0x4DBD90);
//   spawn     at the portal's centre, level 1, the pool count down, marked as
//             having come through a portal.
// NATIVE POLICY: a room's capacity is its tile count (CRoom 0x4DCE70; Prison
// and Combat Pit count their interior, a Temple counts 2 with its altar,
// taken as standing once it has an interior);
// a Hero Portal (room 25) is a Portal too (the same handlers, 0x6A1EC8): it
// brings its owner the types with the hero-portal bit (Creatures.kwd 0x1545
// & 0x8: the nine heroes) where a Portal brings flag 0x400's, from the same
// pool, and both kinds count for the limit; no arrival warnings or rise;
// the draw uses the world's random numbers.
// Unique creatures (0x4DCF50, before the normal choice): outside the
// campaign, with no lair place short, the first unique (Creatures.kwd 32..44
// in table order) not yet granted whose room pattern holds (0x4DD130: a
// room of the key type and exact size; from its top-left - walking up, else
// left, while still in it - every grid cell a room of that type, any owner)
// comes to the portal at once, ignoring the pool and the limit; a Portal's
// timer then restarts and nobody else comes that time. NATIVE POLICY: the
// campaign test is "not a skirmish game" (My Pet Dungeon and multiplayer
// are not told apart yet); no speech or arrival notice.
#include "dk2_game/systems/CreaturesSystems.h"
#include "dk2_game/systems/LevelSystems.h"
#include "dk2_game/systems/RoomsSystems.h"

#include <algorithm>

namespace dk2::game {
namespace {

constexpr std::uint32_t kArrivesByPortal = 0x400, kNeverArrives = 0x8000000;
constexpr std::int32_t kOne = 0x1000;  // 1.0 in the original's fixed point
constexpr std::int32_t kTen = 10 * kOne;

bool attracted(const SystemContext& ctx, const Player& p, const CreatureStats& s) {
    for (const CreatureStats::Attraction& a : s.attraction) {
        using T = CreatureStats::AttractionType;
        if (a.type == T::Room) {
            std::size_t tiles = 0;
            for (const Room& r : ctx.world.rooms)
                if (r.owner == p.id && ctx.balance.isRoom(r.definition, a.room)) tiles += r.tiles.size();
            if (tiles < std::max<std::size_t>(a.minTiles, 1)) return false;
        }
        if (a.type == T::Gold && p.gold < std::int64_t(a.amount)) return false;
        if (a.type == T::Mana && p.mana < std::int64_t(a.amount)) return false;
    }
    return true;
}

// The room it loves most: its first attraction's room (the low byte of rule 0).
std::uint16_t favouriteRoom(const CreatureStats& s) {
    return s.attraction[0].type == CreatureStats::AttractionType::Room ? s.attraction[0].room : 0;
}

std::int32_t roomCapacity(const SystemContext& ctx, const Room& r) {
    const World& w = ctx.world;
    const auto interior = [&] {
        std::int32_t inner = 0;
        for (const std::int32_t t : r.tiles) {
            const int x = t % w.width, y = t / w.width;
            bool in = true;
            for (int dy = -1; dy <= 1 && in; ++dy)
                for (int dx = -1; dx <= 1 && in; ++dx)
                    in = w.inside(x + dx, y + dy) && w.tile(x + dx, y + dy).roomIndex == w.tile(x, y).roomIndex;
            inner += in;
        }
        return inner;
    };
    // A Temple counts 2 with its altar (object 0x42) in it; the altar stands on its interior.
    switch (ctx.balance.behaviourOf(r.definition).lodging) {
    case RoomBehaviour::Lodging::Altar: return interior() > 0 ? 2 : 0;
    case RoomBehaviour::Lodging::Interior: return interior();
    case RoomBehaviour::Lodging::Tiles: break;
    }
    return std::int32_t(r.tiles.size());
}

std::int64_t baseWeight(const SystemContext& ctx, const Player& p, std::uint16_t type, const CreatureStats& s) {
    const std::uint16_t room = favouriteRoom(s);
    if (room == 0 || room == ctx.balance.lairRoom) return kOne;
    std::int64_t weight = 0;
    for (const Room& r : ctx.world.rooms)
        if (r.owner == p.id && ctx.balance.isRoom(r.definition, room)) weight += std::int64_t(roomCapacity(ctx, r)) * kOne;
    for (const Creature& c : ctx.world.creatures)
        if (c.owner == p.id && c.definition == type) weight -= kOne;
    return std::max<std::int64_t>(weight, 0);
}

// One arrival attempt for the keeper at this portal (0x4DBF90).
bool attempt(SystemContext& ctx, Player& p, Room& portal, int portals) {
    const bool heroes = ctx.balance.kindOf(portal.definition) == ctx.balance.heroPortalRoom;
    World& w = ctx.world;
    int came = 0;
    for (const Creature& c : w.creatures) came += c.owner == p.id && c.fromPortal;
    const int limit = ctx.balance.portalCreatureLimit(portals);
    if (portals > 0 && came >= limit) w.addNotice(p.id, portals > 1 ? 0x10 : PlayerMessage::kPortalFull);  // 0x4DC46F
    else {  // room again: when the portals fill up next it is said again (once)
        w.clearNotice(p.id, PlayerMessage::kPortalFull);
        w.clearNotice(p.id, 0x10);
    }
    struct Candidate { data::CreaturePoolEntry* pool; std::int64_t weight; };
    std::vector<Candidate> candidates;
    for (data::CreaturePoolEntry& e : w.creaturePool) {
        const std::uint16_t type = static_cast<std::uint16_t>(e.creature);
        if (e.player != p.id || e.count == 0 || !ctx.stats.has(type)) continue;
        const CreatureStats& s = ctx.stats.of(type, 1);
        // A faction's keeper (World::anyByPortal) has whom its pool lists come, heroes too.
        const bool any = std::find(w.anyByPortal.begin(), w.anyByPortal.end(), p.id) != w.anyByPortal.end();
        if (!(any || (heroes ? s.heroPortal : (s.flags & kArrivesByPortal) != 0)) || (s.flags & kNeverArrives) || !attracted(ctx, p, s)) continue;
        if (came >= limit) continue;
        std::int64_t weight = baseWeight(ctx, p, type, s);
        if (weight <= 0) continue;
        Player::Entrance& in = p.entrances[type];
        if (!in.everEligible) {  // a newly eligible type is wanted (0x4DBD90)
            in.everEligible = true;
            if (w.tick > 1 && favouriteRoom(s) != ctx.balance.lairRoom) in.multiplier = kTen;
        }
        weight = in.multiplier == kTen ? weight * 200 : weight * std::max(in.multiplier, kOne) / kOne;
        weight = in.divisor == kTen ? 0 : weight * kOne / std::max(in.divisor, kOne);
        candidates.push_back({&e, weight});
    }
    if (candidates.empty()) return false;
    for (auto& [type, in] : p.entrances) {
        in.multiplier = std::max(in.multiplier - kOne, 0);
        in.divisor = std::max(in.divisor - kOne, 0);
    }
    std::int64_t total = 0;
    for (const Candidate& c : candidates) total += c.weight;
    if (total <= 0) return false;
    std::int64_t r = std::int64_t(w.rng.below(std::uint32_t(std::min<std::int64_t>(total, UINT32_MAX))));
    const Candidate* chosen = &candidates.back();
    for (const Candidate& c : candidates) {
        if (r < c.weight) { chosen = &c; break; }
        r -= c.weight;
    }
    --chosen->pool->count;
    if (std::none_of(w.creatures.begin(), w.creatures.end(), [&](const Creature& o) { return o.owner == p.id && o.definition == chosen->pool->creature; }))
        w.addNotice(p.id, PlayerMessage::kNewSpecies, std::uint16_t(chosen->pool->creature), portal.tiles.front() + w.width + 1);  // 0x4DCB56
    const std::int32_t first = portal.tiles.front();  // the 3x3 portal's corner; it comes out at the centre
    Creature& c = w.spawnCreature(static_cast<std::uint16_t>(chosen->pool->creature), p.id, 1, first % w.width + 1,
                                  first / w.width + 1);
    c.fromPortal = true;
    c.mercenary = ctx.balance.kindOf(portal.definition) == ctx.balance.heroPortalRoom && ctx.balance.heroPortalRoom != 0;  // 0x4DCC5B
    petScore(ctx, data::Misc::MPD_SCORE_CREATURE_ENTERED);  // 0x4DCB89
    w.addEffect(ctx.statsOf(c).entranceEffect, c.position, c.owner);
    ++portal.portalArrivals;
    return true;
}

}  // namespace

// Does `p`'s dungeon hold the pattern (0x4DD130)?
bool patternHolds(const SystemContext& ctx, PlayerId owner, const UniquePattern& u) {
    const World& w = ctx.world;
    const auto typeAt = [&](int x, int y) -> std::uint16_t {
        if (!w.inside(x, y) || w.tile(x, y).roomIndex < 0) return 0;
        return w.rooms[std::size_t(w.tile(x, y).roomIndex)].definition;
    };
    for (std::size_t ri = 0; ri < w.rooms.size(); ++ri) {
        const Room& r = w.rooms[ri];
        if (r.owner != owner || r.definition != u.keyRoom || r.tiles.size() != u.keyTiles || r.tiles.empty()) continue;
        int x = r.tiles.front() % w.width, y = r.tiles.front() / w.width;
        const auto same = [&](int tx, int ty) { return w.inside(tx, ty) && w.tile(tx, ty).roomIndex == std::int32_t(ri); };
        for (;;) {  // to its top-left: up, else left
            if (same(x, y - 1)) --y;
            else if (same(x - 1, y)) --x;
            else break;
        }
        bool holds = true;
        for (std::size_t row = 0; row < u.grid.size() && holds; ++row)
            for (std::size_t col = 0; col < u.grid[row].size() && holds; ++col)
                holds = typeAt(x + int(col), y + int(row)) == u.grid[row][col];
        if (holds) return true;
    }
    return false;
}

// Lair places to spare for those who need one (0x4C6DD0 >= 0); one whose lair is in another room kind
// (lairRoomOf, for mods) needs none in the Lair.
bool lairRoom(const SystemContext& ctx, PlayerId owner) {
    const World& w = ctx.world;
    std::int64_t spare = 0;
    for (const Room& r : w.rooms)
        if (r.owner == owner && ctx.balance.kindOf(r.definition) == ctx.balance.lairRoom) spare += std::int64_t(r.tiles.size());
    for (const Creature& c : w.creatures)
        if (c.owner == owner && (c.life.lairTile >= 0 || ctx.statsOf(c).lairObject != 0) && lairRoomOf(ctx, c) == ctx.balance.lairRoom) --spare;
    return spare >= 0;
}

// A unique creature for this portal (0x4DCF50); true when one came.
bool uniqueArrival(SystemContext& ctx, Player& p, Room& portal) {
    World& w = ctx.world;
    if (!w.skirmish || !lairRoom(ctx, p.id)) return false;
    for (const UniquePattern& u : ctx.balance.uniques) {
        if (std::find(p.uniquesCome.begin(), p.uniquesCome.end(), u.creature) != p.uniquesCome.end()) continue;
        if (ctx.defs.creatures().find(u.creature) == nullptr || !patternHolds(ctx, p.id, u)) continue;
        p.uniquesCome.push_back(u.creature);  // once, even if it cannot be made
        const std::int32_t first = portal.tiles.front();
        Creature& c = w.spawnCreature(u.creature, p.id, 1, first % w.width + 1, first / w.width + 1);
        w.addEffect(ctx.statsOf(c).entranceEffect, c.position, c.owner);
        return true;
    }
    return false;
}

void runPortals(SystemContext& ctx) {
    World& w = ctx.world;
    if (!w.script.portalsOpen) return;  // SET_PORTAL_STATUS
    for (Player& p : w.players) {
        if (p.id < kFirstKeeper || !p.playing()) continue;
        const auto portalKind = [&](const Room& r) {
            return ctx.balance.kindOf(r.definition) == ctx.balance.portalRoom || (ctx.balance.heroPortalRoom != 0 && ctx.balance.kindOf(r.definition) == ctx.balance.heroPortalRoom);
        };
        int portals = 0;
        for (const Room& r : w.rooms) portals += r.owner == p.id && portalKind(r);
        for (std::size_t i = 0; i < w.rooms.size(); ++i) {
            Room& r = w.rooms[i];
            if (r.owner != p.id || !portalKind(r) || r.tiles.empty()) continue;
            if (r.portalAttempt == 0) r.portalAttempt = std::max<std::uint64_t>(w.tick, 1);
            const std::uint64_t n = r.portalArrivals;
            const std::uint64_t interval = (n * n + std::uint64_t(std::max(ctx.balance.entranceSeconds, 1))) * kTicksPerSecond;
            if (w.tick < r.portalAttempt + interval) continue;
            // a unique ends a Portal's tick, not a Hero Portal's (0x4DCF50)
            if (!uniqueArrival(ctx, p, r) || ctx.balance.kindOf(r.definition) == ctx.balance.heroPortalRoom) attempt(ctx, p, r, portals);
            w.rooms[i].portalAttempt = w.tick;
        }
    }
}

void creatureLeft(SystemContext& ctx, const Creature& c) {
    if (Player* p = ctx.world.player(c.owner)) p->entrances[c.definition].divisor = kTen;  // 0x4DC7E0
    ctx.world.addEffect(recordEffect(ctx.defs.rooms().find(ctx.balance.portalRoom), 898 + 2), c.position, c.owner);  // Portal Sacking
}

}  // namespace dk2::game
