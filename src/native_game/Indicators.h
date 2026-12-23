#pragma once
// Indicators: what floats over the things of the world. The original's is the "flower"
// (MyMoodRender 0x594FA0-0x5973F0): a ring of six petals for health round a ball that tells a
// creature's level, mood or work, all in its side's colour - over creatures, doors and traps. Here
// they are drawn in the interface's layer at the point of the screen the thing is seen at, so they
// stay sharp and readable at any zoom.
//
// Built to grow: an Indicator is plain data (where, whose, a ring, a ball, badges), and anything may
// supply them - `addSource` takes a function that looks at the world and appends its own (objectives,
// a mod's quest markers). Creatures and defences are only the first two sources.
#include "dk2_data/Definitions.h"
#include "dk2_game/Simulation.h"
#include "dk2_game/World.h"
#include "dk2_ui/Ui.h"

#include <algorithm>
#include <cstdint>
#include <functional>
#include <string>
#include <unordered_map>
#include <vector>

namespace native_game {

class CreatureModels;

struct Indicator {
    float x = 0, y = 0;                  // world, tiles
    float z = -1;                        // the wire's height: the floor -1, up negative
    dk2::game::PlayerId owner = 0;       // whose colour
    dk2::game::PlayerId alternate = 0;   // another side's colour every other beat (a turncoat's own), 0 none
    bool shimmer = true;                 // the neutral side's runs through every side's colour (creatures; not doors)
    bool pulse = false;                  // its colour beats (badly hurt, or just hit or healed)
    bool closeOnly = false;              // nothing to report: it shows only when the view is close, fading in
    float health = -1;                   // 0..1: the ring's petals; below 0 no ring
    bool dying = false;                  // the ring's last petal whatever its health
    std::uint32_t ball = 0;              // the centre's picture, 0 none
    float fill = -1;                     // 0..1: that much of the ball clockwise from the top is bright, the rest
                                         // half as bright (a level ball fills with experience); below 0 all bright
    std::uint32_t overlay = 0;           // a picture over it all, twice its size (the script's objective mark)
    std::vector<std::uint32_t> badges;   // small pictures to its right (a mod's; a mark)
    float scale = 1;
    dk2::game::EntityId id = 0;          // what it belongs to, 0 nothing in particular
};

class Indicators {
public:
    // Which show theirs: none; as the original does (0x48E830: enemies, the fighting, the unhappy,
    // the badly hurt, and for a moment what is pointed at, hit or healed) - and, ours, the keeper's
    // other creatures once the view is close; all.
    enum class Show : std::uint8_t { Off, Smart, Always };
    struct Context {
        const dk2::game::World& world;
        const dk2::game::Simulation& sim;
        const dk2::data::GameDefinitions& defs;
        dk2::game::PlayerId keeper;
        dk2::game::EntityId pointed;      // the creature under the pointer, 0 none
        std::int32_t pointedTile;         // the tile under it (a door, a trap), -1 none
        double seconds;                   // the animation clock
        double alpha;                     // between the last tick and the next (creatures' positions)
        const std::function<bool(std::int32_t tile)>* seen;  // fog of war, null: all seen
        Show show;
        bool aimed = false;               // through a creature's eyes: only what the middle of the screen is on
    };
    using Source = std::function<void(const Indicators&, const Context&, std::vector<Indicator>&)>;

    Indicators();                       // with the creatures' and defences' sources
    void init(CreatureModels& models);  // the original art
    // Adds (or, by the same key, replaces) a source; an empty function removes it.
    void addSource(const std::string& key, Source source);
    // The level script's SHOW_HEALTH_FLOWER (0x49AF08): this thing's shows until `tick`.
    void force(dk2::game::EntityId id, std::uint64_t untilTick) { forced_[id] = untilTick; }
    // What every source has to show now.
    const std::vector<Indicator>& collect(const Context& ctx);
    // Collects and draws them, the nearest on top. `viewProj`: the frame's camera (column-major),
    // null draws nothing.
    void draw(dk2::ui::Ui& ui, const Context& ctx, const float* viewProj);
    // Which ring a health shows (0x596EB0): H-00 all six petals .. H-04 two, the dying's H-05 one.
    static int ringFrame(float health, bool dying) { return dying ? 5 : std::clamp(4 - int(std::max(health, 0.0f) * 4.0f), 0, 4); }

    // For sources. The original pictures: a level's ball (1..10), a mood's (0 happy, 1 sad, 2 angry),
    // one by name ("SJ-Dig", "ST-Fear", "Imprison"; 0 when the game has none of that name), any
    // EngineTextures picture.
    std::uint32_t levelBall(int level) const { return levels_[std::size_t(std::clamp(level, 1, 10) - 1)]; }
    std::uint32_t moodBall(int mood) const { return moods_[std::size_t(std::clamp(mood, 0, 2))]; }
    std::uint32_t picture(const std::string& name) const;
    std::uint32_t texture(const std::string& name) const;
    // A thing's indicator comes up for three quarters of a second when it is pointed at or its health
    // changes (thing +0x38; 0x43B7F1, 0x4B3267): true while it is up, `flash` while a change's is.
    bool touched(const Context& ctx, dk2::game::EntityId id, std::int32_t health, bool pointed, bool& flash) const;

private:
    void creatures(const Context& ctx, std::vector<Indicator>& out) const;
    void defences(const Context& ctx, std::vector<Indicator>& out) const;
    CreatureModels* models_ = nullptr;
    std::uint32_t petals_[6] = {}, levels_[10] = {}, moods_[3] = {};
    std::vector<std::pair<std::string, Source>> sources_;
    std::vector<Indicator> frame_;
    struct Memory { std::int32_t health = 0; double shownUntil = 0, flashUntil = 0; };
    mutable std::unordered_map<dk2::game::EntityId, Memory> memory_;
    std::unordered_map<dk2::game::EntityId, std::uint64_t> forced_;
};

}  // namespace native_game
