#include "dk2_ui/Widgets.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace dk2::ui {

namespace {
using palette::alpha;
// Text centred vertically in `r` from its left (plus `inset`).
void textIn(Ui& ui, const Theme& t, Rect r, const std::string& s, std::uint32_t color, float inset = 0) {
    ui.text({r.x + inset, r.y + (r.h - t.text) / 2}, s, t.text, color);
}
// A raised lip round the inside of `r`, lit from the upper right as the game's metal is.
void lip(Ui& ui, Rect r, float width, const palette::Lip& l, std::uint8_t a = 255) {
    ui.bevel(r, 0, width, {alpha(l.litOut, a), alpha(l.litIn, a)}, {alpha(l.darkOut, a), alpha(l.darkIn, a)}, {1, -1});
}
// Let into the panel: a dark field, its lip turned in (shaded above, lit below).
void wellIn(Ui& ui, const Theme& t, Rect r) {
    ui.fill(r, t.well);
    const palette::Lip& l = palette::steelLip;
    ui.bevel(r, 0, 1.5f, {l.darkOut, l.darkIn}, {l.litIn, l.darkIn}, {1, -1});
}
// The shared slate over `r`, cut from one slab that lies over the whole screen (kStoneTile points a
// tile, from the canvas's corner): two plates side by side never show the same patch. False with
// nothing drawn where there is no slate yet.
constexpr float kStoneTile = 128;
bool stoneFill(Ui& ui, const Theme& t, Rect r, std::uint32_t tint) {
    const std::uint32_t stone = t.panelTexture ? t.panelTexture : Theme::stone();
    if (stone == 0 || r.w <= 0 || r.h <= 0) return false;
    for (float ty = std::floor(r.y / kStoneTile) * kStoneTile; ty < r.y + r.h; ty += kStoneTile)
        for (float tx = std::floor(r.x / kStoneTile) * kStoneTile; tx < r.x + r.w; tx += kStoneTile) {
            const float x0 = std::max(tx, r.x), y0 = std::max(ty, r.y), x1 = std::min(tx + kStoneTile, r.x + r.w), y1 = std::min(ty + kStoneTile, r.y + r.h);
            if (x1 <= x0 || y1 <= y0) continue;
            ui.image({x0, y0, x1 - x0, y1 - y0}, stone, {(x0 - tx) / kStoneTile, (y0 - ty) / kStoneTile, (x1 - x0) / kStoneTile, (y1 - y0) / kStoneTile}, tint);
        }
    return true;
}
// A light inside `r` from all its edges in, the same on every side, gone `depth` points in.
void innerGlow(Ui& ui, Rect r, std::uint32_t colour, std::uint8_t strength, float depth) {
    const std::vector<std::uint32_t> in = {alpha(colour, strength), alpha(colour, std::uint8_t(strength * 2 / 5)), alpha(colour, std::uint8_t(strength / 8)), alpha(colour, 0)};
    ui.bevel(r, 0, std::min(depth, std::min(r.w, r.h) / 2), in, in, {1, -1});
}
// A control's body in each of its states - the whole plate changes, never one edge of it:
// - Normal: a steel plate, the slate's grain in it, shaded from its top, a raised steel lip all round;
// - Hot (under the pointer): its face lightens, a warm light lies in from every edge, its rim brightens;
// - Pressed: pushed in - shaded from its foot, its lip turned over, darker;
// - Chosen (the open tab): its face the fire's, an ember rim all round, lit within;
// - Off: flat and dim.
// `primary`: the one thing a screen is for - the plate itself ember in every state but Off.
// `focused`: the keyboard is on it - the plate as under the pointer, and more: a brighter light within,
// a bright rim two points wide and a glow about it, the same on every side.
enum class Plate : std::uint8_t { Normal, Hot, Pressed, Chosen, Off };
void box(Ui& ui, const Theme& t, Rect r, Plate state, bool primary = false, bool focused = false) {
    using namespace palette;
    if (focused && state == Plate::Normal) state = Plate::Hot;
    if (focused && !t.buttonTexture)  // the glow about it, under the plate
        for (int i = 3; i >= 1; --i)
            ui.frame({r.x - float(i), r.y - float(i), r.w + 2 * float(i), r.h + 2 * float(i)}, alpha(emberLit, std::uint8_t(150 - i * 40)), 1);
    if (t.buttonTexture) {
        ui.image(r, t.buttonTexture, {0, 0, 1, 1}, state == Plate::Hot ? rgba(255, 235, 200) : state == Plate::Off ? rgba(120, 116, 112) : rgba(210, 200, 190));
        return;
    }
    const bool fire = primary || state == Plate::Chosen;
    if (state == Plate::Off) {
        ui.fill(r, plateOff);
        stoneFill(ui, t, r, rgba(255, 255, 255, 70));
        lip(ui, r, 1.5f, steelLip, 110);
        return;
    }
    // The face: its colour, then the slate's grain over it, then the round of the plate.
    if (fire) ui.gradient(r, state == Plate::Hot ? ember : state == Plate::Pressed ? oxblood : emberDeep, state == Plate::Hot ? emberDeep : state == Plate::Pressed ? emberDeep : oxblood);
    else ui.gradient(r, state == Plate::Hot ? plateHotTop : state == Plate::Pressed ? palette::plate : plateTop, state == Plate::Hot ? plateHot : state == Plate::Pressed ? plateTop : palette::plate);
    stoneFill(ui, t, r, rgba(255, 255, 255, fire ? 60 : 110));
    if (state == Plate::Pressed) ui.gradient(r, rgba(0, 0, 0, 110), rgba(0, 0, 0, 30));
    else ui.gradient({r.x, r.y, r.w, r.h * 0.5f}, rgba(255, 255, 255, state == Plate::Hot ? 34 : 16), rgba(255, 255, 255, 0));
    if (state == Plate::Hot) innerGlow(ui, r, fire ? rgba(255, 220, 150) : emberLit, fire ? 110 : 70, r.h * 0.6f);
    else if (state == Plate::Chosen) innerGlow(ui, r, emberLit, 90, r.h * 0.6f);
    // The rim, the same all round.
    if (state == Plate::Pressed) {
        const Lip& l = fire ? emberLip : steelLip;
        ui.bevel(r, 0, 1.5f, {l.darkOut, l.darkIn}, {l.litIn, l.darkIn}, {1, -1});  // turned over: pushed in
    } else {
        lip(ui, r, 1.5f, fire ? emberLip : state == Plate::Hot ? steelLipHot : steelLip);
        if (state == Plate::Hot || state == Plate::Chosen) ui.frame(r, alpha(fire ? rgba(255, 214, 150) : emberLit, state == Plate::Hot ? 220 : 170), 1);
    }
    if (focused) {
        innerGlow(ui, r, fire ? rgba(255, 220, 150) : emberLit, 90, r.h * 0.6f);
        ui.frame(r, fire ? rgba(255, 226, 170) : emberLit, 2);
    }
}
// The same for a control that is a row with no plate of its own (a toggle, a slider, a choice): the
// whole row lit from side to side.
void focusRow(Ui& ui, const Theme& t, Rect r, bool on) {
    if (on) rowGlow(ui, t, r, true);
}
// A pressed control stays pushed in for a few frames after the tap (the Ui tells a tap when the pointer
// comes up, not while it is down): true while it should be drawn so. `id`: the control's.
bool pushed(Ui& ui, std::uint64_t id, bool tapped) {
    float& frames = ui.state(id);
    if (tapped) frames = 8;
    if (frames <= 0) return false;
    frames -= 1;
    return true;
}
std::uint64_t idAt(const std::string& name, Rect r) { return Ui::id(name, std::uint64_t(std::lround(r.x * 4)) * 73856093ull ^ std::uint64_t(std::lround(r.y * 4)) * 19349663ull ^ 0xB0); }
// A tick in the square `r`: one shape, its two legs meeting in a mitred corner, its edge a pixel soft.
// (It was two square-ended strokes laid over each other with nothing at the corner, each as wide as
// half the short one's length: two small rectangles.)
void tick(Ui& ui, Rect r, std::uint32_t color) {
    const float k = std::min(r.w, r.h), px = 1 / std::max(ui.scale(), 0.01f);
    const Vec2 a{r.x + k * 0.20f, r.y + k * 0.52f}, b{r.x + k * 0.40f, r.y + k * 0.72f}, c{r.x + k * 0.80f, r.y + k * 0.28f};
    const float half = std::max(k * 0.065f, px);  // never thinner than two pixels
    const auto unit = [](Vec2 v) { return v * (1 / std::max(v.length(), 0.001f)); };
    const Vec2 d1 = unit(b - a), d2 = unit(c - b), n1{-d1.y, d1.x}, n2{-d2.y, d2.x};  // the normals: the side under the tick
    const Vec2 m = unit(n1 + n2);
    const float mitre = 1 / std::max(m.x * n1.x + m.y * n1.y, 0.3f);
    // Its outline `h` from the middle line (and that much past its ends): under a, b, c, then over c, b, a.
    const auto outline = [&](float h, float past) {
        const Vec2 a0 = a - d1 * past, c0 = c + d2 * past;
        return std::array<Vec2, 6>{a0 + n1 * h, b + m * (h * mitre), c0 + n2 * h, c0 - n2 * h, b - m * (h * mitre), a0 - n1 * h};
    };
    const std::array<Vec2, 6> in = outline(half - px / 2, -px / 2), out = outline(half + px / 2, px / 2);
    const std::uint32_t clear = alpha(color, 0);
    const auto v = [](Vec2 p, std::uint32_t ink) { return Vertex{p.x, p.y, 0, 0, ink}; };
    const auto quad = [&](Vec2 p, std::uint32_t pi, Vec2 q, std::uint32_t qi, Vec2 s, std::uint32_t si, Vec2 w, std::uint32_t wi) {
        ui.triangle({{v(p, pi), v(q, qi), v(s, si)}}, 0);
        ui.triangle({{v(p, pi), v(s, si), v(w, wi)}}, 0);
    };
    quad(in[0], color, in[1], color, in[4], color, in[5], color);
    quad(in[1], color, in[2], color, in[3], color, in[4], color);
    for (int i = 0; i < 6; ++i) {  // the soft edge all round
        const int j = (i + 1) % 6;
        quad(in[i], color, in[j], color, out[j], clear, out[i], clear);
    }
}
// An arrowhead pointing left or right, in the middle of `r`.
void arrow(Ui& ui, Rect r, bool right, std::uint32_t color) {
    const Vec2 c = r.centre();
    const float k = std::min(r.w, r.h) * 0.22f, d = right ? k : -k;
    ui.triangle({{{c.x - d * 0.7f, c.y - k, 0, 0, color}, {c.x + d * 0.9f, c.y, 0, 0, color}, {c.x - d * 0.7f, c.y + k, 0, 0, color}}}, 0);
}
// The slate under a panel, lighter at its top as the control panel's plates; plain where there is none.
void ground(Ui& ui, const Theme& t, Rect r) {
    if (!stoneFill(ui, t, r, palette::stone)) { ui.gradient(r, t.panelTop, t.panel); return; }
    ui.gradient(r, rgba(255, 255, 255, 14), rgba(0, 0, 0, 40));
}
// A band across `r` with soft ends: `colour` over its middle, dying out over a fifth at each end.
void band(Ui& ui, Rect r, std::uint32_t colour) {
    const float end = std::min(r.w * 0.22f, 90.0f);
    ui.gradientAcross({r.x, r.y, end, r.h}, alpha(colour, 0), colour);
    ui.fill({r.x + end, r.y, r.w - 2 * end, r.h}, colour);
    ui.gradientAcross({r.x + r.w - end, r.y, end, r.h}, colour, alpha(colour, 0));
}
}  // namespace

std::vector<Rect> row(Rect r, const std::vector<float>& parts, float gap) {
    std::vector<Rect> out;
    float total = 0;
    for (const float p : parts) total += p;
    const float free = r.w - gap * float(std::max<std::size_t>(parts.size(), 1) - 1);
    float x = r.x;
    for (const float p : parts) {
        const float w = total > 0 ? free * p / total : 0;
        out.push_back({x, r.y, w, r.h});
        x += w + gap;
    }
    return out;
}

Rect panel(Ui& ui, const Theme& t, Rect r, const std::string& title) {
    ui.press(r);  // the panel takes the pointer: nothing behind it is hit
    for (int i = 4; i >= 1; --i)  // a soft shadow about it
        ui.frame({r.x - float(i), r.y - float(i), r.w + 2 * float(i), r.h + 2 * float(i)}, rgba(0, 0, 0, std::uint8_t(96 - i * 20)), 1);
    ground(ui, t, r);
    const float rail = 5;
    float top = r.y + t.pad;
    if (!title.empty()) {
        // Its heading on a plate of the fire, as the front end's own windows head theirs (BG_Tiles: a
        // strip of 255,96,0): the same from side to side, lit from its top, a bright line above and below.
        const Rect band{r.x + rail, r.y + rail, r.w - 2 * rail, t.pad - rail + t.title + t.gap};
        ui.gradient(band, palette::emberDeep, palette::oxblood);
        stoneFill(ui, t, band, rgba(255, 255, 255, 60));
        ui.gradient({band.x, band.y, band.w, band.h * 0.5f}, rgba(255, 255, 255, 22), rgba(255, 255, 255, 0));
        innerGlow(ui, band, t.accent, 70, band.h * 0.6f);
        ui.frame(band, alpha(t.accent, 200), 1);
        ui.fill({band.x, band.y + band.h, band.w, 1}, rgba(0, 0, 0, 200));
        ui.gradient({band.x, band.y + band.h + 1, band.w, 6}, rgba(0, 0, 0, 90), rgba(0, 0, 0, 0));
        ui.text({r.x + t.pad + 1, top + 1}, title, t.title, rgba(0, 0, 0, 200));
        ui.text({r.x + t.pad, top}, title, t.title, t.inkHot);
        top += t.title + t.gap * 2 + 2;
    }
    // A steel rail round it, a rivet a corner.
    const palette::Metal& m = palette::steel;
    const auto c3 = [](const std::array<std::uint8_t, 3>& c) { return rgba(c[0], c[1], c[2]); };
    ui.bevel(r, 0, rail, {c3(m.lit[0]), c3(m.lit[1]), c3(m.lit[2]), c3(m.lit[3])}, {c3(m.dark[0]), c3(m.dark[1]), c3(m.dark[2]), c3(m.dark[3])},
             {1, -1}, 0.25f, 180);
    ui.frame({r.x + rail, r.y + rail, r.w - 2 * rail, r.h - 2 * rail}, rgba(0, 0, 0), 1);
    for (const Vec2 c : {Vec2{r.x + rail / 2, r.y + rail / 2}, Vec2{r.x + r.w - rail / 2, r.y + rail / 2}, Vec2{r.x + r.w - rail / 2, r.y + r.h - rail / 2},
                         Vec2{r.x + rail / 2, r.y + r.h - rail / 2}}) {
        ui.disc({c.x - 0.4f, c.y + 0.4f}, 1.5f, rgba(6, 5, 6, 190));
        ui.disc(c, 1.2f, c3(m.rivet));
    }
    return {r.x + t.pad, top, r.w - 2 * t.pad, r.y + r.h - t.pad - top};
}

void plate(Ui& ui, const Theme& t, Rect r) {
    ui.press(r);
    ui.frame({r.x - 1, r.y - 1, r.w + 2, r.h + 2}, palette::outline);
    ground(ui, t, r);
    lip(ui, r, 2, palette::steelLip);
}

void rule(Ui& ui, const Theme& t, Rect r) {  // from its middle out to both ends
    ui.gradientAcross({r.x, r.y, r.w / 2, 1}, alpha(t.edge, 0), alpha(t.edge, 200));
    ui.gradientAcross({r.x + r.w / 2, r.y, r.w / 2, 1}, alpha(t.edge, 200), alpha(t.edge, 0));
}

void shade(Ui& ui, const Theme& t) {
    const Vec2 c = ui.canvas();
    ui.press({0, 0, c.x, c.y});  // modal: the world behind takes nothing
    if (!backdrop(ui)) ui.fill({0, 0, c.x, c.y}, t.shade);
}

bool backdrop(Ui& ui) {
    const Ui::Picture p = ui.backdrop();
    if (p.texture == 0 || p.w <= 0 || p.h <= 0) return false;
    const Vec2 c = ui.canvas();
    const float canvas = c.x / std::max(c.y, 1.0f), picture = p.w / p.h;
    Rect uv{0, 0, 1, 1};
    if (canvas > picture) { uv.h = picture / canvas; uv.y = (1 - uv.h) * 0.4f; }
    else { uv.w = canvas / picture; uv.x = (1 - uv.w) / 2; }
    ui.fill({0, 0, c.x, c.y}, palette::black);
    ui.image({0, 0, c.x, c.y}, p.texture, uv, rgba(200, 190, 180));
    ui.gradient({0, 0, c.x, c.y}, alpha(palette::black, 90), alpha(palette::black, 190));
    return true;
}

std::string elide(const Ui& ui, const std::string& s, float height, float width) {
    if (ui.textWidth(s, height) <= width) return s;
    std::string cut = s;
    while (!cut.empty() && ui.textWidth(cut + "...", height) > width) {
        cut.pop_back();
        while (!cut.empty() && (static_cast<unsigned char>(cut.back()) & 0xC0) == 0x80) cut.pop_back();  // (never half a UTF-8 letter)
    }
    return cut + "...";
}

void label(Ui& ui, const Theme& t, Rect r, const std::string& s, std::uint32_t color) { textIn(ui, t, r, s, color ? color : t.ink); }

namespace {
bool plateButton(Ui& ui, const Theme& t, Rect r, const std::string& s, bool enabled, bool primary) {
    const Ui::Focus f = enabled ? ui.focus(r, Ui::id(s)) : Ui::Focus{};
    const Ui::Press p = ui.press(r);
    const bool down = pushed(ui, idAt(s, r), enabled && p.tapped), hot = enabled && p.hovered;
    box(ui, t, r, !enabled ? Plate::Off : down ? Plate::Pressed : hot ? Plate::Hot : Plate::Normal, primary, f.on);
    // Words too long for it are set smaller, down to three quarters, never cut by its edge.
    Theme fit = t;
    const float room = r.w - 12, w = ui.textWidth(s, t.text);
    if (w > room && room > 0) fit.text = std::max(t.text * 0.75f, t.text * room / w);
    const float inset = std::max(6.0f, (r.w - ui.textWidth(s, fit.text)) / 2);
    const Rect at{r.x, r.y + (down ? 1.0f : 0.0f), r.w, r.h};  // pushed in, its words go with it
    if (enabled) textIn(ui, fit, {at.x + 1, at.y + 1, at.w, at.h}, s, rgba(0, 0, 0, 170), inset);
    textIn(ui, fit, at, s, !enabled ? t.dim : hot || primary ? t.inkHot : t.ink, inset);
    return enabled && p.tapped;
}
}  // namespace

bool button(Ui& ui, const Theme& t, Rect r, const std::string& s, bool enabled) { return plateButton(ui, t, r, s, enabled, false); }
bool primaryButton(Ui& ui, const Theme& t, Rect r, const std::string& s, bool enabled) { return plateButton(ui, t, r, s, enabled, true); }

void field(Ui& ui, const Theme& t, Rect r, const std::string& value, const std::string& hint) {
    wellIn(ui, t, r);
    textIn(ui, t, r, value.empty() ? hint : value, value.empty() ? t.dim : t.inkHot, 10);
    if (!value.empty()) ui.fill({r.x + 12 + ui.textWidth(value, t.text), r.y + r.h * 0.25f, 2, r.h * 0.5f}, t.accent);  // where the next goes
}

void rowGlow(Ui& ui, const Theme& t, Rect r, bool chosen) {
    // The whole row lit: a band from side to side with soft ends, a bright line along its top and its
    // foot alike. No bar at one side.
    band(ui, r, alpha(t.chosenLit, chosen ? 230 : 120));
    band(ui, {r.x, r.y + 1, r.w, r.h * 0.45f}, alpha(t.accentLit, chosen ? 34 : 18));
    for (const float y : {r.y, r.y + r.h - 1}) band(ui, {r.x, y, r.w, 1}, alpha(t.accentLit, chosen ? 210 : 110));
}

bool option(Ui& ui, const Theme& t, Rect r, const std::string& s, bool on) {
    const Ui::Focus f = ui.focus(r, Ui::id(s, 0x09));
    const Ui::Press p = ui.press(r);
    box(ui, t, r, on ? Plate::Chosen : p.hovered ? Plate::Hot : Plate::Normal, false, f.on);
    const float inset = std::max(6.0f, (r.w - ui.textWidth(s, t.text)) / 2);
    textIn(ui, t, {r.x + 1, r.y + 1, r.w, r.h}, s, rgba(0, 0, 0, 170), inset);
    textIn(ui, t, r, s, on || p.hovered ? t.inkHot : t.ink, inset);
    return p.tapped;
}

bool toggle(Ui& ui, const Theme& t, Rect r, const std::string& s, bool& value) {
    const Ui::Focus f = ui.focus(r, Ui::id(s, 0x70));
    const Ui::Press p = ui.press(r);
    if (f.on) focusRow(ui, t, r, true);
    else if (p.hovered) ui.fill(r, rgba(255, 255, 255, 10));
    const float k = std::min(r.h - 8, 20.0f + (t.row - 32) * 0.5f);
    const Rect mark{r.x + r.w - k - 4, r.y + (r.h - k) / 2, k, k};
    if (value) {  // on: the box is lit with the fire, a tick in it
        ui.gradient(mark, t.accent, palette::emberDeep);
        lip(ui, mark, 1.5f, palette::emberLip);
        tick(ui, {mark.x, mark.y + std::max(1.0f, k * 0.05f), k, k}, rgba(0, 0, 0, 130));  // its shade, straight under it
        tick(ui, mark, t.inkHot);
    } else {
        wellIn(ui, t, mark);
        if (p.hovered) ui.frame(mark, alpha(t.accent, 200), 1);
    }
    textIn(ui, t, r, s, p.hovered ? t.inkHot : t.ink, 6);
    if (!p.tapped) return false;
    value = !value;
    return true;
}

bool slider(Ui& ui, const Theme& t, Rect r, const std::string& s, float& value, float min, float max, float step,
            const std::string& shown) {
    const std::vector<Rect> parts = row(r, {0.45f, 0.55f}, t.gap * 2);
    char text[32];
    if (shown.empty()) std::snprintf(text, sizeof text, step >= 1 ? "%.0f" : "%.2f", double(value));
    const float knobW = std::max(10.0f, t.row * 0.34f), knobH = std::min(r.h - 6, t.row * 0.62f);
    const Rect track{parts[1].x + knobW / 2, parts[1].y, parts[1].w - knobW, parts[1].h};  // the knob's half clear of both ends
    const Ui::Focus f = ui.focus(r, Ui::id(s, 0x51), true);
    const Ui::Drag d = ui.drag(parts[1], Ui::id(s, 0x51));  // a slider by its name (unique on a screen)
    const Ui::Press p = ui.press(parts[1]);
    const bool over = ui.press(r).hovered;
    if (f.on) focusRow(ui, t, r, true);
    else if (over) ui.fill(r, rgba(255, 255, 255, 10));
    textIn(ui, t, parts[0], s, over ? t.inkHot : t.ink, 6);
    const std::string number = shown.empty() ? text : shown;
    ui.text({parts[0].x + parts[0].w - ui.textWidth(number, t.text), parts[0].y + (parts[0].h - t.text) / 2}, number, t.text, t.accentLit);
    float next = value;
    const auto at = [&](float x) { return min + std::clamp((x - track.x) / std::max(track.w, 1.0f), 0.0f, 1.0f) * (max - min); };
    if (d.active) next = at(d.at.x);
    else if (p.tapped) next = at(ui.pointer().x);
    else if (f.step != 0) next = value + float(f.step) * (step > 0 ? step : (max - min) / 20);  // Left and Right: a step each
    if (step > 0) next = min + std::round((next - min) / step) * step;
    next = std::clamp(next, min, max);
    const float share = max > min ? (value - min) / (max - min) : 0;
    const Rect bar{parts[1].x, track.y + track.h / 2 - 3, parts[1].w, 6};
    wellIn(ui, t, bar);
    const float filled = knobW / 2 + track.w * share - 1.5f;
    if (filled > 0) ui.gradientAcross({bar.x + 1.5f, bar.y + 1.5f, filled, bar.h - 3}, palette::emberDeep, t.accent);
    const Rect knob{track.x + track.w * share - knobW / 2, track.y + (track.h - knobH) / 2, knobW, knobH};
    ui.fill({knob.x - 1, knob.y - 1, knob.w + 2, knob.h + 2}, rgba(0, 0, 0, 200));
    box(ui, t, knob, d.active ? Plate::Pressed : p.hovered ? Plate::Hot : Plate::Normal, false, f.on);
    if (next == value) return false;
    value = next;
    return true;
}

bool choice(Ui& ui, const Theme& t, Rect r, const std::string& s, int& index, const std::vector<std::string>& options) {
    if (options.empty()) return false;
    // Its name on the left (none: the whole rect is the control), then < value >.
    const Rect control = s.empty() ? r : row(r, {0.45f, 0.55f}, t.gap * 2)[1];
    const Ui::Focus f = ui.focus(r, Ui::id(s, 0xc4), true);
    bool over = false;
    if (!s.empty()) {
        over = ui.press(r).hovered;
        if (f.on) focusRow(ui, t, r, true);
        else if (over) ui.fill(r, rgba(255, 255, 255, 10));
        textIn(ui, t, r, s, over ? t.inkHot : t.ink, 6);
    }
    const float k = std::min(control.h, control.w / 4);
    const Rect left{control.x, control.y, k, control.h}, right{control.x + control.w - k, control.y, k, control.h},
        mid{control.x + k, control.y, control.w - 2 * k, control.h};
    const int before = index;
    const int n = int(options.size());
    const Ui::Press pl = ui.press(left), pr = ui.press(right);
    wellIn(ui, t, mid);
    if (f.on) ui.frame(mid, palette::emberLit, 1);
    // Left and Right on the focused one press its arrows.
    const bool dl = pushed(ui, idAt(s + "<", left), pl.tapped || f.step < 0), dr = pushed(ui, idAt(s + ">", right), pr.tapped || f.step > 0);
    box(ui, t, left, dl ? Plate::Pressed : pl.hovered ? Plate::Hot : Plate::Normal, false, f.on);
    box(ui, t, right, dr ? Plate::Pressed : pr.hovered ? Plate::Hot : Plate::Normal, false, f.on);
    arrow(ui, left, false, pl.hovered || f.on ? t.inkHot : t.ink);
    arrow(ui, right, true, pr.hovered || f.on ? t.inkHot : t.ink);
    if (pl.tapped) index = (index + n - 1) % n;
    if (pr.tapped) index = (index + 1) % n;
    if (f.step != 0) index = ((index + f.step) % n + n) % n;
    index = std::clamp(index, 0, n - 1);
    const std::string& v = options[std::size_t(index)];
    Theme fit = t;  // a long value is set smaller, down to three quarters
    if (const float w = ui.textWidth(v, t.text), room = mid.w - 8; w > room && room > 0) fit.text = std::max(t.text * 0.75f, t.text * room / w);
    textIn(ui, fit, mid, v, t.accentLit, std::max(0.0f, (mid.w - ui.textWidth(v, fit.text)) / 2));
    return index != before;
}

bool tabs(Ui& ui, const Theme& t, Rect r, int& index, const std::vector<std::string>& names) {
    // A plate a tab, side by side: the open one's whole plate is the fire's, lit within, an ember rim
    // all round; the others steel, lighting under the pointer as any button.
    std::vector<float> parts(names.size(), 1.0f);
    const std::vector<Rect> cells = row(r, parts, 4);
    const int before = index;
    if (const int n = int(names.size()); n > 0)  // Q and E: the tab before, the tab after
        index = ((index + ui.pressed(NavKey::TabRight) - ui.pressed(NavKey::TabLeft)) % n + n) % n;
    for (std::size_t i = 0; i < names.size(); ++i) {
        const Ui::Focus f = ui.focus(cells[i], Ui::id(names[i], 0x7ab));
        const Ui::Press p = ui.press(cells[i]);
        const bool on = int(i) == index;
        box(ui, t, cells[i], on ? Plate::Chosen : p.hovered ? Plate::Hot : Plate::Normal, false, f.on);
        Theme fit = t;  // many tabs on a narrow screen: their names smaller rather than run together
        if (const float w = ui.textWidth(names[i], t.text), room = cells[i].w - 8; w > room && room > 0) fit.text = std::max(t.text * 0.7f, t.text * room / w);
        const float inset = std::max(0.0f, (cells[i].w - ui.textWidth(names[i], fit.text)) / 2);
        textIn(ui, fit, {cells[i].x + 1, cells[i].y + 1, cells[i].w, cells[i].h}, names[i], rgba(0, 0, 0, 170), inset);
        textIn(ui, fit, cells[i], names[i], on || p.hovered ? t.inkHot : t.ink, inset);
        if (p.tapped) index = int(i);
    }
    return index != before;
}

constexpr float kScrollBar = 10;  // the strip on a list's right its bar runs in

ScrollView::ScrollView(Ui& ui, Rect view, std::uint64_t id) : ui_(ui), view_(view), offset_(ui.state(id)), mark_(ui.focusMark()) {
    const Ui::Drag d = ui.drag(view, id ^ 0x5c5c);
    if (d.active && !d.began) offset_ -= d.delta.y;
    offset_ += ui.scroll(view);
    content_ = {view.x, view.y - offset_, view.w - kScrollBar, view.h};
    ui.clip(view);
}

void ScrollView::end(float contentHeight) {
    // The keys walked to one of its rows: that row whole into view, with room past it for the next
    // to show (rows out of sight are not drawn, and only a drawn one can be walked to).
    if (Rect r; ui_.focusMovedSince(mark_, r)) {
        const float room = std::clamp((view_.h - r.h) / 2, 0.0f, 48.0f);
        if (const float under = r.y + r.h + room - (view_.y + view_.h); under > 0) offset_ += under;
        else if (const float over = view_.y - (r.y - room); over > 0) offset_ -= over;
    }
    offset_ = std::clamp(offset_, 0.0f, std::max(0.0f, contentHeight - view_.h));
    if (contentHeight > view_.h) {
        // More above or below: the rows fade into the panel there instead of being cut.
        const std::uint32_t dark = alpha(palette::slate, 235), clear = alpha(palette::slate, 0);
        const float fade = std::min(22.0f, view_.h / 4), w = view_.w - kScrollBar;
        if (offset_ > 0.5f) ui_.gradient({view_.x, view_.y, w, fade}, dark, clear);
        if (offset_ < contentHeight - view_.h - 0.5f) ui_.gradient({view_.x, view_.y + view_.h - fade, w, fade}, clear, dark);
        // Where it is in the list.
        const Rect track{view_.x + view_.w - 5, view_.y, 4, view_.h};
        const float h = std::max(24.0f, view_.h * view_.h / contentHeight),
                    y = view_.y + (view_.h - h) * offset_ / std::max(contentHeight - view_.h, 1.0f);
        ui_.fill(track, alpha(palette::well, 200));
        ui_.gradientAcross({track.x, y, track.w, h}, palette::steelLip.litOut, palette::steelLip.litIn);
    }
    ui_.unclip();
}

Answer confirm(Ui& ui, const Theme& theme, const std::string& title, const std::string& text, const std::string& yes, const std::string& no) {
    const Vec2 c = ui.canvas();
    Theme t = theme;  // a question is read: where there is room its words are not the small ones
    if (c.x >= 900 && c.y >= 600) {
        t.text = std::max(t.text, 17.0f);
        t.row = std::max(t.row, 38.0f);
    }
    shade(ui, t);
    const float w = std::min(c.x - 40, 460.0f);
    const std::vector<std::string> lines = ui.wrap(text, t.text, w - 2 * t.pad);
    const float h = t.pad * 2 + t.title + t.gap * 2 + 2 + float(lines.size()) * (t.text + 6) + t.gap + t.row;
    const Rect inner = panel(ui, t, {(c.x - w) / 2, (c.y - h) / 2, w, h}, title);
    Column col(inner, t.gap);
    for (const std::string& l : lines) label(ui, t, col.next(t.text + 6 - t.gap), l);
    col.next(0);
    const std::vector<Rect> b = row(col.next(t.row), {1, 1}, t.gap);
    ui.preferFocus(Ui::id(no));  // the keys start on the answer that loses nothing
    if (primaryButton(ui, t, b[0], yes)) return Answer::Yes;
    if (button(ui, t, b[1], no)) return Answer::No;
    return Answer::Pending;
}

}  // namespace dk2::ui
