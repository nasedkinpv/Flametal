// Creature work: training, library research, workshop manufacture, prayer,
// gambling and guarding, experience and levels.
//
// From the original (DKII-DX.exe, read with REA/Ghidra):
// - AddExperience 0x457880: at expForNextLevel (scaled by level) the creature
//   levels up and its experience restarts at 0 (the rest is lost); LevelUp
//   0x48b120 stops at level 10 and raises health with the new maximum;
// - training 0x47b2d0: no gain at TRAINING_ROOM_MAX_EXPERIENCE_LEVEL or above,
//   training experience (scaled by level) every turn, capped at the threshold;
//   each second it costs MODIFY_PLAYER_GOLD_WHILE_TRAINING_PER_SECOND and stops
//   when the keeper cannot pay;
// - research 0x47b000 / 0x4c2dc0 / 0x4c3000: research points (scaled by level)
//   go to the keeper; the target is the first ResearchOrder entry the keeper
//   may research (availability Researchable); at its cost the entry becomes
//   Available, points restart at 0 and the next target is picked;
// - research done (0x4e0870): a book (object 4, kind and id at +0x14a/+0x14e)
//   goes on a free shelf of the keeper's library - a tile with all 8
//   neighbours in the room and under 2 books (0x4e1ac0) - and the book, not
//   the research, makes the entry Available (0x4e12a0); no shelf: message
//   0x19 and the points wait. A book off its owner's library tiles turns
//   neutral, and the last copy gone makes the entry Researchable again
//   (0x4e1590); a loose book on a keeper's library tile joins it (0x4e1890),
//   a spell it already has is a duplicate and goes;
// - workers gain IMP_EXPERIENCE_GAIN_PER_SECOND while working.
// Job choice as OpenKeeper models it (CreatureController.findWork): the
// creature's happy jobs whose room exists, weighted by their chance.
// NATIVE POLICY until ported: a work session lasts MINIMUM_JOB_DURATION_SECONDS
// before needs are looked at again; a free room tile is the workplace (no
// furniture slots, but training, library, workshop and casino workers stand
// at a piece of furniture: RoomBehaviour::stand); a library holds under 2 books a bookcase
// (0x4e11a0); loose books are carried home by imps (Workers.cpp, job 8);
// slap/torture research bonuses and job moods are not applied.
#include "dk2_game/systems/CombatSystems.h"
#include "dk2_game/systems/CreaturesSystems.h"
#include "dk2_game/systems/EconomySystems.h"
#include "dk2_game/systems/PlayerSystems.h"
#include "dk2_game/systems/RoomsSystems.h"

#include "dk2_game/RoomFurniture.h"

#include "dk2_game/systems/PlacesTaken.h"

#include <algorithm>
#include <cstdlib>
#include <cstdio>
#include <cmath>
#include <vector>

namespace dk2::game {
int deliveryRoomAnchor(const SystemContext& ctx, const Room& room) {
    const World& w = ctx.world;
    if (room.tiles.empty()) return -1;
    std::int64_t sumX = 0, sumY = 0;
    for (int t : room.tiles) { sumX += t % w.width; sumY += t / w.width; }
    const int cx = int(sumX / std::int64_t(room.tiles.size())), cy = int(sumY / std::int64_t(room.tiles.size()));
    const int index = w.tiles[room.tiles.front()].roomIndex;
    const auto valid = [&](int x, int y) {
        if (!w.inside(x, y) || w.tile(x, y).roomIndex != index) return false;
        if (!interiorRoomTile(w, y*w.width+x)) return true;
        // 0x454110: a graveyard interior is passable at a room object of type 0x4B.
        return ctx.balance.kindOf(room.definition) == ctx.balance.graveyardRoom && std::any_of(w.objects.begin(), w.objects.end(), [&](const Object& o) {
            return !o.carriedBy && o.definition == 0x4B && o.position.x/kTile == x && o.position.y/kTile == y;
        });
    };
    if (valid(cx, cy)) return cy*w.width+cx;
    // +0x2B uses its own clockwise spiral around the mean, even when the
    // mean falls outside the room. Start east; visit each ring exactly once.
    constexpr int dx[] = {0,-1,0,1}, dy[] = {1,0,-1,0};
    for (int r = 1; r < std::max(w.width, w.height); ++r) {
        int x = cx+r, y = cy-r;
        for (int dir = 0; dir < 4; ++dir)
            for (int step = 0; step < 2*r; ++step) {
                x += dx[dir]; y += dy[dir];
                if (valid(x, y)) return y*w.width+x;
            }
    }
    return -1;
}
namespace {

// Creatures.kwd happy-job ids (setJobId 0x478800 switches on them).
constexpr std::int32_t kJobResearch = 3, kJobTrain = 4, kJobManufacture = 5, kJobGuard = 6, kJobTorture = 7, kJobPray = 8,
                       kJobGamble = 9, kJobExplore = 24;
constexpr int kMaxLevel = 10;

data::AvailabilityKind researchKind(std::uint32_t type) {
    switch (type) {
    case 1: return data::AvailabilityKind::Room;
    case 2: return data::AvailabilityKind::Door;
    case 3: return data::AvailabilityKind::Trap;
    default: return data::AvailabilityKind::Spell;
    }
}

// A spell the keeper has but has not upgraded, with a bonus shot to upgrade to.
bool upgradable(const SystemContext& ctx, PlayerId owner, const data::ResearchEntry& e) {
    if (researchKind(e.type) != data::AvailabilityKind::Spell) return false;
    const auto rule = ctx.balance.spells.find(static_cast<std::uint8_t>(e.id));
    const Player* p = ctx.world.player(owner);
    if (rule == ctx.balance.spells.end() || rule->second.bonusShot == 0 || p == nullptr) return false;
    const auto state = p->spells.find(static_cast<std::uint8_t>(e.id));
    return data::availabilityOf(ctx.world.availability, data::AvailabilityKind::Spell, owner, e.id) == data::AvailabilityValue::Available &&
           (state == p->spells.end() || !state->second.upgraded);
}

// The first order entry the keeper may research, -1 none; with nothing left
// to research, the first spell it may upgrade (0x4c3000).
std::int32_t nextResearch(const SystemContext& ctx, PlayerId owner) {
    const auto& order = ctx.balance.variables.researchOrder();
    for (std::size_t i = 0; i < order.size(); ++i)
        if (data::availabilityOf(ctx.world.availability, researchKind(order[i].type), owner, order[i].id) ==
            data::AvailabilityValue::Researchable)
            return static_cast<std::int32_t>(i);
    for (std::size_t i = 0; i < order.size(); ++i)
        if (upgradable(ctx, owner, order[i])) return static_cast<std::int32_t>(i);
    return -1;
}

// A place to work in the keeper's rooms of this kind: a tile nobody works
// on (a torture victim holds its wheel), or for a room whose workers stand at
// its furniture (RoomBehaviour::stand) a piece with room for one more,
// nearest first; `object` its Objects.kwd id.
std::int32_t freeTileBy(const SystemContext& ctx, const Creature& self, std::uint16_t room, std::uint16_t* object, int* taken, PlacesTaken* counted) {
    const World& w = ctx.world;
    const RoomBehaviour& b = ctx.balance.behaviourOf(room);
    const bool atFurniture = b.stand != RoomBehaviour::Stand::Anywhere;
    const data::Definition* def = ctx.defs.rooms().find(room);
    const int cx = self.position.x / kTile, cy = self.position.y / kTile;
    std::int32_t best = -1;
    int bestD = 1 << 30;
    // Who uses which place, as they are now, in one pass (not one a piece): a tile once a creature,
    // for its work there, a victim's wheel, or a Guard Room guard's remembered place while away (0x4E53B0).
    const bool guardRoom = ctx.balance.kindOf(room) == ctx.balance.guardRoom;
    thread_local std::vector<std::int32_t> used;
    used.clear();
    if (counted != nullptr && !counted->current(w)) counted->build(w);  // creatures came or went
    const PlacesTaken::Share mine = counted != nullptr ? counted->mine(w, self) : PlacesTaken::Share{};
    if (counted == nullptr)
    for (const Creature& c : w.creatures) {
        if (c.id == self.id) continue;
        const std::int32_t work = isRoomWork(c.job.kind) ? c.job.tile : -1;
        const std::int32_t wheel = c.captive.place == Creature::Captivity::Place::Torture ? (c.position.y / kTile) * w.width + c.position.x / kTile : -1;
        const std::int32_t home = guardRoom && c.life.guardDuty ? c.guardHome : -1;
        if (work >= 0) used.push_back(work);
        if (wheel >= 0 && wheel != work) used.push_back(wheel);
        if (home >= 0 && home != work && home != wheel) used.push_back(home);
    }
    std::sort(used.begin(), used.end());
    for (const Room& r : w.rooms) {
        if (r.owner != self.owner || !ctx.balance.isRoom(r.definition, room)) continue;
        std::vector<Furniture> places;
        const bool rim = b.stand == RoomBehaviour::Stand::Rim;
        if (atFurniture && !rim && def != nullptr) places = roomFurniture(w, ctx.rules, *def, r);
        else
            for (const std::int32_t t : r.tiles)
                if (!rim || !interiorRoomTile(w, t)) places.push_back({0, t});
        for (const Furniture& f : places) {
            // Work is at the centre pieces (the nearest free dummy, 0x4F2FF0; a bookcase, 0x4E1ED0); the
            // Work Shop's anvils and buckets stand by its walls too.
            if (f.wall && room != ctx.balance.workshopRoom && room != ctx.balance.casinoRoom) continue;  // the casino's barrels too
            int users;
            if (counted != nullptr) {  // the counts, less the asker's own share
                const std::size_t t = std::size_t(f.tile);
                users = counted->work[t] - (mine.work == f.tile) - (mine.wheel == f.tile) + (guardRoom ? counted->home[t] - (mine.home == f.tile) : 0);
            } else {
                const auto [from, to] = std::equal_range(used.begin(), used.end(), f.tile);
                users = int(to - from);
            }
            constexpr std::uint16_t kRoulette = 0x57;  // played from both of its sides
            if (users >= (atFurniture ? (f.object == kRoulette ? 2 : int(b.perPiece)) : 1)) continue;
            if (!atFurniture) return f.tile;
            const int d = std::abs(f.tile % w.width - cx) + std::abs(f.tile / w.width - cy);
            if (d < bestD) {
                bestD = d;
                best = f.tile;
                if (object) *object = f.object;
                if (taken) *taken = users;
            }
        }
    }
    return best;
}

std::int32_t freeTile(const SystemContext& ctx, const Creature& self, std::uint16_t room, std::uint16_t* object = nullptr,
                      int* taken = nullptr) {
    if (placesNow == nullptr) return freeTileBy(ctx, self, room, object, taken, nullptr);
    static const bool kCheck = std::getenv("DK2_CHECK_PLACES") != nullptr;
    if (!kCheck) return freeTileBy(ctx, self, room, object, taken, placesNow);
    std::uint16_t objectA = 0, objectB = 0;
    int takenA = 0, takenB = 0;
    const std::int32_t a = freeTileBy(ctx, self, room, &objectA, &takenA, placesNow), b = freeTileBy(ctx, self, room, &objectB, &takenB, nullptr);
    if (a != b || objectA != objectB || takenA != takenB) {
        std::fprintf(stderr, "freeTile(creature %u, room %u) at tick %llu: %d by the counts, %d by looking at all\n", unsigned(self.id), unsigned(room),
                     static_cast<unsigned long long>(ctx.world.tick), int(a), int(b));
        std::abort();
    }
    if (object != nullptr && a >= 0) *object = objectA;
    if (taken != nullptr && a >= 0) *taken = takenA;
    return a;
}

// Where `c` stands to work at the furniture `object` on `tile` (its room's
// Stand rule): touching it on the rule's bearing, on a walkable tile of the
// same room - the bearing turned a quarter at a time until one is.
// NATIVE POLICY: the original's wall-slot spots, the Workshop's second
// worker on a free side are simplified.
Fixed3 workSpot(const SystemContext& ctx, const Creature& c, const RoomBehaviour& b, std::uint16_t object, std::int32_t tile, int taken) {
    World& w = const_cast<World&>(ctx.world);  // the bearing's roll
    const Fixed3 centre = World::tileCenter(tile % w.width, tile / w.width);
    const data::Definition* o = ctx.defs.objects().find(object);
    const std::int32_t objectWidth = o != nullptr && o->raw.size() > 0x330 ? data::les32(o->raw.data() + 0x32C) : kTile / 2;
    const double reach = (objectWidth + ctx.statsOf(c).width) / 2.0 * b.standPercent / 100.0;
    double a = 0;
    using S = RoomBehaviour::Stand;
    if (b.stand == S::Random) a = w.rng.below(2048) * (6.283185307179586 / 2048);
    else if (b.stand == S::TwoSides) a = w.rng.below(2) ? 3.141592653589793 : 0.0;
    else if (b.stand == S::ByTile) a = ((tile * 2654435761u) >> 21 & 2047) * (6.283185307179586 / 2048) + taken * 3.141592653589793;
    if (object == 0x57) a = taken * 3.141592653589793;  // the roulette table: one player a side
    const std::int32_t room = w.tiles[std::size_t(tile)].roomIndex;
    for (int turn = 0; turn < 4; ++turn, a += 1.5707963267948966) {
        const Fixed3 p{centre.x + std::int32_t(std::lround(det::cos(a) * reach)), centre.y + std::int32_t(std::lround(det::sin(a) * reach)), centre.z};
        const int px = p.x / kTile, py = p.y / kTile;
        if (w.inside(px, py) && w.tile(px, py).roomIndex == room && !ctx.rules[w.tile(px, py).terrain].solid) return p;
    }
    return centre;
}

bool ownsRoom(const World& w, PlayerId owner, std::uint16_t room) {
    return std::any_of(w.rooms.begin(), w.rooms.end(), [&](const Room& r) { return r.owner == owner && r.definition == room; });
}

bool canDo(const SystemContext& ctx, const Creature& c, std::int32_t job, std::uint16_t& room) {
    const CreatureStats& s = ctx.statsOf(c);
    const Player* p = ctx.world.player(c.owner);
    if (p == nullptr) return false;
    if (job == kJobTrain) {
        room = ctx.balance.trainingRoom;
        return c.level < ctx.balance.trainingMaxLevel && s.trainingExpPerSecond > 0 &&
               p->gold >= -ctx.balance.trainingGoldPerSecond;
    }
    if (job == kJobResearch) {
        room = ctx.balance.libraryRoom;
        return s.researchPerSecond > 0 && nextResearch(ctx, c.owner) >= 0;
    }
    if (job == kJobManufacture) {  // 0x47B190
        room = ctx.balance.workshopRoom;
        if (s.manufacturePerSecond > 0 && !hasManufactureWork(ctx, c.owner) && ownsRoom(ctx.world, c.owner, room))
            const_cast<World&>(ctx.world).addNotice(c.owner, PlayerMessage::kNothingToManufacture);  // 0x4700FC
        if (hasManufactureWork(ctx, c.owner)) const_cast<World&>(ctx.world).clearNotice(c.owner, PlayerMessage::kNothingToManufacture);
        return s.manufacturePerSecond > 0 && hasManufactureWork(ctx, c.owner);
    }
    if (job == kJobPray) {  // 0x4728E0
        room = ctx.balance.templeRoom;
        return true;
    }
    if (job == kJobGamble) {  // 0x4560F0: only with more gold than a second's stake
        room = ctx.balance.casinoRoom;
        return c.goldCarried > ctx.balance.gambleCostPerSecond;
    }
    if (job == kJobGuard) {  // 0x462850
        room = ctx.balance.guardRoom;
        return true;
    }
    if (job == kJobTorture) {  // setJob__torture 0x483ae0: an own Torture Chamber with room on it
        room = ctx.balance.tortureRoom;
        if (!ownsRoom(ctx.world, c.owner, room))  // the Mistresses want one (0x4F2D4A, every 420 s at most)
            const_cast<World&>(ctx.world).addNotice(c.owner, PlayerMessage::kMistressesWantTorture);
        return true;
    }
    return false;
}

JobKind jobKindOf(std::int32_t type) {
    switch (type) {
    case kJobTrain: return JobKind::Train;
    case kJobResearch: return JobKind::Research;
    case kJobManufacture: return JobKind::Manufacture;
    case kJobPray: return JobKind::Pray;
    case kJobGamble: return JobKind::Gamble;
    case kJobTorture: return JobKind::Torture;
    default: return JobKind::Guard;
    }
}

void allAnger(Creature& c, std::int32_t delta) {
    for (int k = 0; k < static_cast<int>(Anger::Count); ++k) c.life.addAnger(static_cast<Anger>(k), delta);
}

// Prayer, once a second (0x47B970): anger of every kind, health, mana for the keeper.
void pray(SystemContext& ctx, Creature& c, Player& p) {
    const CreatureStats& s = ctx.statsOf(c);
    allAnger(c, ctx.balance.prayerAngerPerSecond);
    c.life.health = std::min(c.life.health + std::max(ctx.balance.prayerHealthPerSecond, 0), s.hp);
    p.mana = std::min<std::int64_t>(p.mana + std::max(s.manaFromPrayer, 0), ctx.balance.maxMana);
}

// Gambling, once a second (0x47AD70), the casino as it starts ("smiles"):
// General, NoWork and Other anger fall, the gambler wins a coin the keeper
// pays, and 1 in jackpotChance seconds hits the jackpot: the keeper's
// creatures' pay or at least GAMBLING_JACKPOT_BASIC_AMOUNT (0x4D6AA0),
// owed till its winner takes it from a treasury (runJackpots); a rigged
// casino (0x4D69D0) takes their money instead.
// Drunk (+0x4CE): `seconds` of the drunk walk for one that has it (animation 34); with more than 2 of
// its keeper's drunk, then more than 10, the keeper hears of it (0x4B, 0x59).
}  // namespace

void getDrunk(SystemContext& ctx, Creature& c, std::int32_t seconds) {
    World& w = ctx.world;
    const data::Definition* def = ctx.defs.creatures().find(c.definition);
    constexpr std::size_t kDrunkArt = 0x20 + 34 * 84;
    if (seconds <= 0 || def == nullptr || def->raw.size() <= kDrunkArt || def->raw[kDrunkArt] == 0) return;
    c.life.drunkUntil = w.tick + std::uint64_t(seconds) * kTicksPerSecond;
    const auto drunk = std::count_if(w.creatures.begin(), w.creatures.end(), [&](const Creature& o) { return o.owner == c.owner && o.life.drunkUntil > w.tick; });
    if (drunk > 10) w.addNotice(c.owner, 0x59, c.definition);
    else if (drunk > 2) w.addNotice(c.owner, 0x4B, c.definition);
}

namespace {

// A drink at the barrels (state 0x92, 0x456B70), once a visit: 75% x 25% it goes to the head, 45 s.
static void drink(SystemContext& ctx, Creature& c) {
    c.life.drankFor = c.job.nextWork;
    if (ctx.world.rng.below(100) < 75 && ctx.world.rng.below(100) < 25) getDrunk(ctx, c, 45);
}

bool gamble(SystemContext& ctx, Creature& c, Player& p) {
    World& w = ctx.world;
    if (c.goldCarried <= ctx.balance.gambleCostPerSecond) return false;
    const std::int32_t ri = w.tiles[std::size_t(c.job.tile)].roomIndex;
    Room* casino = ri >= 0 ? &w.rooms[std::size_t(ri)] : nullptr;
    if (casino != nullptr && casino->discoUntil > w.tick) return true;  // dancing at the party, not playing (state 0x99)
    if (c.job.object == 68 && c.job.atSpot && c.life.drankFor != c.job.nextWork) drink(ctx, c);
    const bool rigged = casino != nullptr && casino->rigged;
    // Generous: the keeper pays, the gamblers smile. Rigged (0x4D69D0): they lose
    // their money and grow angry; what they lose piles up by the lever every 4 s.
    for (const Anger a : {Anger::Other, Anger::General, Anger::NoWork})
        c.life.addAnger(a, rigged ? ctx.balance.riggedAngerPerSecond : ctx.balance.gambleAngerPerSecond);
    if (rigged) {
        const std::int32_t lost = std::min<std::int32_t>(ctx.balance.gambleCostPerSecond, c.goldCarried);
        c.goldCarried = static_cast<std::uint16_t>(c.goldCarried - lost);
        casino->takings += lost;
        if (beginsSecond(w.tick, 4) && casino->takings > 0) {
            const data::Definition* def = ctx.defs.rooms().find(casino->definition);
            for (const RoomObject& o : def ? roomObjects(w, ctx.rules, *def, *casino) : std::vector<RoomObject>{})
                if (o.object == 95) {
                    dropGoldPile(ctx, World::tileCenter(o.tile % w.width, o.tile / w.width), casino->takings, casino->owner);
                    casino->takings = 0;
                }
        }
    } else {
        const std::int32_t win = spendGold(ctx, p.id, ctx.balance.gambleGoldPerSecond);
        c.goldCarried = static_cast<std::uint16_t>(std::min<std::int32_t>(c.goldCarried + win, ctx.statsOf(c).maxGoldHeld));
    }
    const std::int32_t chance = rigged ? ctx.balance.riggedJackpotChance : ctx.balance.jackpotChance;
    // A jackpot (0x4D6AA0), one a keeper at a time: owed, not paid - its winner takes it from a
    // treasury within the time limit (runJackpots); the casino holds a party.
    const bool owing = std::any_of(w.creatures.begin(), w.creatures.end(), [&](const Creature& o) { return o.owner == p.id && o.life.jackpotOwed > 0; });
    if (chance > 42 && w.rng.below(std::uint32_t(chance)) == 42u && !owing) {  // randomInt(N) == 42
        std::int32_t pay = 0;
        for (const Creature& o : w.creatures)
            if (o.owner == p.id && !o.hero && o.definition != ctx.balance.workerCreature) pay += ctx.statsOf(o).pay;
        c.life.jackpotOwed = std::min(std::max(pay, ctx.balance.jackpotBasic), 0xFFFF);
        c.life.jackpotUntil = w.tick + std::uint64_t(std::max(ctx.balance.jackpotPaySeconds, 1)) * kTicksPerSecond;
        c.life.jackpotSlaps = 0;
        c.life.nextPayTry = w.tick + 3 * kTicksPerSecond;  // it dances first (state 0x98, its Dance once)
        w.addNotice(p.id, PlayerMessage::kJackpot, std::uint16_t(std::min(c.life.jackpotOwed, 0xFFFF)));
        w.addEffect(91, c.position, p.id);  // Casino Jackpot Effect
        if (casino != nullptr) {
            casino->discoUntil = w.tick + 90 * kTicksPerSecond;
            casino->nextFirework = w.tick;
            const Fixed3 centre = World::tileCenter(casino->tiles[casino->tiles.size() / 2] % w.width, casino->tiles[casino->tiles.size() / 2] / w.width);
            w.addSound(data::DefinitionKind::Rooms, casino->definition, 790, centre);  // "DiscoInfernoUpd" (0x316)
        }
    }
    return true;
}

constexpr std::uint16_t kBookObject = 4;  // Objects.kwd Spell Book

std::int32_t objectTile(const World& w, const Object& o) { return (o.position.y / kTile) * w.width + o.position.x / kTile; }

int booksOn(const World& w, std::int32_t tile) {
    int n = 0;
    for (const Object& o : w.objects) n += !o.carriedBy && (o.book.kind != 0 || isSpecialObject(o.definition)) && objectTile(w, o) == tile;
    return n;
}

bool ownLibraryTile(const SystemContext& ctx, PlayerId owner, std::int32_t tile) {
    const World& w = ctx.world;
    const std::int32_t r = w.tiles[tile].roomIndex;
    return r >= 0 && w.rooms[r].owner == owner && ctx.balance.kindOf(w.rooms[r].definition) == ctx.balance.libraryRoom;
}

// A free shelf in one of the keeper's libraries (0x4e1ac0), -1 none.
std::int32_t freeShelf(SystemContext& ctx, PlayerId owner, const Creature* carrier = nullptr, bool probe = false) {
    World& w = ctx.world;
    const Room* best = nullptr;
    std::int64_t bestD = INT64_MAX;
    const auto occupied = [&](int t) {
        int n = booksOn(w, t);
        for (const auto& c : w.creatures)
            if (c.owner == owner && c.job.kind == JobKind::DeliverObject && c.job.tile == t) ++n;
        return n;
    };
    const auto usable = [&](int t) { return interiorRoomTile(w, t) && occupied(t) < 2 && (!carrier || canCarryTo(ctx, *carrier, t)); };
    for (const Room& r : w.rooms) {
        if (r.owner != owner || ctx.balance.kindOf(r.definition) != ctx.balance.libraryRoom || r.tiles.empty()) continue;
        const int anchor = carrier ? deliveryRoomAnchor(ctx, r) : 0;
        if (anchor < 0) continue;
        const auto distance = carrier ? distanceSquaredQ12(carrier->position, World::tileCenter(anchor % w.width, anchor / w.width)) : 0;
        if (distance >= bestD) continue;
        if (carrier && !canCarryTo(ctx, *carrier, anchor)) continue;
        // Full at 2 books a bookcase (0x4e11a0: stored < 2 x its Book Case objects).
        const data::Definition* def = ctx.defs.rooms().find(r.definition);
        const data::Definition* bookcase = ctx.defs.objects().findByName("Book Case");
        if (def != nullptr && bookcase != nullptr) {
            int cases = 0, stored = 0;
            for (const Furniture& f : roomFurniture(w, ctx.rules, *def, r))
                cases += f.object == bookcase->id;
            for (const std::int32_t t : r.tiles)
                stored += occupied(t);
            if (stored >= 2 * cases) continue;
        }
        const auto shelf = std::find_if(r.tiles.begin(), r.tiles.end(), usable);
        if (shelf == r.tiles.end()) continue;
        if (probe) return *shelf; // 0x46B9C0 asks only whether a destination exists
        best = &r;
        bestD = distance;
        if (!carrier) break;
    }
    if (best) {
        const auto& tiles = best->tiles;
        const auto start = w.rng.below(std::uint32_t(tiles.size())); // 0x4E1AC0: only the selected library
        for (std::size_t k = 0; k < tiles.size(); ++k) {
            const int t = tiles[(start+k) % tiles.size()];
            if (usable(t)) return t;
        }
    }
    return -1;
}

void grantBook(SystemContext& ctx, PlayerId owner, const Object::Book& b) {
    data::setAvailability(ctx.world.availability, researchKind(b.kind), owner, b.id, data::AvailabilityValue::Available);
    ctx.world.script.events.push_back({data::TriggerAction::Make, std::uint32_t(b.kind << 8) | b.id, 1, 0});
}

}  // namespace

std::int32_t libraryShelf(SystemContext& ctx, PlayerId keeper, const Creature* carrier) { return freeShelf(ctx, keeper, carrier); }

bool canFetchLibraryObject(SystemContext& ctx, const Creature& carrier) { return freeShelf(ctx, carrier.owner, &carrier, true) >= 0; }

bool canShelveHere(const SystemContext& ctx, PlayerId owner, int tile) {
    const World& w = ctx.world;
    return ownLibraryTile(ctx,owner,tile) && interiorRoomTile(w,tile) && booksOn(w,tile) < 2;
}

void loseBook(SystemContext& ctx, PlayerId was, const Object::Book& b) {  // 0x4e1590
    World& w = ctx.world;
    const bool another = std::any_of(w.objects.begin(), w.objects.end(), [&](const Object& o) {
        return o.owner == was && o.book.kind == b.kind && o.book.id == b.id;
    });
    if (!another) data::setAvailability(w.availability, researchKind(b.kind), was, b.id, data::AvailabilityValue::Researchable);
}

namespace {

// Books follow their shelves, once a second (0x4e1590 / 0x4e1890).
void runBooks(SystemContext& ctx) {
    World& w = ctx.world;
    for (std::size_t i = 0; i < w.objects.size(); ++i) {
        Object& o = w.objects[i];
        if (o.book.kind == 0 || o.carriedBy != 0) continue;  // on its way: not on a shelf yet
        const std::int32_t tile = objectTile(w, o);
        if (o.owner != kNeutralPlayer && !ownLibraryTile(ctx, o.owner, tile)) {  // sold, destroyed or taken
            const PlayerId was = o.owner;
            o.owner = kNeutralPlayer;
            loseBook(ctx, was, o.book);
        }
        const std::int32_t r = w.tiles[tile].roomIndex;
        if (o.owner != kNeutralPlayer || r < 0 || ctx.balance.kindOf(w.rooms[r].definition) != ctx.balance.libraryRoom ||
            w.rooms[r].owner < kFirstKeeper || booksOn(w, tile) > 2)
            continue;
        const PlayerId keeper = w.rooms[r].owner;
        if (o.book.kind == 4 && data::availabilityOf(w.availability, data::AvailabilityKind::Spell, keeper, o.book.id) ==
                                    data::AvailabilityValue::Available) {
            w.objects.erase(w.objects.begin() + std::ptrdiff_t(i--));  // a duplicate
            continue;
        }
        o.owner = keeper;
        grantBook(ctx, keeper, o.book);
    }
}

void finishResearch(SystemContext& ctx, Player& p) {
    const auto& order = ctx.balance.variables.researchOrder();
    if (p.researchTarget < 0 || p.researchTarget >= static_cast<std::int32_t>(order.size())) return;
    const data::ResearchEntry& e = order[p.researchTarget];
    if (p.researchPoints < e.points) return;
    if (upgradable(ctx, p.id, e)) {  // researched again: the spell's bonus shot (0x4e0f00, message 0x17)
        p.spells[static_cast<std::uint8_t>(e.id)].upgraded = true;
        ctx.world.script.events.push_back({data::TriggerAction::Information, 0x17, e.id, 0});
        ctx.world.addNotice(p.id, PlayerMessage::kSpellUpgraded, std::uint16_t(4u << 8 | e.id));
        p.researchPoints = 0;
        ++p.researchDone;
        p.researchTarget = nextResearch(ctx, p.id);
        return;
    }
    World& w = ctx.world;
    const std::int32_t shelf = freeShelf(ctx, p.id);
    if (shelf < 0) {  // the points wait for room
        if (p.libraryFullSaid == 0 || w.tick - p.libraryFullSaid >= 60u * kTicksPerSecond) {
            p.libraryFullSaid = w.tick;
            w.script.events.push_back({data::TriggerAction::Information, 0x19, 0, 0});
            w.addNotice(p.id, PlayerMessage::kLibraryFull);
        }
        return;
    }
    Object book;
    book.id = w.newId();
    book.definition = kBookObject;
    book.owner = p.id;
    book.position = World::tileCenter(shelf % w.width, shelf / w.width);
    book.book = {std::uint8_t(e.type), std::uint8_t(e.id)};
    w.objects.push_back(book);
    w.addEffect(recordEffect(ctx.defs.rooms().find(ctx.balance.libraryRoom), 898), book.position, p.id);      // Researched Item
    w.addEffect(recordEffect(ctx.defs.rooms().find(ctx.balance.libraryRoom), 898 + 2), book.position, p.id);  // New Spell Book
    grantBook(ctx, p.id, book.book);
    w.addNotice(p.id, PlayerMessage::kResearched, std::uint16_t(e.type << 8 | e.id));  // message 0x16 (0x4E0F00)
    p.researchPoints = 0;
    ++p.researchDone;
    p.researchTarget = nextResearch(ctx, p.id);
    if (p.researchTarget < 0) w.addNotice(p.id, PlayerMessage::kNothingToResearch);  // 0x4C30CB
}

}  // namespace

void levelUp(SystemContext& ctx, Creature& c) {  // LevelUp 0x48b120
    if (c.level >= kMaxLevel) return;
    const std::int32_t oldMax = ctx.statsOf(c).hp;
    ++c.level;
    c.life.experience = 0;
    c.life.health = static_cast<std::int32_t>(std::int64_t(c.life.health) * ctx.statsOf(c).hp / std::max(oldMax, 1));  // same share of the new maximum
}

void addExperience(SystemContext& ctx, Creature& c, std::int32_t amount) {
    if (amount <= 0 || c.level >= kMaxLevel) return;
    const std::int32_t threshold = ctx.statsOf(c).expForNextLevel;
    if (threshold <= 0) return;
    c.life.experience += amount;
    if (c.life.experience >= threshold) levelUp(ctx, c);
}

// Walks `c` to a free tile of the room job `type` needs; false when it cannot.
// A prisoner on a wheel of the keeper's torture chambers that no other
// torturer is whipping, nearest first (state 127); -1 none.
static std::int32_t victimTile(const SystemContext& ctx, const Creature& c) {
    const World& w = ctx.world;
    std::int32_t best = -1;
    int bestD = 1 << 30;
    for (const Creature& v : w.creatures) {
        if (v.captive.place != Creature::Captivity::Place::Torture || v.captive.jailer != c.owner || v.carriedBy != 0) continue;
        const std::int32_t t = (v.position.y / kTile) * w.width + v.position.x / kTile;
        if (std::any_of(w.creatures.begin(), w.creatures.end(), [&](const Creature& o) {
                return o.id != c.id && o.job.kind == JobKind::Torture && o.job.atSpot && o.job.tile == t;
            }))
            continue;
        const int d = std::abs(t % w.width - c.position.x / kTile) + std::abs(t / w.width - c.position.y / kTile);
        if (d < bestD) { bestD = d; best = t; }
    }
    return best;
}

// The torturer whips a prisoner (states 127-129): it stands beside the device, facing its victim (state
// 128, 0x483FF0 -> 0x4B2AE0 at the victim's place), and lashes (action 63, slot 32); the lash itself does no
// harm - the victim's own torture tick does (Defeated.cpp). Its spot (0x483B90, the go-to of 0x471890):
//   a device in the room (0x454110 says so: a flat wheel, a chair)  the victim's tile centre and 0x999 (0.6
//     tile) out at a random angle of 0x800 (0x483CC8: the cosine table 0x6C1C88 to x, the sine 0x6C1488 to y)
//   a wall wheel  the tile's centre and a quarter tile (0x400) into the room, straight out from the wall
//     (0x483D36: the wall's side from 0x454230, turned half round, table 0x6BC350)
// NATIVE POLICY: a spot outside the room is turned an eighth round until it is in it (the original takes the
// random point as it falls). (Before 2026-12-02 a flat wheel's victim, 0x200 up, was taken for a wall wheel's
// and the torturer stood on the tile's centre, on the wheel and its victim.)
static bool goWhip(SystemContext& ctx, Creature& c, std::int32_t victim) {
    World& w = ctx.world;
    c.job = Job{JobKind::Torture, victim, victim, w.tick};
    c.life.workUntil = 0;
    c.job.faces = World::tileCenter(victim % w.width, victim / w.width);
    c.job.spot = c.job.faces;
    const Creature* on = nullptr;
    for (const Creature& v : w.creatures)
        if (v.captive.place == Creature::Captivity::Place::Torture && (v.position.y / kTile) * w.width + v.position.x / kTile == victim) on = &v;
    double a = w.rng.below(2048) * (6.283185307179586 / 2048);
    if (on != nullptr && on->position.z >= kTile / 2) {  // a wall wheel's (its victim 0x800 up, mountDevice): the tile's centre and a quarter off the wall
        const double dx = c.job.faces.x - on->position.x, dy = c.job.faces.y - on->position.y, len = std::max(det::hypot(dx, dy), 1.0);
        c.job.spot = {c.job.faces.x + std::int32_t(std::lround(dx / len * kTile / 4)), c.job.faces.y + std::int32_t(std::lround(dy / len * kTile / 4)), c.job.faces.z};
        c.job.faces = {on->position.x, on->position.y, c.job.faces.z};
    } else for (int turn = 0; turn < 8; ++turn, a += 0.7853981633974483) {
        const Fixed3 p{c.job.faces.x + std::int32_t(std::lround(det::cos(a) * 0x999)),
                       c.job.faces.y + std::int32_t(std::lround(det::sin(a) * 0x999)), c.job.faces.z};
        const int px = p.x / kTile, py = p.y / kTile;
        if (w.inside(px, py) && w.tile(px, py).roomIndex == w.tiles[std::size_t(victim)].roomIndex) { c.job.spot = p; break; }
    }
    c.job.atSpot = true;
    const std::int32_t to = (c.job.spot.y / kTile) * w.width + c.job.spot.x / kTile;
    c.job.standTile = to;
    const int cx = c.position.x / kTile, cy = c.position.y / kTile;
    c.motion.path.clear();
    c.motion.next = 0;
    if (cy * w.width + cx != to && !ctx.paths.find(w, cx, cy, to % w.width, to / w.width, c.owner, c.motion.path, 6000, ctx.statsOf(c).flags)) {
        c.job = Job{};
        return false;
    }
    c.motion.activity = Activity::Walking;
    return true;
}

static bool goToWorkAt(SystemContext& ctx, Creature& c, std::int32_t type, std::uint16_t room, std::int32_t at);
// Any guard job begun is remembered (setJob__guarding 0x462850 stores job 6 at 0x462919).
static bool goToWork(SystemContext& ctx, Creature& c, std::int32_t type, std::uint16_t room, std::int32_t at = -1) {
    if (!goToWorkAt(ctx, c, type, room, at)) return false;
    if (type == kJobGuard) { c.life.guardDuty = true; c.guardHome = c.job.tile; }  // the job and its room (+0x68 / +0x6C)
    return true;
}

// Its own pleasure (state 131: it lies on its wheel): a wheel of the keeper's torture chambers (object 8, flat
// or on a wall; the electric chairs are for prisoners) that nobody lies on or is making for, nearest first; -1
// none. Drawn lying on it (WorldStream::ownWheel).
static std::int32_t freeWheel(const SystemContext& ctx, const Creature& c, std::uint16_t room) {
    const World& w = ctx.world;
    const data::Definition* def = ctx.defs.rooms().find(room);
    if (def == nullptr) return -1;
    std::int32_t best = -1;
    int bestD = 1 << 30;
    for (const Room& r : w.rooms) {
        if (r.owner != c.owner || !ctx.balance.isRoom(r.definition, room)) continue;
        for (const RoomObject& o : roomObjects(w, ctx.rules, *def, r)) {
            if (o.object != 8) continue;
            const bool taken = std::any_of(w.creatures.begin(), w.creatures.end(), [&](const Creature& v) {
                return v.id != c.id && ((isRoomWork(v.job.kind) && v.job.tile == o.tile) ||
                                        (v.captive.place == Creature::Captivity::Place::Torture &&
                                         (v.position.y / kTile) * w.width + v.position.x / kTile == o.tile));
            });
            if (taken) continue;
            const int d = std::abs(o.tile % w.width - c.position.x / kTile) + std::abs(o.tile / w.width - c.position.y / kTile);
            if (d < bestD) { bestD = d; best = o.tile; }
        }
    }
    return best;
}

static bool goToWorkAt(SystemContext& ctx, Creature& c, std::int32_t type, std::uint16_t room, std::int32_t at) {
    if (type == kJobTorture) {  // a prisoner first, the wheel itself only in an empty chamber (state 127)
        if (const std::int32_t victim = victimTile(ctx, c); victim >= 0 && goWhip(ctx, c, victim)) return true;
        // Its own wheel (state 131): a free one - the chamber's room for it is its devices ("Clients being serviced:
        // n / 10" in a 5x5); none free, no torture. (Before 2026-11-29 any free tile: it stood on the floor.)
        at = freeWheel(ctx, c, room);
        if (at < 0) return false;
    }
    std::uint16_t object = 0;
    int taken = 0;
    std::int32_t tile = freeTile(ctx, c, room, &object, &taken);
    if (at >= 0 && ctx.balance.behaviourOf(room).stand == RoomBehaviour::Stand::Anywhere) {  // where it was set down, when that tile is free
        const World& w = ctx.world;
        const Tile& t = w.tiles[std::size_t(at)];
        bool taken = t.roomIndex < 0 || !ctx.balance.isRoom(w.rooms[std::size_t(t.roomIndex)].definition, room);
        for (const Creature& o : w.creatures) taken |= o.id != c.id && isRoomWork(o.job.kind) && o.job.tile == at;
        if (!taken) tile = at;
    }
    if (tile < 0) return false;
    World& w = ctx.world;
    const int cx = c.position.x / kTile, cy = c.position.y / kTile;
    c.job = Job{jobKindOf(type), tile, tile, w.tick};
    c.life.workUntil = 0;  // starts when it arrives
    const RoomBehaviour& b = ctx.balance.behaviourOf(room);
    std::int32_t walkTo = tile;
    if (b.stand == RoomBehaviour::Stand::Rim && tile >= 0) {  // a quarter tile out from the room's centre, facing it (0x472AC0)
        const Room& r = w.rooms[std::size_t(w.tiles[std::size_t(tile)].roomIndex)];
        double mx = 0, my = 0;
        for (const std::int32_t t : r.tiles) { mx += t % w.width + 0.5; my += t / w.width + 0.5; }
        mx = mx / double(r.tiles.size()) * kTile;
        my = my / double(r.tiles.size()) * kTile;
        const Fixed3 centre = World::tileCenter(tile % w.width, tile / w.width);
        const double dx = centre.x - mx, dy = centre.y - my, len = std::max(std::sqrt(dx * dx + dy * dy), 1.0);
        c.job.spot = {centre.x + std::int32_t(std::lround(dx / len * kTile / 4)), centre.y + std::int32_t(std::lround(dy / len * kTile / 4)), centre.z};
        c.job.faces = {std::int32_t(std::lround(mx)), std::int32_t(std::lround(my)), centre.z};
        c.job.atSpot = true;
        walkTo = (c.job.spot.y / kTile) * w.width + c.job.spot.x / kTile;
        c.job.standTile = walkTo;
    } else if (b.stand != RoomBehaviour::Stand::Anywhere && object != 0) {  // at its piece of furniture
        c.job.faces = World::tileCenter(tile % w.width, tile / w.width);
        c.job.spot = workSpot(ctx, c, b, object, tile, taken);
        c.job.object = object;
        c.job.atSpot = true;
        walkTo = (c.job.spot.y / kTile) * w.width + c.job.spot.x / kTile;
        c.job.standTile = walkTo;
    }
    if (cy * w.width + cx == walkTo) {
        if (c.job.atSpot) { c.motion.path.clear(); c.motion.next = 0; c.motion.activity = Activity::Walking; }  // the last steps to its spot
        return true;
    }
    if (!ctx.paths.find(w, cx, cy, walkTo % w.width, walkTo / w.width, c.owner, c.motion.path, 6000, ctx.statsOf(c).flags)) {
        c.job = Job{};
        return false;
    }
    if (moveSpells(ctx, c, walkTo)) return true;
    c.motion.next = 0;
    c.motion.activity = Activity::Walking;
    return true;
}

// Explore (setJobExplore 0x45a290): up to 20 random tiles, the first open,
// unclaimed one it can walk to (a failed route does not end the search); -1 none.
static std::int32_t exploreTarget(SystemContext& ctx, const Creature& c) {
    World& w = ctx.world;
    const int cx = c.position.x / kTile, cy = c.position.y / kTile;
    for (int i = 0; i < 20; ++i) {
        const std::int32_t t = std::int32_t(w.rng.below(std::uint32_t(w.tiles.size())));
        const Tile& tile = w.tiles[std::size_t(t)];
        if (ctx.rules[tile.terrain].solid || ctx.rules[tile.terrain].damage > 0 || (tile.owner != 0 && tile.owner != kNeutralPlayer))
            continue;
        std::vector<std::int32_t> path;  // routable (0x4d0e60, flags 0x80)
        if (ctx.paths.find(w, cx, cy, t % w.width, t / w.width, c.owner, path, 6000, ctx.statsOf(c).flags)) return t;
    }
    return -1;
}

static bool goExplore(SystemContext& ctx, Creature& c, std::int32_t t) {
    World& w = ctx.world;
    const int cx = c.position.x / kTile, cy = c.position.y / kTile;
    c.job = Job{JobKind::Explore, t, t, w.tick};
    c.job.object = 10;  // hops on arrival (state 0xE1)
    if (!ctx.paths.find(w, cx, cy, t % w.width, t / w.width, c.owner, c.motion.path, 6000, ctx.statsOf(c).flags)) { c.job = Job{}; return false; }
    if (moveSpells(ctx, c, t)) return true;
    c.motion.next = 0;
    c.motion.activity = Activity::Walking;
    return true;
}

bool startGambling(SystemContext& ctx, Creature& c) { return startJobOfType(ctx, c, kJobGamble); }

bool startJobOfType(SystemContext& ctx, Creature& c, std::int32_t type) {
    if (type == kJobExplore) {
        const std::int32_t t = exploreTarget(ctx, c);
        return t >= 0 && goExplore(ctx, c, t);
    }
    std::uint16_t room = 0;
    return canDo(ctx, c, type, room) && room != 0 && goToWork(ctx, c, type, room);
}

bool startJobAt(SystemContext& ctx, Creature& c, std::int32_t type, std::int32_t tile) {
    std::uint16_t room = 0;
    return canDo(ctx, c, type, room) && room != 0 && goToWork(ctx, c, type, room, tile);
}

// What a creature with nothing to do takes up (dispatcher 0x4778E0): a job of its happy list
// (0x4780E0) - one roll of 100 against the chances as the record lists them, not rescaled to the jobs
// that can start; the entry hit is tried first, then every entry in list order, the first that starts
// wins. None: it grows angry at having no work (record 0xF2E) and falls back (0x478680) to training
// (not the kinds with flag 0x200000: Vampires, Jack), then the Casino. Within 5 s of the list's last
// pick there is no roll and no anger: straight to the fallback (0x47818E). Cheering at the Combat Pit,
// second in its fallback, has its own start (systems/Temple.cpp).
bool startWork(SystemContext& ctx, Creature& c) {
    const CreatureStats& s = ctx.statsOf(c);
    std::int32_t explore = -2;  // looked for once
    const auto start = [&](int j) {
        const std::int32_t type = s.happyJobs[j].type;
        if (type == 0) return false;
        if (type == kJobExplore) {
            if (explore == -2) explore = exploreTarget(ctx, c);
            return explore >= 0 && goExplore(ctx, c, explore);
        }
        std::uint16_t room = 0;
        return canDo(ctx, c, type, room) && room != 0 &&
               (freeTile(ctx, c, room) >= 0 || (type == kJobTorture && victimTile(ctx, c) >= 0)) && goToWork(ctx, c, type, room);
    };
    constexpr std::uint32_t kNoFallbackTraining = 0x200000;
    const std::uint64_t now = ctx.world.tick;
    c.life.idleNoWork = false;
    if (c.life.lastHappyPick == 0 || now >= c.life.lastHappyPick + 5 * kTicksPerSecond) {
        const std::int32_t roll = static_cast<std::int32_t>(ctx.world.rng.below(100));
        for (std::int32_t j = 0, from = 0; j < 3; from += std::max<std::int32_t>(s.happyJobs[j].chance, 0), ++j)
            if (roll >= from && roll <= from + s.happyJobs[j].chance && start(j)) { c.life.lastHappyPick = now; return true; }
        for (int j = 0; j < 3; ++j)
            if (start(j)) { c.life.lastHappyPick = now; return true; }
        c.life.idleNoWork = true;
        c.life.addAnger(Anger::NoWork, s.angerNoWork / 4);  // never cleared
    }
    return (!(s.flags & kNoFallbackTraining) && startJobOfType(ctx, c, kJobTrain)) || startJobOfType(ctx, c, kJobGamble);
}

void runWork(SystemContext& ctx) {
    World& w = ctx.world;
    const bool turnStart = beginsTurn(w.tick, ctx.balance.workPeriodTicks), secondStart = beginsSecond(w.tick);
    for (Player& p : w.players)
        if (p.id >= kFirstKeeper && p.researchTarget < 0 && turnStart) p.researchTarget = nextResearch(ctx, p.id);
    if (secondStart) runBooks(ctx);
    for (Creature& c : w.creatures) {
        if (!isRoomWork(c.job.kind)) continue;
        if (c.motion.activity == Activity::Walking || c.helpless(w.tick)) continue;
        const int cx = c.position.x / kTile, cy = c.position.y / kTile;
        const auto stop = [&] { c.job = Job{}; c.job.nextWork = w.tick; };
        const bool there = c.job.atSpot ? c.position.x == c.job.spot.x && c.position.y == c.job.spot.y : cy * w.width + cx == c.job.tile;
        if (!there) { stop(); continue; }
        // The original has no job clock (MINIMUM_JOB_DURATION_SECONDS is never read): work goes on until
        // a need or a mood takes the creature (systems/Needs.cpp, Creatures.cpp) or the work itself gives
        // out. NATIVE POLICY: Policy::jobSessionSeconds (0: none) ends a session after that long, for
        // mods; a creature on its own torture wheel keeps MINIMUM_JOB_DURATION_SECONDS (how the
        // original ends that one is not decoded).
        if (const std::int32_t session = c.job.kind == JobKind::Torture && !c.job.atSpot ? std::max(ctx.balance.minimumJobSeconds, 1)
                                                                                           : ctx.balance.policy.jobSessionSeconds;
            session > 0) {
            if (c.life.workUntil == 0) c.life.workUntil = w.tick + static_cast<std::uint64_t>(session) * kTicksPerSecond;
            if (w.tick >= c.life.workUntil) { stop(); continue; }
        }
        if (!turnStart) continue;
        const CreatureStats& s = ctx.statsOf(c);
        Player* p = w.player(c.owner);
        if (p == nullptr) { stop(); continue; }
        // Slapped: ~10% faster at everything for 25 s (CreatureLife::workingFaster); research also
        // INCREASED_WORK_RATE_PECENTAGE_FROM_SLAPPING % faster within INCREASED_WORK_RATE_DURATION_FROM_
        // SLAPPING_SECONDS of the slap (0x4C2DC0, 0x4C3200: only research reads them).
        // NATIVE, for mods: and by what one with a work aura near it adds (systems/Auras.cpp).
        const bool slapResearch = c.job.kind == JobKind::Research && c.life.slappedAt != 0 &&
                                  w.tick < c.life.slappedAt + std::uint64_t(std::max(ctx.balance.slapWorkSeconds, 0)) * kTicksPerSecond;
        const std::int32_t rate = 100 + (c.life.workingFaster(w.tick) ? kSlapWorkPercent : 0) +
                                  (slapResearch ? ctx.balance.slapWorkPercent : 0) + auraWorkPercent(ctx, c);
        const auto paced = [&](std::int32_t v) { return v * rate / 100; };
        // NATIVE POLICY (mods; off by default): the mood value of the happy-list entry for this job.
        if (secondStart && ctx.balance.policy.jobMoodScale != 0)
            for (const CreatureStats::Job& j : s.happyJobs)
                if (j.mood != 0 && j.chance > 0 && jobKindOf(j.type) == c.job.kind && (j.type == kJobGuard || c.job.kind != JobKind::Guard)) {
                    allAnger(c, -j.mood * ctx.balance.policy.jobMoodScale);
                    break;
                }
        if (c.job.kind == JobKind::Train) {
            if (c.level >= ctx.balance.trainingMaxLevel) { stop(); continue; }
            if (secondStart) {
                const std::int32_t cost = -ctx.balance.trainingGoldPerSecond;
                if (cost > 0 && (p->gold < cost || spendGold(ctx, c.owner, cost) < cost)) { stop(); continue; }
            }
            const std::int32_t threshold = s.expForNextLevel;
            addExperience(ctx, c, std::min(paced(s.trainingExpPerSecond / 4), std::max(threshold - c.life.experience, 0)));
        } else if (c.job.kind == JobKind::Research) {
            if (p->researchTarget < 0) { stop(); continue; }
            p->researchPoints += paced(s.researchPerSecond / 4);
            // One of its kind of the same keeper on a torture device (0x4F2300): once a second
            // (turns + INCREASED_WORK_RATE_PERCENTAGE_OF_PLAYERS_TORTURED_CREATURE_TYPES) x turns x a
            // turn's research / 100, as 0x4C2DC0 writes it ('+' for 'x': +29% at 4 turns and 25%).
            if (secondStart && std::any_of(w.creatures.begin(), w.creatures.end(), [&](const Creature& v) {
                    return v.definition == c.definition && v.owner == c.owner && v.captive.place == Creature::Captivity::Place::Torture &&
                           v.captive.jailer == c.owner;
                }))
                p->researchPoints += paced((4 + ctx.balance.variables.misc(data::Misc::INCREASED_WORK_RATE_PERCENTAGE_OF_PLAYERS_TORTURED_CREATURE_TYPES, 25)) *
                                           4 * (s.researchPerSecond / 4) / 100);
            finishResearch(ctx, *p);
        } else if (c.job.kind == JobKind::Manufacture) {
            if (!hasManufactureWork(ctx, c.owner)) { stop(); continue; }
            manufactureStep(ctx, *p, paced(s.manufacturePerSecond / 4));
        } else if (c.job.kind == JobKind::Pray) {
            if (secondStart) pray(ctx, c, *p);  // whole values once a second, not /4 a turn
        } else if (c.job.kind == JobKind::Gamble) {
            if (secondStart && !gamble(ctx, c, *p)) { stop(); continue; }
        } else if (c.job.kind == JobKind::Torture && c.job.atSpot) {
            // Whipping: the prisoner must still be there; a lash a second shows
            // on it (effect 237, 5 ticks into the lash).
            const bool held = std::any_of(w.creatures.begin(), w.creatures.end(), [&](const Creature& v) {
                return v.captive.place == Creature::Captivity::Place::Torture && (v.position.y / kTile) * w.width + v.position.x / kTile == c.job.tile;
            });
            if (!held) { stop(); continue; }
            // A lash every 1.5 s (action 63, its sound 207); 5 turns in, it lands (effect 237 on the victim).
            const std::uint64_t lash = (w.tick - std::min(w.tick, c.job.nextWork)) % 30;
            if (lash == 0) w.addSound(data::DefinitionKind::Creatures, c.definition, 207, c.position);
            if (lash == 25) w.addEffect(237, {c.job.faces.x, c.job.faces.y, kTile / 4}, c.owner);
        } else if (c.job.kind == JobKind::Torture) {
            // Its own wheel, once a second (StateGroup 0x47B590): the record's
            // torture health change (0 for a Mistress) and mood into Other
            // (kind 5, 0x478b80: 0 for a Mistress, -1000 the Unique one); never converts.
            if (secondStart) {
                const std::int32_t change = s.tortureHealthPerSecond;
                if (change < 0) hurtCreature(ctx, c, -change);
                else c.life.health = std::min(c.life.health + change, s.hp);
                c.life.addAnger(Anger::Other, s.tortureMoodPerSecond);
            }
        } else if (c.job.kind == JobKind::Guard) {
            // Guarding, a patrol now and then (0x462D00): 75 + rand(MAX_TIME_IN_GUARD_ROOM_BEFORE_WANDERING_TO_
            // GUARD_POST_SECONDS) turns on, to one of the Guard Posts whose nearest Guard Room is its own
            // (0x463190: from a random one on, the first it can reach); there it turns straight back to a
            // random tile of its room (0x4632A0) and waits 50 + rand(..) turns; none: 75 + rand(5) turns.
            const std::int32_t ri = w.tiles[std::size_t(c.job.tile)].roomIndex;
            const bool inRoom = ri >= 0 && ctx.balance.kindOf(w.rooms[std::size_t(ri)].definition) == ctx.balance.guardRoom && w.rooms[std::size_t(ri)].owner == c.owner;
            const std::uint32_t wander = std::uint32_t(std::max(ctx.balance.variables.misc(data::Misc::MAX_TIME_IN_GUARD_ROOM_BEFORE_WANDERING_TO_GUARD_POST_SECONDS, 60), 1));
            const auto nowTurn = ticksToTurns(w.tick, ctx.balance.workPeriodTicks);
            if (!inRoom) {  // at a post: back
                const std::int32_t home = c.guardHome >= 0 ? w.tiles[std::size_t(c.guardHome)].roomIndex : -1;
                c.patrolAtTurn = nowTurn + 50 + w.rng.below(wander);
                if (home < 0 || w.rooms[std::size_t(home)].tiles.empty()) { stop(); continue; }
                const Room& r = w.rooms[std::size_t(home)];
                if (!walkTo(ctx, c, JobKind::Guard, r.tiles[w.rng.below(std::uint32_t(r.tiles.size()))])) stop();
                else c.job.atSpot = false;  // to the tile, not the old spot
                continue;
            }
            c.guardHome = c.job.tile;
            if (c.patrolAtTurn == 0) { c.patrolAtTurn = nowTurn + 75 + w.rng.below(wander); continue; }
            if (nowTurn < c.patrolAtTurn) continue;
            std::vector<std::int32_t> posts;
            for (const Trap& t : w.traps) {
                const auto rule = ctx.balance.traps.find(static_cast<std::uint8_t>(t.definition));
                if (t.owner != c.owner || t.blueprint || rule == ctx.balance.traps.end() || !(rule->second.flags & 0x800u)) continue;
                std::int32_t nearest = -1;
                std::int64_t best = INT64_MAX;
                for (std::size_t k = 0; k < w.rooms.size(); ++k) {
                    const Room& g = w.rooms[k];
                    if (g.owner != c.owner || ctx.balance.kindOf(g.definition) != ctx.balance.guardRoom || g.tiles.empty()) continue;
                    const std::int64_t dx = g.tiles.front() % w.width - t.x, dy = g.tiles.front() / w.width - t.y, d = dx * dx + dy * dy;
                    if (d < best) { best = d; nearest = std::int32_t(k); }
                }
                if (nearest == ri) posts.push_back(t.y * w.width + t.x);
            }
            bool sent = false;
            for (std::size_t k = posts.empty() ? 0 : w.rng.below(std::uint32_t(posts.size())); k < posts.size() && !sent; ++k)
                sent = walkTo(ctx, c, JobKind::Guard, posts[k]);
            if (sent) c.job.atSpot = false;
            else c.patrolAtTurn = nowTurn + 75 + w.rng.below(5);

        }  // Guard: standing in the room is the job (combat answers intruders, systems/Combat.cpp)
    }
}

}  // namespace dk2::game
