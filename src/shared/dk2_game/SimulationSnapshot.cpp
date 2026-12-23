#include "dk2_game/Simulation.h"

#include <cmath>
#include <cstring>
#include <type_traits>

namespace dk2::game {
namespace {

// Snapshot: fixed-width little-endian scalars in field order. No
// pointers or object padding. Change the snapshot format independently of
// kSimulationVersion when a saved field changes (or provide a migration).
constexpr std::uint32_t kFormat = 4;

struct Archive {
    explicit Archive(std::string& output) : output(&output) {}
    explicit Archive(std::string_view input) : input(input) {}

    std::string* output = nullptr;
    std::string_view input;
    std::uint32_t format = kFormat;
    bool ok = true;

    template<class... T> void operator()(T&... fields) { (value(fields), ...); }
    template<class T> void value(T& x);

    template<class T, std::size_t N> void value(T (&xs)[N]) { for (T& x : xs) value(x); }
    template<class T, std::size_t N> void value(std::array<T, N>& xs) { for (T& x : xs) value(x); }
    template<class K, class V> void value(std::pair<K, V>& x) { (*this)(x.first, x.second); }
    template<class T> void value(std::vector<T>& xs) {
        const auto n = count(xs.size());
        if (!output) xs.clear();
        if (!ok) return;
        if (output) for (T& x : xs) value(x);
        else for (std::uint32_t i = 0; ok && i < n; ++i) value(xs.emplace_back());
    }
    template<class K, class V> void value(std::map<K, V>& xs) {
        const auto n = count(xs.size());
        if (!output) xs.clear();
        if (!ok) return;
        if (output) for (auto& [key, item] : xs) { K k = key; (*this)(k, item); }
        else for (std::uint32_t i = 0; ok && i < n; ++i) {
            K key{}; V item{};
            (*this)(key, item);
            if (ok) ok = xs.emplace(key, std::move(item)).second;
        }
    }
    void value(std::string& s) {
        const auto n = count(s.size());
        if (!ok) return;
        if (output) output->append(s);
        else { s.assign(input.substr(0, n)); input.remove_prefix(n); }
    }
    std::uint32_t count(std::size_t size) {
        std::uint32_t n = static_cast<std::uint32_t>(size);
        value(n);
        // Each serialized collection element consumes at least one byte.
        if (!output && n > input.size()) ok = false;
        return n;
    }
};

// Structured bindings make a missing or newly added aggregate member a
// compile error. The order below is the on-disk order; don't reorder fields
// in the model without checking it here.
#define FIELDS(Type, ...) \
    void snapshotFields(Archive& a, Type& x) { auto& [__VA_ARGS__] = x; a(__VA_ARGS__); }

FIELDS(Fixed3, xPos, yPos, zPos)
FIELDS(Tile, terrain, owner, flags, roomIndex, health, tagged, gold, under, burn, heartCore)
FIELDS(ScriptEvent, action, first, second, trigger)
FIELDS(ScriptState::CreatureEvent, creature, root, owner, type)
FIELDS(ScriptState::PlayerEvent, player, type, first, second)
FIELDS(ScriptState::ObjectiveMark, creature, kind)
FIELDS(ScriptState, off, started, flags, timerStartTurn, timeLimitSeconds, portalsOpen, moods, messages, timerSpeech,
       partiesCreated, petDungeon, petLand, heroesKilled, outcome, reaperVictoryDone, playingOn, events, creatureEvents, playerEvents,
       objectiveMarks, transitionEndsAt, cameraPathFrames)
FIELDS(CreatureMotion, activity, path, next, idleUntil, fidget, heading, blockedBy, stuck, lastTurnAt, escaping, velocityX, velocityY)
FIELDS(CreatureLife, health, healthSet, lastSlept, sleepNeeded, actionTicksLeft, lairTile, owedPay, payAttempts, jackpotOwed, jackpotUntil, jackpotSlaps,
       nextPayTry, lastMealTick, mealsNeeded, anger, lastMeleeTurn, unconsciousUntil, downSince, slappedAt,
       stunnedSince, stunnedUntil, experience, workUntil, idleNoWork, justPaid, arrivedAt, inHandSince, lastMoodPick, moodSeen, needTry, needMet,
       handJob, droppedAt, drunkUntil, drankFor, shownTo, shownLooks, lastHappyPick, guardDuty, fallSpeed)
FIELDS(Job, kind, tile, standTile, nextWork, target, heart, atSpot, spot, faces, object)
FIELDS(Creature::SpellEffects, chickenUntil, turncoatUntil, turncoatFrom, frozenUntil, armourUntil, invulnerableUntil,
       invisibleUntil, speedUntil, speedPercent, poisonUntil, poisonPerSecond)
FIELDS(Creature::Steer, forward, side)
FIELDS(Creature::FightState, tempFear, fear, overThreat, lastCastTurn, struckBy, struckAt, unreachable, unreachableUntil, castSlot,
       castTarget, castAt, chasedRunner, avoidRunnersUntil)
FIELDS(Creature::Captivity, place, jailer, tortureTicks, device, spin, roll, tilt, since, trough)
#define CREATURE_WITH_MINE_TILE(...) \
    void snapshotFields(Archive& a, Creature& c) { auto& [__VA_ARGS__, lastMineTile] = c; a(__VA_ARGS__); if (a.format >= 4) a(lastMineTile); }
CREATURE_WITH_MINE_TILE(id, definition, owner, position, previous, level, healthPercent, goldCarried, mustHaul, justWorked, lastJob,
       hero, objective, home, patrolAtTurn, guardHome, toolbox, carriesCrate, objectiveActionPoint, objectivePlayer, motion, job, life,
       effects, possessed, steer, grudge, popAt, leavesAt, arrivingUntil, departingSince, battle, canLeaveBattleAt, drainsFrom,
       fight, carriedBy, sightTile, fromPortal, mercenary, triggerId, lastHitBy, party, leader, positionInParty, heroFlags, healing,
       huntStarted, tunnelGoal, running, partySpeed, willFight, pitTile, pitLevel, captive)
#undef CREATURE_WITH_MINE_TILE
FIELDS(Body, id, creature, level, position, rotsAt, carriedBy)
FIELDS(ComputerKeeperSettings, enabled, speed, openness, defaultRoomSize, tilesBetweenRooms, nextToIdeal, roomList,
       neutralRoomRange, neutralRoomRangeFromClaimed, trapDoorPercent, needAllRoomsToAttack, onlyAttackAttackers, neverAttack,
       attackSkillLevel, attackSuperiority, attackTarget, attackStart, defenceSuperiority, retreatHealthPercent, maxImps,
       minCreaturesToAttack, digGoldBelow, attackCooldown, tilesPerImp, buildArea, sightOfEvil, imprisonedAction,
       breachPoints, researchMoveOdds, removeCallToArmsAfter, removeCallToArmsOwn, removeCallToArmsEnemies, removeCallToArmsRange)
FIELDS(ComputerKeeper::Breach, enemy, head, to)
FIELDS(ComputerKeeper, settings, on, task, next, taskSince, room, seed, direction, triedDirections, reseeds, skipRoom, retryAt,
       x0, y0, x1, y1, corridor, from, to, goldAt, enemy, attackAfter, callToArmsUntil, untagGoldAt, allRoomsBuilt, attackedBy, attackedOnce, breachesLeft, breaches,
       why, styled, wider, deeper, nearPick, hold)
FIELDS(Player::SpellState, lastCast, upgraded)
FIELDS(Player::ManufactureOrder, kind, type, required)
FIELDS(Player::LowMana, warnings, nextCheck, popping)
FIELDS(Player::Entrance, everEligible, multiplier, divisor)
FIELDS(Player::SightOfEvil, xPos, yPos, radius, from, until)
void snapshotFields(Archive& a, Player& p) {
    auto& [id, name, gold, goldMined, triggerId, hand, heldObjects, pendingSpecial, specialsUsed, researchPoints, researchTarget,
           researchDone, libraryFullSaid, breached, workerSearches, mana, spells, callToArmsTile, callToArmsPaidUntil, manufacture,
           manufactureProgress, computer, possessing, reaperUsed, lowMana, entrances, uniquesCome, heartHealth, sightOfEvil, heartSet,
           status, killedBy, lastHeartAttacker, creaturesLost, creaturesKilled, slaps, goldSpent, heartsDestroyed, heroesDestroyed,
           roomsTakenOver, roomExtraPoints, itemsManufactured, creaturesConverted, specialsFound, defeatedAt, slotZero, head, nextFreeImp] = p;
    a(id, name, gold, goldMined, triggerId, hand, heldObjects, pendingSpecial, specialsUsed, researchPoints, researchTarget,
      researchDone, libraryFullSaid, breached, workerSearches, mana, spells, callToArmsTile, callToArmsPaidUntil, manufacture,
      manufactureProgress, computer, possessing, reaperUsed, lowMana, entrances, uniquesCome, heartHealth, sightOfEvil, heartSet,
      status, killedBy, lastHeartAttacker, creaturesLost, creaturesKilled, slaps, goldSpent, heartsDestroyed, heroesDestroyed,
      roomsTakenOver, roomExtraPoints, itemsManufactured, creaturesConverted, specialsFound, defeatedAt);
    if (a.format >= 2) a(slotZero, head);
    else if (!manufacture.empty()) slotZero = std::uint16_t(manufacture.front().required);
    a(nextFreeImp);
}
FIELDS(Object::Book, kind, id)
FIELDS(Object::Crate, is, kind, type)
FIELDS(Object::Roll, on, dx, dy, dealt, leanX, leanY)
FIELDS(Object, id, definition, owner, position, gold, book, belongsTo, crate, carriedBy, state, target, timer, reserved, heading, possessed, steer, roll)
FIELDS(Trap, id, definition, owner, xPos, yPos, health, blueprint, rechargedAt, hidden, threat, disarmer, disarmedAt, firedAt, heading, rolledOnBy)
FIELDS(Door, id, definition, owner, xPos, yPos, locked, barricade, hidden, health, blueprint, magicRechargedAt, open, openChangedAt)
FIELDS(Room::Offering, kind, id, level)
FIELDS(Room::Spark, tile, edge, pos)
FIELDS(Room, definition, terrain, owner, tiles, nextSpawn, spawned, captureDamage, decomposed, portalAttempt, offerings, portalArrivals,
       spark, open, rigged, takings, discoUntil, nextFirework, doorOpenedAt, doorClosedAt, doorImpAt)
FIELDS(World::Tremor, xPos, yPos, radius, untilTurn)
FIELDS(World::Inferno, at, radius, damage, untilTurn, caster)
FIELDS(World::Battle, members, centre, age)
FIELDS(World::Shot, shot, data1, data2, owner, caster, target, at, dx, dy, dz, rebound, ticksLeft, turnsLeft, age)
FIELDS(World::VisualEffect, effect, at, owner)
FIELDS(World::SoundCue, bank, id, event, at, everywhere)
FIELDS(World::Notice, to, message, subject, tile)
FIELDS(data::CreaturePoolEntry, creature, count, player)
FIELDS(data::AvailabilityEntry, kind, player, id, value)
FIELDS(Command, kind, player, xPos, yPos, room)
#undef FIELDS

template<class T> void Archive::value(T& x) {
    if (!ok) return;
    if constexpr (std::is_same_v<T, bool>) {
        std::uint8_t b = x;
        value(b);
        if (!output) { ok &= b <= 1; x = b != 0; }
    } else if constexpr (std::is_enum_v<T>) {
        using U = std::underlying_type_t<T>;
        U b = static_cast<U>(x);
        value(b);
        if (!output) x = static_cast<T>(b);
    } else if constexpr (std::is_arithmetic_v<T>) {
        static_assert(sizeof(T) <= 8);
        static_assert(__BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__, "convert scalars to little endian");
        if (output) output->append(reinterpret_cast<const char*>(&x), sizeof x);
        else if (input.size() < sizeof x) ok = false;
        else {
            std::memcpy(&x, input.data(), sizeof x);
            input.remove_prefix(sizeof x);
            if constexpr (std::is_floating_point_v<T>) ok &= std::isfinite(x);
        }
    } else {
        snapshotFields(*this, x);
    }
}

}  // namespace

struct WorldSnapshot {
    static void fields(Archive& a, World& w) {
        std::uint64_t rng = w.rng.state();
        // Level data (variables, script records/root, action points and hero
        // party templates) comes from the level loader, not the save.
        a(w.width, w.height, w.tiles, w.players, w.creatures, w.objects, w.bodies, w.effects, w.sounds, w.notices,
          w.noticeAt, w.traps, w.doors, w.rooms, w.tick, rng, w.creaturePool, w.nextPayDay, w.script, w.availability,
          w.fogOfWar, w.explored, w.perceived, w.knows, w.toolboxLevel, w.fogSeeded, w.tremors, w.infernos,
          w.battles, w.shots, w.alliances, w.forbidden, w.anyByPortal, w.skirmish, w.localKeeper, w.nextId_);
        if (!a.output) {
            a.ok &= rng != 0 && w.nextId_ != 0;
            w.rng = Random(rng);
        }
    }
};

std::string Simulation::snapshot(const std::vector<Command>* more) const {
    std::string out;
    Archive a(out);
    auto carry = carry_;
    // The writer only reads fields. Pending commands are not in the replay
    // log until applied and must survive a save taken between input and tick.
    auto pending = pending_;
    if (more != nullptr) pending.insert(pending.end(), more->begin(), more->end());
    a(a.format, carry, pending);
    WorldSnapshot::fields(a, world_);
    return out;
}

std::uint64_t Simulation::stateHash() const {
    World& w = world_;
    decltype(w.effects) effects;
    decltype(w.sounds) sounds;
    decltype(w.notices) notices;
    decltype(w.script.events) events;
    effects.swap(w.effects); sounds.swap(w.sounds); notices.swap(w.notices); events.swap(w.script.events);  // set aside while it is written
    std::string out;
    Archive a(out);
    WorldSnapshot::fields(a, w);
    effects.swap(w.effects); sounds.swap(w.sounds); notices.swap(w.notices); events.swap(w.script.events);
    std::uint64_t h = 14695981039346656037ull;
    for (const char b : out) h = (h ^ std::uint8_t(b)) * 1099511628211ull;
    return h;
}

bool Simulation::restoreSnapshot(std::string_view bytes, std::uint64_t expectedTick) {
    Archive a(bytes);
    a(a.format);
    if (!a.ok || a.format == 0 || a.format > kFormat) return false;
    double carry = 0;
    std::vector<Command> pending;
    World state;
    a(carry, pending);
    WorldSnapshot::fields(a, state);
    if (!a.ok || !a.input.empty() || state.tick != expectedTick || carry < 0 || carry >= 1 ||
        state.width != world_.width || state.height != world_.height || state.tiles.size() != world_.tiles.size() ||
        state.explored.size() != state.perceived.size() ||
        ((state.fogSeeded || !state.explored.empty()) && state.explored.size() != state.tiles.size())) return false;
    const auto validTile = [&](std::int32_t i) { return i >= 0 && std::size_t(i) < state.tiles.size(); };
    for (const Tile& t : state.tiles)
        if (t.owner >= 8 || t.roomIndex < -1 || (t.roomIndex >= 0 && std::size_t(t.roomIndex) >= state.rooms.size())) return false;
    for (const Room& r : state.rooms)
        if (r.owner >= 8 || r.tiles.empty() || !std::all_of(r.tiles.begin(), r.tiles.end(), validTile)) return false;
    for (const Player& p : state.players) if (p.id >= 8) return false;
    for (const Creature& c : state.creatures) if (c.lastMineTile != -1 && !validTile(c.lastMineTile)) return false;
    if (a.format < 3) {  // old timestamps measured ticks; these rules only sample on turn boundaries
        const auto period = balance_.workPeriodTicks;
        for (auto& start : state.script.timerStartTurn) if (start) start = ticksToTurns(start - 1, period) + 1;
        for (auto& q : state.tremors) q.untilTurn = turnAtOrAfter(q.untilTurn, period);
        for (auto& f : state.infernos) f.untilTurn = turnAtOrAfter(f.untilTurn, period);
        const auto migratePatrols = [&](std::vector<Creature>& creatures) {
            for (auto& creature : creatures) creature.patrolAtTurn = turnAtOrAfter(creature.patrolAtTurn, period);
        };
        migratePatrols(state.creatures);
        for (auto& p : state.players) migratePatrols(p.hand);
    }
    state.variables = std::move(world_.variables);
    state.scriptData = std::move(world_.scriptData);
    state.levelTrigger = world_.levelTrigger;
    state.actionPoints = std::move(world_.actionPoints);
    state.heroParties = std::move(world_.heroParties);
    state.messageOverrides_ = std::move(world_.messageOverrides_);
    world_ = std::move(state);
    carry_ = carry;
    pending_ = std::move(pending);
    return true;
}

}  // namespace dk2::game
