// What happens to defeated creatures, as DKII-DX.exe runs it:
//   down      health below 1 (0x4b2ce0): a creature with Creatures.kwd flag
//             0x8000 falls for CREATURE_DYING_STATE_DURATION_SECONDS unless it
//             is in a prison or torture chamber or always dies (King Reginald,
//             Stone Knight, Lord of the Land, 0x48e110); damage is ignored
//             meanwhile and the countdown waits while it is carried; at the end
//             it dies. Others die at once.
//   bodies    a dead flag-0x8000 creature leaves a body (0x487f19) that rots
//             after DEAD_BODY_DIES_AFTER_SECONDS; rotting on a graveyard adds
//             its level-scaled decompose value to the room (0x4dd470); at
//             DECOMPOSE_VALUE_NEEDED_FOR_VAMPIRE a vampire rises for the owner
//             (0x4dd4fc) out of one of the graveyard's crypts (0x4DD820), the
//             excess lost.
//   prison    each prison holds its interior tiles + 1 (0x4e3f65); brought
//             in by an imp a captive gets up with a tenth of its health
//             (0x4e2c70); every 4 s a prisoner that eats loses
//             PRISON_MODIFY_CREATURE_HEALTH_PER_SECOND x 4 (0x47b7c0);
//             dying of it, a flag-0x8000 prisoner rises as the jailer's
//             skeleton while the jailer has fewer than its prisons'
//             capacity (0x4b31d9); a prison over its capacity (the hand can
//             overfill it, imps cannot) breaks by chance (count - capacity)
//             x OVERCROWDING_JAIL_BREAK_PERCENTAGE each time one more is
//             put in (0x4e5c4a): all its prisoners that stand are free.
//   graveyard holds a body per interior tile (0x4e3ef9); its keeper has at
//             most that many vampires (0x4ddca0); a vampire of level 2 or
//             more that dies while that cap allows comes back in the
//             graveyard (0x48fFC0; a level lower: inferred).
//   torture   once a second the victim's health changes by its record's
//             torture health (0x47b590); after its torture time an enemy
//             converts to the chamber's owner, or dies by
//             TORTURE_CHANCE_OF_DYING_WHEN_CONVERTED (0x47b65c).
//   workers   carry downed creatures (their own to their lair, enemies to
//             a prison with space) and bodies to a graveyard (jobs 13, 12).
//             They take what lies on their keeper's land.
//   start     a creature the level places with ACT_AS_DROPPED (Things flag
//             0x40, 0x50BDB1 -> state 0x4C, 0x46F1F0) in a Prison or Torture
//             Chamber is that room owner's captive - heroes' too (Alcatraz).
// NATIVE POLICY (not located in the exe): a downed creature brought to its
// lair gets up with 20% health (OpenKeeper); prisoners stand still; a jail
// break frees them where they stand (the original walks them out of the
// door, which the port's prisons do not have).
// The keeper's hand takes downed creatures from its own ground (its own
// to set down anywhere it may, enemies only into its prison or torture
// chamber); the countdown waits while it is held.
#include "dk2_game/systems/CreaturesSystems.h"
#include "dk2_game/systems/CombatSystems.h"
#include "dk2_game/systems/EconomySystems.h"
#include "dk2_game/systems/LevelSystems.h"
#include "dk2_game/systems/PlayerSystems.h"
#include "dk2_game/systems/RoomsSystems.h"
#include "dk2_game/RoomFurniture.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>

namespace dk2::game {
namespace {

constexpr std::uint32_t kLeavesBody = 0x8000, kVampire = 0x800000;
constexpr std::uint16_t kAlwaysDies[] = {21, 28, 29};
constexpr std::int32_t kRecoveredPercent = 20;  // policy, see above
constexpr std::int32_t kImprisonedPercent = 10;  // +HEALTH/10 (0x4e2c70)
constexpr std::uint16_t kRisenEffect = 0x138;    // a vampire out of the graveyard (0x4dd820)

const Room* roomAt(const World& w, int x, int y) {
    if (!w.inside(x, y) || w.tile(x, y).roomIndex < 0) return nullptr;
    return &w.rooms[static_cast<std::size_t>(w.tile(x, y).roomIndex)];
}

bool inRoomKind(const SystemContext& ctx, const Creature& c, std::uint16_t room) {
    const Room* r = roomAt(ctx.world, c.position.x / kTile, c.position.y / kTile);
    return r != nullptr && room != 0 && ctx.balance.isRoom(r->definition, room);
}

std::int32_t interiorTiles(const World& w, const Room& r) {
    std::int32_t n = 0;
    for (const std::int32_t t : r.tiles) n += interiorRoomTile(w, t);
    return n;
}

// One prison's cells: its interior tiles and one more once it has any (0x4e3f65).
std::int32_t cells(const World& w, const Room& r) {
    const std::int32_t n = interiorTiles(w, r);
    return n > 0 ? n + 1 : 0;
}

std::int32_t prisonCapacity(const SystemContext& ctx, PlayerId keeper) {
    std::int32_t n = 0;
    for (const Room& r : ctx.world.rooms)
        if (r.owner == keeper && ctx.balance.kindOf(r.definition) == ctx.balance.prisonRoom) n += cells(ctx.world, r);
    return n;
}

std::int32_t graveyardCapacity(const SystemContext& ctx, PlayerId keeper) {
    std::int32_t n = 0;
    for (const Room& r : ctx.world.rooms)
        if (r.owner == keeper && ctx.balance.kindOf(r.definition) == ctx.balance.graveyardRoom) n += interiorTiles(ctx.world, r);
    return n;
}

// The prisoners standing in room `index`.
std::int32_t prisonersIn(const World& w, std::int32_t index) {
    std::int32_t n = 0;
    for (const Creature& c : w.creatures)
        n += c.captive.place == Creature::Captivity::Place::Prison && c.carriedBy == 0 &&
             w.tile(c.position.x / kTile, c.position.y / kTile).roomIndex == index;
    return n;
}

std::int32_t vampires(const SystemContext& ctx, PlayerId keeper, EntityId except = 0) {
    std::int32_t n = 0;
    for (const Creature& c : ctx.world.creatures)
        n += c.owner == keeper && c.id != except && c.life.health > 0 && (ctx.statsOf(c).flags & kVampire);
    return n;
}

void calm(Creature& c) {
    c.job = Job{};
    c.motion.activity = Activity::Idle;
    c.motion.path.clear();
    c.motion.next = 0;
}

Creature* creatureById(World& w, EntityId id) {
    for (Creature& c : w.creatures) if (c.id == id) return &c;
    return nullptr;
}

void leaveBody(SystemContext& ctx, const Creature& c) {
    Body b;
    b.id = ctx.world.newId();
    b.creature = c.definition;
    b.level = c.level;
    b.position = c.position;
    b.rotsAt = ctx.world.tick + std::uint64_t(std::max(ctx.balance.bodySeconds, 1)) * kTicksPerSecond;
    ctx.world.bodies.push_back(b);
}

// A rotted body in a graveyard: its worth, and a vampire at the threshold.
void rotInGraveyard(SystemContext& ctx, const Body& b) {
    World& w = ctx.world;
    const int x = b.position.x / kTile, y = b.position.y / kTile;
    if (!w.inside(x, y) || w.tile(x, y).roomIndex < 0) return;
    Room& r = w.rooms[static_cast<std::size_t>(w.tile(x, y).roomIndex)];
    if (ctx.balance.kindOf(r.definition) != ctx.balance.graveyardRoom || r.owner < kFirstKeeper) return;
    r.decomposed += ctx.stats.of(b.creature, b.level).decomposeValue;
    if (r.decomposed < ctx.balance.vampireDecompose || ctx.balance.graveyardCreature == 0) return;
    // The cap (0x4ddca0): the keeper's living creatures with record flag
    // 0x800000 (vampires) under its graveyards' interior tiles; full, the worth is kept.
    if (vampires(ctx, r.owner) >= graveyardCapacity(ctx, r.owner)) {
        w.addNotice(r.owner, PlayerMessage::kRoomFull, r.definition);
        return;
    }
    r.decomposed = 0;
    // It rises from a crypt of the room (0x4DD820), with none from a random tile of it (0x4E4D90).
    // The original draws rand(crypts) but its loop then takes every crypt past that count, so it
    // is always the last of the room's list - the first crypt placed. NATIVE POLICY (bug fix,
    // [policy] fix_vampire_crypt, 0 the original): the crypt drawn.
    std::vector<std::int32_t> crypts;
    if (const data::Definition* def = ctx.defs.rooms().find(r.definition))
        for (const RoomObject& o : roomObjects(w, ctx.rules, *def, r))
            if (o.object == ctx.balance.ids.graveyardCrypt) crypts.push_back(o.tile);
    std::int32_t from = y * w.width + x;
    if (!crypts.empty()) {
        const std::uint32_t drawn = w.rng.below(std::uint32_t(crypts.size()));
        from = crypts[ctx.balance.policy.fixVampireCrypt != 0 ? drawn : 0];
    } else if (!r.tiles.empty()) {
        from = r.tiles[w.rng.below(std::uint32_t(r.tiles.size()))];
    }
    w.spawnCreature(ctx.balance.graveyardCreature, r.owner, 1, from % w.width, from / w.width);
    w.addEffect(kRisenEffect, World::tileCenter(from % w.width, from / w.width), r.owner);
    w.addNotice(r.owner, PlayerMessage::kVampireRisen, r.definition);
}

// Prisoners pass the time (0x473350): now and then over to a skull, bone or lavatory of
// their cell, or a few steps about it. NATIVE POLICY: every 4 s, half of them; the
// playing with the junk is a walk to it, facing it (its animation is not traced).
void prisonersIdle(SystemContext& ctx) {
    World& w = ctx.world;
    for (Creature& c : w.creatures) {
        if (c.captive.place != Creature::Captivity::Place::Prison || c.down(w.tick) || c.carriedBy != 0 ||
            c.motion.activity == Activity::Walking || w.rng.below(2) != 0)
            continue;
        const std::int32_t ri = w.tile(c.position.x / kTile, c.position.y / kTile).roomIndex;
        if (ri < 0) continue;
        const Room& r = w.rooms[std::size_t(ri)];
        const data::Definition* def = ctx.defs.rooms().find(r.definition);
        if (def == nullptr) continue;
        std::vector<RoomObject> junk;
        for (const RoomObject& o : roomObjects(w, ctx.rules, *def, r)) if (o.object == 49 || o.object == 50 || o.object == 51) junk.push_back(o);
        if (junk.empty()) continue;
        const RoomObject& o = junk[w.rng.below(std::uint32_t(junk.size()))];
        if (walkTo(ctx, c, JobKind::Explore, o.tile)) c.job.faces = {std::int32_t(o.x * kTile), std::int32_t(o.y * kTile), 0};
    }
}

void prisonTick(SystemContext& ctx) {
    World& w = ctx.world;
    if (!beginsSecond(w.tick, 4)) return;
    prisonersIdle(ctx);
    std::vector<EntityId> risen;  // became skeletons: gone without a body
    for (Creature& c : w.creatures) {
        if (c.captive.place != Creature::Captivity::Place::Prison || ctx.statsOf(c).hungerFill == 0) continue;
        c.life.health += ctx.balance.prisonHealthPerSecond * 4;
        // And grows angry: variable 78 every 4 s, general anger (0x478b80(0, var 78, 9) in 0x47b7c0).
        c.life.addAnger(Anger::General, ctx.balance.variables.misc(data::Misc::MODIFY_ANGER_IN_COMPANY_OF_HATED_CREATURES_PER_SECOND, 150));
        if (c.life.health >= 1) continue;
        // Starved: a skeleton for the jailer while its prisons have room.
        std::int32_t skeletons = 0;
        for (const Creature& o : w.creatures) skeletons += o.owner == c.captive.jailer && o.definition == ctx.balance.prisonCreature;
        if ((ctx.statsOf(c).flags & kLeavesBody) && ctx.balance.prisonCreature != 0 &&
            skeletons < prisonCapacity(ctx, c.captive.jailer)) {
            risen.push_back(c.id);
        }
    }
    for (const EntityId id : risen) {
        const Creature* c = creatureById(w, id);
        const PlayerId jailer = c->captive.jailer;
        const int x = c->position.x / kTile, y = c->position.y / kTile;
        const std::int32_t ri = w.tile(x, y).roomIndex;
        w.creatures.erase(w.creatures.begin() + (c - w.creatures.data()));
        Creature& skeleton = w.spawnCreature(ctx.balance.prisonCreature, jailer, 1, x, y);
        w.addNotice(jailer, PlayerMessage::kSkeletonRisen, ctx.balance.prisonRoom);
        // It walks out through the prison's door, opening and shutting it (states 0x7B-0x7D, 0x473DF0..).
        if (ri >= 0)
            if (const data::Definition* def = ctx.defs.rooms().find(w.rooms[std::size_t(ri)].definition))
                for (const RoomObject& o : roomObjects(w, ctx.rules, *def, w.rooms[std::size_t(ri)]))
                    if (o.object == 109) { walkTo(ctx, skeleton, JobKind::Explore, o.tile); break; }
    }
}

}  // namespace

// What a creature dying under torture gives away (Tourture_cpp 0x4F2370): one piece, drawn at
// random from those the torturer does not know yet, by the victim's job class - 0: dungeon value
// (3), traps (7); 1: maximum mana (4), research (9); 2: creatures (5), training (8); 3: none - and
// happiness (10), plus always the map (11): the victim keeper's first room the torturer has not
// seen, 3x3 round each of its tiles - or, none left, its first creature on ground the torturer has not
// seen shows the tiles round it for its next 16 looks. A hero tells the map only. The torturer is told.
void interrogate(SystemContext& ctx, const Creature& victim, PlayerId torturer) {
    World& w = ctx.world;
    if (torturer >= w.knows.size() || victim.owner >= w.knows.size()) return;
    std::vector<int> pieces;
    if (!victim.hero && victim.owner >= kFirstKeeper) {
        static constexpr int kByClass[3][2] = {{3, 7}, {4, 9}, {5, 8}};
        const std::uint8_t cls = ctx.statsOf(victim).jobClass;
        if (cls < 3) for (const int i : kByClass[cls]) pieces.push_back(i);
        pieces.push_back(10);
    }
    std::uint16_t& known = w.knows[torturer][victim.owner];
    pieces.erase(std::remove_if(pieces.begin(), pieces.end(), [&](int i) { return (known >> i) & 1u; }), pieces.end());
    pieces.push_back(11);
    const int piece = pieces[w.rng.below(std::uint32_t(pieces.size()))];
    w.addNotice(torturer, PlayerMessage::kInterrogated);
    if (piece != 11) {
        known |= std::uint16_t(1u << piece);
        w.addNotice(torturer, PlayerMessage::kKeeperInfoDivulged, victim.owner);
        return;
    }
    w.addNotice(torturer, PlayerMessage::kMapDivulged, victim.owner);
    if (victim.owner < kFirstKeeper || w.explored.size() != w.tiles.size()) return;
    for (const Room& r : w.rooms) {
        if (r.owner != victim.owner || r.tiles.empty()) continue;
        if (w.explored[std::size_t(r.tiles.front())] >> torturer & 1u) continue;
        for (const std::int32_t t : r.tiles)
            for (int dy = -1; dy <= 1; ++dy)
                for (int dx = -1; dx <= 1; ++dx)
                    if (w.inside(t % w.width + dx, t / w.width + dy))
                        w.explored[std::size_t((t / w.width + dy) * w.width + t % w.width + dx)] |= std::uint8_t(1u << torturer);
        return;
    }
    for (Creature& c : w.creatures)
        if (c.owner == victim.owner && c.id != victim.id && (c.life.health > 0 || !c.life.healthSet) &&
            !(w.explored[std::size_t((c.position.y / kTile) * w.width + c.position.x / kTile)] >> torturer & 1u)) {
            c.life.shownTo = std::uint8_t(torturer);
            c.life.shownLooks = 16;
            return;
        }
}

namespace {

// Prison doors (0x4E2940 / 0x4E29E0 / 0x4E2AC0): an imp of its keeper on the door's tile or the one
// inside it opens the door (inside, it draws the bolt too); the door shuts 2 s after the last.
void prisonDoors(SystemContext& ctx) {
    World& w = ctx.world;
    for (Room& r : w.rooms) {
        if (ctx.balance.kindOf(r.definition) != ctx.balance.prisonRoom) continue;
        const data::Definition* def = ctx.defs.rooms().find(r.definition);
        std::int32_t door = -1;
        for (const RoomObject& o : def ? roomObjects(w, ctx.rules, *def, r) : std::vector<RoomObject>{}) if (o.object == 109) door = o.tile;
        if (door < 0) continue;
        const std::int32_t inside = door + w.width;
        for (const Creature& c : w.creatures) {
            // Its keeper's imps, and prisoners walking out (state 0x79 draws the bar and opens it itself), and
            // a starved prisoner's skeleton on its way out (0x7B-0x7D).
            const bool leaving = (c.owner != r.owner && c.captive.place == Creature::Captivity::Place::None && c.carriedBy == 0) ||
                                 (c.owner == r.owner && c.definition == ctx.balance.prisonCreature && c.job.kind == JobKind::Explore);
            if (!leaving && (c.owner != r.owner || !isWorker(ctx, c))) continue;
            const std::int32_t t = (c.position.y / kTile) * w.width + c.position.x / kTile;
            if (t != door && t != inside) continue;
            const Fixed3 at = World::tileCenter(door % w.width, door / w.width);
            if (leaving) r.open = true;
            if (t == inside && !r.open) {
                r.open = true;
                w.addNotice(r.owner, PlayerMessage::kPrisonOpened, r.definition);
                w.addSound(data::DefinitionKind::Rooms, r.definition, 234, at);  // unlocked (0xEA)
            }
            if (!r.open) continue;
            if (!r.doorOpen()) { r.doorOpenedAt = w.tick; w.addSound(data::DefinitionKind::Rooms, r.definition, 231, at); }  // 0xE7
            r.doorImpAt = w.tick;
        }
        if (r.doorOpen() && w.tick > r.doorImpAt + 2 * kTicksPerSecond) {
            r.doorClosedAt = w.tick;
            w.addSound(data::DefinitionKind::Rooms, r.definition, 232, World::tileCenter(door % w.width, door / w.width));  // 0xE8
        }
    }
}

// On its device (0x484590 / 0x499300): an electric chair switches on every 6 s for 3 s (the chair's
// 251, the victim's 342); a wall wheel dips its victim head down into the coals or water under it -
// while its roll is in [0x3A0, 0x45F], once a second, the trough's effect (274 coals, 279 water) and
// the victim's cry (795 / 796).
void onDevices(SystemContext& ctx) {
    World& w = ctx.world;
    constexpr float kUnit = 3.14159265f / 1024.0f;
    for (Creature& c : w.creatures) {
        if (c.captive.place != Creature::Captivity::Place::Torture || c.captive.device == 0) continue;
        const std::uint64_t on = w.tick - std::min(w.tick, c.captive.since);
        if (c.captive.device == 61 && on > 0 && on % (6 * kTicksPerSecond) == 0) {
            w.addSound(data::DefinitionKind::Objects, 61, 251, c.position);
            w.addSound(data::DefinitionKind::Creatures, c.definition, 342, c.position);
        }
        if (c.captive.trough != 0 && beginsSecond(w.tick)) {
            const std::int64_t units = std::int64_t(std::lround(c.captive.roll * (double(w.tick) / kTicksPerSecond) / kUnit)) & 0x7FF;
            if (units >= 0x3A0 && units <= 0x45F) {
                const bool coals = c.captive.trough == 62;
                w.addEffect(coals ? 274 : 279, {c.position.x, c.position.y, 0}, c.captive.jailer);
                w.addSound(data::DefinitionKind::Creatures, c.definition, coals ? 795 : 796, c.position);
            }
        }
    }
}

void tortureTick(SystemContext& ctx) {
    World& w = ctx.world;
    if (beginsTurn(w.tick)) prisonDoors(ctx);
    onDevices(ctx);
    // The chambers drip and buzz (0x4F1D60): Drip (90) every rnd(4 s) and Flies (52) every rnd(32 s) of
    // turns at a random point of the room. ponytail: a chance each turn with the same mean gap.
    if (beginsTurn(w.tick))
        for (const Room& r : w.rooms) {
            if (ctx.balance.kindOf(r.definition) != ctx.balance.tortureRoom || r.tiles.empty()) continue;
            for (const auto& [effect, turns] : {std::pair<std::uint16_t, std::uint32_t>{90, 8}, {52, 64}}) {
                if (w.rng.below(turns) != 0) continue;
                const std::int32_t t = r.tiles[w.rng.below(std::uint32_t(r.tiles.size()))];
                w.addEffect(effect, {std::int32_t((t % w.width) * kTile + w.rng.below(kTile)), std::int32_t((t / w.width) * kTile + w.rng.below(kTile)), 0}, r.owner);
            }
        }
    if (!beginsSecond(w.tick)) return;
    std::vector<std::pair<std::uint16_t, std::int32_t>> respawned;  // turned toolbox heroes to replace
    for (Creature& c : w.creatures) {
        if (c.captive.place != Creature::Captivity::Place::Torture) continue;
        const CreatureStats& s = ctx.statsOf(c);
        if (c.captive.tortureTicks == 0) raiseCreatureEvent(w, c, std::uint8_t(data::TriggerCondition::CreatureTortured));  // a session begins
        if (c.captive.jailer != c.owner && c.captive.tortureTicks % (30 * kTicksPerSecond) == 0)
            w.addNotice(c.owner, PlayerMessage::kBeingTortured, c.definition);
        c.captive.tortureTicks += kTicksPerSecond;
        hurtCreature(ctx, c, -s.tortureHealthPerSecond);
        if (c.life.health < 1 && c.captive.jailer != c.owner) interrogate(ctx, c, c.captive.jailer);  // talked before dying
        if (c.life.health >= 1 && c.captive.jailer == c.owner) c.life.addAnger(Anger::Other, s.tortureMoodPerSecond);  // its own: the record's mood into Other (0x47B590)
        if (c.life.health < 1 || c.captive.jailer == c.owner) continue;
        if (c.captive.tortureTicks <= std::uint64_t(std::max(s.tortureSecondsToConvert, 0)) * kTicksPerSecond) continue;
        c.captive.tortureTicks = 0;
        if (static_cast<std::int32_t>(w.rng.below(100)) < ctx.balance.tortureDeathPercent) {
            c.life.health = 0;
            c.life.unconsciousUntil = 0;
            continue;
        }
        raiseCreatureEvent(w, c, std::uint8_t(data::TriggerCondition::CreatureConverted));  // 0x4F288E
        w.addNotice(c.owner, PlayerMessage::kCreatureLostToTorture);
        w.addNotice(c.captive.jailer, PlayerMessage::kCreatureConverted);
        if (Player* j = w.player(c.captive.jailer)) ++j->creaturesConverted;  // 0x4F2800
        if (c.toolbox && c.home >= 0) respawned.push_back({c.definition, c.home});  // a fresh one in the toolbox (0x48D050)
        c.toolbox = false;
        c.owner = c.captive.jailer;  // converted: the chamber's keeper's, its mood new (0x4F2800, 0x486E20)
        for (std::int32_t& anger : c.life.anger) anger = 0;
        c.hero = false;
        c.captive = {};
        calm(c);
    }
    // NATIVE POLICY: one fresh hero at level v + 1 (the original makes two, 0x48D050).
    for (const auto& [type, home] : respawned) respawnToolboxHero(ctx, type, home, w.toolboxLevel + 1);
}

// One more was put into prison room `index` (0x4e5c4a).
void jailBreak(SystemContext& ctx, std::int32_t index) {
    World& w = ctx.world;
    if (index < 0) return;
    const Room& r = w.rooms[std::size_t(index)];
    const std::int32_t extra = prisonersIn(w, index) - cells(w, r);
    if (extra <= 0) return;
    w.addNotice(r.owner, PlayerMessage::kRoomFull, r.definition);
    if (static_cast<std::int32_t>(w.rng.below(100)) >= extra * ctx.balance.jailBreakPercent) return;
    releasePrisoners(ctx, index, true, 0);
}


// A cell of the keeper's prisons that have room (0x468010), nearest first:
// an interior tile nobody stands on, else any of that room's.
std::int32_t freePrisonTile(const SystemContext& ctx, PlayerId keeper, int fromX, int fromY) {
    const World& w = ctx.world;
    std::int32_t best = -1;
    int bestD = 1 << 30;
    for (std::size_t i = 0; i < w.rooms.size(); ++i) {
        const Room& r = w.rooms[i];
        if (r.owner != keeper || ctx.balance.kindOf(r.definition) != ctx.balance.prisonRoom || !r.open || prisonersIn(w, std::int32_t(i)) >= cells(w, r)) continue;  // a closed prison takes no captive (0x4C6610)
        for (const std::int32_t t : r.tiles) {
            const bool taken = std::any_of(w.creatures.begin(), w.creatures.end(), [&](const Creature& c) {
                return c.captive.place != Creature::Captivity::Place::None && (c.position.y / kTile) * w.width + c.position.x / kTile == t;
            });
            const int d = std::abs(t % w.width - fromX) + std::abs(t / w.width - fromY) + (interiorRoomTile(w, t) ? 0 : 1000);
            if (!taken && d < bestD) { bestD = d; best = t; }
        }
    }
    return best;
}

// A grave of the keeper's graveyards: an interior tile with no body on it.
std::int32_t freeGraveyardTile(const SystemContext& ctx, PlayerId keeper, int fromX, int fromY, const Creature* carrier = nullptr) {
    const World& w = ctx.world;
    std::int32_t best = -1;
    int bestD = 1 << 30;
    std::int64_t bestRoom = INT64_MAX;
    for (const Room& r : w.rooms) {
        if (r.owner != keeper || ctx.balance.kindOf(r.definition) != ctx.balance.graveyardRoom || r.tiles.empty()) continue;
        const int anchor = carrier ? deliveryRoomAnchor(ctx, r) : 0;
        if (anchor < 0) continue;
        const auto distance = carrier ? distanceSquaredQ12(carrier->position, World::tileCenter(anchor % w.width, anchor / w.width)) : 0;
        if (carrier && (distance >= bestRoom || !canCarryTo(ctx, *carrier, anchor))) continue;
        for (const std::int32_t t : r.tiles) {
            if (!interiorRoomTile(w, t)) continue;
            const bool taken = std::any_of(w.bodies.begin(), w.bodies.end(), [&](const Body& b) {
                return b.carriedBy == 0 && (b.position.y / kTile) * w.width + b.position.x / kTile == t;
            });
            const int d = std::abs(t % w.width - fromX) + std::abs(t / w.width - fromY);
            if (taken || (distance == bestRoom && d >= bestD)) continue;
            if (std::any_of(w.creatures.begin(), w.creatures.end(), [&](const Creature& other) {
                    return other.owner == keeper && other.job.kind == JobKind::DeliverBody && other.job.tile == t;
                }))
                continue;
            if (!carrier || canCarryTo(ctx, *carrier, t)) {
                bestRoom = distance;
                bestD = d;
                best = t;
            }
        }
    }
    return best;
}

// Whether the keeper has a room of this kind at all: what to tell it when one has no space.
bool hasRoom(const World& w, PlayerId keeper, std::uint16_t definition) {
    return std::any_of(w.rooms.begin(), w.rooms.end(), [&](const Room& r) { return r.owner == keeper && r.definition == definition; });
}

// An own lair tile with no bed on it, for a downed creature of the keeper's that has no lair (0x46D810); in the
// room kind its lairs are in (lairRoomOf, for mods).
std::int32_t spareLairTile(const SystemContext& ctx, PlayerId keeper, std::uint16_t kind) {
    const World& w = ctx.world;
    for (const Room& r : w.rooms) {
        if (r.owner != keeper || ctx.balance.kindOf(r.definition) != kind) continue;
        for (const std::int32_t t : r.tiles)
            if (std::none_of(w.creatures.begin(), w.creatures.end(), [&](const Creature& c) { return c.life.lairTile == t; })) return t;
    }
    return -1;
}

}  // namespace

std::int32_t prisonAhead(const World& w, const Balance& b, const Creature& c) {
    const int cx = c.position.x / kTile, cy = c.position.y / kTile;
    const int ax = (c.position.x + std::int32_t(std::lround(det::cos(double(c.motion.heading)) * kTile))) / kTile,
              ay = (c.position.y + std::int32_t(std::lround(det::sin(double(c.motion.heading)) * kTile))) / kTile;
    for (const auto& [x, y] : {std::pair{ax, ay}, {cx, cy}}) {
        if (!w.inside(x, y)) continue;
        const std::int32_t ri = w.tile(x, y).roomIndex;
        if (ri < 0 || b.kindOf(w.rooms[std::size_t(ri)].definition) != b.prisonRoom) continue;
        for (const Creature& o : w.creatures)
            if (o.captive.place == Creature::Captivity::Place::Prison && w.tile(o.position.x / kTile, o.position.y / kTile).roomIndex == ri) return ri;
    }
    return -1;
}

// A rescuer (Things flag 0x20, "free friends on jail break"; 0x4E86C9 from the creature tick 0x48A858):
// standing in an enemy prison that holds its allies it goes to the door (state 0x7A, 0x473C60), opens it
// and lets its own side's prisoners out (0x4E2E70 with its owner); then on its way. Once a turn.
void rescuers(SystemContext& ctx) {
    World& w = ctx.world;
    if (!beginsTurn(w.tick, ctx.balance.workPeriodTicks)) return;
    for (Creature& c : w.creatures) {
        if (!(c.heroFlags & 0x20) || c.life.health < 1 || c.down(w.tick) || c.carriedBy != 0 ||
            c.captive.place != Creature::Captivity::Place::None || c.motion.activity == Activity::Walking)
            continue;
        const int x = c.position.x / kTile, y = c.position.y / kTile;
        const std::int32_t ri = w.tile(x, y).roomIndex;
        if (ri < 0) continue;
        const Room& r = w.rooms[std::size_t(ri)];
        if (ctx.balance.kindOf(r.definition) != ctx.balance.prisonRoom || allied(w, r.owner, c.owner) || r.owner == kNeutralPlayer) continue;
        const bool friends = std::any_of(w.creatures.begin(), w.creatures.end(), [&](const Creature& o) {
            return o.captive.place == Creature::Captivity::Place::Prison && o.owner == c.owner && o.carriedBy == 0 &&
                   w.tile(o.position.x / kTile, o.position.y / kTile).roomIndex == ri;
        });
        if (!friends) continue;
        std::int32_t door = -1;
        if (const data::Definition* def = ctx.defs.rooms().find(r.definition))
            for (const RoomObject& o : roomObjects(w, ctx.rules, *def, r)) if (o.object == 109) door = o.tile;
        const std::int32_t at = y * w.width + x;
        if (door < 0 || at == door || at == door + w.width) releasePrisoners(ctx, ri, true, c.owner);
        else walkTo(ctx, c, c.hero ? JobKind::HeroMove : JobKind::Explore, door);
    }
}

// Out they go (0x4E2E70): every prisoner in the room (`only`: just that keeper's creatures) walks out
// through the door, drawing its bar and opening it (state 0x79, 0x4739E0; prisonDoors), then wanders
// on (0x57) - its own keeper's still, at the health it had. `notify`: the jailer hears of each (0x42).
void releasePrisoners(SystemContext& ctx, std::int32_t index, bool notify, PlayerId only) {
    World& w = ctx.world;
    if (index < 0) return;
    const Room& r = w.rooms[std::size_t(index)];
    std::int32_t door = -1;
    if (const data::Definition* def = ctx.defs.rooms().find(r.definition))
        for (const RoomObject& o : roomObjects(w, ctx.rules, *def, r)) if (o.object == 109) door = o.tile;
    const PlayerId jailer = r.owner;
    for (Creature& c : w.creatures) {
        if (c.captive.place != Creature::Captivity::Place::Prison || c.down(w.tick) || c.carriedBy != 0 ||
            w.tile(c.position.x / kTile, c.position.y / kTile).roomIndex != index || (only != 0 && c.owner != only))
            continue;
        c.captive = {};
        calm(c);
        if (door >= 0) walkTo(ctx, c, c.hero ? JobKind::HeroMove : JobKind::Explore, door);
        if (notify) w.addNotice(jailer, PlayerMessage::kJailBreak, r.definition, r.tiles.empty() ? -1 : r.tiles.front());
    }
}

void stun(SystemContext& ctx, Creature& c) {
    World& w = ctx.world;
    const std::uint64_t length = std::uint64_t(std::max(ctx.statsOf(c).stunX4096, 0)) * kTicksPerSecond / 4096;
    c.fight.castSlot = -1;  // a spell on its way is lost, and its job (state 0xFF)
    raiseCreatureEvent(w, c, std::uint8_t(data::TriggerCondition::CreatureStunned));  // condition 15
    c.job = Job{};
    c.motion.path.clear();
    c.motion.activity = Activity::Idle;
    if (length == 0) return;  // [the original still plays the fall and the getting up]
    c.life.stunnedSince = w.tick;
    c.life.stunnedUntil = w.tick + length;
    w.addEffect(0x65, {c.position.x, c.position.y, kTile}, c.owner);
}

void hurtCreature(SystemContext& ctx, Creature& c, std::int32_t damage, PlayerId by) {
    World& w = ctx.world;
    if (c.down(w.tick) || c.life.health < 1) return;  // down: damage is ignored (0x4b2ce0)
    const auto byNonWorker = [&] {  // 0x45EC10: one of its attackers is not an Imp
        for (const Creature& a : w.creatures)
            if (a.id == c.fight.struckBy) return a.definition != ctx.balance.workerCreature;
        return c.fight.struckBy == 0;  // a trap or a spell
    };
    if (damage > 0 && c.stunned(w.tick) && byNonWorker()) {  // hit while stunned: it lasts longer (0x481360)
        const std::uint64_t full = c.life.stunnedUntil - c.life.stunnedSince, left = c.life.stunnedUntil - w.tick;
        const std::uint64_t more = left * std::uint64_t(ctx.balance.variables.misc(data::Misc::STUN_TIME_PERCENTAGE_INCREASE_WHEN_HIT, 25)) / 100;
        c.life.stunnedUntil = left + more > full ? w.tick + full : c.life.stunnedUntil + more;
    }
    if (damage > 0) {
        if (by != 0) c.lastHitBy = by;
        raiseCreatureEvent(w, c, std::uint8_t(data::TriggerCondition::CreatureAttacked));  // 0x45A5DB
    }
    if (damage > 0) {  // the defender's side (0x4b2ce0): out of 128
        if (w.tick < c.effects.invulnerableUntil) return;
        if (ctx.statsOf(c).flags & creature_flag::kHornedReaper) return;  // the Horned Reaper takes no harm at all
        std::int32_t k = c.frozen(w.tick) ? 160 : 128;
        if (c.stunned(w.tick)) k += 128;  // stunned: double (0x4B2EA9)
        if (w.tick < c.effects.armourUntil || c.possessed) k -= 64;
        k -= 8 * cryptPower(ctx, c.owner, CryptPower::Armour);  // 0x4B2E95
        if (c.pitTile >= 0) k += ctx.balance.pitDamagePercent * 128 / 100 - 128;  // a pit fighter (0x4B2ED4)
        k = std::max(k, 0);
        damage = damage * k >> 7;
    }
    c.life.health -= damage;
    if (c.life.health >= 1) return;
    const CreatureStats& s = ctx.statsOf(c);
    const bool alwaysDies = std::find(std::begin(kAlwaysDies), std::end(kAlwaysDies), c.definition) != std::end(kAlwaysDies);
    const bool held = inRoomKind(ctx, c, ctx.balance.prisonRoom) || inRoomKind(ctx, c, ctx.balance.tortureRoom);
    c.life.unconsciousUntil =
        (s.flags & kLeavesBody) && !alwaysDies && !held
            ? w.tick + std::uint64_t(std::max(ctx.balance.dyingSeconds, 1)) * kTicksPerSecond
            : 0;
    c.life.downSince = w.tick;
    // 0x460FE0: combat ends with a victory gesture if there is no new enemy.
    // Native combat can still replace this job on its next target search.
    if (c.pitTile < 0 && damage > 0 && c.fight.struckAt == w.tick) {
        for (Creature& victor : w.creatures) {
            if (victor.id != c.fight.struckBy || victor.owner != by || !canFight(victor, w.tick) ||
                victor.job.kind != JobKind::Fight || victor.job.target != c.id) continue;
            std::int32_t tile = -1;
            if ((ctx.statsOf(victor).flags & 0x100000) != 0) {
                std::int64_t nearest = 2LL * kTile * kTile;
                for (const Creature& audience : w.creatures) {
                    if (audience.owner != kNeutralPlayer || audience.life.health < 1 || audience.carriedBy != 0 ||
                        audience.captive.place != Creature::Captivity::Place::None) continue;
                    const std::int64_t dx = audience.position.x - victor.position.x, dy = audience.position.y - victor.position.y;
                    if (const auto d = dx * dx + dy * dy; d < nearest) {
                        nearest = d;
                        tile = (audience.position.y / kTile) * w.width + audience.position.x / kTile;
                        victor.job.faces = audience.position;
                    }
                }
                if (tile < 0 || !ctx.paths.find(w, victor.position.x / kTile, victor.position.y / kTile, tile % w.width,
                                                 tile / w.width, victor.owner, victor.motion.path, 400, ctx.statsOf(victor).flags)) break;
            }
            const Fixed3 faces = victor.job.faces;
            victor.job = Job{JobKind::Celebrate, tile, -1, 0};
            victor.job.faces = faces;
            victor.motion.activity = tile >= 0 ? Activity::Walking : Activity::Idle;
            victor.motion.next = 0;
            if (tile < 0) victor.motion.path.clear();
            break;
        }
    }
    if (c.life.unconsciousUntil != 0) raiseCreatureEvent(w, c, std::uint8_t(data::TriggerCondition::CreatureDying));  // 0x48B84A
    calm(c);
}

void resolveDeaths(SystemContext& ctx) {
    World& w = ctx.world;
    std::vector<EntityId> dead;
    for (Creature& c : w.creatures) {
        if (!c.life.healthSet || c.life.health >= 1 || c.down(w.tick)) continue;
        // A vampire of level 2 or more does not die while its keeper's
        // graveyards have a place for it: it is back there (0x48FFC0; one
        // level lower and whole: inferred).
        if ((ctx.statsOf(c).flags & kVampire) && c.level > 1 && c.captive.place == Creature::Captivity::Place::None &&
            !inRoomKind(ctx, c, ctx.balance.templeRoom) && vampires(ctx, c.owner, c.id) < graveyardCapacity(ctx, c.owner)) {
            const std::int32_t grave = freeGraveyardTile(ctx, c.owner, c.position.x / kTile, c.position.y / kTile);
            if (grave >= 0) {
                --c.level;
                c.life.health = ctx.statsOf(c).hp;
                c.life.unconsciousUntil = 0;
                c.position = c.previous = World::tileCenter(grave % w.width, grave / w.width);
                calm(c);
                w.addEffect(kRisenEffect, c.position, c.owner);
                continue;
            }
        }
        dead.push_back(c.id);
    }
    if (dead.empty()) return;
    std::vector<std::pair<std::uint16_t, std::int32_t>> toolbox;  // toolbox heroes to come back: type, home tile
    for (const EntityId id : dead) {
        const Creature* c = creatureById(w, id);
        if (c->toolbox && c->home >= 0) toolbox.push_back({c->definition, c->home});
        if (ctx.statsOf(*c).flags & kLeavesBody) leaveBody(ctx, *c);
        // The gold it held - its wages, its winnings, an imp's haul, a thief's loot - spills about its tile,
        // nobody's: 1 pile under 1000, 2 under 3000, else 3, of an equal share each (0x48F930; the rest is lost).
        if (const std::int32_t gold = c->goldCarried; gold > 0) {
            const int piles = gold < 1000 ? 1 : gold < 3000 ? 2 : 3;
            const int tx = c->position.x / kTile, ty = c->position.y / kTile;
            for (int k = 0; k < piles; ++k)
                dropGoldPile(ctx, {tx * kTile + std::int32_t(w.rng.below(kTile)), ty * kTile + std::int32_t(w.rng.below(kTile)), 0},
                             gold / piles, kNeutralPlayer);
        }
        w.addEffect(ctx.statsOf(*c).deathEffect, c->position, c->owner);
        raiseCreatureEvent(w, *c, std::uint8_t(data::TriggerCondition::CreatureKilled));  // creature _reset 0x487CF5
        w.addSound(data::DefinitionKind::Creatures, c->definition, SoundEvent::Die, c->position);
        if (Player* p = w.player(c->owner)) ++p->creaturesLost;
        if (Player* k = w.player(c->lastHitBy); k != nullptr && c->lastHitBy != c->owner) {
            ++k->creaturesKilled;
            if (c->hero || c->owner == kGoodPlayer) ++k->heroesDestroyed;  // 0x487C70
        }
        if (c->owner == kGoodPlayer && w.script.petDungeon) {  // a hero down: HERO_KILLED (0x488303)
            ++w.script.heroesKilled;
            petScore(ctx, data::Misc::MPD_SCORE_HERO_KILLED);
        }
    }
    w.creatures.erase(std::remove_if(w.creatures.begin(), w.creatures.end(),
                                     [&](const Creature& c) { return std::find(dead.begin(), dead.end(), c.id) != dead.end(); }),
                      w.creatures.end());
    for (const auto& [type, home] : toolbox) respawnToolboxHero(ctx, type, home, std::max(1, w.toolboxLevel));  // 0x487CFA: v - 1 level-ups
}

// A new toolbox hero of `type` at its home tile in the Hero Lair, at `level` (0x487CFA, 0x48D050).
void respawnToolboxHero(SystemContext& ctx, std::uint16_t type, std::int32_t home, int level) {
    World& w = ctx.world;
    Creature& n = w.spawnCreature(type, kGoodPlayer, std::clamp(level, 1, 10), home % w.width, home / w.width);
    n.hero = true;
    n.toolbox = true;
    n.home = home;
    n.objective = 19;
    n.life.health = ctx.statsOf(n).hp;
}

void runDefeated(SystemContext& ctx) {
    World& w = ctx.world;
    // A prisoner whose cell is no longer its jailer's (0x4E2C30 / 0x4E2C00 / 0x4E2B30): a prison taken by
    // another keeper keeps the others as its prisoners (the new jailer, their keeper told, 0x473130) and
    // walks the new keeper's own out (0x4E2E70); a cell sold or a room gone frees it where it stands. A
    // torture chamber's victims go free (NATIVE POLICY: not traced).
    std::vector<std::int32_t> walkOut;
    for (Creature& c : w.creatures) {
        if (c.captive.place == Creature::Captivity::Place::None || c.carriedBy != 0 || c.captive.jailer == c.owner) continue;
        const Room* r = roomAt(w, c.position.x / kTile, c.position.y / kTile);
        const bool prison = c.captive.place == Creature::Captivity::Place::Prison;
        const std::uint16_t kind = prison ? ctx.balance.prisonRoom : ctx.balance.tortureRoom;
        if (r != nullptr && r->owner == c.captive.jailer && ctx.balance.isRoom(r->definition, kind)) continue;
        if (prison && r != nullptr && ctx.balance.isRoom(r->definition, kind) && r->owner >= kFirstKeeper) {
            if (r->owner != c.owner) {
                c.captive.jailer = r->owner;
                w.addNotice(c.owner, PlayerMessage::kHeldInPrison, r->definition);
                continue;
            }
            walkOut.push_back(w.tiles[std::size_t((c.position.y / kTile) * w.width + c.position.x / kTile)].roomIndex);
            continue;
        }
        c.captive = {};
        calm(c);
    }
    for (const std::int32_t room : walkOut) releasePrisoners(ctx, room, false, w.rooms[std::size_t(room)].owner);
    // Carried things follow their carrier; the downed one's clock waits.
    for (Creature& c : w.creatures) {
        if (c.carriedBy == 0) continue;
        const Creature* carrier = creatureById(w, c.carriedBy);
        if (carrier == nullptr || carrier->job.kind != JobKind::DeliverCaptive) { c.carriedBy = 0; continue; }
        c.position = carrier->position;
        if (c.down(w.tick)) ++c.life.unconsciousUntil;
    }
    for (Body& b : w.bodies) {
        if (b.carriedBy == 0) continue;
        const Creature* carrier = creatureById(w, b.carriedBy);
        if (carrier == nullptr || carrier->job.kind != JobKind::DeliverBody) { b.carriedBy = 0; continue; }
        b.position = carrier->position;
        ++b.rotsAt;
    }
    prisonTick(ctx);
    rescuers(ctx);
    tortureTick(ctx);
    // Bodies rot.
    std::vector<Body> rotted;
    w.bodies.erase(std::remove_if(w.bodies.begin(), w.bodies.end(),
                                  [&](const Body& b) {
                                      if (b.carriedBy != 0 || w.tick < b.rotsAt) return false;
                                      rotted.push_back(b);
                                      return true;
                                  }),
                   w.bodies.end());
    for (const Body& b : rotted) rotInGraveyard(ctx, b);
    resolveDeaths(ctx);
}

// --- worker jobs (registered in Workers.cpp's job table) ---

// Where a downed creature goes for `keeper`'s imps: its own to its lair, or
// a spare place in any of its lairs; anyone else's to a prison with room.
std::int32_t captiveDestination(const SystemContext& ctx, const Creature& c, PlayerId keeper, int fromX, int fromY) {
    if (c.owner != keeper) return freePrisonTile(ctx, keeper, fromX, fromY);
    return c.life.lairTile >= 0 ? c.life.lairTile : spareLairTile(ctx, keeper, lairRoomOf(ctx, c));
}

std::vector<std::int32_t> findCaptiveTiles(SystemContext& ctx, const Creature& worker) {
    World& w = ctx.world;
    std::vector<std::int32_t> tiles;
    bool noCell = false;
    for (const Creature& c : w.creatures) {
        if (!c.down(w.tick) || c.carriedBy != 0 || c.captive.place != Creature::Captivity::Place::None) continue;
        const int x = c.position.x / kTile, y = c.position.y / kTile;
        if (w.tile(x, y).owner != worker.owner) continue;  // only off its keeper's land (0x46D810)
        if (captiveDestination(ctx, c, worker.owner, 0, 0) < 0) { noCell |= c.owner != worker.owner; continue; }
        tiles.push_back(y * w.width + x);
    }
    if (noCell)
        w.addNotice(worker.owner, hasRoom(w, worker.owner, ctx.balance.prisonRoom) ? PlayerMessage::kRoomFull : PlayerMessage::kNeedRoom,
                    ctx.balance.prisonRoom);
    return tiles;
}

void workFetchCaptive(SystemContext& ctx, Creature& worker) {
    World& w = ctx.world;
    Creature* victim = nullptr;
    for (Creature& c : w.creatures)
        if (c.down(w.tick) && c.carriedBy == 0 && c.captive.place == Creature::Captivity::Place::None &&
            (c.position.y / kTile) * w.width + c.position.x / kTile == worker.job.tile)
            victim = &c;
    if (victim == nullptr) { stopWorker(worker); return; }
    const std::int32_t to = captiveDestination(ctx, *victim, worker.owner, worker.position.x / kTile, worker.position.y / kTile);
    if (to < 0 || !assignWorker(ctx, worker, JobKind::DeliverCaptive, to, to)) {
        if (to >= 0 && victim->owner != worker.owner) w.addNotice(worker.owner, PlayerMessage::kRoomUnreachable, ctx.balance.prisonRoom);
        stopWorker(worker);
        return;
    }
    worker.job.target = victim->id;
    victim->carriedBy = worker.id;
}

void recoverDowned(SystemContext& ctx, Creature& victim, PlayerId keeper, Creature::Captivity::Place place) {
    const bool jailed = victim.owner != keeper && place != Creature::Captivity::Place::None;
    const std::int32_t percent = jailed && place == Creature::Captivity::Place::Prison ? kImprisonedPercent : kRecoveredPercent;
    victim.life.health = std::max(1, ctx.statsOf(victim).hp * percent / 100);
    victim.life.unconsciousUntil = 0;
    if (jailed) {
        victim.captive.place = place;
        raiseCreatureEvent(ctx.world, victim, std::uint8_t(data::TriggerCondition::CreatureImprisoned));  // 0x47B7A4
        victim.captive.jailer = keeper;
        if (place == Creature::Captivity::Place::Prison && victim.owner >= kFirstKeeper)
            ctx.world.addNotice(victim.owner, PlayerMessage::kHeldInPrison, 0,
                                (victim.position.y / kTile) * ctx.world.width + victim.position.x / kTile);  // 0x4731D5
    }
    calm(victim);
}

void imprisoned(SystemContext& ctx, std::int32_t tile) { jailBreak(ctx, ctx.world.tiles[std::size_t(tile)].roomIndex); }

void workDeliverCaptive(SystemContext& ctx, Creature& worker) {
    World& w = ctx.world;
    Creature* victim = creatureById(w, worker.job.target);
    if (victim != nullptr && victim->carriedBy == worker.id) {
        victim->carriedBy = 0;
        victim->position = World::tileCenter(worker.job.tile % w.width, worker.job.tile / w.width);
        victim->previous = victim->position;
        recoverDowned(ctx, *victim, worker.owner, Creature::Captivity::Place::Prison);
        if (victim->captive.place == Creature::Captivity::Place::Prison) imprisoned(ctx, worker.job.tile);
    }
    finishWorker(worker);
}

std::vector<std::int32_t> findBodyTiles(SystemContext& ctx, const Creature& worker) {
    World& w = ctx.world;
    if (w.bodies.empty()) return {};
    const bool room = freeGraveyardTile(ctx, worker.owner, worker.position.x/kTile, worker.position.y/kTile, &worker) >= 0;
    std::vector<std::int32_t> tiles;
    for (const Body& b : w.bodies) {
        if (b.carriedBy != 0) continue;
        const int x = b.position.x / kTile, y = b.position.y / kTile;
        if (w.tile(x, y).owner != worker.owner) continue;  // only off its keeper's land (0x46D3C0)
        const Room* r = roomAt(w, x, y);
        if (r != nullptr && ctx.balance.kindOf(r->definition) == ctx.balance.graveyardRoom) continue;  // already there
        if (!room) {
            if (hasRoom(w, worker.owner, ctx.balance.graveyardRoom)) w.addNotice(worker.owner, PlayerMessage::kRoomFull, ctx.balance.graveyardRoom);
            return {};
        }
        tiles.push_back(y * w.width + x);
    }
    return tiles;
}

void workFetchBody(SystemContext& ctx, Creature& worker) {
    World& w = ctx.world;
    Body* body = nullptr;
    for (Body& b : w.bodies)
        if (b.carriedBy == 0 && (b.position.y / kTile) * w.width + b.position.x / kTile == worker.job.tile) body = &b;
    const std::int32_t to = freeGraveyardTile(ctx, worker.owner, worker.position.x / kTile, worker.position.y / kTile, &worker);
    if (body == nullptr || to < 0 || !assignWorker(ctx, worker, JobKind::DeliverBody, to, to)) { stopWorker(worker); return; }
    worker.job.target = body->id;
    body->carriedBy = worker.id;
}

void workDeliverBody(SystemContext& ctx, Creature& worker) {
    World& w = ctx.world;
    for (Body& b : w.bodies)
        if (b.id == worker.job.target && b.carriedBy == worker.id) {
            b.carriedBy = 0;
            b.position = World::tileCenter(worker.job.tile % w.width, worker.job.tile / w.width);
        }
    finishWorker(worker);
}

}  // namespace dk2::game
