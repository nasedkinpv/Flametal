#pragma once

#include "dk2_game/World.h"

#include <utility>

namespace dk2::game {

// An attempted need/mood interrupt may replace the job and route before it finds
// out that the destination is unreachable. Keep the old assignment on failure,
// but not the rest of the world: retries, anger, notices and RNG are real effects.
template<class Start>
bool tryJobInterrupt(Creature& c, Start start) {
    const Job job = c.job;
    CreatureMotion motion = c.motion;
    if (start()) {
        c.life.workUntil = 0;
        return true;
    }
    c.job = job;
    c.motion = std::move(motion);
    return false;
}

} // namespace dk2::game
