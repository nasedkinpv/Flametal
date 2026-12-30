#pragma once
// The player's settings: one list of what can be set (SettingSpec: key, its
// words, its kind and range, when it takes effect) is the single source for
// the file (settings.toml in the player's folder), the Options screens and
// the code that applies them. A value is a float whatever its kind (a
// toggle 0/1, a choice its index).
//
//   Settings s;  s.load(path, error);           // defaults where the file is silent
//   s.get("graphics.bloom") ... s.set(...); s.save(path, error);
#include <cstdint>
#include <map>
#include <string>
#include <vector>

namespace native_game {

struct SettingSpec {
    std::string key;        // "graphics.bloom": the file's [graphics] bloom
    std::string label, help;
    enum class Kind : std::uint8_t { Toggle, Number, Choice } kind = Kind::Toggle;
    float min = 0, max = 1, step = 0, fallback = 0;
    std::vector<std::string> options;  // Choice: the words; the value is the index
    std::vector<float> values;         // Choice: what each index stands for (empty: the index itself)
    bool percent = false;              // Number: shown as a percentage (one that ends at 1 always is)
    // When a change shows: at once, from the next level, after a restart.
    enum class Takes : std::uint8_t { Now, NextLevel, Restart } takes = Takes::Now;
    std::string group() const { return key.substr(0, key.find('.')); }
};

// Every setting there is, in the order the screens show them.
const std::vector<SettingSpec>& settingSpecs();
const SettingSpec* findSetting(const std::string& key);

class Settings {
public:
    Settings();  // every setting at its fallback
    float get(const std::string& key) const;
    bool on(const std::string& key) const { return get(key) != 0; }
    // A Choice's meaning (values[index]), else the value itself.
    float meaning(const std::string& key) const;
    // Clamped and snapped to its spec; false for an unknown key or no change.
    bool set(const std::string& key, float value);
    void reset(const std::string& group);  // a group back to its fallbacks

    // The player's file: <the player's data folder (UserPaths.h)>/settings.toml.
    static std::string defaultPath();
    // A missing file is no error (fallbacks stay); unknown keys are ignored.
    bool load(const std::string& path, std::string& error);
    bool save(const std::string& path, std::string& error) const;

    // The mods that are on, in the order they apply (later wins): the
    // file's [mods] on = ["torchlight", ...]. Names of Mods.h's catalog.
    std::vector<std::string> mods;
    // The player's copy of the game ([paths] game; GameFolder.h); empty: not chosen.
    std::string gameFolder;

private:
    std::map<std::string, float> values_;
};

}  // namespace native_game
