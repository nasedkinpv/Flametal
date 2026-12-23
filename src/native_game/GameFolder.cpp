#include "GameFolder.h"
#include "Settings.h"
#include "UserPaths.h"

#include "dk2_data/DataFiles.h"

#include <cstdlib>
#include <filesystem>

namespace native_game {
namespace fs = std::filesystem;

namespace {
bool holdsGame(const fs::path& dir) {
    std::error_code ec;
    return fs::is_regular_file(dk2::data::findFile(dir.string(), "Data/editor/Rooms.kwd"), ec);
}
std::string env(const char* name) {
    const char* v = std::getenv(name);
    return v != nullptr ? v : "";
}
}  // namespace

std::string gameFolderAt(const std::string& dir) {
    if (dir.empty()) return {};
    const fs::path p = fs::path(dir).lexically_normal();
    if (holdsGame(p)) return p.string();
    if (holdsGame(p.parent_path())) return p.parent_path().string();  // its Data (or another folder of it) picked
    for (const char* name : {"Dungeon Keeper 2", "Dungeon Keeper II"})
        if (holdsGame(p / name)) return (p / name).string();
    return {};
}

std::vector<std::string> usualGameFolders() {
    std::vector<std::string> out;
    const std::string home = env("HOME");
    const auto add = [&](const std::string& d) { if (!d.empty()) out.push_back(d); };
    const auto gogIn = [&](const std::string& driveC) {  // a Windows drive's usual installs
        add(driveC + "/GOG Games/Dungeon Keeper 2");
        add(driveC + "/Program Files (x86)/GOG Galaxy/Games/Dungeon Keeper 2");
        add(driveC + "/Program Files (x86)/Steam/steamapps/common/Dungeon Keeper 2");
        add(driveC + "/Program Files (x86)/Origin Games/Dungeon Keeper 2");
        add(driveC + "/Program Files (x86)/Bullfrog/Dungeon Keeper II");
    };
    add(userDataDir() + "/Dungeon Keeper 2");  // beside the player's own files
#if defined(_WIN32)
    for (const std::string drive : {"C:", "D:", "E:"}) gogIn(drive);
    (void)home;
#else
    add(home + "/Games/Dungeon Keeper 2");
    add(home + "/GOG Games/Dungeon Keeper 2");  // GOG's Linux installer, Minigalaxy
    add(home + "/Games/Heroic/Dungeon Keeper 2");
    add(userDataDir() + "/prefix/drive_c/GOG Games/Dungeon Keeper 2");
    gogIn(home + "/.wine/drive_c");
#if defined(__APPLE__)
    add(home + "/Library/Application Support/Steam/steamapps/common/Dungeon Keeper 2");
    std::error_code ec;  // CrossOver's bottles, each a Windows drive
    for (const auto& bottle : fs::directory_iterator(home + "/Library/Application Support/CrossOver/Bottles", ec))
        gogIn((bottle.path() / "drive_c").string());
#else
    const std::string data = env("XDG_DATA_HOME").empty() ? home + "/.local/share" : env("XDG_DATA_HOME");
    add(data + "/Steam/steamapps/common/Dungeon Keeper 2");  // Steam with Proton
    add(home + "/.steam/steam/steamapps/common/Dungeon Keeper 2");
    add(home + "/.var/app/com.valvesoftware.Steam/data/Steam/steamapps/common/Dungeon Keeper 2");  // Flatpak Steam
    gogIn(home + "/Games/dungeon-keeper-2/drive_c");  // Lutris
#endif
#endif
    return out;
}

std::string findGameFolder(const std::string& settingsPath) {
    Settings s;
    std::string error;
    if (!settingsPath.empty() && s.load(settingsPath, error)) {
        const std::string remembered = gameFolderAt(s.gameFolder);
        if (!remembered.empty()) return remembered;
    }
    for (const std::string& d : usualGameFolders())
        if (holdsGame(d)) return d;
    return {};
}

bool rememberGameFolder(const std::string& settingsPath, const std::string& folder, std::string& error) {
    if (settingsPath.empty()) return true;
    Settings s;
    if (!s.load(settingsPath, error)) return false;
    s.gameFolder = folder;
    return s.save(settingsPath, error);
}

}  // namespace native_game
