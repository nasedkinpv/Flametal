// Keeper spells (DKII-DX.exe): a cast is allowed (0x4bb8a0) when the spell
// is Available to the keeper, its mana cost is held (Create Imp's grows with
// the imps the keeper has beyond MINIMUM_IMP_THRESHOLD) and its recharge has
// passed; the ground and target rules of KeeperSpells.kwd pick where and on
// whom. The cast (0x4bbd30) takes the cost and runs the spell's effect with
// its shot data (the bonus data once upgraded). Effects, by spell id:
//   Create Imp   data2 imps of creature data1; upgraded: one imp of level data2
//   Heal         min(data1, max health - health) to an own creature or one it holds captive (0x4adb30)
//   Call To Arms the banner here; the keeper's creatures gather and mill about it (Creatures.cpp)
//   Thunderbolt  data1 damage to an enemy creature, doubled on water (0x4af1e0)
//   Chicken      the creature is a chicken for data1 seconds (0x4ae2a0)
//   Turncoat     the creature serves the caster for data1 seconds (0x4ae550)
//   Create Gold  a gold object worth data2 (workers bank it)
//   Sight of Evil a window through the fog for the eye (systems/Visibility.cpp)
//   Tremor       a quake: creatures run, keepers' walls crumble (0x4af330)
//   Inferno      fire on every creature in reach, a turn at a time (0x4af660)
//   Possession   the keeper controls an own creature; mana drains (0x4aeea0)
//   Summon Horny the Horned Reaper, level 10, draining from 50 s (0x4afaf0)
//   one-shot Reaper  free, once, gone after data1 seconds
// Upgraded (researched again, systems/Work.cpp): the bonus shot data.
// The possessed creature is steered and strikes through commands (SteerPossessed,
// StrikePossessed; systems/Movement.cpp, Combat.cpp); the app shows its eyes.
#include "dk2_game/systems/CombatSystems.h"
#include "dk2_game/systems/CreaturesSystems.h"
#include "dk2_game/systems/PlayerSystems.h"
#include "dk2_game/systems/RoomsSystems.h"

#include <algorithm>
#include <optional>
#include <cstdlib>

namespace dk2::game {
namespace {

constexpr std::uint32_t kTerrainWater = 0x80;   // Terrain.kwd flag: Thunderbolt doubles on it
constexpr std::int32_t kMaxTremors = 8;         // world slots (0x510290)
constexpr std::int32_t kMaxTremorRadius = 5;    // tiles (0x5000)
constexpr std::uint64_t kInfernoTurns = 30;     // Shots.kwd shot 15's life [inf]
constexpr std::uint64_t kHornyGraceSeconds = 50;  // before a summoned Horny costs mana (+0x4c9)

// The creature closest to the centre of tile (x, y) that `fits`.
template <class Fits> Creature* creatureAt(World& w, int x, int y, Fits fits) {
    Creature* best = nullptr;
    std::int64_t bestD = INT64_MAX;
    const Fixed3 c = World::tileCenter(x, y);
    for (Creature& cr : w.creatures) {
        if (cr.position.x / kTile != x || cr.position.y / kTile != y || !fits(cr)) continue;
        const std::int64_t dx = cr.position.x - c.x, dy = cr.position.y - c.y, d = dx * dx + dy * dy;
        if (d < bestD) { bestD = d; best = &cr; }
    }
    return best;
}

bool groundAllows(const SystemContext& ctx, SpellGround ground, PlayerId caster, int x, int y) {
    const Tile& t = ctx.world.tile(x, y);
    const bool open = !ctx.rules[t.terrain].solid;
    switch (ground) {
    case SpellGround::None:
    case SpellGround::Anywhere: return true;
    case SpellGround::OwnLand: return open && t.owner == caster;
    case SpellGround::OwnOrNeutralLand: return open && (t.owner == caster || t.owner == kNeutralPlayer);
    case SpellGround::EnemyLand: return open && t.owner != caster && t.owner != kNeutralPlayer && t.owner != 0;
    case SpellGround::AnyLand: return open;
    }
    return false;
}

bool enemies(PlayerId a, PlayerId b) { return a != b && a != 0 && b != 0 && a != kNeutralPlayer && b != kNeutralPlayer; }

// The spell's target on tile (x, y), or null when it needs one and finds none.
Creature* target(SystemContext& ctx, SpellTarget rule, PlayerId caster, int x, int y, EntityId pointed) {
    const std::uint64_t now = ctx.world.tick;
    const auto alive = [&](const Creature& c) { return c.life.health > 0 && !c.chickened(now); };
    // The creature under the hand, when the cast names one and the spell takes it (the original's rule).
    if (pointed != 0)
        for (Creature& c : ctx.world.creatures) {
            if (c.id != pointed) continue;
            const bool mine = c.owner == caster || (c.captive.place != Creature::Captivity::Place::None && c.captive.jailer == caster);
            const bool takes = rule == SpellTarget::OwnCreature ? mine
                             : rule == SpellTarget::EnemyCreature ? enemies(c.owner, caster)
                             : rule == SpellTarget::Possession ? c.owner == caster && !c.possessed
                             : rule == SpellTarget::AnyCreature || rule == SpellTarget::All;
            if (takes && alive(c) && c.position.x / kTile == x && c.position.y / kTile == y) return &c;
            break;
        }
    switch (rule) {
    case SpellTarget::OwnCreature: {  // its own, and those it holds: a prisoner is in its jailer's list (0x48E6A0) - Heal keeps
                                      // a victim on the wheel alive till it turns
        // NATIVE POLICY: a cast that names no creature (a tile only) takes the most hurt of ours on it
        // (Heal on a wounded one beside a whole imp).
        Creature* best = nullptr;
        std::int64_t bestShare = INT64_MAX;
        for (Creature& c : ctx.world.creatures) {
            if (c.position.x / kTile != x || c.position.y / kTile != y || !alive(c) ||
                !(c.owner == caster || (c.captive.place != Creature::Captivity::Place::None && c.captive.jailer == caster)))
                continue;
            const std::int64_t share = std::int64_t(c.life.health) * 1000 / std::max(ctx.statsOf(c).hp, 1);
            if (share < bestShare) { bestShare = share; best = &c; }
        }
        return best;
    }
    case SpellTarget::EnemyCreature:
        return creatureAt(ctx.world, x, y, [&](const Creature& c) { return alive(c) && enemies(c.owner, caster); });
    case SpellTarget::AnyCreature:
    case SpellTarget::All:
        return creatureAt(ctx.world, x, y, alive);
    case SpellTarget::Possession:  // an own creature not already possessed (0x4aeea0)
        return creatureAt(ctx.world, x, y, [&](const Creature& c) { return alive(c) && c.owner == caster && !c.possessed; });
    default:
        return nullptr;
    }
}

std::int64_t impCount(const SystemContext& ctx, PlayerId p) {
    std::int64_t n = 0;
    for (const Creature& c : ctx.world.creatures) n += c.owner == p && c.definition == ctx.balance.workerCreature;
    return n;
}

struct Cast {
    SystemContext& ctx;
    Player& caster;
    const KeeperSpellRule& rule;
    bool upgraded;
    int x, y;
    Creature* on;  // the target creature, when the spell takes one
};

using Effect = bool (*)(Cast&);

bool createImp(Cast& c) {
    World& w = c.ctx.world;
    const std::uint16_t imp = static_cast<std::uint16_t>(c.rule.data1);
    if (c.upgraded) {
        w.spawnCreature(imp, c.caster.id, c.rule.bonusData2, c.x, c.y);
    } else {
        for (int i = 0; i < std::max(c.rule.data2, 1); ++i) w.spawnCreature(imp, c.caster.id, 1, c.x, c.y);
    }
    return true;
}

// Sight of Evil: a window through the fog for the eye only, data1 tiles
// (the original's ramp peaks at 5), 64 turns (Shots.kwd shot 33's life, [inf]).
bool sightOfEvil(Cast& c) {
    constexpr std::uint64_t kTurns = 64;
    const std::uint64_t now = c.ctx.world.tick;
    c.caster.sightOfEvil = {c.x, c.y, std::min(c.rule.param1(c.upgraded), 7), now,
                            now + turnsToTicks(kTurns, c.ctx.balance.workPeriodTicks)};
    return true;
}

// Tremor: a quake of data1 seconds and data2 tiles (0x4af330 -> 0x510290);
// it shakes in runSpellEffects.
bool tremor(Cast& c) {
    World& w = c.ctx.world;
    w.tremors.push_back({c.x, c.y, std::min(c.rule.param2(c.upgraded), kMaxTremorRadius),
                         turnAtOrAfter(w.tick + secondsToTicks(std::max(c.rule.param1(c.upgraded), 0)), c.ctx.balance.workPeriodTicks)});
    if (std::int32_t(w.tremors.size()) > kMaxTremors) w.tremors.erase(w.tremors.begin());  // the oldest slot is reused
    return true;
}

// Inferno: data1 damage a turn to every creature within data2 tiles, any
// owner's, while the shot lives (0x4af660).
bool inferno(Cast& c) {
    World& w = c.ctx.world;
    w.infernos.push_back({World::tileCenter(c.x, c.y), std::int64_t(c.rule.param2(c.upgraded)) * kTile, c.rule.param1(c.upgraded),
                          turnAtOrAfter(w.tick, c.ctx.balance.workPeriodTicks) + kInfernoTurns, c.caster.id});
    return true;
}

// Possession (0x4aeea0): the keeper controls one of its creatures; mana
// drains each second (systems/Mana.cpp).
bool possession(Cast& c) {
    if (c.caster.possessing != 0 || c.on == nullptr) return false;
    c.on->possessed = true;
    c.on->job = Job{};
    c.on->motion.path.clear();
    c.on->motion.activity = Activity::Idle;
    c.caster.possessing = c.on->id;
    return true;
}

std::uint16_t reaperDefinition(const SystemContext& ctx) {
    for (const data::Definition& d : ctx.defs.creatures().all())
        if (ctx.stats.has(d.id) && (ctx.stats.of(d.id, 1).flags & creature_flag::kHornedReaper)) return d.id;
    return 0;
}

// Summon Horny (0x4afaf0): refused while the keeper has a Reaper; it comes at
// level 10 and costs its drain from 50 s on. The one-shot Reaper: once a
// game, free, gone after data1 seconds.
bool summonReaper(Cast& c, bool oneShot) {
    World& w = c.ctx.world;
    const std::uint16_t reaper = reaperDefinition(c.ctx);
    if (reaper == 0 || c.ctx.rules[w.tile(c.x, c.y).terrain].solid) return false;
    for (const Creature& o : w.creatures)
        if (o.owner == c.caster.id && o.definition == reaper && o.life.health > 0) return false;
    if (oneShot && c.caster.reaperUsed) return false;
    Creature& r = w.spawnCreature(reaper, c.caster.id, 10, c.x, c.y);
    // Its grand entrance (0xEB: effect 0x7E, sound 0x32D; 0xEC: fading in 8 turns; 0xED: its roar, 300):
    // nothing can strike it meanwhile.
    r.arrivingUntil = w.tick + 3 * kTicksPerSecond;
    w.addEffect(0x7E, r.position, c.caster.id);
    w.addSound(data::DefinitionKind::Creatures, reaper, 0x32D, r.position);
    if (oneShot) {
        c.caster.reaperUsed = true;
        r.leavesAt = w.tick + std::uint64_t(std::max(c.rule.param1(false), 1)) * kTicksPerSecond;
    } else {
        r.drainsFrom = w.tick + kHornyGraceSeconds * kTicksPerSecond;
    }
    return true;
}
bool summonHorny(Cast& c) { return summonReaper(c, false); }
bool oneShotReaper(Cast& c) { return summonReaper(c, true); }

bool heal(Cast& c) {
    const CreatureStats& s = c.ctx.statsOf(*c.on);
    c.on->life.health += std::min(c.rule.param1(c.upgraded), std::max(0, s.hp - c.on->life.health));
    return true;
}

bool callToArms(Cast& c) {
    const bool moving = c.caster.callToArmsTile >= 0;
    c.caster.callToArmsTile = c.y * c.ctx.world.width + c.x;
    if (!moving && c.rule.manaDrainPerSecond > 0)  // the cost prepays cost / drain seconds (0x4c1aa0)
        c.caster.callToArmsPaidUntil = c.ctx.world.tick + std::uint64_t(c.rule.manaCost / c.rule.manaDrainPerSecond) * kTicksPerSecond;
    return true;
}

bool thunderbolt(Cast& c) {
    std::int32_t damage = c.rule.param1(c.upgraded);
    const Tile& t = c.ctx.world.tile(c.on->position.x / kTile, c.on->position.y / kTile);
    if (c.ctx.rules[t.terrain].flags & kTerrainWater) damage *= 2;
    hurtCreature(c.ctx, *c.on, damage);
    // Its lightning also stuns (0x4AF1E0): not a captive, Horny or a possessed creature.
    if (c.on->life.health > 0 && !c.on->possessed && c.on->captive.place == Creature::Captivity::Place::None &&
        !(c.ctx.statsOf(*c.on).flags & creature_flag::kHornedReaper))
        stun(c.ctx, *c.on);
    return true;
}

bool chicken(Cast& c) {
    if (c.ctx.statsOf(*c.on).flags & 0x20000u) return false;  // immune (0x4AE2A0): the heroes' lords, Horny, the uniques
    c.on->effects.chickenUntil = c.ctx.world.tick + std::uint64_t(std::max(c.rule.param1(c.upgraded), 0)) * kTicksPerSecond;
    c.on->job = Job{};
    c.on->motion.path.clear();
    c.on->motion.activity = Activity::Idle;
    return true;
}

bool turncoat(Cast& c) {
    if (c.ctx.statsOf(*c.on).flags & 0x200u) return false;  // immune (0x4AE550): Horny, the Lord of the Land, the named heroes
    if (c.on->effects.turncoatUntil == 0) c.on->effects.turncoatFrom = c.on->owner;
    c.on->effects.turncoatUntil = c.ctx.world.tick + std::uint64_t(std::max(c.rule.param1(c.upgraded), 0)) * kTicksPerSecond;
    c.on->owner = c.caster.id;
    c.on->job = Job{};
    return true;
}

bool createGold(Cast& c) {
    Object gold;
    gold.id = c.ctx.world.newId();
    gold.definition = c.ctx.balance.ids.gold;
    gold.owner = c.caster.id;
    gold.position = World::tileCenter(c.x, c.y);
    gold.gold = c.rule.param2(c.upgraded);
    c.ctx.world.objects.push_back(gold);
    return true;
}

Effect effectOf(std::uint8_t id) {
    switch (id) {
    case spell::kSightOfEvil: return sightOfEvil;
    case spell::kPossession: return possession;
    case spell::kSummonHorny: return summonHorny;
    case spell::kOneShotReaper: return oneShotReaper;
    case spell::kTremor: return tremor;
    case spell::kInferno: return inferno;
    case spell::kCreateImp: return createImp;
    case spell::kHeal: return heal;
    case spell::kCallToArms: return callToArms;
    case spell::kThunderbolt: return thunderbolt;
    case spell::kChicken: return chicken;
    case spell::kTurncoat: return turncoat;
    case spell::kCreateGold: return createGold;
    default: return nullptr;
    }
}

}  // namespace

std::int64_t spellCost(const SystemContext& ctx, PlayerId player, std::uint8_t id) {
    const auto it = ctx.balance.spells.find(id);
    if (it == ctx.balance.spells.end()) return -1;
    std::int64_t cost = it->second.manaCost;
    if (id == spell::kCreateImp)
        cost *= std::max<std::int64_t>(1, impCount(ctx, player) + 1 - ctx.balance.minimumImps);
    return cost;
}

bool castSpell(SystemContext& ctx, PlayerId player, std::uint8_t id, int x, int y, EntityId pointed, bool free) {
    World& w = ctx.world;
    Player* p = w.player(player);
    const auto rule = ctx.balance.spells.find(id);
    const Effect effect = effectOf(id);
    if (p == nullptr || rule == ctx.balance.spells.end() || effect == nullptr || !w.inside(x, y)) return false;
    if (!free && !w.usable(data::AvailabilityKind::Spell, player, id, ctx.balance.everythingAvailable)) return false;
    const std::int64_t cost = free ? 0 : spellCost(ctx, player, id);
    if (cost > 0 && cost > p->mana) return false;
    Player::SpellState& state = p->spells[id];
    if (!free && state.lastCast != 0 && w.tick - state.lastCast < std::uint64_t(rule->second.rechargeSeconds) * kTicksPerSecond) return false;
    if (templePool(ctx, player, x, y)) {  // cast on the pool: an offering (0x5133FD)
        p->mana -= cost;
        state.lastCast = w.tick;
        offerSpell(ctx, player, id, x, y);
        return true;
    }
    if (!groundAllows(ctx, rule->second.ground, player, x, y)) return false;
    Creature* on = target(ctx, rule->second.target, player, x, y, pointed);
    const SpellTarget t = rule->second.target;
    // NATIVE POLICY (not located in the exe): Possession on one of its own
    // chickens possesses the chicken.
    if (t == SpellTarget::Possession && on == nullptr && p->possessing == 0 && ctx.balance.policy.possessChickens != 0)
        for (Object& o : w.objects)
            if (o.definition == ctx.balance.chickenObject && o.owner == player && o.position.x / kTile == x &&
                o.position.y / kTile == y) {
                o.possessed = true;
                p->possessing = o.id;
                p->mana -= cost;
                state.lastCast = w.tick;
                return true;
            }
    if ((t == SpellTarget::OwnCreature || t == SpellTarget::EnemyCreature || t == SpellTarget::AnyCreature) && on == nullptr)
        return false;
    Cast cast{ctx, *p, rule->second, state.upgraded, x, y, on};
    const bool hadOn = on != nullptr;
    const Fixed3 onAt = hadOn ? on->position : Fixed3{};  // the cast may move creatures
    if (!effect(cast)) return false;
    p->mana -= cost;
    if (!free) state.lastCast = w.tick;
    // Its shot's effects (KeeperSpells.kwd 240, upgraded 275 -> Shots.kwd):
    // as cast at the tile, and on the creature it took.
    if (const data::Definition* d = ctx.defs.bank(data::DefinitionKind::KeeperSpells).find(id); d != nullptr && d->raw.size() > 275)
        if (const auto shot = ctx.balance.shots.find(d->raw[state.upgraded && d->raw[275] != 0 ? 275 : 240]);
            shot != ctx.balance.shots.end()) {
            w.addEffect(shot->second.createEffect, World::tileCenter(x, y), player);
            if (hadOn) w.addEffect(shot->second.hitEffect, {onAt.x, onAt.y, kTile / 2}, player);
        }
    w.addSound(data::DefinitionKind::KeeperSpells, id, SoundEvent::SpellIn, World::tileCenter(x, y));
    return true;
}

void cancelCallToArms(SystemContext& ctx, PlayerId player) {
    if (Player* p = ctx.world.player(player)) p->callToArmsTile = -1;
}

namespace {

// One turn of a tremor (0x510440): a random tile of its square; creatures on
// the open tiles around it run from the centre, keepers' reinforced walls
// around it lose rand(D/2) + D/2 health (D = TREMOR_DAMAGE_PER_TERRAIN_TILE_
// PER_SECOND, applied every turn as the original does) and fall to their
// destroyed terrain at 0.
void shake(SystemContext& ctx, const World::Tremor& q) {
    World& w = ctx.world;
    const int x = q.x + w.rng.range(-q.radius, q.radius), y = q.y + w.rng.range(-q.radius, q.radius);
    const std::int32_t d = ctx.balance.variables.misc(data::Misc::TREMOR_DAMAGE_PER_TERRAIN_TILE_PER_SECOND, 436);
    for (int dy = -1; dy <= 1; ++dy)
        for (int dx = -1; dx <= 1; ++dx) {
            if (!w.inside(x + dx, y + dy)) continue;
            Tile& t = w.tile(x + dx, y + dy);
            const TerrainRule& r = ctx.rules[t.terrain];
            if (!r.solid) {
                for (Creature& c : w.creatures)
                    if (c.position.x / kTile == x + dx && c.position.y / kTile == y + dy && !c.down(w.tick)) fleeFrom(ctx, c, q.x, q.y);
                continue;
            }
            if (!r.owned || t.owner < kFirstKeeper || !r.canDig()) continue;
            t.health -= std::int32_t(w.rng.below(std::uint32_t(std::max(d / 2, 1)))) + d / 2;
            if (t.health > 0) continue;
            const TerrainRule& next = ctx.rules[r.destroyedType];
            t.terrain = r.destroyedType;
            t.owner = next.owned ? t.owner : kNeutralPlayer;
            t.health = next.startingHealth;
        }
}

void burn(SystemContext& ctx, const World::Inferno& f) {
    for (Creature& c : ctx.world.creatures) {
        const std::uint32_t flags = ctx.statsOf(c).flags;
        if (c.down(ctx.world.tick) || c.life.health < 1 || ((flags & 0x20u) && !(flags & 0x2000u))) continue;
        const std::int64_t dx = c.position.x - f.at.x, dy = c.position.y - f.at.y;
        if (dx * dx + dy * dy <= f.radius * f.radius) hurtCreature(ctx, c, f.damage);
    }
}

}  // namespace

void reaperDepart(SystemContext& ctx, Creature& c) {
    World& w = ctx.world;
    if (c.departingSince != 0) return;
    c.departingSince = w.tick;  // 0xF2: its roar (300) and Horny Smoke (0x7A); then it stands 6 s, fades and is gone
    c.job = Job{};
    c.motion.path.clear();
    c.motion.activity = Activity::Idle;
    w.addSound(data::DefinitionKind::Creatures, c.definition, 300, c.position);
    w.addEffect(0x7A, c.position, c.owner);
}

// The Horned Reaper's turn (ReaperState.cpp 0x4748E0 / 0x474960 / 0x474CC0): leaving, it goes 8 s
// after it began (6 standing, 2 fading), without a body; else, not already fighting, 1 in 3 it
// wanders to a tile of its keeper's 4-7 away, else it goes for the nearest creature of a player not
// allied to its keeper (0x45E1B0), or an enemy keeper's heart; with neither it leaves.
void runReapers(SystemContext& ctx) {
    World& w = ctx.world;
    const std::uint32_t turn = turnPeriod(ctx.balance.workPeriodTicks);
    std::vector<EntityId> gone;
    if (w.tick == 300ull * kTicksPerSecond)  // at 300 s, Summon Horny there to cast (0x5A)
        for (const Player& p : w.players)
            if (p.id >= kFirstKeeper && data::availabilityOf(w.availability, data::AvailabilityKind::Spell, p.id, spell::kSummonHorny) ==
                                            data::AvailabilityValue::Available)
                w.addNotice(p.id, PlayerMessage::kHornyAvailable);
    for (Creature& c : w.creatures) {
        if (!(ctx.statsOf(c).flags & creature_flag::kHornedReaper) || c.life.health <= 0) continue;
        if (const Player* k = w.player(c.owner); k != nullptr && k->mana < 25000)  // once a level (0x5F)
            w.addNotice(c.owner, PlayerMessage::kHornyTip);
        if (c.departingSince != 0) {
            if (w.tick >= c.departingSince + 8 * kTicksPerSecond) gone.push_back(c.id);
            continue;
        }
        if (w.tick < c.arrivingUntil || !beginsTurn(w.tick, turn) || c.inCombat() || c.motion.activity == Activity::Walking || c.possessed) continue;
        if (w.rng.below(3) == 0) {  // 0xEF: about
            const int cx = c.position.x / kTile, cy = c.position.y / kTile;
            for (int k = 0; k < 8; ++k) {
                const int r = 4 + int(w.rng.below(4));
                const int x = cx + int(w.rng.below(std::uint32_t(2 * r + 1))) - r, y = cy + (w.rng.below(2) ? r : -r);
                if (w.inside(x, y) && w.tile(x, y).owner == c.owner && !ctx.rules[w.tile(x, y).terrain].solid && walkTo(ctx, c, JobKind::Explore, y * w.width + x))
                    break;
            }
            continue;
        }
        Creature* best = nullptr;
        std::int64_t bestD = INT64_MAX;
        for (Creature& o : w.creatures) {
            if (o.id == c.id || o.owner == c.owner || !hostile(ctx, c.owner, o.owner) || o.life.health <= 0 || o.down(w.tick) ||
                o.carriedBy != 0 || o.captive.place != Creature::Captivity::Place::None || w.tick < o.arrivingUntil || o.departingSince != 0)
                continue;
            const std::int64_t dx = o.position.x - c.position.x, dy = o.position.y - c.position.y, d = dx * dx + dy * dy;
            if (d < bestD) { bestD = d; best = &o; }
        }
        if (best != nullptr) {
            c.job = Job{JobKind::Fight, -1, -1, w.tick};
            c.job.target = best->id;
            continue;
        }
        PlayerId heart = 0;
        for (const Player& p : w.players)
            if (p.id >= kFirstKeeper && p.playing() && p.heartSet && hostile(ctx, c.owner, p.id)) heart = p.id;
        if (heart != 0) {
            c.job = Job{JobKind::Fight, -1, -1, w.tick};
            c.job.heart = heart;
            continue;
        }
        reaperDepart(ctx, c);  // nothing to fight: away (0x4748E0)
    }
    if (!gone.empty())
        w.creatures.erase(std::remove_if(w.creatures.begin(), w.creatures.end(),
                                         [&](const Creature& c) { return std::find(gone.begin(), gone.end(), c.id) != gone.end(); }),
                          w.creatures.end());
}

void runSpellEffects(SystemContext& ctx) {
    World& w = ctx.world;
    runReapers(ctx);
    for (Creature& c : w.creatures)
        if (c.effects.turncoatUntil != 0 && w.tick >= c.effects.turncoatUntil) {
            c.owner = c.effects.turncoatFrom;
            c.effects.turncoatUntil = 0;
            c.job = Job{};
        }
    if (beginsTurn(w.tick, ctx.balance.workPeriodTicks)) {
        const auto turn = ticksToTurns(w.tick, ctx.balance.workPeriodTicks);
        w.tremors.erase(std::remove_if(w.tremors.begin(), w.tremors.end(), [&](const World::Tremor& q) { return turn >= q.untilTurn; }),
                        w.tremors.end());
        w.infernos.erase(std::remove_if(w.infernos.begin(), w.infernos.end(), [&](const World::Inferno& f) { return turn >= f.untilTurn; }),
                         w.infernos.end());
        for (const World::Tremor& q : std::vector<World::Tremor>(w.tremors)) shake(ctx, q);
        for (const World::Inferno& f : w.infernos) burn(ctx, f);
    }
    // A one-shot Reaper's time is up; an imp marked for want of mana pops
    // (systems/Mana.cpp marks it); a possessed creature that died costs its
    // keeper DEATH_WHEN_POSSESSING_MANA_REDUCTION.
    for (Creature& c : w.creatures)
        if (c.leavesAt != 0 && w.tick >= c.leavesAt && (ctx.statsOf(c).flags & creature_flag::kHornedReaper)) {  // the one-shot Reaper leaves
            c.leavesAt = 0;
            reaperDepart(ctx, c);
        } else if ((c.leavesAt != 0 && w.tick >= c.leavesAt) || (c.popAt != 0 && w.tick >= c.popAt)) {
            c.life.health = 0;
            c.life.unconsciousUntil = 0;
            c.leavesAt = c.popAt = 0;
        }
    for (Player& p : w.players) {
        if (p.possessing == 0) continue;
        const auto it = std::find_if(w.creatures.begin(), w.creatures.end(), [&](const Creature& c) { return c.id == p.possessing; });
        if (it != w.creatures.end() && it->life.health > 0 && it->owner == p.id) continue;
        if (std::any_of(w.objects.begin(), w.objects.end(), [&](const Object& o) { return o.id == p.possessing && o.possessed; }))
            continue;  // a possessed chicken (eaten: gone, as a creature dying)
        if (it != w.creatures.end()) it->possessed = false;
        p.mana = std::max<std::int64_t>(0, p.mana - ctx.balance.variables.misc(data::Misc::DEATH_WHEN_POSSESSING_MANA_REDUCTION, 100));
        p.possessing = 0;
    }
}

void endPossession(SystemContext& ctx, PlayerId keeper) {
    Player* p = ctx.world.player(keeper);
    if (p == nullptr || p->possessing == 0) return;
    for (Creature& c : ctx.world.creatures)
        if (c.id == p->possessing) c.possessed = false;
    for (Object& o : ctx.world.objects)
        if (o.id == p->possessing) { o.possessed = false; o.steer = {}; }
    p->possessing = 0;
}

}  // namespace dk2::game
