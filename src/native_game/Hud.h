#pragma once
// The in-game interface: gold and mana, the dock (the minimap; tabs for creatures, rooms, keeper
// spells and the workshop - and whatever mods add - over their items), the indicators over the
// world's things, messages and cards; laid out for touch as well as the mouse, drawn with dk2_ui and
// sent to the host as DRAW_UI commands. Icons, portraits, fonts and names come from the original
// data (EngineTextures, FONT_INGAME*.bf4, Text.str); the layout and look are native (the original's
// is a fixed 2560x1920 canvas). The tabs are data (PanelModel.h), the indicators sources
// (Indicators.h), the measures and colours HudStyle.h.
#include "dk2_data/DataFiles.h"
#include "dk2_data/Definitions.h"
#include "dk2_data/Text.h"
#include "dk2_game/Simulation.h"
#include "dk2_game/World.h"
#include "dk2_ui/Ui.h"
#include "Indicators.h"
#include "PanelModel.h"

#include <cstdint>
#include <array>
#include <functional>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace native_game {

class CreatureModels;

// The Hand of Evil cursor (Data/Sprite.WAD film strips, g_interfaceCursorArr 0x68F638).
enum class Hand : std::uint8_t {
    Idle, Point, PickAxe, PickAxeTag, HoldThing, HoldGold, SpellCast, Slap, DropThing, DropGold, Possess, Count
};


class Hud {
public:
    // Text, fonts and the cursor art come from `files` (Data/Text/Default,
    // Data/Sprite.WAD; mods over the game), which must outlive the Hud.
    // Textures go through `models` (its upload stream). False with `error`
    // when the text data is unreadable.
    bool init(const dk2::data::DataFiles& files, CreatureModels& models, dk2::ui::Ui& ui, std::string& error);
    // A level by its land's name, from its briefing (Text/Default/<LEVEL>_BRIEFING.str, entry 1):
    // "Level 14 - Peachtree", "Secret Level 1 - Golf", "My Pet Dungeon 1 - Dragos"; empty for a map
    // that has none (a skirmish map).
    static std::string levelTitle(const dk2::data::DataFiles& files, const std::string& level);
    // Points a pixel of the hand's art is drawn over (what the hand holds is sized by it).
    static float handScale(const dk2::ui::Ui& ui);
    // The cursor strips from Data/Sprite.WAD; without them no cursor is drawn.
    void loadCursors();
    // A one-shot hand animation (slap, drop, cast) from `seconds`.
    void playHand(Hand h, double seconds) { oneShot_ = h; oneShotFrom_ = seconds; }

    // The level's own strings (Text/Default/<LEVEL>.str: speeches, objectives).
    void loadLevelText(const std::string& level);
    // A level's briefing (Text/Default/<LEVEL>_BRIEFING.str): the mission, the land, the main objective, the sub
    // objectives; empty for a level with none.
    static std::vector<std::string> briefing(const dk2::data::DataFiles& files, const std::string& level);
    // The Mentor's line (Speech.str) of a level won or lost, 0 none.
    std::uint16_t outcomeSpeech(bool won) const { return won ? wonSpeech_ : lostSpeech_; }
    // The level's briefing up from the start (a level entered), until its button closes it.
    void openBriefing() { briefingOpen_ = briefing_.size() != 0; }
    // Mods' Text.str strings ([text] in game.toml).
    void overrideText(const std::vector<std::pair<std::uint32_t, std::string>>& text) {
        for (const auto& [id, s] : text) text_.set(id, s);
    }
    // What the mentor says when the level is won or lost (level info +0x6409
    // slots 0 and 1, Speech.str ids).
    void setOutcomeSpeech(std::uint16_t won, std::uint16_t lost) { wonSpeech_ = won; lostSpeech_ = lost; }
    // The level script's text events (PlaySpeech, DisplayObjective,
    // DisplayTextString) become messages; an objective stays shown.
    // `voice`: the number of its line in Sounds (0: none is heard).
    void scriptEvent(const dk2::game::ScriptEvent& e, std::uint64_t tick, std::uint32_t voice = 0);
    // A message of the app's own (saved, loaded) among the script's.
    void notice(const std::string& text, std::uint64_t tick);
    void endSubtitles() { subtitles_.clear(); }
    const std::string& speechText(std::uint32_t index) const { return speech_[index]; }  // Speech.str

    // What the keeper may know of a tile (fog of war, FogOfWar::seen).
    void setSeen(std::function<bool(std::int32_t tile)> seen) { seen_ = std::move(seen); }
    // The pointing hand alone where the pointer is (the level menu's screens: a mouse over them).
    void pointer(dk2::ui::Ui& ui, double seconds);

    struct Input {
        const dk2::game::World& world;
        const dk2::game::Simulation& sim;
        const dk2::data::GameDefinitions& defs;
        dk2::game::PlayerId keeper;
        float cameraX, cameraY;       // tiles
        dk2::game::EntityId pointed;  // the creature under the pointer (hover, long press), 0 none
        Hand hand;                    // the cursor for what the pointer is over
        bool showCursor;              // a mouse: the hand follows it. Touch (decided): the hand
                                      // appears at the touch for the action and plays it
                                      // (slap, drop, cast), then goes; no resting cursor.
        double seconds;               // the animation clock
        enum class Outcome : std::uint8_t { None, Won, Lost } outcome;  // the level is over for this keeper
        std::vector<std::string> next = {};  // after a win: the levels to go on to (a branch offers several)
        bool possessing = false;  // the keeper sees through a creature's eyes: only its card and a hint
        std::int32_t hoverTile = -1;  // the tile under a mouse pointer the keeper can see, -1 none
        bool touch = false;  // some original right-click-only buttons accept a single touch
        const float* viewProj = nullptr;  // the frame's camera (column-major): where the world's indicators go
        double alpha = 1;                 // between the last tick and the next
        Indicators::Show indicators = Indicators::Show::Smart;
        bool cinema = false;  // a scripted scene under cinema bars: only its messages, and a tap ends it
        // Where the view's corners meet the ground (tiles; clockwise from the top left), for the minimap.
        std::optional<std::array<dk2::ui::Vec2, 4>> ground = {};
        std::uint32_t spokenNow = 0, spokenDone = 0;  // the voice's lines (Sounds), for the subtitles
    };
    // The panel's tabs (mods and plugins add theirs) and the world's indicators (the same).
    PanelRegistry& panelTabs() { return registry_; }
    Indicators& indicators() { return indicators_; }
    // A mod's [hud] tables: tabs, colours.
    void applyConfig(const HudConfig& config);
    // Whether the interface is worked by fingers (HudStyle.h Metrics: larger items).
    static void setFingers(bool fingers);
    // What the player asked for this frame.
    struct Action {
        bool toolPicked = false;  // then in `tool`
        bool focus = false;       // move the camera over focusX, focusY (tiles)
        float focusX = 0, focusY = 0;
        bool continueGame = false;  // the outcome panel: on to what comes next (next[choice])
        int choice = 0;
        bool retry = false;         //   or the same level again
        bool playOn = false;        //   or, won, stay in this level and play on (endless)
        dk2::game::EntityId pickUp = 0;  // the creature panel: this creature into the hand
        bool cancelCallToArms = false;   // the event bar's Call To Arms button
        int castSlot = -1;               // possessed: one of its spells (0..2) from its ability bar
        bool strike = false, leaveBody = false;  // possessed: its blow; out of the body
        bool skipCinema = false;                 // a tap during a scripted scene: its bars away
        bool jailBreak = false;                  // possessed: the prison ahead opened (NUM 0)
        std::vector<dk2::game::Command> commands;  // a button's (PanelItem::commands), for the simulation
    };
    // A player message for the event bar (0x4C4600 / 0x423BD0): its id, text, icon (0 info, 1 creature,
    // 2 fight), lifetime in seconds, where it is (a tile, -1 nowhere).
    void message(const dk2::game::World::Notice& notice, const dk2::game::PlayerMessageRule& rule,
                 const std::string& text, std::uint64_t tick);
    void beginBattleCue(double seconds);
    std::function<void(const char* category, std::uint16_t event)> uiSound;  // the interface's sounds
    // Lays out and draws this frame's interface.
    Action frame(dk2::ui::Ui& ui, const Input& in, Tool& tool);

    // The minimap's TEXTURE_UPDATE when it was redrawn since the last call
    // (else empty); it goes in the world stream, before the interface uses it.
    std::vector<std::uint8_t> takeTextureCommands() { return std::exchange(minimapCommand_, {}); }

private:
    void collect(const Input& in);
    void panel(dk2::ui::Ui& ui, const Input& in, Tool& tool, const dk2::game::Player* player, Action& action);
    void drawMinimap(const Input& in);
    void minimap(dk2::ui::Ui& ui, const Input& in, dk2::ui::Rect r, Action& action);
    void messages(dk2::ui::Ui& ui, const Input& in);
    void subtitle(dk2::ui::Ui& ui, const Input& in);
    void heldTag(dk2::ui::Ui& ui, const Input& in);  // what the hand holds, beside it
    void creatureCard(dk2::ui::Ui& ui, const Input& in);
    void possessionBar(dk2::ui::Ui& ui, const Input& in, Action& action);  // the possessed creature's abilities
    void tileCard(dk2::ui::Ui& ui, const Input& in);  // the room's or the ground's line, its values filled in
    void objectives(dk2::ui::Ui& ui);
    void playerInfo(dk2::ui::Ui& ui, const Input& in);
    void cursor(dk2::ui::Ui& ui, const Input& in);
    void drawHand(dk2::ui::Ui& ui, Hand hand, int frame);
    void outcome(dk2::ui::Ui& ui, const Input& in, Action& action);

    CreatureModels* models_ = nullptr;
    const dk2::data::DataFiles* files_ = nullptr;
    std::string text(const std::string& file) const { return files_->path("Data/Text/Default/" + file); }
    dk2::data::StringTable text_, levelText_, speech_;
    std::uint16_t wonSpeech_ = 0, lostSpeech_ = 0;
    struct Message { std::string text; std::uint64_t until = 0; };
    std::vector<Message> messages_;
    struct Subtitle { std::string text; std::uint32_t voice = 0; double from = -1; };
    std::vector<Subtitle> subtitles_;  // the level's spoken lines, in their order
    float dockTop_ = 0;                // the panel's upper edge, last frame
    std::string objective_;
    dk2::data::StringTable briefing_;  // <LEVEL>_BRIEFING.str: title, land, objective, hints
    bool briefingOpen_ = false, infoOpen_ = false;
    std::uint32_t objectiveIcon_ = 0;
    // tips: per frame, where a pointing or digging hand's finger or pick ends (art pixels); empty: hotX/hotY.
    // texels: the texture's size (the art's enlarged, or a mod's finer art); width, height and the hot spot stay in the art's 640x480 pixels.
    struct Cursor { std::uint32_t texture = 0; int frames = 1, width = 0, height = 0, hotX = 0, hotY = 0, fps = 1; std::vector<std::pair<float, float>> tips; int texelsW = 0, texelsH = 0; };
    Cursor cursors_[int(Hand::Count)] = {};
    Hand oneShot_ = Hand::Count;
    double oneShotFrom_ = 0;
    std::function<bool(std::int32_t)> seen_;
    // The dock: its tabs (PanelModel.h), the one open and its items this frame.
    PanelRegistry registry_;
    Indicators indicators_;
    std::string tab_ = "rooms";
    std::vector<PanelItem> items_;
    std::uint32_t goldIcon_ = 0, manaIcon_ = 0;
    // A number in the game's own digits (gui\icons\i-0 .. i-9, i-colon, i--: silver, their shadow drawn in;
    // 0x415650 draws its gold and mana with them, coloured), `height` points tall, each 0.7 of that on from
    // the last; in the interface's letters where the game's data has none.
    std::uint32_t digitIcons_[12] = {};
    float digits(dk2::ui::Ui& ui, dk2::ui::Vec2 at, const std::string& number, float height, std::uint32_t colour);
    static float digitsWidth(const std::string& number, float height) { return float(number.size()) * height * kDigitStep; }
    static constexpr float kDigitStep = 0.7f;  // (the original steps 5/6: its numbers stand right-aligned in a field; ours read as one number)
    std::uint32_t viewSwitch_ = 0, sellIcon_ = 0;  // gui\tabs\t-creature_panel: the creature tab's four views' signs
    // The event bar (0x423BD0, 0x423F50, 0x424220, 0x4129E0): the keeper's messages as icons right of
    // the panel, oldest first, up to 8; each slides in, blinks until read, shows its text when
    // tapped (with a goto when it has a place), goes on a secondary tap or at its time (at most 50 s).
    // Before them the battle button (a battle with the keeper's creatures: a tap zooms to the next,
    // 0x505250) and the Call To Arms button (tap: down; secondary: zoom to the banner).
    struct Event {
        std::uint8_t id = 0;
        std::uint16_t subject = 0;
        std::string text;
        int icon = 0;
        std::int32_t tile = -1;
        std::uint64_t until = 0, serial = 0;
        double born = -1;  // the animation clock when first drawn
        bool read = false, landed = false;
    };
    std::vector<Event> events_;
    std::uint64_t eventSerial_ = 0, openEvent_ = 0;  // the serial whose text is open, 0 none
    int battleCursor_ = -1;
    double battleCueAt_ = -1.0;
    std::uint32_t battleSparkle_ = 0;
    dk2::game::EntityId alarmCursor_ = 0;
    std::uint32_t eventIcons_[3][3] = {}, gotoIcon_ = 0, exitIcon_ = 0, fightIcons_[4] = {}, ctaIcons_[2] = {}, alarmIcons_[4] = {};
    void eventBar(dk2::ui::Ui& ui, const Input& in, const dk2::ui::Rect& panel, Action& action);
    std::vector<std::uint8_t> minimapPixels_, minimapCommand_;
    std::uint64_t minimapTick_ = ~0ull;
    std::size_t creatureCursor_ = 0;  // the creatures tab cycles through each type's creatures
    // The creature panel's views (Text 2316-2323): the total, or three counts a species - idle /
    // working / other, fighting / guarding / not fighting, happy / unhappy / angry. A count taken
    // picks the next such creature up (Text 2309).
    int view_ = 0;  // kCreatureViews
    // The script's flashing button (FLASH_BUTTON, one slot, world +0x7291): type 0 a widget (0xF8-0xFB the
    // tabs, 0xFF sell, 0xF3 gold, 0xF2 mana), 1 room, 2 creature, 3 door, 4 trap, 5 keeper spell; until
    // its seconds (0: until turned off) or the flashed item is picked.
    struct Flash { int type = -1, id = 0; std::uint64_t until = 0; } flash_;
};

// The draw list as DK2M_COMMAND_DRAW_UI commands.
void writeUi(const dk2::ui::DrawList& list, std::vector<std::uint8_t>& out, std::uint32_t& commands);
const dk2::game::Trap* nextActiveAlarm(const dk2::game::World& world, const dk2::game::Balance& balance,
                                      dk2::game::PlayerId keeper, dk2::game::EntityId after);
std::pair<std::int64_t, std::int64_t> roomCardCapacity(const dk2::game::World& world, const dk2::game::Balance& balance,
                                                     const dk2::game::TerrainRules& rules, const dk2::data::Definition& def,
                                                     std::int32_t roomIndex);
std::pair<std::int32_t, std::int32_t> levelSpecials(const dk2::game::World& world, const dk2::game::Player& keeper);

}  // namespace native_game
