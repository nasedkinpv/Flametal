// Auras: a creature that changes its keeper's others near it. NATIVE, for mods - the original has
// nothing of the kind; a creature's reach and what it gives are its own keys ([creatures.*]
// aura_tiles, aura_heal, aura_anger, aura_work_percent; mods/README.md). The giver must be up and
// free (not knocked out, not a captive; one in the hand is out of the world); it does not affect
// itself, captives or the fallen. Several in reach: the health and anger of each, the best work rate.
#include "dk2_game/systems/CreaturesSystems.h"

#include <algorithm>

namespace dk2::game {
namespace {

bool gives(const SystemContext& ctx, const Creature& a) {
    return a.life.health >= 1 && !a.down(ctx.world.tick) && a.captive.place == Creature::Captivity::Place::None;
}

bool reaches(const Creature& a, const Creature& c, std::int32_t tiles) {
    const std::int64_t dx = a.position.x - c.position.x, dy = a.position.y - c.position.y, r = std::int64_t(tiles) * kTile;
    return dx * dx + dy * dy <= r * r;
}

}  // namespace

void runAuras(SystemContext& ctx) {
    World& w = ctx.world;
    if (!beginsSecond(w.tick)) return;
    for (const Creature& a : w.creatures) {
        if (a.life.health < 1) continue;  // not come yet, or fallen
        const CreatureStats& s = ctx.statsOf(a);
        if (s.auraTiles <= 0 || (s.auraHeal == 0 && s.auraAnger == 0) || !gives(ctx, a)) continue;
        for (Creature& c : w.creatures) {
            if (c.id == a.id || c.owner != a.owner || !gives(ctx, c) || !reaches(a, c, s.auraTiles)) continue;
            if (s.auraHeal != 0) c.life.health = std::clamp(c.life.health + s.auraHeal, 1, ctx.statsOf(c).hp);
            if (s.auraAnger > 0) c.life.addAnger(Anger::Other, s.auraAnger);
            for (int k = 0; s.auraAnger < 0 && k < int(Anger::Count); ++k) c.life.addAnger(Anger(k), s.auraAnger);
        }
    }
}

std::int32_t auraWorkPercent(const SystemContext& ctx, const Creature& c) {
    std::int32_t best = 0;
    for (const Creature& a : ctx.world.creatures) {
        if (a.id == c.id || a.owner != c.owner || a.life.health < 1) continue;
        const CreatureStats& s = ctx.statsOf(a);
        if (s.auraTiles > 0 && s.auraWorkPercent > best && gives(ctx, a) && reaches(a, c, s.auraTiles)) best = s.auraWorkPercent;
    }
    return best;
}

}  // namespace dk2::game
