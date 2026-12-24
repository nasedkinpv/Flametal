// Creature life for keeper creatures (not workers; arrivals: systems/Portals.cpp):
// a lair tile each, sleep with healing, hunger and eating chickens, wages,
// anger, and leaving when angry.
//
// Data: creature pool and timings from named variables (VariableTypes.h:
// ENTRANCE_GENERATION_SPEED_SECONDS, CREATURES_SUPPORTED_BY_FIRST_PORTAL /
// PER_ADDITIONAL_PORTAL, TIME_BEFORE_FIRST_PAY_DAY_SECONDS,
// PAY_DAY_FREQUENCY_SECONDS, DELAY_BEFORE_PAY_REEVALUATION_SECONDS,
// MODIFY_HEALTH_OF_CREATURE_IN_LAIR_PER_SECOND,
// MODIFY_ANGER_OF_CREATURE_IN_LAIR_PER_SECOND,
// CREATURE_SLEEPS_WHEN_BELOW_PERCENT_HEALTH); per creature from Creatures.kwd
// (attraction, time awake/asleep, pay, hp, hunger, anger rates, unhappy
// threshold, lair object).
//
// As OpenKeeper models the original:
// - hunger (CreatureController.isHungry/sate): hungry hungerSeconds after the
//   last full meal, eats hungerFill chickens of its keeper, nearest first, no
//   reservation; a failed search waits TIME_BETWEEN_REATTEMPTING_HUNGER_SECONDS;
// - wages (PayDaySystem): pay day adds the wage to the debt, and the creature
//   leaves what it does for the nearest gold pile of its Treasury or heart
//   it can reach (state 187: one of 8 spots round the pile's tile, 1/6,
//   1/2, 5/6 of it, table 0x698C20) and takes it there (189, 0x4F4510); no
//   pile, or too little: retried every reevaluation delay, at most 2 empty
//   attempts per pay day; the creature keeps half of what it got, up to
//   what it carries; unpaid adds angerNoPay/4 per original turn;
// - anger (CreatureMood, CreatureMoodSystem): six counters 0..65533, rates
//   per second /4 per turn, no-lair anger while the keeper has a lair and the
//   creature none, lair recovery per second while sleeping in it; unhappy at
//   unhappyPercent of 32767, angry above 32767.
// From DKII-DX.exe (anger 0x478d00 each turn, add 0x487030; pickers 0x4782c0
// unhappy, 0x4784c0 angry):
// - no lair, while it has none and a Lair is available or built; no food,
//   while it has eaten nothing of the meal it is owed and a Hatchery is
//   available or built (each chicken takes NoFood / hungerFill off, a full
//   meal clears it); no pay while wages are owed (cleared once paid); no
//   work, each time it finds no liked job (never cleared); a claimed lair
//   clears no lair; praying and the lair take anger off (Work.cpp);
// - unhappy or angry, every 5 s it picks from its record's unhappy or angry
//   jobs by chance (the first that can be done if the roll's cannot); an
//   angry one that finds nothing tries its unhappy jobs; leave (10) and
//   rebel (16) walk to a portal and are gone, sulk (15) sits in its lair.
// Attacking rooms and walls, and rebels with no way out: systems/Angry.cpp.
// NATIVE POLICY: Policy::mealSeconds per chicken; sulking lasts its sleep
// time; stealing and attacking the heart (13, 14, 17-19) are not picked
// (they only complete for heroes). Creatures that joined within
// PAY_DAY_CUT_OFF_TIME_SECONDS of a pay day skip it.
#include "dk2_game/systems/CombatSystems.h"
#include "dk2_game/systems/CreaturesSystems.h"
#include "dk2_game/systems/JobInterrupt.h"
#include "dk2_game/systems/EconomySystems.h"
#include "dk2_game/systems/LevelSystems.h"
#include "dk2_game/systems/RoomsSystems.h"

#include "dk2_game/systems/PlacesTaken.h"

#include <algorithm>
#include <cstdio>
#include <climits>
#include <cmath>
#include <cstdlib>
#include <unordered_set>

namespace dk2::game {
// Sets `kind` at `tile` and walks there; false (no job) when it cannot.
bool walkTo(SystemContext& ctx, Creature& c, JobKind kind, std::int32_t tile) {
    World& w = ctx.world;
    const int cx = c.position.x / kTile, cy = c.position.y / kTile;
    c.job = Job{kind, tile, tile, w.tick};
    if (cy * w.width + cx == tile) {
        c.motion.activity = Activity::Idle;
        return true;
    }
    if (!ctx.paths.find(w, cx, cy, tile % w.width, tile / w.width, c.owner, c.motion.path, 6000, ctx.statsOf(c).flags)) {
        c.job = Job{};
        return false;
    }
    if (moveSpells(ctx, c, tile)) return true;  // there already
    c.motion.next = 0;
    c.motion.activity = Activity::Walking;
    return true;
}

namespace {



std::size_t roomTiles(const World& w, PlayerId owner, std::uint16_t room) {
    std::size_t n = 0;
    for (const Room& r : w.rooms)
        if (r.owner == owner && r.definition == room) n += r.tiles.size();
    return n;
}

void stop(Creature& c) {
    c.job = Job{};
    c.motion.activity = Activity::Idle;
    c.motion.path.clear();
    c.motion.next = 0;
}


void payDay(SystemContext& ctx) {
    World& w = ctx.world;
    if (w.nextPayDay == 0) w.nextPayDay = w.tick + static_cast<std::uint64_t>(ctx.balance.firstPayDaySeconds) * kTicksPerSecond;
    if (w.tick < w.nextPayDay) return;
    w.nextPayDay = w.tick + static_cast<std::uint64_t>(std::max(ctx.balance.payDaySeconds, 1)) * kTicksPerSecond;
    for (const Player& p : w.players)
        if (p.id >= kFirstKeeper) {
            raisePlayerEvent(w, p.id, std::uint8_t(data::TriggerCondition::LevelPayDay));
            w.addNotice(p.id, PlayerMessage::kPayDay);  // 0x4BE1E3
        }
    // Joined within PAY_DAY_CUT_OFF_TIME_SECONDS of it (compared in turns,
    // 0x48750c): this pay day passes it by.
    const std::uint64_t cutOff = turnsToTicks(std::max(ctx.balance.variables.misc(data::Misc::PAY_DAY_CUT_OFF_TIME_SECONDS, 120), 0),
                                              ctx.balance.workPeriodTicks);
    for (Creature& c : w.creatures) {
        if (c.owner < kFirstKeeper || c.hero || isWorker(ctx, c)) continue;
        if (c.life.arrivedAt != 0 && w.tick - c.life.arrivedAt < cutOff) continue;
        c.life.owedPay += ctx.statsOf(c).pay;
        c.life.payAttempts = 0;
        c.life.nextPayTry = w.tick;
    }
}

// At the pile on `tile` (0x4F4510): from that pile and on round its room's piles (the room's tile
// list from there, wrapping) until the wage is paid; what is still owed is fetched elsewhere next.
// An empty take spends an attempt and tells the keeper there is no gold (0x37) only when it has none
// in any pile (0x47B230 tests the keeper's gold, not the pile's): with gold elsewhere - a pile emptied
// by those before it - it heads for another at once.
void collectPay(SystemContext& ctx, Creature& c, std::int32_t tile) {
    CreatureLife& l = c.life;
    World& w = ctx.world;
    if (l.jackpotOwed > 0 && tile >= 0 && w.tiles[std::size_t(tile)].owner == c.owner) {  // its jackpot, from this pile (0x457560)
        const std::int32_t take = std::min(w.tiles[std::size_t(tile)].gold, l.jackpotOwed);
        w.tiles[std::size_t(tile)].gold -= take;
        if (Player* p = w.player(c.owner)) p->gold -= take;
        l.jackpotOwed -= take;
        c.goldCarried = static_cast<std::uint16_t>(std::min<std::int32_t>(c.goldCarried + take, 0xFFFF));
        if (l.jackpotOwed == 0) l.jackpotUntil = 0;
    }
    std::int32_t got = 0;
    if (tile >= 0 && w.tiles[std::size_t(tile)].owner == c.owner) {
        const std::int32_t ri = w.tiles[std::size_t(tile)].roomIndex;
        std::vector<std::int32_t> round{tile};
        if (ri >= 0) {
            const std::vector<std::int32_t>& tiles = w.rooms[std::size_t(ri)].tiles;
            const auto at = std::find(tiles.begin(), tiles.end(), tile);
            if (at != tiles.end()) {
                round.assign(at, tiles.end());
                round.insert(round.end(), tiles.begin(), at);
            }
        }
        for (const std::int32_t t : round) {
            if (got >= l.owedPay) break;
            Tile& pile = w.tiles[std::size_t(t)];
            if (pile.owner != c.owner || pile.gold <= 0) continue;
            const std::int32_t take = std::min(pile.gold, l.owedPay - got);
            pile.gold -= take;
            got += take;
        }
        if (Player* p = w.player(c.owner)) p->gold -= got;
    }
    l.owedPay -= got;
    const bool goldElsewhere = l.owedPay > 0 && std::any_of(w.tiles.begin(), w.tiles.end(), [&](const Tile& t) {
        return t.owner == c.owner && t.gold > 0 && tileGoldCapacity(ctx, std::int32_t(&t - w.tiles.data())) > 0;
    });
    if (got == 0 && !goldElsewhere) {
        ++l.payAttempts;
        ctx.world.addNotice(c.owner, PlayerMessage::kCannotPayWages);  // 0x47B25E
    }
    l.nextPayTry = goldElsewhere ? ctx.world.tick : ctx.world.tick + static_cast<std::uint64_t>(std::max(ctx.balance.payRetrySeconds, 1)) * kTicksPerSecond;
    c.goldCarried = static_cast<std::uint16_t>(
        std::max<std::int32_t>(c.goldCarried, std::min<std::int32_t>(c.goldCarried + got / 2, ctx.statsOf(c).maxGoldHeld)));
    if (got > 0) l.justPaid = true;  // next free moment: the casino, if the keeper has one (0x472740)
}

// Pay day: off to the nearest gold pile of its keeper's Treasury or heart
// (state 187), to one of the 8 spots round it; false when there is none it
// can reach.
bool goForPay(SystemContext& ctx, Creature& c) {
    World& w = ctx.world;
    const int cx = c.position.x / kTile, cy = c.position.y / kTile;
    std::vector<std::pair<int, std::int32_t>> piles;
    for (std::size_t t = 0; t < w.tiles.size(); ++t)
        if (w.tiles[t].owner == c.owner && w.tiles[t].gold > 0 && tileGoldCapacity(ctx, std::int32_t(t)) > 0)
            piles.push_back({std::abs(int(t % std::size_t(w.width)) - cx) + std::abs(int(t / std::size_t(w.width)) - cy), std::int32_t(t)});
    std::sort(piles.begin(), piles.end());
    for (std::size_t i = 0; i < piles.size() && i < 6; ++i) {
        const std::int32_t t = piles[i].second;
        if (!walkTo(ctx, c, JobKind::CollectPay, t)) continue;
        static constexpr int kSpot[8][2] = {{1, 1}, {3, 1}, {5, 1}, {1, 3}, {5, 3}, {1, 5}, {3, 5}, {5, 5}};  // sixths of the tile
        const int* s = kSpot[w.rng.below(8)];
        c.job.faces = World::tileCenter(t % w.width, t / w.width);
        c.job.spot = {(t % w.width) * kTile + s[0] * kTile / 6, (t / w.width) * kTile + s[1] * kTile / 6, c.job.faces.z};
        c.job.atSpot = true;
        if (c.motion.activity != Activity::Walking) {  // on the tile already: the last steps to its spot
            c.motion.path.clear();
            c.motion.next = 0;
            c.motion.activity = Activity::Walking;
        }
        return true;
    }
    return false;
}

// A bed on the tile (an object with the bed flag 0x20: lair beds, 0x4E0370), not `self`'s.
bool bedOn(const SystemContext& ctx, std::int32_t t, EntityId self) {
    const World& w = ctx.world;
    return std::any_of(w.objects.begin(), w.objects.end(), [&](const Object& o) {
        return o.belongsTo != 0 && o.belongsTo != self && (o.position.y / kTile) * w.width + o.position.x / kTile == t &&
               (objectFlags(ctx, o.definition) & 0x20);
    });
}

// A place in the keeper's lairs: one bed a tile, whoever's (0x4E0370), and none
// another creature is on its way to.
// The nearest such place to the creature (0x4E0470: the nearest lair; 0x4E0140: its own tile first).
// ponytail: straight-line distance, not the walk; the original also prefers a lair without a hated bed.
std::int32_t freeLairTileBy(const SystemContext& ctx, const Creature& self, std::uint16_t lair, PlacesTaken* counted) {
    const World& w = ctx.world;
    const int sx = self.position.x / kTile, sy = self.position.y / kTile;
    std::int32_t best = -1;
    long bestD = LONG_MAX;
    // The places others hold or are on their way to, as they are now: one pass, not one a tile.
    thread_local std::vector<std::int32_t> taken;
    taken.clear();
    if (counted != nullptr && !counted->current(w)) counted->build(w);  // creatures came or went
    const PlacesTaken::Share mine = counted != nullptr ? counted->mine(w, self) : PlacesTaken::Share{};
    if (counted == nullptr)
    for (const Creature& c : w.creatures) {
        if (c.id == self.id) continue;
        if (c.life.lairTile >= 0) taken.push_back(c.life.lairTile);
        if (c.job.kind == JobKind::ClaimLair && c.job.tile >= 0) taken.push_back(c.job.tile);
    }
    std::sort(taken.begin(), taken.end());
    for (const Room& r : w.rooms) {
        if (r.owner != self.owner || !ctx.balance.isRoom(r.definition, lair)) continue;
        for (const std::int32_t t : r.tiles) {
            const long dx = t % w.width - sx, dy = t / w.width - sy, d = dx * dx + dy * dy;
            if (d >= bestD || bedOn(ctx, t, self.id)) continue;
            const bool held = counted != nullptr ? counted->lair[std::size_t(t)] - (mine.lair == t) + counted->claim[std::size_t(t)] - (mine.claim == t) > 0
                                                 : std::binary_search(taken.begin(), taken.end(), t);
            if (!held) { best = t; bestD = d; }
        }
    }
    return best;
}

std::int32_t freeLairTile(const SystemContext& ctx, const Creature& self, std::uint16_t lair) {
    if (placesNow == nullptr) return freeLairTileBy(ctx, self, lair, nullptr);
    static const bool kCheck = std::getenv("DK2_CHECK_PLACES") != nullptr;
    const std::int32_t a = freeLairTileBy(ctx, self, lair, placesNow);
    if (kCheck)
        if (const std::int32_t b = freeLairTileBy(ctx, self, lair, nullptr); a != b) {
            std::fprintf(stderr, "freeLairTile(creature %u) at tick %llu: %d by the counts, %d by looking at all\n", unsigned(self.id),
                         static_cast<unsigned long long>(ctx.world.tick), int(a), int(b));
            std::abort();
        }
    return a;
}

// Beds that have no creature to sleep in them any more (0x487C70 deaths, 0x48D050
// owner changes, 0x488930 / 0x49BEE0 a bed off its lair, 0x4E00D0 a lair taken):
// a bed lasts while its creature lives - here or in its keeper's hand - is still
// the bed's keeper's, keeps that place, and the place is a lair of that keeper
// (of the room kind its creature lives in: lairRoomOf, for mods).
void runBeds(SystemContext& ctx) {
    World& w = ctx.world;
    const auto lairOf = [&](std::int32_t t, PlayerId owner, std::uint16_t kind) {
        const std::int32_t ri = w.tiles[std::size_t(t)].roomIndex;
        return ri >= 0 && ctx.balance.kindOf(w.rooms[std::size_t(ri)].definition) == kind && w.rooms[std::size_t(ri)].owner == owner;
    };
    const auto sleeper = [&](EntityId id) -> Creature* {
        for (Creature& c : w.creatures) if (c.id == id) return &c;
        for (Player& p : w.players) for (Creature& c : p.hand) if (c.id == id) return &c;
        return nullptr;
    };
    std::vector<Fixed3> gone;
    w.objects.erase(std::remove_if(w.objects.begin(), w.objects.end(), [&](const Object& o) {
                        if (o.belongsTo == 0 || !(objectFlags(ctx, o.definition) & 0x20)) return false;
                        const std::int32_t t = (o.position.y / kTile) * w.width + o.position.x / kTile;
                        const Creature* c = sleeper(o.belongsTo);
                        if (c != nullptr && c->owner == o.owner && c->life.lairTile == t && lairOf(t, o.owner, lairRoomOf(ctx, *c))) return false;
                        gone.push_back(o.position);
                        return true;
                    }),
                    w.objects.end());
    const data::Definition* lair = ctx.defs.rooms().find(ctx.balance.lairRoom);
    for (const Fixed3& at : gone) w.addEffect(recordEffect(lair, 898 + 2), at, 0);
    // And a creature whose place is no lair of its keeper's any more looks for another.
    for (Creature& c : w.creatures)
        if (c.life.lairTile >= 0 && !lairOf(c.life.lairTile, c.owner, lairRoomOf(ctx, c))) c.life.lairTile = -1;
}

// Nearest reachable chicken of the creature's keeper (straight-line order).
bool findFood(SystemContext& ctx, Creature& c) {
    World& w = ctx.world;
    const int cx = c.position.x / kTile, cy = c.position.y / kTile;
    std::vector<std::pair<int, Object*>> food;
    for (Object& o : w.objects)  // native: one creature per chicken
        if (o.definition == ctx.balance.chickenObject && o.owner == c.owner && !o.reserved)
            food.push_back({std::abs(o.position.x / kTile - cx) + std::abs(o.position.y / kTile - cy), &o});
    std::sort(food.begin(), food.end(), [](const auto& a, const auto& b) {
        return a.first != b.first ? a.first < b.first : a.second->id < b.second->id;
    });
    std::unordered_set<int> unreachable;
    for (const auto& entry : food) {
        Object& hen = *entry.second;
        const int tile = (hen.position.y / kTile) * w.width + hen.position.x / kTile;
        if (unreachable.count(tile)) continue;
        if (!walkTo(ctx, c, JobKind::Eat, tile)) { unreachable.insert(tile); continue; }
        c.job.target = hen.id;
        // The chosen chicken stands still, scared, for 32 turns (0x463500).
        hen.reserved = true;
        hen.state = Object::State::Peck;
        hen.timer = static_cast<std::int32_t>(turnsToTicks(32, ctx.balance.workPeriodTicks));
        return true;
    }
    return false;
}

bool walkOut(SystemContext& ctx, Creature& c, std::uint16_t portal) {
    for (const Room& r : ctx.world.rooms)
        if (r.owner == c.owner && ctx.balance.isRoom(r.definition, portal) && walkTo(ctx, c, JobKind::Leave, r.tiles.front())) {
            raiseCreatureEvent(ctx.world, c, std::uint8_t(data::TriggerCondition::CreatureLeaves));  // condition 14
            return true;
        }
    return false;
}

// Anger once per original turn (workPeriodTicks) and lair recovery once per second.
}  // namespace

// A room its keeper may build or has: only the lack of such a room angers (0x478D00).
bool roomUsable(const SystemContext& ctx, PlayerId owner, std::uint16_t room) {
    if (room == 0) return false;
    if (ctx.world.usable(data::AvailabilityKind::Room, owner, room, ctx.balance.everythingAvailable)) return true;
    return roomTiles(ctx.world, owner, room) > 0;
}

namespace {

void updateMood(SystemContext& ctx, Creature& c) {
    const World& w = ctx.world;
    const CreatureStats& s = ctx.statsOf(c);
    CreatureLife& l = c.life;
    if (beginsTurn(w.tick, ctx.balance.workPeriodTicks)) {
        if (l.lairTile >= 0) l.clearAnger(Anger::NoLair);
        else if (s.lairObject != 0 && roomUsable(ctx, c.owner, lairRoomOf(ctx, c))) l.addAnger(Anger::NoLair, s.angerNoLair / 4);
        if (l.owedPay > 0) l.addAnger(Anger::NoPay, s.angerNoPay / 4);
        else l.clearAnger(Anger::NoPay);
        if (s.hungerFill > 0 && l.mealsNeeded >= s.hungerFill && roomUsable(ctx, c.owner, ctx.balance.hatcheryRoom))
            l.addAnger(Anger::NoFood, s.angerNoFood / 4);
    }
    if ((c.job.kind == JobKind::Sleep || c.job.kind == JobKind::Sulk) && c.motion.activity != Activity::Walking && beginsSecond(w.tick))  // in its lair (0x4DFF00)
        l.addAnger(Anger::Other, ctx.balance.lairAngerPerSecond);
    // Its hoard (NATIVE, for mods: hoard_gold, hoard_anger): its keeper's gold against what it wants - short of it,
    // angrier (Anger::General, all of hoardAnger a second with none), past it calmer (off every anger, all of it at
    // twice the hoard).
    if (s.hoardGold > 0 && s.hoardAnger > 0 && beginsSecond(w.tick)) {
        const Player* keeper = w.player(c.owner);
        const std::int64_t gold = keeper != nullptr ? keeper->gold : 0;
        const std::int64_t rate = std::clamp<std::int64_t>(std::int64_t(s.hoardAnger) * (s.hoardGold - gold) / s.hoardGold, -s.hoardAnger, s.hoardAnger);
        if (rate > 0) l.addAnger(Anger::General, std::int32_t(rate));
        for (int k = 0; rate < 0 && k < int(Anger::Count); ++k) l.addAnger(Anger(k), std::int32_t(rate));
    }
    // Turned angry: its trees' CREATURE_ANGRY (condition 11).
    const std::uint8_t mood = std::uint8_t(l.mood(s.unhappyPercent));
    if (mood == 2 && l.moodSeen != 2) raiseCreatureEvent(ctx.world, c, std::uint8_t(data::TriggerCondition::CreatureAngry));
    l.moodSeen = mood;
}

// One job from the unhappy (mood 1) or angry (mood 2) table (0x4782c0 /
// 0x4784c0): the entry the roll lands on if it can be done, else the first
// that can; an angry creature with nothing tries its unhappy jobs.
bool moodJob(SystemContext& ctx, Creature& c, int mood, std::uint16_t portal) {
    const CreatureStats& s = ctx.statsOf(c);
    const auto start = [&](std::int32_t type) {
        switch (type) {
        case 10: return walkOut(ctx, c, portal);                                   // leave
        case 16:  // rebel: out, or over to the heroes
            ctx.world.addNotice(c.owner, PlayerMessage::kRebelling);  // 0x475156
            return walkOut(ctx, c, portal) || startAngryJob(ctx, c, type);
        case 11: case 12: return startAngryJob(ctx, c, type);                      // attack rooms, walls
        case 15:                                             // sulk in its lair
            return c.life.lairTile >= 0 && s.timeSleep > 0 && walkTo(ctx, c, JobKind::Sulk, c.life.lairTile);
        default: return startJobOfType(ctx, c, type);
        }
    };
    const auto pick = [&](const CreatureStats::Job* jobs, int n) {
        const std::int32_t roll = std::int32_t(ctx.world.rng.below(100));
        std::int32_t lo = 0;
        for (int j = 0; j < n; ++j) {
            if (jobs[j].type == 0 || jobs[j].chance <= 0) continue;
            const bool hit = roll >= lo && roll <= lo + jobs[j].chance;
            lo += jobs[j].chance;
            if (hit && start(jobs[j].type)) return true;
        }
        for (int j = 0; j < n; ++j)
            if (jobs[j].type != 0 && jobs[j].chance > 0 && start(jobs[j].type)) return true;
        return false;
    };
    if (mood == 2 && pick(s.angryJobs, 3)) return true;
    return pick(s.unhappyJobs, 2);
}

// Both idle and working creatures use the same mood table and five-second
// cooldown. Only a creature already at work has an assignment to preserve.
bool tryMoodJob(SystemContext& ctx, Creature& c, const CreatureStats& stats) {
    const int mood = c.life.mood(stats.unhappyPercent);
    const auto now = ctx.world.tick;
    if (!mood || (c.life.lastMoodPick != 0 && now < c.life.lastMoodPick + 5 * kTicksPerSecond)) return false;
    const auto start = [&] {  // one with no bed goes to make its home first (0x4782C0 / 0x4784C0 -> 0x46F390)
        if (c.life.lairTile < 0 && stats.lairObject != 0) {
            const std::int32_t t = freeLairTile(ctx, c, lairRoomOf(ctx, c));
            if (t >= 0 && walkTo(ctx, c, JobKind::ClaimLair, t)) return true;
        }
        return moodJob(ctx, c, mood, ctx.balance.portalRoom);
    };
    const bool started = c.job.kind == JobKind::None ? start() : tryJobInterrupt(c, start);
    if (!started) return false;
    c.life.lastMoodPick = now;
    return true;
}

// Only when the creature has no assignment: mood, a missing bed, the
// post-payday visit to the casino, then a job from its weighted work table.
void chooseIdleJob(SystemContext& ctx, Creature& c, const CreatureStats& stats) {
    auto& w = ctx.world;
    if (w.tick < c.job.nextWork || tryMoodJob(ctx, c, stats)) return;
    if (c.life.lairTile < 0) {  // tell its keeper why it has no bed (0x4E0470: 0x29 / 0x2A / 0x2B)
        const auto lair = lairRoomOf(ctx, c);
        const auto t = freeLairTile(ctx, c, lair);
        if (t >= 0 && walkTo(ctx, c, JobKind::ClaimLair, t)) return;
        const bool any = std::any_of(w.rooms.begin(), w.rooms.end(), [&](const Room& r) { return r.owner == c.owner && ctx.balance.isRoom(r.definition, lair); });
        if (stats.lairObject != 0) w.addNotice(c.owner, t >= 0 ? PlayerMessage::kRoomUnreachable : any ? PlayerMessage::kRoomFull : PlayerMessage::kNeedRoom, lair);
    }
    if (c.life.justPaid) {
        c.life.justPaid = false;
        if (startGambling(ctx, c)) return;
    }
    if (c.life.handJob != 0) {  // the hand's job first (0x4778E0), forgotten on its first failure
        if (startJobOfType(ctx, c, c.life.handJob)) return;
        c.life.handJob = 0;
    }
    if (c.life.guardDuty) {  // then guard duty (0x477A5A): its own room while it is one, else another; kept on failure
        constexpr std::int32_t kGuardJob = 6;
        const std::int32_t home = c.guardHome;
        const std::int32_t ri = home >= 0 && std::size_t(home) < w.tiles.size() ? w.tiles[std::size_t(home)].roomIndex : -1;
        const bool own = ri >= 0 && w.rooms[std::size_t(ri)].owner == c.owner && ctx.balance.kindOf(w.rooms[std::size_t(ri)].definition) == ctx.balance.guardRoom;
        if ((own && startJobAt(ctx, c, kGuardJob, home)) || startJobOfType(ctx, c, kGuardJob)) return;
    }
    if (startWork(ctx, c)) return; // or angrier at no liked job (0x4780E0)
    c.job.nextWork = w.tick + 2 * kTicksPerSecond; // wander, look again in 2 s
}

// Work done on arrival at a needs job; false when the job is finished.
bool serve(SystemContext& ctx, Creature& c) {
    World& w = ctx.world;
    const CreatureStats& s = ctx.statsOf(c);
    switch (c.job.kind) {
    case JobKind::ClaimLair:  // the creature's bed (its record's lair object) goes on the tile
        if (bedOn(ctx, c.job.tile, c.id)) {  // taken on the way (0x46F6B0): another place, from here (0x4E0140)
            const std::int32_t other = freeLairTile(ctx, c, lairRoomOf(ctx, c));
            if (other >= 0) walkTo(ctx, c, JobKind::ClaimLair, other);
            return other >= 0;
        }
        // Its old bed goes (a creature moved to another lair, 0x46F4F0).
        w.objects.erase(std::remove_if(w.objects.begin(), w.objects.end(), [&](const Object& o) { return o.belongsTo == c.id && (objectFlags(ctx, o.definition) & 0x20); }),
                        w.objects.end());
        c.life.lairTile = c.job.tile;
        if (s.lairObject != 0 && ctx.defs.objects().find(s.lairObject) != nullptr) {
            Object bed;
            bed.id = w.newId();
            bed.definition = s.lairObject;
            bed.owner = c.owner;
            bed.position = World::tileCenter(c.job.tile % w.width, c.job.tile / w.width);
            bed.heading = float(w.rng.below(2048)) * 3.14159265f / 1024.0f;  // turned at random (0x48AD50)
            bed.belongsTo = c.id;
            w.addEffect(recordEffect(ctx.defs.rooms().find(ctx.balance.lairRoom), 898 + 2), bed.position, c.owner);  // Lair Bed
            w.objects.push_back(bed);
        }
        return false;
    case JobKind::AttackRoom: case JobKind::AttackWall: return serveAngry(ctx, c);
    case JobKind::Sulk: {  // in its lair until the lair has calmed it (state 0x55: its anger of slaps and the like at 0)
        if (c.life.anger[std::size_t(Anger::Other)] <= 0 || ctx.balance.lairAngerPerSecond >= 0) return false;
        // hopping round its bed every 5 + rand(4) s
        if (c.life.actionTicksLeft == 0) {
            c.life.actionTicksLeft = (5 + w.rng.below(4)) * kTicksPerSecond;
        } else if (--c.life.actionTicksLeft == 0 && c.life.lairTile >= 0) {
            const int bx = c.life.lairTile % w.width, by = c.life.lairTile / w.width;
            const int x = bx - 1 + int(w.rng.below(3)), y = by - 1 + int(w.rng.below(3));
            const std::int32_t ri = w.tiles[std::size_t(c.life.lairTile)].roomIndex;
            if (w.inside(x, y) && w.tile(x, y).roomIndex == ri && !ctx.rules[w.tile(x, y).terrain].solid) walkTo(ctx, c, JobKind::Sulk, y * w.width + x);
        }
        return c.job.kind == JobKind::Sulk;
    }
    case JobKind::Explore: {  // arrived: up to 10 hops within 2 tiles (state 0xE1), when sent by its own choice
        if (c.job.object == 0) return false;
        const int cx = c.position.x / kTile, cy = c.position.y / kTile;
        const std::uint16_t left = std::uint16_t(c.job.object - 1);
        const int x = cx - 2 + int(w.rng.below(5)), y = cy - 2 + int(w.rng.below(5));
        if (!w.inside(x, y) || ctx.rules[w.tile(x, y).terrain].solid || (x == cx && y == cy) || !walkTo(ctx, c, JobKind::Explore, y * w.width + x)) {
            c.job.kind = JobKind::Explore;  // a hop that will not do: the next
            c.job.tile = cy * w.width + cx;
        }
        c.job.object = left;
        return true;
    }
    case JobKind::Sleep: {  // state 0x53: the sleep it owes itself runs down; it wakes rested and whole
        c.life.lastSlept = w.tick;
        if (c.life.sleepNeeded > 0) --c.life.sleepNeeded;
        // Healing per second, spread over ticks.
        c.life.health = std::min<std::int32_t>(s.hp, c.life.health + ctx.balance.lairHealPerSecond / kTicksPerSecond);
        return c.life.sleepNeeded > 0 || (c.life.health < s.hp && ctx.balance.lairHealPerSecond >= kTicksPerSecond);
    }
    case JobKind::CollectPay:  // at the pile: the wage (state 189)
        collectPay(ctx, c, c.job.tile);
        return false;
    case JobKind::Need: return serveNeed(ctx, c);  // a mod's need: its stay at the room
    case JobKind::Eat: {
        if (c.life.actionTicksLeft == 0) {  // arrived: the chicken is eaten if still there
            const auto it = std::find_if(w.objects.begin(), w.objects.end(),
                                         [&](const Object& o) { return o.id == c.job.target; });
            if (it == w.objects.end()) return false;  // someone else ate it; look again
            const std::int64_t ex = it->position.x - c.position.x, ey = it->position.y - c.position.y;
            if (ex * ex + ey * ey > std::int64_t(kTile) * kTile) {  // caught within a tile (0x463760)
                // NATIVE POLICY: it wandered off while the eater walked (it stands 32 turns): after it, where it is now.
                const EntityId target = c.job.target;
                const std::int32_t there = (it->position.y / kTile) * w.width + it->position.x / kTile;
                it->state = Object::State::Peck;
                it->timer = static_cast<std::int32_t>(turnsToTicks(32, ctx.balance.workPeriodTicks));
                if (!walkTo(ctx, c, JobKind::Eat, there)) { it->reserved = false; return false; }
                c.job.target = target;
                return true;
            }
            w.addEffect(recordEffect(ctx.defs.objects().find(it->definition), 854), it->position, c.owner);  // the chicken's death
            w.objects.erase(it);
            c.life.actionTicksLeft = static_cast<std::uint32_t>(ctx.balance.policy.mealSeconds) * kTicksPerSecond;
            return true;
        }
        if (--c.life.actionTicksLeft > 0) return true;
        c.life.health = std::min<std::int32_t>(s.hp, c.life.health + s.hpFromChicken);
        // A chicken eaten (0x463864): its anger at no food is gone, one less owed, hunger counts from now;
        // more owed - the next chicken at once (state 0x5C).
        c.life.clearAnger(Anger::NoFood);
        if (c.life.mealsNeeded > 0) --c.life.mealsNeeded;
        c.life.lastMealTick = w.tick;
        if (c.life.mealsNeeded > 0 && findFood(ctx, c)) return true;
        return celebrateMeal(ctx, c);
    }
    default:
        return false;
    }
}

}  // namespace

bool celebrateMeal(const SystemContext& ctx, Creature& c) {
    // 0x481610 checks for Happy before starting D3; 0x49F15E calls it on feeding.
    const data::Definition* def = ctx.defs.creatures().find(c.definition);
    constexpr std::size_t happyArtName = 0x20 + 8 * 84;
    if (def == nullptr || def->raw.size() <= happyArtName || def->raw[happyArtName] == 0 ||
        c.inCombat() || c.motion.activity == Activity::Walking) return false;
    c.job = Job{JobKind::Celebrate, -1, -1, 0};
    return true;
}

// Call To Arms (decode: .cache/agent-gameplay report 4). While the keeper's banner is up its
// creatures - not its workers; the loop below passes over fighters, the helpless, the carried and
// captives - leave what they do for it: the banner sends each one with a way to it every second
// (0x4BDDA0 from the banner's state 14), and one choosing a job goes to it first (0x4778E0).
// They walk to its tile's centre (state 0xBE, 0x455DA0; with no way the keeper hears notice 0x54)
// and then mill about it (0xC0, 0x455F30): from a random one of the four, the first open tile
// beside them within 2 tiles of the banner, to one of its nine points (1/6, 1/2, 5/6 each way),
// and again; with none they go back to the banner itself. Down, they choose again (0x4BDFC0).
// Fights within CALL_TO_ARMS_FIGHT_DISTANCE_TILES of it only (Combat.cpp, 0x45A6D0).
// NATIVE POLICY: one that has no way tries again at a turn's start; Horny answers like the rest
// (the original passes it over while its +0x2F5, unidentified, is set).
static bool answerCallToArms(SystemContext& ctx, Creature& c, bool turnStart) {
    World& w = ctx.world;
    const Player* p = w.player(c.owner);
    const std::int32_t banner = p ? p->callToArmsTile : -1;
    if (banner < 0) {
        if (c.job.kind == JobKind::CallToArms) stop(c);
        return false;
    }
    const int bx = banner % w.width, by = banner / w.width;
    if (c.job.kind == JobKind::CallToArms) {
        if (c.motion.activity == Activity::Walking) return true;
        static constexpr int kSide[4][2] = {{0, -1}, {1, 0}, {0, 1}, {-1, 0}};  // 0x6BC350: N E S W
        static constexpr std::int32_t kPoint[3] = {682, 2047, 3412};            // 0x698EC8, a 3 x 3 in the tile
        const int cx = c.position.x / kTile, cy = c.position.y / kTile;
        const std::uint32_t from = w.rng.below(4);
        for (std::uint32_t k = 0; k < 4; ++k) {
            const int x = cx + kSide[(from + k) & 3][0], y = cy + kSide[(from + k) & 3][1];
            if (!w.inside(x, y) || std::max(std::abs(x - bx), std::abs(y - by)) >= 3) continue;
            const Tile& t = w.tile(x, y);
            if (ctx.rules[t.terrain].solid || t.heartCore || doorBlocks(w, x, y, c.owner)) continue;
            const std::uint32_t point = w.rng.below(9);
            if (!walkTo(ctx, c, JobKind::CallToArms, y * w.width + x)) continue;
            c.job.atSpot = true;
            c.job.spot = Fixed3{x * kTile + kPoint[point % 3], y * kTile + kPoint[point / 3], 0};
            return true;
        }
        if (cy * w.width + cx == banner) return true;  // hemmed in on its tile: it stands
    } else if (!turnStart) {
        return false;
    }
    if (walkTo(ctx, c, JobKind::CallToArms, banner)) return true;
    w.addNotice(c.owner, 0x54);  // cannot reach the Call To Arms (0x455DFB)
    return false;
}

// Jackpots not taken in time (0x488930 -> 0x4D6A40): every creature of that keeper's Other anger
// grows by the missed-limit percentage. And the casinos' parties (0x4D6270): Fireworks (320) on a
// random tile every 12 s for 90 s, over once the room is empty.
// What the needs pass asks of the original's four needs (systems/Needs.cpp, decode notes
// .cache/agent-needs/report.md). `percent` scales the creature's own measure (a mod's [needs.*] percent).
// Their clocks are stamps, so they run through work, fights and prison; only the Casino holds them.

// Hunger (0x477C20): each of its record's hunger times since it last ate adds a meal's worth of
// chickens to what it owes itself (one meal a look, never capped in the original; a byte here);
// hungry at a meal or more.
bool hungry(SystemContext& ctx, Creature& c, std::int32_t percent) {
    const CreatureStats& s = ctx.statsOf(c);
    CreatureLife& l = c.life;
    if (s.hungerFill <= 0 || s.hungerSeconds >= 32767) return false;
    if (l.lastMealTick == 0) l.lastMealTick = ctx.world.tick;
    const std::uint64_t period = std::uint64_t(s.hungerSeconds) * std::uint64_t(std::max(percent, 0)) / 100 * kTicksPerSecond;
    if (ctx.world.tick >= l.lastMealTick + period && c.job.kind != JobKind::Gamble) {
        l.lastMealTick = ctx.world.tick;
        l.mealsNeeded = static_cast<std::uint8_t>(std::min(l.mealsNeeded + s.hungerFill, 255));
    }
    return l.mealsNeeded >= s.hungerFill;
}

// None: tried again in the rule's turns (0x4633D0), its keeper told there is no Hatchery or no way to one.
bool goEat(SystemContext& ctx, Creature& c) {
    if (findFood(ctx, c)) return true;
    const std::uint16_t hatchery = ctx.balance.hatcheryRoom;
    const bool any = roomTiles(ctx.world, c.owner, hatchery) > 0;
    ctx.world.addNotice(c.owner, any ? PlayerMessage::kRoomUnreachable : PlayerMessage::kNeedRoom, hatchery);
    return false;
}

// Sleep: awake its record's time since it last slept, it owes itself its record's sleep.
bool tired(SystemContext& ctx, Creature& c, std::int32_t percent) {
    const CreatureStats& s = ctx.statsOf(c);
    CreatureLife& l = c.life;
    if (s.timeSleep <= 0 || s.timeAwake >= 32767) return false;  // never sleeps
    if (l.lastSlept == 0) l.lastSlept = ctx.world.tick;
    const std::uint64_t awake = std::uint64_t(std::max(s.timeAwake, 0)) * std::uint64_t(std::max(percent, 0)) / 100 * kTicksPerSecond;
    if (ctx.world.tick >= l.lastSlept + awake && c.job.kind != JobKind::Gamble) {
        l.sleepNeeded = std::uint32_t(s.timeSleep) * kTicksPerSecond;
        l.lastSlept = ctx.world.tick;
    }
    if (l.sleepNeeded > 0 && beginsSecond(ctx.world.tick))  // kept from its sleep (CANNOT_SLEEP_MODIFY_CREATURE_HEALTH_PER_SECOND, 0 as shipped)
        c.life.health = std::clamp(c.life.health + ctx.balance.variables.misc(data::Misc::CANNOT_SLEEP_MODIFY_CREATURE_HEALTH_PER_SECOND, 0), 1, std::max(s.hp, 1));
    return l.sleepNeeded > 0;
}

// Low health (0x488840) only hurries a creature that is tired already: below
// CREATURE_SLEEPS_WHEN_BELOW_PERCENT_HEALTH it does not wait its turns between tries. Alone it sends
// nobody to bed (the bed heals because a sleeper does not wake until it is whole).
bool hurt(SystemContext& ctx, Creature& c, std::int32_t percent) {
    const CreatureStats& s = ctx.statsOf(c);
    return c.life.sleepNeeded > 0 &&
           std::int64_t(c.life.health) * 100 * 100 < std::int64_t(s.hp) * ctx.balance.sleepBelowHealthPercent * std::max(percent, 0);
}

// To its bed (0x46F440); one with none goes to make its home first (0x46F390) and sleeps when it has it.
bool goSleep(SystemContext& ctx, Creature& c) {
    if (c.life.lairTile >= 0) return walkTo(ctx, c, JobKind::Sleep, c.life.lairTile);
    const std::int32_t place = freeLairTile(ctx, c, lairRoomOf(ctx, c));
    return place >= 0 && walkTo(ctx, c, JobKind::ClaimLair, place);
}

// Pay (0x472320): wages owed and fewer than its empty takes used up; it leaves its work (or rest) for
// the pile (state 187). No pile it can reach costs no attempt - only a take that finds no gold does.
bool owedPay(SystemContext& ctx, Creature& c) {
    const CreatureLife& l = c.life;
    return l.owedPay > 0 && c.job.kind != JobKind::CollectPay && c.job.kind != JobKind::Leave && l.payAttempts < ctx.balance.policy.payAttempts;
}

// None it can reach: its keeper hears there is no gold (0x37) or no way to it (0x2B); no attempt is spent.
bool goCollectPay(SystemContext& ctx, Creature& c) {
    if (goForPay(ctx, c)) return true;
    World& w = ctx.world;
    const bool anyGold = std::any_of(w.tiles.begin(), w.tiles.end(), [&](const Tile& t) { return t.owner == c.owner && t.gold > 0; });
    w.addNotice(c.owner, anyGold ? PlayerMessage::kRoomUnreachable : PlayerMessage::kCannotPayWages, anyGold ? ctx.balance.treasuryRoom : 0);
    return false;
}

void runJackpots(SystemContext& ctx) {
    World& w = ctx.world;
    for (Creature& c : w.creatures) {
        if (c.life.jackpotOwed <= 0 || w.tick < c.life.jackpotUntil) continue;
        c.life.jackpotOwed = 0;
        for (Creature& o : w.creatures)
            if (o.owner == c.owner)
                o.life.addAnger(Anger::Other, o.life.anger[std::size_t(Anger::Other)] * ctx.balance.jackpotMissedAngerPercent / 100);
        w.addNotice(c.owner, PlayerMessage::kJackpotMissed);
    }
    for (std::size_t i = 0; i < w.rooms.size(); ++i) {
        Room& r = w.rooms[i];
        if (r.discoUntil == 0 || r.tiles.empty()) continue;
        const bool someone = std::any_of(w.creatures.begin(), w.creatures.end(), [&](const Creature& c) {
            return w.tiles[std::size_t((c.position.y / kTile) * w.width + c.position.x / kTile)].roomIndex == std::int32_t(i);
        });
        if (w.tick >= r.discoUntil || !someone) {  // over: the needle off the record (0x33E)
            r.discoUntil = 0;
            w.addSound(data::DefinitionKind::Rooms, r.definition, 830, World::tileCenter(r.tiles[r.tiles.size() / 2] % w.width, r.tiles[r.tiles.size() / 2] / w.width));
            continue;
        }
        if (w.tick < r.nextFirework) continue;
        r.nextFirework = w.tick + 12 * kTicksPerSecond;
        const std::int32_t t = r.tiles[w.rng.below(std::uint32_t(r.tiles.size()))];
        w.addEffect(320, {(t % w.width) * kTile, (t / w.width) * kTile, kTile}, r.owner);  // at the tile's corner, a tile up (z 0x1000, 0x4D65AC)
        w.addSound(data::DefinitionKind::Effects, 320, 836, {(t % w.width) * kTile, (t / w.width) * kTile, 0});  // its bang (0x344)
    }
}

void runCreatures(SystemContext& ctx, NeedTrace* trace) {
    payDay(ctx);
    World& w = ctx.world;
    if (beginsSecond(w.tick)) { runBeds(ctx); runJackpots(ctx); }
    if (beginsSecond(w.tick))  // held over 20 s: in-hand anger once a second (0x488d60)
        for (Player& p : w.players)
            for (Creature& c : p.hand)
                if (w.tick - c.life.inHandSince >= 20 * kTicksPerSecond) c.life.addAnger(Anger::Other, ctx.statsOf(c).angerInHand / 4);
    // 0x4790A0, called by the neutral branch at 0x476FC0: after turn four,
    // the neutral itself looks for another keeper's creature inside its
    // strict square of sight (runtime +0x77B), with a line to it. 0x48D050
    // changes owner and resets its state immediately; it doesn't walk there.
    if (beginsTurn(w.tick, ctx.balance.workPeriodTicks) && ticksToTurns(w.tick, ctx.balance.workPeriodTicks) > 4)
        for (Creature& n : w.creatures) {
            if (n.owner != kNeutralPlayer || n.life.health < 1 || n.carriedBy != 0 ||
                n.captive.place != Creature::Captivity::Place::None) continue;
            const int nx = n.position.x / kTile, ny = n.position.y / kTile;
            const int sight = ctx.statsOf(n).sightTiles;
            for (const Creature& o : w.creatures) {
                if (o.owner < kFirstKeeper || o.life.health < 1 || o.carriedBy != 0) continue;
                const int ox = o.position.x / kTile, oy = o.position.y / kTile;
                if (std::max(std::abs(ox - nx), std::abs(oy - ny)) >= sight || !clearLine(ctx, ox, oy, nx, ny)) continue;
                n.owner = o.owner;
                stop(n);
                raiseCreatureEvent(w, n, std::uint8_t(data::TriggerCondition::CreatureClaimed));
                break;
            }
        }
    const bool turnStart = beginsTurn(w.tick, ctx.balance.workPeriodTicks);
    std::vector<EntityId> left;
    // The places held, counted for this turn's askers (PlacesTaken.h) and again after each creature's own turn.
    PlacesTaken places;
    places.build(w);
    struct Counted {
        Counted(PlacesTaken& p) { placesNow = &p; }
        ~Counted() { placesNow = nullptr; }
    };
    struct Recount {  // at the end of a creature's turn, however it ends
        PlacesTaken& places;
        const World& w;
        const Creature& c;
        ~Recount() { places.refresh(w, std::size_t(&c - w.creatures.data())); }
    };
    const Counted counted{places};
    for (Creature& c : w.creatures) {
        const Recount recount{places, w, c};
        if (c.owner < kFirstKeeper || c.hero || isWorker(ctx, c)) continue;
        if (c.inCombat() || c.life.health < 1 || c.helpless(w.tick)) continue;  // combat owns it
        if (c.carriedBy != 0 || c.captive.place != Creature::Captivity::Place::None) continue;  // Defeated.cpp owns it
        if (answerCallToArms(ctx, c, turnStart)) continue;
        if (c.job.kind == JobKind::Cheer || c.job.kind == JobKind::TollBell || c.job.kind == JobKind::CryptDance) continue;
        if (c.job.kind == JobKind::Celebrate || c.job.kind == JobKind::ReportDanger) {
            if (c.motion.activity == Activity::Walking) continue;
            if (c.job.nextWork == 0) {
                c.job.nextWork = w.tick + turnsToTicks(c.job.kind == JobKind::Celebrate ? 15 : 31, ctx.balance.workPeriodTicks);
                if (c.job.kind == JobKind::Celebrate && c.job.tile >= 0)
                    c.motion.heading = det::atan2(double(c.job.faces.y - c.position.y), double(c.job.faces.x - c.position.x));
            }
            if (w.tick < c.job.nextWork) continue;
            stop(c);
        }
        if (c.motion.activity != Activity::Walking) {  // in an enemy's chamber holding its own (0x4E8660 / 0x484950)
            const std::int32_t here = (c.position.y / kTile) * w.width + c.position.x / kTile;
            if (c.job.kind == JobKind::Rescue && here == c.job.tile) { if (!rescueAt(ctx, c)) c.job = Job{}; continue; }
            if (c.job.kind != JobKind::Rescue && goRescue(ctx, c)) continue;
        }
        // A jackpot owed: first of all, off to a treasury for it (0x4778E0, state 0x9B).
        if (CreatureLife& l = c.life; l.jackpotOwed > 0 && c.job.kind != JobKind::CollectPay && c.job.kind != JobKind::Leave &&
                                      w.tick >= l.nextPayTry) {
            if (goForPay(ctx, c)) continue;
            w.addNotice(c.owner, PlayerMessage::kJackpotUnpaid);  // nothing to take it from, or no way there
            l.nextPayTry = w.tick + static_cast<std::uint64_t>(std::max(ctx.balance.payRetrySeconds, 1)) * kTicksPerSecond;
        }
        const CreatureStats& s = ctx.statsOf(c);
        initHealth(ctx, c);
        updateMood(ctx, c);
        // Its needs, every turn (0x477C20; the table: Needs.h, systems/Needs.cpp): hunger, sleep, pay,
        // low health and what mods add - the first due that can start takes it from its work or rest.
        if (turnStart && runNeeds(ctx, c, trace)) continue;
        if (isRoomWork(c.job.kind)) {  // Work.cpp owns it
            c.life.idleNoWork = false;
            // Unhappy or angry at its work: its mood's job takes it from there too (0x476FC0).
            if (turnStart && c.motion.activity != Activity::Walking) tryMoodJob(ctx, c, s);
            continue;
        }
        if (c.motion.activity == Activity::Walking) continue;
        const int cx = c.position.x / kTile, cy = c.position.y / kTile;
        if (c.job.kind == JobKind::Leave) {
            if (cy * w.width + cx == c.job.tile) left.push_back(c.id);
            else stop(c);
            continue;
        }
        if (c.job.kind != JobKind::None) {
            if (cy * w.width + cx != c.job.tile) { stop(c); continue; }
            if (!serve(ctx, c)) stop(c);
            continue;
        }
        chooseIdleJob(ctx, c, s);
    }
    for (const EntityId id : left) {
        const auto it = std::find_if(w.creatures.begin(), w.creatures.end(), [&](const Creature& c) { return c.id == id; });
        creatureLeft(ctx, *it);
        raiseCreatureEvent(w, *it, std::uint8_t(data::TriggerCondition::CreatureSacked));  // leavingDungeon 0x459DB2
        raisePlayerEvent(w, it->owner, std::uint8_t(data::TriggerCondition::PlayerCreatureSacked));
        w.creatures.erase(it);
    }
}

// Set down in a room (0x4E8DA0): what its behaviour (Balance::roomBehaviour,
// from the original's table 0x6A1E98) says; a job its type hates
// (Creatures.kwd 0xe74) is refused. A room with no job for it (state 0 in the
// table: Treasury, Portal, bridges, Graveyard...): it looks about, idle 1 over
// and over for 50 turns (state 0xFA, 0x481CF0) - stunned only off the rooms
// (0x46F194); `drop = 1` (daze) stuns, for mods. NATIVE POLICY: a job the creature cannot
// do (canDo) is refused too; the Lair claims a sleeping place if it has
// none (state 0x4F not traced), the Hatchery sends a hungry one to eat (0x5C).
bool droppedInRoom(SystemContext& ctx, Creature& c, std::int32_t tile, bool& stun) {
    World& w = ctx.world;
    const Tile& t = w.tiles[std::size_t(tile)];
    stun = t.roomIndex < 0;
    if (stun) return false;
    c.life.droppedAt = w.tick;
    const std::uint16_t room = w.rooms[std::size_t(t.roomIndex)].definition;
    if (isDefinition(room, ctx.balance.ids.cryptRoom)) return startCryptJob(ctx, c, tile);
    const RoomBehaviour& b = ctx.balance.behaviourOf(room);
    using D = RoomBehaviour::Drop;
    // A creature whose lair is in a room of its own kind (lairRoomOf, for mods) takes its place there when set down in
    // one, and none in a Lair.
    D drop = b.drop;
    if (ctx.statsOf(c).lairRoom > 0) drop = ctx.balance.kindOf(room) == lairRoomOf(ctx, c) ? D::Lair : drop == D::Lair ? D::None : drop;
    switch (drop) {
    case D::Job:  // its refusal list (0x494480); a job taken is remembered (state +0x6E)
        if (ctx.statsOf(c).hates(b.dropJob) || !startJobAt(ctx, c, b.dropJob, tile)) return false;
        c.life.handJob = b.dropJob;
        return true;
    case D::Lair: {
        if (c.life.lairTile >= 0) return false;
        std::int32_t at = tile;
        // The place under it is another's: the nearest free one, asked for once. (Asked again for every
        // later creature holding the answer, it gave the same: a free place is nobody's, and "none" (-1)
        // was every bedless creature's - a full lair and a crowd made one drop a thousand askings, 5 ms.)
        for (const Creature& o : w.creatures)
            if (o.id != c.id && o.life.lairTile == at) {
                at = freeLairTile(ctx, c, room);
                break;
            }
        return at >= 0 && walkTo(ctx, c, JobKind::ClaimLair, at);
    }
    case D::Eat: return ctx.statsOf(c).hungerFill > 0 && findFood(ctx, c);
    case D::Daze: stun = true; return false;
    case D::None: {
        const std::uint64_t until = w.tick + turnsToTicks(50, ctx.balance.workPeriodTicks);
        c.job = Job{};
        c.motion.path.clear();
        c.motion.activity = Activity::Idle;
        c.motion.fidget = CreatureMotion::Settle;
        c.motion.idleUntil = c.job.nextWork = until;
        return false;
    }
    }
    return false;
}

bool isWorker(const SystemContext& ctx, const Creature& c) { return (ctx.statsOf(c).flags & 0x1u) != 0; }

}  // namespace dk2::game
