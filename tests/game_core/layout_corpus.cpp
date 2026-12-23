// What people built: the rooms of every shipped map (keepers' and heroes'
// dungeons, laid by the level designers) summed up per room kind - its
// size, its shape (the sides of its bounding box, the long one first),
// which rooms it sits next to (within two tiles) and how far a keeper's
// room lies from its heart. The computer keeper's layout table
// (RoomFurniture.h, ai_width / ai_depth / ai_next_to) is read off it.
//
//   layout_corpus <game dir> [--fan]   (--fan: the community maps too)
#include "dk2_data/Level.h"
#include "dk2_game/Simulation.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <map>
#include <set>
#include <string>
#include <vector>

namespace data = dk2::data;
namespace game = dk2::game;

int main(int argc, char** argv) {
    if (argc < 2) { std::fprintf(stderr, "usage: %s <game dir> [--fan]\n", argv[0]); return 2; }
    const bool fan = argc > 2 && std::string(argv[2]) == "--fan";
    const std::string editor = std::string(argv[1]) + "/Data/editor";
    std::string error;
    data::GameDefinitions base;
    if (!base.load(editor, error)) { std::fprintf(stderr, "%s\n", error.c_str()); return 1; }
    struct Stat { std::vector<int> tiles, wide, deep; std::vector<double> fromHeart; std::map<std::string, int> next; int rooms = 0; };
    std::map<std::string, Stat> stats;
    int maps = 0;
    std::vector<std::string> names;
    for (const auto& f : std::filesystem::directory_iterator(editor + "/maps")) {
        const std::string n = f.path().filename().string();
        if (n.size() > 7 && n.substr(n.size() - 7) == "Map.kld") names.push_back(n.substr(0, n.size() - 7));
    }
    std::sort(names.begin(), names.end());
    for (const std::string& n : names) {
        std::string lower = n;
        std::transform(lower.begin(), lower.end(), lower.begin(), ::tolower);
        if (!fan && lower.rfind("whynot", 0) == 0) continue;
        data::GameDefinitions defs;
        data::LevelData level;
        game::World w;
        if (!level.load(editor + "/maps", n, error) || !level.definitions(editor + "/maps", base, defs, error) ||
            !game::World::fromLevel(defs, level, w, error))
            continue;
        ++maps;
        std::map<int, std::pair<double, double>> hearts;  // owner -> heart centre
        for (const game::Room& r : w.rooms) {
            const data::Definition* d = defs.rooms().find(r.definition);
            if (d == nullptr || d->name != "Dungeon Heart") continue;
            double x = 0, y = 0;
            for (const std::int32_t t : r.tiles) { x += t % w.width; y += t / w.width; }
            hearts[r.owner] = {x / double(r.tiles.size()), y / double(r.tiles.size())};
        }
        for (const game::Room& r : w.rooms) {
            const data::Definition* d = defs.rooms().find(r.definition);
            if (d == nullptr || r.owner == game::kNeutralPlayer || r.owner == 0) continue;  // laid by the designer for a side
            const std::string& kind = d->name;
            if (kind.find("Bridge") != std::string::npos || kind.find("Gate") != std::string::npos || kind == "Dungeon Heart") continue;
            Stat& s = stats[kind];
            ++s.rooms;
            int x0 = w.width, y0 = w.height, x1 = 0, y1 = 0;
            double cx = 0, cy = 0;
            for (const std::int32_t t : r.tiles) {
                x0 = std::min(x0, t % w.width); x1 = std::max(x1, t % w.width);
                y0 = std::min(y0, t / w.width); y1 = std::max(y1, t / w.width);
                cx += t % w.width; cy += t / w.width;
            }
            s.tiles.push_back(int(r.tiles.size()));
            s.wide.push_back(std::max(x1 - x0, y1 - y0) + 1);
            s.deep.push_back(std::min(x1 - x0, y1 - y0) + 1);
            if (const auto h = hearts.find(r.owner); h != hearts.end())
                s.fromHeart.push_back(std::hypot(cx / double(r.tiles.size()) - h->second.first, cy / double(r.tiles.size()) - h->second.second));
            // Its neighbours: other rooms of the same side within two tiles of it.
            std::set<std::string> near;
            const std::int32_t self = w.tiles[std::size_t(r.tiles.front())].roomIndex;
            for (const std::int32_t t : r.tiles)
                for (int dy = -2; dy <= 2; ++dy)
                    for (int dx = -2; dx <= 2; ++dx) {
                        const int x = t % w.width + dx, y = t / w.width + dy;
                        if (!w.inside(x, y)) continue;
                        const std::int32_t o = w.tile(x, y).roomIndex;
                        if (o < 0 || o == self || w.rooms[std::size_t(o)].owner != r.owner) continue;
                        if (const data::Definition* od = defs.rooms().find(w.rooms[std::size_t(o)].definition))
                            if (od->name.find("Bridge") == std::string::npos) near.insert(od->name);
                    }
            for (const std::string& o : near) ++s.next[o];
        }
    }
    const auto median = [](std::vector<int> v) { if (v.empty()) return 0; std::sort(v.begin(), v.end()); return v[v.size() / 2]; };
    std::printf("# %d maps%s; rooms laid for a side (heroes' and keepers'), bridges and gates aside\n", maps, fan ? " (with the community's)" : "");
    std::printf("# room                 rooms  tiles  wide x deep  from heart  sits next to (share of its rooms)\n");
    for (const auto& [kind, s] : stats) {
        std::vector<std::pair<int, std::string>> next;
        for (const auto& [o, c] : s.next) next.push_back({c, o});
        std::sort(next.rbegin(), next.rend());
        std::vector<double> fh = s.fromHeart;
        std::sort(fh.begin(), fh.end());
        std::printf("%-22s %5d  %5d  %4d x %-4d  %10.1f  ", kind.c_str(), s.rooms, median(s.tiles), median(s.wide), median(s.deep),
                    fh.empty() ? -1.0 : fh[fh.size() / 2]);
        for (std::size_t i = 0; i < next.size() && i < 4; ++i) std::printf("%s %d%%  ", next[i].second.c_str(), next[i].first * 100 / std::max(s.rooms, 1));
        std::printf("\n");
    }
    return 0;
}
