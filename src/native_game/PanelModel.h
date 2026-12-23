#pragma once
// The control panel as data: tabs, each a list of selectors over the game's definition banks, and
// the items those resolve to this frame. The four original tabs are only the default set - a mod's
// game.toml adds, hides and orders tabs, and whatever its Data/ files add to the banks (a room, a
// creature, a spell) shows up through the same selectors. Code adds a tab the same way, or gives it
// a `collect` of its own for items that are not definitions at all.
//
//   [[hud.tab]]                      # mods/<name>/game.toml
//   key = "defences"                 # stable name (settings, scripts, other mods)
//   title = "Defences"
//   icon = "gui\\tabs\\t-workshop"   # an EngineTextures name (a mod's textures/ replaces or adds)
//   items = ["door:*", "trap:Sentry Trap"]   # kind:name, kind:id or kind:* (room, spell, door, trap, creature;
//                                            # debug: the debug buttons and every creature to spawn, DebugTab.h)
//   after = "spells"                 # where it goes; omitted: last
//
//   [hud.tabs]
//   hide = ["workshop"]
//   order = ["rooms", "creatures", "spells", "defences"]
#include "dk2_data/Definitions.h"
#include "dk2_data/Text.h"
#include "dk2_game/Simulation.h"
#include "dk2_game/World.h"

#include <array>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace native_game {

class CreatureModels;

// What the keeper's hand does on the map.
struct Tool {
    enum Kind : std::uint8_t { Dig, Room, Spell, Door, Trap, Sell } kind = Dig;
    std::uint16_t id = 0;
    bool operator==(const Tool& o) const { return kind == o.kind && id == o.id; }
};

// What the panel asks of the world this frame.
struct PanelContext {
    const dk2::game::World& world;
    const dk2::game::Simulation& sim;
    const dk2::data::GameDefinitions& defs;
    dk2::game::PlayerId keeper;
    CreatureModels& models;
    const dk2::data::StringTable& text;
    int view = 0;  // the tab's view (a creature tab: total, jobs, combat, moods)
    float cameraX = 0, cameraY = 0;  // tiles: where the view looks (the debug tab's creatures come there)
};

struct PanelItem {
    std::string key;             // "room:5": stable, for scripts' flashes, tests and mods
    Tool tool;                   // what the hand takes when it is picked
    bool picks = true;           // false: it is not a tool (a creature kind)
    std::uint16_t creature = 0;  // a creature kind: its card looks at / picks up its creatures
    std::uint32_t icon = 0;      // its square picture
    std::uint32_t shade = 0xFFFFFFu;  // ... multiplied by this colour (0xRRGGBB: a room's `tint`)
    std::uint32_t portrait = 0;  // a tall picture (twice as high as wide) for a tall card, 0 none
    bool bare = false;           // its picture has no frame painted in though it is the game's (a sign: the gold's, the mana's)
    bool gold = false;           // its frame is gold: upgraded (a keeper spell researched a second time)
    std::uint32_t glow = 0;      // what glows in its frame while the hand holds it (HudStyle.h ink::glow*), 0 none
    std::string title;
    std::int32_t cost = 0;
    bool mana = false;           // the cost is mana, not gold
    std::int32_t stock = -1;     // crates ready (doors, traps), -1 not counted
    float recharge = 0;          // 0..1 of its recharge still to go
    float making = -1;           // a door or trap the workshops are on now: 0..1 of it made (the keeper's
                                 // manufacture points towards its first order), -1 not being made
    std::int32_t ordered = 0;    // how many of it are ordered and not yet made
    float upgrading = -1;        // a keeper spell the libraries are researching again: 0..1 of it done, -1 not
    bool idle = false;           // nothing can make it now (a door or trap, and the keeper has no workshop)
    int flashType = -1, flashId = 0;  // the script's FLASH_BUTTON target it answers to
    // Counts along its foot (a creature kind: one in the Total view, else three); tapping one picks
    // up the next of `ids`.
    struct Count { std::uint32_t colour = 0; std::vector<dk2::game::EntityId> ids; };
    std::vector<Count> counts;
    // A button rather than a tool (the debug tab's): tapping it submits these to the simulation.
    std::vector<dk2::game::Command> commands;
};

struct PanelTab {
    std::string key, title;           // the title in English, used when the game's text has none
    std::uint32_t titleText = 0;      // its Text.str id (the game's language), 0 none
    std::string icon;                 // an EngineTextures name
    std::vector<std::string> items;   // selectors: "room:*", "spell:Heal", "trap:3", "creature:*"; "debug:*" (DebugTab.h)
    int flashWidget = -1;             // the script's FLASH_BUTTON widget id of the tab itself (0xF8 ..)
    // Items the selectors do not cover (a plugin's own): called after them.
    std::function<void(const PanelContext&, std::vector<PanelItem>&)> collect;

    bool has(const std::string& kind) const;  // one of its selectors is of this kind ("room", "creature")
    bool tall() const { return has("creature"); }  // creature kinds: tall portrait cards and the views
    std::uint32_t texture = 0;        // its icon once loaded
    std::uint32_t glow = 0;           // what glows in it when open, 0xRRGGBB (a mod's `glow`); 0: its kind's colour
};

// A view of a creature tab (Text 2316-2323): its icon and name.
struct PanelView { const char* icon; std::uint32_t text; const char* fallback; };
inline constexpr PanelView kCreatureViews[4] = {
    {"gui\\tabs\\t-cp-total", 2316, "Total"},
    {"gui\\tabs\\t-cp-jobs", 2318, "Jobs"},
    {"gui\\tabs\\t-cp-fights", 2320, "Combat"},
    {"gui\\tabs\\t-cp-moods", 2322, "Moods"},
};

// game.toml [hud]: what mods change of the panel.
struct HudConfig {
    struct Tab { PanelTab tab; std::string after; };
    std::vector<Tab> tabs;
    std::vector<std::string> hide, order;
    // [hud.colours]: players = [[r, g, b], ...] by player id from 1; rainbow_neutral = true
    std::vector<std::array<std::uint8_t, 3>> players;
    int rainbowNeutral = -1;  // -1 not set
};
// Reads `path`'s [hud] tables into `out` (added to what earlier files gave). A file without them is fine.
bool loadHudConfig(const std::string& path, HudConfig& out, std::string& error);

class PanelRegistry {
public:
    PanelRegistry();  // the original four: creatures, rooms, spells, workshop
    // Adds `tab` (replacing one of the same key) after the tab `after`, or last.
    void add(PanelTab tab, const std::string& after = {});
    void remove(const std::string& key);
    void order(const std::vector<std::string>& keys);  // those first, in this order; the rest keep theirs
    void apply(const HudConfig& config);
    std::vector<PanelTab>& tabs() { return tabs_; }
    const std::vector<PanelTab>& tabs() const { return tabs_; }
    // The items of `tab` now.
    void collect(const PanelTab& tab, const PanelContext& ctx, std::vector<PanelItem>& out) const;

private:
    std::vector<PanelTab> tabs_;
};

}  // namespace native_game
