#pragma once
// Widgets on the immediate-mode Ui: each call draws one control in the given
// rect from a Theme and returns what the player did with it this frame. The
// caller keeps the values (a setting, a mod's toggle) and passes them in by
// reference; nothing here knows the game. Layout helpers hand out rects.
// Every control here can be walked to with the keyboard (Ui::focus): the arrows and Tab move the
// focus, Enter or Space presses, Left and Right move a slider or a choice, Q and E turn the tabs.
//
//   Column col(panel.inner(theme), theme.gap);
//   if (button(ui, theme, col.next(theme.row), "Resume")) ...
//   toggle(ui, theme, col.next(theme.row), "Bloom", settings.bloom);
//   slider(ui, theme, col.next(theme.row), "Music", volume, 0, 1, 0.05f);
#include "dk2_ui/Palette.h"
#include "dk2_ui/Ui.h"

#include <cstdint>
#include <string>
#include <vector>

namespace dk2::ui {

// The look: sizes in points and colours, all from the project's one palette (Palette.h), and the art a
// skin brings (texture ids the platform loaded, 0 = drawn). Touch() makes rows thumb-sized.
// The game's materials: black slate and steel, the fire's ember for what is chosen or to be pressed,
// oxblood under it. Nothing see-through or rounded.
struct Theme {
    float text = type::body, title = type::lead, row = 32, gap = 8, pad = 18;
    std::uint32_t ink = palette::bone, inkHot = palette::boneLit, dim = palette::dim, accent = palette::ember,
                  accentLit = palette::emberLit, chosen = palette::oxblood, chosenLit = palette::oxbloodLit,
                  panel = palette::slate, panelTop = palette::slateTop, edge = palette::steelLip.litIn, well = palette::well,
                  shade = palette::veil;
    std::uint32_t panelTexture = 0;  // a panel's ground, tiled; 0: the slate every theme shares (stone()), else plain
    std::uint32_t buttonTexture = 0;
    // The slate under every panel: set once the game's data is open (0 until then: the plain colours).
    // Read when a panel is drawn, so a theme made before the data was open has it too.
    static std::uint32_t& stone() {
        static std::uint32_t texture = 0;
        return texture;
    }
    static Theme touch() {
        Theme t;
        t.text = type::bodyTouch; t.title = 24; t.row = 44; t.gap = 10; t.pad = 20;
        return t;
    }
};

// Hands out rects top to bottom inside an area.
struct Column {
    Rect area;
    float gap = 6, y = 0;
    Column(Rect a, float g) : area(a), gap(g), y(a.y) {}
    Rect next(float h) { const Rect r{area.x, y, area.w, h}; y += h + gap; return r; }
    float used() const { return y - area.y; }
};
// Splits a rect left to right: `parts` widths as shares of the whole.
std::vector<Rect> row(Rect r, const std::vector<float>& parts, float gap);

// A titled panel; returns the area inside its padding (below the title).
Rect panel(Ui& ui, const Theme& t, Rect r, const std::string& title = {});
// A small box with no heading (a few buttons by the map): the same slate, a thin steel lip.
void plate(Ui& ui, const Theme& t, Rect r);
// The world behind a modal screen, darkened; where the Ui has a backdrop (a menu with no world
// behind it), that instead.
void shade(Ui& ui, const Theme& t);
// The Ui's backdrop picture over the whole canvas - its middle, cut to the canvas's shape, dimmed
// so text over it reads. False, with nothing drawn, when there is none.
bool backdrop(Ui& ui);

void label(Ui& ui, const Theme& t, Rect r, const std::string& s, std::uint32_t color = 0);
// `s` cut to `width` points at that height, ending in dots where it was cut.
std::string elide(const Ui& ui, const std::string& s, float height, float width);
bool button(Ui& ui, const Theme& t, Rect r, const std::string& s, bool enabled = true);
// The one thing a screen is for (Start, Resume, Join): the same plate, in the accent.
bool primaryButton(Ui& ui, const Theme& t, Rect r, const std::string& s, bool enabled = true);
// A field a value stands in (an address, a name): a well let into the panel; the value, or `hint` dimmed.
void field(Ui& ui, const Theme& t, Rect r, const std::string& value, const std::string& hint = {});
// A row of a list that is pointed at or chosen: the whole row lit, a band from side to side with soft
// ends and a bright line along its top and foot alike.
// The rule for every control here: a state changes the whole of it - its face, a light within, an even
// rim all round. Never a bar or a line on one side.
void rowGlow(Ui& ui, const Theme& t, Rect r, bool chosen);
// One of a set of which `on` is the chosen one (a menu's sections): a plate as a button's, the
// chosen one's whole face the fire's. True when tapped.
bool option(Ui& ui, const Theme& t, Rect r, const std::string& s, bool on);
// A thin line across `r`'s top, fading out to both ends (between groups).
void rule(Ui& ui, const Theme& t, Rect r);
// Returns true when it flipped `value`.
bool toggle(Ui& ui, const Theme& t, Rect r, const std::string& s, bool& value);
// Dragging the bar or tapping it sets `value` (snapped to `step`, 0: none);
// returns true when it changed. `shown` formats the value beside the name.
bool slider(Ui& ui, const Theme& t, Rect r, const std::string& s, float& value, float min, float max, float step = 0,
            const std::string& shown = {});
// One of `options`, stepped with < and >; true when `index` changed.
bool choice(Ui& ui, const Theme& t, Rect r, const std::string& s, int& index, const std::vector<std::string>& options);
// A row of tabs; true when `index` changed.
bool tabs(Ui& ui, const Theme& t, Rect r, int& index, const std::vector<std::string>& names);

// A list taller than its rect: begin() gives the content's area, scrolled
// by drag or wheel, and clips to the view; end() takes the content's height.
// A row the keyboard's focus moves to is brought into view.
class ScrollView {
public:
    ScrollView(Ui& ui, Rect view, std::uint64_t id);
    Rect content() const { return content_; }  // the view less the bar's strip on its right
    bool visible(Rect r) const { return r.y + r.h >= view_.y && r.y <= view_.y + view_.h; }
    void end(float contentHeight);

private:
    Ui& ui_;
    Rect view_, content_;
    float& offset_;
    std::size_t mark_;  // the Ui's focusable controls before this list's
};

// A yes/no question in the middle of the screen; Pending until answered.
enum class Answer : std::uint8_t { Pending, Yes, No };
Answer confirm(Ui& ui, const Theme& t, const std::string& title, const std::string& text, const std::string& yes = "Yes",
               const std::string& no = "No");

}  // namespace dk2::ui
