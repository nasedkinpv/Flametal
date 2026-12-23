#pragma once
// Each system's runtime dependencies. Mutable state lives in World, not
// in individual systems, so a snapshot/replay runs the same rules.

#include "dk2_game/Balance.h"
#include "dk2_game/CreatureStats.h"
#include "dk2_game/Pathfinding.h"
#include "dk2_game/Rules.h"
#include "dk2_game/World.h"
#include <optional>

namespace dk2::game {

struct WorkerTrace;

class CreatureGrid;

struct SystemContext {
    const data::GameDefinitions& defs;
    World& world;
    const TerrainRules& rules;
    Pathfinder& paths;
    const Balance& balance;
    const CreatureStatsTable& stats;
    // Per tick, avoid searching every creature per blow/step on maps without a toller.
    mutable std::optional<bool> hasCryptToller = std::nullopt;
    // Set for a traced tick (Simulation::tick): the workers' decisions are written there.
    WorkerTrace* workerTrace = nullptr;
    // Who is near, while a system's turn over the creatures keeps it (CreatureGrid.h); none: ask everyone.
    const CreatureGrid* creatureGrid = nullptr;

    // The creature's numbers at its level.
    const CreatureStats& statsOf(const Creature& c) const { return stats.of(c.definition, c.level); }
};

// Effects.kwd ids the records name (checked against the bank's names):
// a room's event effects (Rooms.kwd 898 + 2k: e.g. Library 0 Researched
// Item, 1 New Spell Book; Workshop 0 Manufactured Item, 1 New Manufacture
// Crate; Lair 1 Lair Bed; Portal 1 Portal Sacking; Hatchery 0 hatching;
// Treasury 1 Coin Spill; Wooden Bridge 0 Burning Bridge), an object's
// (Objects.kwd 852 slap, 854 death, 856 idle), a door's death (Doors.kwd
// 562) and a trap's (Traps.kwd 500 out of mana, 502 idle, 504 death).
inline std::uint16_t recordEffect(const data::Definition* d, std::size_t offset) {
    return d != nullptr && d->raw.size() >= offset + 2 ? data::le16(d->raw.data() + offset) : 0;
}

inline std::uint32_t objectFlags(const SystemContext& ctx, std::uint16_t def) {
    const auto* d = ctx.defs.objects().find(def);
    return d && d->raw.size() >= 0x348 ? data::le32(d->raw.data() + 0x344) : 0u;
}

}  // namespace dk2::game
