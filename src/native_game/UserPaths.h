#pragma once
// Where the player's own files live (settings, saves, mods, maps, the HD pack): one folder,
// "Dungeon Keeper II", where each system keeps an application's data.
//   macOS, iPadOS: ~/Library/Application Support (on iPadOS the app's own container)
//   Linux:         $XDG_DATA_HOME, else ~/.local/share
//   Windows:       %APPDATA%
#include <cstdlib>
#include <string>

namespace native_game {

inline std::string userDataDir() {
#if defined(_WIN32)
    const char* base = std::getenv("APPDATA");
    return std::string(base ? base : ".") + "\\Dungeon Keeper II";
#elif defined(__APPLE__)
    const char* home = std::getenv("HOME");
    return std::string(home ? home : ".") + "/Library/Application Support/Dungeon Keeper II";
#else
    const char* data = std::getenv("XDG_DATA_HOME");
    if (data != nullptr && *data != '\0') return std::string(data) + "/Dungeon Keeper II";
    const char* home = std::getenv("HOME");
    return std::string(home ? home : ".") + "/.local/share/Dungeon Keeper II";
#endif
}

}  // namespace native_game
