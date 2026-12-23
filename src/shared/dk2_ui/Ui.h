#pragma once
// The interface, immediate mode: each frame the game describes its widgets
// (rect, look, id) and gets back what the player did with them; the Ui keeps
// only which widget a pointer went down on. Layout is in points over a canvas
// with safe-area insets, so the same HUD fits a monitor, an iPad or a phone;
// pixelsPerPoint turns it into frame pixels when drawn. Draw output is a
// list of textured, clipped triangle batches (DrawList) the platform's
// renderer draws over the frame. Nothing here knows Metal or the bridge.
#include "dk2_ui/Input.h"

#include <array>
#include <cstdint>
#include <functional>
#include <string>
#include <unordered_map>
#include <vector>

namespace dk2::data { class Font; }

namespace dk2::ui {

struct Rect {
    float x = 0, y = 0, w = 0, h = 0;
    bool contains(Vec2 p) const { return p.x >= x && p.y >= y && p.x < x + w && p.y < y + h; }
    Vec2 centre() const { return {x + w / 2, y + h / 2}; }
};

struct Insets { float left = 0, top = 0, right = 0, bottom = 0; };

// Straight RGBA, r in the low byte (DK2MUiVertex.color).
constexpr std::uint32_t rgba(std::uint8_t r, std::uint8_t g, std::uint8_t b, std::uint8_t a = 255) {
    return std::uint32_t(r) | std::uint32_t(g) << 8 | std::uint32_t(b) << 16 | std::uint32_t(a) << 24;
}

struct Vertex { float x, y, u, v; std::uint32_t color; };  // pixels

struct Batch {
    std::uint32_t texture = 0;   // 0 = white
    Rect clip;                   // pixels; w == 0: none
    std::uint32_t firstVertex = 0, vertexCount = 0, firstIndex = 0, indexCount = 0;
};

class DrawList {
public:
    void clear();
    // A quad in pixels; uv in the texture's 0..1 space.
    void quad(Rect px, std::uint32_t color, std::uint32_t texture = 0, Rect uv = {0, 0, 1, 1});
    void triangle(const std::array<Vertex, 3>& px, std::uint32_t texture);
    void setClip(Rect px) { clip_ = px; }

    const std::vector<Vertex>& vertices() const { return vertices_; }
    const std::vector<std::uint16_t>& indices() const { return indices_; }  // per batch, from its first vertex
    const std::vector<Batch>& batches() const { return batches_; }

private:
    Batch& batch(std::uint32_t texture, unsigned vertices);
    std::vector<Vertex> vertices_;
    std::vector<std::uint16_t> indices_;
    std::vector<Batch> batches_;
    Rect clip_;
};

// A bitmap font packed into one texture (white, coverage in alpha).
struct FontFace {
    struct Box { Rect uv; float width = 0, height = 0, x = 0, y = 0, advance = 0; };
    float lineHeight = 0;  // pixels
    std::uint32_t texture = 0;
    std::unordered_map<char32_t, Box> glyphs;
    // Packs `font`; `bgra` gets the atlas (w x h) for the caller to upload,
    // which then sets `texture`.
    static FontFace pack(const dk2::data::Font& font, std::vector<std::uint8_t>& bgra, std::uint16_t& w, std::uint16_t& h);
};

class Ui {
public:
    // Starts a frame: the canvas in points, its scale to frame pixels, the
    // area clear of notches and home indicators, and this frame's gestures.
    void begin(Vec2 canvas, float pixelsPerPoint, Insets safe, const std::vector<Gesture>& gestures);

    Vec2 canvas() const { return canvas_; }
    Rect safeArea() const;
    float scale() const { return scale_; }

    // A tappable area and what happened to it this frame.
    struct Press { bool tapped = false, secondary = false, longPress = false, hovered = false; };
    Press press(Rect r);
    // A drag that began on `r` belongs to widget `id` until it ends, wherever
    // the pointer goes: whether it is on, where the pointer is now (points; where it
    // was last on a frame it did not move), how far it moved this frame.
    struct Drag { bool active = false, began = false, ended = false; Vec2 at, delta; };
    Drag drag(Rect r, std::uint64_t id);
    // Wheel / trackpad scrolling over `r` this frame, points (down positive; scrolled(): to the right too).
    float scroll(Rect r) { return scrolled(r).y; }
    Vec2 scrolled(Rect r);
    // Drawing is clipped to `r` until unclip().
    void clip(Rect r) { clip_ = r; draw_.setClip(px(r)); }
    void unclip() { clip_ = {}; draw_.setClip({}); }

    // The keyboard in a menu. A control that can be walked to names itself each frame with focus();
    // the Key gestures of a frame (Input.h NavKey) move the focus among last frame's controls: an
    // arrow to the nearest one that way (first among those in line with it), Tab and Shift+Tab
    // through all in the order they were drawn, Enter or Space presses the focused one - a tap in
    // its middle, so whatever a tap does there is done. While the keys lead, the focused control is
    // the one "under the pointer" (press().hovered is true for it and for nothing else), so its whole
    // look changes as under a mouse and a screen shows what it shows for a pointed row; the pointer
    // takes over again when it moves, taps or scrolls. Nothing here is asked of a screen that takes
    // no keys: without Key gestures none of it happens (a level's interface, a touch screen).
    struct Focus {
        bool on = false;  // this control has the focus and the keys lead: draw it so
        int step = 0;     // `adjusts`: Left (-1 each) and Right (+1) pressed on it this frame
    };
    // `id`: the control's, the same every frame wherever it is drawn (two alike in a frame are told
    // apart by their order; in a scrolled list give each row its own focusRow()). `adjusts`: Left and
    // Right change its value (a slider, a choice) instead of leaving it, and Enter does nothing to it.
    Focus focus(Rect r, std::uint64_t id, bool adjusts = false);
    void focusRow(std::uint64_t row) { focusRow_ = row; }  // mixed into the ids until set again (0: none)
    // Where the focus goes on a screen that has just come up (else its first control): the answer
    // that loses nothing.
    void preferFocus(std::uint64_t id) { preferred_ = mixed(id); }
    bool keyboard() const { return keyboard_; }
    void dropFocus() { keyboard_ = false; }  // no menu is up: the pointer leads
    // How many times a key went down this frame (Back, TabLeft, TabRight: the screens' own).
    int pressed(NavKey key) const;
    // For a scrolled list: how many controls have named themselves so far; and, when the focus
    // moved this frame to one named since `mark`, its rect (to bring it into view).
    std::size_t focusMark() const { return focusables_.size(); }
    bool focusMovedSince(std::size_t mark, Rect& r) const;
    // A little state a widget keeps between frames (a list's scroll), by id.
    float& state(std::uint64_t id) { return state_[id]; }
    // An id from a widget's name (FNV-1a), mixed with a number for lists of them.
    static std::uint64_t id(const std::string& name, std::uint64_t salt = 0) {
        std::uint64_t h = 1469598103934665603ull ^ salt;
        for (const unsigned char c : name) h = (h ^ c) * 1099511628211ull;
        return h;
    }

    // Drawing in points.
    void fill(Rect r, std::uint32_t color);
    void image(Rect r, std::uint32_t texture, Rect uv = {0, 0, 1, 1}, std::uint32_t tint = rgba(255, 255, 255));
    void triangle(std::array<Vertex, 3> points, std::uint32_t texture);
    void frame(Rect r, std::uint32_t color, float thickness = 1);
    // `r` shaded from one colour at its top to another at its bottom, or from its left to its right.
    void gradient(Rect r, std::uint32_t top, std::uint32_t bottom);
    void gradientAcross(Rect r, std::uint32_t left, std::uint32_t right);
    // The same with rounded corners (`radius` points, cut to half the shorter side).
    void roundFill(Rect r, float radius, std::uint32_t color);
    void roundImage(Rect r, float radius, std::uint32_t texture, Rect uv = {0, 0, 1, 1}, std::uint32_t tint = rgba(255, 255, 255));
    void roundFrame(Rect r, float radius, std::uint32_t color, float thickness = 1);
    // A band round the inside of `r` (rounded by `radius`), `width` points across, shaded as a bar lit from
    // `light` (a direction on the screen): across it, from its outer edge in, `lit` where it faces within
    // 45 degrees of the light, `dark` where it faces as far away, evenly spaced stops (at least two of
    // each; their alpha counts, so a band can fade out) and vertex colours between, so it is smooth at any
    // scale. `sheen` and `band`: polished metal's reflections - its brightness swings by that part (0.2: a
    // fifth up and down) in waves `band` points long lying across the light, brightest at the corner
    // nearest it.
    // `sweep`: the part of the way round that is drawn, clockwise from twelve o'clock (1: all of it).
    void bevel(Rect r, float radius, float width, const std::vector<std::uint32_t>& lit, const std::vector<std::uint32_t>& dark, Vec2 light,
               float sheen = 0, float band = 0, float sweep = 1);
    // The sector of a picture in `r` from twelve o'clock clockwise through `share` of a turn (the game's own
    // way of showing a thing part done: a spell recharging, an item being made).
    void pie(Rect r, float share, std::uint32_t texture, Rect uv = {0, 0, 1, 1}, std::uint32_t tint = rgba(255, 255, 255));
    // Whether a point is within that sector of `r`.
    static bool inSweep(Rect r, Vec2 p, float share);
    void disc(Vec2 centre, float radius, std::uint32_t color);  // a small dot (eight sides)
    // `r` covered with a picture that repeats, `tilePoints` a tile, from `r`'s top left (a quad a tile: the
    // interface's sampler does not wrap). The picture must repeat across both ways (slate() below does).
    void tile(Rect r, std::uint32_t texture, float tilePoints, std::uint32_t tint = rgba(255, 255, 255));
    // A dark slate to tile, made here so that it has no seam at any size: `size` pixels square, BGRA, of
    // `base`'s colour - layers of noise that each repeat across the square, long along the grain, lit from
    // above as a relief. Lay it 2 pixels a point (size / 2 points a tile).
    static std::vector<std::uint8_t> slate(int size, std::uint32_t base);
    // Text from its top-left, `height` points tall (drawn with the font whose
    // pixel size fits best, unscaled when one matches); returns its width.
    float text(Vec2 at, const std::string& s, float height, std::uint32_t color = rgba(255, 255, 255));
    float textWidth(const std::string& s, float height) const;
    // `s` broken at spaces into lines no wider than `width` points.
    std::vector<std::string> wrap(const std::string& s, float height, float width) const;
    void addFont(FontFace face) { fonts_.push_back(std::move(face)); }
    // Frame pixels a pixel of this Ui's: 2 where the host draws its frame twice as fine as the
    // scale it gave begin() (a Retina window). Text then takes the font that many times larger,
    // so its letters stay sharp; nothing else changes.
    void setTextDensity(float density) { textDensity_ = density > 0 ? density : 1; }
    float textDensity() const { return textDensity_; }

    // The platform's pictures by name (the game's front-end art: a backdrop, a logo, a level's
    // shot): a screen asks for all it shows in one go (`loadPictures` reads them once), then
    // draws each by name. One never found has no texture and no size.
    struct Picture { std::uint32_t texture = 0; float w = 0, h = 0; };
    std::function<std::vector<Picture>(const std::vector<std::string>&)> loadPictures;
    // The picture behind this Ui's whole-screen menus (Widgets.h backdrop()); none: plain dark.
    void setBackdrop(const std::string& name) { backdrop_ = name; }
    Picture backdrop() const { return picture(backdrop_); }
    void needPictures(const std::vector<std::string>& names);
    Picture picture(const std::string& name) const {
        const auto it = pictures_.find(name);
        return it != pictures_.end() ? it->second : Picture{};
    }

    // Ends the frame: gestures that landed on no pressable rect pass to the
    // world (passed()); a drag or pinch that began on the world stays there.
    void end();
    const std::vector<Gesture>& passed() const { return passed_; }
    // The pointer is over the interface (the world should not show a hover).
    bool hovering() const { return hovering_; }
    // Where the pointer last hovered or dragged, points (-1, -1 before any).
    Vec2 pointer() const { return pointer_; }

    DrawList& draw() { return draw_; }
    // This frame's gestures, for widgets that track positions (a map, a slider).
    const std::vector<Gesture>& gestures() const { return frame_; }

private:
    struct Focusable { std::uint64_t id; Rect r, seen; bool adjusts; };  // seen: the part within the clip
    std::uint64_t mixed(std::uint64_t id) const { return focusRow_ ? (id ^ (focusRow_ + 0x9E3779B97F4A7C15ull) * 0xBF58476D1CE4E5B9ull) : id; }
    int neighbour(int from, NavKey way) const;
    void navigate();

    Rect px(Rect r) const { return {r.x * scale_, r.y * scale_, r.w * scale_, r.h * scale_}; }
    const FontFace* font(float pixels) const;

    std::vector<FontFace> fonts_;

    Vec2 canvas_;
    float scale_ = 1, textDensity_ = 1;
    Insets safe_;
    std::vector<Gesture> frame_;      // this frame's gestures (and the tap Enter makes)
    Rect clip_;
    std::vector<Focusable> focusables_, prev_;  // this frame's controls, last frame's
    std::vector<NavKey> keys_;
    std::vector<std::uint64_t> trail_;  // the controls the focus left behind on screens under this one
    std::uint64_t focus_ = 0, focusRow_ = 0, preferred_ = 0, prevPreferred_ = 0;
    Vec2 hot_{-1, -1};                // the focused control's middle: what "the pointer is over" while the keys lead
    Rect focusRect_;
    std::size_t focusIndex_ = 0;
    int step_ = 0;
    bool keyboard_ = false, focusMoved_ = false, focusSeen_ = false;
    std::vector<Rect> hits_;          // every pressable rect this frame
    std::vector<Gesture> passed_;
    Vec2 pointer_{-1, -1};            // last hover/drag position
    bool dragOnUi_ = false, hovering_ = false;
    std::uint64_t dragOwner_ = 0;     // the widget a drag began on (0: none)
    Vec2 dragAt_;                     // where that drag was last, for the frames it does not move
    std::unordered_map<std::uint64_t, float> state_;
    std::unordered_map<std::string, Picture> pictures_;
    std::string backdrop_;
    DrawList draw_;
};

}  // namespace dk2::ui
