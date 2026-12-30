#pragma once
// The fog of war as the viewer's eye sees it (game rules: dk2_game
// systems/Visibility.cpp). The original draws every tile its player has not
// explored as the Fog Of War terrain (id 27: plain rock blocks; createMeshes
// 0x43CCA7) and anything on it is hidden under the block; a Sight of Evil
// window shows the real map for a while (bridge 0x441B00).
//
// view() gives the map renderer the world the viewer may know; seen() tells
// the world stream what to hide; with [fog] style = "modern" emit() adds
// drifting mist over the fog with a soft, lit edge (render.toml [fog]).
#include "CreatureModels.h"
#include "../native_frontend/NativeRenderConfig.h"
#include "../native_frontend/NativeRenderLayer.h"
#include "dk2_game/World.h"

#include <array>
#include <cstdint>
#include <vector>

namespace native_game {

class FogOfWar {
public:
    FogOfWar(const dk2::data::GameDefinitions& defs, CreatureModels& models, native_render_layer::Layer& layer,
             const native_render_config::FogSettings& settings, dk2::game::PlayerId viewer);

    // Explored by the viewer, or inside its Sight of Evil window now.
    bool known(const dk2::game::World& world, std::int32_t tile) const;
    // What is drawn: the same, and everything while the fog is lifted.
    bool seen(const dk2::game::World& world, std::int32_t tile) const { return lifted_ || known(world, tile); }
    // Lifted for a scripted camera flight: a matter of drawing alone, nothing is explored by it.
    void lift(bool on) { lifted_ = on; }
    // The world as the viewer may know it: unexplored tiles are the Fog Of
    // War terrain and belong to no room. The world itself when fog is off.
    const dk2::game::World& view(const dk2::game::World& world);
    // The modern style's mist (nothing in the original style).
    void emit(const dk2::game::World& world, const DK2MCameraSetCommand& camera, double seconds,
              std::vector<std::uint8_t>& out, std::uint32_t& commands);

private:
    float sightOfEvilRadius(const dk2::game::World& world) const;  // tiles, 0 none

    native_render_config::FogSettings settings_;
    dk2::game::PlayerId viewer_;
    std::uint8_t fogTerrain_ = 27;
    std::array<bool, 256> revealedTerrain_{};  // REVEAL_THROUGH_FOG_OF_WAR: drawn as it is where perceived
    std::uint32_t mistTexture_ = 0, rimTexture_ = 0, solidTexture_ = 0, scanTexture_ = 0;
    dk2::game::World view_;
    bool lifted_ = false;
    std::uint64_t viewTick_ = UINT64_MAX;
    std::vector<std::uint8_t> fogged_;  // per tile, of the last view
    std::vector<std::uint8_t> sensed_;  // per tile: fog one of the viewer's creatures perceives (lit with the Claim Scan colour)
    std::vector<float> thick_;          // per tile, how thick its fog is: thin at the explored edge, whole `depth` tiles in
};

}  // namespace native_game
