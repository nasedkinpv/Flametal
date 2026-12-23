#pragma once
// Deterministic game RNG (xorshift64*). Every random decision in the
// simulation draws from World::rng so a seed reproduces a run exactly
// (replays, saves, future network sync). Never use <random> engines or
// time-based seeds inside systems.
#include <cstdint>

namespace dk2::game {

class Random {
public:
    explicit Random(std::uint64_t seed = 0x9E3779B97F4A7C15ull) : state_(seed ? seed : 1) {}
    std::uint64_t next() {
        state_ ^= state_ >> 12;
        state_ ^= state_ << 25;
        state_ ^= state_ >> 27;
        return state_ * 0x2545F4914F6CDD1Dull;
    }
    // Uniform in [0, n), n > 0 (bias is negligible for game ranges).
    std::uint32_t below(std::uint32_t n) { return static_cast<std::uint32_t>((next() >> 32) % n); }
    std::int32_t range(std::int32_t lo, std::int32_t hi) {  // inclusive
        return lo + static_cast<std::int32_t>(below(static_cast<std::uint32_t>(hi - lo + 1)));
    }
    std::uint64_t state() const { return state_; }

private:
    std::uint64_t state_;
};

}  // namespace dk2::game
