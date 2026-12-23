#pragma once
// The pause menu and its screens (dk2_ui ScreenStack): Resume, Save, Load,
// Restart, Quit to the menu, Quit. They know nothing of the session: what
// they ask for goes through GameActions, which GameSession fills in.
#include "dk2_ui/Screens.h"

#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace native_game::ui {

// A save on disk, as the Load list shows it.
struct SaveEntry {
    std::string path, name, level;
    std::string when;          // its file's time, "2026-11-16 14:03"
    double gameMinutes = 0;    // where it was saved
    bool differentRules = false;
    bool legacyReplay = false;
};

struct GameActions {
    std::function<bool(std::string& error)> save;               // a new save of the game as it stands
    std::function<std::vector<SaveEntry>()> saves;               // newest first
    std::function<void(const std::string& path)> load;           // ends this game for that one
    std::function<bool(const std::string& path)> remove;
    std::function<void()> restart, quitToMenu, quit;
    std::function<std::unique_ptr<dk2::ui::Screen>()> options;  // the Options screens; empty: none
    bool canQuitToMenu = true;
};

// The menu Esc opens over a paused game.
std::unique_ptr<dk2::ui::Screen> pauseMenu(GameActions actions);
// The saved games to load (the level menu's; actions.saves, load, remove).
std::unique_ptr<dk2::ui::Screen> loadScreen(GameActions actions);

}  // namespace native_game::ui
