// The computer keeper, as DKII-DX.exe's MyComputerPlayer runs it (tick
// 0x500C20, once a turn, `speed` actions; settings in ComputerKeeper.h):
//   retreat   fighters below retreatHealth% of their health are carried to a
//             lair, else to the heart (0x4FF260);
//   defend    intruders on its land: healthy idle fighters (over half their
//             health) are dropped on them until their threat answers
//             defenceSuperiority% of the intruders' (0x4FE0B0);
//   imps      Create Imp near the heart while imps < maxImps and its land /
//             tilesPerImp > imps (step 8);
//   tasks     0 choose: attack when ready, else the next room of roomList
//             (then ids 16..26) it may build and owns no tile of (never
//             bridges, heart, guard room, portal; 0x4F93B0), digging for
//             gold first when the room (cost x defaultRoomSize) is beyond
//             its gold or its gold is below digGoldBelow (0x4FC690);
//             1 find a site (findRoomSite 0x5012A0): from the ideal
//             neighbour room (0x6A3088) walk out of its land in one of four
//             directions, leave tilesBetweenRooms, a sqrt(size) square of
//             diggable rock or own floor inside the build area whose
//             surrounding ring is at most openness% open; next direction on
//             failure, after four another random room;
//             2 tag the square and its corridor for digging (0x4FD030);
//             3 place the room on each claimed tile (0x4FD2B0);
//             5/6 gold: the connected gold cluster nearest its heart
//             (0x501C10), a tunnel there, then its gold within 6 tiles;
//             7 tunnel (0x4FDC50) from one tile to another, tagging rock;
//             water on the way takes a Wooden Bridge (8), else a Stone
//             Bridge (17); lava a Stone Bridge only, one tile at a time
//             from its own side;
//   attack    (0x4FAEF0) not neverAttack, cooldown over, more than
//             minCreaturesToAttack fighters all of attackSkillLevel; the
//             nearest-hearted keeper whose strength x superiority% is at most
//             its own (only its attacker if onlyAttackAttackers); a tunnel
//             from attackStart to attackTarget; once open the fighters are
//             dropped at its last own tile and Call To Arms is cast on the
//             enemy's side.
// A task older than 1680 ticks is dropped (tick 0x500C20).
// Strength (0x4FBDB0) is the threat of all its creatures, its imps too; a first attack on a keeper
// goes by attackTarget / attackStart, every later one from a random room of its own to a random room
// of theirs; the enemy is the one whose heart is nearest; its banner comes down after
// removeCallToArmsAfter turns or as its own fighters or the enemies near it run short (0x4FEFC0).
// NATIVE POLICY: tunnels are the cheapest dig path (open 1, rock 3, harmful ground 20; the original
// steps with 0x502230); the attack cooldown is at least 30 s.
// Breach points (0x4FDC50, 0x4FDB90): against each keeper it first makes BreachAtXPoints tunnels ready,
// each stopped a tile short of that keeper's land; with all ready it digs them through one at a time,
// each followed by its attack.
// NATIVE POLICY too: a room under 80% of the room size, or under what its
// pool's creatures ask of it, gets more (the
// original's more-space flags are unresolved); gold tags come off after
// 180 s; sites may hold dug, unclaimed floor.
// NATIVE POLICY: with no bridge it may build, the tunnel goes on through
// the liquid (the original drops the tunnel; our creatures wade water).
// Neutral rooms (inside Choose 0x4FC690): the nearest neutral room of the
// kind it wants next, in its build area, is taken instead of built - a
// tunnel from its room nearest to it when it lies within NeutralRoomRange-
// FromHeart of its heart, else from its own tile on the ring 2 x Neutral-
// RoomRangeFromClaimedArea + 4 wide around it; its imps then convert it.
// Creature moves (0x503690): now and then (10%) an idle creature is
// picked up and set down in the room of its first happy job that has one.
// Not yet: research moves (0x4FA8D0: keeping two researchers, a creature at
// the cap dropped on a portal to make room).
#include "dk2_game/systems/CombatSystems.h"
#include "dk2_game/systems/EconomySystems.h"
#include "dk2_game/systems/LevelSystems.h"
#include "dk2_game/systems/PlayerSystems.h"
#include "dk2_game/systems/RoomsSystems.h"

#include <algorithm>
#include <climits>
#include <cmath>
#include <queue>

namespace dk2::game {
namespace {

constexpr std::uint64_t kTaskTimeoutTicks = 1680;
constexpr int kDx[4] = {1, -1, 0, 0}, kDy[4] = {0, 0, 1, -1};
constexpr int kGoldRadius = 6;
constexpr std::uint64_t kUntagGoldSeconds = 60;   // UntagGoldCounter 240 turns (0x4FDC50)
constexpr int kMaxOutstandingTags = 50;
constexpr std::uint64_t kMinAttackCooldownSeconds = 30;
constexpr std::uint8_t kMaxReseeds = 30;          // random rooms tried for a site
constexpr std::uint64_t kRetrySeconds = 60;       // before a room given up is tried again
// NATIVE POLICY: an attack that needs more rock dug than this waits (Hold::NoWay):
// 150-tile tunnels round the map kept its imps from everything else all game.
constexpr int kMaxAttackDig = 40;

using Task = ComputerKeeper::Task;

struct Keeper {
    SystemContext& ctx;
    Player& p;
    ComputerKeeper& ai;
    int budget;

    World& w() const { return ctx.world; }
    const TerrainRule& rule(std::int32_t t) const { return ctx.rules[w().tiles[t].terrain]; }
    bool own(std::int32_t t) const { return w().tiles[t].owner == p.id; }
    bool open(std::int32_t t) const { return !rule(t).solid; }
    int tx(std::int32_t t) const { return t % w().width; }
    // The shape it gives a room of this kind, wide x deep (RoomBehaviour
    // aiWide/aiDeep, from the corpus), else its preset's square.
    std::pair<int, int> shape(std::uint16_t room) const {
        const RoomBehaviour& b = ctx.balance.behaviourOf(room);
        if (b.aiWide > 0 && b.aiDeep > 0) {
            const int dw = room < ai.wider.size() ? ai.wider[room] : 0, dd = room < ai.deeper.size() ? ai.deeper[room] : 0;
            const int wide = std::clamp(int(b.aiWide) + dw, 3, 9), deep = std::clamp(int(b.aiDeep) + dd, 3, 9);
            return {std::max(wide, deep), std::min(wide, deep)};
        }
        const int side = std::max(1, int(std::sqrt(double(ai.settings.defaultRoomSize))));
        return {side, side};
    }
    int area(std::uint16_t room) const { const auto [a, b] = shape(room); return a * b; }
    int ty(std::int32_t t) const { return t / w().width; }
    std::int32_t at(int x, int y) const { return y * w().width + x; }
    bool spend() { return budget-- > 0; }
    void setTask(Task t) { ai.task = t; ai.taskSince = w().tick; }

    std::uint16_t roomId(const char* name) const {
        const data::Definition* d = ctx.defs.rooms().findByName(name);
        return d ? d->id : 0;
    }
    bool isWorker(const Creature& c) const { return (ctx.statsOf(c).flags & 0x1u) != 0; }
    bool fighter(const Creature& c) const {
        return c.owner == p.id && !c.hero && !isWorker(c) && c.life.health > 0 && c.carriedBy == 0 &&
               c.captive.place == Creature::Captivity::Place::None && ctx.statsOf(c).fightStyle != 0;
    }

    // --- the dungeon ---------------------------------------------------------
    const Room* heart() const {
        for (const Room& r : w().rooms)
            if (r.owner == p.id && ctx.balance.kindOf(r.definition) == ctx.balance.heartRoom && !r.tiles.empty()) return &r;
        return nullptr;
    }
    std::int32_t centre(const Room& r) const {
        long sx = 0, sy = 0;
        for (const std::int32_t t : r.tiles) { sx += tx(t); sy += ty(t); }
        const int cx = int(sx / long(r.tiles.size())), cy = int(sy / long(r.tiles.size()));
        std::int32_t best = r.tiles.front();
        int bestD = INT_MAX;
        for (const std::int32_t t : r.tiles)
            if (const int d = std::abs(tx(t) - cx) + std::abs(ty(t) - cy); d < bestD) { bestD = d; best = t; }
        return best;
    }
    std::vector<const Room*> rooms(std::uint16_t def = 0) const {
        std::vector<const Room*> out;
        for (const Room& r : w().rooms)
            if (r.owner == p.id && !r.tiles.empty() && (def == 0 || ctx.balance.isRoom(r.definition, def))) out.push_back(&r);
        return out;
    }
    int land() const {
        int n = 0;
        for (std::size_t t = 0; t < w().tiles.size(); ++t) n += own(std::int32_t(t)) && open(std::int32_t(t));
        return n;
    }
    bool inBuildArea(int x, int y) const {
        const auto& a = ai.settings.buildArea;
        if (a[2] == 0 && a[3] == 0) return w().inside(x, y);
        return x >= a[0] && y >= a[1] && x <= a[2] && y <= a[3] && w().inside(x, y);
    }
    int outstandingTags() const {
        const std::uint8_t bit = std::uint8_t(1u << p.id);
        int n = 0;
        for (const Tile& t : w().tiles) n += (t.tagged & bit) != 0;
        return n;
    }
    void tag(std::int32_t t) {
        if (rule(t).canDig()) w().tiles[t].tagged |= std::uint8_t(1u << p.id);
    }

    // Its creatures `pick` accepts, by id (carrying one reorders the list).
    template <class Pick> std::vector<EntityId> chosen(Pick pick) const {
        std::vector<EntityId> out;
        for (const Creature& c : w().creatures) if (fighter(c) && pick(c)) out.push_back(c.id);
        return out;
    }
    // By id (unique): a binary search first - w.creatures is nearly always in id order - and everyone
    // only when that misses (one put back from the hand stands out of order). A check that moves
    // creatures asked for each of its picks by going through them all: a crowd in a fight was 5 ms of one tick.
    const Creature* byId(EntityId id) const {
        const auto& all = w().creatures;
        const auto it = std::lower_bound(all.begin(), all.end(), id, [](const Creature& c, EntityId v) { return c.id < v; });
        if (it != all.end() && it->id == id) return &*it;
        for (const Creature& c : all) if (c.id == id) return &c;
        return nullptr;
    }
    // Moves one of its creatures by hand (pick up, drop at once).
    bool carry(const Creature& c, std::int32_t to) {
        const int cx = c.position.x / kTile, cy = c.position.y / kTile;
        if (!pickUp(ctx, p.id, cx, cy)) return false;
        if (dropFromHand(ctx, p.id, tx(to), ty(to))) return true;
        dropFromHand(ctx, p.id, cx, cy);  // nowhere to put it: back where it was
        return false;
    }

    // Research moves (0x4FA8D0): while a keeper spell is still to research and it has a Library, with
    // fewer than two creatures that like research and its portals full, the weakest of the others
    // (Creatures.kwd 0xF4C; the last of equals) is dropped on a portal's centre - sacked, making room
    // for one that will research. Its odds: researchMoveOdds <= a roll of 0..2.
    void researchMoves() {
        if (budget < 1 || ai.settings.researchMoveOdds > w().rng.below(3) || rooms(ctx.balance.libraryRoom).empty()) return;
        bool toResearch = false;
        for (const auto& [id, rule] : ctx.balance.spells)
            toResearch |= data::availabilityOf(w().availability, data::AvailabilityKind::Spell, p.id, id) == data::AvailabilityValue::Researchable;
        if (!toResearch) return;
        int researchers = 0, came = 0;
        const Creature* weakest = nullptr;
        for (const Creature& c : w().creatures) {
            if (c.owner != p.id || c.life.health <= 0) continue;
            came += c.fromPortal;
            if (isWorker(c)) continue;
            const CreatureStats& s = ctx.statsOf(c);
            bool likes = false;
            for (const CreatureStats::Job& j : s.happyJobs) likes |= j.type == 3;  // research
            if (likes) { ++researchers; continue; }
            if (c.down(w().tick) || c.stunned(w().tick) || c.job.kind == JobKind::Leave || c.carriedBy != 0 ||
                c.captive.place != Creature::Captivity::Place::None)
                continue;
            if (weakest == nullptr || s.strength <= ctx.statsOf(*weakest).strength) weakest = &c;
        }
        std::vector<const Room*> portals = rooms(ctx.balance.portalRoom);
        if (portals.empty() && ctx.balance.heroPortalRoom != 0) portals = rooms(ctx.balance.heroPortalRoom);
        if (researchers >= 2 || weakest == nullptr || portals.empty() || came < ctx.balance.portalCreatureLimit(int(portals.size()))) return;
        const Room& portal = *portals[w().rng.below(std::uint32_t(portals.size()))];
        if (spend()) carry(*weakest, centre(portal));
    }

    // --- retreat and defence --------------------------------------------------
    void retreat() {
        const std::vector<const Room*> lairs = rooms(ctx.balance.lairRoom);
        const Room* safe = !lairs.empty() ? lairs.front() : heart();
        if (safe == nullptr) return;
        const std::int32_t to = centre(*safe);
        for (const EntityId id : chosen([&](const Creature& c) {
                 return c.inCombat() && c.life.health * 100 < ctx.statsOf(c).hp * ai.settings.retreatHealthPercent;
             }))
            if (const Creature* c = byId(id); c != nullptr && spend()) carry(*c, to);
    }

    void defend() {
        std::int32_t threat = 0;
        std::vector<std::int32_t> intruded;
        for (const Creature& c : w().creatures) {
            // Prisoners in its own cells are no intruders (they kept defenders
            // being dropped into the prison over and over).
            if (c.life.health < 1 || c.carriedBy != 0 || !hostile(ctx, p.id, c.owner) ||
                c.captive.place != Creature::Captivity::Place::None)
                continue;
            const std::int32_t t = at(c.position.x / kTile, c.position.y / kTile);
            if (!own(t)) continue;
            threat += ctx.statsOf(c).threat;
            intruded.push_back(t);
            if (c.owner >= kFirstKeeper) ai.attackedBy = c.owner;
        }
        if (threat <= 0) return;
        for (const Creature& c : w().creatures)  // already fighting here
            if (fighter(c) && c.job.kind == JobKind::Fight) threat -= ctx.statsOf(c).threat * 100 / std::max<int>(ai.settings.defenceSuperiority, 1);
        for (const EntityId id : chosen([&](const Creature& c) { return !c.inCombat() && c.life.health * 2 > ctx.statsOf(c).hp; })) {
            const Creature* c = byId(id);
            if (threat <= 0 || c == nullptr || !spend()) break;
            const std::int32_t gives = ctx.statsOf(*c).threat * 100 / std::max<int>(ai.settings.defenceSuperiority, 1);
            if (carry(*c, intruded[w().rng.below(std::uint32_t(intruded.size()))])) threat -= gives;
        }
    }

    void createImps() {
        int imps = 0;
        for (const Creature& c : w().creatures) imps += c.owner == p.id && isWorker(c) && c.life.health > 0;
        // NATIVE POLICY: up to MINIMUM_IMP_THRESHOLD (the cheap ones) whatever
        // its land - a keeper that starts with a heart and no imps (Frosty's
        // Lair) would otherwise never make its first.
        const int wanted = std::max(land() / int(ai.settings.tilesPerImp), ctx.balance.minimumImps);
        if (imps >= ai.settings.maxImps || wanted <= imps) return;
        // NATIVE POLICY: none while low mana is warning or popping - a new imp
        // would only feed the popping (seen in AI matches: full-health imps
        // made and popped again and again).
        if (p.lowMana.warnings > 0 || p.lowMana.popping) return;
        const Room* h = heart();
        if (h == nullptr || !spend()) return;
        // Its open land next to the heart (the original aims at heart +-2;
        // here the heart's own tiles do not take the spell).
        std::vector<std::int32_t> near;
        for (const std::int32_t t : h->tiles)
            for (int dy = -2; dy <= 2; ++dy)
                for (int dx = -2; dx <= 2; ++dx) {
                    const int x = tx(t) + dx, y = ty(t) + dy;
                    if (w().inside(x, y) && own(at(x, y)) && open(at(x, y)) && w().tiles[at(x, y)].roomIndex != w().tiles[t].roomIndex)
                        near.push_back(at(x, y));
                }
        if (near.empty())  // nothing but the heart: its rim (the original aims at heart +-2 too)
            for (const std::int32_t t : h->tiles)
                if (!w().tiles[t].heartCore) near.push_back(t);
        for (int k = 0; k < 8 && !near.empty(); ++k) {
            const std::int32_t t = near[w().rng.below(std::uint32_t(near.size()))];
            if (castSpell(ctx, p.id, spell::kCreateImp, tx(t), ty(t))) return;
        }
    }

    // --- digging ---------------------------------------------------------------
    // Cheapest path for tunnelling: open ground 1, rock it can dig 3, harmful
    // ground 20; everything else blocks - and so does any other player's
    // ground but the keeper it attacks (`into`): a tunnel to one enemy never
    // cuts through a third keeper's or the heroes' walls (the heroes boxed
    // in on Caverns stay there until someone digs to them).
    // NATIVE POLICY: the original's step costs (0x502230) are not traced.
    bool digPath(std::int32_t from, std::int32_t to, std::vector<std::int32_t>& path, PlayerId into = 0) const {
        const World& world = w();
        std::vector<int> cost(world.tiles.size(), INT_MAX);
        std::vector<std::int32_t> prev(world.tiles.size(), -1);
        using Item = std::pair<int, std::int32_t>;
        std::priority_queue<Item, std::vector<Item>, std::greater<Item>> open_;
        cost[from] = 0;
        open_.push({0, from});
        while (!open_.empty()) {
            const auto [c, t] = open_.top();
            open_.pop();
            if (t == to) break;
            if (c != cost[t]) continue;
            for (int d = 0; d < 4; ++d) {
                const int nx = tx(t) + kDx[d], ny = ty(t) + kDy[d];
                if (!world.inside(nx, ny)) continue;
                const std::int32_t n = at(nx, ny);
                const TerrainRule& r = rule(n);
                const PlayerId owner = world.tiles[n].owner;
                if (n != to && owner != 0 && owner != kNeutralPlayer && owner != p.id && owner != into) continue;  // someone else's
                const int rock = owner == p.id ? 8 : 3;  // its own walls last
                const int step = !r.solid ? (r.damage > 0 ? 20 : 1) : (r.canDig() || n == to) ? rock : -1;
                if (step < 0 || c + step >= cost[n]) continue;
                cost[n] = c + step;
                prev[n] = t;
                open_.push({cost[n], n});
            }
        }
        if (cost[to] == INT_MAX) return false;
        path.clear();
        for (std::int32_t t = to; t != -1; t = prev[t]) path.push_back(t);
        std::reverse(path.begin(), path.end());
        return true;
    }
    bool tunnelOpen() const {
        for (std::size_t i = 0; i + 1 < ai.corridor.size(); ++i)
            if (!open(ai.corridor[i])) return false;
        return ai.corridor.empty() || open(ai.corridor.back()) || ai.next == Task::GoldDig;
    }
    // Bridges along the tunnel (0x4FDC50): the liquid tile next to its own
    // ground gets one; false while one is still to come.
    bool bridged() {
        static constexpr std::uint16_t kWooden = 8, kStone = 17;
        const auto may = [&](std::uint16_t room) {
            return w().usable(data::AvailabilityKind::Room, p.id, room, ctx.balance.everythingAvailable);
        };
        for (const std::int32_t t : ai.corridor) {
            const TerrainRule& r = rule(t);
            if (!r.water() && !r.lava()) continue;
            const std::uint16_t bridge = r.water() && may(kWooden) ? kWooden : may(kStone) ? kStone : 0;
            if (bridge == 0) continue;  // none it may build: wade on
            placeRoom(ctx, p.id, tx(t), ty(t), bridge);
            return false;  // one a step; not yet beside its claimed land, or no gold: it waits for it
        }
        return true;
    }
    // The tags of a tunnel it gave up come off (but those the new one keeps):
    // left on, they filled the outstanding-tag limit and the next tunnel was
    // never tagged (Caverns: an attack tunnel stalled for ten minutes).
    // NATIVE POLICY: the original's clean-up is not traced.
    void dropCorridor(const std::vector<std::int32_t>& keep = {}) {
        const std::uint8_t bit = std::uint8_t(1u << p.id);
        for (const std::int32_t t : ai.corridor)
            if (std::find(keep.begin(), keep.end(), t) == keep.end()) w().tiles[t].tagged &= std::uint8_t(~bit);
        ai.corridor.clear();
    }
    // prepare: a breach made ready (0x4FDC50 with the nibble set) - the tunnel stops at the first tile
    // with an enemy's land about it (0x4FDB90: itself or any of its 8 neighbours), that tile undug,
    // and is kept as one of the enemy's breaches.
    bool startTunnel(std::int32_t from, std::int32_t to, Task then, bool prepare = false) {
        std::vector<std::int32_t> path;
        const bool attacking = then == Task::Attack || prepare;
        if (!digPath(from, to, path, attacking ? PlayerId(ai.enemy) : PlayerId(0))) return false;
        if (attacking &&
            std::count_if(path.begin(), path.end(), [&](std::int32_t t) { return rule(t).solid; }) > kMaxAttackDig) return false;
        if (prepare) {
            const auto enemyAbout = [&](std::int32_t t) {
                for (int dy = -1; dy <= 1; ++dy)
                    for (int dx = -1; dx <= 1; ++dx)
                        if (const int x = tx(t) + dx, y = ty(t) + dy; w().inside(x, y) && w().tile(x, y).owner == ai.enemy) return true;
                return false;
            };
            const auto stop = std::find_if(path.begin(), path.end(), enemyAbout);
            path.erase(stop, path.end());
            ai.breaches.push_back({ai.enemy, path.empty() ? from : path.back(), to});
            if (path.empty()) return true;  // already at its edge
        }
        dropCorridor(path);
        ai.corridor = std::move(path);
        ai.from = from;
        ai.to = to;
        ai.next = then;
        setTask(Task::Tunnel);
        return true;
    }

    // The gold cluster nearest its heart (0x501C10); its tile nearest too.
    std::int32_t nearestGold(std::int32_t home) const {
        std::int32_t best = -1;
        int bestD = INT_MAX;
        for (std::size_t i = 0; i < w().tiles.size(); ++i) {
            const std::int32_t t = std::int32_t(i);
            if (rule(t).goldValue == 0 || !rule(t).canDig() || !inBuildArea(tx(t), ty(t))) continue;
            const int d = std::abs(tx(t) - tx(home)) + std::abs(ty(t) - ty(home));
            if (d < bestD) { bestD = d; best = t; }
        }
        return best;
    }
    bool goldTagged() const {
        const std::uint8_t bit = std::uint8_t(1u << p.id);
        for (std::size_t t = 0; t < w().tiles.size(); ++t)
            if ((w().tiles[t].tagged & bit) && rule(std::int32_t(t)).goldValue > 0) return true;
        return false;
    }
    bool goForGold() {
        const Room* h = heart();
        if (h == nullptr || goldTagged()) return false;
        const std::int32_t home = centre(*h), gold = nearestGold(home);
        if (gold < 0) return false;
        ai.goldAt = gold;
        return startTunnel(nearestOwnOpen(gold), gold, Task::GoldDig);
    }
    void digGold() {
        ai.untagGoldAt = w().tick + kUntagGoldSeconds * kTicksPerSecond;
        for (int dy = -kGoldRadius; dy <= kGoldRadius; ++dy)
            for (int dx = -kGoldRadius; dx <= kGoldRadius; ++dx) {
                const int x = tx(ai.goldAt) + dx, y = ty(ai.goldAt) + dy;
                if (w().inside(x, y) && rule(at(x, y)).goldValue > 0) tag(at(x, y));
            }
        setTask(Task::Choose);
    }
    std::int32_t nearestOwnOpen(std::int32_t to) const {
        std::int32_t best = -1;
        int bestD = INT_MAX;
        for (std::size_t i = 0; i < w().tiles.size(); ++i) {
            const std::int32_t t = std::int32_t(i);
            if (!own(t) || !open(t)) continue;
            if (const int d = std::abs(tx(t) - tx(to)) + std::abs(ty(t) - ty(to)); d < bestD) { bestD = d; best = t; }
        }
        return best;
    }

    // --- rooms ------------------------------------------------------------------
    bool buildable(std::uint16_t room) const {
        if (room == 0 || room == ai.room) return false;
        const data::Definition* d = ctx.defs.rooms().find(room);
        if (d == nullptr) return false;
        // Bridges, the heart, the Guard Room, heroes' and unused rooms: never
        // (Balance::roomBehaviour ai_builds; with everything available the
        // skirmish lobby still offers keeper rooms only).
        if (!ctx.balance.behaviourOf(room).aiBuilds) return false;
        if (ai.waiting(room, w().tick)) return false;
        if (room == ctx.balance.portalRoom) return rooms(room).empty() && neutralRoom(room) >= 0;
        if (!w().usable(data::AvailabilityKind::Room, p.id, room, ctx.balance.everythingAvailable)) return false;
        std::size_t tiles = 0;  // under 80% of a room's size, or what its pool's creatures want: build (more of) it
        for (const Room* r : rooms(room)) tiles += r->tiles.size();
        // NATIVE POLICY: a lair with a bed for each of its creatures and two
        // to come (the original's more-space flags are unresolved; with rooms
        // of one size its creatures grumbled "no lair" most of the game).
        if (shortOf(room) > 0) return true;  // beds, food or stores short (nextRoom weighs it)
        return tiles * 5 < std::size_t(area(room)) * 4 || tiles < wanted(room);
    }
    // The most tiles of that room any creature in its pool asks for (attraction).
    std::size_t wanted(std::uint16_t room) const {
        std::size_t most = 0;
        for (const data::CreaturePoolEntry& e : w().creaturePool) {
            if (e.player != p.id || e.count == 0 || !ctx.stats.has(std::uint16_t(e.creature))) continue;
            for (const CreatureStats::Attraction& a : ctx.stats.of(std::uint16_t(e.creature), 1).attraction)
                if (a.type == CreatureStats::AttractionType::Room && a.room == room) most = std::max<std::size_t>(most, a.minTiles);
        }
        return most;
    }

    // The nearest neutral room of that kind in its build area (0x4C61C0).
    std::int32_t neutralRoom(std::uint16_t def) const {
        const Room* h = heart();
        if (h == nullptr) return -1;
        const std::int32_t home = centre(*h);
        std::int32_t best = -1;
        int bestD = INT_MAX;
        for (const Room& r : w().rooms) {
            if (r.definition != def || r.owner != kNeutralPlayer || r.tiles.empty()) continue;
            const std::int32_t c = centre(r);
            if (!inBuildArea(tx(c), ty(c))) continue;
            if (const int d = std::abs(tx(c) - tx(home)) + std::abs(ty(c) - ty(home)); d < bestD) { bestD = d; best = c; }
        }
        return best;
    }
    // What it is short of (NATIVE POLICY, the original's more-space flags are
    // unresolved), in tiles: beds - one per creature and two to come (with
    // rooms of one size its creatures grumbled "no lair" and left); food - a
    // Hatchery tile per two creatures; treasury - a room's worth once its
    // stores are 80% full. 0 without such a room yet (the order builds it).
    std::int32_t creatureCount() const {
        std::int32_t n = 0;
        for (const Creature& c : w().creatures) n += c.owner == p.id && !isWorker(c) && c.life.health > 0;
        return n;
    }
    std::int32_t tilesOf(std::uint16_t room) const {
        std::int32_t n = 0;
        for (const Room* r : rooms(room)) n += std::int32_t(r->tiles.size());
        return n;
    }
    std::int32_t shortOf(std::uint16_t room) const {
        const std::int32_t have = tilesOf(room);
        if (have == 0) return 0;
        if (room == ctx.balance.lairRoom) return std::max(creatureCount() + 2 - have, 0);
        if (room == ctx.balance.hatcheryRoom) return std::max((creatureCount() + 1) / 2 - have, 0);
        if (room == ctx.balance.treasuryRoom) {
            std::int64_t capacity = 0;
            for (std::size_t t = 0; t < w().tiles.size(); ++t)
                if (w().tiles[t].owner == p.id) capacity += tileGoldCapacity(ctx, std::int32_t(t));
            return capacity > 0 && p.gold * 5 >= capacity * 4 ? area(room) : 0;
        }
        return 0;
    }
    const char* needOf(std::uint16_t room) const {
        return room == ctx.balance.lairRoom ? "beds" : room == ctx.balance.hatcheryRoom ? "food" : room == ctx.balance.treasuryRoom ? "treasury" : nullptr;
    }
    bool lairShort() const { return shortOf(ctx.balance.lairRoom) > 0; }
    // The room it wants next, by score: its place in the build order (100,
    // then 5 less a place; rooms past the order 20) plus each need's weight
    // per tile short (AiProfile needs). `why` says what decided it.
    std::uint16_t nextRoom(std::string* why = nullptr) const {
        std::uint16_t best = 0;
        std::int32_t bestScore = INT_MIN;
        std::string bestWhy;
        const auto consider = [&](std::uint16_t room, std::int32_t base, const std::string& order) {
            if (!buildable(room)) return;
            std::int32_t score = base;
            std::string reason = order;
            if (const char* need = needOf(room); need != nullptr)
                if (const std::int32_t s = shortOf(room); s > 0 && ctx.balance.aiOf(p.id).need(need) > 0) {
                    score += ctx.balance.aiOf(p.id).need(need) * s;
                    reason = std::string(need) + " " + std::to_string(s) + " short";
                }
            if (score > bestScore) { bestScore = score; best = room; bestWhy = reason; }
        };
        int place = 0;
        for (const std::uint8_t r : ai.settings.roomList) consider(r, 100 - 5 * place++, "build order");
        for (std::uint16_t r = 16; r <= 255; ++r) consider(r, 20, "build order");  // 16..26 the game's, past them the mods' rooms
        if (why) *why = bestWhy;
        return best;
    }
    // The room a new one grows from (0x6A3088): its ideal neighbour, else any.
    // NATIVE POLICY: first the rooms people put it next to (RoomBehaviour
    // aiNear, from the corpus), the one it has nearest its heart.
    std::int32_t seedFor(std::uint16_t room) {
        const Room* h = heart();
        const auto& prefer = ctx.balance.behaviourOf(room).aiNear;
        const std::size_t first = room < ai.nearPick.size() ? std::min<std::size_t>(ai.nearPick[room], prefer.size() - 1) : 0;
        for (std::size_t k = 0; k < prefer.size(); ++k) {
            const std::uint16_t want = prefer[(first + k) % prefer.size()];
            if (want == 0 || ai.settings.nextToIdeal) continue;
            const auto near = rooms(want);
            if (near.empty()) continue;
            const Room* best = near.front();
            if (h != nullptr)
                for (const Room* r : near)
                    if (std::abs(tx(centre(*r)) - tx(centre(*h))) + std::abs(ty(centre(*r)) - ty(centre(*h))) <
                        std::abs(tx(centre(*best)) - tx(centre(*h))) + std::abs(ty(centre(*best)) - ty(centre(*h))))
                        best = r;
            return centre(*best);
        }
        if (const std::uint16_t next = ctx.balance.behaviourOf(room).aiNextTo; next != 0 && !ai.settings.nextToIdeal)
            if (const auto near = rooms(next); !near.empty()) return centre(*near.front());
        return randomRoom();
    }
    std::int32_t randomRoom() {
        std::vector<const Room*> all = rooms();
        all.erase(std::remove_if(all.begin(), all.end(), [&](const Room* r) {
                      const data::Definition* d = ctx.defs.rooms().find(r->definition);
                      return d == nullptr || d->name.find("Bridge") != std::string::npos;
                  }),
                  all.end());
        return all.empty() ? -1 : centre(*all[w().rng.below(std::uint32_t(all.size()))]);
    }

    // findRoomSite (0x5012A0) from ai.seed in ai.direction.
    // Its own or nobody's (dug and unclaimed, neutral): a site never takes
    // another keeper's walls or floor - digging into them opens its dungeon.
    bool unclaimed(std::int32_t t) const {
        const PlayerId owner = w().tiles[t].owner;
        return owner == p.id || owner == 0 || owner == kNeutralPlayer;
    }

    // Ground a room site may take: rock it can dig, or gold (its imps mine it
    // out first). NATIVE POLICY: gold in a site is ours - with rock alone a
    // heart ringed by seams (The Pass) found no site at all; never gems.
    bool siteGround(std::int32_t t) const {
        const TerrainRule& r = rule(t);
        return (r.canDig() || (r.mineable() && !r.gems())) && unclaimed(t);
    }

    bool findSite() {
        static constexpr int kStep[4][4] = {{1, 0, 0, 1}, {0, 1, 1, 0}, {-1, 0, 0, 1}, {0, -1, 1, 0}};
        const int* s = kStep[ai.direction & 3];
        const auto [wide, deep] = shape(ai.room);
        const int side = std::max(wide, deep);
        int x = tx(ai.seed), y = ty(ai.seed);
        std::vector<std::int32_t> corridorStart;
        // Out over its own floor and rooms (0x508290: 1 or 2), not its walls.
        const auto ownFloor = [&](int xx, int yy) { return own(at(xx, yy)) && open(at(xx, yy)); };
        for (int i = 0; i < 2 * side + 8 && w().inside(x, y) && ownFloor(x, y); ++i) { x += s[0]; y += s[1]; }
        if (!w().inside(x, y) || ownFloor(x, y) || (rule(at(x, y)).solid && !rule(at(x, y)).canDig())) return false;
        if (rule(at(x, y)).solid && own(at(x, y))) {  // its wall: the corridor goes through it
            corridorStart.push_back(at(x, y));
            x += s[0];
            y += s[1];
        }
        std::vector<std::int32_t> corridor = std::move(corridorStart);
        for (int k = 0; k < ai.settings.tilesBetweenRooms; ++k) {
            if (!w().inside(x, y) || !rule(at(x, y)).canDig() || !unclaimed(at(x, y))) return false;
            corridor.push_back(at(x, y));
            x += s[0];
            y += s[1];
        }
        // The room: `deep` along the step, `wide` across it, centred.
        const int ax = x - s[2] * (wide / 2), ay = y - s[3] * (wide / 2);
        const int bx = ax + s[0] * (deep - 1) + s[2] * (wide - 1), by = ay + s[1] * (deep - 1) + s[3] * (wide - 1);
        const int x0 = std::min(ax, bx), y0 = std::min(ay, by), x1 = std::max(ax, bx), y1 = std::max(ay, by);
        if (!inBuildArea(x0, y0) || !inBuildArea(x1, y1)) return false;
        for (int yy = y0; yy <= y1; ++yy)
            for (int xx = x0; xx <= x1; ++xx) {
                const std::int32_t t = at(xx, yy);
                const bool floor = open(t) && w().tiles[t].roomIndex < 0 && rule(t).damage == 0 && unclaimed(t);
                if (!siteGround(t) && !floor) return false;
            }
        if (ai.settings.tilesBetweenRooms != 0) {  // the ring around it, at most openness% open
            int ring = 0, opened = 0;
            for (int yy = y0 - 1; yy <= y1 + 1; ++yy)
                for (int xx = x0 - 1; xx <= x1 + 1; ++xx) {
                    if (xx >= x0 && xx <= x1 && yy >= y0 && yy <= y1) continue;
                    if (!w().inside(xx, yy)) continue;
                    ++ring;
                    opened += open(at(xx, yy));  // open ground (its own walls are walls: a heart walled in, The Pass)
                }
            if (ring > 0 && opened * 100 > ring * ai.settings.openness) return false;
        }
        ai.x0 = x0; ai.y0 = y0; ai.x1 = x1; ai.y1 = y1;
        ai.corridor = std::move(corridor);
        return true;
    }

    // NATIVE POLICY fallback when findSite failed from every seed: the
    // side x side square nearest the heart, each tile diggable or free floor,
    // touching its own floor (no corridor needed). The original keeps
    // retrying from random rooms, which on a crowded map can stall for good.
    bool findAnySite() {
        const Room* h = heart();
        if (h == nullptr) return false;
        const std::int32_t home = centre(*h);
        const auto [wideShape, deepShape] = shape(ai.room);
        int best = INT_MAX;
        std::int32_t bestThrough = -1;
        for (int turn = 0; turn < 2; ++turn)  // lying either way
        for (int y0 = 1; y0 + (turn ? wideShape : deepShape) < w().height; ++y0)
            for (int x0 = 1; x0 + (turn ? deepShape : wideShape) < w().width; ++x0) {
                const int sw = turn ? deepShape : wideShape, sh = turn ? wideShape : deepShape;
                const int d = std::abs(x0 + sw / 2 - tx(home)) + std::abs(y0 + sh / 2 - ty(home));
                if (d >= best || !inBuildArea(x0, y0) || !inBuildArea(x0 + sw - 1, y0 + sh - 1)) continue;
                bool ok = true, touches = false;
                std::int32_t through = -1;  // a wall of its own between: the corridor
                for (int y = y0 - 1; y <= y0 + sh && ok; ++y)
                    for (int x = x0 - 1; x <= x0 + sw && ok; ++x) {
                        const std::int32_t t = at(x, y);
                        const bool inside = x >= x0 && x < x0 + sw && y >= y0 && y < y0 + sh;
                        if (!inside) {
                            const bool corner = (x == x0 - 1 || x == x0 + sw) && (y == y0 - 1 || y == y0 + sh);
                            if (corner || !own(t)) continue;
                            if (open(t) && w().tiles[t].roomIndex < 0) touches = true;
                            else if (rule(t).canDig() && through < 0) through = t;  // NATIVE POLICY: through its own wall (a walled-in heart)
                            continue;
                        }
                        const bool floor = open(t) && w().tiles[t].roomIndex < 0 && rule(t).damage == 0 && unclaimed(t);
                        ok = siteGround(t) || floor;
                    }
                if (!ok || (!touches && through < 0)) continue;
                best = d;
                bestThrough = touches ? -1 : through;
                ai.x0 = x0; ai.y0 = y0; ai.x1 = x0 + sw - 1; ai.y1 = y0 + sh - 1;
            }
        if (best == INT_MAX) return false;
        ai.corridor.clear();
        if (bestThrough >= 0) ai.corridor.push_back(bestThrough);
        return true;
    }

    void digRoom() {
        for (const std::int32_t t : ai.corridor) tag(t);
        for (int y = ai.y0; y <= ai.y1; ++y)
            for (int x = ai.x0; x <= ai.x1; ++x) tag(at(x, y));
        setTask(Task::PlaceRoom);
    }

    void placeTiles() {
        bool done = true;
        for (int y = ai.y0; y <= ai.y1; ++y)
            for (int x = ai.x0; x <= ai.x1; ++x) {
                const Tile& t = w().tile(x, y);
                if (t.roomIndex >= 0 && w().rooms[t.roomIndex].definition == ai.room) continue;
                done = false;
                if (budget > 0 && own(at(x, y)) && open(at(x, y)) && t.roomIndex < 0 && placeRoom(ctx, p.id, x, y, ai.room)) --budget;
            }
        if (done) setTask(Task::Choose);
    }

    // --- attack -----------------------------------------------------------------
    // A keeper's strength (0x4FBDB0): the threat of every creature it has, its imps too, at its level.
    std::int64_t strength(PlayerId of) const {
        std::int64_t s = 0;
        for (const Creature& c : w().creatures)
            if (c.owner == of && c.life.health > 0) s += ctx.statsOf(c).threat;
        return s;
    }
    // Ready to attack (0x4FAB10): more than minCreaturesToAttack fighters,
    // all at attackSkillLevel. A few stragglers below it (no more than the
    // level itself, and not all of them) are levelled up once each (0x48B120)
    // - the computer's own help, which is what lets it attack while new
    // creatures keep arriving at level 1.
    bool ready() {
        // Both loaders cap the level at COMBAT_PIT_MAX_EXPERIENCE_LEVEL (0x4F88C8, 0x4F8F7A).
        const int skill = std::min<int>(ai.settings.attackSkillLevel, ctx.balance.pitMaxLevel);
        int fighters = 0, below = 0;
        for (const Creature& c : w().creatures)
            if (fighter(c)) { ++fighters; below += c.level < skill; }
        if (fighters <= ai.settings.minCreaturesToAttack) return false;
        if (below <= skill && below < fighters)
            for (Creature& c : w().creatures)
                if (fighter(c) && c.level < skill) levelUp(ctx, c);
        for (const Creature& c : w().creatures)
            if (fighter(c) && c.level < skill) return false;
        return true;
    }
    // Where it strikes (0x4FAEF0): a first attack on a keeper by attackTarget - a heart, a random room
    // (not a bridge), the room with the least or the most of that keeper's threat within 5 tiles of its
    // centre (0x4FAC40; the most, when none has any: no attack) - every later one a random room.
    std::int32_t targetIn(PlayerId enemy, bool first) {
        std::vector<const Room*> theirs;
        for (const Room& r : w().rooms) {
            const data::Definition* d = ctx.defs.rooms().find(r.definition);
            if (r.owner == enemy && !r.tiles.empty() && d != nullptr && d->name.find("Bridge") == std::string::npos) theirs.push_back(&r);
        }
        if (theirs.empty()) return -1;
        const int mode = first ? ai.settings.attackTarget : 1;
        const auto defended = [&](const Room* r) {
            const std::int32_t c = centre(*r);
            std::int64_t t = 0;
            for (const Creature& o : w().creatures)
                if (o.owner == enemy && o.life.health > 0 && std::abs(o.position.x / kTile - tx(c)) <= 5 && std::abs(o.position.y / kTile - ty(c)) <= 5)
                    t += ctx.statsOf(o).threat;
            return t;
        };
        switch (mode) {
        case 1: return centre(*theirs[w().rng.below(std::uint32_t(theirs.size()))]);
        case 2: return centre(**std::min_element(theirs.begin(), theirs.end(), [&](auto a, auto b) { return defended(a) < defended(b); }));
        case 3: {
            const Room* most = *std::max_element(theirs.begin(), theirs.end(), [&](auto a, auto b) { return defended(a) < defended(b); });
            return defended(most) > 0 ? centre(*most) : -1;
        }
        default:
            for (const Room* r : theirs) if (ctx.balance.kindOf(r->definition) == ctx.balance.heartRoom) return centre(*r);
            return centre(*theirs.front());
        }
    }
    // Its own room farthest from its heart (0x4FADF0).
    std::int32_t farthestRoom(std::int32_t home) {
        std::int32_t best = -1;
        int bestD = -1;
        for (const Room* r : rooms()) {
            const data::Definition* d = ctx.defs.rooms().find(r->definition);
            if (d == nullptr || d->name.find("Bridge") != std::string::npos) continue;
            const std::int32_t c = centre(*r);
            if (const int dd = std::abs(tx(c) - tx(home)) + std::abs(ty(c) - ty(home)); dd > bestD) { bestD = dd; best = c; }
        }
        return best;
    }
    bool considerAttack() {
        const ComputerKeeperSettings& s = ai.settings;
        const Room* h = heart();
        using Hold = ComputerKeeper::Hold;
        const auto hold = [&](Hold why) { ai.hold = why; return false; };
        if (s.neverAttack || h == nullptr) return hold(Hold::Never);
        if (w().tick < ai.attackAfter) return hold(Hold::Cooldown);
        if (p.callToArmsTile >= 0) return hold(Hold::Banner);
        if (s.needAllRoomsToAttack && !ai.allRoomsBuilt) return hold(Hold::Rooms);
        if (!ready()) {
            int fighters = 0;
            for (const Creature& c : w().creatures) fighters += fighter(c);
            return hold(fighters <= s.minCreaturesToAttack ? Hold::Few : Hold::Levels);
        }
        // Breaking in (phase B): the first keeper all of whose breaches are made ready has one of them
        // dug through, from its head to its target, and the attack follows - one a time.
        for (const Player& o : w().players) {
            if (o.id < kFirstKeeper || o.id >= ai.breachesLeft.size() || !o.playing() || !hostile(ctx, p.id, o.id) ||
                ai.breachesLeft[o.id] != 0)
                continue;
            const auto b = std::find_if(ai.breaches.begin(), ai.breaches.end(), [&](const ComputerKeeper::Breach& x) { return x.enemy == o.id; });
            if (b == ai.breaches.end()) continue;
            const ComputerKeeper::Breach breach = *b;
            ai.breaches.erase(b);
            // NATIVE POLICY: its breaches spent, it makes new ones ready (the original never attacks that
            // keeper again unless its settings are reset).
            if (std::none_of(ai.breaches.begin(), ai.breaches.end(), [&](const ComputerKeeper::Breach& x) { return x.enemy == o.id; }))
                ai.breachesLeft[o.id] = 0xFF;
            ai.enemy = o.id;
            ai.hold = Hold::None;
            return startTunnel(breach.head, breach.to, Task::Attack) || hold(Hold::NoWay);
        }
        const std::int64_t ours = strength(p.id);
        const std::int32_t home = centre(*h);
        PlayerId enemy = 0;
        int bestD = INT_MAX;
        for (const Player& o : w().players) {
            if (o.id < kFirstKeeper || !o.playing() || !hostile(ctx, p.id, o.id)) continue;
            if (s.onlyAttackAttackers && o.id != ai.attackedBy) continue;
            if (strength(o.id) * s.attackSuperiority / 100 > ours) continue;
            // The nearest by heart to heart (CPlayer +0xB43).
            const Room* theirHeart = nullptr;
            for (const Room& r : w().rooms) if (r.owner == o.id && ctx.balance.kindOf(r.definition) == ctx.balance.heartRoom && !r.tiles.empty()) theirHeart = &r;
            if (theirHeart == nullptr) continue;
            const std::int32_t t = centre(*theirHeart);
            if (const int d = std::abs(tx(t) - tx(home)) + std::abs(ty(t) - ty(home)); d < bestD) { bestD = d; enemy = o.id; }
        }
        if (enemy == 0) return hold(Hold::Stronger);
        const bool first = !(ai.attackedOnce >> enemy & 1u);
        const std::int32_t to = targetIn(enemy, first);
        // Whence: a first attack by attackStart (0x4FADF0 / random / heart / nearest the target), a later one a random room.
        std::int32_t from = home;
        switch (first ? s.attackStart : 1) {
        case 0: from = farthestRoom(home); break;
        case 1: from = randomRoom(); break;
        case 2: break;
        default: if (to >= 0) from = nearestOwnOpen(to); break;
        }
        if (from < 0) from = home;
        if (to < 0) return hold(Hold::NoWay);
        ai.attackedOnce = std::uint8_t(ai.attackedOnce | 1u << enemy);
        ai.enemy = enemy;
        // Making a breach ready (phase A): breachPoints of them a keeper before it breaks in.
        if (enemy < ai.breachesLeft.size() && ai.breachesLeft[enemy] == 0xFF) ai.breachesLeft[enemy] = s.breachPoints;
        if (enemy < ai.breachesLeft.size() && ai.breachesLeft[enemy] > 0) {
            --ai.breachesLeft[enemy];
            ai.hold = Hold::None;
            return startTunnel(from, to, Task::Choose, true) || hold(Hold::NoWay);
        }
        ai.hold = Hold::None;
        return startTunnel(from, to, Task::Attack) || hold(Hold::NoWay);
    }
    void launchAttack() {
        // The last tile of its own along the tunnel, the first of the enemy's.
        std::int32_t drop = ai.from, banner = ai.to;
        for (const std::int32_t t : ai.corridor) {
            if (own(t) && open(t)) drop = t;
            if (w().tiles[t].owner == ai.enemy && open(t)) { banner = t; break; }
        }
        for (const EntityId id : chosen([&](const Creature& c) { return !c.inCombat() && c.life.health * 2 > ctx.statsOf(c).hp; }))
            if (const Creature* c = byId(id); c != nullptr && spend()) carry(*c, drop);
        ai.callToArmsUntil = w().tick + turnsToTicks(std::max<std::uint16_t>(ai.settings.removeCallToArmsAfter, 1), ctx.balance.workPeriodTicks);
        if (!castSpell(ctx, p.id, spell::kCallToArms, tx(banner), ty(banner))) castSpell(ctx, p.id, spell::kCallToArms, tx(drop), ty(drop));
        ai.attackAfter = w().tick + std::max<std::uint64_t>(turnsToTicks(ai.settings.attackCooldown * kTurnsPerSecond, ctx.balance.workPeriodTicks),
                                                            kMinAttackCooldownSeconds * kTicksPerSecond);
        setTask(Task::Choose);
    }
    // Its banner comes down (0x4FEFC0) at its time, or with fewer than removeCallToArmsOwn fighters of its
    // own, or fewer than removeCallToArmsEnemies enemies (an enemy heart one more) within
    // removeCallToArmsRange tiles of it.
    void endCallToArms() {
        bool few = false;
        if (p.callToArmsTile >= 0 && ai.callToArmsUntil != 0) {
            const ComputerKeeperSettings& s = ai.settings;
            int own = 0, enemies = 0;
            const int bx = tx(p.callToArmsTile), by = ty(p.callToArmsTile), r = s.removeCallToArmsRange;
            for (const Creature& c : w().creatures) {
                if (c.life.health <= 0) continue;
                own += fighter(c);
                if (hostile(ctx, p.id, c.owner) && std::abs(c.position.x / kTile - bx) <= r && std::abs(c.position.y / kTile - by) <= r) ++enemies;
            }
            for (const Room& h : w().rooms)
                if (ctx.balance.kindOf(h.definition) == ctx.balance.heartRoom && hostile(ctx, p.id, h.owner) && !h.tiles.empty() &&
                    std::abs(tx(centre(h)) - bx) <= r && std::abs(ty(centre(h)) - by) <= r)
                    ++enemies;
            few = own < s.removeCallToArmsOwn || enemies < s.removeCallToArmsEnemies;
        }
        if (p.callToArmsTile >= 0 && ai.callToArmsUntil != 0 && (w().tick >= ai.callToArmsUntil || few)) {
            cancelCallToArms(ctx, p.id);
            ai.callToArmsUntil = 0;
        }
    }

    // --- the Combat Pit ---------------------------------------------------------------
    // While not ready to attack (step 6, 0x4FF5C0 [inf]): two of its fighters
    // past the Training Room's cap and under the pit's, idle and healthy, are
    // dropped on a pit's arena to fight each other for experience.
    // NATIVE POLICY: the original's choice of who and where is unresolved.
    void trainInPit() {
        if (!beginsSecond(w().tick) || budget < 1) return;  // one pupil an action, a second apart
        std::vector<std::int32_t> arena;
        for (const Room* r : rooms(ctx.balance.combatPitRoom))
            for (const std::int32_t t : r->tiles)
                if (pitArena(ctx, p.id, tx(t), ty(t))) arena.push_back(t);
        if (arena.empty()) return;
        int fighting = 0;
        for (const Creature& c : w().creatures) fighting += c.owner == p.id && c.pitTile >= 0;
        if (fighting >= 2) return;
        const std::vector<EntityId> pupils = chosen([&](const Creature& c) {
            return !c.inCombat() && c.pitTile < 0 && c.level >= ctx.balance.trainingMaxLevel && c.level < ctx.balance.pitMaxLevel &&
                   c.life.health * 4 > ctx.statsOf(c).hp * 3;
        });
        for (std::size_t i = 0; i < pupils.size() && fighting < 2; ++i)
            if (const Creature* c = byId(pupils[i]); c != nullptr && spend() && carry(*c, arena[(i * 7) % arena.size()])) ++fighting;
    }

    // Under-levelled fighters are sent to train (0x4FAB10 [inf]): an idle one
    // under the Training Room's cap is set down on a free training tile and
    // trains. NATIVE POLICY: one a second, while not ready to attack.
    void sendToTrain() {
        if (!beginsSecond(w().tick) || budget < 1) return;
        std::vector<std::int32_t> free;
        for (const Room* r : rooms(ctx.balance.trainingRoom))
            for (const std::int32_t t : r->tiles) {
                bool taken = false;
                for (const Creature& c : w().creatures) taken |= isRoomWork(c.job.kind) && c.job.tile == t;
                if (!taken) free.push_back(t);
            }
        if (free.empty() || p.gold < -ctx.balance.trainingGoldPerSecond) return;
        for (const EntityId id : chosen([&](const Creature& c) {
                 return c.job.kind == JobKind::None && !c.inCombat() && c.level < ctx.balance.trainingMaxLevel &&
                        ctx.statsOf(c).trainingExpPerSecond > 0;
             })) {
            const Creature* c = byId(id);
            const std::int32_t t = free[w().rng.below(std::uint32_t(free.size()))];
            if (c == nullptr || !spend() || !carry(*c, t)) return;
            for (Creature& moved : w().creatures)
                if (moved.id == id) {
                    moved.job = Job{JobKind::Train, t, t, w().tick};
                    moved.life.workUntil = 0;
                }
            return;
        }
    }

    // --- prisoners (0x5006D0) -----------------------------------------------------
    // An enemy prisoner goes, by hand, where imprisonedAction says: the Torture
    // Chamber to convert, the Temple's pool, or the Combat Pit's arena.
    void prisoners() {
        if (!beginsSecond(w().tick) || budget < 1) return;
        const std::uint16_t room = ai.settings.imprisonedAction == 1 ? ctx.balance.templeRoom
                                 : ai.settings.imprisonedAction == 2 ? ctx.balance.combatPitRoom : ctx.balance.tortureRoom;
        std::vector<std::int32_t> places;
        for (const Room* r : rooms(room))
            for (const std::int32_t t : r->tiles) {
                const bool ok = room == ctx.balance.tortureRoom ? true
                              : room == ctx.balance.templeRoom ? templePool(ctx, p.id, tx(t), ty(t)) : pitArena(ctx, p.id, tx(t), ty(t));
                bool taken = false;
                for (const Creature& c : w().creatures) taken |= c.captive.place == Creature::Captivity::Place::Torture && c.position.x / kTile == tx(t) && c.position.y / kTile == ty(t);
                if (ok && !taken) places.push_back(t);
            }
        if (places.empty()) return;
        for (const Creature& c : w().creatures) {
            if (c.captive.place != Creature::Captivity::Place::Prison || c.captive.jailer != p.id || c.down(w().tick)) continue;
            const int cx = c.position.x / kTile, cy = c.position.y / kTile;
            if (!spend() || !pickUp(ctx, p.id, cx, cy)) return;
            const std::int32_t t = places.front();
            if (!dropFromHand(ctx, p.id, tx(t), ty(t))) dropFromHand(ctx, p.id, cx, cy);
            return;
        }
    }

    // --- Sight of Evil (0x5003A0) --------------------------------------------------
    void sightOfEvil() {
        const std::uint8_t mode = ai.settings.sightOfEvil;
        // One window at a time (the bridge has a single slot, 0x441510).
        // NATIVE POLICY: only with a Call To Arms' mana to spare after it (an
        // unchecked 20% a turn at 5000 a cast starves a small dungeon).
        if (mode == 0 || budget < 1 || w().tick < p.sightOfEvil.until || w().rng.below(100) >= (mode == 1 ? 2u : 20u)) return;
        const auto soe = ctx.balance.spells.find(spell::kSightOfEvil), cta = ctx.balance.spells.find(spell::kCallToArms);
        if (soe == ctx.balance.spells.end() || p.mana < soe->second.manaCost + (cta != ctx.balance.spells.end() ? cta->second.manaCost : 0)) return;
        for (int k = 0; k < 8; ++k) {
            const int x = int(w().rng.below(std::uint32_t(w().width))), y = int(w().rng.below(std::uint32_t(w().height)));
            const PlayerId owner = w().tile(x, y).owner;
            if (mode == 2 && (owner < kFirstKeeper || !hostile(ctx, p.id, owner))) continue;
            if (castSpell(ctx, p.id, spell::kSightOfEvil, x, y)) { --budget; return; }
        }
    }

    // --- traps and doors (0x5000A0) ----------------------------------------------
    // With a Workshop, 10% of turns and then trapDoorPercent%: a tile on the
    // perimeter of its rooms' bounding box grown by rand(10) - 2 gets a door
    // (between two walls) or a trap (open corridor).
    // NATIVE POLICY: the type is the costliest it can afford of what it may
    // build (the original's preference choice, 0x4FFD80, is unresolved); at
    // most kMaxBlueprints wait at a time.
    void trapsAndDoors() {
        static constexpr int kMaxBlueprints = 2;
        if (rooms(ctx.balance.workshopRoom).empty() || w().rng.below(100) >= 10 ||
            int(w().rng.below(100)) >= ai.settings.trapDoorPercent || budget <= 0)
            return;
        int waiting = 0;
        for (const Door& d : w().doors) waiting += d.owner == p.id && d.blueprint;
        for (const Trap& t : w().traps) waiting += t.owner == p.id && t.blueprint;
        if (waiting >= kMaxBlueprints) return;
        int x0 = w().width, y0 = w().height, x1 = -1, y1 = -1;
        for (const Room* r : rooms())
            for (const std::int32_t t : r->tiles) {
                x0 = std::min(x0, tx(t)); y0 = std::min(y0, ty(t));
                x1 = std::max(x1, tx(t)); y1 = std::max(y1, ty(t));
            }
        if (x1 < 0) return;
        const int grow = int(w().rng.below(10)) - 2;
        x0 = std::max(1, x0 - grow); y0 = std::max(1, y0 - grow);
        x1 = std::min(w().width - 2, x1 + grow); y1 = std::min(w().height - 2, y1 + grow);
        std::vector<std::int32_t> edge;
        for (int x = x0; x <= x1; ++x) { edge.push_back(at(x, y0)); edge.push_back(at(x, y1)); }
        for (int y = y0 + 1; y < y1; ++y) { edge.push_back(at(x0, y)); edge.push_back(at(x1, y)); }
        const auto walled = [&](std::int32_t t) {
            const auto solid = [&](int x, int y) { return !w().inside(x, y) || rule(at(x, y)).solid; };
            const int x = tx(t), y = ty(t);
            return (solid(x - 1, y) && solid(x + 1, y)) || (solid(x, y - 1) && solid(x, y + 1));
        };
        const auto best = [&](DefenceKind kind) {
            std::uint8_t pick = 0;
            std::int32_t cost = -1;
            if (kind == DefenceKind::Door) {
                for (const auto& [id, r] : ctx.balance.doors)
                    if (!r.barricade() && r.goldCost <= p.gold && r.goldCost > cost &&
                        w().usable(data::AvailabilityKind::Door, p.id, id, ctx.balance.everythingAvailable)) {
                        pick = id; cost = r.goldCost;
                    }
            } else {
                for (const auto& [id, r] : ctx.balance.traps)
                    if (r.goldCost <= p.gold && r.goldCost > cost &&
                        w().usable(data::AvailabilityKind::Trap, p.id, id, ctx.balance.everythingAvailable)) {
                        pick = id; cost = r.goldCost;
                    }
            }
            return pick;
        };
        for (int k = 0; k < 8; ++k) {
            const std::int32_t t = edge[w().rng.below(std::uint32_t(edge.size()))];
            if (!own(t) || !open(t) || w().tiles[t].roomIndex >= 0) continue;
            const DefenceKind kind = walled(t) ? DefenceKind::Door : DefenceKind::Trap;
            const std::uint8_t type = best(kind);
            if (type != 0 && placeDefence(ctx, p.id, kind, type, tx(t), ty(t))) { --budget; return; }
        }
    }

    // --- the task machine ---------------------------------------------------------
    // Nothing on: the processes that may start now, by their weight
    // (AiProfile; the defaults are the original's order, 0x4FC690).
    void choose() {
        std::string because;
        const std::uint16_t room = nextRoom(&because);
        ai.allRoomsBuilt = room == 0;
        const bool poor = p.gold < ai.settings.digGoldBelow;
        const data::Definition* d = room ? ctx.defs.rooms().find(room) : nullptr;
        const std::int64_t cost = d ? std::int64_t(RoomRule::from(*d).cost) * area(room) : 0;
        std::vector<std::pair<std::int32_t, const std::string*>> order;
        for (const AiProfile::Process& pr : ctx.balance.aiOf(p.id).processes)
            if (pr.weight > 0) order.push_back({pr.weight, &pr.name});
        std::stable_sort(order.begin(), order.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
        const data::Definition* named = room ? ctx.defs.rooms().find(room) : nullptr;
        const std::string roomName = named ? named->name : "-";
        for (const auto& [weight, name] : order)
            if (process(*name, room, poor, cost)) {
                if (*name == "attack") ai.why = "attack keeper " + std::to_string(ai.enemy);
                else if (*name == "gold") ai.why = poor ? "gold: poor" : "gold: for " + roomName;
                else ai.why = *name + " " + roomName + ": " + because;
                return;
            }
    }
    // One process: true when it started something (or settled the room).
    bool process(const std::string& name, std::uint16_t room, bool poor, std::int64_t cost) {
        if (name == "attack") return considerAttack();
        if (name == "capture") {  // the room it wants next, as a neutral one to take
            if (room == 0) return false;
            if (room == ctx.balance.portalRoom) {  // a tunnel to it, the imps convert it
                const std::int32_t portal = neutralRoom(room);
                if (!startTunnel(nearestOwnOpen(portal), portal, Task::Choose)) giveUp(room);
                return true;
            }
            return captureNeutral(room);
        }
        if (name == "gold") return (room == 0 ? poor : cost > p.gold || poor) && goForGold();
        if (name == "build") {  // the room it wants next, dug and placed
            if (room == 0) return false;
            if (cost > p.gold) { giveUp(room); return true; }
            ai.room = room;
            ai.seed = seedFor(room);
            if (ai.seed < 0) return true;
            ai.direction = std::uint8_t(w().rng.below(4));
            ai.triedDirections = 0;
            ai.reseeds = 0;
            setTask(Task::FindSite);
            return true;
        }
        return false;
    }

    // A neutral room of that kind within reach: tunnel to it (0x4FC690).
    bool captureNeutral(std::uint16_t room) {
        const Room* h = heart();
        const std::int32_t target = neutralRoom(room);
        if (h == nullptr || target < 0) return false;
        const std::int32_t home = centre(*h);
        const auto d2 = [&](std::int32_t a, std::int32_t b) {
            return (tx(a) - tx(b)) * (tx(a) - tx(b)) + (ty(a) - ty(b)) * (ty(a) - ty(b));
        };
        std::int32_t from = -1;
        const int heartRange = ai.settings.neutralRoomRange;
        if (d2(home, target) < heartRange * heartRange) {
            int best = INT_MAX;
            for (const Room* r : rooms())
                if (const std::int32_t c = centre(*r); d2(c, target) < best) { best = d2(c, target); from = c; }
        } else {  // its own ground on the ring around the room (0x4FC3B0)
            const int k = ai.settings.neutralRoomRangeFromClaimed + 2;
            int best = INT_MAX;
            for (int dy = -k; dy <= k; ++dy)
                for (int dx = -k; dx <= k; ++dx) {
                    if (std::max(std::abs(dx), std::abs(dy)) != k || !w().inside(tx(target) + dx, ty(target) + dy)) continue;
                    const std::int32_t t = at(tx(target) + dx, ty(target) + dy);
                    if (own(t) && open(t) && d2(t, target) < best) { best = d2(t, target); from = t; }
                }
        }
        if (from < 0 || !startTunnel(from, target, Task::Choose)) return false;
        // NATIVE POLICY: other rooms come first while its imps convert this one.
        ai.putOff(room, w().tick + kRetrySeconds * kTicksPerSecond);
        return true;
    }

    // No site, no gold, no way: another room first, this one again later.
    void giveUp(std::uint16_t room) {
        ai.putOff(room, w().tick + kRetrySeconds * kTicksPerSecond);
        ai.room = 0;
        setTask(Task::Choose);
    }

    void step() {
        if (ai.task != Task::Choose && w().tick - ai.taskSince > kTaskTimeoutTicks) {
            if (ai.task == Task::PlaceRoom) ai.room = 0;
            if (ai.task == Task::Tunnel) dropCorridor();
            setTask(Task::Choose);
        }
        switch (ai.task) {
        case Task::Choose: choose(); break;
        case Task::FindSite:
            if (findSite()) { setTask(Task::DigRoom); break; }
            ai.direction = (ai.direction + 1) & 3;
            if (++ai.triedDirections < 4) break;
            ai.triedDirections = 0;
            if (++ai.reseeds < kMaxReseeds && w().rng.below(100) < 95 && (ai.seed = randomRoom()) >= 0) break;
            if (findAnySite()) { setTask(Task::DigRoom); break; }
            giveUp(ai.room);
            break;
        case Task::DigRoom: digRoom(); break;
        case Task::PlaceRoom: placeTiles(); break;
        case Task::GoldDig: digGold(); break;
        case Task::Tunnel:
            if (outstandingTags() < kMaxOutstandingTags)
                for (const std::int32_t t : ai.corridor) tag(t);
            if (bridged() && tunnelOpen()) setTask(ai.next);
            break;
        case Task::Attack: launchAttack(); break;
        }
    }

    // Gold tags left unworked (unreachable, or the seam is gone) come off
    // after a while, so the next gold run can start (untagGoldCounter, 0x500C20).
    void untagGold() {
        if (ai.untagGoldAt == 0 || w().tick < ai.untagGoldAt) return;
        ai.untagGoldAt = 0;
        for (std::size_t t = 0; t < w().tiles.size(); ++t)
            if (rule(std::int32_t(t)).goldValue > 0) w().tiles[t].tagged &= std::uint8_t(~(1u << p.id));
    }

    // Creature moves (0x503690): 10% of turns, an idle one to its work room.
    void creatureMoves() {
        if (budget < 1 || w().rng.below(10) != 0) return;
        for (const EntityId id : chosen([&](const Creature& c) {
                 return c.job.kind == JobKind::None && !c.inCombat() && c.motion.activity != Activity::Walking;
             })) {
            Creature* c = nullptr;
            for (Creature& o : w().creatures) if (o.id == id) c = &o;
            if (c == nullptr) continue;
            const CreatureStats& s = ctx.statsOf(*c);
            for (const CreatureStats::Job& j : s.happyJobs) {
                if (j.chance <= 0 || !startJobOfType(ctx, *c, j.type)) continue;
                if (!isRoomWork(c->job.kind)) { c->job = Job{}; c->motion.path.clear(); c->motion.activity = Activity::Idle; continue; }
                const Job job = c->job;
                const bool moved = spend() && carry(*c, job.tile);  // `c` may be gone: the hand moved it
                for (Creature& o : w().creatures)
                    if (o.id == id) {
                        o.job = moved ? job : Job{};  // not moved: it walks there itself another time
                        o.life.workUntil = 0;
                        if (!moved) { o.motion.path.clear(); o.motion.activity = Activity::Idle; }
                    }
                return;
            }
        }
    }

    void train() {
        if (!ready()) { trainInPit(); sendToTrain(); }
    }
    // Its character (ComputerKeeper::styled), from the game's random stream.
    void style() {
        ai.styled = true;
        auto& order = ai.settings.roomList;
        for (int k = 0; k < 4; ++k) {  // its first two rooms stay; later ones may change places with the next
            const std::size_t i = 2 + w().rng.below(std::uint32_t(order.size() - 3));
            if (order[i] != 0 && order[i + 1] != 0) std::swap(order[i], order[i + 1]);
        }
        for (std::size_t r = 0; r < ai.wider.size(); ++r) {
            ai.wider[r] = std::int8_t(int(w().rng.below(3)) - 1);
            ai.deeper[r] = std::int8_t(int(w().rng.below(3)) - 1);
            ai.nearPick[r] = std::uint8_t(w().rng.below(100) < 30 ? 1 : 0);
        }
    }
    // Its checks (AiProfile), each on its turns, in their order.
    void tick(std::uint64_t turn) {
        if (!ai.styled) style();
        using Check = void (Keeper::*)();
        static const std::pair<const char*, Check> kChecks[] = {
            {"untag_gold", &Keeper::untagGold},           {"retreat", &Keeper::retreat},
            {"defend", &Keeper::defend},                   {"create_imps", &Keeper::createImps},
            {"train", &Keeper::train},                     {"traps_and_doors", &Keeper::trapsAndDoors},
            {"prisoners", &Keeper::prisoners},             {"creature_moves", &Keeper::creatureMoves},
            {"sight_of_evil", &Keeper::sightOfEvil},       {"end_call_to_arms", &Keeper::endCallToArms},
            {"research_moves", &Keeper::researchMoves},
        };
        for (const AiProfile::Check& c : ctx.balance.aiOf(p.id).checks) {
            if (!c.on || turn % std::uint64_t(c.every) != 0) continue;
            for (const auto& [name, run] : kChecks)
                if (c.name == name) (this->*run)();
        }
        while (budget > 0) {  // a step spends one action unless it spent its own (room tiles)
            const Task before = ai.task;
            const int left = budget;
            step();
            if (budget == left) --budget;
            if (ai.task == before) break;  // waiting on imps or gold
        }
    }
};

}  // namespace

void runComputerKeepers(SystemContext& ctx) {
    World& w = ctx.world;
    const std::uint32_t turnTicks = turnPeriod(ctx.balance.workPeriodTicks);
    if (!beginsTurn(w.tick, turnTicks)) return;
    for (Player& p : w.players) {
        if (!p.computer.on) continue;
        Keeper{ctx, p, p.computer, p.computer.settings.speed}.tick(ticksToTurns(w.tick, turnTicks));
    }
}

}  // namespace dk2::game
