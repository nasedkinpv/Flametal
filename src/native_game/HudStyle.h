#pragma once
// The interface's look in one place: its measures for the screen it is on, its colours, and whose
// side a thing is on as a colour.

#include "dk2_game/World.h"
#include "dk2_ui/Palette.h"
#include "dk2_ui/Ui.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <string>
#include <vector>

namespace native_game::hud_style {

inline constexpr float kMargin = 8, kPad = 6, kText = 15;
inline constexpr std::size_t kCreatureName = 3876, kCreatureIcon = 3140;  // Creatures.kwd: Text.str, ArtResource

// Whether the interface is worked by fingers: a tablet from the start, any device once a finger has
// touched it (and it stays so: the panel does not jump between sizes).
inline bool& fingers() {
    static bool on = false;
    return on;
}

// The measures for a canvas (points; GameSession's interfaceScale keeps it some 600-860 high at an
// Interface size of 100%, more the smaller that is, so what varies is its width: 4:3 on an iPad, wide on a monitor, small in a small window) and for what works
// it. One set a kind of screen and fixed for it: the dock's height, and so where its tabs are, never
// depends on what a tab holds.
// An item's size. Under a pointer 48 points: the original's own proportion (its items are 32 of 480
// lines, 48 of our 720) - what the game's pictures were drawn for, and a seventh less of the screen
// under the panel. Under a finger 58 (52 on a 4:3 tablet, eight to a row beside the map): 44 points is
// the least a finger hits surely, and items stand side by side with 3 between, so they are larger.
struct Metrics {
    bool compact = false;
    float margin = 8, pad = 3, gap = 6;  // the screen's edge; between items (each has its own frame); between groups
    float text = 15, small = 12;
    float cell = 48;    // a square item
    float tab = 40;     // the tab row
    int rows = 2;       // rows of square items; a tall card spans them all
    float gridHeight() const { return float(rows) * cell + float(rows - 1) * pad; }
    float dockHeight() const { return tab + gridHeight() + 2 * pad; }
    static Metrics of(dk2::ui::Vec2 canvas) {
        Metrics m;
        const bool finger = fingers();
        if (canvas.y < 520 || canvas.x < 700) {  // a small window: few points to spare
            m.compact = true;
            m.margin = 5; m.gap = 5;
            m.text = 13; m.small = 11;
            m.cell = finger ? 46 : 40; m.tab = finger ? 38 : 34;
        } else if (finger) {
            m.cell = canvas.x < 1000 ? 52 : 58;  // 4:3: eight items a row beside the map and the event bar
            m.tab = 46;
        }
        return m;
    }
};

// The interface's colours are the project's (dk2_ui/Palette.h: black slate and steel, the fire's ember for
// what is chosen or to be pressed, bone-white words; gold only for gold and what the game gilds). Nothing
// here is see-through or rounded: the original's panel is stone and metal.
namespace ink {
using namespace dk2::ui::palette;
inline constexpr std::uint32_t accent = ember, accentLit = emberLit, text = bone, textLit = boneLit;
}  // namespace ink

// The panels' slate (Ui::slate: made at the start, seamless), set once by the HUD; 0: the plain colour.
inline std::uint32_t& stoneTexture() {
    static std::uint32_t texture = 0;
    return texture;
}

// Text that stands on the map with nothing behind it: a dark edge all round keeps it readable.
inline float label(dk2::ui::Ui& ui, dk2::ui::Vec2 at, const std::string& s, float height, std::uint32_t colour) {
    const float d = std::max(1.0f, height / 14);
    for (const dk2::ui::Vec2 o : {dk2::ui::Vec2{-d, 0}, {d, 0}, {0, -d}, {0, d}, {d, d}}) ui.text({at.x + o.x, at.y + o.y}, s, height, dk2::ui::rgba(0, 0, 0, std::uint8_t(200 * (colour >> 24) / 255)));
    return ui.text(at, s, height, colour);
}

// A frame's metal across its bar, from the rim in: where it faces the light and where it faces away
// (the light is from the upper right, as on all the game's interface art). Measured from the game's
// own pictures: steel from the frame painted into every icon and card, lit steel from
// gui\icons\hilight, gold from gui\icons\Gold_Frame (the frame of an upgraded spell's icon), lit gold
// from gui\icons\Hilight-2.
enum class Metal { Steel, Gold };
using MetalStops = dk2::ui::palette::Metal;
inline constexpr const MetalStops &kSteel = dk2::ui::palette::steel, &kSteelHot = dk2::ui::palette::steelHot,
                                  &kGold = dk2::ui::palette::goldMetal, &kGoldHot = dk2::ui::palette::goldMetalHot;

// How a framed picture is shown.
struct Frame {
    Metal metal = Metal::Steel;
    bool hot = false;           // pointed at, or chosen: the lit metal
    std::uint32_t glow = 0;     // chosen: this colour glowing in from the window's edge, 0 none
    std::uint32_t tint = dk2::ui::rgba(255, 255, 255);  // the picture's, and the frame dims with it
    bool rivets = true;
    float sweep = 1;            // the part of the way round drawn, clockwise from twelve (a thing part done)
    float unit = 0;             // 1/64 of the width the frame is drawn for (its bar 6 of them); 0: of what it is round
};

// The game's frame round `r`, drawn at the size it is shown, so every frame is the same and sharp at
// any scale; returns the window within. As on the game's own 64-wide icons and cards (all 78 cards and
// the 150 room, spell, door, trap and tab icons measured: the same frame on each, 7 pixels on every side):
// - a polished bar 6/64 of the width, lit from the upper right, its colours across MetalStops', its
//   reflections soft bands along it, brightest in the lit corner;
// - rivets down its middle, 3/64 from each corner and some 14.5/64 apart, a bright dot over its shadow;
// - a black line 1/64 wide round the window.
inline dk2::ui::Rect frameBar(dk2::ui::Ui& ui, dk2::ui::Rect r, const Frame& f = {}) {
    using dk2::ui::rgba;
    using dk2::ui::Vec2;
    const MetalStops& m = f.metal == Metal::Gold ? (f.hot ? kGoldHot : kGold) : (f.hot ? kSteelHot : kSteel);
    const auto shade = [&](const std::array<std::uint8_t, 3>& c, int alpha = 255) {  // the frame dims with its picture
        return rgba(std::uint8_t(c[0] * int(f.tint & 0xFF) / 255), std::uint8_t(c[1] * int(f.tint >> 8 & 0xFF) / 255),
                    std::uint8_t(c[2] * int(f.tint >> 16 & 0xFF) / 255), std::uint8_t(alpha));
    };
    const float unit = f.unit > 0 ? f.unit : std::min(r.w, r.h) / 64, bar = 6 * unit, line = std::max(unit, 1 / ui.scale());
    if (f.sweep >= 1) ui.fill({r.x + bar / 2, r.y + bar / 2, r.w - bar, r.h - bar}, rgba(0, 0, 0));  // the line, and under the picture
    ui.bevel(r, 0, bar, {shade(m.lit[0]), shade(m.lit[1]), shade(m.lit[2]), shade(m.lit[3])},
             {shade(m.dark[0]), shade(m.dark[1]), shade(m.dark[2]), shade(m.dark[3])}, {1, -1}, 0.28f, 64 * unit * 0.7f, f.sweep);
    if (f.rivets && unit * ui.scale() >= 0.9f) {  // (a dot under a pixel across is noise)
        const auto rivet = [&](Vec2 at) {
            if (!dk2::ui::Ui::inSweep(r, at, f.sweep)) return;
            ui.disc({at.x - 0.45f * unit, at.y + 0.45f * unit}, 0.95f * unit, shade({6, 5, 6}, 190));
            ui.disc(at, 0.8f * unit, shade(m.rivet));
            ui.disc({at.x + 0.2f * unit, at.y - 0.2f * unit}, 0.4f * unit, shade(m.glint));
        };
        const float inset = 3 * unit;
        const int across = std::max(1, int(std::lround((r.w - 2 * inset) / (14.5f * unit)))), down = std::max(1, int(std::lround((r.h - 2 * inset) / (14.5f * unit))));
        for (int i = 0; i <= across; ++i) {
            const float x = r.x + inset + (r.w - 2 * inset) * float(i) / float(across);
            rivet({x, r.y + inset});
            rivet({x, r.y + r.h - inset});
        }
        for (int i = 1; i < down; ++i) {
            const float y = r.y + inset + (r.h - 2 * inset) * float(i) / float(down);
            rivet({r.x + inset, y});
            rivet({r.x + r.w - inset, y});
        }
    }
    return {r.x + bar + line, r.y + bar + line, r.w - 2 * (bar + line), r.h - 2 * (bar + line)};
}
// What lies over a framed picture: the chosen item's glow in from the edge (the game's
// gui\icons\selected-*: half there at the edge, gone a quarter of the way in), and the frame's shade
// on the picture's top and right.
inline void frameShade(dk2::ui::Ui& ui, dk2::ui::Rect window, const Frame& f = {}) {
    using dk2::ui::rgba;
    const float unit = window.w / 50;
    if (f.glow != 0) {
        const auto g = [&](int alpha) { return (f.glow & 0xFFFFFFu) | std::uint32_t(alpha) << 24; };
        const std::vector<std::uint32_t> in = {g(150), g(70), g(28), g(0)};
        ui.bevel(window, 0, 15 * unit, in, in, {1, -1});
    }
    ui.bevel(window, 0, 3 * unit, {rgba(0, 0, 0, 120), rgba(0, 0, 0, 40), rgba(0, 0, 0, 0)}, {rgba(0, 0, 0, 0), rgba(0, 0, 0, 0), rgba(0, 0, 0, 0)}, {1, -1});
}
// A picture in the game's frame: an item's square icon, a creature's tall portrait. The game's own
// pictures have the frame painted in, and an HD pack's in their place too: it is cut away,
// kPaintedFrame of the picture's width on every side. The game's line ends 7 pixels in of 64 on every
// one; the HD pack's 256-wide ones were repainted one by one and theirs ends 23-29 pixels in, a
// blended pixel after it (30 at worst): 7.7/64 = 30.8/256 clears both, and the half texel a sampler
// reaches back from there. A mod's picture is the picture alone (`painted` false), the window's shape:
// 1:1, a portrait 50:114.
inline constexpr float kPaintedFrame = 7.7f / 64;
// `done` under 1: a thing part done, the game's way (0x412FC0) - the whole picture in `undone`'s colour
// and, over it, the done part as it is: a sector from twelve o'clock clockwise.
inline dk2::ui::Rect framed(dk2::ui::Ui& ui, dk2::ui::Rect r, std::uint32_t texture, bool painted, const Frame& f = {}, float done = 1,
                            std::uint32_t undone = dk2::ui::palette::undone) {
    const dk2::ui::Rect window = frameBar(ui, r, f);
    const float cx = painted ? kPaintedFrame : 0, cy = cx * r.w / r.h;  // a card is its width's multiple high: so is its picture
    const dk2::ui::Rect uv{cx, cy, 1 - 2 * cx, 1 - 2 * cy};
    if (texture != 0 && done < 1) {
        ui.image(window, texture, uv, undone);
        ui.pie(window, done, texture, uv, f.tint);
    } else if (texture != 0) {
        ui.image(window, texture, uv, f.tint);
    }
    frameShade(ui, window, f);
    return window;
}

// What a script points the player at (FLASH_BUTTON) twinkles: four small stars about its frame, each
// swelling and going in turn, while it goes dark and light every half second. The original draws four
// sparkle pictures there (0x413A05); these are drawn. NATIVE POLICY: their places and their shape.
inline void sparkles(dk2::ui::Ui& ui, dk2::ui::Rect r, double seconds) {
    using dk2::ui::rgba;
    using dk2::ui::Vertex;
    const float spots[4][2] = {{0.12f, 0.1f}, {0.9f, 0.22f}, {0.82f, 0.92f}, {0.08f, 0.74f}};
    for (int i = 0; i < 4; ++i) {
        const float phase = float(std::fmod(seconds * 1.6 + i * 0.25, 1.0)), size = std::sin(phase * 3.1415927f);  // out and back in
        const float k = std::min(r.w, r.h) * 0.2f * size;
        if (k < 0.5f) continue;
        const float x = r.x + r.w * spots[i][0], y = r.y + r.h * spots[i][1];
        const std::uint32_t core = rgba(255, 255, 255, std::uint8_t(255 * size)), tip = rgba(255, 220, 120, 0);
        for (const auto& [dx, dy] : {std::pair{1.0f, 0.0f}, {0.0f, 1.0f}}) {  // two thin rays crossed
            const float w = k * 0.16f;
            const Vertex c{x, y, 0, 0, core}, a{x + dx * k, y + dy * k, 0, 0, tip}, b{x - dx * k, y - dy * k, 0, 0, tip},
                p{x + dy * w, y + dx * w, 0, 0, core}, q{x - dy * w, y - dx * w, 0, 0, core};
            ui.triangle({{p, a, q}}, 0);
            ui.triangle({{p, q, b}}, 0);
            (void)c;
        }
        ui.disc({x, y}, k * 0.14f, core);
    }
}

// A box of the interface: the game's slate with a thin steel lip, and a dark line about it that keeps
// it off a bright floor behind. `accent`: its lip in the ember's colour (a thing switched on).
inline void plate(dk2::ui::Ui& ui, dk2::ui::Rect r, bool accent = false) {
    using dk2::ui::rgba;
    ui.frame({r.x - 1, r.y - 1, r.w + 2, r.h + 2}, ink::outline);
    // The slate, 128 points a tile (2 of its pixels a point), then the light the original's panel has: from
    // above, the plate a little lighter at its top and darker towards its foot, whatever its size.
    ui.tile(r, stoneTexture(), 128, ink::stone);
    ui.gradient(r, rgba(255, 255, 255, 14), rgba(0, 0, 0, 40));
    const dk2::ui::palette::Lip& lip = accent ? ink::emberLip : ink::steelLip;
    ui.bevel(r, 0, 2, {lip.litOut, lip.litIn}, {lip.darkOut, lip.darkIn}, {1, -1});
}
// A health bar: green, amber under a half, red under a quarter.
inline void healthBar(dk2::ui::Ui& ui, dk2::ui::Rect r, float share) {
    using dk2::ui::rgba;
    ui.fill(r, ink::healthBack);
    if (share > 0) ui.fill({r.x, r.y, r.w * std::min(share, 1.0f), r.h}, share > 0.5f ? ink::healthHigh : share > 0.25f ? ink::healthMid : ink::healthLow);
    ui.frame({r.x - 1, r.y - 1, r.w + 2, r.h + 2}, rgba(0, 0, 0, 200));
}

struct Colour { std::uint8_t r, g, b; };
inline Colour shade(Colour c, float k) {
    const auto f = [&](std::uint8_t v) { return std::uint8_t(std::min(255.0f, v * k)); };
    return {f(c.r), f(c.g), f(c.b)};
}
inline Colour mix(Colour a, Colour b, float t) {
    const auto f = [&](std::uint8_t x, std::uint8_t y) { return std::uint8_t(float(x) + (float(y) - float(x)) * t); };
    return {f(a.r, b.r), f(a.g, b.g), f(a.b, b.b)};
}
inline std::uint32_t colour32(Colour c, std::uint8_t a = 255) { return dk2::ui::rgba(c.r, c.g, c.b, a); }

// Whose side, as a colour: the original's table (0x6E5058, filled by 0x4C04C0) by player number -
// heroes, neutral, keepers 1..5. A mod's [hud.colours] changes it.
struct Palette {
    std::array<Colour, 8> players = {{{110, 110, 110}, {0xBF, 0xD5, 0xE0}, {0xFF, 0xFF, 0xFF}, {0xE6, 0x32, 0x32}, {0x32, 0x4E, 0xE6},
                                      {0x32, 0xE6, 0x33}, {0xE2, 0xE6, 0x32}, {0xE6, 0x32, 0xD4}}};
    Colour neutral = {110, 110, 110};  // NATIVE POLICY: the neutral side where a colour must hold still (the map, a card)
    bool rainbowNeutral = true;
    Colour of(dk2::game::PlayerId p) const {
        if (p == dk2::game::kNeutralPlayer) return neutral;
        return players[p < players.size() ? p : (p - dk2::game::kFirstKeeper) % 5 + dk2::game::kFirstKeeper];
    }
    // Over a thing of the world (0x5956E0): the neutral side's steps through every side's colour, a
    // third of a second each, all its things in step. `seconds` below 0: its own white.
    Colour flower(dk2::game::PlayerId p, double seconds) const {
        if (p != dk2::game::kNeutralPlayer) return of(p);
        return rainbowNeutral && seconds >= 0 ? players[1 + std::size_t(seconds * 3.0) % 7] : players[2];
    }
};
inline Palette& palette() {
    static Palette p;
    return p;
}
inline Colour owner(dk2::game::PlayerId p) { return palette().of(p); }
inline Colour flowerColour(dk2::game::PlayerId p, double seconds) { return palette().flower(p, seconds); }

inline std::uint16_t field16(const dk2::data::Definition& d, std::size_t at) {
    return at + 2 <= d.raw.size() ? dk2::data::le16(d.raw.data() + at) : 0;
}

// The Text.str id a creature goes by: a unique creature's or a named hero's own (Creatures.kwd 0x14DF:
// Grubb, Zachariah, Prince Felix ... replaces the random name), else its kind's.
inline constexpr std::size_t kCreaturePersonalName = 0x14DF;
inline std::uint16_t creatureNameText(const dk2::data::Definition& d) {
    const std::uint16_t personal = field16(d, kCreaturePersonalName);
    return personal != 0 ? personal : field16(d, kCreatureName);
}

}  // namespace native_game::hud_style
