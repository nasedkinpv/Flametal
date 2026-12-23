#pragma once
// Optional output of one simulation tick, owned by the caller (never saved): why each worker (imp)
// took the job it took, and what became of a reservation it held - as decided, not searched again.
#include "dk2_game/World.h"

#include <cstdint>
#include <vector>

namespace dk2::game {

enum class WorkerEvent : std::uint8_t {
    Chose,      // took `kind` at `tile`, standing on `stand`: the `rank`-th nearest of `of` candidates
    NoRoute,    // a candidate whose stand it cannot walk to (the next is tried)
    TookSlot,   // ... and that spot was another imp's (`other`), nearer to it: that one stops
    LostSlot,   // its spot taken by `other`
    OrderGone,  // its dig order was removed (untagged, or dug by another) on the way or at work
    OffStand,   // not on its stand when the work step came (carried, pushed): the job dropped
    Throttled,  // its keeper's four full searches this turn are spent: looks again in 1-2 s
    NoWork,     // nothing found: idles, looks again in a second
};

struct WorkerTrace {
    EntityId watch = 0;  // 0: every keeper's workers
    struct Entry {
        EntityId creature;
        WorkerEvent event;
        const char* step;  // the search it came from ("dig again", "full", "home with gold" ...), or ""
        JobKind kind = JobKind::None;
        std::int32_t tile = -1, stand = -1;
        int rank = -1, of = 0;
        EntityId other = 0;
    };
    std::vector<Entry> entries;
    const char* step = "";  // set by the search while it runs
    bool wants(EntityId c) const { return watch == 0 || watch == c; }
};

}  // namespace dk2::game
