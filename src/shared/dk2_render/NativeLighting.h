#pragma once
// Native lighting pass for bridge frames.
//
// The Metal host already implements DK2's per-vertex point-light model
// (DK2MeshShader.metal, ported from Obj57BCB0::calculateLighting). This module
// feeds it from the native side: it builds the original falloff table, turns
// light sources into DK2MLight records and rewrites a world command stream so
// inline mesh draws are lit (LIT flag, per-draw ambient, nearest lights, dark
// base colour). The Scene is never touched; the input bytes are not modified.
//
// What is original and what is policy:
// - The falloff table is the original sub_58F480 formula with its three
//   constants (see buildOriginalFalloffLut).
// - Light colours/heights/ambients come from original Terrain.kwd data
//   (dk2_data/TerrainBank) via the caller.
// - Radius, intensity and global ambient are NATIVE RENDER POLICY tunables
//   (LightingParams), not recovered original light placement; so is keeping
//   the hue of light over 1 (LightingParams::keepHue).
//
// Portable: no Apple, no Wine, no globals.
#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
#include <unordered_map>
#include <vector>

namespace dk2::render {

struct PointLight {
    float x = 0, y = 0, z = 0;  // world units: one cell = 1.0, up is -z
    float r = 0, g = 0, b = 0;  // 0..1
    float radius = 2.5f;        // world units, clamped below 4 (falloff table range)
    float intensity = 0.5f;     // light factor at one unit, facing the surface
    bool shadow = false;        // casts ray-traced shadows (torches, the hand); fill lights do not
    bool fill = false;          // a terrain fill light (a lit floor cell's), not a light of its own
    // Its intensity at rest (0: `intensity`): what a draw's lights are chosen by. A torch's flicker
    // changes how bright it is, not which draws it is given to - so a flicker step is no reason to
    // choose every draw's lights again (RelightCache).
    float steady = 0;
    // A light a creature carries shown as its body's glow (config [glow]; FrameProtocol.h DK2MLight.glow): how far
    // round it the body glows and shadows' rays stop short (tiles; 0: a light and no more), and how bright.
    float glowReach = 0, glowEmissive = 0;
    // Where its bearer's model stands (its draws' world translation, x and y): the bearer's own draws take it as
    // their glow, not as a light. Unset (NaN): where the light is.
    float bearerX = std::numeric_limits<float>::quiet_NaN(), bearerY = std::numeric_limits<float>::quiet_NaN();
};

struct LightingParams {
    bool enabled = true;
    float ambient[3] = {0.05f, 0.045f, 0.04f};  // added to every lit draw
    float capAmbient[3] = {0.55f, 0.5f, 0.44f};  // extra ambient on block tops (vertices at the cap plane facing up)
    float terrainAmbientScale = 0.5f;          // scales Terrain.kwd ambient_light/255
    float terrainRadius = 2.5f;
    float terrainIntensity = 0.5f;
    float terrainColorScale = 1.0f;
    bool terrainShadows = false;  // terrain fill lights cast ray-traced shadows too (greys the picture; off)
    float handRadius = 3.5f;
    float handIntensity = 0.9f;
    float handHeight = 1.25f;  // above the floor plane
    float handColor[3] = {1.0f, 0.86f, 0.62f};
    // The app's own lights (wall torches, a portal's, effects'): their
    // original intensity and radius scaled, their colour multiplied.
    float torchIntensity = 1.0f;
    float torchRadius = 1.0f;
    float torchTint[3] = {1.0f, 1.0f, 1.0f};
    // NATIVE POLICY: light over 1 keeps its hue (DK2M_DRAW_MESH_KEEP_HUE).
    // The original clips each channel, and so does the host without the
    // flag; with a light on every lava or water cell the sums run far past
    // 1, and clipped they lit walls by lava yellow instead of orange.
    bool keepHue = true;
    // The host shadows the walls itself, per pixel, for the lights that cast (FrameProtocol.h
    // DK2M_INPUT_WALL_SHADOWS): `blocked` then keeps only the others - the fill, a glow - from a draw
    // behind a wall. A draw lit here vertex by vertex (water) still has every light kept from it.
    bool hostShadowsCasters = false;
    // Draws with these texture ids keep their texture brightness (no LIT
    // flag, white base): self-lit surfaces such as lava.
    std::vector<std::uint32_t> unlitTextures;
};

// Original DK2 distance falloff table (filled by sub_58F480 into 0x007818A0):
// lut[i] = K10 - K0C / (i * K08) with K08 = 0.0625 (0x66FF08),
// K0C = -1.0 (0x66FF0C), K10 = 0.25 (0x66FF10). lut[0] is -inf as in the
// original. The shader indexes it with floor(16 * d^2).
void buildOriginalFalloffLut(float lut[256]) noexcept;

// Per-draw additive ambient, looked up by the cell under the draw's centre.
using CellAmbientFn = void (*)(void* ctx, int cellX, int cellY, float rgb[3]);
// Whether a light at (lx, ly, lz) is kept from a draw centred at (px, py, pz) (walls between): those
// lights are not given to the draw. Null: none are.
using BlockedFn = bool (*)(void* ctx, float lx, float ly, float lz, float px, float py, float pz);

struct RelightStats {
    std::uint32_t inlineDraws = 0;
    std::uint32_t litDraws = 0;
    std::uint32_t lights = 0;
    std::uint32_t maxLightsOnDraw = 0;
    std::uint32_t overflowDraws = 0;  // draws with more lights in reach than a list holds (the rest added per vertex)
};

// What relightCommands keeps from one frame to the next, so a draw is lit again only when its own
// bytes or something in its reach changed: the frame's lights in slots that stay theirs while they
// live (a light gone leaves a dark one in its slot; a draw's list of slots stays true), and the last
// frame's lit stream with each draw's place in it. A draw is taken from there when its bytes are the
// same (by a 128-bit sum of them) and no light came, went or moved in its reach, no cell told by
// touch() lies there - and, for a draw with light added into its vertices (water, a list that
// overflowed), none of those lights changed its brightness. The same bytes as lighting it again: checked
// with DK2_RELIGHT_VERIFY=1 (every reused draw lit again and compared; mismatches to stderr).
// The caller passes the same `out` each frame, as the last call left it.
// It also holds the kept draws (DK2M_COMMAND_KEEP): the app's KEEP commands end here; a kept draw goes
// to the host lit - whole (KEEP, one draw) when it is first drawn or its vertices' light changed, its
// lighting alone (KEPT_LIGHTS) when only its list did - and nothing at all while nothing changed.
class RelightCache {
public:
    RelightCache();
    ~RelightCache();
    // The cell's wall or ambient changed (what the callbacks answer by): the draws in its reach are lit again.
    void touch(int cellX, int cellY);
    void clear();  // everything is lit again
    void newHost();  // a host that holds nothing: every kept draw is sent to it again when next drawn
    // A kept draw's box (world XY) added to lo/hi; false: no such draw.
    bool keptBounds(std::uint32_t id, float lo[2], float hi[2]) const;
    bool lightAll = false;  // every draw lit every frame, to compare (DK2_RELIGHT_ALL)
    std::uint32_t reused = 0, relit = 0;  // the last frame's draws
    struct Impl;
    std::unique_ptr<Impl> impl;
};

// World-space XY bounds of every DRAW_MESH_INLINE vertex in `in`, of the draws its KEEP commands
// bring and - with `cache` - of the kept ones it draws. Leaves lo/hi untouched when there are
// none; false on a malformed stream.
bool inlineDrawBoundsXY(const std::uint8_t* in, std::size_t bytes, std::uint32_t commands,
                        float lo[2], float hi[2], const RelightCache* cache = nullptr) noexcept;

// Rewrites `in` (a sequence of DK2M commands, `commands` of them) into `out`:
// one LIGHTS_SET is prepended, every DRAW_MESH_INLINE gets the LIT flag, the
// global + cell ambient, up to 24 of the strongest overlapping lights and an
// RGB-zero base colour (alpha kept); lights beyond the 24 are added to the
// vertices' base colour here, so none is lost. Water (LIQUID_WATER draws) is
// lit wholly here, a vertex at a time. Other commands are copied unchanged.
// Returns false (out cleared) on a malformed stream or too many lights.
bool relightCommands(const std::uint8_t* in, std::size_t bytes, std::uint32_t commands,
                     const std::vector<PointLight>& lights, const LightingParams& params,
                     CellAmbientFn ambientAt, void* ambientCtx,
                     std::vector<std::uint8_t>& out, std::uint32_t& outCommands,
                     RelightStats* stats = nullptr, BlockedFn blocked = nullptr, void* blockedCtx = nullptr,
                     RelightCache* cache = nullptr);

// Some bytes in 128 bits (not a cryptographic sum): what the lighting knows a draw's bytes by, and a
// kept draw's maker may know its own by.
void contentSum(const std::uint8_t* p, std::size_t n, std::uint64_t& a, std::uint64_t& b) noexcept;

// Drops TEXTURE_UPDATE commands whose (texture id, pixel content) the
// consumer already received in this session; `sent` holds the content hash per
// id and must be cleared when the consumer session changes. Valid only when
// every published frame is consumed (one publication in flight).
// When nothing is dropped `out` is left empty and outCommands == commands: the stream is `in` itself,
// not copied. With `strike` (the same bytes as `in`, the caller's to change) nothing is ever copied:
// a dropped command becomes DK2M_COMMAND_NONE where it lies.
bool filterRepeatedUploads(const std::uint8_t* in, std::size_t bytes, std::uint32_t commands,
                           std::unordered_map<std::uint32_t, std::uint64_t>& sent,
                           std::vector<std::uint8_t>& out, std::uint32_t& outCommands, std::uint8_t* strike = nullptr);

}  // namespace dk2::render
