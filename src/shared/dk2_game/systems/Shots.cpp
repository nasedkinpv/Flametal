// What a shot does to the creature it hits, by its Shots.kwd process (0xC7;
// DKII-DX.exe dispatcher 0x4AD730, handlers at 0x69E850 + 17 t). The numbers
// come from whatever fired it: a creature spell's data1/data2 (0x4984D0 puts
// them on the shot) or a trap's shot record.
//   damage    plain, guided, reaper, lightning, gas: data1 through the
//             health change (0x4AC420 -> 0x4b2ce0)
//   3         modify health: data1 (signed)
//   4         speed: data1 percent for data2 seconds (0x48CAD0; haste, slow)
//   5         armour: data1 turns (0x4AE0D0)
//   0xA       invulnerable: data1 seconds (0x4AE180)
//   0xB       freeze: data1 seconds, unless the creature has flag 0x4000 (0x4AE1D0)
//   0x14      invisible: data1 seconds (0x4AE380)
//   0xD / 0xF turncoat (unless flag 0x200) / chicken (unless 0x20000): data1 seconds (0x4AE550, 0x4AE2A0)
//   0x15      fear: nothing (0x484940 returns at once; a Fear trap frightens by its own threat)
//   0x22      instant hit on the target: heals data1 for own-side shots
//   0x23      drain: min(target health, data1% of the caster's maximum) moves
//             from the target to the caster (0x4AFD20)
// NATIVE POLICY (bug fix): web slows to 10% for data1 seconds (the original's
// -90 goes through unsigned maths and speeds victims up to the cap, 0x48CAD0).
#include "dk2_game/systems/CombatSystems.h"
#include "dk2_game/systems/CreaturesSystems.h"

#include <algorithm>
#include <cmath>

namespace dk2::game {
namespace {

constexpr std::uint8_t kCyclone = 0x11;
enum Process : std::uint8_t {
    kDamage = 0x00, kModifyHealth = 0x03, kSpeed = 0x04, kArmour = 0x05, kLightning = 0x09, kInvulnerable = 0x0A,
    kFreeze = 0x0B, kInvisible = 0x14, kGuided = 0x1C, kReaper = 0x1D, kGas = 0x1F, kInstant = 0x22, kDrain = 0x23,
    kWeb = 0x25, kPoison = 0x26, kCreateCreature = 0x01, kTurncoat = 0x0D, kChicken = 0x0F,
};
constexpr std::uint8_t kOwnSide = 1;
constexpr std::int32_t kWebSpeedPercent = 10;

std::uint64_t seconds(const World& w, std::int32_t s) { return w.tick + std::uint64_t(std::max(s, 0)) * kTicksPerSecond; }

void heal(const SystemContext& ctx, Creature& c, std::int32_t amount) {
    c.life.health = std::min(c.life.health + amount, ctx.statsOf(c).hp);
}

}  // namespace

void applyShot(SystemContext& ctx, const ShotRule& shot, std::int32_t data1, std::int32_t data2, Creature* caster,
               Creature& target) {
    World& w = ctx.world;
    Creature::SpellEffects& e = target.effects;
    w.addEffect(shot.hitEffect, {target.position.x, target.position.y, 0x800}, caster ? caster->owner : target.owner);
    w.addSound(data::DefinitionKind::Shots, shot.id, SoundEvent::SpellHit, target.position);
    // A shot ending as Create Creature (Skeleton Army 54 -> 2): data2
    // creatures of type data1 around the caster, owned by it; a Dark
    // Angel's (type 23) leave after SKELETON_ARMY_DURATION_SECONDS (0x48f0c0,
    // 0x488de6).
    if (const auto child = ctx.balance.shots.find(shot.deathShot);
        caster != nullptr && child != ctx.balance.shots.end() && child->second.process == kCreateCreature &&
        ctx.defs.creatures().find(std::uint16_t(data1)) != nullptr) {
        const Fixed3 at = caster->position;
        const PlayerId owner = caster->owner;
        const bool timed = isDefinition(caster->definition, ctx.balance.ids.darkAngel);
        const std::int32_t count = std::clamp(data2, 1, 8);
        for (int k = 0; k < count; ++k) {
            const double a = 6.283185307 * k / count;
            const int x = (at.x + std::int32_t(det::cos(a) * kTile)) / kTile, y = (at.y + std::int32_t(det::sin(a) * kTile)) / kTile;
            if (!w.inside(x, y) || ctx.rules[w.tile(x, y).terrain].solid) continue;
            Creature& s = w.spawnCreature(std::uint16_t(data1), owner, 1, x, y);
            if (timed)
                s.leavesAt = w.tick + std::uint64_t(ctx.balance.variables.misc(data::Misc::SKELETON_ARMY_DURATION_SECONDS, 30)) * kTicksPerSecond;
        }
        return;  // `caster` and `target` may have moved with the new creatures
    }
    switch (shot.process) {
    case kDamage: case kGuided: case kGas:
        hurtCreature(ctx, target, data1);
        break;
    case kReaper:  // the Reaper's fireball also stuns (0x4AF610)
        hurtCreature(ctx, target, data1);
        if (target.life.health > 0) stun(ctx, target);
        break;
    case kLightning:  // it also stuns (0x4af317)
        hurtCreature(ctx, target, data1);
        if (target.life.health > 0) stun(ctx, target);
        break;
    case kModifyHealth:
        if (data1 >= 0) heal(ctx, target, data1); else hurtCreature(ctx, target, -data1);
        break;
    case kSpeed:
        e.speedPercent = std::max(data1, 1);
        e.speedUntil = seconds(w, data2);
        break;
    case kArmour:
        e.armourUntil = w.tick + turnsToTicks(std::max(data1, 0), ctx.balance.workPeriodTicks);
        break;
    case kInvulnerable: e.invulnerableUntil = seconds(w, data1); break;
    case kFreeze:
        if (!(ctx.statsOf(target).flags & creature_flag::kHornedReaper)) e.frozenUntil = seconds(w, data1);
        break;
    case kInvisible: e.invisibleUntil = seconds(w, data1); break;
    case kChicken:  // data1 seconds, unless flag 0x20000 (0x4AE2A0)
        if (!(ctx.statsOf(target).flags & 0x20000u)) e.chickenUntil = seconds(w, data1);
        break;
    case kTurncoat:  // to the shot's owner for data1 seconds, unless flag 0x200 (0x4AE550)
        if (!(ctx.statsOf(target).flags & 0x200u) && caster != nullptr && caster->owner != target.owner) {
            if (e.turncoatUntil == 0) e.turncoatFrom = target.owner;
            e.turncoatUntil = seconds(w, data1);
            target.owner = caster->owner;
        }
        break;
    case kInstant:
        if (shot.target == kOwnSide) heal(ctx, target, data1); else hurtCreature(ctx, target, data1);
        break;
    case kDrain: {
        if (caster == nullptr) break;
        const std::int32_t amount = std::min(target.life.health, ctx.statsOf(*caster).hp * data1 / 100);
        hurtCreature(ctx, target, amount);
        heal(ctx, *caster, amount);
        break;
    }
    case kWeb: {
        if (ctx.balance.policy.fixWebSpeed != 0) {
            e.speedPercent = kWebSpeedPercent;
        } else {
            // 0x48CAD0 refuses an existing speed modifier, then divides the
            // unsigned product by 100 and caps at one tile per original turn.
            if (w.tick < e.speedUntil) break;
            const CreatureStats& s = ctx.statsOf(target);
            const std::int32_t speed = (target.running || target.inCombat()) && s.runSpeed > 0 ? s.runSpeed : s.speed;
            const std::uint32_t base = std::max(speed, 1);
            const std::uint32_t cap = kTile * kTicksPerSecond / turnPeriod(ctx.balance.workPeriodTicks);
            const std::uint32_t modified = std::clamp(base * std::uint32_t(-90) / 100, std::min(base / 4, cap), cap);
            e.speedPercent = static_cast<std::int32_t>(std::uint64_t(modified) * 100 / base);
        }
        e.speedUntil = seconds(w, data1);
        break;
    }
    case kPoison:  // data2 every turn for data1 turns (0x4B0270 / 0x48E160): a Maiden's spit 10 x 200, 2000 in 50 s
        e.poisonPerSecond = data2 * 4;
        e.poisonUntil = w.tick + turnsToTicks(std::max(data1, 0), ctx.balance.workPeriodTicks);
        break;
    default: break;
    }
}

namespace {

bool hit(const SystemContext& ctx, PlayerId owner, const Creature& c) {
    return c.life.health > 0 && !c.down(ctx.world.tick) && c.carriedBy == 0 && hostile(ctx, owner, c.owner) &&
           ctx.world.tick >= c.effects.invulnerableUntil;
}

void spawnBoulder(SystemContext& ctx, PlayerId owner, Fixed3 at, const Creature* toward) {
    World& w = ctx.world;
    const data::Definition* d = ctx.defs.objects().findByName("Boulder");
    if (d == nullptr) return;
    Object o;
    o.id = w.newId();
    o.definition = d->id;
    o.owner = owner;
    o.position = at;
    // Straight at its target's tile, whole tiles apart, at any angle (0x4AEBD0).
    int tdx = toward ? toward->position.x / kTile - at.x / kTile : 1, tdy = toward ? toward->position.y / kTile - at.y / kTile : 0;
    if (tdx == 0 && tdy == 0) tdx = 1;
    const double len = det::hypot(double(tdx), double(tdy));
    o.roll = {true, float(tdx / len), float(tdy / len), 0, std::int8_t((tdx > 0) - (tdx < 0)), std::int8_t((tdy > 0) - (tdy < 0))};
    o.heading = det::atan2(o.roll.dy, o.roll.dx);
    w.objects.push_back(o);
}

}  // namespace

void pushFear(SystemContext& ctx, PlayerId owner, Fixed3 at, std::int32_t rangeTiles, std::int32_t amount) {
    World& w = ctx.world;
    if (amount <= 0) return;
    const std::int64_t range = std::int64_t(rangeTiles) * kTile, near = std::int64_t(std::max(1, rangeTiles - 1)) * kTile;
    const int ax = at.x / kTile, ay = at.y / kTile;
    std::vector<Creature*> seen;
    for (Creature& c : w.creatures) {
        if (!hit(ctx, owner, c)) continue;
        const std::int64_t dx = c.position.x - at.x, dy = c.position.y - at.y;
        if (dx * dx + dy * dy <= range * range && clearLine(ctx, ax, ay, c.position.x / kTile, c.position.y / kTile)) seen.push_back(&c);
    }
    for (Creature* c : seen) {
        const std::int64_t dx = c->position.x - at.x, dy = c->position.y - at.y;
        if (dx * dx + dy * dy <= near * near) c->fight.tempFear += amount / std::int32_t(seen.size());
    }
}

namespace {

const ShotRule* ruleOf(const SystemContext& ctx, std::uint8_t id) {
    const auto it = ctx.balance.shots.find(id);
    return it == ctx.balance.shots.end() ? nullptr : &it->second;
}

// Its area, this turn (0x4AC3C0): a square of data2 tiles each way (type 1) or a circle of data2
// tiles fading out (type 2), on every creature its owner does not own - allies too, no alliance
// test in the original - not invulnerable. A square also wears boulders by half its data1
// (0x4AC5A0); a circle hurts other owners' traps and doors too, unless of category 7 (0x4AC6D0).
void strikeArea(SystemContext& ctx, const ShotRule& shot, const World::Shot& s) {
    World& w = ctx.world;
    const int r = std::max(s.data2, 1), cx = s.at.x / kTile, cy = s.at.y / kTile;
    std::vector<EntityId> struck;
    for (Creature& v : w.creatures) {
        if (v.owner == s.owner || v.life.health <= 0 || v.down(w.tick) || v.carriedBy != 0 || w.tick < v.effects.invulnerableUntil) continue;
        const int vx = v.position.x / kTile, vy = v.position.y / kTile;
        if (shot.area == 1) {
            if (vx >= cx - r && vx <= cx + r - 1 && vy >= cy - r && vy <= cy + r - 1) struck.push_back(v.id);
            continue;
        }
        const double dist = det::hypot(double(v.position.x - s.at.x), double(v.position.y - s.at.y)) / kTile;
        if (dist < r) struck.push_back(v.id);
    }
    // NATIVE POLICY (bug fix, fix_area_damage): each victim of a type-2 area takes data1 by its own
    // distance; the original reuses the last victim's damage as the next one's base (register EDI,
    // 0x4AC8B3), the tiles taken row by row, so it fades from victim to victim.
    const bool compounding = shot.area == 2 && ctx.balance.policy.fixAreaDamage == 0;
    if (compounding)
        std::sort(struck.begin(), struck.end(), [&](EntityId a, EntityId b) {
            const Creature* ca = nullptr; const Creature* cb = nullptr;
            for (const Creature& v : w.creatures) { if (v.id == a) ca = &v; if (v.id == b) cb = &v; }
            const int ay = ca->position.y / kTile, by = cb->position.y / kTile;
            const int ax = ca->position.x / kTile, bx = cb->position.x / kTile;
            return ay != by ? ay < by : ax != bx ? ax < bx : a < b;  // no ties: one order on every standard library
        });
    if (shot.area == 1)
        for (Object& o : w.objects)
            if (o.roll.on && o.owner != s.owner) {
                const int ox = o.position.x / kTile, oy = o.position.y / kTile;
                if (ox >= cx - r && ox <= cx + r - 1 && oy >= cy - r && oy <= cy + r - 1) o.roll.dealt += s.data1 / 2;
            }
    if (shot.area == 2 && shot.category != 7) {
        const auto wear = [&](int x, int y, std::int32_t& health) {
            const double dist = det::hypot(double(World::tileCenter(x, y).x - s.at.x), double(World::tileCenter(x, y).y - s.at.y)) / kTile;
            if (dist < r) health -= std::int32_t(s.data1 * (r - dist) / r);
        };
        for (Trap& t : w.traps) if (!t.blueprint && t.owner != s.owner && t.health > 0) wear(t.x, t.y, t.health);
        for (Door& d : w.doors) if (!d.blueprint && d.owner != s.owner && d.health > 0) wear(d.x, d.y, d.health);
    }
    std::int64_t carried = s.data1;
    for (const EntityId id : struck)
        for (Creature& v : w.creatures)
            if (v.id == id) {
                const double dist = det::hypot(double(v.position.x - s.at.x), double(v.position.y - s.at.y)) / kTile;
                std::int32_t damage = shot.area == 1 ? s.data1 : std::int32_t(s.data1 * (r - dist) / r);
                if (compounding) damage = std::int32_t(carried = std::int64_t(double(carried) * (r - dist) / r));
                applyShot(ctx, shot, damage, s.data2, nullptr, v);
                break;
            }
}

// A shot of `id` born where `parent` is, standing still, with its data, owner, caster and target
// (a death / wall / hit child, 0x4AB180).
void spawnChild(SystemContext& ctx, std::uint8_t id, const World::Shot& parent) {
    if (const ShotRule* r = ruleOf(ctx, id)) {
        World::Shot c = parent;
        c.shot = id;
        c.dx = c.dy = 0;
        c.age = 0;
        c.ticksLeft = 1 << 30;
        c.turnsLeft = (r->flags & ShotRule::kAges) ? std::max<std::int32_t>(r->life, 1) : 1;
        ctx.world.addEffect(r->createEffect, c.at, c.owner);
        ctx.world.shots.push_back(c);
    }
}

// Create Creature at its end (process 1, 0x4AD7A0): data2 creatures of type data1 about where it
// is, its owner's; a Dark Angel's (type 23) leave after SKELETON_ARMY_DURATION_SECONDS.
void createCreatures(SystemContext& ctx, const World::Shot& s) {
    World& w = ctx.world;
    if (ctx.defs.creatures().find(std::uint16_t(s.data1)) == nullptr) return;
    bool timed = false;
    for (const Creature& c : w.creatures) if (c.id == s.caster) timed = isDefinition(c.definition, ctx.balance.ids.darkAngel);
    const std::int32_t count = std::clamp(s.data2, 1, 8);
    for (int k = 0; k < count; ++k) {
        const double a = 6.283185307 * k / count;
        const int x = (s.at.x + std::int32_t(det::cos(a) * kTile / 2)) / kTile, y = (s.at.y + std::int32_t(det::sin(a) * kTile / 2)) / kTile;
        if (!w.inside(x, y) || ctx.rules[w.tile(x, y).terrain].solid) continue;
        Creature& n = w.spawnCreature(std::uint16_t(s.data1), s.owner, 1, x, y);
        if (timed) n.leavesAt = w.tick + std::uint64_t(ctx.balance.variables.misc(data::Misc::SKELETON_ARMY_DURATION_SECONDS, 30)) * kTicksPerSecond;
    }
}

}  // namespace

void spawnShot(SystemContext& ctx, const ShotRule& shot, std::int32_t data1, std::int32_t data2, PlayerId owner, EntityId caster, Fixed3 at) {
    World::Shot s;
    s.shot = shot.id;
    s.data1 = data1;
    s.data2 = data2;
    s.owner = owner;
    s.caster = caster;
    s.at = {at.x, at.y, kTile / 2};
    spawnChild(ctx, shot.id, s);
}

void fireShot(SystemContext& ctx, const ShotRule& shot, std::int32_t data1, std::int32_t data2, PlayerId owner, Creature* target,
              Fixed3 at) {
    World& w = ctx.world;
    // NATIVE POLICY: shots act at once (no flight yet), so the flying effect
    // plays where it is fired, beside its creation effect.
    w.addEffect(shot.createEffect, at, owner);
    w.addEffect(shot.flyEffect, target ? Fixed3{target->position.x, target->position.y, 0x800} : at, owner);
    switch (shot.process) {
    case 0x16: spawnBoulder(ctx, owner, at, target); return;          // boulder (0x4AEBD0)
    case 0x0C:                                                          // alarm: the keeper is told (0x4AE120)
        w.script.events.push_back({data::TriggerAction::Information, 0x2F, std::uint32_t(at.y / kTile * w.width + at.x / kTile), owner});
        return;
    case 0x27:                                                          // Jack in the Box: the victim (0x4B02E0)
        if (target != nullptr && hostile(ctx, owner, target->owner)) hurtCreature(ctx, *target, data1);
        return;
    default: break;
    }
    if (shot.area == 1 || shot.area == 2) {  // an area that strikes every turn it lasts (0x4AC5A0 / 0x4AC6D0)
        spawnShot(ctx, shot, data1, data2, owner, 0, shot.area == 1 && target != nullptr ? target->position : at);
        return;
    }
    if (target != nullptr) applyShot(ctx, shot, data1, data2, nullptr, *target);
}

// Boulders roll (0x4A0E30): speed from BOULDER_SPEED_TILES_PER_SECOND and the
// damage left in them, as written; a creature they touch takes its full
// health (BOULDER_TO_CREATURE_DAMAGE_PERCENTAGE 50 of half) up to what is
// left; a door is smashed; enemies within BOULDER_FEAR_RANGE are afraid; a
// wall ahead or BOULDER_INITIAL_HEALTH dealt and it breaks (0x4A0930).
// It turns at tile centres and is worn by lava, water and sunken floors (below). NATIVE POLICY: a trap
// struck takes no shot of its own at it.
void runBoulders(SystemContext& ctx) {
    World& w = ctx.world;
    const auto var = [&](data::Misc m, std::int32_t d) { return ctx.balance.variables.misc(m, d); };
    const std::int32_t health = std::max(var(data::Misc::BOULDER_INITIAL_HEALTH, 4000), 1);
    const double s = double(var(data::Misc::BOULDER_SPEED_TILES_PER_SECOND, 4915)) / kTicksPerSecond;
    constexpr double kBaseSpeedFactor = 5;  // multiplier in the boulder's speed/health rule
    const std::int32_t ratio = var(data::Misc::BOULDER_SPEED_TO_HEALTH_RATIO, 50);
    const std::int32_t toCreature = std::max(var(data::Misc::BOULDER_TO_CREATURE_DAMAGE_PERCENTAGE, 50), 1);
    const std::int32_t fearRange = var(data::Misc::BOULDER_FEAR_RANGE, 4);
    std::vector<EntityId> broken;
    for (Object& o : w.objects) {
        if (!o.roll.on) continue;
        const double v = (s * ratio / 100) * (health - o.roll.dealt) / health + ((100 - ratio) * s * kBaseSpeedFactor) / 100;
        Fixed3 next{o.position.x + std::int32_t(o.roll.dx * v), o.position.y + std::int32_t(o.roll.dy * v), o.position.z};
        // Crossing its tile's centre line on one axis it looks ahead along that axis alone (0x4A0050 cuts
        // the step there; 0x4A0210 / 0x4A03E0 / 0x4A05B0 / 0x4A0770): free - on, a slant kept; a wall -
        // it rolls along the other axis to the free side (both free: the way it first leaned, at random
        // if it did not), or back when both are walled; each turn or reversal costs a tenth of its health
        // and the rest of that step. Doors do not stop it.
        {
            const int tx = o.position.x / kTile, ty = o.position.y / kTile;
            const Fixed3 centre = World::tileCenter(tx, ty);
            const auto walled = [&](int dx, int dy) { return !w.inside(tx + dx, ty + dy) || ctx.rules[w.tile(tx + dx, ty + dy).terrain].solid; };
            for (int axis = 0; axis < 2; ++axis) {
                float& along = axis == 0 ? o.roll.dx : o.roll.dy;
                float& across = axis == 0 ? o.roll.dy : o.roll.dx;
                const std::int32_t c = axis == 0 ? centre.x : centre.y, p = axis == 0 ? o.position.x : o.position.y,
                                   q = axis == 0 ? next.x : next.y;
                const int s = (along > 0) - (along < 0);
                if (s == 0 || std::int64_t(c - p) * s < 0 || std::int64_t(c - q) * s >= 0) continue;
                if (!walled(axis == 0 ? s : 0, axis == 0 ? 0 : s)) continue;
                const bool plus = !walled(axis == 0 ? 0 : 1, axis == 0 ? 1 : 0), minus = !walled(axis == 0 ? 0 : -1, axis == 0 ? -1 : 0);
                const int lean = axis == 0 ? o.roll.leanY : o.roll.leanX;
                if (plus && minus) { across = float(lean != 0 ? lean : (w.rng.below(2) == 0 ? 1 : -1)); along = 0; }
                else if (plus || minus) { across = plus ? 1.0f : -1.0f; along = 0; }
                else along = float(-s);
                o.roll.dealt += health / 10;
                o.heading = det::atan2(o.roll.dy, o.roll.dx);
                const std::int32_t pOther = axis == 0 ? o.position.y : o.position.x, qOther = axis == 0 ? next.y : next.x;
                const std::int32_t cut = pOther + std::int32_t(std::int64_t(qOther - pOther) * (c - p) / std::max<std::int64_t>(std::abs(q - p), 1) * s);
                next = axis == 0 ? Fixed3{c, cut, o.position.z} : Fixed3{cut, c, o.position.z};
                break;
            }
        }
        o.position = next;
        // Lava wears it by a sixth of its health a turn, water by a tenth, a sunken room floor (Portal, Temple,
        // Combat Pit: room types 3, 13, 16) by a third (0x4A10E0).
        if (beginsTurn(w.tick, ctx.balance.workPeriodTicks)) {
            const Tile& under = w.tile(o.position.x / kTile, o.position.y / kTile);
            const TerrainRule& ground = ctx.rules[under.terrain];
            const std::uint16_t room = under.roomIndex >= 0 ? ctx.balance.kindOf(w.rooms[std::size_t(under.roomIndex)].definition) : 0;
            if (ground.lava() || ground.water()) o.roll.dealt += health / (ground.lava() ? 6 : 10);
            else if (room == 3 || room == 13 || room == 16) o.roll.dealt += health / 3;
            // A trap it rolls onto fires at it and loses a quarter of its health (0x4A0930).
            for (Trap& t : w.traps)
                if (!t.blueprint && t.health > 0 && t.x == o.position.x / kTile && t.y == o.position.y / kTile && t.rolledOnBy != o.id) {
                    t.rolledOnBy = o.id;
                    t.health -= std::max(1, t.health / 4);
                    w.addSound(data::DefinitionKind::Traps, t.definition, SoundEvent::TrapFires, World::tileCenter(t.x, t.y));
                    t.firedAt = w.tick;
                }
        }
        // Creatures within half its width and theirs, each way (0x4A0930; Objects.kwd 0x32C, a tile).
        const data::Definition* od = ctx.defs.objects().find(o.definition);
        const std::int64_t width = od != nullptr && od->raw.size() >= 0x330 ? data::les32(od->raw.data() + 0x32C) : kTile;
        for (Creature& c : w.creatures) {
            if (c.life.health < 1 || c.down(w.tick) || c.carriedBy != 0) continue;
            const std::int64_t reach = (width + ctx.statsOf(c).width) / 2;
            if (std::abs(std::int64_t(c.position.x) - o.position.x) >= reach || std::abs(std::int64_t(c.position.y) - o.position.y) >= reach) continue;
            const std::int32_t damage = std::min(ctx.statsOf(c).hp / 2 * 100 / toCreature, health - o.roll.dealt);
            const std::int32_t before = c.life.health;
            hurtCreature(ctx, c, damage);
            o.roll.dealt += std::max(0, before - std::max(c.life.health, 0));
        }
        for (Door& d : w.doors)  // what is left of it, at most (0x4A0930)
            if (!d.blueprint && d.x == o.position.x / kTile && d.y == o.position.y / kTile && d.health > 0) {
                const std::int32_t take = std::min(d.health, std::max(health - o.roll.dealt, 0));
                d.health -= take;
                o.roll.dealt += take;
            }
        pushFear(ctx, o.owner, o.position, fearRange, var(data::Misc::BOULDER_FEAR_AMOUNT, 701) * (health - o.roll.dealt) / health);
        if (o.roll.dealt >= health) broken.push_back(o.id);
    }
    w.objects.erase(std::remove_if(w.objects.begin(), w.objects.end(),
                                   [&](const Object& o) { return std::find(broken.begin(), broken.end(), o.id) != broken.end(); }),
                    w.objects.end());
}

// Creature shots fly (0x4984d0 creates, 0x4ab180 moves): from the caster
// towards where the target stood, at Shots.kwd speed; the first creature
// the shot's filter takes within its reach (not the caster) is hit, a wall
// ends it, and so does going past the spell's range. Shots on the caster
// itself, or with no speed, act at once. Guided shots (process 0x1c) turn
// towards their target. NATIVE POLICY: the guided turn is instant (0x4af3a0's
// rate is untraced), no gravity, a hit box of a quarter tile, a spell's
// range plus a tile at most; its flying effect trails.
void launchShot(SystemContext& ctx, const ShotRule& shot, std::int32_t data1, std::int32_t data2, Creature& caster,
                Creature& target, std::int64_t range) {
    ctx.world.addSound(data::DefinitionKind::Shots, shot.id, SoundEvent::SpellIn, caster.position);
    if (shot.process == kInstant && shot.deathShot != 0) {  // onto the target, then its death shot there (0x4AFCB0)
        World::Shot s;
        s.data1 = data1;
        s.data2 = data2;
        s.owner = caster.owner;
        s.caster = caster.id;
        s.at = {target.position.x, target.position.y, kTile / 2};
        spawnChild(ctx, shot.deathShot, s);
        return;
    }
    if (&caster == &target || perTurnToPerTick(std::int64_t(shot.speedX4096) * kTile / 4096) <= 0) {
        applyShot(ctx, shot, data1, data2, &caster, target);
        return;
    }
    launchShotFrom(ctx, shot, data1, data2, caster.owner, caster.id, {caster.position.x, caster.position.y, 0}, target, range, true);
}

// A shot flying from `from` (a caster, or a trap's tile: 0x4A7FD0 aims it at
// the target) towards `target`; caster 0 for none.
namespace {
// A shot leaving `from` along (dx, dy) and `dzAim` up over that length; `target` what a guided one follows.
void fly(SystemContext& ctx, const ShotRule& shot, std::int32_t data1, std::int32_t data2, PlayerId owner, EntityId caster, Fixed3 from,
         double dx, double dy, double dzAim, EntityId target, std::int64_t range) {
    World& w = ctx.world;
    const std::int32_t step = std::max<std::int32_t>(1, std::int32_t(perTurnToPerTick(std::int64_t(shot.speedX4096) * kTile / 4096)));
    const double len = std::max(det::hypot(dx, dy), 1.0);
    World::Shot s;
    s.shot = shot.id;
    s.data1 = data1;
    s.data2 = data2;
    s.owner = owner;
    s.caster = caster;
    s.target = shot.process == kGuided && (shot.stages & 0x02) != 0 ? target : 0;  // only one whose process runs in flight
    s.at = {from.x, from.y, from.z > 0 ? from.z : kTile / 2};
    s.dx = std::int32_t(std::lround(dx / len * step));
    s.dy = std::int32_t(std::lround(dy / len * step));
    // Up or down at the same speed (0x4AB8A0: the horizontal speed is not cut for it); a lobbed shot
    // (flag 0x10) a little more up.
    s.dz = std::int32_t(std::lround(dzAim / std::max(det::hypot(len, dzAim), 1.0) * step)) + ((shot.flags & 0x10u) ? 0x400 / 16 / 5 : 0);
    s.ticksLeft = range > 0 ? std::int32_t((range + std::int64_t(ctx.balance.policy.shotRangeExtraTiles) * kTile) / std::max(step, 1)) + 1
                            : 1 << 30;  // a trap's shot: no range, its life
    s.turnsLeft = (shot.flags & ShotRule::kAges) ? std::max<std::int32_t>(shot.life, 1) : 1 << 30;
    w.addEffect(shot.createEffect, s.at, s.owner);
    w.shots.push_back(s);
}
}  // namespace

void launchShotFrom(SystemContext& ctx, const ShotRule& shot, std::int32_t data1, std::int32_t data2, PlayerId owner, EntityId caster,
                    Fixed3 from, Creature& target, std::int64_t range, bool lead) {
    // Towards the target's middle; a creature's cast where it will be.
    double ax = target.position.x, ay = target.position.y;
    if (lead) {
        const double turn = double(std::max<std::uint32_t>(ctx.balance.workPeriodTicks, 1));  // its move a turn, from its last tick's
        const double tiles = std::floor(det::hypot(ax - from.x, ay - from.y) / kTile);
        ax += (target.position.x - target.previous.x) * turn * tiles * 1.5;
        ay += (target.position.y - target.previous.y) * turn * tiles * 1.5;
    }
    const std::int32_t z = from.z > 0 ? from.z : kTile / 2;
    fly(ctx, shot, data1, data2, owner, caster, from, ax - from.x, ay - from.y,
        double(target.position.z + ctx.statsOf(target).height / 2 - z), target.id, range);
}

bool launchShotAhead(SystemContext& ctx, const ShotRule& shot, std::int32_t data1, std::int32_t data2, Creature& caster, std::int64_t range) {
    if (shot.process == kInstant || perTurnToPerTick(std::int64_t(shot.speedX4096) * kTile / 4096) <= 0) return false;  // these land on a target
    ctx.world.addSound(data::DefinitionKind::Shots, shot.id, SoundEvent::SpellIn, caster.position);
    fly(ctx, shot, data1, data2, caster.owner, caster.id, caster.position, det::cos(double(caster.motion.heading)) * kTile,
        det::sin(double(caster.motion.heading)) * kTile, 0, 0, range);
    return true;
}

// Shots in flight and standing (0x4AB180), a tick at a time - a turn is 5:
//   moving    on (velocity a fifth of a turn's); a wall (or the map's edge): the wall effect and its
//             wall child (0xC1); flag 1 ends it there (no death effect), flag 8 bounces it - the
//             blocked part turned back and halved - else it stands; slower than 128 a turn, it stops
//   striking  the first creature its filter takes (0xC6: 1 own side, 2 enemies, 3 all) whose box
//             meets its own - |dx|, |dy| < its radius + half the creature's width (0x4B5590) - not
//             its caster: the hit effect, its hit child (0xC4), what its process does; flag 2 ends it
//   area      every turn it lives, types 1 / 2 strike about it (strikeArea)
//   ending    its life in turns run out (flag 4): the death effect, its death child (0xBF; Create
//             Creature makes its creatures there); past its range it is simply gone
//   height    aimed at the target's middle; with mass it falls and a bouncing one rebounds at 2/3;
//             it strikes only within 2r + the creature's height of it
void runShots(SystemContext& ctx) {
    World& w = ctx.world;
    std::vector<World::Shot> flying;
    flying.swap(w.shots);
    for (World::Shot& s : flying) {
        const ShotRule* rule = ruleOf(ctx, s.shot);
        if (rule == nullptr) continue;
        const ShotRule& shot = *rule;
        const bool turn = beginsTurn(s.age);
        ++s.age;
        const auto end = [&] {  // its death effect and death child
            w.addEffect(shot.deathEffect, s.at, s.owner);
            if (shot.process == kCreateCreature) createCreatures(ctx, s);
            if (shot.deathShot != 0) spawnChild(ctx, shot.deathShot, s);
        };
        // Guided (process 0x1c, 0x4AF3A0): every eighth turn it turns wholly towards its target. The shipped
        // Guided Bolt runs its process only on striking, so it never does.
        if (s.target != 0 && turn && (w.tick / std::uint64_t(std::max<std::uint32_t>(ctx.balance.workPeriodTicks, 1))) % 8 == 0)
            for (const Creature& c : w.creatures)
                if (c.id == s.target && c.life.health > 0) {
                    const double speed = det::hypot(double(s.dx), double(s.dy));
                    const double gx = double(c.position.x - s.at.x), gy = double(c.position.y - s.at.y), len = det::hypot(gx, gy);
                    if (len > 1.0) { s.dx = std::int32_t(std::lround(gx / len * speed)); s.dy = std::int32_t(std::lround(gy / len * speed)); }
                }
        // Height (0x4B2030, 0x4B5020): one with mass falls (GRAVITY_CONSTANT x 256 a turn^2 in the
        // original's 16ths); on the floor a bouncing one comes back up at 2/3, any other stays down;
        // above 0x3000 it is put back at 0x2000.
        if (s.dz != 0 || (shot.mass != 0 && s.at.z > 0)) {
            if (shot.mass != 0 && s.at.z > 0)
                s.dz -= std::max(1, ctx.balance.variables.misc(data::Misc::GRAVITY_CONSTANT, 240) * 256 / 16 / 25);
            s.at.z += s.dz;
            if (s.at.z <= 0) {  // the first bounce 2/3 of its fall, each next 2/3 of the last bounce, to nothing
                s.at.z = 0;
                if ((shot.flags & ShotRule::kBounces) && s.rebound >= 0) {
                    s.rebound = s.rebound == 0 ? -s.dz * 2 / 3 : s.rebound * 2 / 3;
                    if (s.rebound <= 0) s.rebound = -1;
                }
                s.dz = s.rebound > 0 && (shot.flags & ShotRule::kBounces) ? s.rebound : 0;
                if (s.dz > 0) w.addSound(data::DefinitionKind::Shots, shot.id, 0x154, s.at);  // each bounce's sound
            }
            if (s.at.z > 0x3000) s.at.z = 0x2000;
        }
        if (s.dx != 0 || s.dy != 0) {
            // A shut door stops it like a wall, and an enemy's takes data1 (0x4529A0); a barricade
            // never stops a shot (0x4B2030).
            const auto doorAt = [&](std::int32_t x, std::int32_t y) -> Door* {
                for (Door& d : w.doors)
                    if (d.x == x / kTile && d.y == y / kTile && !d.open && !d.blueprint && !d.barricade && d.health > 0) return &d;
                return nullptr;
            };
            const auto open = [&](std::int32_t x, std::int32_t y) {
                return x >= 0 && y >= 0 && w.inside(x / kTile, y / kTile) && !ctx.rules[w.tile(x / kTile, y / kTile).terrain].solid &&
                       (doorAt(x, y) == nullptr || (s.at.x / kTile == x / kTile && s.at.y / kTile == y / kTile));
            };
            Fixed3 next{s.at.x + s.dx, s.at.y + s.dy, s.at.z};
            if (Door* d = doorAt(next.x, next.y); d != nullptr && !open(next.x, next.y) && !allied(w, d->owner, s.owner)) d->health -= s.data1;
            if (!open(next.x, next.y)) {
                w.addEffect(shot.wallEffect, s.at, s.owner);
                if (shot.wallShot != 0) spawnChild(ctx, shot.wallShot, s);
                if (shot.flags & ShotRule::kEndsOnWall) continue;
                if (shot.flags & ShotRule::kBounces) {
                    if (!open(next.x, s.at.y)) s.dx = -s.dx / 2;
                    if (!open(s.at.x, next.y)) s.dy = -s.dy / 2;
                } else {
                    s.dx = s.dy = 0;
                }
                if (std::abs(s.dx) + std::abs(s.dy) < perTurnToPerTick(8)) s.dx = s.dy = 0;  // 0x7F a 16th: 8 a turn
            } else {
                s.at = next;
            }
        }
        const bool friendly = shot.target == 1, any = shot.target == 3;
        Creature* struck = nullptr;
        if (shot.target >= 1 && shot.target <= 3)
            for (int pass = 0; pass < 2 && struck == nullptr; ++pass)  // all: enemies first
                for (Creature& c : w.creatures) {
                    if (c.id == s.caster || c.life.health < 1 || c.down(w.tick) || c.carriedBy != 0) continue;
                    const bool enemy = hostile(ctx, s.owner, c.owner);
                    if (friendly ? enemy : any ? (pass == 0) != enemy : !enemy) continue;
                    const std::int64_t reach = std::max<std::int64_t>(shot.radius, ctx.balance.policy.shotHitRadiusX4096 * kTile / 4096) +
                                               ctx.statsOf(c).width / 2;
                    const std::int64_t tall = 2 * shot.radius + ctx.statsOf(c).height;  // over or under it misses (0x4B5590)
                    if (std::abs(c.position.x - s.at.x) < reach && std::abs(c.position.y - s.at.y) < reach &&
                        std::abs(std::int64_t(s.at.z) - c.position.z) < tall) { struck = &c; break; }
                }
        if (struck != nullptr && (shot.area != 1 && shot.area != 2)) {
            Creature* caster = nullptr;
            for (Creature& c : w.creatures) if (c.id == s.caster) caster = &c;
            if (shot.hitShot != 0) spawnChild(ctx, shot.hitShot, s);
            if (shot.process == kWeb) {  // the web takes all within data2 tiles but the caster, its own too (0x4B0050)
                const std::int64_t r = std::int64_t(std::max(s.data2, 1)) * kTile;
                for (Creature& c : w.creatures)
                    if (c.id != s.caster && c.life.health > 0 && (c.position.x - s.at.x) * std::int64_t(c.position.x - s.at.x) +
                                                                       (c.position.y - s.at.y) * std::int64_t(c.position.y - s.at.y) <= r * r)
                        applyShot(ctx, shot, s.data1, s.data2, caster, c);
                if (shot.flags & ShotRule::kEndsOnHit) { end(); continue; }
            } else
            applyShot(ctx, shot, s.data1, s.data2, caster, *struck);
            if (shot.flags & ShotRule::kEndsOnHit) { end(); continue; }
        }
        if (turn && (shot.area == 1 || shot.area == 2)) strikeArea(ctx, shot, s);
        if (turn && shot.process == kCyclone) {  // every turn (0x4AE990): all within data1 tiles but the caster are
            // caught - spun by r x 0x600000 / (d + r x 4096) of a turn's 2^24 and held (state 0xD2); those
            // its owner does not own lose maxHP x (d + r) / 2r x data2 / 100 (the Wind spell's data2 is 0)
            const double r = std::max(s.data1, 1) * double(kTile);
            for (Creature& c : w.creatures) {
                if (c.id == s.caster || c.life.health <= 0 || c.carriedBy != 0) continue;
                const double d = det::hypot(double(c.position.x - s.at.x), double(c.position.y - s.at.y));
                if (d > r) continue;
                c.motion.heading += static_cast<float>(r * 0x600000 / (d + r * 4096) / 16777216.0 * 6.283185307);
                if (!c.stunned(w.tick)) c.life.stunnedSince = w.tick;
                c.life.stunnedUntil = std::max(c.life.stunnedUntil, w.tick + 5);
                if (c.owner != s.owner && s.data2 > 0) hurtCreature(ctx, c, std::int32_t(ctx.statsOf(c).hp * (d + r) / (2 * r) * s.data2 / 100));
            }
        }
        if (turn && --s.turnsLeft <= 0) { end(); continue; }
        if (--s.ticksLeft <= 0) continue;  // past its range: gone, no death effect or child (0x4AB180 +0x155)
        // Its trail effect (0xAC) for its life: in flight every other tick, standing every turn.
        if ((s.dx != 0 || s.dy != 0) ? w.tick % 2 == 0 : turn) w.addEffect(shot.flyEffect, s.at, s.owner);
        w.shots.push_back(s);
    }
}

int raiseBodies(SystemContext& ctx, PlayerId owner, std::uint16_t creature, int x, int y) {
    World& w = ctx.world;
    if (ctx.defs.creatures().find(creature) == nullptr) return 0;
    std::vector<Fixed3> rising;
    w.bodies.erase(std::remove_if(w.bodies.begin(), w.bodies.end(), [&](const Body& b) {
                       if (b.carriedBy != 0 || b.position.x / kTile != x || b.position.y / kTile != y) return false;
                       rising.push_back(b.position);
                       return true;
                   }),
                   w.bodies.end());
    for (const Fixed3& at : rising) {
        Creature& c = w.spawnCreature(creature, owner, 1, x, y);
        c.position = c.previous = at;
        w.addEffect(0x144, at, owner);
    }
    return int(rising.size());
}

void runShotEffects(SystemContext& ctx) {
    World& w = ctx.world;
    if (!beginsSecond(w.tick)) return;
    for (Creature& c : w.creatures)
        if (w.tick < c.effects.poisonUntil && c.effects.poisonPerSecond > 0) hurtCreature(ctx, c, c.effects.poisonPerSecond);
}

}  // namespace dk2::game
