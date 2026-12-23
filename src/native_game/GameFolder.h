#pragma once
// The player's copy of Dungeon Keeper 2: what makes a folder one, where installs usually are, and
// the one the player chose (settings.toml [paths] game). The shells ask with their own dialogs
// when none is found (mac_main.mm, ios_main.mm, sdl_main.cpp); the game's files are only read.
#include <string>
#include <vector>

namespace native_game {

// The game's folder for `dir` - `dir` itself, its Data folder's parent, or a "Dungeon Keeper 2"
// (or "Dungeon Keeper II") inside it - when it holds the game's data; empty if not.
std::string gameFolderAt(const std::string& dir);

// Where installs usually are on this system (GOG, Steam, Wine prefixes, CrossOver, ~/Games ...).
std::vector<std::string> usualGameFolders();

// The remembered folder if it still holds the game, else the first usual one found; empty: ask.
std::string findGameFolder(const std::string& settingsPath);

// Remembers `folder` in the settings file (other settings kept); false with `error`.
bool rememberGameFolder(const std::string& settingsPath, const std::string& folder, std::string& error);

}  // namespace native_game
