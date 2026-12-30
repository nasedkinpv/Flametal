#pragma once
// The press that ends what has the whole screen to itself (a movie, the unlocks): Esc, Space, Enter or a mouse
// button that goes down after it began. What was down before does not count, nor what comes within kDeaf of the
// beginning (a double click on "Continue"); and it is over only once the press is let go of: that press is its
// own, not the next screen's.
#include "dk2_render/FrameProtocol.h"

#include <algorithm>
#include <cstdint>
#include <iterator>

namespace native_game {

class SkipPress {
public:
    static constexpr double kDeaf = 0.4;
    void begin(const DK2MInputState& input, double now) { eventsRead_ = input.event_write; began_ = now; }
    bool pressed(const DK2MInputState& input, double now) {
        if (input.event_write - eventsRead_ > DK2M_INPUT_EVENT_CAPACITY) eventsRead_ = input.event_write - DK2M_INPUT_EVENT_CAPACITY;
        bool any = false;
        for (; eventsRead_ != input.event_write; ++eventsRead_) {
            const DK2MInputEvent& e = input.events[eventsRead_ % DK2M_INPUT_EVENT_CAPACITY];
            if (e.value == 0) continue;
            any = any || (e.type == DK2M_INPUT_EVENT_BUTTON && e.code < 2) ||
                  (e.type == DK2M_INPUT_EVENT_KEY && std::find(std::begin(kKeys), std::end(kKeys), e.code) != std::end(kKeys));
        }
        return any && now - began_ >= kDeaf;
    }
    void end() { ended_ = true; }
    bool ended() const { return ended_; }
    // Whether it ended and nothing that ends one is down any more, from the frame after on (a second at most: a
    // key whose release the window never saw).
    bool over(const DK2MInputState& input, double now) {
        if (!ended_) return false;
        if (over_ < 0) { over_ = now; return false; }
        const bool held = (input.buttons & 3u) != 0 ||
                          std::any_of(std::begin(kKeys), std::end(kKeys), [&](std::uint8_t k) { return (input.keys[k >> 3] >> (k & 7) & 1u) != 0; });
        return !held || now - over_ > 1.0;
    }

private:
    static constexpr std::uint8_t kKeys[] = {0x01, 0x39, 0x1C, 0x9C};  // Esc, Space, Enter, the pad's Enter
    std::uint32_t eventsRead_ = 0;
    double began_ = 0, over_ = -1;
    bool ended_ = false;
};

}  // namespace native_game
