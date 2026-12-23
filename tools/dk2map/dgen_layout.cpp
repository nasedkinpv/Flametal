// dgen_layout: a dungeon's layout from Adrian Kulawik's BSP generator (libs/dgen-8dfa5d2, MIT),
// as JSON for tools/dk2map/layout.py, which turns it into a Flametal map by its rules.
//   dgen_layout WIDTH HEIGHT SEED [key=value ...]
// keys: the dg::Input fields without their m_ (min_depth, max_depth, min_room_size, ...).
// Out: {"rooms": [[x, y, w, h], ...], "entrances": [[x, y], ...], "paths": [[x, y, dx, dy], ...]}
#include <dgen/dgen.hpp>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

int main(int argc, char** argv) {
    if (argc < 4) {
        std::fprintf(stderr, "usage: %s WIDTH HEIGHT SEED [key=value ...]\n", argv[0]);
        return 2;
    }
    dg::Input in = dg::GetExampleInput();
    in.m_width = std::atoi(argv[1]);
    in.m_height = std::atoi(argv[2]);
    in.m_seed = std::strtoull(argv[3], nullptr, 10);
    in.m_spaceInterdistance = 0;
    for (int i = 4; i < argc; ++i) {
        const char* eq = std::strchr(argv[i], '=');
        if (eq == nullptr) { std::fprintf(stderr, "expected key=value: %s\n", argv[i]); return 2; }
        const std::string key(argv[i], std::size_t(eq - argv[i]));
        const double v = std::atof(eq + 1);
        if (key == "min_depth") in.m_minDepth = int(v);
        else if (key == "max_depth") in.m_maxDepth = int(v);
        else if (key == "space_interdistance") in.m_spaceInterdistance = int(v);
        else if (key == "space_size_randomness") in.m_spaceSizeRandomness = float(v);
        else if (key == "sparse_area_depth") in.m_sparseAreaDepth = int(v);
        else if (key == "sparse_area_dens") in.m_sparseAreaDens = float(v);
        else if (key == "sparse_area_prob") in.m_sparseAreaProb = float(v);
        else if (key == "min_room_size") in.m_minRoomSize = float(v);
        else if (key == "max_room_size") in.m_maxRoomSize = float(v);
        else if (key == "double_room_prob") in.m_doubleRoomProb = float(v);
        else if (key == "heuristic_factor") in.m_heuristicFactor = float(v);
        else if (key == "path_cost_factor") in.m_pathCostFactor = float(v);
        else if (key == "extra_path_count") in.m_extraPathCount = int(v);
        else if (key == "extra_path_depth") in.m_extraPathDepth = int(v);
        else if (key == "fewer_paths") in.m_generateFewerPaths = v != 0;
        else { std::fprintf(stderr, "unknown key: %s\n", key.c_str()); return 2; }
    }
    dg::Output out{};
    dg::Generate(&in, &out);
    std::printf("{\"rooms\": [");
    for (std::size_t i = 0; i < out.m_rooms.size(); ++i) {
        const dg::Rect& r = out.m_rooms[i];
        std::printf("%s[%d, %d, %d, %d]", i ? ", " : "", r.x, r.y, r.w, r.h);
    }
    std::printf("], \"entrances\": [");
    for (std::size_t i = 0; i < out.m_entrances.size(); ++i)
        std::printf("%s[%d, %d]", i ? ", " : "", out.m_entrances[i].x, out.m_entrances[i].y);
    std::printf("], \"paths\": [");
    for (std::size_t i = 0; i < out.m_paths.size(); ++i) {
        const auto& [p, v] = out.m_paths[i];
        std::printf("%s[%d, %d, %d, %d]", i ? ", " : "", p.x, p.y, v.x, v.y);
    }
    std::printf("]}\n");
    return 0;
}
