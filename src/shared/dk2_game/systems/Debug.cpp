// The debug tab's commands (DebugCommands.h). Each does what the game already does somewhere else:
// a creature made as the portals and boxes make theirs, gold stored as any income is, mana up to
// the keeper's maximum, a level and the map as the Increase Level and Reveal Map boxes give them
// (systems/Specials.cpp).
#include "dk2_game/DebugCommands.h"
#include "dk2_game/systems/CreaturesSystems.h"
#include "dk2_game/systems/EconomySystems.h"

#include <algorithm>
#include <cstdlib>
#include <limits>

namespace dk2::game {
namespace {

// The open, dry tile nearest (x, y), ring by ring out to 12 tiles; -1 none.
std::int32_t openTileNear(const SystemContext& ctx, int x, int y) {
    const World& w = ctx.world;
    for (int r = 0; r <= 12; ++r)
        for (int dy = -r; dy <= r; ++dy)
            for (int dx = -r; dx <= r; ++dx) {
                if (std::max(std::abs(dx), std::abs(dy)) != r || !w.inside(x + dx, y + dy)) continue;
                const TerrainRule& rule = ctx.rules[w.tile(x + dx, y + dy).terrain];
                if (!rule.solid && !rule.water() && !rule.lava()) return (y + dy) * w.width + x + dx;
            }
    return -1;
}

}  // namespace

void applyDebugCommand(SystemContext& ctx, const Command& command) {
    namespace dc = debug_command;
    World& w = ctx.world;
    const PlayerId p = command.player;
    Player* keeper = p >= kFirstKeeper && p < 8 ? w.player(p) : nullptr;
    if (keeper == nullptr) return;
    const auto own = [&](const Creature& c) { return c.owner == p && c.life.health > 0 && !c.hero; };
    if (command.kind == dc::kSpawnCreature) {
        if (ctx.defs.creatures().find(command.room) == nullptr) return;
        const std::int32_t t = openTileNear(ctx, command.x, command.y);
        if (t < 0) return;
        Creature& c = w.spawnCreature(command.room, p, 1, t % w.width, t / w.width);
        initHealth(ctx, c);
    } else if (command.kind == dc::kAddGold) {
        const std::int32_t amount = std::clamp(command.x, 0, 1000000);
        spillGold(ctx, p, storeGold(ctx, p, amount));
    } else if (command.kind == dc::kFillStores) {
        storeGold(ctx, p, std::numeric_limits<std::int32_t>::max() / 2);  // the rest has nowhere to go
    } else if (command.kind == dc::kFullMana) {
        keeper->mana = std::max<std::int64_t>(keeper->mana, ctx.balance.maxMana);
    } else if (command.kind == dc::kLevelUp) {
        for (Creature& c : w.creatures)
            if (own(c)) { levelUp(ctx, c); c.life.health = ctx.statsOf(c).hp; }
    } else if (command.kind == dc::kRevealMap) {
        if (w.explored.size() == w.tiles.size())
            for (std::uint8_t& e : w.explored) e |= std::uint8_t(1u << p);
    }
}

}  // namespace dk2::game
