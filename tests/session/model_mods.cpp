// Every shipped mod that draws a creature by a skinned model (game.toml `model = "<name>"`), held to the
// contract between a model and the engine (src/native_game/ModelClips.h, mods/MODELS.md):
// - mod.toml names its kind and describes it;
// - CREDITS.md links the model licence for finished assets or credits every licensed source input;
// - Data/Models/<model>.glb is read as the game reads it (GltfModel), within its limits (65,535
//   vertices, 256 joints), every picture a material names (its colour, normal, surface and
//   occlusion maps) decoded, its bind pose of a creature's height;
// - each move the game plays is drawn by a clip of its own names, else by "idle" - never by the
//   model's first clip whatever it is; each clip answers a move or a need's `clip` of some mod;
// - a re-skin of the game's own creature keeps the game's cards; a new creature has its own, in its textures/,
//   named after the mod: the picture alone (the game draws the frame), a portrait 50:114, an icon square.
// No game data needed; a second or so.
//   model_mods_check <mods dir>
#include "GameConfig.h"
#include "GltfModel.h"
#include "ModelClips.h"
#include "Mods.h"
#include "lodepng.h"
#include "toml.hpp"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <set>
#include <sstream>
#include <string>
#include <vector>

namespace fs = std::filesystem;

namespace {

int failures = 0;
void fail(const std::string& mod, const std::string& what) {
    std::fprintf(stderr, "FAIL %s: %s\n", mod.c_str(), what.c_str());
    ++failures;
}

std::string lower(std::string s) {
    for (char& c : s) c = char(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

std::string text(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(in), {});
}

}  // namespace

int main(int argc, char** argv) {
    if (argc < 2) { std::fprintf(stderr, "usage: %s <mods dir>\n", argv[0]); return 2; }
    const std::vector<native_game::ModInfo> mods = native_game::scanMods({argv[1]});
    const std::string modelLicence = text(fs::path(argv[1]) / "MODEL-LICENSE.md");
    // Every need's clip of every mod (a model's clip may be played at another mod's room: the strip club's pole).
    std::set<std::string> needClips;
    std::map<std::string, dk2::game::GameOverrides> configs;
    for (const native_game::ModInfo& m : mods) {
        if (!m.game) continue;
        std::string error;
        if (!native_game::loadGameConfig((fs::path(m.dir) / "game.toml").string(), configs[m.name], error)) fail(m.name, "game.toml: " + error);
        for (const auto& n : configs[m.name].needs)
            if (!n.animationName.empty()) needClips.insert(lower(n.animationName));
    }
    int checked = 0;
    for (const native_game::ModInfo& m : mods) {
        const auto config = configs.find(m.name);
        if (config == configs.end() || config->second.creatureModels.empty()) continue;
        const fs::path dir = m.dir;
        // mod.toml: its kind said, not guessed from its files; a description for the list.
        try {
            const toml::value t = toml::parse((dir / "mod.toml").string());
            if (!t.contains("kind") || !t.at("kind").is_string()) fail(m.name, "mod.toml has no kind");
            if (!t.contains("description") || !t.at("description").is_string() || t.at("description").as_string().empty())
                fail(m.name, "mod.toml has no description");
        } catch (const std::exception& e) {
            fail(m.name, std::string("mod.toml: ") + e.what());
        }
        // Only the models listed in the asset licence ship without source manifests.
        const std::string credits = text(dir / "CREDITS.md");
        if (credits.empty()) fail(m.name, "no CREDITS.md");
        if (modelLicence.find("`" + m.name + "`") != std::string::npos) {
            if (credits.find("](../MODEL-LICENSE.md)") == std::string::npos)
                fail(m.name, "CREDITS.md does not link the model licence");
            if (fs::exists(dir / "source")) fail(m.name, "finished mod includes a source directory");
        } else try {
            const toml::value inputs = toml::parse((dir / "source" / "inputs.toml").string());
            if (!inputs.contains("input") || !inputs.at("input").is_array() || inputs.at("input").as_array().empty())
                fail(m.name, "source/inputs.toml lists no [[input]]");
            else
                for (const toml::value& in : inputs.at("input").as_array()) {
                    const std::string name = in.contains("name") && in.at("name").is_string() ? in.at("name").as_string() : "";
                    if (name.empty()) { fail(m.name, "an [[input]] without a name"); continue; }
                    if (!in.contains("licence") || !in.at("licence").is_string() || in.at("licence").as_string().empty())
                        fail(m.name, "input \"" + name + "\" has no licence");
                    if (credits.find(name) == std::string::npos) fail(m.name, "CREDITS.md does not name input \"" + name + "\"");
                }
        } catch (const std::exception& e) {
            fail(m.name, std::string("source/inputs.toml: ") + e.what());
        }
        // Its cards. A re-skin of the game's own creature ([creatures.*]) keeps the game's; a new creature
        // ([new_creatures.*]) has its own, in its textures/, named after the mod (portrait <mod>-bg, icon <mod>):
        // each the picture alone, no frame painted in - the game draws a card's frame itself (HudStyle.h
        // framedCard) round a window of 50:114 (the portrait) or 1:1 (the icon), at least 50 across.
        const auto card = [&](const std::string& name, bool portrait) {
            std::string file = name;
            std::replace(file.begin(), file.end(), '\\', '_');
            const fs::path path = dir / "textures" / (file + ".png");
            if (!fs::is_regular_file(path)) fail(m.name, "no card textures/" + file + ".png");
            const std::string want = std::string("gui\\creatures\\evil\\") + m.name + (portrait ? "-bg" : "");
            if (name != want) fail(m.name, "card " + name + " is not named " + want);
            std::vector<std::uint8_t> px;
            unsigned w = 0, h = 0;
            if (!fs::is_regular_file(path) || lodepng::decode(px, w, h, path.string()) != 0) return;
            const std::string size = std::to_string(w) + "x" + std::to_string(h);
            const unsigned tall = portrait ? (w * 114 + 25) / 50 : w;
            if (w < 50 || h + 1 < tall || h > tall + 1)
                fail(m.name, "card " + file + ".png is " + size + ": a " + (portrait ? "portrait is 50:114 (200x456)" : "icon is square (200x200)") +
                                 ", the picture alone, 50 or more across");
            // A frame painted in, as the game's own cards have: a bar 6/64 of the width round the edge, a
            // black line within it.
            const auto ring = [&](unsigned from, unsigned to) {  // the mean light of the pixels `from`..`to` in from the nearest edge
                double sum = 0, n = 0;
                for (unsigned y = 0; y < h; ++y)
                    for (unsigned x = 0; x < w; ++x) {
                        const unsigned in = std::min(std::min(x, w - 1 - x), std::min(y, h - 1 - y));
                        if (in < from || in >= to) continue;
                        const std::uint8_t* q = &px[(std::size_t(y) * w + x) * 4];
                        sum += (q[0] + q[1] + q[2]) / 3.0;
                        ++n;
                    }
                return n > 0 ? sum / n : 0.0;
            };
            if (w >= 50 && ring(w * 3 / 32, w * 7 / 64) < 12 && ring(0, w * 5 / 64) > 30)
                fail(m.name, "card " + file + ".png has a frame painted in: a card is the picture alone");
        };
        for (const auto& pair : config->second.creatureModels) {
            const auto made = std::find_if(config->second.newCreatures.begin(), config->second.newCreatures.end(),
                                           [&](const auto& n) { return n.name == pair.first; });
            if (made == config->second.newCreatures.end()) {
                for (const auto& c : config->second.creatureCards)
                    if (c.creature == pair.first) fail(m.name, "a re-skin of " + pair.first + " keeps the game's cards: no " + (c.portrait ? "portrait" : "icon"));
            } else {
                if (made->portrait.empty() || made->icon.empty()) fail(m.name, "the new creature " + pair.first + " has no cards of its own");
                if (!made->portrait.empty()) card(made->portrait, true);
                if (!made->icon.empty()) card(made->icon, false);
            }
        }
        for (const auto& pair : config->second.creatureModels) {
            const std::string& creature = pair.first;
            const std::string& model = pair.second;
            ++checked;
            const fs::path file = dir / "Data" / "Models" / (model + ".glb");
            const std::string glb = text(file);
            native_game::GltfModel g;
            std::string error;
            if (glb.empty() || !native_game::loadGltf(std::vector<std::uint8_t>(glb.begin(), glb.end()), g, error)) {
                fail(m.name, file.string() + ": " + (glb.empty() ? std::string("missing") : error));
                continue;
            }
            if (g.vertices.size() > 65535) fail(m.name, model + ": more than 65,535 vertices");
            if (g.joints > 256) fail(m.name, model + ": more than 256 joints");
            // Every picture a surface names is there and decoded; how many surfaces have each map.
            int coloured = 0, normal = 0, surface = 0, occlusion = 0;
            const auto picture = [&](int i, const char* what) {
                if (i < 0) return false;
                const bool ok = std::size_t(i) < g.images.size() && g.images[i].width > 0 &&
                                g.images[i].bgra.size() == std::size_t(g.images[i].width) * g.images[i].height * 4;
                if (!ok) fail(m.name, model + ": its " + what + " picture " + std::to_string(i) + " is not there");
                return ok;
            };
            for (const auto& s : g.surfaces) {
                coloured += picture(s.image, "colour");
                normal += picture(s.normalImage, "normal map");
                surface += picture(s.metalRoughImage, "metallic-roughness map");
                occlusion += picture(s.occlusionImage, "occlusion map");
            }
            if (coloured == 0) fail(m.name, model + ": no surface has a colour picture");
            float height = 0;
            bool vertexOcclusion = false;
            for (const auto& v : g.vertices) { height = std::max(height, v.position[1]); vertexOcclusion |= v.occlusion < 1.0f; }
            if (!(height > 0.2f && height < 2.5f)) fail(m.name, model + ": its bind pose is " + std::to_string(height) + " tiles tall");
            // Its clips by name, as CreatureModels::model reads them.
            std::set<std::string> names, bases;
            for (const auto& c : g.clips) { names.insert(lower(c.name)); bases.insert(lower(c.name.substr(0, c.name.find('.')))); }
            const auto has = [&](const char* n) { return names.count(n) != 0 || bases.count(n) != 0; };
            std::ostringstream table;
            std::set<std::string> played;
            for (const native_game::SlotClips& row : native_game::kSlotClips) {
                const char* name = native_game::clipNameFor(row.slot, has);
                if (name == nullptr && names.count("idle") == 0) {
                    fail(m.name, model + ": move " + row.names[0] + " falls to the model's first clip (" + g.clips.front().name + "): no " + row.names[0] + ", no idle");
                    continue;
                }
                played.insert(name != nullptr ? name : "idle");
                table << ' ' << row.names[0] << (name == nullptr ? "=idle*" : name == std::string(row.names[0]) ? "" : std::string("=") + name);
            }
            for (const std::string& base : bases)
                if (played.count(base) == 0 && needClips.count(base) == 0)
                    fail(m.name, model + ": clip " + base + " is no move's and no need's: never played");
            std::printf("MODEL %s (%s, %s): %zu vertices, %zu joints, %.2f tiles tall, %zu clips, %zu pictures; maps on %d/%zu surfaces"
                        " (normal %d, surface %d, occlusion %d)%s\n  moves:%s\n",
                        m.name.c_str(), creature.c_str(), native_game::modKindName(m.kind), g.vertices.size(), g.joints, double(height),
                        g.clips.size(), g.images.size(), std::max({normal, surface, occlusion}), g.surfaces.size(), normal, surface, occlusion,
                        vertexOcclusion ? ", occlusion a vertex" : "", table.str().c_str());
        }
    }
    if (checked == 0) fail(argv[1], "no mod with a model");
    if (failures != 0) { std::fprintf(stderr, "model mods check: %d failures\n", failures); return 1; }
    std::printf("model mods check: ok (%d models)\n", checked);
    return 0;
}
