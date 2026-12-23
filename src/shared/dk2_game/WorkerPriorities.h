#pragma once
// Searchable tasks, not creature states: seen and fog tags both assign Dig;
// deliveries, fights and flight are never candidates for a new civilian job.
#include <cstdint>
#include <vector>

namespace dk2::game {

enum class WorkerTask : std::uint8_t {
    Dig, Claim, ConvertRoom, AttackFloor, Crate, Rescue, Corpse, Reinforce, Repair, Gold, LooseObject, FogDig,
};

struct WorkerPriorities {
    using Order = std::vector<WorkerTask>;
    Order idle, drop; // optional ordered prefixes; empty inherits the built-in behaviour for that context
};

} // namespace dk2::game
