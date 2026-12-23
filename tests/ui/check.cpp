// Interface self-check: gestures from pointers, routing between the
// interface and the world, the draw list, and the original fonts/strings.
//   ui_check [<game dir>]
#include "dk2_data/Text.h"
#include "dk2_ui/Input.h"
#include "dk2_ui/Screens.h"
#include "dk2_ui/Ui.h"
#include "dk2_ui/Widgets.h"
#include "../../src/native_game/MouseGestures.h"

#include <cmath>
#include <cstdio>
#include <functional>
#include <memory>
#include <fstream>
#include <string>
#include <vector>

using namespace dk2::ui;
using T = Gesture::Type;

static int failures = 0;
#define CHECK(c) do { if (!(c)) { std::fprintf(stderr, "FAIL %s:%d %s\n", __FILE__, __LINE__, #c); ++failures; } } while (0)

static std::vector<Gesture> feed(GestureRecognizer& r, std::initializer_list<PointerEvent> events) {
    std::vector<Gesture> out;
    for (const PointerEvent& e : events) r.pointer(e, out);
    return out;
}

static std::vector<std::uint8_t> readAll(const std::string& path) {
    std::ifstream f(path, std::ios::binary);
    return std::vector<std::uint8_t>((std::istreambuf_iterator<char>(f)), {});
}

int main(int argc, char** argv) {
    const auto touch = [](std::uint32_t id, Phase ph, float x, float y, double t = 0) {
        return PointerEvent{id, PointerKind::Touch, ph, {x, y}, 0, t};
    };
    {  // a tap, a drag, a right click
        GestureRecognizer r;
        auto g = feed(r, {touch(1, Phase::Began, 10, 10), touch(1, Phase::Moved, 12, 11), touch(1, Phase::Ended, 12, 11)});
        CHECK(g.size() == 1 && g[0].type == T::Tap);
        g = feed(r, {touch(1, Phase::Began, 10, 10), touch(1, Phase::Moved, 40, 10, 0.2), touch(1, Phase::Moved, 60, 10, 0.25),
                     touch(1, Phase::Ended, 60, 10, 0.3)});
        CHECK(g.size() == 3 && g[0].type == T::DragBegan && g[1].type == T::DragMoved && g[1].delta.x == 20 && g[2].type == T::DragEnded);
        g = feed(r, {{0, PointerKind::Mouse, Phase::Began, {5, 5}, 2, 0}, {0, PointerKind::Mouse, Phase::Ended, {5, 5}, 2, 0}});
        CHECK(g.size() == 1 && g[0].type == T::SecondaryTap);
    }
    {  // two fingers: a pinch apart, then a two-finger tap
        GestureRecognizer r;
        auto g = feed(r, {touch(1, Phase::Began, 100, 100), touch(2, Phase::Began, 200, 100), touch(2, Phase::Moved, 300, 100),
                          touch(1, Phase::Ended, 100, 100), touch(2, Phase::Ended, 300, 100)});
        bool pinch = false;
        for (const Gesture& e : g) pinch |= e.type == T::Pinch && e.scale == 2.0f;
        CHECK(pinch);
        for (const Gesture& e : g) CHECK(e.type != T::Tap && e.type != T::SecondaryTap);
        g = feed(r, {touch(1, Phase::Began, 100, 100), touch(2, Phase::Began, 140, 100), touch(1, Phase::Ended, 100, 100),
                     touch(2, Phase::Ended, 140, 100)});
        CHECK(g.size() == 1 && g[0].type == T::SecondaryTap);
    }
    {  // a long press fires once with time, and is then no tap
        GestureRecognizer r;
        std::vector<Gesture> g = feed(r, {touch(1, Phase::Began, 10, 10, 1.0)});
        r.update(1.2, g);
        CHECK(g.empty());
        r.update(1.6, g);
        r.update(1.9, g);
        CHECK(g.size() == 1 && g[0].type == T::LongPress);
        g = feed(r, {touch(1, Phase::Ended, 10, 10, 2.0)});
        CHECK(g.empty());
    }
    {  // routing: a tap on a button is the interface's, one beside it the world's; a drag stays where it began
        Ui ui;
        const auto at = [](T type, float x, float y) { Gesture g; g.type = type; g.at = {x, y}; return g; };
        const std::vector<Gesture> taps{at(T::Tap, 15, 15), at(T::Tap, 200, 200), at(T::DragBegan, 15, 15),
                                        at(T::DragMoved, 300, 300), at(T::DragEnded, 300, 300)};
        ui.begin({400, 400}, 2, {}, taps);
        const Ui::Press p = ui.press({10, 10, 20, 20});
        ui.fill({10, 10, 20, 20}, rgba(255, 0, 0));
        ui.end();
        CHECK(p.tapped);
        CHECK(ui.passed().size() == 1 && ui.passed()[0].at.x == 200);
        CHECK(ui.draw().batches().size() == 1 && ui.draw().vertices()[2].x == 60);  // points to pixels
    }
    {  // the draw list batches by texture and clip
        DrawList d;
        d.quad({0, 0, 1, 1}, 0);
        d.quad({0, 0, 1, 1}, 0);
        d.quad({0, 0, 1, 1}, 0, 7);
        d.setClip({0, 0, 5, 5});
        d.quad({0, 0, 1, 1}, 0, 7);
        CHECK(d.batches().size() == 3 && d.batches()[0].indexCount == 12 && d.indices()[d.batches()[1].firstIndex] == 0);
    }
    if (argc > 1) {  // the original's text
        const std::string dir = std::string(argv[1]) + "/Data/Text/Default";
        const auto mb = readAll(dir + "/MBToUni.dat"), str = readAll(dir + "/Text.str"), bf4 = readAll(dir + "/FONT_INGAME10.bf4");
        dk2::data::StringTable text;
        CHECK(text.parse(mb.data(), mb.size(), str.data(), str.size()));
        CHECK(text.size() == 3086 && text[2438] == "Treasury" && text[2771] == "Imp" && text[1874] == "Sight of Evil");
        CHECK(text[2219].find("%18") != std::string::npos);
        dk2::data::Font font;
        CHECK(font.parse(bf4.data(), bf4.size()));
        CHECK(font.lineHeight() == 18 && font.glyphs().size() == 192);
        const dk2::data::Glyph* a = font.glyph(U'A');
        CHECK(a && a->width > 0 && a->alpha.size() == std::size_t(a->width) * a->height && a->advance > 0);
        CHECK(font.glyph(U'é') != nullptr && font.glyph(U'Ж') == nullptr);
        std::vector<std::uint8_t> bgra;
        std::uint16_t w = 0, h = 0;
        const FontFace face = FontFace::pack(font, bgra, w, h);
        CHECK(face.glyphs.size() == 192 && bgra.size() == std::size_t(w) * h * 4);
        Ui ui;
        ui.addFont(face);
        const std::vector<Gesture> none;
        ui.begin({400, 400}, 1, {}, none);
        CHECK(ui.text({0, 0}, "Treasury", 18) == ui.textWidth("Treasury", 18) && ui.textWidth("Treasury", 18) > 30);
        const std::string line = "Beware, you'd best not delve too far, before sufficient creatures rally to your cause.";
        const std::vector<std::string> lines = ui.wrap(line, 18, 150);
        std::string joined;
        for (const std::string& l : lines) { CHECK(ui.textWidth(l, 18) <= 150); joined += (joined.empty() ? "" : " ") + l; }
        CHECK(lines.size() > 2 && joined == line);
    }
    {  // a finger dragging an area, then a second: the drag is given up (cancelled), not ended - no orders from a pan
        GestureRecognizer r;
        auto g = feed(r, {touch(1, Phase::Began, 100, 100), touch(1, Phase::Moved, 140, 100, 0.2), touch(2, Phase::Began, 300, 100, 0.3),
                          touch(1, Phase::Moved, 160, 120, 0.35), touch(2, Phase::Moved, 320, 120, 0.35), touch(1, Phase::Ended, 160, 120, 0.4),
                          touch(2, Phase::Ended, 320, 120, 0.4)});
        bool began = false, cancelled = false, ended = false;
        for (const Gesture& e : g) { began |= e.type == T::DragBegan; cancelled |= e.type == T::DragCancelled; ended |= e.type == T::DragEnded; }
        CHECK(began && cancelled && !ended);
        // A second finger soon after the first (inside the drag wait): no drag was ever begun.
        g = feed(r, {touch(1, Phase::Began, 100, 100), touch(1, Phase::Moved, 140, 100, 0.05), touch(2, Phase::Began, 300, 100, 0.08),
                     touch(1, Phase::Moved, 180, 100, 0.2), touch(2, Phase::Moved, 340, 100, 0.2), touch(1, Phase::Ended, 180, 100, 0.3),
                     touch(2, Phase::Ended, 340, 100, 0.3)});
        began = false;
        for (const Gesture& e : g) began |= e.type == T::DragBegan || e.type == T::DragCancelled || e.type == T::Tap;
        CHECK(!began);
        // After a pan one finger lifts first; the other goes on moving, then lifts: no drag, no tap.
        g = feed(r, {touch(1, Phase::Began, 100, 100), touch(2, Phase::Began, 200, 100), touch(1, Phase::Moved, 130, 100, 0.1),
                     touch(2, Phase::Moved, 230, 100, 0.1), touch(2, Phase::Ended, 230, 100, 0.2), touch(1, Phase::Moved, 200, 160, 0.5),
                     touch(1, Phase::Moved, 260, 200, 0.6), touch(1, Phase::Ended, 260, 200, 0.7)});
        bool order = false;
        for (const Gesture& e : g) order |= e.type == T::DragBegan || e.type == T::Tap || e.type == T::SecondaryTap;
        CHECK(!order);
        // And the next single finger is a plain tap again.
        g = feed(r, {touch(3, Phase::Began, 50, 50, 1.0), touch(3, Phase::Ended, 50, 50, 1.05)});
        CHECK(g.size() == 1 && g[0].type == T::Tap);
    }
    {  // two fingers that wobble a little are still a right click; three moved sideways turn the view, and tap nothing
        GestureRecognizer r;
        auto g = feed(r, {touch(1, Phase::Began, 100, 100), touch(2, Phase::Began, 200, 100), touch(1, Phase::Moved, 103, 101),
                          touch(2, Phase::Moved, 198, 102), touch(1, Phase::Ended, 103, 101), touch(2, Phase::Ended, 198, 102)});
        CHECK(g.size() == 1 && g[0].type == T::SecondaryTap);
        std::vector<Gesture> more;
        for (const PointerEvent& e : {touch(1, Phase::Began, 100, 150), touch(2, Phase::Began, 200, 150), touch(3, Phase::Began, 300, 150)})
            r.pointer(e, more);
        for (int k = 1; k <= 30; ++k)  // all three 300 points right, 10 a step
            for (std::uint32_t f = 1; f <= 3; ++f) r.pointer(touch(f, Phase::Moved, 100.0f * float(f) + 10.0f * float(k), 150), more);
        for (std::uint32_t f = 1; f <= 3; ++f) r.pointer(touch(f, Phase::Ended, 100.0f * float(f) + 300, 150), more);
        float turned = 0;
        bool other = false;
        for (const Gesture& e : more) { if (e.type == T::Rotate) turned += e.delta.x; else other = true; }
        CHECK(std::abs(turned - 3.14159265f / 2) < 0.05f && !other);
    }
    {  // widgets (Widgets.h) driven by gestures, frame by frame, no window
        Ui ui;
        const Theme theme;
        const auto run = [&](const std::vector<Gesture>& g, const std::function<void()>& draw) {
            ui.begin({400, 300}, 1, {}, g);
            draw();
            ui.end();
        };
        const auto gesture = [](T type, float x, float y, float dx = 0, float dy = 0) {
            Gesture g;
            g.type = type;
            g.at = {x, y};
            g.delta = {dx, dy};
            return g;
        };
        const auto tap = [&](float x, float y) { return std::vector<Gesture>{gesture(T::Tap, x, y)}; };
        const Rect r{20, 20, 300, 26};
        bool tapped = false, on = false;
        run(tap(30, 30), [&] { tapped = button(ui, theme, r, "Resume"); });
        CHECK(tapped && ui.passed().empty());  // the button took it, not the world
        run(tap(30, 80), [&] { tapped = button(ui, theme, r, "Resume"); });
        CHECK(!tapped && ui.passed().size() == 1);  // off it: the world's
        run(tap(30, 30), [&] { toggle(ui, theme, r, "Bloom", on); });
        CHECK(on);
        // A slider: its control is the right 55% (two gaps from the name), the bar that less the knob's
        // half at each end; a drag from the bar's start to 3/4 of it.
        float volume = 0;
        const float control = (r.w - theme.gap * 2) * 0.55f, bx = r.x + r.w - control + 8, bw = control - 16;
        run({gesture(T::DragBegan, bx + 1, 33, 0, 0)}, [&] { slider(ui, theme, r, "Music", volume, 0, 1, 0.05f); });
        run({gesture(T::DragMoved, bx + bw * 0.75f, 33, bw * 0.75f, 0)}, [&] { slider(ui, theme, r, "Music", volume, 0, 1, 0.05f); });
        CHECK(std::abs(volume - 0.75f) < 0.001f);
        // The finger held still: frames with no gesture at all. The drag is still the slider's and it is
        // where it was left (it went to the minimum: a drag with no event said it was at 0, 0).
        bool changed = false;
        for (int frame = 0; frame < 3; ++frame)
            run({}, [&] { changed |= slider(ui, theme, r, "Music", volume, 0, 1, 0.05f); });
        CHECK(!changed && std::abs(volume - 0.75f) < 0.001f);
        run({gesture(T::DragMoved, bx + bw * 2, 90, bw, 57)}, [&] { slider(ui, theme, r, "Music", volume, 0, 1, 0.05f); });
        CHECK(volume == 1.0f);  // past its end, off it: still the slider's drag, clamped
        run({gesture(T::DragEnded, bx + bw * 2, 90, 0, 0)}, [&] { slider(ui, theme, r, "Music", volume, 0, 1, 0.05f); });
        // A choice stepped with its right arrow (a square at the row's end), then tabs.
        int index = 0, tab = 0;
        const std::vector<std::string> options = {"Off", "Low", "High"};
        run(tap(r.x + r.w - 5, 30), [&] { choice(ui, theme, r, "Shadows", index, options); });
        CHECK(index == 1);
        run(tap(r.x + r.w * 0.75f, 30), [&] { tabs(ui, theme, r, tab, {"Graphics", "Audio"}); });
        CHECK(tab == 1);
        // A scroll view: the wheel moves it, clamped to its content.
        float offset = 0;
        const Rect view{20, 60, 300, 100};
        const auto list = [&] {
            ScrollView sv(ui, view, Ui::id("saves"));
            Column col(sv.content(), 4);
            for (int i = 0; i < 20; ++i) col.next(20);
            sv.end(col.used());
            offset = ui.state(Ui::id("saves"));
        };
        run({gesture(T::Scroll, 50, 100, 0, 60)}, list);
        run({}, list);
        CHECK(offset == 60);
        run({gesture(T::Scroll, 50, 100, 0, 5000)}, list);
        run({}, list);
        CHECK(offset == 20 * 24 - 100);
        // A screen stack: a menu pushes options, back pops, close empties.
        struct Options : Screen {
            Result frame(Ui&, const Theme&, bool back) override { return back ? Result::back() : Result::stay(); }
        };
        struct Pause : Screen {
            Result frame(Ui&, const Theme&, bool back) override {
                return back ? Result::close() : Result::push(std::make_unique<Options>());
            }
        };
        ScreenStack stack;
        stack.push(std::make_unique<Pause>());
        run({}, [&] { stack.frame(ui, theme, false); });  // Pause opens Options
        bool open = true;
        run({}, [&] { open = stack.frame(ui, theme, true); });  // back: Options goes
        CHECK(open);
        run({}, [&] { open = stack.frame(ui, theme, true); });  // back on Pause: closed
        CHECK(!open && !stack.open());
    }
    {  // the keyboard in a menu (Ui::focus): arrows, Tab, Enter, Left and Right on a value, Q and E on tabs
        Ui ui;
        const Theme theme;
        const auto key = [](NavKey k) {
            Gesture g;
            g.type = T::Key;
            g.key = k;
            return std::vector<Gesture>{g};
        };
        int pressed = -1, tab = 0, index = 0;
        float volume = 0.5f;
        bool hot[3] = {};
        const std::vector<std::string> options = {"Off", "Low", "High"};
        const auto screen = [&] {
            pressed = -1;
            tabs(ui, theme, {20, 10, 300, 26}, tab, {"Graphics", "Sound"});
            const char* const names[] = {"Resume", "Save", "Quit"};
            for (int i = 0; i < 3; ++i) {
                const Rect r{20, 50 + 30.0f * float(i), 300, 26};
                if (button(ui, theme, r, names[i])) pressed = i;
                hot[i] = ui.press(r).hovered;
            }
            slider(ui, theme, {20, 140, 300, 26}, "Music", volume, 0, 1, 0.05f);
            choice(ui, theme, {20, 170, 300, 26}, "Shadows", index, options);
        };
        const auto run = [&](const std::vector<Gesture>& g) {
            ui.begin({400, 300}, 1, {}, g);
            screen();
            ui.end();
        };
        run({});
        CHECK(!ui.keyboard() && !hot[0]);
        run(key(NavKey::Down));  // the first key only shows where the focus is: the screen's first control
        run({});
        CHECK(ui.keyboard() && tab == 0 && pressed < 0 && !hot[0]);
        run(key(NavKey::Down));  // from the tabs down: the button under them
        run({});
        CHECK(hot[0] && !hot[1]);  // the focused one is the one "under the pointer", and only it
        run(key(NavKey::Down));
        run(key(NavKey::Activate));  // Enter: a tap on it, and never the world's
        CHECK(pressed == 1 && ui.passed().empty());
        run(key(NavKey::Up));
        run(key(NavKey::Activate));
        CHECK(pressed == 0);
        run(key(NavKey::Next));  // Tab: the next in the order drawn; Shift+Tab back
        run(key(NavKey::Next));
        run(key(NavKey::Prev));
        run(key(NavKey::Activate));
        CHECK(pressed == 1);
        run(key(NavKey::Down));
        run(key(NavKey::Down));  // the slider: Right a step up, Left a step down, Enter nothing
        run(key(NavKey::Right));
        run(key(NavKey::Right));
        CHECK(std::abs(volume - 0.6f) < 0.001f);
        run(key(NavKey::Left));
        run(key(NavKey::Activate));
        CHECK(std::abs(volume - 0.55f) < 0.001f && pressed < 0);
        run(key(NavKey::Down));  // the choice: Left and Right step it, round its ends
        run(key(NavKey::Right));
        CHECK(index == 1);
        run(key(NavKey::Left));
        run(key(NavKey::Left));
        CHECK(index == 2);
        run(key(NavKey::TabRight));  // E and Q turn the tabs from anywhere
        CHECK(tab == 1);
        run(key(NavKey::TabLeft));
        CHECK(tab == 0);
        // The pointer moves: it leads again - nothing is lit that it is not over - and a tap is a tap.
        Gesture hover;
        hover.type = T::Hover;
        hover.at = {30, 60};
        run({hover});
        CHECK(!ui.keyboard() && hot[0] && !hot[2]);
        Gesture tap;
        tap.at = {30, 120};
        run({tap});
        CHECK(pressed == 2);
        run(key(NavKey::Up));  // the keys start from what the pointer pressed
        run(key(NavKey::Activate));
        CHECK(pressed == 1);
        // A list longer than its view: the focus walked down it brings each row into view, to its end.
        int row = -1;
        float offset = 0;
        const auto list = [&](const std::vector<Gesture>& g) {
            ui.begin({400, 300}, 1, {}, g);
            row = -1;
            const Rect view{20, 20, 300, 100};
            ScrollView sv(ui, view, Ui::id("rows"));
            Column col(sv.content(), 4);
            for (int i = 0; i < 20; ++i) {
                const Rect r = col.next(20);
                if (!sv.visible(r)) continue;  // as the screens do: rows out of sight are not drawn
                if (button(ui, theme, r, "Row " + std::to_string(i))) row = i;
            }
            sv.end(col.used());
            offset = ui.state(Ui::id("rows"));
            ui.end();
        };
        list({});
        for (int i = 0; i < 12; ++i) { list(key(NavKey::Down)); list({}); }
        list(key(NavKey::Activate));
        CHECK(row == 11 && offset > 100);  // (the first Down was the one that showed the focus, on row 0)
        for (int i = 0; i < 30; ++i) { list(key(NavKey::Down)); list({}); }
        list(key(NavKey::Activate));
        CHECK(row == 19 && offset == 20 * 24 - 100);
        for (int i = 0; i < 30; ++i) { list(key(NavKey::Up)); list({}); }
        list(key(NavKey::Activate));
        CHECK(row == 0 && offset == 0);
    }
    {  // the host's wheel, touchpad and keys as the interface gets them (MouseGestures.h)
        native_game::MouseGestures mouse;
        DK2MInputState input{};
        input.flags = DK2M_INPUT_ACTIVE | DK2M_INPUT_CURSOR_VALID;
        input.cursor_x = input.cursor_y = 0.5f;
        std::vector<Gesture> g;
        const auto scrolled = [&] {
            Vec2 by;
            for (const Gesture& e : g) if (e.type == T::Scroll) by = by + e.delta;
            return by;
        };
        mouse.feed(input, 800, 600, 2, 0, g);
        // A host that sends no scroll events: a notch of its wheel (120) is a row and a bit - it was 4800 points.
        input.wheel_y += 120;
        mouse.feed(input, 800, 600, 2, 0.1, g);
        CHECK(scrolled().y == -native_game::MouseGestures::kNotch && scrolled().x == 0);
        // A touchpad's distance moves the list that far on the screen (20 view points at 2 a canvas point:
        // 10), down and along; a wheel's notch is a notch, and the camera's counter is no longer read.
        const auto send = [&](std::uint16_t code, float amount) {
            input.events[input.event_write++ % DK2M_INPUT_EVENT_CAPACITY] = {DK2M_INPUT_EVENT_SCROLL, code, std::int32_t(std::lround(amount * 64))};
        };
        send(DK2M_SCROLL_POINTS_Y, 20);
        send(DK2M_SCROLL_POINTS_X, -6);
        input.wheel_y += 200;
        mouse.feed(input, 800, 600, 2, 0.2, g);
        CHECK(scrolled().y == 10 && scrolled().x == -3);
        send(DK2M_SCROLL_NOTCHES_Y, 1);
        mouse.feed(input, 800, 600, 2, 0.3, g);
        CHECK(scrolled().y == native_game::MouseGestures::kNotch);
        // Keys: none unless a menu is up; then one as it goes down, and a held arrow again after a wait.
        const auto keys = [&] {
            int n = 0;
            for (const Gesture& e : g) n += e.type == T::Key && e.key == NavKey::Down;
            return n;
        };
        input.keys[0xD0 >> 3] |= std::uint8_t(1u << (0xD0 & 7));
        mouse.feed(input, 800, 600, 2, 1.0, g);
        CHECK(keys() == 0);
        input.keys[0xD0 >> 3] = 0;
        mouse.feed(input, 800, 600, 2, 1.1, g);
        mouse.keys = true;
        input.keys[0xD0 >> 3] |= std::uint8_t(1u << (0xD0 & 7));
        mouse.feed(input, 800, 600, 2, 2.0, g);
        CHECK(keys() == 1);
        mouse.feed(input, 800, 600, 2, 2.2, g);
        CHECK(keys() == 0);
        mouse.feed(input, 800, 600, 2, 2.0 + native_game::MouseGestures::kRepeatAfter + 0.01, g);
        CHECK(keys() == 1);
        // A key down and up again within a frame (the host's event; its state never showed it): pressed all the same.
        input.keys[0xD0 >> 3] = 0;
        mouse.feed(input, 800, 600, 2, 2.6, g);
        input.events[input.event_write++ % DK2M_INPUT_EVENT_CAPACITY] = {DK2M_INPUT_EVENT_KEY, 0xD0, 1};
        input.events[input.event_write++ % DK2M_INPUT_EVENT_CAPACITY] = {DK2M_INPUT_EVENT_KEY, 0xD0, 0};
        mouse.feed(input, 800, 600, 2, 2.7, g);
        CHECK(keys() == 1);
        mouse.feed(input, 800, 600, 2, 2.8, g);
        CHECK(keys() == 0);
        input.keys[0x0F >> 3] |= std::uint8_t(1u << (0x0F & 7));  // Shift+Tab: the control before
        input.keys[0x2A >> 3] |= std::uint8_t(1u << (0x2A & 7));
        mouse.feed(input, 800, 600, 2, 3.0, g);
        bool prev = false;
        for (const Gesture& e : g) prev |= e.type == T::Key && e.key == NavKey::Prev;
        CHECK(prev);
    }
    std::printf(failures ? "UI_CHECK FAILED %d\n" : "UI_CHECK OK\n", failures);
    return failures ? 1 : 0;
}
