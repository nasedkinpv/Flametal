#pragma once
// Where the level's water and lava really end: not at their tiles' edges but
// where the bed pieces under them (RoomGeometry: liquid beds) rise out of the
// surface - half a tile in on an open shore, hardly at all in a channel. This
// samples the top of those pieces on a lattice over the map and hands it to
// the render layer, whose backdrop makes the liquids' shore map of it (foam
// on the water, cooled crust on the lava; dk2_render/TerrainBackdrop
// buildLiquidShore). Presentation only: it never writes the World.
#include "CreatureModels.h"
#include "RoomGeometry.h"
#include "../native_frontend/NativeRenderLayer.h"

#include <cstdint>
#include <vector>

namespace native_game {

class LiquidShore {
public:
    LiquidShore(const dk2::data::GameDefinitions& defs, const dk2::game::TerrainRules& rules, const dk2::game::Balance& balance,
                CreatureModels& models, native_render_layer::Layer& layer)
        : defs_(defs), rules_(rules), balance_(balance), models_(models), layer_(layer) {}

    // Samples again the tiles whose bed pieces changed (the terrain did, or
    // more of it came out of the fog) and gives the layer the lattice.
    void update(const dk2::game::World& world);

private:
    void sample(const std::vector<MeshPiece>& pieces, int tileX, int tileY, std::vector<float>& top);

    const dk2::data::GameDefinitions& defs_;
    const dk2::game::TerrainRules& rules_;
    const dk2::game::Balance& balance_;
    CreatureModels& models_;
    native_render_layer::Layer& layer_;
    int width_ = 0, height_ = 0, cells_ = 0;
    std::vector<std::uint8_t> terrain_;                // per tile at the last update
    std::vector<std::vector<MeshPiece>> pieces_;       // per tile: its bed pieces as last sampled
    std::vector<std::vector<float>> top_;              // per tile with a bed: (cells + 1)^2 heights, row-major
    std::vector<std::uint8_t> scratch_;
};

}  // namespace native_game
