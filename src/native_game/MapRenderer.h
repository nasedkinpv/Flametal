#pragma once
// The map's presentation each frame, as the original builds it:
//   - terrain and room pieces (RoomGeometry), baked per tile and re-baked
//     only where a tile's pieces changed, sent for tiles in view;
//   - room objects (furniture, the heart), animated;
//   - wall torches: flames and flickering lights (static_createMeshes 0x5723D0);
//   - the original's dynamic shadows of what WorldStream drew (Shadows.h).
// It rebuilds when a tile's terrain, owner or dig tag changes. Presentation
// only: it never writes the World.
#include "CreatureModels.h"
#include "RoomGeometry.h"
#include "Shadows.h"
#include "../native_frontend/NativeRenderLayer.h"

#include <array>
#include <cstdint>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace native_game {

// Whether tile (x, y) (its column from the block top to the floor) can be in
// view: not every corner beyond the same side of the clip volume.
// `top`, `bottom`: the column's ends (z; up is negative) - the ceiling's is above the block's.
bool tileInView(const DK2MCameraSetCommand& camera, int x, int y, float top = -2.0f, float bottom = 0.0f);

class MapRenderer {
public:
    // Short-lived lights (effects) added to the torches each flicker step.
    void setTransientLights(std::vector<dk2::render::PointLight> lights) { transientLights_ = std::move(lights); publishLights(); }
    struct Stats {
        int rebuilds = 0;
        double rebuildMs = 0.0, piecesMs = 0.0;  // totals; piecesMs: choosing the pieces
        std::uint32_t shadowCasters = 0, shadowDecals = 0;
    };
    struct Point { float x, y, z = -1.0f; };  // z: the surface under it (the floor -1, a block's top -2)

    // shadowLevel: the original's dynamic shadows, 0 off (see Shadows.h).
    MapRenderer(const dk2::data::GameDefinitions& defs, const dk2::game::TerrainRules& rules, const dk2::game::Balance& balance,
                CreatureModels& models, native_render_layer::Layer& layer, int shadowLevel);

    // Where WorldStream puts the triangles of what it draws (shadow casters);
    // null when shadows are off.
    // What casts the game's own shadows this frame; null while it draws none (the setting, or the host traces them).
    std::vector<Silhouette>* casters() { return shadowLevel_ > 0 && originalShadows_ ? &casters_ : nullptr; }
    // Off while the host traces shadows itself (DK2M_INPUT_RT_SHADOWS): one
    // shadow technique at a time.
    void setInstanced(bool on) { instanced_ = on; }  // the host poses models: the rooms' objects go out as clips too (CreatureModels::setInstanced)
    void setHostMasks(bool on) { hostMasks_ = on; }  // the host draws the posed models' shadow masks (DK2M_INPUT_DRAWS_SHADOW_MASKS)
    // `hostWalls`: the host shadows the walls per pixel (DK2M_INPUT_WALL_SHADOWS) - it is sent the map of solid blocks,
    // and a light that casts is no longer kept from a whole draw behind a wall (the others still are).
    void setOriginalShadows(bool on, bool hostWalls = false) {
        originalShadows_ = on;
        layer_.setWallOcclusion(on);  // lights stop at walls, a draw at a time
        layer_.setWallMap(on && hostWalls);
    }

    // The ceiling over the open tiles ([ceiling] in the render config), for a camera inside the dungeon:
    // the eyes of a possessed creature. The original's (CPCEngineInterface 0x5A1CA0, called a tile at a
    // time from CBridge 0x43C310): a height field of 2x2 cells a tile in the engine texture "Ceiling" - at
    // the blocks' tops (z -2) along a solid neighbour and at a tile's corners, half a tile higher in its
    // middle and on an edge it shares with an open tile; none over a solid tile (shape "original").
    // NATIVE POLICY: sent only while `on` (the original keeps it in the scene always, one-sided and so
    // unseen from above); the default shape "vault" (higher the farther from a wall); it casts no traced
    // shadow (DK2M_DRAW_MESH_NO_CAST). Off, nothing of it reaches the frame - nor while the eye is above
    // the blocks' tops (--ceiling with a camera on a track: from high and far the vault's rim by the far
    // walls would show its underside over them).
    void setCeiling(bool on) { ceilingOn_ = on; }
    // Rebuilds the map's pieces, cells and lights when tiles changed.
    void update(const dk2::game::World& world);
    // Appends this frame's map draws, in two parts with the creatures and objects (WorldStream)
    // drawn between them: the ground and the shadows that lie on it (`hand`: the Keeper hand
    // light's floor point), then the flames and the rooms' pieces. The shadows are decals a
    // little above the floor; drawn after the things that stand on it they darkened their feet
    // and the lower coins of a pile and left the rest lit. `models`: the creatures' and objects'
    // draws, where the shadows falling on them are written (Shadows.h).
    void emitGround(const dk2::game::World& world, const DK2MCameraSetCommand& camera, std::optional<Point> hand,
                    std::vector<std::uint8_t>* models, std::vector<std::uint8_t>& out, std::uint32_t& commands);
    // `alpha`: the fraction of the next tick gone - the devices turn and play between the ticks, as their victims.
    void emitFixtures(const dk2::game::World& world, const DK2MCameraSetCommand& camera, double seconds, double alpha,
                      std::vector<std::uint8_t>& out, std::uint32_t& commands);
    // Since the last call.
    Stats takeStats();

private:
    struct StaticTile {
        std::vector<MeshPiece> pieces;
        std::vector<std::uint8_t> bytes;
        std::uint32_t commands = 0;
        std::uint32_t tint = 0xFFFFFFFFu;  // its room's colour when baked
        // Its draws are kept by the layer and the host (DK2M_COMMAND_KEEP) under these ids: sent once
        // after each baking, then only named (DRAW_KEPT) while the tile is in view.
        std::uint32_t keptFirst = 0, keptRoom = 0;  // its ids, as many as it ever had draws
        bool keptSent = false;
    };
    struct CeilingTile {  // a tile's piece of the ceiling: one draw, kept by the layer and the host as a tile's pieces are
        std::vector<std::uint8_t> bytes;  // empty: none over it (a solid tile)
        std::array<float, 25> heights{};  // what it was made from
        std::uint32_t kept = 0;           // its id, once it has had a draw
        bool keptSent = false;
    };
    void bakeCeiling(const dk2::game::World& world);
    void emitCeiling(const dk2::game::World& world, const DK2MCameraSetCommand& camera, std::vector<std::uint8_t>& out, std::uint32_t& commands);
    void bake(const dk2::game::World& world);
    std::uint32_t roomTint(const dk2::game::World& world, std::int32_t tile) const;
    void flicker(double seconds);
    void publishLights();
    void emitFlames(const DK2MCameraSetCommand& camera, double seconds, std::vector<std::uint8_t>& out,
                    std::uint32_t& commands);
    void missing(const std::string& name);

    const dk2::data::GameDefinitions& defs_;
    const dk2::game::TerrainRules& rules_;
    const dk2::game::Balance& balance_;
    CreatureModels& models_;
    native_render_layer::Layer& layer_;
    int shadowLevel_;
    bool originalShadows_ = true;
    bool hostMasks_ = false;
    bool instanced_ = false;

    std::vector<std::uint8_t> tileKey_;  // terrain, owner, tag per tile at the last build
    std::vector<std::uint8_t> switchKey_;  // the rooms' switch states at the last build
    RoomGeometry geometry_;
    std::vector<StaticTile> tiles_;
    std::uint32_t nextKept_ = 1;  // ids not given yet
    std::vector<std::pair<std::uint32_t, std::uint32_t>> droppedKept_;  // (first, count) to tell the layer are gone
    std::vector<CeilingTile> ceiling_;
    bool ceilingOn_ = false, ceilingStale_ = true;  // stale: a tile changed since it was baked
    native_render_config::CeilingSettings ceilingBaked_;  // the settings it was baked by
    std::uint32_t ceilingTexture_ = 0;
    std::vector<std::uint32_t> flameTextures_;
    std::vector<float> flickerMult_;     // per torch light, [0.5, 1]
    std::vector<dk2::render::PointLight> flickeredLights_;
    std::vector<dk2::render::PointLight> transientLights_;
    std::uint32_t flickerState_ = 1;     // the original's LCG
    double lastFlicker_ = 0.0;
    std::vector<Silhouette> casters_;
    std::vector<dk2::render::PointLight> shadowLights_;
    OriginalShadows shadows_;
    std::set<std::string> missing_;
    Stats stats_;
};

}  // namespace native_game
