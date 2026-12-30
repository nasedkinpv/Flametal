#pragma once
#include "../native_frontend/NativeWorldCamera.h"
#include "dk2_ui/Input.h"
#include "dk2_render/FrameProtocol.h"

#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <iterator>
#include <vector>

namespace native_game {

// The host's mouse as pointer 0 for the interface (a touch shell sends each
// finger as its own pointer): button edges, moves and the wheel become gestures; so do the keys
// that walk a menu, while one is up (`keys`).
struct MouseGestures {
    // A notch of a wheel in a list, canvas points: a row and a bit, so a notch never passes one unseen.
    static constexpr float kNotch = 48;
    // A held arrow or Tab goes again after this long, then this often (seconds).
    static constexpr double kRepeatAfter = 0.38, kRepeatEvery = 0.085;
    bool keys = false;  // a menu is up: its keys become Key gestures (the level's own keys stay the level's)
    std::array<std::uint8_t, 32> keyStruck{};  // keys that went down since the last frame, by the host's events (held or not by now)
    std::array<bool, 16> keyHeld{};
    std::array<double, 16> keyNext{};
    bool scrollEvents = false;  // the host sends DK2M_INPUT_EVENT_SCROLL: its wheel_y is the camera's alone

    dk2::ui::GestureRecognizer recognizer;
    std::uint32_t buttons = 0, wheel = 0;
    bool wheelSeen = false;
    dk2::ui::Vec2 last{-1, -1};
    std::uint32_t eventsRead = 0;
    bool eventsSeen = false;

    // What the host sent up to now was for another screen (a movie): the next feed() begins after it.
    void forget(const DK2MInputState& input) {
        eventsRead = input.event_write;
        eventsSeen = true;
        keyStruck.fill(0);
        wheel = input.wheel_y;
    }

    // The host publishes the cursor in 0..1 of the view (y from the top); the interface works in points.
    void feed(const DK2MInputState& input, float viewW, float viewH, float scale, double now, std::vector<dk2::ui::Gesture>& out) {
        out.clear();
        const dk2::ui::Vec2 cursor{input.cursor_x * viewW / scale, input.cursor_y * viewH / scale};
        const auto button = [&](std::uint32_t bit, bool is) {
            if (((buttons & bit) != 0u) == is) return;
            buttons = is ? buttons | bit : buttons & ~bit;
            recognizer.pointer({0, dk2::ui::PointerKind::Mouse, is ? dk2::ui::Phase::Began : dk2::ui::Phase::Ended, cursor, bit, now}, out);
        };
        // Presses from the host's event queue: a click quicker than a frame
        // still lands (the state below only shows where the buttons are now).
        if (!eventsSeen) eventsRead = input.event_write, eventsSeen = true;
        if (input.event_write - eventsRead > DK2M_INPUT_EVENT_CAPACITY) eventsRead = input.event_write - DK2M_INPUT_EVENT_CAPACITY;
        for (; eventsRead != input.event_write; ++eventsRead) {
            const DK2MInputEvent& e = input.events[eventsRead % DK2M_INPUT_EVENT_CAPACITY];
            if (e.type == DK2M_INPUT_EVENT_BUTTON && e.code < 2) button(1u << e.code, e.value != 0);
            if (e.type == DK2M_INPUT_EVENT_KEY && e.value != 0 && e.code < 256) keyStruck[e.code >> 3] |= std::uint8_t(1u << (e.code & 7));
            if (e.type == DK2M_INPUT_EVENT_SCROLL && e.code < 4) {
                // A measured distance moves what is under the pointer that far on the screen; a notch a row and a bit.
                const float by = float(e.value) / 64.0f * (e.code >= DK2M_SCROLL_NOTCHES_Y ? kNotch : 1.0f / scale);
                scrollEvents = true;
                static const bool kLog = std::getenv("DK2_SCROLL_LOG") != nullptr;  // what the host sent and what a list makes of it
                if (kLog) std::fprintf(stderr, "NATIVE_SCROLL %s %s %.2f -> %.1f points\n", e.code >= DK2M_SCROLL_NOTCHES_Y ? "notches" : "distance",
                                       (e.code & 1u) ? "x" : "y", double(e.value) / 64.0, double(by));
                recognizer.scroll({cursor, (e.code & 1u) ? dk2::ui::Vec2{by, 0} : dk2::ui::Vec2{0, by}}, out);
            }
        }
        for (const std::uint32_t bit : {1u, 2u}) button(bit, (input.buttons & bit) != 0u);
        if ((input.flags & DK2M_INPUT_CURSOR_VALID) && (cursor.x != last.x || cursor.y != last.y))
            recognizer.pointer({0, dk2::ui::PointerKind::Mouse, input.buttons & 3u ? dk2::ui::Phase::Moved : dk2::ui::Phase::Hover,
                                cursor, 0, now}, out);
        // A host that sends no scroll events: its wheel's notches (120 each) from the camera's counter.
        // (This was every host's path, at 40 points a unit: a notch 4800 points, a touchpad's point 400.)
        if (wheelSeen && input.wheel_y != wheel && !scrollEvents)
            recognizer.scroll({cursor, {0, float(native_world_camera::detail::wheelDelta(input.wheel_y, wheel)) / -120.0f * kNotch}}, out);
        wheel = input.wheel_y;
        wheelSeen = true;
        last = cursor;
        recognizer.update(now, out);
        navigate(input, now, out);
    }

    // The keys that walk a menu (DirectInput scan codes, as every shell publishes them): a Key gesture
    // when one goes down, and again while an arrow or Tab is held.
    void navigate(const DK2MInputState& input, double now, std::vector<dk2::ui::Gesture>& out) {
        using K = dk2::ui::NavKey;
        struct Map { std::uint8_t code; K key; bool repeats; };
        static constexpr Map kMap[] = {
            {0xC8, K::Up, true}, {0xD0, K::Down, true}, {0xCB, K::Left, true}, {0xCD, K::Right, true},
            {0x0F, K::Next, true},                                             // Tab (with Shift: Prev)
            {0x1C, K::Activate, false}, {0x9C, K::Activate, false}, {0x39, K::Activate, false},  // Enter, the pad's, Space
            {0x01, K::Back, false}, {0x10, K::TabLeft, false}, {0x12, K::TabRight, false},  // Esc, Q, E
        };
        const auto held = [&](std::uint8_t code) { return (input.keys[code >> 3] >> (code & 7) & 1u) != 0; };
        const auto struckNow = [&](std::uint8_t code) { return (keyStruck[code >> 3] >> (code & 7) & 1u) != 0; };
        const bool shift = held(0x2A) || held(0x36) || struckNow(0x2A) || struckNow(0x36);
        for (std::size_t i = 0; i < std::size(kMap); ++i) {
            // Down now, or down and up again since the last frame (the host's event: a quick key, a slow frame).
            const bool struck = (keyStruck[kMap[i].code >> 3] >> (kMap[i].code & 7) & 1u) != 0;
            const bool is = held(kMap[i].code), was = keyHeld[i] && !struck;
            keyHeld[i] = is;
            if (!keys || (!is && !struck)) continue;  // (what was held as the menu came up is not pressed in it)
            if (was && (!kMap[i].repeats || now < keyNext[i])) continue;
            keyNext[i] = now + (was ? kRepeatEvery : kRepeatAfter);
            dk2::ui::Gesture g;
            g.type = dk2::ui::Gesture::Type::Key;
            g.key = kMap[i].key == K::Next && shift ? K::Prev : kMap[i].key;
            out.push_back(g);
        }
        keyStruck.fill(0);
    }
};

}  // namespace native_game
