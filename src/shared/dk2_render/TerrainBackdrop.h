#pragma once
// Terrain backdrop: simple geometry for map cells the canonical Scene does not
// draw yet, so the dungeon around the admitted cells is visible instead of a
// black void. Input is the canonical terrain id per cell (read-only, per
// frame) plus a mask of cells the Scene already draws; output is a sequence of
// DRAW_MESH_INLINE commands (no texture uploads).
//
// This is NATIVE PRESENTATION, not original terrain meshing: solid cells are a
// cap quad plus side walls facing open cells, open cells a floor quad, liquids
// a lowered bed. Cells the Scene owns are skipped, so its real geometry takes
// over cell by cell as more of the map is admitted.
//
// Portable: no Apple, no Wine, no globals.
#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace dk2::render {

struct BackdropTerrainStyle {
    bool present = false;
    bool solid = false;   // cap + walls (rock, gold, walls...)
    bool liquid = false;  // lowered surface (water, lava)
    bool emissive = false;  // drawn unlit (lava): see LightingParams::unlitTextures
    std::uint32_t topTexture = 0;    // wire texture ids; 0 = do not draw that part
    std::uint32_t wallTexture = 0;
    std::uint32_t floorTexture = 0;
};

struct BackdropParams {
    float floorZ = -1.0f;   // world units, up is -z
    float capZ = -2.0f;
    float liquidZ = -0.8f;
    int chunk = 4;          // cells per draw side: keeps per-draw light selection local
    std::uint32_t bankTexture = 0;  // wall between ground and a lowered liquid; 0 = none
    std::uint32_t drawFlags = (1u << 5) | (1u << 6);  // Z enable + Z write
    // Modern liquids: liquid surfaces carry DK2M_DRAW_MESH_LIQUID_WATER/LAVA
    // and are textured by the host from their world position, continuous
    // across tiles and draws. Water is alpha-blended: waterAlpha at the
    // banks (where the level's bed pieces show through), rising to
    // deepWaterAlpha a few tiles out (interior water has no bed piece); the
    // opacity rides in the vertex colour's alpha and the shader darkens deep
    // water by it.
    bool modernLiquids = true;
    float waterAlpha = 0.55f;
    float deepWaterAlpha = 0.97f;
    // The modern liquids' draw tints (ARGB): water's colour multiplied; lava's
    // colour multiplied and, in the alpha, how hot its veins burn (0x80 = as
    // the shader has it, 0xFF twice that).
    std::uint32_t waterTint = 0xFFFFFFFFu;
    std::uint32_t lavaTint = 0x80FFFFFFu;
};

struct BackdropStats {
    std::uint32_t draws = 0;
    std::uint32_t quads = 0;
};

// The shore of the modern liquids: for every point of a lattice of `cells`
// points a tile over the whole map, how far it is from where the liquid
// meets its bed or its bank (a DK2MLiquidShoreCommand's texture). The host
// draws the water's foam and the lava's cooled crust by it.
//
// The liquid's edge is not the tile's: the level's bed pieces rise out of
// the liquid well inside the shore tiles (half a tile in on an open shore,
// hardly at all in a channel). `bed` gives the top of what lies under the
// surface at each lattice point (world z, up is -z; kNoBed where nothing
// does), sampled from those pieces by the app; null: the tiles' edges are
// the shore. A point is dry where the bed stands above liquidZ, on a
// liquid tile's border with land, and between water and lava; elsewhere it
// is that far from the nearest dry place, the crossing taken between
// lattice points by their heights. A terrain the backdrop does not draw at
// all (the fog of war's) is not a bank.
inline constexpr float kNoBed = 1e9f;
struct LiquidShoreParams {
    int cells = 8;          // lattice points per tile side
    float liquidZ = -0.8f;  // BackdropParams'
};
// Fills `pixels` (BGRA, (width * cells + 1) x (height * cells + 1); red and
// green as DK2MLiquidShoreCommand says) for tiles [x0, x1] x [y0, y1] and
// the two tiles round them, which is as far as a change in those can reach.
// `bed`: lattice-sized like `pixels`, or null. True when a pixel changed.
bool buildLiquidShore(int width, int height, const std::uint8_t* terrain,
                      const std::array<BackdropTerrainStyle, 256>& styles, const float* bed,
                      const LiquidShoreParams& params, int x0, int y0, int x1, int y1,
                      std::vector<std::uint8_t>& pixels);

// terrain[y * width + x] = terrain id; sceneDraws[y * width + x] != 0 means
// the Scene draws that cell. Appends commands to `out`.
bool buildTerrainBackdrop(int width, int height, const std::uint8_t* terrain,
                          const std::uint8_t* sceneDraws,
                          const std::array<BackdropTerrainStyle, 256>& styles,
                          const BackdropParams& params, std::vector<std::uint8_t>& out,
                          std::uint32_t& commands, BackdropStats* stats = nullptr);

}  // namespace dk2::render
