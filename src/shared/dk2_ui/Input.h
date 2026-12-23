#pragma once
// Input for the interface, the same on every platform: the shell turns mouse,
// touch and pen into pointer events (ids, phases, positions in canvas
// points) and keys into key events; the GestureRecognizer turns pointers
// into taps, long presses, drags, pinches and two-finger pans. A mouse is
// pointer 0 with buttons; each finger is its own pointer.
#include <cstdint>
#include <vector>

namespace dk2::ui {

struct Vec2 {
    float x = 0, y = 0;
    Vec2 operator+(Vec2 o) const { return {x + o.x, y + o.y}; }
    Vec2 operator-(Vec2 o) const { return {x - o.x, y - o.y}; }
    Vec2 operator*(float s) const { return {x * s, y * s}; }
    float length() const;
};

enum class PointerKind : std::uint8_t { Mouse, Touch, Pen };
enum class Phase : std::uint8_t { Began, Moved, Ended, Cancelled, Hover };

struct PointerEvent {
    std::uint32_t id = 0;        // mouse 0; touches their own ids
    PointerKind kind = PointerKind::Mouse;
    Phase phase = Phase::Hover;
    Vec2 at;                     // canvas points
    std::uint32_t buttons = 0;   // mouse: 1 left, 2 right, 4 middle (the one that changed for Began/Ended)
    double time = 0;             // seconds
};

struct ScrollEvent { Vec2 at; Vec2 delta; };          // wheel / trackpad, points
// The keys that walk a menu, the same on every platform (the shell's keys become these in
// native_game/MouseGestures.h): the arrows move the focus, Tab and Shift+Tab go through every control
// in turn, Enter or Space presses the focused one, Esc goes back, Q and E turn a row of tabs.
enum class NavKey : std::uint8_t { None, Up, Down, Left, Right, Next, Prev, Activate, Back, TabLeft, TabRight };

// What the recognizer makes of the pointers.
struct Gesture {
    enum class Type : std::uint8_t {
        Tap,          // pointer up close to where it went down, quickly
        SecondaryTap, // right click, or a two-finger tap
        LongPress,    // held still past longPressSeconds
        DragBegan, DragMoved, DragEnded,  // one pointer moving past the slop
        DragCancelled,  // that drag given up (a second finger came: a pan or pinch, not an order)
        Pinch,        // two pointers: scale change about centre
        Pan,          // two pointers: centre moving
        Rotate,       // three pointers moving sideways: delta.x radians since the last event (rightwards +)
        Hover,        // a mouse moving with no button down
        Scroll,
        Key,          // a menu's key went down, or repeats while held (`key`)
    } type = Type::Tap;
    Vec2 at;          // where (centre for two pointers)
    Vec2 delta;       // drag/pan/scroll movement since the last event
    float scale = 1;  // pinch: factor since the last event
    PointerKind kind = PointerKind::Mouse;
    std::uint32_t buttons = 0;
    NavKey key = NavKey::None;
};

class GestureRecognizer {
public:
    float slop = 8;                 // points a pointer may wander and still tap
    double longPressSeconds = 0.5;
    // A finger drags only this long after it landed, so a second one that
    // follows makes a pan or pinch, not an order (UIScrollView waits ~0.15 s).
    double touchDragDelay = 0.12;

    // Feeds one event; appends what it recognised to `out`.
    void pointer(const PointerEvent& e, std::vector<Gesture>& out);
    void scroll(const ScrollEvent& e, std::vector<Gesture>& out);
    // Long presses fire with time passing, not on events.
    void update(double now, std::vector<Gesture>& out);

private:
    struct Down {
        std::uint32_t id = 0;
        PointerKind kind = PointerKind::Mouse;
        Vec2 start, last;
        double since = 0;
        std::uint32_t buttons = 0;
        bool dragging = false, pressed = false;  // pressed: the long press fired
    };
    std::vector<Down> down_;
    bool twoFinger_ = false;      // a pinch/pan (or a third finger) happened since the second finger came
    // Two fingers were down: every finger belongs to that gesture until all
    // have lifted - one left behind neither drags nor taps (UIKit's rule).
    bool consumed_ = false;
    float lastSpan_ = 0;
    Vec2 lastCentre_, lastThree_;
    // Where the pair began: until they move past the slop from it (apart or
    // along) they are still a two-finger tap - live fingers wobble.
    Vec2 pairCentre_;
    float pairSpan_ = 0;
    static constexpr float kTurnPerPoint = 3.14159265f / 600;  // a 600-point swipe turns half round
};

}  // namespace dk2::ui
