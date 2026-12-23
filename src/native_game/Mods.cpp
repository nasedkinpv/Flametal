#include "Mods.h"
#include "UserPaths.h"

#include "toml.hpp"

#include <algorithm>
#include <functional>
#include <cstdlib>
#include <filesystem>

namespace native_game {

namespace fs = std::filesystem;

const char* modKindName(ModKind kind) {
    switch (kind) {
    case ModKind::Fix: return "fix";
    case ModKind::Ai: return "ai";
    case ModKind::Graphics: return "graphics";
    case ModKind::Gameplay: return "gameplay";
    case ModKind::Content: return "content";
    case ModKind::Maps: return "maps";
    case ModKind::Other: break;
    }
    return "other";
}

namespace {

ModInfo read(const fs::path& dir) {
    ModInfo m;
    m.name = dir.filename().string();
    m.dir = dir.string();
    m.title = m.name;
    std::error_code ec;
    m.render = fs::is_regular_file(dir / "render.toml", ec);
    m.game = fs::is_regular_file(dir / "game.toml", ec);
    m.data = fs::is_directory(dir / "Data", ec) || fs::is_directory(dir / "DK2TextureCache", ec);
    m.textures = fs::is_directory(dir / "textures", ec);
    m.kind = m.data ? ModKind::Content : m.game ? ModKind::Gameplay : (m.render || m.textures) ? ModKind::Graphics : ModKind::Other;
    if (!fs::is_regular_file(dir / "mod.toml", ec)) return m;
    try {
        const toml::value t = toml::parse((dir / "mod.toml").string());
        const auto text = [&](const char* key, std::string& out) {
            if (t.contains(key) && t.at(key).is_string()) out = t.at(key).as_string();
        };
        text("title", m.title);
        text("description", m.description);
        text("author", m.author);
        text("version", m.version);
        std::string kind;
        text("kind", kind);
        if (t.contains("requires") && t.at("requires").is_array())
            for (const toml::value& r : t.at("requires").as_array())
                if (r.is_string()) m.needs.push_back(r.as_string());
        for (ModKind k : {ModKind::Fix, ModKind::Ai, ModKind::Graphics, ModKind::Gameplay, ModKind::Content, ModKind::Maps})
            if (kind == modKindName(k)) m.kind = k;
    } catch (const std::exception& e) {
        m.problem = e.what();
    }
    return m;
}

}  // namespace

std::vector<ModInfo> scanMods(const std::vector<std::string>& roots) {
    std::vector<ModInfo> mods;
    for (const std::string& root : roots) {
        std::error_code ec;
        for (const fs::directory_entry& e : fs::directory_iterator(root, ec)) {
            if (!e.is_directory(ec) || e.path().filename().string().rfind('.', 0) == 0) continue;
            ModInfo m = read(e.path());
            const auto same = std::find_if(mods.begin(), mods.end(), [&](const ModInfo& o) { return o.name == m.name; });
            if (same != mods.end()) *same = std::move(m);
            else mods.push_back(std::move(m));
        }
    }
    // The list's order: by kind - what changes the look, then the play, then what a mod adds, the
    // computer's play and the opt-outs of fixes last - and by title within a kind.
    const auto rank = [](ModKind k) {
        switch (k) {
        case ModKind::Graphics: return 0;
        case ModKind::Gameplay: return 1;
        case ModKind::Content: return 2;
        case ModKind::Maps: return 3;
        case ModKind::Ai: return 4;
        case ModKind::Fix: return 5;
        case ModKind::Other: break;
        }
        return 6;
    };
    std::sort(mods.begin(), mods.end(), [&](const ModInfo& a, const ModInfo& b) {
        return rank(a.kind) != rank(b.kind) ? rank(a.kind) < rank(b.kind) : a.title < b.title;
    });
    return mods;
}

const ModInfo* findMod(const std::vector<ModInfo>& mods, const std::string& name) {
    for (const ModInfo& m : mods)
        if (m.name == name) return &m;
    return nullptr;
}

std::vector<std::string> withRequired(const std::vector<ModInfo>& mods, const std::vector<std::string>& names) {
    std::vector<std::string> out;
    const auto has = [&](const std::string& n) { return std::find(out.begin(), out.end(), n) != out.end(); };
    std::function<void(const std::string&, int)> add = [&](const std::string& n, int depth) {
        if (has(n) || depth > 8) return;  // ponytail: a cycle just stops; mods that need each other are both on
        if (const ModInfo* m = findMod(mods, n))
            for (const std::string& r : m->needs) add(r, depth + 1);
        if (!has(n)) out.push_back(n);
    };
    for (const std::string& n : names) add(n, 0);
    return out;
}

std::string userModsDir() {
    const std::string dir = userDataDir() + "/Mods";
    std::error_code ec;
    fs::create_directories(dir, ec);
    return dir;
}

}  // namespace native_game
