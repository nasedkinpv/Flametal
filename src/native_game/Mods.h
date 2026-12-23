#pragma once
// Mods as the game finds them: a folder each, under the shipped mods/ and
// the player's Mods folder (<the player's data folder>/Mods, UserPaths.h; a
// player's mod of the same name wins). What a folder may hold is
// in mods/README.md; an optional mod.toml names and sorts it:
//
//   title = "Torchlight"
//   description = "A darker dungeon, a warmer hand light."
//   kind = "graphics"     # fix, ai, graphics, gameplay, content, maps
//   author = "..."; version = "1.0"
//   requires = ["bathhouse"]  # mods (by folder) turned on with it, before it - a map's rooms
//
// Without one the folder's name is the title and its files say the kind.
// Which mods are on, in order, is the player's settings ([mods] on).
#include <cstdint>
#include <string>
#include <vector>

namespace native_game {

enum class ModKind : std::uint8_t { Fix, Ai, Graphics, Gameplay, Content, Maps, Other };
const char* modKindName(ModKind kind);  // "graphics", ...

struct ModInfo {
    std::string name, dir;  // the folder's name (what settings and saves keep) and path
    std::string title, description, author, version;
    ModKind kind = ModKind::Other;
    bool render = false;    // render.toml: lighting, fog, effects - switches live
    bool game = false;      // game.toml: balance, AI - a new game's
    bool data = false;      // Data/ or DK2TextureCache/: original files replaced - a new game's
    bool textures = false;  // textures/<Name>.png - after a restart
    std::string problem;    // a mod.toml that could not be read
    std::vector<std::string> needs;  // mod.toml `requires`: on with it, before it

    // Changes what the simulation does: recorded in saves, on for new games only.
    bool changesGame() const { return game || data; }
};

// Every mod under `roots` (a later root's mod replaces an earlier one of the
// same name), sorted by title.
std::vector<ModInfo> scanMods(const std::vector<std::string>& roots);
const ModInfo* findMod(const std::vector<ModInfo>& mods, const std::string& name);
// `names` with each one's requirements put before it, every mod once.
std::vector<std::string> withRequired(const std::vector<ModInfo>& mods, const std::vector<std::string>& names);

// The player's mods folder (made on first use).
std::string userModsDir();

}  // namespace native_game
