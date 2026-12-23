#pragma once
// Optional output of one simulation tick, owned by the caller (never saved).
#include "dk2_game/World.h"

#include <cstddef>
#include <vector>

namespace dk2::game {

enum class NeedOutcome { NotDue, CannotInterrupt, RetryLater, CannotStart, NoRoomTile, NoRoute, Started };

struct NeedTrace {
    EntityId watch = 0; // 0: all keeper creatures in the needs pass
    struct Entry { EntityId creature; std::size_t rule; JobKind from, to; NeedOutcome outcome; };
    std::vector<Entry> entries; // only due rules, in actual evaluation order; rule indexes Balance::needs
};

} // namespace dk2::game
