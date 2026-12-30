#include "Settings.h"
#include "UserPaths.h"

#include "toml.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>

namespace native_game {

namespace {
using K = SettingSpec::Kind;
using T = SettingSpec::Takes;

SettingSpec toggle(std::string key, std::string label, bool on, T takes, std::string help = {}) {
    SettingSpec s;
    s.key = std::move(key); s.label = std::move(label); s.help = std::move(help);
    s.kind = K::Toggle; s.fallback = on ? 1 : 0; s.takes = takes;
    return s;
}
SettingSpec number(std::string key, std::string label, float min, float max, float step, float fallback, T takes, std::string help = {}) {
    SettingSpec s;
    s.key = std::move(key); s.label = std::move(label); s.help = std::move(help);
    s.kind = K::Number; s.min = min; s.max = max; s.step = step; s.fallback = fallback; s.takes = takes;
    return s;
}
SettingSpec choice(std::string key, std::string label, std::vector<std::string> options, std::vector<float> values, int fallback, T takes,
                   std::string help = {}) {
    SettingSpec s;
    s.key = std::move(key); s.label = std::move(label); s.help = std::move(help);
    s.kind = K::Choice; s.options = std::move(options); s.values = std::move(values);
    s.min = 0; s.max = float(s.options.size() - 1); s.step = 1; s.fallback = float(fallback); s.takes = takes;
    return s;
}
SettingSpec percent(SettingSpec s) {
    s.percent = true;
    return s;
}
}  // namespace

const std::vector<SettingSpec>& settingSpecs() {
    static const std::vector<SettingSpec> specs = {
        // Graphics: our own on top of the original (each can be turned off).
        toggle("graphics.bloom", "Bloom", true, T::Now, "A low glow around lava, fire and torches."),
        toggle("graphics.vsync", "Vertical sync", true, T::Now, "Off: frames as fast as the GPU draws them, above the display's rate (it may tear)."),
        toggle("graphics.rt_shadows", "Ray-traced shadows", true, T::Now, "Where the GPU can trace; off: the original's shadows."),
        number("graphics.rt_strength", "Shadow strength", 0.5f, 4, 0.25f, 2, T::Now),
        number("graphics.rt_lights", "Lights traced", 1, 8, 1, 8, T::Now, "Per pixel: fewer is faster."),
        toggle("graphics.wall_shadows", "Wall shadows", true, T::Now, "Walls and rock cast shadows where the GPU traces none."),
        number("graphics.render_scale", "Render scale", 0.5f, 2, 0.25f, 1, T::Now, "Pixels drawn per screen pixel."),
        // (Off, Auto first: the toggle it was saved as false and true, 0 and 1.)
        choice("graphics.model_lighting", "Detailed model lighting", {"Off", "Auto", "Light", "Full"}, {0, -1, 1, 2}, 1, T::Now,
               "Mods' modern models lit per pixel. Full: with their normal maps and highlights; Light: without them, faster; "
               "Off: per vertex, as the game's creatures. Auto: Full where the GPU traces rays, Light on older Apple GPUs."),
        choice("graphics.msaa", "Anti-aliasing", {"Off", "2x", "4x"}, {1, 2, 4}, 2, T::Restart),
        toggle("graphics.hd_textures", "HD textures", true, T::Restart, "The resource pack, where there is one."),
        choice("graphics.original_shadows", "Original shadows", {"Off", "Low", "Medium", "Per light"}, {0, 1, 2, 3}, 3, T::NextLevel,
               "Drawn while no ray-traced ones are."),
        // Audio.
        number("audio.volume", "Master", 0, 1, 0.05f, 1, T::Now),
        number("audio.speech", "Speech", 0, 1, 0.05f, 1, T::Now),
        number("audio.effects", "Effects", 0, 1, 0.05f, 0.8f, T::Now),
        number("audio.music", "Music", 0, 1, 0.05f, 0.35f, T::Now),
        number("audio.interface", "Interface", 0, 1, 0.05f, 0.7f, T::Now),
        // Interface.
        percent(number("interface.size", "Interface size", 0.6f, 1.2f, 0.05f, 0.8f, T::Now, "The panel, the menus and their words.")),
        toggle("interface.front_end_3d", "3D menu hall", true, T::Restart, "The menu in the game's own hall; off: the plain menu."),
        toggle("interface.intro_movies", "Intro movies at start", true, T::Restart, "The Bullfrog logo and the intro; Esc or a click ends one."),
        toggle("interface.dungeon_panel", "Computer keepers' panel (F2)", true, T::Now, "Shown when computers play."),
        choice("interface.indicators", "Creature indicators", {"Off", "When it matters", "Always"}, {0, 1, 2}, 1, T::Now,
               "Health, level and side over creatures: those hurt, fighting or pointed at and, close up, the rest; or all."),
        // Possession (Text 980-983): the look's up and down inverted, and how fast it turns.
        toggle("interface.invert_possess", "Invert look when possessing", false, T::Now, "Up and down swapped."),
        number("interface.possess_sensitivity", "Possession sensitivity", 0.25f, 3, 0.25f, 1, T::Now, "How fast the look turns."),
        // Game.
        number("game.speed", "Game speed", 0.5f, 5, 0.25f, 1, T::Now),
    };
    return specs;
}

const SettingSpec* findSetting(const std::string& key) {
    for (const SettingSpec& s : settingSpecs())
        if (s.key == key) return &s;
    return nullptr;
}

Settings::Settings() {
    for (const SettingSpec& s : settingSpecs()) values_[s.key] = s.fallback;
}

float Settings::get(const std::string& key) const {
    const auto it = values_.find(key);
    return it == values_.end() ? 0 : it->second;
}

float Settings::meaning(const std::string& key) const {
    const SettingSpec* s = findSetting(key);
    const float v = get(key);
    if (s == nullptr || s->kind != K::Choice || s->values.empty()) return v;
    return s->values[std::size_t(std::clamp(int(v), 0, int(s->values.size()) - 1))];
}

bool Settings::set(const std::string& key, float value) {
    const SettingSpec* s = findSetting(key);
    if (s == nullptr) return false;
    if (s->kind == K::Toggle) value = value != 0 ? 1 : 0;
    else {
        if (s->step > 0) value = s->min + std::round((value - s->min) / s->step) * s->step;
        value = std::clamp(value, s->min, s->max);
    }
    float& v = values_[key];
    if (v == value) return false;
    v = value;
    return true;
}

void Settings::reset(const std::string& group) {
    for (const SettingSpec& s : settingSpecs())
        if (s.group() == group) values_[s.key] = s.fallback;
}

std::string Settings::defaultPath() {
    return userDataDir() + "/settings.toml";
}

bool Settings::load(const std::string& path, std::string& error) {
    std::error_code ec;
    if (!std::filesystem::exists(path, ec)) return true;
    try {
        const toml::value root = toml::parse(path);
        for (const SettingSpec& s : settingSpecs()) {
            const std::string group = s.group(), name = s.key.substr(group.size() + 1);
            if (!root.contains(group) || !root.at(group).is_table() || !root.at(group).contains(name)) continue;
            const toml::value& v = root.at(group).at(name);
            if (v.is_boolean()) set(s.key, v.as_boolean() ? 1 : 0);
            else if (v.is_integer()) set(s.key, float(v.as_integer()));
            else if (v.is_floating()) set(s.key, float(v.as_floating()));
            else if (v.is_string() && s.kind == K::Choice)  // a choice by its word
                for (std::size_t i = 0; i < s.options.size(); ++i)
                    if (s.options[i] == v.as_string()) set(s.key, float(i));
        }
        if (root.contains("paths") && root.at("paths").is_table() && root.at("paths").contains("game") && root.at("paths").at("game").is_string())
            gameFolder = root.at("paths").at("game").as_string();
        if (root.contains("mods") && root.at("mods").is_table() && root.at("mods").contains("on") && root.at("mods").at("on").is_array()) {
            mods.clear();
            for (const toml::value& m : root.at("mods").at("on").as_array())
                if (m.is_string()) mods.push_back(m.as_string());
        }
    } catch (const std::exception& e) {
        error = path + ": " + e.what();
        return false;
    }
    return true;
}

bool Settings::save(const std::string& path, std::string& error) const {
    std::error_code ec;
    std::filesystem::create_directories(std::filesystem::path(path).parent_path(), ec);
    std::ofstream out(path);
    if (!out) { error = "cannot write " + path; return false; }
    out << "# Dungeon Keeper II (native): the player's settings, written by the Options screens.\n";
    std::string group;
    for (const SettingSpec& s : settingSpecs()) {
        if (s.group() != group) {
            group = s.group();
            out << "\n[" << group << "]\n";
        }
        const float v = get(s.key);
        out << s.key.substr(group.size() + 1) << " = ";
        char number[32];
        if (s.kind == K::Toggle) out << (v != 0 ? "true" : "false");
        else if (s.kind == K::Choice) out << '"' << s.options[std::size_t(std::clamp(int(v), 0, int(s.options.size()) - 1))] << '"';
        else { std::snprintf(number, sizeof number, "%g", double(v)); out << number; }
        out << "\n";
    }
    if (!gameFolder.empty()) out << "\n[paths]\ngame = " << toml::format(toml::value(gameFolder)) << "\n";  // quoted, Windows' backslashes escaped
    out << "\n[mods]\non = [";
    for (std::size_t i = 0; i < mods.size(); ++i) out << (i ? ", " : "") << '"' << mods[i] << '"';
    out << "]\n";
    return bool(out);
}

}  // namespace native_game
