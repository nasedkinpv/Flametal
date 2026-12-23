#pragma once
// A level and its setup, simulation snapshot, then the replay command log.
// Version 1 files have only the log and must be replayed when loaded.
#include "dk2_game/Simulation.h"

#include <cstdint>
#include <string>
#include <vector>

namespace native_game {

struct SaveGame {
    std::string level;
    std::vector<std::string> setup;  // the app's start options for the level, as it wrote them
    std::uint64_t tick = 0;          // where it was saved
    std::vector<dk2::game::Simulation::LoggedCommand> commands;
    std::uint32_t simulationVersion = dk2::game::kSimulationVersion;
    std::string snapshot;
    // How the player was looking (not the game's state: no simulation version for it): "camera x y height
    // yaw" - a reader that knows no such line skips it, a save without it starts the view as a new game's.
    std::vector<std::string> view;

    bool write(const std::string& path, std::string& error) const;
    bool read(const std::string& path, std::string& error, bool headerOnly = false);
    bool versionMismatch() const { return simulationVersion != dk2::game::kSimulationVersion; }
};

// The player's files: <the player's data folder (UserPaths.h)>/native-saves/<file>.
std::string userPath(const std::string& file);
// The player's maps: <the player's data folder>/Maps - a
// map's files (<Name>Map.kld, ...Players.kld, <Name>.kwd and the rest) put in
// there show in the menu like the game's own.
std::string userMapsDir();
// A save by name: userPath(<name>.dk2save).
inline std::string savePath(const std::string& name) { return userPath(name + ".dk2save"); }

}  // namespace native_game
