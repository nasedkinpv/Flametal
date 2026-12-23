#pragma once

#include <cstdint>

namespace dk2::game {

// Native movement/interpolation is 20 Hz. The shipped level-info clock
// (+0x1182) advances the original rules at four turns per second.
inline constexpr int kTicksPerSecond = 20;
inline constexpr int kTurnsPerSecond = 4;
inline constexpr std::uint32_t kTicksPerTurn = kTicksPerSecond / kTurnsPerSecond;
static_assert(kTicksPerSecond % kTurnsPerSecond == 0);

constexpr std::uint32_t turnPeriod(std::uint32_t period = kTicksPerTurn) { return period == 0 ? 1 : period; }
constexpr std::uint64_t turnsToTicks(std::uint64_t turns, std::uint32_t period = kTicksPerTurn) {
    return turns * turnPeriod(period);
}
constexpr std::uint64_t ticksToTurns(std::uint64_t ticks, std::uint32_t period = kTicksPerTurn) {
    return ticks / turnPeriod(period);
}
constexpr bool beginsTurn(std::uint64_t tick, std::uint32_t period = kTicksPerTurn, std::uint32_t every = 1) {
    return tick % turnsToTicks(turnPeriod(every), period) == 0;
}
constexpr std::uint64_t turnAtOrAfter(std::uint64_t tick, std::uint32_t period = kTicksPerTurn) {
    return ticksToTurns(tick, period) + !beginsTurn(tick, period);
}
constexpr bool beginsSecond(std::uint64_t tick, std::uint32_t every = 1) { return beginsTurn(tick, kTicksPerSecond, every); }
constexpr std::uint64_t secondsToTicks(std::uint64_t seconds) { return seconds * kTicksPerSecond; }
constexpr std::uint64_t ticksToSeconds(std::uint64_t ticks) { return ticks / kTicksPerSecond; }
constexpr std::int64_t perTurnToPerTick(std::int64_t value) { return value / kTicksPerTurn; }

}  // namespace dk2::game
