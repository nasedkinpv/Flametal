#pragma once
// Where the original's files are read from: the game folder, with mods laid
// over it. A mod holds files at the game's own relative paths (for example
// Data/editor/Creatures.kwd, Data/editor/maps/MyLevelMap.kld,
// Data/Text/Default/Text.str, Data/Meshes/Imp.kmf); the last mod that has a
// file wins, else the game's own is read. The formats stay the original's.
//
// Portable: no globals; the caller owns one and passes it to the loaders.
#include <cctype>
#include <cstdint>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

namespace dk2::data {

// A whole file's bytes (empty when it cannot be read).
inline std::vector<std::uint8_t> readAll(const std::string& path) {
    std::ifstream f(path, std::ios::binary);
    return std::vector<std::uint8_t>((std::istreambuf_iterator<char>(f)), {});
}

// ASCII lower case: the original's names are matched without case.
inline std::string lower(std::string s) {
    for (char& c : s) c = char(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

// `relative` under `root` in the case its letters have on disk (the game's names are Windows', any
// case; Linux and iPadOS tell "Level1Map.kld" and "level1Map.kld" apart); root/relative if none.
std::string findFile(const std::string& root, const std::string& relative);

class DataFiles {
public:
    explicit DataFiles(std::string gameDir = {}) : game_(std::move(gameDir)) {}
    void addMod(std::string modDir) { mods_.push_back(std::move(modDir)); }
    void setMods(std::vector<std::string> modDirs) { mods_ = std::move(modDirs); }  // in order, the last wins
    // A folder that stands for one game directory, over the game and the
    // mods: the player's maps folder for "Data/editor/maps" (drop a map's
    // files in, take them out again).
    void addFolder(std::string relativeDir, std::string dir) { folders_.push_back({std::move(relativeDir), std::move(dir)}); }

    // The file to read for `relative` (a game-relative path like
    // "Data/editor/Rooms.kwd"): the last mod's that exists, else the game's.
    std::string path(const std::string& relative) const;
    // Whether a mod (not the game) provides `relative`.
    bool modded(const std::string& relative) const;
    // File names in `relativeDir` across the game and every mod, sorted, each once.
    std::vector<std::string> list(const std::string& relativeDir) const;
    const std::string& gameDir() const { return game_; }

private:
    std::string game_;
    std::vector<std::string> mods_;
    std::vector<std::pair<std::string, std::string>> folders_;  // game-relative directory -> a folder standing for it
};

}  // namespace dk2::data
