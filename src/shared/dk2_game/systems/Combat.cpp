// Fights between enemies (heroes, keepers not allied, never neutrals): target
// choice, melee, creatures' own spells, fear and fleeing, experience.
//
// From the original (DKII-DX.exe, read with REA/Ghidra):
// - targets: the nearest enemy within sight, rounded to whole tiles (0xec8;
//   0x45cb00), kept while dist^2 / 3 < sight^2 and the line is clear;
//   fight style 0 (Imp, Jack) fights too, by its own selector (0x45BDF0) - an Imp sees one tile, hears nothing;
// - melee: ready when last == 0 or last + recharge < now in original turns
//   (0x48c9b0; recharge = Creatures.kwd 0xef8 x 4), the recharge divided by
//   the creature's speed factor (haste); damage = meleeDamage at its level
//   (0x494d00) through the health change (0x4b2ce0, systems/Defeated.cpp);
// - spells (0x45cb00): of its three slots (Creatures.kwd 0xdc4) those its
//   level unlocks; none with flag 0x1; a ready defensive spell goes to an
//   own fighter below a quarter of its health in sight (or to itself, for
//   self-only ones not already active); else the attack spell ready longest
//   is cast when the target is in its range (CreatureSpells.kwd 0xd0) and
//   in line; melee when there is none, or within a tile (not support style);
//   a cast stamps the slot (0x48c800) and hits with the spell's data1/data2
//   (0x4984d0, systems/Shots.cpp);
// - fear (0x45e4f0, each turn): fear = the threat pushed onto it last turn x
//   min(10, tiles from its heart) / 10; a fighter splits its threat evenly
//   over the enemies it is engaged with (its target and those attacking it)
//   that can see it; over its fear three turns running it flees (0x45ec80);
//   flag 0x40000 never; a non-fighter attacked by anything but a worker at
//   once. A fleeing creature runs about dist + 2 tiles away from the threat,
//   to its keeper's land if any within 5x5 (0x4764a0), and each turn stops
//   with 5% chance (then fights again if it still sees an enemy);
// - experience: expPerSecond per turn while fighting a creature (0x47a870);
// - health: once a second on its keeper's land it regains its own-land
//   regeneration (0x488930).
// An enemy is noticed seen (sight, a clear line) or heard (0x45AFF0: within
// hearing along the walkable way). NATIVE POLICY option: Policy::
// answerStruckSeconds (game.toml [policy] answer_struck_seconds) lets one
// that notices nobody turn on what hit it - off, as in the original, where an
// archer out of sight and hearing goes unanswered; Imps see one tile and do not hear; no possession
// or combat-pit modifiers; a spell goes its slot's cast delay after the decision; the movement
// spells' gates (0x471630, 0x476d30) are not ported; melee reach =
// meleeRange + a quarter tile for the target's body.
#include "dk2_game/CreatureGrid.h"
#include "dk2_game/systems/CombatSystems.h"
#include "dk2_game/systems/CreaturesSystems.h"
#include "dk2_game/systems/EconomySystems.h"
#include "dk2_game/systems/LevelSystems.h"
#include "dk2_game/systems/RoomsSystems.h"

#include <algorithm>
#include <cstdio>
#include <unordered_map>
#include <array>
#include <bitset>
#include <climits>
#include <cmath>
#include <cstdlib>

namespace dk2::game {
// 0x4991D0: two separately rounded bonuses, after the facing bonus.
std::int32_t meleeWithCrypt(const SystemContext& ctx, PlayerId attacker, std::int32_t damage) {
    const auto scale = [](std::int32_t value, int percent) { return std::int32_t(std::int64_t(value) * percent / 100); };
    damage = scale(damage, 100 + 10 * cryptPower(ctx, attacker, CryptPower::Strike));
    return scale(damage, 100 + 15 * cryptPower(ctx, attacker, CryptPower::GreaterStrike));
}

void receiveFear(const SystemContext& ctx, Creature& target, std::int32_t share) {
    target.fight.tempFear += std::int64_t(share) * (10 - cryptPower(ctx, target.owner, CryptPower::Courage)) / 10; // 0x45C5D0
}

namespace {

constexpr std::int64_t kBodyRadius = kTile / 4;
constexpr std::uint32_t kCastsNoSpells = 0x1, kNeverAfraid = 0x40000;
constexpr std::uint8_t kFleeTurns = 3;
constexpr std::uint32_t kStopFleeingPercent = 5;
constexpr std::int32_t kSupportStyle = 4;

std::int64_t distance2(const Creature& a, const Creature& b) {
    const std::int64_t dx = a.position.x - b.position.x, dy = a.position.y - b.position.y;
    return dx * dx + dy * dy;
}
int tileX(const Creature& c) { return c.position.x / kTile; }
int tileY(const Creature& c) { return c.position.y / kTile; }

// By id (unique): w.creatures is nearly always in id order (born at its end), so a binary search
// first, everyone only when that misses (one put back from the hand stands out of order).
Creature* find(World& w, EntityId id) {
    const auto it = std::lower_bound(w.creatures.begin(), w.creatures.end(), id, [](const Creature& c, EntityId v) { return c.id < v; });
    if (it != w.creatures.end() && it->id == id) return &*it;
    for (Creature& c : w.creatures) if (c.id == id) return &c;
    return nullptr;
}

// Can be hit and chosen as a target: alive, free, not carried, not a chicken, not invisible.
bool targetable(const Creature& c, std::uint64_t now) {
    return c.life.health > 0 && !c.chickened(now) && c.carriedBy == 0 && c.captive.place == Creature::Captivity::Place::None &&
           now >= c.effects.invisibleUntil && now >= c.arrivingUntil && c.departingSince == 0;  // Horny coming or going: no (state flag 0x10)
}

// Who fights whom: pit fighters only each other in the same pit, whoever
// owns them (0x4D8100); everyone else hostile keepers' and heroes' creatures.
bool foes(const SystemContext& ctx, const Creature& a, const Creature& b) {
    const World& w = ctx.world;
    if (a.pitTile >= 0 || b.pitTile >= 0)
        return a.pitTile >= 0 && b.pitTile >= 0 && a.id != b.id && w.tiles[a.pitTile].roomIndex == w.tiles[b.pitTile].roomIndex;
    return hostile(ctx, a.owner, b.owner);
}

bool sees(const SystemContext& ctx, const Creature& viewer, const Creature& o) {
    // NATIVE POLICY: an enemy it found no path to (one in the rock) is passed
    // over for a while, not chased every turn.
    if (o.id == viewer.fight.unreachable && ctx.world.tick < viewer.fight.unreachableUntil) return false;
    const bool worker = viewer.definition == ctx.balance.workerCreature;  // an Imp sees one tile when choosing a fight (0x45CB00)
    const std::int64_t sight = std::int64_t(worker ? 1 : ctx.statsOf(viewer).sightTiles) * kTile;
    return distance2(viewer, o) / 3 < sight * sight && clearLine(ctx, tileX(viewer), tileY(viewer), tileX(o), tileY(o));
}

// Heard (0x45AFF0): within its hearing along the way it would walk - the
// sound goes round corridors, not through rock.
bool hears(SystemContext& ctx, const Creature& viewer, const Creature& o) {
    if (viewer.definition == ctx.balance.workerCreature) return false;  // an Imp does not hear (0x45CB00)
    const std::int64_t hear = std::int64_t(ctx.statsOf(viewer).hearTiles) * kTile;
    if (hear <= 0 || distance2(viewer, o) >= hear * hear) return false;  // farther in a straight line: farther walking too
    if (tileX(viewer) == tileX(o) && tileY(viewer) == tileY(o)) return true;
    thread_local std::vector<std::int32_t> path;
    return ctx.paths.find(ctx.world, tileX(viewer), tileY(viewer), tileX(o), tileY(o), viewer.owner, path, 400, ctx.statsOf(viewer).flags) &&
           std::int64_t(path.size()) * kTile < hear;
}

bool notices(SystemContext& ctx, const Creature& viewer, const Creature& o) { return sees(ctx, viewer, o) || hears(ctx, viewer, o); }

void stopAndFace(Creature& c, const Creature& at) {
    c.motion.activity = Activity::Idle;
    c.motion.path.clear();
    c.motion.heading = static_cast<float>(det::atan2(double(at.position.y - c.position.y), double(at.position.x - c.position.x)));
}

// Recharges in turns, shortened by haste (the 1/4096 speed divisor of 0x48c800).
bool ready(const SystemContext& ctx, const Creature& c, std::uint64_t last, std::int64_t rechargeTurns, std::uint64_t turn) {
    if (!last) return true;
    // 0x48C800 / 0x48C9B0: work enhancement adds to the base recharge divisor.
    const int rate = std::max(c.speedPercent(ctx.world.tick), 1) * 4096 + 100 * cryptWorkBonus(ctx, c.owner);
    return last + std::uint64_t(rechargeTurns * 100 * 4096 / rate) < turn;
}

// The centre tile of each keeper's heart, for fear.
std::vector<std::pair<int, int>> heartTiles(const SystemContext& ctx) {
    const World& w = ctx.world;
    std::vector<std::pair<int, int>> at(256, {-1, -1});
    for (const Room& r : w.rooms) {
        if (ctx.balance.kindOf(r.definition) != ctx.balance.heartRoom || r.tiles.empty()) continue;
        long sx = 0, sy = 0;
        for (const std::int32_t t : r.tiles) { sx += t % w.width; sy += t / w.width; }
        at[r.owner] = {int(sx / long(r.tiles.size())), int(sy / long(r.tiles.size()))};
    }
    return at;
}

// --- fear -----------------------------------------------------------------

// Who fights whom, while Combat's turn over the creatures runs: for each target, the creatures (their
// places in w.creatures, in order) that took it up since the turn began. Asking looks at those alone
// and keeps the ones still fighting it - the same creatures, in the same order, as going through all
// of w.creatures for each asker did (a thousand creatures: a million looks a turn). One that takes a
// target during the turn is noted (noteAttacker). DK2_CHECK_ATTACKERS=1: every answer is compared
// with the full look, and the difference stops the run.
struct Attackers {
    std::unordered_map<EntityId, std::vector<std::uint32_t>> by;
    const Creature* base = nullptr;
    std::size_t count = 0;
    void build(World& w) {
        by.clear();
        base = w.creatures.data();
        count = w.creatures.size();
        for (std::uint32_t i = 0; i < w.creatures.size(); ++i)
            if (w.creatures[i].job.kind == JobKind::Fight) by[EntityId(w.creatures[i].job.target)].push_back(i);
    }
    const std::vector<std::uint32_t>& of(World& w, EntityId target) {
        if (base != w.creatures.data() || count != w.creatures.size()) build(w);  // creatures came or went: their places changed
        static const std::vector<std::uint32_t> none;
        const auto it = by.find(target);
        return it != by.end() ? it->second : none;
    }
};
thread_local Attackers* attackersNow = nullptr;

// `c` has just taken its target (c.job.target).
void noteAttacker(World& w, const Creature& c) {
    if (attackersNow == nullptr || c.job.kind != JobKind::Fight) return;
    attackersNow->of(w, 0);  // (the places still true)
    std::vector<std::uint32_t>& list = attackersNow->by[EntityId(c.job.target)];
    const std::uint32_t i = std::uint32_t(&c - w.creatures.data());
    const auto at = std::lower_bound(list.begin(), list.end(), i);
    if (at == list.end() || *at != i) list.insert(at, i);
}

std::vector<Creature*> attackersOf(World& w, const Creature& c) {
    std::vector<Creature*> out;
    if (attackersNow != nullptr) {
        for (const std::uint32_t i : attackersNow->of(w, c.id))
            if (Creature& o = w.creatures[i]; o.job.kind == JobKind::Fight && o.job.target == c.id) out.push_back(&o);
        static const bool kCheck = std::getenv("DK2_CHECK_ATTACKERS") != nullptr;
        if (!kCheck) return out;
        std::vector<Creature*> all;
        for (Creature& o : w.creatures)
            if (o.job.kind == JobKind::Fight && o.job.target == c.id) all.push_back(&o);
        if (all != out) {
            std::fprintf(stderr, "attackersOf(%u) at tick %llu: %zu by the index, %zu by looking at all\n", unsigned(c.id),
                         static_cast<unsigned long long>(w.tick), out.size(), all.size());
            std::abort();
        }
        return out;
    }
    for (Creature& o : w.creatures)
        if (o.job.kind == JobKind::Fight && o.job.target == c.id) out.push_back(&o);
    return out;
}

void updateFear(SystemContext& ctx) {
    World& w = ctx.world;
    const auto hearts = heartTiles(ctx);
    for (Creature& c : w.creatures) {
        const auto [hx, hy] = hearts[c.owner];
        const int d = hx < 0 ? 10 : std::min(10, std::max(std::abs(tileX(c) - hx), std::abs(tileY(c) - hy)));
        c.fight.fear = c.fight.tempFear * d / 10;
        c.fight.tempFear = 0;
    }
    // Who attacks whom, once (nothing here changes a job), in w.creatures order as attackersOf gives it.
    std::unordered_map<EntityId, std::vector<Creature*>> attackers;
    for (Creature& o : w.creatures)
        if (o.job.kind == JobKind::Fight) attackers[EntityId(o.job.target)].push_back(&o);
    for (Creature& c : w.creatures) {
        if (!canFight(c, w.tick) || c.job.kind != JobKind::Fight) continue;
        const auto at = attackers.find(c.id);
        std::vector<Creature*> engaged = at != attackers.end() ? at->second : std::vector<Creature*>{};
        if (Creature* t = find(w, c.job.target); t != nullptr && std::find(engaged.begin(), engaged.end(), t) == engaged.end())
            engaged.push_back(t);
        if (engaged.empty()) continue;
        std::int32_t share = ctx.statsOf(c).threat / std::int32_t(engaged.size());
        const int threat = cryptPower(ctx, c.owner, CryptPower::Threat);
        share = std::int64_t(share) * (10 + 3 * threat) / 10;
        // 0x45E667: index 5 enables this step; index 4 is the multiplier.
        if (cryptPower(ctx, c.owner, CryptPower::ThreatGate))
            share = std::int64_t(share) * (10 + 4 * threat) / 10;
        for (Creature* o : engaged)
            if (hostile(ctx, c.owner, o->owner) && sees(ctx, *o, c)) receiveFear(ctx, *o, share);
    }
}

// A tile about dist + 2 away from the threat, the keeper's own in a 5x5
// window if possible (0x4764a0), with a path; false: nowhere to go.
bool runFromTile(SystemContext& ctx, Creature& c, int fromX, int fromY) {
    World& w = ctx.world;
    const int cx = tileX(c), cy = tileY(c);
    double dx = cx - fromX, dy = cy - fromY;
    const double len = std::sqrt(dx * dx + dy * dy);
    if (len < 1e-6) { dx = det::cos(c.motion.heading); dy = det::sin(c.motion.heading); }
    else { dx /= len; dy /= len; }
    const int away = int(std::lround(len)) + 2;
    const int px = cx + int(std::lround(dx * away)), py = cy + int(std::lround(dy * away));
    const auto tryTile = [&](int x, int y, bool own) {
        if ((x == cx && y == cy) || !w.inside(x, y) || ctx.rules[w.tile(x, y).terrain].solid) return false;
        if (own && w.tile(x, y).owner != c.owner) return false;
        return ctx.paths.find(w, cx, cy, x, y, c.owner, c.motion.path, 2000, ctx.statsOf(c).flags);
    };
    bool found = false;
    for (int pass = 0; pass < 2 && !found; ++pass)
        for (int j = -2; j <= 2 && !found; ++j)
            for (int i = -2; i <= 2 && !found; ++i) found = tryTile(px + i, py + j, pass == 0);
    for (int k = 0; k < 25 && !found; ++k)
        found = tryTile(cx + w.rng.range(-away, away), cy + w.rng.range(-away, away), false);
    if (!found) return false;
    c.motion.next = 0;
    c.motion.activity = Activity::Walking;
    return true;
}

bool runFrom(SystemContext& ctx, Creature& c, const Creature& threat) { return runFromTile(ctx, c, tileX(threat), tileY(threat)); }

void startFleeing(SystemContext& ctx, Creature& c, Creature& threat) {
    raiseCreatureEvent(ctx.world, c, std::uint8_t(data::TriggerCondition::CreatureAfraid));  // 0x489BBD
    c.job = Job{JobKind::Flee, -1, -1, ctx.world.tick};
    c.job.target = threat.id;
    c.fight.overThreat = 0;
    if (!runFrom(ctx, c, threat)) c.motion.activity = Activity::Idle;
}

void decideFleeing(SystemContext& ctx) {
    World& w = ctx.world;
    for (Creature& c : w.creatures) {
        if (!canFight(c, w.tick) || c.job.kind == JobKind::Flee) continue;
        const CreatureStats& s = ctx.statsOf(c);
        std::vector<Creature*> attackers = attackersOf(w, c);
        Creature* threat = c.job.kind == JobKind::Fight ? find(w, c.job.target) : nullptr;
        if (threat == nullptr && !attackers.empty()) threat = attackers.front();
        if (threat == nullptr) { c.fight.overThreat = 0; continue; }
        if ((s.flags & kNeverAfraid) || c.pitTile >= 0) c.fight.overThreat = 0;  // pit fighters never flee (0x45EC80)
        else if (c.fight.fear > s.fear) c.fight.overThreat = std::min<std::uint8_t>(kFleeTurns, c.fight.overThreat + 1);
        else c.fight.overThreat = 0;
        if (s.fightStyle == 0 && std::any_of(attackers.begin(), attackers.end(), [&](const Creature* a) {
                return a->definition != ctx.balance.workerCreature;
            }))
            c.fight.overThreat = kFleeTurns;
        if (c.fight.overThreat >= kFleeTurns) startFleeing(ctx, c, *threat);
    }
}

void flee(SystemContext& ctx, Creature& c) {
    World& w = ctx.world;
    if (c.job.target == 0) {  // running from a place (a tremor): until it arrives
        if (c.motion.activity != Activity::Walking) c.job = Job{};
        return;
    }
    Creature* threat = find(w, c.job.target);
    if (w.rng.below(100) < kStopFleeingPercent || threat == nullptr || !targetable(*threat, w.tick)) {
        c.job = Job{};
        return;
    }
    if (c.motion.activity == Activity::Walking) return;
    if (!sees(ctx, c, *threat) || !runFrom(ctx, c, *threat)) c.job = Job{};  // safe, or cornered: fight again
}

// --- spells ----------------------------------------------------------------

struct Cast { int slot = -1; Creature* on = nullptr; const CreatureSpellRule* rule = nullptr; };

// Whether a self buff is already running (casting it again would be wasted).
bool buffRunning(const SystemContext& ctx, const Creature& c, const CreatureSpellRule& rule, std::uint64_t now) {
    const auto shot = ctx.balance.shots.find(rule.shot);
    if (shot == ctx.balance.shots.end()) return true;
    switch (shot->second.process) {
    case 0x04: return now < c.effects.speedUntil;
    case 0x05: return now < c.effects.armourUntil;
    case 0x0A: return now < c.effects.invulnerableUntil;
    case 0x14: return now < c.effects.invisibleUntil;
    default: return c.life.health >= ctx.statsOf(c).hp;  // heals
    }
}

// The nearest own fighter in sight below a quarter of its health.
Creature* hurtAlly(SystemContext& ctx, Creature& c) {
    World& w = ctx.world;
    Creature* best = nullptr;
    std::int64_t bestD = INT64_MAX;
    for (Creature& o : w.creatures) {
        if (o.owner != c.owner || !targetable(o, w.tick) || !o.inCombat()) continue;
        if (o.life.health >= ctx.statsOf(o).hp / 4 || (&o != &c && !sees(ctx, c, o))) continue;
        if (const std::int64_t d = distance2(c, o); d < bestD) { bestD = d; best = &o; }
    }
    return best;
}

Cast chooseSpell(SystemContext& ctx, Creature& c, Creature& enemy, std::uint64_t turn) {
    const CreatureStats& s = ctx.statsOf(c);
    Cast defensive, attack;
    std::uint64_t oldest = UINT64_MAX;
    if (s.flags & kCastsNoSpells) return {};
    for (int j = 0; j < 3; ++j) {
        const CreatureStats::Spell& slot = s.spells[j];
        if (slot.spell == 0 || slot.minLevel > c.level) continue;
        const auto it = ctx.balance.creatureSpells.find(std::uint8_t(slot.spell));
        if (it == ctx.balance.creatureSpells.end()) continue;
        const CreatureSpellRule& rule = it->second;
        const std::int64_t recharge = std::int64_t(rule.rechargeX4096) * 4 >> 12;
        const std::uint64_t last = c.fight.lastCastTurn[j];
        if (!ready(ctx, c, last, recharge, turn)) continue;
        if (rule.has(CreatureSpellRule::kDefensive) && defensive.slot < 0) {
            Creature* on = rule.has(CreatureSpellRule::kSelfOnly) ? (buffRunning(ctx, c, rule, ctx.world.tick) ? nullptr : &c)
                                                                  : hurtAlly(ctx, c);
            if (on != nullptr) defensive = {j, on, &rule};
        } else if (rule.has(CreatureSpellRule::kAttack) && last + std::uint64_t(recharge) < oldest) {
            oldest = last + std::uint64_t(recharge);
            attack = {j, &enemy, &rule};
        }
    }
    if (defensive.slot >= 0) return defensive;
    if (attack.slot >= 0 && distance2(c, enemy) < std::int64_t(kTile) * kTile && s.fightStyle != kSupportStyle) return {};
    return attack;
}

bool inRange(SystemContext& ctx, const Creature& c, const Creature& on, std::int64_t reach) {
    return distance2(c, on) <= reach * reach && clearLine(ctx, tileX(c), tileY(c), tileX(on), tileY(on));
}

// Attacked (0x45AA20, as the blow or the spell is launched): a fighter with nobody to fight turns on
// its attacker at once; one with another target only when that target has two or more on it, itself
// among them - alone on its target it keeps it.
void struck(const SystemContext& ctx, Creature& victim, const Creature& by) {
    if (&victim == &by || !hostile(ctx, by.owner, victim.owner)) return;
    victim.fight.struckBy = by.id;
    victim.fight.struckAt = ctx.world.tick;
    if (victim.job.kind != JobKind::Fight || victim.job.heart != 0 || victim.job.target == by.id || !victim.willFight || victim.pitTile >= 0 ||
        !canFight(victim, ctx.world.tick))
        return;
    bool present = false;
    int onIt = 0;
    for (const Creature& o : ctx.world.creatures) {
        present |= o.id == victim.job.target && targetable(o, ctx.world.tick);
        onIt += o.job.kind == JobKind::Fight && o.job.heart == 0 && o.job.target == victim.job.target;
    }
    if (present && onIt < 2) return;
    victim.job.target = by.id;
    noteAttacker(ctx.world, victim);
    victim.motion.path.clear();
    victim.motion.activity = Activity::Idle;
}

// A melee blow (CCreature::processDealDamage 0x4999B0, as Flame decompiles
// it): from the side or behind it does more - the angle between where the
// target faces and where the blow comes from, in 2048ths of a turn folded
// to 0..1023, over 20; above 15 that many % more (up to +51% from behind).
// A sleeper it hits wakes. NATIVE POLICY (bug fix): Flame's backstab fix (the angle
// relative to the target's facing; the original compares the blow's own
// world angle). The Monk's no-resurrection mark is not ported.
void meleeBlow(SystemContext& ctx, Creature& c, Creature& target, std::int32_t damage) {
    const double dx = double(c.position.x) - target.position.x, dy = double(c.position.y) - target.position.y;
    constexpr double pi = 3.141592653589793;
    int angle;
    if (ctx.balance.policy.fixBackstabAngle != 0) {
        const double from = det::atan2(dy, dx);
        const double off = std::fabs(std::remainder(double(target.motion.heading) - from, 2 * pi));
        angle = int(off / pi * 1023.0);  // 0 face to face .. pi behind
    } else {
        // Flame's processDealDamage with backstab_fix disabled:
        // calcNegYAngle2048 on the attack vector alone, then fold.
        angle = int(std::lround(det::atan2(dx, -dy) * (1024 / pi))) & 0x7ff;
        if (angle > 0x3ff) angle = (2046 - angle) & 0x3ff;
    }
    const int byTwenty = angle / 20;
    if (byTwenty > 15) damage += damage * byTwenty / 100;
    damage = meleeWithCrypt(ctx, c.owner, damage);
    if (target.job.kind == JobKind::Sleep) {
        target.job = Job{};
        target.motion.activity = Activity::Idle;
    }
    struck(ctx, target, c);
    ctx.world.addSound(data::DefinitionKind::Creatures, c.definition, SoundEvent::Attack, c.position);  // 214: in every creature's map (inferred: its swing)
    ctx.world.addSound(data::DefinitionKind::Creatures, target.definition, SoundEvent::Hit, target.position);
    hurtCreature(ctx, target, damage, c.owner);
    // Horny's blow (0x498E30): a Stone Knight takes it twice; a slain one sends it wandering.
    if (ctx.statsOf(c).flags & creature_flag::kHornedReaper) {
        if (isDefinition(target.definition, ctx.balance.ids.stoneKnight) && target.life.health > 0) target.life.health -= damage;
        if (target.life.health <= 0) { c.job = Job{}; c.motion.activity = Activity::Idle; }
    }
}


void release(SystemContext& ctx, Creature& c, const Cast& k) {
    struck(ctx, *k.on, c);
    if (const auto shot = ctx.balance.shots.find(k.rule->shot); shot != ctx.balance.shots.end())
        launchShot(ctx, shot->second, k.rule->data1, k.rule->data2, c, *k.on, k.rule->rangeX4096);
}

// Casting (0x4969D0 / 0x498870): the recharge counts from the decision; the shot goes its slot's
// cast delay (Creatures.kwd 0xDC4 + 0x18 i + 0x10, seconds x 4096) plus one turn later, unless it is
// interrupted meanwhile. A possessed creature casts at once.
void cast(SystemContext& ctx, Creature& c, const Cast& k, std::uint64_t turn) {
    c.fight.lastCastTurn[k.slot] = std::max<std::uint64_t>(turn, 1);
    const std::int64_t delay = std::int64_t(ctx.statsOf(c).spells[k.slot].delayX4096) * 4 >> 12;  // turns
    if (delay <= 0 || c.possessed) { release(ctx, c, k); return; }
    c.fight.castSlot = std::int8_t(k.slot);
    c.fight.castTarget = k.on->id;
    c.fight.castAt = turn + std::uint64_t(delay) + 1;
}

// --- fighting --------------------------------------------------------------

// A guard on duty answers enemies within GUARD_ROOM_REPORTING_DISTANCE_TILES
// of its Guard Room's box (0x460B50), seen or not.
bool guarded(const SystemContext& ctx, const Creature& guard, const Creature& o) {
    const World& w = ctx.world;
    if (guard.job.kind != JobKind::Guard || guard.job.tile < 0) return false;
    const std::int32_t room = w.tiles[guard.job.tile].roomIndex;
    if (room < 0) return false;
    int x0 = w.width, y0 = w.height, x1 = -1, y1 = -1;
    for (const std::int32_t t : w.rooms[room].tiles) {
        x0 = std::min(x0, t % w.width); y0 = std::min(y0, t / w.width);
        x1 = std::max(x1, t % w.width); y1 = std::max(y1, t / w.width);
    }
    const int r = ctx.balance.guardReportTiles, x = tileX(o), y = tileY(o);
    return x >= x0 - r && x <= x1 + r && y >= y0 - r && y <= y1 + r;
}

// The owners whose creatures `c` could fight: hostile keepers' and heroes'; everyone's for a pit
// fighter (foes: those in the same pit, whoever owns them) - foes() says the rest.
const std::bitset<256>& foeOwners(const SystemContext& ctx, const Creature& c) {
    static const std::bitset<256> everyone = std::bitset<256>().set();
    if (c.pitTile >= 0) return everyone;
    // Per owner, made once a tick (alliances change between ticks, not in one).
    thread_local struct { const World* w = nullptr; std::uint64_t tick = ~0ull; std::bitset<256> made; std::array<std::bitset<256>, 256> of; } cache;
    if (cache.w != &ctx.world || cache.tick != ctx.world.tick) { cache.w = &ctx.world; cache.tick = ctx.world.tick; cache.made.reset(); }
    std::bitset<256>& out = cache.of[c.owner];
    if (!cache.made.test(c.owner)) {
        out.reset();
        for (int owner = 0; owner < 256; ++owner)
            if (hostile(ctx, c.owner, PlayerId(owner))) out.set(std::size_t(owner));
        cache.made.set(c.owner);
    }
    return out;
}

// How far `c` can notice anyone (sees: distance^2 / 3 under its sight; hears: under its hearing), for
// the creature grid's square; a guard on duty answers anyone near its room: no limit then.
const CreatureGrid* noticeGrid(const SystemContext& ctx, const Creature& c, std::int32_t& reach) {
    if (ctx.creatureGrid == nullptr || c.job.kind == JobKind::Guard) return nullptr;
    const bool worker = c.definition == ctx.balance.workerCreature;
    const CreatureStats& s = ctx.statsOf(c);
    const double sight = double(worker ? 1 : s.sightTiles) * kTile * 1.7320508075688772, hear = worker ? 0.0 : double(s.hearTiles) * kTile;
    reach = std::int32_t(std::ceil(std::max(sight, hear))) + 2;
    return ctx.creatureGrid;
}

Creature* nearestEnemy(SystemContext& ctx, Creature& c) {
    World& w = ctx.world;
    Creature* target = nullptr;
    std::int64_t best = INT64_MAX;
    std::int32_t reach = 0;
    const CreatureGrid* grid = noticeGrid(ctx, c, reach);
    forNear(grid, w, c.position.x, c.position.y, reach, [&](const Creature& found) {
        Creature& o = const_cast<Creature&>(found);  // w.creatures' own element
        if (&o != &c && targetable(o, w.tick) && foes(ctx, c, o) && distance2(c, o) < best &&
            (notices(ctx, c, o) || guarded(ctx, c, o))) {
            best = distance2(c, o);
            target = &o;
        }
    }, &foeOwners(ctx, c));
    return target;
}

// The target a fighter picks (0x45cb00): the nearest enemy it is engaged
// with, else one chosen by its fight style (selectors 0x45b800 blitzer,
// 0x45b140 blocker, 0x45bad0 flanker, 0x45b500 support). Distances are in
// the original's tile^2 x 4096; S = sight^2 x 4096; an enemy of the other
// alignment counts 7/8 of its distance.
constexpr std::int32_t kBlitzer = 1, kBlocker = 2, kFlanker = 3;
constexpr std::uint32_t kIsEvil = 0x80, kIsGood = 0x100;
Creature* chooseTarget(SystemContext& ctx, Creature& c) {
    World& w = ctx.world;
    const CreatureStats& s = ctx.statsOf(c);
    Creature* engaged = nullptr;  // first pass: those it is already fighting
    std::int64_t nearest = INT64_MAX;
    for (Creature* o : attackersOf(w, c))
        if (targetable(*o, w.tick) && foes(ctx, c, *o) && notices(ctx, c, *o) && distance2(c, *o) < nearest) {
            nearest = distance2(c, *o);
            engaged = o;
        }
    if (engaged != nullptr) return engaged;
    const std::int64_t S = std::int64_t(s.sightTiles) * s.sightTiles * 4096;
    const auto engagedBy = [&](const Creature& t, bool melee) {  // own-side attackers of `t` by style
        int n = 0;
        for (const Creature* a : attackersOf(w, t)) {  // a count: its order is no matter
            if (a->owner != c.owner) continue;
            const std::int32_t style = ctx.statsOf(*a).fightStyle;
            n += melee ? (style == kBlitzer || style == kBlocker) : style == kSupportStyle;
        }
        return n;
    };
    // Having let a runner go, the blocker, flanker and support selectors pass over all who run for a
    // while (0x45B224, 0x45BBB4, 0x45B5E4); the blitzer's and the non-fighter's do not.
    const bool noRunners = w.tick < c.fight.avoidRunnersUntil && s.fightStyle >= kBlocker;
    Creature* best = nullptr;
    std::int64_t bestScore = INT64_MAX;
    std::int32_t reach = 0;
    const CreatureGrid* grid = noticeGrid(ctx, c, reach);
    forNear(grid, w, c.position.x, c.position.y, reach, [&](const Creature& found) {
        Creature& o = const_cast<Creature&>(found);  // w.creatures' own element
        if (&o == &c || !targetable(o, w.tick) || !foes(ctx, c, o) || !(notices(ctx, c, o) || guarded(ctx, c, o))) return;
        if (noRunners && o.job.kind == JobKind::Flee) return;
        std::int64_t d = distance2(c, o) / kTile;
        const std::uint32_t mine = s.flags, theirs = ctx.statsOf(o).flags;
        if (((mine & kIsGood) && (theirs & kIsEvil)) || ((mine & kIsEvil) && (theirs & kIsGood))) d = d * 7 / 8;
        std::int64_t score = d;
        switch (s.fightStyle) {
        case kBlitzer: score += ctx.statsOf(o).fightStyle == kSupportStyle ? 0 : S; break;  // hunts supports
        case kFlanker: {
            const int melee = engagedBy(o, true), support = engagedBy(o, false);
            score += melee ? melee * S : support ? (support + 8) * S : 17 * S;
            break;
        }
        case kSupportStyle: {
            const int melee = engagedBy(o, true);
            score += melee ? melee * S : 9 * S;  // behind its own melee
            break;
        }
        default: break;  // blocker: the nearest
        }
        if (score < bestScore) { bestScore = score; best = &o; }
    }, &foeOwners(ctx, c));
    return best;
}

// While its keeper's banner is up a creature farther than CALL_TO_ARMS_FIGHT_DISTANCE_TILES from its
// tile's centre takes up no fight (0x45A6D0 with no target yet: canFight's banner test); one already
// fighting fights on (0x45E9F0 asks only those not in a fight).
bool heldByCallToArms(const SystemContext& ctx, const Creature& c) {
    const Player* p = ctx.world.player(c.owner);
    if (p == nullptr || p->callToArmsTile < 0) return false;
    const Fixed3 at = World::tileCenter(p->callToArmsTile % ctx.world.width, p->callToArmsTile / ctx.world.width);
    const std::int64_t reach = std::int64_t(ctx.balance.callToArmsFightTiles) * kTile;
    return distanceSquaredQ12(c.position, at) > reach * reach / kTile;
}

// Low on health (0x45eda0): under a sixth of its maximum, more than 5 tiles
// from its own heart, not fearless (flag 0x40000), and a hero only with
// flag 0x10 (return to hero lair).
constexpr std::uint8_t kReturnToHeroLair = 0x10;
bool lowHealth(const SystemContext& ctx, const Creature& c) {
    const CreatureStats& s = ctx.statsOf(c);
    if ((c.hero && !(c.heroFlags & kReturnToHeroLair)) || (s.flags & kNeverAfraid) || c.life.health * 6 >= s.hp) return false;
    for (const Room& r : ctx.world.rooms)
        if (r.owner == c.owner && ctx.balance.kindOf(r.definition) == ctx.balance.heartRoom && !r.tiles.empty()) {
            const std::int32_t h = r.tiles[r.tiles.size() / 2];
            return std::max(std::abs(tileX(c) - h % ctx.world.width), std::abs(tileY(c) - h / ctx.world.width)) > 5;
        }
    return true;  // no heart: nowhere it is safe
}

// The retreat (0x4611d0): to its lair to sleep and heal, else beside its
// heart, else away from what it fought.
void retreat(SystemContext& ctx, Creature& c, const Creature* from) {
    World& w = ctx.world;
    c.job = Job{};
    if (c.hero) {  // to the first hero-lair action point it can reach, to heal (0x4611d0 -> state 0x10A)
        for (const data::ActionPoint& ap : w.actionPoints)
            if ((ap.flags & 0x1) && walkTo(ctx, c, JobKind::HeroMove, ap.y1 * w.width + ap.x1)) { c.healing = true; return; }
    }
    if (c.life.lairTile >= 0 && walkTo(ctx, c, JobKind::Sleep, c.life.lairTile)) return;
    for (const Room& r : w.rooms)
        if (r.owner == c.owner && ctx.balance.kindOf(r.definition) == ctx.balance.heartRoom && !r.tiles.empty()) {
            const std::int32_t h = r.tiles[r.tiles.size() / 2];
            const int sx = w.rng.below(2) ? 2 : -2, sy = w.rng.below(2) ? 2 : -2;
            if (ctx.paths.find(w, tileX(c), tileY(c), h % w.width + sx, h / w.width + sy, c.owner, c.motion.path, 4000, ctx.statsOf(c).flags)) {
                c.motion.next = 0;
                c.motion.activity = Activity::Walking;
                return;
            }
        }
    if (from != nullptr) runFrom(ctx, c, *from);
}

// Walk towards `target` until within `reach`; re-plans when idle or each second.
void closeIn(SystemContext& ctx, Creature& c, Creature& target) {
    World& w = ctx.world;
    if (c.motion.activity == Activity::Walking && !beginsSecond(w.tick)) return;
    const int cx = tileX(c), cy = tileY(c), tx = tileX(target), ty = tileY(target);
    if (cx == tx && cy == ty) {  // same tile: step in, up to where the bodies touch (inside its reach), not onto it
        c.motion.activity = Activity::Idle;
        const double dx = double(target.position.x - c.position.x), dy = double(target.position.y - c.position.y);
        const double d = std::sqrt(dx * dx + dy * dy);
        const double touch = std::min((ctx.statsOf(c).width + ctx.statsOf(target).width) / 2.0,
                                      double(ctx.statsOf(c).meleeRange + kBodyRadius)) * 0.9;
        if (d > touch) {
            const double step = std::min(d / 4, d - touch);
            c.position.x += std::int32_t(std::lround(dx / d * step));
            c.position.y += std::int32_t(std::lround(dy / d * step));
        }
    } else if (ctx.paths.find(w, cx, cy, tx, ty, c.owner, c.motion.path, 4000, ctx.statsOf(c).flags)) {
        c.motion.next = 0;
        c.motion.activity = Activity::Walking;
    } else {
        c.job = Job{};  // unreachable: give up for now
        c.fight.unreachable = target.id;
        c.fight.unreachableUntil = w.tick + 10 * kTicksPerSecond;
    }
}

// --- Dungeon Hearts (systems/Heart.cpp) ----------------------------------------

// Walk to a tile or, when it cannot be stood on (the heart's inner tiles), next to it.
void walkNear(SystemContext& ctx, Creature& c, int x, int y) {
    World& w = ctx.world;
    if (c.motion.activity == Activity::Walking && !beginsSecond(w.tick)) return;
    for (int r = 0; r <= 2; ++r)
        for (int dy = -r; dy <= r; ++dy)
            for (int dx = -r; dx <= r; ++dx) {
                if (std::max(std::abs(dx), std::abs(dy)) != r) continue;
                if (ctx.paths.find(w, tileX(c), tileY(c), x + dx, y + dy, c.owner, c.motion.path, 4000, ctx.statsOf(c).flags)) {
                    c.motion.next = 0;
                    c.motion.activity = Activity::Walking;
                    return;
                }
            }
    c.job = Job{};
}

// The nearest hit point of an enemy heart it sees (0x45CB00).
bool heartInSight(const SystemContext& ctx, const Creature& c, PlayerId& keeper, Fixed3& at) {
    const std::int64_t sight = std::int64_t(ctx.statsOf(c).sightTiles) * kTile;
    std::int64_t best = INT64_MAX;
    for (const Player& p : ctx.world.players) {
        if (p.id < kFirstKeeper || !hostile(ctx, c.owner, p.id)) continue;
        for (const Fixed3& t : heartTargets(ctx, p.id)) {
            const std::int64_t dx = t.x - c.position.x, dy = t.y - c.position.y, d = dx * dx + dy * dy;
            if (d / 3 >= sight * sight || d >= best || !clearLine(ctx, tileX(c), tileY(c), t.x / kTile, t.y / kTile)) continue;
            best = d;
            keeper = p.id;
            at = t;
        }
    }
    return best != INT64_MAX;
}

// An enemy trap to break when there is no creature or heart to fight (0x45CB00 at 0x45D78B): the
// nearest one in sight and in a clear line that is armed and shown (not hidden from it, not Jack
// in the Box, not a guard post or magic door); creatures with flag 0x1 (imps, dwarves) only
// one right by them (within 0x800).
Trap* trapInSight(SystemContext& ctx, const Creature& c) {
    World& w = ctx.world;
    const std::int64_t sight = std::int64_t(ctx.statsOf(c).sightTiles) * kTile;
    const bool close = (ctx.statsOf(c).flags & 0x1u) != 0;
    Trap* best = nullptr;
    std::int64_t bestD = INT64_MAX;
    for (Trap& t : w.traps) {
        if (t.blueprint || t.health <= 0 || t.hidden || t.definition == ctx.balance.ids.jackInTheBoxTrap ||
            t.definition == ctx.balance.ids.guardPostTrap || t.definition == ctx.balance.magicDoorTrap || t.definition == ctx.balance.ids.spareDoorTrap ||
            !hostile(ctx, c.owner, t.owner))
            continue;
        const Fixed3 at = World::tileCenter(t.x, t.y);
        const std::int64_t dx = at.x - c.position.x, dy = at.y - c.position.y, d = dx * dx + dy * dy;
        if (d >= bestD || d >= (close ? std::int64_t(0x800) * 0x800 : sight * sight) || !clearLine(ctx, tileX(c), tileY(c), t.x, t.y)) continue;
        bestD = d;
        best = &t;
    }
    return best;
}

bool damageShot(const SystemContext& ctx, const CreatureSpellRule& rule) {
    const auto shot = ctx.balance.shots.find(rule.shot);
    if (shot == ctx.balance.shots.end()) return false;
    switch (shot->second.process) {
    case 0x00: case 0x09: case 0x1C: case 0x1D: case 0x1F: return true;
    case 0x22: return shot->second.target != 1;
    default: return false;
    }
}

// Hits on a heart are plain health loss (0x4DA200); a heart is a big object:
// reach + 3/4 tile from its hit points (NATIVE POLICY).
void fightHeart(SystemContext& ctx, Creature& c, std::uint64_t turn, bool turnStart) {
    World& w = ctx.world;
    const CreatureStats& s = ctx.statsOf(c);
    PlayerId keeper = c.job.kind == JobKind::Fight ? c.job.heart : 0;
    std::vector<Fixed3> targets = keeper != 0 ? heartTargets(ctx, keeper) : std::vector<Fixed3>{};
    Fixed3 at{};
    if (targets.empty()) {
        if (c.job.kind == JobKind::Fight) c.job = Job{};
        // A thief at work (steal, escape) or a hero sent elsewhere leaves hearts alone.
        if (c.job.kind == JobKind::Steal || c.job.kind == JobKind::Escape || (c.hero && (c.objective == 13 || c.objective == 17)))
            return;
        if (!turnStart) return;
        if (!heartInSight(ctx, c, keeper, at)) {  // nor a heart: a trap
            if (Trap* t = trapInSight(ctx, c)) {
                c.job = Job{JobKind::AttackTrap, t->y * w.width + t->x, -1, w.tick};
                c.job.target = t->id;
                c.motion.path.clear();
                c.motion.activity = Activity::Idle;
            }
            return;
        }
        c.job = Job{JobKind::Fight, -1, -1, w.tick};
        c.job.heart = keeper;
        c.motion.path.clear();
        c.motion.activity = Activity::Idle;
    } else {
        std::int64_t best = INT64_MAX;
        for (const Fixed3& t : targets) {
            const std::int64_t dx = t.x - c.position.x, dy = t.y - c.position.y;
            if (dx * dx + dy * dy < best) { best = dx * dx + dy * dy; at = t; }
        }
    }
    const std::int64_t dx = at.x - c.position.x, dy = at.y - c.position.y, d2 = dx * dx + dy * dy;
    const auto face = [&] {
        c.motion.activity = Activity::Idle;
        c.motion.path.clear();
        c.motion.heading = static_cast<float>(det::atan2(double(dy), double(dx)));
    };
    if (turnStart && !(s.flags & kCastsNoSpells))  // an attack spell that hurts, in range and in line
        for (int j = 0; j < 3; ++j) {
            const CreatureStats::Spell& slot = s.spells[j];
            const auto it = ctx.balance.creatureSpells.find(std::uint8_t(slot.spell));
            if (slot.spell == 0 || slot.minLevel > c.level || it == ctx.balance.creatureSpells.end()) continue;
            const CreatureSpellRule& rule = it->second;
            const std::int64_t recharge = std::int64_t(rule.rechargeX4096) * 4 >> 12;
            if (!rule.has(CreatureSpellRule::kAttack) || !damageShot(ctx, rule) ||
                !ready(ctx, c, c.fight.lastCastTurn[j], recharge, turn))
                continue;
            if (d2 > std::int64_t(rule.rangeX4096) * rule.rangeX4096 || !clearLine(ctx, tileX(c), tileY(c), at.x / kTile, at.y / kTile)) continue;
            face();
            c.fight.lastCastTurn[j] = std::max<std::uint64_t>(turn, 1);
            damageHeart(ctx, keeper, rule.data1, c.owner);
            return;
        }
    const std::int64_t reach = s.meleeRange + kTile * 3 / 4;
    if (d2 > reach * reach) { walkNear(ctx, c, at.x / kTile, at.y / kTile); return; }
    face();
    if (!turnStart || !ready(ctx, c, c.life.lastMeleeTurn, s.meleeRechargeTurns, turn)) return;
    c.life.lastMeleeTurn = std::max<std::uint64_t>(turn, 1);
    damageHeart(ctx, keeper, meleeWithCrypt(ctx, c.owner, s.meleeDamage), c.owner);
}

// Breaking a trap (battle state 0xC7, 0x45F030): its attack spell from range if it has one that
// hurts (a direct hit, 0x4AC420), else in close (melee range + 0x400) and its melee blows, each
// the full damage off the trap's health (0x4B2CE0); until it breaks or is gone.
void fightTrap(SystemContext& ctx, Creature& c, std::uint64_t turn, bool turnStart) {
    World& w = ctx.world;
    const CreatureStats& s = ctx.statsOf(c);
    Trap* trap = nullptr;
    for (Trap& t : w.traps) if (t.id == c.job.target && !t.blueprint && t.health > 0) trap = &t;
    if (trap == nullptr) { c.job = Job{}; c.motion.activity = Activity::Idle; c.motion.path.clear(); return; }
    const Fixed3 at = World::tileCenter(trap->x, trap->y);
    const std::int64_t dx = at.x - c.position.x, dy = at.y - c.position.y, d2 = dx * dx + dy * dy;
    const auto face = [&] {
        c.motion.activity = Activity::Idle;
        c.motion.path.clear();
        c.motion.heading = static_cast<float>(det::atan2(double(dy), double(dx)));
    };
    if (turnStart && !(s.flags & kCastsNoSpells))
        for (int j = 0; j < 3; ++j) {
            const CreatureStats::Spell& slot = s.spells[j];
            const auto it = ctx.balance.creatureSpells.find(std::uint8_t(slot.spell));
            if (slot.spell == 0 || slot.minLevel > c.level || it == ctx.balance.creatureSpells.end()) continue;
            const CreatureSpellRule& rule = it->second;
            const std::int64_t recharge = std::int64_t(rule.rechargeX4096) * 4 >> 12;
            if (!rule.has(CreatureSpellRule::kAttack) || !damageShot(ctx, rule) ||
                !ready(ctx, c, c.fight.lastCastTurn[j], recharge, turn))
                continue;
            if (d2 > std::int64_t(rule.rangeX4096) * rule.rangeX4096 || !clearLine(ctx, tileX(c), tileY(c), trap->x, trap->y)) continue;
            face();
            c.fight.lastCastTurn[j] = std::max<std::uint64_t>(turn, 1);
            trap->health -= std::max(rule.data1, 0);
            return;
        }
    const std::int64_t reach = s.meleeRange + 0x400;
    if (d2 > reach * reach) { walkNear(ctx, c, trap->x, trap->y); return; }
    face();
    if (!turnStart || !ready(ctx, c, c.life.lastMeleeTurn, s.meleeRechargeTurns, turn)) return;
    c.life.lastMeleeTurn = std::max<std::uint64_t>(turn, 1);
    trap->health -= meleeWithCrypt(ctx, c.owner, s.meleeDamage);
    w.addSound(data::DefinitionKind::Creatures, c.definition, SoundEvent::Melee, c.position);
}

void fight(SystemContext& ctx, Creature& c, std::uint64_t turn, bool turnStart) {
    World& w = ctx.world;
    const CreatureStats& s = ctx.statsOf(c);
    if (c.job.kind == JobKind::AttackTrap) {  // a creature in sight comes first
        if (turnStart && c.willFight && nearestEnemy(ctx, c) != nullptr) c.job = Job{};
        else { fightTrap(ctx, c, turn, turnStart); return; }
    }
    if (c.job.kind == JobKind::Fight && c.job.heart != 0) {  // at a heart: an enemy creature in sight comes first
        if (turnStart && nearestEnemy(ctx, c) != nullptr) c.job = Job{};
        else { fightHeart(ctx, c, turn, turnStart); return; }
    }
    Creature* target = c.job.kind == JobKind::Fight ? find(w, c.job.target) : nullptr;
    if (target != nullptr && (!targetable(*target, w.tick) || !foes(ctx, c, *target))) target = nullptr;
    if (target == nullptr && c.job.kind == JobKind::Fight) {
        c.job = Job{};
        c.motion.activity = Activity::Idle;
        c.motion.path.clear();
    }
    // Picking again (0x45F925 in its fight state, 0x470EB3 chasing): each turn it is out of its blow's
    // reach of the one it is after, it picks afresh - those fighting it first, then by its style - and
    // goes for whoever that is. In reach it keeps its target; only being attacked moves it (struck).
    // [The original tests its attack's own range and line of sight, a spell's for a caster; ours the
    // blow's reach for all, so a caster standing off picks again a little more often.]
    // After one that runs (its flight; 0x45F000): past its side's CHASE_ENEMY_DURATION_SECONDS of it
    // (0x471134: heroes 3 s, the rest 7) it lets it go, and for 60 turns passes over all who run.
    if (target != nullptr && turnStart && c.willFight && c.pitTile < 0) {
        const std::int64_t reach = s.meleeRange + kBodyRadius;
        const bool far = distance2(c, *target) > reach * reach;
        // (Our flight is taken up again turn by turn, so a turn between two legs of it does not end the count.)
        if (!far || (target->job.kind == JobKind::Fight && target->job.target == c.id)) c.fight.chasedRunner = 0;
        else if (target->job.kind == JobKind::Flee) ++c.fight.chasedRunner;
        const std::int32_t seconds = c.owner == kGoodPlayer ? ctx.balance.variables.misc(data::Misc::GOOD_CREATURES_CHASE_ENEMY_DURATION_SECONDS, 3)
                                                             : ctx.balance.variables.misc(data::Misc::EVIL_CREATURES_CHASE_ENEMY_DURATION_SECONDS, 7);
        const std::uint32_t turnTicks = turnPeriod(ctx.balance.workPeriodTicks);
        Creature* next = target;
        if (c.fight.chasedRunner > seconds * std::int32_t(kTicksPerSecond / turnTicks)) {
            c.fight.chasedRunner = 0;
            c.fight.avoidRunnersUntil = w.tick + turnsToTicks(60, turnTicks);
            next = nullptr;
        } else if (far) {
            if (Creature* again = chooseTarget(ctx, c)) next = again;
        }
        if (next != target) {
            target = next;
            c.motion.path.clear();
            c.motion.activity = Activity::Idle;
            if (target != nullptr) { c.job.target = target->id; noteAttacker(w, c); }
            else c.job = Job{};
        }
    }
    if (lowHealth(ctx, c)) {  // low: it drops the fight and goes to heal (0x45cb00 / 0x4611d0)
        Creature* threat = target != nullptr ? target : turnStart ? nearestEnemy(ctx, c) : nullptr;
        if (threat != nullptr && c.motion.activity != Activity::Walking) retreat(ctx, c, threat);
        // NATIVE POLICY: cornered (no way off), it fights on.
        if (threat == nullptr || c.motion.activity == Activity::Walking) return;
        target = threat;
    }
    if (target == nullptr && turnStart && c.willFight && !heldByCallToArms(ctx, c) && (target = chooseTarget(ctx, c)) == nullptr &&
        c.fight.struckBy != 0 && w.tick - c.fight.struckAt < std::uint64_t(ctx.balance.policy.answerStruckSeconds) * kTicksPerSecond)
        if (Creature* by = find(w, c.fight.struckBy); by != nullptr && targetable(*by, w.tick) && foes(ctx, c, *by)) target = by;
    if (target != nullptr && c.job.kind != JobKind::Fight) {
        c.job = Job{JobKind::Fight, -1, -1, w.tick};
        c.job.target = target->id;
        noteAttacker(w, c);
        c.motion.path.clear();
        c.motion.activity = Activity::Idle;
    }
    if (target == nullptr) { fightHeart(ctx, c, turn, turnStart); return; }
    if (turnStart) addExperience(ctx, c, std::max(1, s.expPerSecond / 4));

    if (c.fight.castSlot >= 0) {  // a spell on its way: it stands facing its target until it goes
        const int slot = c.fight.castSlot;
        Creature* on = c.fight.castTarget == c.id ? &c : find(w, c.fight.castTarget);
        const auto rule = ctx.balance.creatureSpells.find(std::uint8_t(s.spells[slot].spell));
        if (on == nullptr || !targetable(*on, w.tick) || rule == ctx.balance.creatureSpells.end()) {
            c.fight.castSlot = -1;
        } else {
            if (on != &c) stopAndFace(c, *on);
            if (turnStart && turn >= c.fight.castAt) {
                c.fight.castSlot = -1;
                release(ctx, c, {slot, on, &rule->second});
            }
            return;
        }
    }
    const Cast spell = turnStart ? chooseSpell(ctx, c, *target, turn) : Cast{};
    if (spell.slot >= 0) {
        if (inRange(ctx, c, *spell.on, spell.on == &c ? 0 : spell.rule->rangeX4096)) {
            stopAndFace(c, *spell.on);
            cast(ctx, c, spell, turn);
        } else {
            closeIn(ctx, c, *spell.on);
        }
        return;
    }
    if (s.fightStyle == kSupportStyle) {  // between casts it keeps half its reach away (support style, 0x45b500 [inf])
        std::int64_t reach = 0;
        for (const CreatureStats::Spell& slot : s.spells)
            if (const auto it = ctx.balance.creatureSpells.find(std::uint8_t(slot.spell));
                slot.spell != 0 && slot.minLevel <= c.level && it != ctx.balance.creatureSpells.end() &&
                (it->second.flags & CreatureSpellRule::kAttack))
                reach = std::max<std::int64_t>(reach, it->second.rangeX4096);
        if (reach > 0) {
            if (distance2(c, *target) * 4 >= reach * reach) return;  // far enough: waits for its spell
            if (c.motion.activity == Activity::Walking || (turnStart && runFrom(ctx, c, *target))) return;
            // NATIVE POLICY: cornered, it fights hand to hand.
        }
    }
    if (distance2(c, *target) > (s.meleeRange + kBodyRadius) * (s.meleeRange + kBodyRadius)) {
        closeIn(ctx, c, *target);
        return;
    }
    stopAndFace(c, *target);
    if (!turnStart || !ready(ctx, c, c.life.lastMeleeTurn, s.meleeRechargeTurns, turn)) return;
    c.life.lastMeleeTurn = std::max<std::uint64_t>(turn, 1);
    meleeBlow(ctx, c, *target, s.meleeDamage);
    if (c.pitTile >= 0 && target->pitTile >= 0 && target->life.health < 1)  // won the bout (0x457CF0)
        c.life.addAnger(Anger::Other, ctx.balance.pitVictorAnger);
}

// Raise Dead (CreatureSpells.kwd 20, shot process 18): a creature with it
// ready and no fight on hand turns to the nearest body in its range and
// sight (0x45cb00's body fallback) and raises it. Indices, not references:
// raising adds creatures.
void raiseDead(SystemContext& ctx, std::uint64_t turn) {
    World& w = ctx.world;
    constexpr std::uint8_t kRaiseDeadProcess = 18;
    for (std::size_t i = 0; i < w.creatures.size(); ++i) {
        Creature& c = w.creatures[i];
        if (!canFight(c, w.tick) || c.inCombat() || c.hero || w.bodies.empty()) continue;
        const CreatureStats& s = ctx.statsOf(c);
        for (int j = 0; j < 3; ++j) {
            const CreatureStats::Spell& slot = s.spells[j];
            const auto rule = ctx.balance.creatureSpells.find(std::uint8_t(slot.spell));
            if (slot.spell == 0 || slot.minLevel > c.level || rule == ctx.balance.creatureSpells.end()) continue;
            const auto shot = ctx.balance.shots.find(rule->second.shot);
            if (shot == ctx.balance.shots.end() || shot->second.process != kRaiseDeadProcess) continue;
            if (!ready(ctx, c, c.fight.lastCastTurn[j], std::int64_t(rule->second.rechargeX4096) * 4 >> 12, turn)) continue;
            const std::int64_t reach = rule->second.rangeX4096;
            const Body* best = nullptr;
            std::int64_t bestD = reach * reach + 1;
            for (const Body& b : w.bodies) {
                const std::int64_t dx = b.position.x - c.position.x, dy = b.position.y - c.position.y, d = dx * dx + dy * dy;
                if (b.carriedBy == 0 && d < bestD && clearLine(ctx, tileX(c), tileY(c), b.position.x / kTile, b.position.y / kTile)) {
                    bestD = d;
                    best = &b;
                }
            }
            if (best == nullptr) continue;
            c.fight.lastCastTurn[j] = std::max<std::uint64_t>(turn, 1);
            const PlayerId owner = c.owner;
            raiseBodies(ctx, owner, std::uint16_t(shot->second.data1), best->position.x / kTile, best->position.y / kTile);  // data1: Skeleton
            break;
        }
    }
}

// Once a second on its keeper's land (0x488930).
void regenerate(SystemContext& ctx) {
    World& w = ctx.world;
    if (!beginsSecond(w.tick)) return;
    for (Creature& c : w.creatures) {
        if (c.life.health < 1 || c.carriedBy != 0 || w.tile(tileX(c), tileY(c)).owner != c.owner) continue;
        c.life.health = std::min(c.life.health + ctx.statsOf(c).ownLandRegen, ctx.statsOf(c).hp);
    }
}

}  // namespace

// Spells a creature uses as it sets off (the move helper 0x4651a0): a ready
// teleport (flag 0x20) on a move over 2 tiles in x or y lands it at once;
// else a ready cast-while-moving spell (0x40) speeds it to data1 % for
// data2 seconds unless a speed change runs already (0x48cad0). Both stamp
// the slot's recharge; a teleport sets off effect 0x141 where it leaves and
// lands. NATIVE POLICY: the original's further gates (0x471630, 0x476d30)
// are not ported; no sound.
constexpr std::uint16_t kTeleportEffect = 0x141;
bool moveSpells(SystemContext& ctx, Creature& c, std::int32_t tile) {
    World& w = ctx.world;
    const CreatureStats& s = ctx.statsOf(c);  // flag 0x1 keeps attack spells only: imps teleport
    const std::uint64_t turn = ticksToTurns(w.tick, ctx.balance.workPeriodTicks);
    const bool far = std::abs(tile % w.width - tileX(c)) > 2 || std::abs(tile / w.width - tileY(c)) > 2;
    for (int j = 0; j < 3; ++j) {
        const CreatureStats::Spell& slot = s.spells[j];
        const auto it = ctx.balance.creatureSpells.find(std::uint8_t(slot.spell));
        if (slot.spell == 0 || slot.minLevel > c.level || it == ctx.balance.creatureSpells.end()) continue;
        const CreatureSpellRule& rule = it->second;
        const std::int64_t recharge = std::int64_t(rule.rechargeX4096) * 4 >> 12;
        if (!ready(ctx, c, c.fight.lastCastTurn[j], recharge, turn)) continue;
        if ((rule.flags & CreatureSpellRule::kTeleport) && far) {
            c.fight.lastCastTurn[j] = std::max<std::uint64_t>(turn, 1);
            w.addEffect(kTeleportEffect, c.position, c.owner);  // effect 0x141 (action 0x3c, 0x499b80)
            c.position = World::tileCenter(tile % w.width, tile / w.width);
            c.previous = c.position;
            w.addEffect(kTeleportEffect, c.position, c.owner);
            c.motion.path.clear();
            c.motion.activity = Activity::Idle;
            return true;
        }
        if ((rule.flags & CreatureSpellRule::kSelfWhileMoving) && w.tick >= c.effects.speedUntil) {
            c.fight.lastCastTurn[j] = std::max<std::uint64_t>(turn, 1);
            c.effects.speedPercent = std::max(rule.data1, 25);  // at least a quarter of its speed
            c.effects.speedUntil = w.tick + std::uint64_t(std::max(rule.data2, 0)) * kTicksPerSecond;
            if (const auto shot = ctx.balance.shots.find(std::uint8_t(rule.shot)); shot != ctx.balance.shots.end())  // Haste Shot Effect
                w.addEffect(shot->second.hitEffect ? shot->second.hitEffect : shot->second.flyEffect,
                            {c.position.x, c.position.y, kTile / 2}, c.owner);
        }
    }
    return false;
}

void fleeFrom(SystemContext& ctx, Creature& c, int x, int y) {
    if (c.life.health < 1 || c.carriedBy != 0 || c.pitTile >= 0 || c.captive.place != Creature::Captivity::Place::None) return;
    c.job = Job{JobKind::Flee, -1, -1, ctx.world.tick};
    if (!runFromTile(ctx, c, x, y)) c.job = Job{};
}

bool hostile(const World& w, PlayerId a, PlayerId b) {
    return a != 0 && b != 0 && a != kNeutralPlayer && b != kNeutralPlayer && !allied(w, a, b);
}

bool hostile(const SystemContext& ctx, PlayerId a, PlayerId b) { return hostile(ctx.world, a, b); }

bool canFight(const Creature& c, std::uint64_t now) {
    return c.life.health > 0 && !c.helpless(now) && c.carriedBy == 0 && c.captive.place == Creature::Captivity::Place::None;
}

bool clearLine(const SystemContext& ctx, int x0, int y0, int x1, int y1) {
    const int steps = std::max(std::abs(x1 - x0), std::abs(y1 - y0));
    for (int i = 1; i < steps; ++i) {
        const int x = x0 + (x1 - x0) * i / steps, y = y0 + (y1 - y0) * i / steps;
        if (!ctx.world.inside(x, y) || ctx.rules[ctx.world.tile(x, y).terrain].solid) return false;
    }
    return true;
}

void runCombat(SystemContext& ctx) {
    World& w = ctx.world;
    const std::uint64_t turnTicks = turnPeriod(ctx.balance.workPeriodTicks);
    const std::uint64_t turn = ticksToTurns(w.tick, turnTicks);
    const bool turnStart = beginsTurn(w.tick, turnTicks);
    for (Creature& c : w.creatures) initHealth(ctx, c);
    Attackers attackers;  // who fights whom, for the turn's askers
    attackers.build(w);
    struct Asked {
        Asked(Attackers& a) { attackersNow = &a; }
        ~Asked() { attackersNow = nullptr; }
    } asked{attackers};
    if (turnStart) {
        updateFear(ctx);
        decideFleeing(ctx);
    }
    CreatureGrid grid;  // who is near (targets), kept as each one steps or teleports
    grid.build(w);
    ctx.creatureGrid = &grid;
    struct Regrid {  // at the end of a creature's turn, however it ends
        CreatureGrid& grid;
        const World& w;
        std::size_t i;
        ~Regrid() { grid.moved(w, i); }
    };
    for (std::size_t index = 0; index < w.creatures.size(); ++index) {
        Creature& c = w.creatures[index];
        const Regrid regrid{grid, w, index};
        if (!canFight(c, w.tick) || c.job.kind != JobKind::Fight) c.fight.castSlot = -1;  // interrupted: no shot (the action's flag 1)
        if (!canFight(c, w.tick)) continue;
        if (c.job.kind == JobKind::Flee) {
            if (turnStart) flee(ctx, c);
            continue;
        }
        fight(ctx, c, turn, turnStart);  // style 0 too (Imp, Jack): its own selector (0x45BDF0), an Imp seeing one tile
    }
    ctx.creatureGrid = nullptr;
    if (turnStart) raiseDead(ctx, turn);
    regenerate(ctx);
    resolveDeaths(ctx);
}

// NATIVE POLICY: the player picks the slot; the target is chosen as the
// strike's (in front, nearest), the original's first-person aiming is not traced.
bool possessedCast(SystemContext& ctx, Creature& c, int slot) {
    World& w = ctx.world;
    const CreatureStats& s = ctx.statsOf(c);
    if (slot < 0 || slot > 2 || (s.flags & kCastsNoSpells)) return false;
    const CreatureStats::Spell& have = s.spells[slot];
    const auto it = ctx.balance.creatureSpells.find(std::uint8_t(have.spell));
    if (have.spell == 0 || have.minLevel > c.level || it == ctx.balance.creatureSpells.end()) return false;
    const CreatureSpellRule& rule = it->second;
    const std::uint64_t turn = ticksToTurns(w.tick, ctx.balance.workPeriodTicks);
    if (!ready(ctx, c, c.fight.lastCastTurn[slot], std::int64_t(rule.rechargeX4096) * 4 >> 12, turn)) return false;
    Creature* on = nullptr;
    if (rule.has(CreatureSpellRule::kDefensive)) {
        on = rule.has(CreatureSpellRule::kSelfOnly) ? &c : hurtAlly(ctx, c);
        if (on == nullptr) on = &c;
    } else {
        const double hx = det::cos(c.motion.heading), hy = det::sin(c.motion.heading);
        std::int64_t best = std::int64_t(rule.rangeX4096) * rule.rangeX4096 + 1;
        for (Creature& o : w.creatures) {
            if (&o == &c || !targetable(o, w.tick) || !hostile(ctx, c.owner, o.owner)) continue;
            const double dx = double(o.position.x - c.position.x), dy = double(o.position.y - c.position.y);
            const std::int64_t d2 = distance2(c, o);
            if (d2 < best && dx * hx + dy * hy > 0 && clearLine(ctx, tileX(c), tileY(c), tileX(o), tileY(o))) { best = d2; on = &o; }
        }
    }
    if (on == nullptr) {
        // NATIVE POLICY: nobody in front to aim at, and it flies the way the creature looks (the
        // original's first person fires where it points; ours aims for the player, else this).
        const auto shot = ctx.balance.shots.find(rule.shot);
        if (rule.has(CreatureSpellRule::kDefensive) || shot == ctx.balance.shots.end() ||
            !launchShotAhead(ctx, shot->second, rule.data1, rule.data2, c, rule.rangeX4096))
            return false;
        c.fight.lastCastTurn[slot] = std::max<std::uint64_t>(turn, 1);
        return true;
    }
    c.fight.lastCastTurn[slot] = std::max<std::uint64_t>(turn, 1);
    release(ctx, c, {slot, on, &rule});  // the keeper's own hand: no cast delay
    return true;
}

void possessedStrike(SystemContext& ctx, Creature& c) {
    World& w = ctx.world;
    const CreatureStats& s = ctx.statsOf(c);
    const std::uint64_t turn = ticksToTurns(w.tick, ctx.balance.workPeriodTicks);
    if (!ready(ctx, c, c.life.lastMeleeTurn, s.meleeRechargeTurns, turn)) return;
    const double hx = det::cos(c.motion.heading), hy = det::sin(c.motion.heading);
    const std::int64_t reach = s.meleeRange + kBodyRadius;
    Creature* target = nullptr;
    std::int64_t best = reach * reach + 1;
    for (Creature& o : w.creatures) {
        if (&o == &c || !targetable(o, w.tick) || !hostile(ctx, c.owner, o.owner)) continue;
        const double dx = double(o.position.x - c.position.x), dy = double(o.position.y - c.position.y);
        const std::int64_t d2 = distance2(c, o);
        if (d2 < best && dx * hx + dy * hy > 0) { best = d2; target = &o; }  // in front of it
    }
    c.life.lastMeleeTurn = std::max<std::uint64_t>(turn, 1);
    if (target == nullptr) return;
    meleeBlow(ctx, c, *target, s.meleeDamage);
}

// The battles (0x504F00, each turn): a member no longer fighting leaves once its 4 s are up; the
// centres move with them; then each creature fighting a creature and in none joins the nearest
// battle within 5 tiles, else a free slot, else the nearest (0x504FB0). A keeper with none there yet
// hears of it (the GUI cue 0x42C0D0). Pit fighters are not in battles.
void runBattles(SystemContext& ctx) {
    World& w = ctx.world;
    if (!beginsTurn(w.tick, ctx.balance.workPeriodTicks)) return;
    std::unordered_map<EntityId, Creature*> byId;
    for (Creature& c : w.creatures) byId[c.id] = &c;
    const auto fighting = [&](const Creature& c) {
        return c.life.health > 0 && c.pitTile < 0 && c.job.kind == JobKind::Fight && c.job.target != 0 && byId.count(c.job.target) != 0;
    };
    const auto recentre = [&](World::Battle& b) {
        std::int64_t x = 0, y = 0, z = 0;
        for (const EntityId id : b.members) { const Fixed3& p = byId[id]->position; x += p.x; y += p.y; z += p.z; }
        const std::int64_t n = std::max<std::int64_t>(std::int64_t(b.members.size()), 1);
        b.centre = {std::int32_t(x / n), std::int32_t(y / n), std::int32_t(z / n)};
    };
    for (std::size_t s = 0; s < w.battles.size(); ++s) {
        World::Battle& b = w.battles[s];
        b.members.erase(std::remove_if(b.members.begin(), b.members.end(), [&](EntityId id) {
                            const auto it = byId.find(id);
                            if (it == byId.end()) return true;
                            Creature& c = *it->second;
                            if (c.life.health > 0 && (fighting(c) || w.tick < c.canLeaveBattleAt)) return false;
                            c.battle = -1;
                            return true;
                        }),
                        b.members.end());
        if (b.members.empty()) { b = World::Battle{}; continue; }
        recentre(b);
        ++b.age;
    }
    for (Creature& c : w.creatures) {
        if (c.battle >= 0 || !fighting(c)) continue;
        int best = -1, free = -1;
        std::int64_t bestD = INT64_MAX;
        for (int s = 0; s < int(w.battles.size()); ++s) {
            const World::Battle& b = w.battles[std::size_t(s)];
            if (b.members.empty()) { if (free < 0) free = s; continue; }
            const std::int64_t dx = (b.centre.x - c.position.x) / kTile, dy = (b.centre.y - c.position.y) / kTile;
            const std::int64_t d = dx * dx + dy * dy;
            if (d < bestD) { bestD = d; best = s; }
        }
        const int slot = best >= 0 && bestD <= 25 ? best : free >= 0 ? free : best;
        if (slot < 0) continue;
        World::Battle& b = w.battles[std::size_t(slot)];
        const bool firstOfOwner = std::none_of(b.members.begin(), b.members.end(), [&](EntityId id) { return byId[id]->owner == c.owner; });
        b.members.push_back(c.id);
        c.battle = std::int8_t(slot);
        c.canLeaveBattleAt = w.tick + 4 * kTicksPerSecond;
        recentre(b);
        if (firstOfOwner && c.owner >= kFirstKeeper) w.addNotice(c.owner, PlayerMessage::kBattleJoined, std::uint16_t(slot));
    }
}

}  // namespace dk2::game
