#pragma once
// Timing and input traces on stderr (frame stats, taps, orders): only with DK2_STATS set in the
// environment, so a played game stays quiet.
#include <cstdlib>

namespace native_game {
inline bool statsOn() {
    static const bool on = std::getenv("DK2_STATS") != nullptr;
    return on;
}
}  // namespace native_game
