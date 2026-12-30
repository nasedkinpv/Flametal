#pragma once
// The level menu: the original's levels by kind (the campaign, its secret
// levels, My Pet Dungeon, skirmish maps, custom maps) - the kinds down the
// left under the game's logo, the chosen kind's levels in a scrolling list
// beside them, the pointed level's shot - and, for skirmish, the computer
// keepers' difficulty. Drawn with dk2_ui over the front end's own backdrop
// (Data/FrontEnd.WAD, through Ui::needPictures); the app plays what it returns.
// NATIVE POLICY: our own menu until the original's front end is ported.
#include "dk2_ui/Ui.h"

#include <functional>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace dk2::ui { struct Theme; }

namespace native_game {

class Menu {
public:
    // levels: the <name>.kwd level files (game and mods); title: what to show for one
    // (the level's own title text, else its name).
    // open/won: the campaign's progress (locked levels cannot be picked).
    Menu(std::vector<std::string> levels, std::function<std::string(const std::string&)> title,
         std::function<bool(const std::string&)> open = {}, std::function<bool(const std::string&)> won = {});

    struct Choice {
        std::string level;
        bool skirmish = false;  // every other keeper is a computer, the last side standing wins
        int aiLevel = 1;        // ComputerKeeperPresets.h AiLevel
        // Skirmish set-up: each computer keeper's difficulty (player, AiLevel), teams ("3+4,5+6"),
        // starting gold (0 the map's), seed (0 any).
        std::vector<std::pair<int, int>> aiLevels;
        std::string teams;
        std::vector<std::pair<int, std::string>> factions;  // (player, faction) of those not the plain keeper
        std::int32_t startGold = 0;
        std::uint64_t seed = 0;
        std::string save;  // a saved game's file to load instead of a level
        // A game for two over the network (NetGame.h): host this skirmish and wait for the other player,
        // or join the game at this address ("HOST" or "HOST:PORT"; `level` is then the host's to say).
        bool netHost = false;
        std::string netJoin;
        bool briefed = false;  // its briefing was shown
    };
    // The original's Mission Briefing, over the hall: a level's texts (Hud::briefing; empty: it has none and starts
    // at once), and the Mentor reading it: begun once it is shown, silenced when it is left either way.
    std::function<std::vector<std::string>(const std::string& level)> briefing;
    std::function<void(const std::string& level, bool on)> narrate;
    std::string briefingTitle = "Mission Briefing", mainObjective = "Main Objective", subObjective = "Sub Objective";  // (the game's own words)
    std::function<bool()> flying;  // the hall's camera is on its way: the briefing waits for it
    bool briefingOpen() const { return briefing_.has_value(); }
    // The keepers of a level (players 3 on), by name; the skirmish set-up has a row each.
    std::function<std::vector<std::string>(const std::string&)> keepers;
    // A map's size, tiles.
    std::function<std::pair<int, int>(const std::string&)> mapSize;
    // The game's own words for the skirmish screen (Text.str), by number; the plain one where it has none.
    std::function<std::string(std::uint32_t id, const char* plain)> word;
    // The sides the enabled mods offer ([factions.<name>]: name, title); with none, no choice of side.
    std::function<std::vector<std::pair<std::string, std::string>>()> factions;
    // The menu's art into `ui`, once - the backdrop, the logo, every level's shot (frame() does it;
    // a screen opened over the menu before its first frame wants the backdrop too).
    void loadArt(dk2::ui::Ui& ui);
    // One frame of the menu; a choice once the player picks a level.
    std::optional<Choice> frame(dk2::ui::Ui& ui);
    // Drawn over the 3D front end's hall: no backdrop of its own, the panel let the hall through.
    bool overScene = false;
    // A game for two being arranged: while this is not empty the menu shows it alone, with a button to
    // give up (netCancelled is then set) - "Waiting for the other player ...", or why a game was not joined.
    std::string netStatus;
    bool netCancelled = false;
    // A second button on that screen when not empty ("Start with 2 players"); netActed once it is pressed.
    std::string netAction;
    bool netActed = false;
    // The address in "Join a game": the app puts the last one joined here and keeps what is joined.
    std::string joinAddress;
    // The Load screen was opened to host the saved game picked for two ("Host a saved game"), not to play it alone.
    bool loadForTwo = false;
    // Over the hall: where a level stands on the campaign's map, on the screen (false: not on it) -
    // the levels are then picked on the map itself, the list beside it on a button.
    std::function<bool(const std::string& level, dk2::ui::Vec2& at)> mapSpot;
    // ... and the level whose land is under a point of the screen (lower case; empty: none): the land itself is pressed.
    std::function<std::string(dk2::ui::Vec2 at)> mapLand;
    // The hall's main menu: the kinds alone, no levels beside them (Esc from any of them; a kind picked leaves it).
    bool home() const { return overScene && home_; }
    // Back from a campaign level: the hall opens at its map, not at the main menu.
    void toMap() { tab_ = Kind::Campaign; home_ = false; }
    // The land on the map under the pointer that may be played (lower case; empty: none): it stands raised.
    const std::string& pointed() const { return pointed_; }
    // The kind of level shown: 0 campaign, 1 secret, 2 My Pet Dungeon, 3 skirmish, 4 custom maps.
    int kind() const { return int(tab_); }
    // The Options button under the list (none when empty).
    std::function<void()> onOptions;
    // The button to the movies seen, in the game's own words (none when empty), and the pictures its screen shows.
    std::function<void()> onMovies;
    std::string moviesTitle = "View Movies";
    std::vector<std::string> moviePictures;
    // The Load button beside it (none when empty).
    std::function<void()> onLoad;
    // The Quit button under them (none when empty: a page in a browser has nowhere to quit to).
    std::function<void()> onQuit;
    // Opens on a kind by name - campaign, secret, pet, skirmish, custom - or on a map's skirmish
    // set-up (captures, checks); false when there is no such kind or map.
    bool showKind(const std::string& name);
    bool showSetup(const std::string& level);
    void showJoin() { joinOpen_ = true; }

private:
    enum class Kind : std::uint8_t { Campaign, Secret, PetDungeon, Skirmish, Custom, Count };
    static Kind kindOf(const std::string& level);

    std::vector<std::string> levels_[int(Kind::Count)];
    std::map<std::string, std::string> titles_;
    // A level's row: its number in its set ("11a"; none on a skirmish map), its name, its shot (a front-end picture).
    struct Entry { std::string number, name, shot; };
    std::map<std::string, Entry> entries_;
    std::string shown_;  // the level whose shot is up: the last one pointed at
    bool artLoaded_ = false;
    // The parts every screen of the menu shares: the backdrop, and the panel's place on it.
    void backdrop(dk2::ui::Ui& ui);
    std::optional<Choice> brief(std::optional<Choice> chosen);  // a level picked: its briefing first, where there is one
    std::optional<Choice> missionBriefing(dk2::ui::Ui& ui);
    std::optional<Choice> briefing_;       // the level whose briefing is up
    std::vector<std::string> briefingText_;
    bool narrating_ = false;
    std::optional<Choice> map(dk2::ui::Ui& ui, const dk2::ui::Theme& t, dk2::ui::Rect area);
    std::optional<Choice> list(dk2::ui::Ui& ui, dk2::ui::Rect view, float text, float rowHeight);
    std::function<bool(const std::string&)> open_, won_;
    bool home_ = true;  // the hall opens at its main menu
    std::string pointed_;
    bool listOpen_ = false;  // the campaign's list beside the hall's map (folded at first: it covers the map's right side)
    Kind tab_ = Kind::Campaign;  // the lists' scroll is the Ui's (ScrollView, by tab)
    int aiLevel_ = 1;
    // The skirmish set-up open for a map: a difficulty and a team a keeper (0 is the player).
    std::optional<Choice> setup(dk2::ui::Ui& ui);
    Choice setupChoice(bool host) const;
    // Over the hall, as the original has it: the players' table, the map's name and picture, its words; and the choice of a map.
    std::optional<Choice> lobby(dk2::ui::Ui& ui);
    void mapChooser(dk2::ui::Ui& ui);
    void mapCard(dk2::ui::Ui& ui, dk2::ui::Rect r, float y, const std::string& level, float& foot);
    struct MapFacts { int players = 0, width = 0, height = 0; };
    const MapFacts& facts(const std::string& level);
    std::map<std::string, MapFacts> facts_;
    std::string choosing_;  // the map picked in the chooser, not yet taken; empty: the chooser is shut
    std::string lastMap_;   // the map set up last, there again the next time
    bool settingsOpen_ = false;
    void openSetup(const std::string& level);
    std::string setupLevel_;
    std::vector<std::string> setupKeepers_;
    std::vector<int> setupAi_, setupTeam_, setupFaction_;
    std::vector<std::pair<std::string, std::string>> setupFactions_;
    int setupGold_ = 0, setupSeed_ = 0;
    // Joining a game: the address being put in, on the screen's own keys (no keyboard needed).
    std::optional<Choice> join(dk2::ui::Ui& ui);
    bool joinOpen_ = false;
};

}  // namespace native_game
