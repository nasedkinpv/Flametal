// A height map PNG to a relief map (<name>_n.png: R, G the normal's x, y towards the picture's
// right and bottom; B the height), by the game's own generator (dk2_render/Relief.h).
//   clang++ -std=c++20 -O2 -Isrc/shared -Ilibs/lodepng-20261102 tools/relief/height_to_relief.cpp \
//       libs/lodepng-20261102/lodepng.cpp -o .cache/height_to_relief
//   .cache/height_to_relief height/T_Gold_Wall.png "$PACK/T_Gold_Wall_n.png"
#include "dk2_render/Relief.h"
#include "lodepng.h"

#include <cstdio>
#include <utility>

int main(int argc, char** argv) {
    std::vector<unsigned char> rgba;
    unsigned w = 0, h = 0;
    if (argc < 3 || lodepng::decode(rgba, w, h, argv[1])) {
        std::fprintf(stderr, "usage: height_to_relief <height.png> <name_n.png>\n");
        return 1;
    }
    for (std::size_t i = 0; i < rgba.size(); i += 4) std::swap(rgba[i], rgba[i + 2]);  // BGRA in
    std::vector<unsigned char> map = dk2::render::reliefMap(rgba.data(), w, h, w * 4, true);
    for (std::size_t i = 0; i < map.size(); i += 4) std::swap(map[i], map[i + 2]);  // RGBA out
    return lodepng::encode(argv[2], map, w, h) ? 1 : 0;
}
