// Doors and traps in play, as DKII-DX.exe runs them (CDoor::tick 0x4A55F0,
// CTrap::tick 0x4A84E0):
//   doors   open for their keeper's creatures and never for enemies; a locked
//           door keeps the keeper's own out too (pathfinding, 0x4C8BD0);
//           enemies path through and break it down, each blow their melee
//           damage at their melee recharge; every second a door heals its
//           record's health gain; it falls when its tile changes owner or (not
//           a barricade) loses a side wall; a Magic Door fires its trap (Traps
//           12) at enemies within 2 tiles it sees;
//   traps   line of sight: the nearest enemy creature within the record's
//           trigger tiles (+2 tracking nearest) that the trap can see
//           (0x4A9400); pressure: an enemy on the trap's tile (0x453AC0);
//           trigger traps: an enemy on their tile sends a wave that fires the
//           traps next to them (orthogonally) at it, which then fire only so
//           (0x4A8E70, 0x4A9720); once recharged, a trap that needs mana takes
//           its mana per shot from the keeper (or waits), fires its shot with
//           its own data (0x4A80E0, systems/Shots.cpp) and recharges; from its
//           first shot it radiates its threat as fear over its range +1 (5 for
//           other triggers) every turn (0x4B32A0, never cleared, as written);
//           invisible ones (flag 0x20) are hidden from enemies until they fire
//           (flag 0x2) or a creature with flag 0x4000000 stands next to them;
//           Jack in the Box goes with its victim (0x4B02E0); it heals every
//           second and is destroyed when its tile changes owner;
//   disarm  an enemy with flag 0x40 next to an armed trap it can see works
//           50 + rand(200) original ticks on it, then destroys it or fails
//           (0x458EB0/0x458F60).
// Shots that aim (flag 0x20) and have a speed fly at their target
// (launchShotFrom; 0x4A7FD0); the rest stand where they are fired, an area lasting its life.
// A shot starts at the trap's muzzle (Traps.kwd 0x231.., turned by its heading: the Sentry's barrel);
// a tracking trap turns to its target at most an eighth of a circle a turn (0x100 of 0x800, 0x4B2AE0).
// NATIVE POLICY: line of sight is a straight line of
// open tiles; disarming succeeds half the time (its chance byte, creature
// +0x5E0, is unread) and starts whenever such a creature is next to a trap
// and not fighting;
// no creature picks locks in the original (the door's picked timer, 0x4A6DF0, is set only by Horny's
// victory walk, state 0xEA).
// Secret doors (door tick 0x4a64a3): hidden from every other keeper until an
// enemy creature not in a fight is within 4 tiles of it with a clear line.
#include "dk2_game/systems/CombatSystems.h"
#include "dk2_game/systems/CreaturesSystems.h"

#include <algorithm>
#include <cstdio>
#include <climits>
#include <cmath>
#include <cstdlib>

namespace dk2::game {
namespace {

bool solidAt(const SystemContext& ctx, int x, int y) {
    return !ctx.world.inside(x, y) || ctx.rules[ctx.world.tile(x, y).terrain].solid;
}

// A trap sees creatures that are alive, free and not invisible.
bool exposed(const Creature& c, std::uint64_t now) {
    return c.life.health > 0 && !c.chickened(now) && c.carriedBy == 0 && c.captive.place == Creature::Captivity::Place::None &&
           now >= c.effects.invisibleUntil;
}

constexpr std::uint32_t kDisarms = 0x40, kRevealsTraps = 0x4000000;  // Creatures.kwd flags
constexpr std::uint8_t kJackInTheBox = 0x27;                         // Shots.kwd process

const TrapRule* ruleOf(const SystemContext& ctx, const Trap& t) {
    const auto it = ctx.balance.traps.find(static_cast<std::uint8_t>(t.definition));
    return it == ctx.balance.traps.end() ? nullptr : &it->second;
}

// A line traps and magic doors see along (0x4512F0 -> 0x4511A0): open tiles, and no shut door
// (a barricade's bars aside).
bool seesAlong(const SystemContext& ctx, int x0, int y0, int x1, int y1) {
    if (!clearLine(ctx, x0, y0, x1, y1)) return false;
    const int steps = std::max(std::abs(x1 - x0), std::abs(y1 - y0));
    for (int i = 1; i < steps; ++i) {
        const int x = x0 + (x1 - x0) * i / steps, y = y0 + (y1 - y0) * i / steps;
        for (const Door& d : ctx.world.doors) {
            if (d.x != x || d.y != y || d.blueprint || d.open) continue;
            const auto rule = ctx.balance.doors.find(static_cast<std::uint8_t>(d.definition));
            if (rule == ctx.balance.doors.end() || !rule->second.barricade()) return false;
        }
    }
    return true;
}

// Trigger traps orthogonally next to a trap link it: it fires only from their wave. A trigger trap
// itself fires from its own tile, whatever is next to it.
bool linked(const SystemContext& ctx, const Trap& t) {
    if (const TrapRule* own = ruleOf(ctx, t); own && own->trigger == TrapTrigger::Trigger) return false;
    for (const Trap& o : ctx.world.traps) {
        if (o.blueprint || o.owner != t.owner || std::abs(o.x - t.x) + std::abs(o.y - t.y) != 1) continue;
        if (const TrapRule* r = ruleOf(ctx, o); r && r->trigger == TrapTrigger::Trigger) return true;
    }
    return false;
}

Creature* trapTargetOfAll(SystemContext& ctx, const Trap& t, const TrapRule& rule) {
    World& w = ctx.world;
    Creature* best = nullptr;
    std::int64_t bestD = INT64_MAX;
    const std::int64_t reach = std::int64_t(rule.triggerTiles + ((rule.flags & 0x80u) ? 2 : 0)) * kTile;
    const Fixed3 at = World::tileCenter(t.x, t.y);
    // The same creature as asking whose side it is on first: where it stands is asked first (every
    // trap asks every creature every tick - a level of traps and a crowd is hundreds of thousands of
    // askings, nearly all of them of creatures nowhere near).
    const bool onIt = rule.trigger == TrapTrigger::Pressure || rule.trigger == TrapTrigger::Trigger;
    if (!onIt && rule.trigger != TrapTrigger::LineOfSight) return nullptr;
    for (Creature& c : w.creatures) {
        const int cx = c.position.x / kTile, cy = c.position.y / kTile;
        if (onIt) {
            if (cx == t.x && cy == t.y && hostile(ctx, c.owner, t.owner) && exposed(c, w.tick)) return &c;
            continue;
        }
        const std::int64_t dx = c.position.x - at.x, dy = c.position.y - at.y, d = dx * dx + dy * dy;
        if (d >= reach * reach || d >= bestD || !hostile(ctx, c.owner, t.owner) || !exposed(c, w.tick) || !seesAlong(ctx, t.x, t.y, cx, cy)) continue;
        bestD = d;
        best = &c;
    }
    return best;
}

// The creatures standing on each tile, in w.creatures order: made once for the traps' turn, so a trap
// asks the creatures on its tile or within its reach, not every creature (a level of traps and a
// crowd: every trap asked every creature every tick). The same target: the first on a pressure
// trap's tile in w.creatures order; the nearest in sight, the first of equals. A creature is asked
// where it stands now, too. DK2_CHECK_TRAPS=1: both ways answer, and a difference stops the run.
struct OnTiles {
    std::vector<std::uint32_t> start, list;
    const Creature* base = nullptr;
    std::size_t count = 0;
    int width = 0, height = 0;
    void build(const World& w) {
        base = w.creatures.data();
        count = w.creatures.size();
        width = w.width;
        height = w.height;
        start.assign(std::size_t(width) * height + 1, 0);
        list.resize(count);
        const auto tileOf = [&](const Creature& c) {
            const int x = c.position.x / kTile, y = c.position.y / kTile;
            return w.inside(x, y) ? y * width + x : -1;
        };
        for (const Creature& c : w.creatures)
            if (const int t = tileOf(c); t >= 0) ++start[std::size_t(t) + 1];
        for (std::size_t i = 1; i < start.size(); ++i) start[i] += start[i - 1];
        std::vector<std::uint32_t> next(start.begin(), start.end() - 1);
        for (std::uint32_t i = 0; i < count; ++i)
            if (const int t = tileOf(w.creatures[i]); t >= 0) list[next[std::size_t(t)]++] = i;
    }
    bool current(const World& w) const { return base == w.creatures.data() && count == w.creatures.size(); }
};

Creature* trapTarget(SystemContext& ctx, const Trap& t, const TrapRule& rule, OnTiles* on) {
    World& w = ctx.world;
    const bool onIt = rule.trigger == TrapTrigger::Pressure || rule.trigger == TrapTrigger::Trigger;
    if (!onIt && rule.trigger != TrapTrigger::LineOfSight) return nullptr;
    if (on == nullptr || !w.inside(t.x, t.y)) return trapTargetOfAll(ctx, t, rule);
    if (!on->current(w)) on->build(w);  // creatures came or went
    const std::int64_t reach = std::int64_t(rule.triggerTiles + ((rule.flags & 0x80u) ? 2 : 0)) * kTile;
    const Fixed3 at = World::tileCenter(t.x, t.y);
    const int span = onIt ? 0 : int(std::max<std::int64_t>(reach, 0) / kTile) + 1;
    Creature* best = nullptr;
    std::int64_t bestD = INT64_MAX;
    std::uint32_t bestI = UINT32_MAX;
    for (int y = std::max(t.y - span, 0); y <= std::min(t.y + span, on->height - 1); ++y)
        for (int x = std::max(t.x - span, 0); x <= std::min(t.x + span, on->width - 1); ++x) {
            const std::size_t tile = std::size_t(y) * on->width + x;
            for (std::uint32_t k = on->start[tile]; k < on->start[tile + 1]; ++k) {
                const std::uint32_t i = on->list[k];
                Creature& c = w.creatures[i];
                const int cx = c.position.x / kTile, cy = c.position.y / kTile;
                if (onIt) {
                    if (cx == t.x && cy == t.y && hostile(ctx, c.owner, t.owner) && exposed(c, w.tick)) return &c;
                    continue;
                }
                const std::int64_t dx = c.position.x - at.x, dy = c.position.y - at.y, d = dx * dx + dy * dy;
                if (d >= reach * reach || d > bestD || (d == bestD && i > bestI)) continue;
                if (!hostile(ctx, c.owner, t.owner) || !exposed(c, w.tick) || !seesAlong(ctx, t.x, t.y, cx, cy)) continue;
                bestD = d;
                bestI = i;
                best = &c;
            }
        }
    static const bool kCheck = std::getenv("DK2_CHECK_TRAPS") != nullptr;
    if (kCheck)
        if (Creature* all = trapTargetOfAll(ctx, t, rule); all != best) {
            std::fprintf(stderr, "trapTarget(trap at %d,%d) at tick %llu: creature %u by the tiles, %u by asking all\n", int(t.x), int(t.y),
                         static_cast<unsigned long long>(w.tick), best ? unsigned(best->id) : 0u, all ? unsigned(all->id) : 0u);
            std::abort();
        }
    return best;
}

// One shot of a trap at `target` if it is recharged and paid for; false otherwise.
bool fire(SystemContext& ctx, Trap& t, const TrapRule& rule, Creature* target) {
    World& w = ctx.world;
    // Not while a creature is disarming it (0x4A84E0 skips its firing, 0x4A7D10 returns 3).
    if (t.disarmer != 0 || w.tick < t.rechargedAt) return false;
    if (rule.requiresMana() && t.owner != kGoodPlayer) {
        Player* p = w.player(t.owner);
        if (p == nullptr || p->mana < rule.manaPerShot) {
            // Powerless, it waits: each turn its powerless effect (Traps.kwd 0x1F4, rule +0xB7) and its
            // keeper told at most every 15 s (0x4A8490 -> 0x4C1A30, message 0x35).
            if (beginsTurn(w.tick, ctx.balance.workPeriodTicks)) {
                w.addEffect(recordEffect(ctx.defs.traps().find(t.definition), 0x1F4), World::tileCenter(t.x, t.y), t.owner);
                w.addNotice(t.owner, PlayerMessage::kTrapsPowerless, 0, t.y * w.width + t.x);
            }
            return false;
        }
        p->mana -= rule.manaPerShot;
    }
    t.rechargedAt = w.tick + std::max<std::uint64_t>(1, std::uint64_t(rule.rechargeTicksX4096) * kTicksPerSecond / 4096);
    w.addSound(data::DefinitionKind::Traps, t.definition, SoundEvent::TrapFires, World::tileCenter(t.x, t.y));
    t.firedAt = w.tick;
    t.threat = rule.threat;
    if (rule.revealedWhenFired()) t.hidden = false;
    if (const auto shot = ctx.balance.shots.find(rule.shot); shot != ctx.balance.shots.end()) {
        const ShotRule& sr = shot->second;
        const bool special = sr.process == 0x16 || sr.process == 0x0C || sr.process == kJackInTheBox;  // boulder, alarm, Jack
        // A shot that aims at its target (Shots.kwd flag 0x20: the Sentry's Cannon Ball, Fear) flies at it
        // (0x4A7FD0); clouds, bursts and the rest act where the trap is.
        if (target != nullptr && !special && (sr.flags & 0x20u) && perTurnToPerTick(std::int64_t(sr.speedX4096) * kTile / 4096) > 0) {
            const std::int64_t dx = target->position.x - World::tileCenter(t.x, t.y).x, dy = target->position.y - World::tileCenter(t.x, t.y).y;
            const Fixed3 c = World::tileCenter(t.x, t.y);  // forward is -y at angle 0 in the record: back = -forward
            const double fx = det::cos(double(t.heading)), fy = det::sin(double(t.heading));
            const Fixed3 muzzle{c.x + std::int32_t(std::lround(-fy * rule.muzzle[0] - fx * rule.muzzle[1])),
                                c.y + std::int32_t(std::lround(fx * rule.muzzle[0] - fy * rule.muzzle[1])), std::max(rule.muzzle[2], 0)};
            launchShotFrom(ctx, sr, rule.data1, rule.data2, t.owner, 0, muzzle, *target,
                           std::int64_t(std::sqrt(double(dx * dx + dy * dy))) + kTile);
            return true;
        }
        fireShot(ctx, sr, rule.data1, rule.data2, t.owner, target, World::tileCenter(t.x, t.y));
        // Jack in the Box goes with its victim; a Boulder Trap is spent on its boulder (0x4AEBD0 sets its health
        // to 0). Every other trap fires for good: Traps.kwd +0x20A, a "shots" count, is never read (0x4AA947).
        if (shot->second.process == kJackInTheBox || shot->second.process == 0x16) t.health = 0;
    }
    return true;
}

void runTraps(SystemContext& ctx) {
    World& w = ctx.world;
    const bool turnStart = beginsTurn(w.tick, ctx.balance.workPeriodTicks);
    OnTiles on;  // who stands where, for the traps' looks
    if (!w.traps.empty()) on.build(w);
    for (std::size_t i = 0; i < w.traps.size(); ++i) {
        Trap& t = w.traps[i];
        const TrapRule* rule = ruleOf(ctx, t);
        if (rule == nullptr || t.blueprint || t.health <= 0) continue;
        if (turnStart && t.threat > 0)  // its fear, from its first shot on
            pushFear(ctx, t.owner, World::tileCenter(t.x, t.y),
                     rule->trigger == TrapTrigger::LineOfSight ? rule->triggerTiles + 1 : 5, t.threat);
        if (linked(ctx, t)) continue;
        Creature* target = trapTarget(ctx, t, *rule, &on);
        if (target != nullptr && (rule->flags & 0x80u) && turnStart) {  // it turns to face it, 0x100 of 0x800 a turn (0x4A9400(1) -> 0x4B2AE0)
            const float want = det::atan2(float(target->position.y - World::tileCenter(t.x, t.y).y), float(target->position.x - World::tileCenter(t.x, t.y).x));
            const float diff = std::remainder(want - t.heading, 6.2831853f), step = 6.2831853f / 8;
            t.heading += std::clamp(diff, -step, step);
        }
        if (target == nullptr || !fire(ctx, t, *rule, target)) continue;
        if (rule->trigger != TrapTrigger::Trigger) continue;
        for (Trap& o : w.traps) {  // the wave: the traps next to it fire at the same creature
            if (&o == &t || o.blueprint || o.owner != t.owner || std::abs(o.x - t.x) + std::abs(o.y - t.y) != 1) continue;
            if (const TrapRule* r = ruleOf(ctx, o)) fire(ctx, o, *r, target);
        }
    }
}

// Disarming and revealing (0x458EB0, 0x48A0B4), once a turn.
void disarm(SystemContext& ctx) {
    World& w = ctx.world;
    if (!beginsTurn(w.tick, ctx.balance.workPeriodTicks)) return;
    for (Creature& c : w.creatures)  // its trap is gone (fired, broken, sold): back to its life
        if (c.job.kind == JobKind::Disarm &&
            std::none_of(w.traps.begin(), w.traps.end(), [&](const Trap& t) { return t.disarmer == c.id && t.health > 0; }))
            c.job = Job{};
    for (Trap& t : w.traps) {
        if (t.blueprint || t.health <= 0) continue;
        Creature* busy = nullptr;
        for (Creature& c : w.creatures) {
            const int dx = std::abs(c.position.x / kTile - t.x), dy = std::abs(c.position.y / kTile - t.y);
            if (dx > 1 || dy > 1) continue;  // (where it stands first: the same creatures pass)
            if (!hostile(ctx, c.owner, t.owner) || c.life.health < 1 || c.helpless(w.tick) || c.carriedBy != 0) continue;
            const std::uint32_t flags = ctx.statsOf(c).flags;
            if (flags & kRevealsTraps) t.hidden = false;
            if (c.id == t.disarmer && c.job.kind == JobKind::Disarm) busy = &c;
            else if (t.disarmer == 0 && !t.hidden && (flags & kDisarms) && dx + dy <= 1 && !c.inCombat()) {
                t.disarmer = c.id;
                c.job = Job{JobKind::Disarm, t.y * w.width + t.x, -1, w.tick};
                t.disarmedAt = w.tick + turnsToTicks(50 + w.rng.below(200));
                busy = &c;
            }
        }
        if (t.disarmer == 0) continue;
        if (busy == nullptr) { t.disarmer = 0; continue; }  // walked off
        busy->motion.activity = Activity::Idle;
        busy->motion.path.clear();
        if (w.tick < t.disarmedAt) continue;
        if (w.rng.below(100) < 50) t.health = 0;  // disarmed
        t.disarmer = 0;
        busy->job = Job{};
    }
}

// A Magic Door fires its trap (Traps.kwd "Magic Door") at enemies within 2 tiles it sees.
void magicDoors(SystemContext& ctx) {
    World& w = ctx.world;
    const auto found = ctx.balance.traps.find(static_cast<std::uint8_t>(ctx.balance.magicDoorTrap));
    if (ctx.balance.magicDoor == 0 || found == ctx.balance.traps.end()) return;
    const TrapRule* rule = &found->second;
    for (Door& d : w.doors) {
        if (d.blueprint || d.definition != ctx.balance.magicDoor) continue;
        Trap shooter{0, static_cast<std::uint16_t>(rule->id), d.owner, d.x, d.y, 1, false, d.magicRechargedAt};
        Creature* target = nullptr;
        std::int64_t best = INT64_MAX;
        for (Creature& c : w.creatures) {
            const int dx = std::abs(c.position.x / kTile - d.x), dy = std::abs(c.position.y / kTile - d.y);
            if (dx > 2 || dy > 2 || !hostile(ctx, c.owner, d.owner) || !exposed(c, w.tick) ||
                !seesAlong(ctx, d.x, d.y, c.position.x / kTile, c.position.y / kTile))
                continue;
            if (const std::int64_t dd = dx * dx + dy * dy; dd < best) { best = dd; target = &c; }
        }
        if (target != nullptr && fire(ctx, shooter, *rule, target)) d.magicRechargedAt = shooter.rechargedAt;
    }
}

// Enemies at a door they cannot pass hit it at their melee rate.
void breakDoors(SystemContext& ctx) {
    World& w = ctx.world;
    const std::uint64_t turnTicks = turnPeriod(ctx.balance.workPeriodTicks);
    if (!beginsTurn(w.tick, turnTicks)) return;
    const std::uint64_t turn = ticksToTurns(w.tick, turnTicks);
    for (Creature& c : w.creatures) {
        if (c.motion.blockedBy == 0 || !canFight(c, w.tick)) continue;
        const auto door = std::find_if(w.doors.begin(), w.doors.end(), [&](const Door& d) { return d.id == c.motion.blockedBy; });
        if (door == w.doors.end()) { c.motion.blockedBy = 0; continue; }
        const CreatureStats& s = ctx.statsOf(c);
        if (c.life.lastMeleeTurn != 0 && c.life.lastMeleeTurn + std::uint64_t(s.meleeRechargeTurns) >= turn) continue;
        c.life.lastMeleeTurn = std::max<std::uint64_t>(turn, 1);
        door->health -= s.meleeDamage;
    }
}

void upkeep(SystemContext& ctx) {
    World& w = ctx.world;
    const bool second = beginsSecond(w.tick);
    for (Door& d : w.doors) {
        const auto rule = ctx.balance.doors.find(static_cast<std::uint8_t>(d.definition));
        if (rule == ctx.balance.doors.end() || d.blueprint) continue;
        // Open while one of its keeper's or his allies' creatures is in it (0x4A606A, isAlly 0x4A5EAD), with its sound (231 / 232).
        const bool inIt = !rule->second.barricade() && std::any_of(w.creatures.begin(), w.creatures.end(), [&](const Creature& c) {
            return allied(w, c.owner, d.owner) && c.position.x / kTile == d.x && c.position.y / kTile == d.y;
        });
        if (inIt != d.open) {
            d.open = inIt;
            d.openChangedAt = w.tick;
            w.addSound(data::DefinitionKind::Doors, d.definition, inIt ? SoundEvent::DoorOpen : SoundEvent::DoorClose, World::tileCenter(d.x, d.y));
        }
        if (second) d.health = std::min(rule->second.health, d.health + rule->second.healthPerSecond);
        const bool walled = rule->second.barricade() || (solidAt(ctx, d.x, d.y - 1) && solidAt(ctx, d.x, d.y + 1)) ||
                            (solidAt(ctx, d.x - 1, d.y) && solidAt(ctx, d.x + 1, d.y));
        // Lost with its tile to another side, or its walls; a map's door on neutral ground stands (Level4's
        // heroes' door at 24, 9). NATIVE POLICY: the original's own rule is untraced.
        const PlayerId under = w.tile(d.x, d.y).owner;
        if ((under != d.owner && under != kNeutralPlayer) || !walled) d.health = 0;
    }
    for (Trap& t : w.traps) {
        const auto rule = ctx.balance.traps.find(static_cast<std::uint8_t>(t.definition));
        if (rule == ctx.balance.traps.end() || t.blueprint) continue;
        if (second) t.health = std::min(rule->second.health, t.health + rule->second.healthPerSecond);
        if (w.tile(t.x, t.y).owner != t.owner) t.health = 0;
    }
    // Broken down or fallen: their death effects (Doors.kwd 562, Traps.kwd 504).
    for (const Door& d : w.doors)
        if (!d.blueprint && d.health <= 0) w.addEffect(recordEffect(ctx.defs.doors().find(d.definition), 562), World::tileCenter(d.x, d.y), d.owner);
    for (const Trap& t : w.traps)
        if (!t.blueprint && t.health <= 0) w.addEffect(recordEffect(ctx.defs.traps().find(t.definition), 504), World::tileCenter(t.x, t.y), t.owner);
    w.doors.erase(std::remove_if(w.doors.begin(), w.doors.end(), [](const Door& d) { return !d.blueprint && d.health <= 0; }),
                  w.doors.end());
    w.traps.erase(std::remove_if(w.traps.begin(), w.traps.end(), [](const Trap& t) { return !t.blueprint && t.health <= 0; }),
                  w.traps.end());
}

}  // namespace

bool doorBlocks(const World& w, int x, int y, PlayerId mover) {
    // Its keeper's and his allies' creatures pass unless it is locked or a barricade (0x4C8BD0; it opens
    // for a creature isAlly 0x4BF3D0 to its owner, 0x4A5EAD); enemies never.
    for (const Door& d : w.doors)
        if (d.x == x && d.y == y && !d.blueprint && (allied(w, d.owner, mover) ? d.locked || d.barricade : hostile(w, d.owner, mover)))
            return true;
    return false;
}

namespace {

void findSecretDoors(SystemContext& ctx) {
    World& w = ctx.world;
    if (!beginsTurn(w.tick, ctx.balance.workPeriodTicks)) return;
    for (Door& d : w.doors) {
        if (!d.hidden || d.blueprint) continue;
        for (const Creature& c : w.creatures) {
            const int cx = c.position.x / kTile, cy = c.position.y / kTile;
            if ((cx - d.x) * (cx - d.x) + (cy - d.y) * (cy - d.y) >= 16) continue;
            if (c.life.health < 1 || c.inCombat() || !hostile(ctx, d.owner, c.owner) || !clearLine(ctx, cx, cy, d.x, d.y)) continue;
            d.hidden = false;  // found (0x450ff0)
            break;
        }
    }
}

}  // namespace

// Guard Posts (Traps.kwd flag 0x800, CTrap::tick 0x4A85C7..0x4A8AA1): they
// fire nothing; every 8 turns a post tied to its keeper's nearest Guard Room
// looks for an enemy creature within GUARD_POST_REPORTING_DISTANCE_TILES it
// has a line to. What is needed there is the enemies' strength around it less
// 3/4 of the keeper's own (within 5 tiles); the room's guards - not workers,
// over a quarter of their health, with a way there - are sent one by one,
// each taking its threat off the need, until it is met.
// NATIVE POLICY: a guard is one doing the Guard job in that room; sent ones
// walk there as explorers and fight what they meet; the marker object (0x59)
// is not shown.
constexpr std::uint32_t kTrapGuardPost = 0x800;
void guardPosts(SystemContext& ctx) {
    World& w = ctx.world;
    if (!beginsTurn(w.tick, ctx.balance.workPeriodTicks, 8)) return;
    const int range = ctx.balance.variables.misc(data::Misc::GUARD_POST_REPORTING_DISTANCE_TILES, 7);
    const auto strength = [&](int x, int y, PlayerId side, bool enemies) {
        std::int64_t sum = 0;
        for (const Creature& c : w.creatures) {
            if (c.life.health < 1 || c.captive.place != Creature::Captivity::Place::None) continue;
            if (enemies ? !hostile(ctx, side, c.owner) : c.owner != side) continue;
            if (std::max(std::abs(c.position.x / kTile - x), std::abs(c.position.y / kTile - y)) <= 5) sum += ctx.statsOf(c).threat;
        }
        return sum;
    };
    for (const Trap& t : w.traps) {
        const auto rule = ctx.balance.traps.find(static_cast<std::uint8_t>(t.definition));
        if (t.blueprint || rule == ctx.balance.traps.end() || !(rule->second.flags & kTrapGuardPost)) continue;
        std::int32_t room = -1;
        int nearest = INT_MAX;
        for (std::size_t i = 0; i < w.rooms.size(); ++i) {
            const Room& r = w.rooms[i];
            if (r.owner != t.owner || ctx.balance.kindOf(r.definition) != ctx.balance.guardRoom || r.tiles.empty()) continue;
            const int d = std::abs(r.tiles.front() % w.width - t.x) + std::abs(r.tiles.front() / w.width - t.y);
            if (d < nearest) { nearest = d; room = std::int32_t(i); }
        }
        if (room < 0) continue;
        for (const Creature& e : w.creatures) {
            const int ex = e.position.x / kTile, ey = e.position.y / kTile;
            if (std::max(std::abs(ex - t.x), std::abs(ey - t.y)) > range || e.life.health < 1 ||
                e.captive.place != Creature::Captivity::Place::None || !hostile(ctx, t.owner, e.owner) || !clearLine(ctx, t.x, t.y, ex, ey))
                continue;
            std::int64_t need = strength(ex, ey, t.owner, true) - strength(ex, ey, t.owner, false) * 3 / 4;
            for (Creature& g : w.creatures) {
                if (need <= 0) break;
                if (g.owner != t.owner || g.job.kind != JobKind::Guard || g.job.tile < 0 || w.tiles[std::size_t(g.job.tile)].roomIndex != room ||
                    isWorker(ctx, g) || g.life.health * 4 <= ctx.statsOf(g).hp)
                    continue;
                if (walkTo(ctx, g, JobKind::Explore, ey * w.width + ex)) need -= ctx.statsOf(g).threat;
            }
            break;  // the first one it sees
        }
    }
}

void runDefences(SystemContext& ctx) {
    guardPosts(ctx);
    findSecretDoors(ctx);
    upkeep(ctx);
    breakDoors(ctx);
    runTraps(ctx);
    magicDoors(ctx);
    disarm(ctx);
    runBoulders(ctx);
}

}  // namespace dk2::game
