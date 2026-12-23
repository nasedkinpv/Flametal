#pragma once
// The render layer's view of the map: terrain id per tile, any size.
// dk2_game::World produces it (GameSession).
#include <array>
#include <cstdint>
#include <vector>

namespace native_render_layer {

struct TerrainGrid {
    int width = 0, height = 0;
    const std::uint8_t* terrain = nullptr;  // row-major, y * width + x
    std::uint8_t at(int x, int y) const { return terrain[static_cast<std::size_t>(y) * width + x]; }
    bool inside(int x, int y) const { return x >= 0 && y >= 0 && x < width && y < height; }
};

}  // namespace native_render_layer
