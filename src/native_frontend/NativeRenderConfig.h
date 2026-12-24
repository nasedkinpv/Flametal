#pragma once
// Native render configuration: TOML files layered in order (base config,
// then each enabled mod). Every key is optional; a later file overrides only
// the keys it sets. Schema and defaults: config/native-render.toml.
#include "dk2_render/NativeLighting.h"
#include "dk2_render/Relief.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <map>
#include <string>
#include <tuple>
#include <vector>

namespace native_render_config {

struct BackdropTerrain {
    std::string top, wall, floor;  // texture names (no mip suffix); empty = not drawn
    bool liquid = false;
    bool emissive = false;
    // An animated floor: `frames` textures named like `floor` with its trailing
    // number counting up (Water0..Water31), shown at `fps`.
    std::uint32_t frames = 0;
    double fps = 0;
};

// [relief] (the `relief` mod) and its [[relief.group]]s: normal maps and gloss on the named textures
// (dk2_render/Relief.h; drawn by the host, HostCore.h).
using ReliefSettings = dk2::render::ReliefConfig;

struct BackdropSettings {
    bool enabled = false;
    std::uint32_t mip = 0;                      // texture cache mip (0 = full size)
    std::string bank;                           // wall texture between ground and liquids
    bool modernLiquids = true;                  // modern water/lava shading (DK2LiquidShader.metal)
    float waterAlpha = 0.55f;                   // modern water's opacity at the banks (over the bed pieces)
    float deepWaterAlpha = 0.97f;               // ... and a few tiles out (deep water, no bed)
    float waterTint[3] = {1.0f, 1.0f, 1.0f};    // modern water's colour, multiplied
    float lavaTint[3] = {1.0f, 1.0f, 1.0f};     // modern lava's colour, multiplied (it stays self-lit)
    float lavaGlow = 1.0f;                      // how hot the modern lava's veins burn, 0..2
    float waterFoam = 0.5f;                     // foam where modern water meets its bank, 0 (none) .. 1
    float lavaCrust = 0.5f;                     // cooled crust where modern lava meets its bank, 0 (none) .. 1
    BackdropTerrain defaultSolid, defaultOpen;  // for terrain ids without their own entry
    std::map<int, BackdropTerrain> terrain;     // by Terrain.kwd id
};

// The fog of war's look ([fog]). "original": unexplored tiles are the
// Fog Of War terrain (plain rock blocks), as DKII-DX.exe draws them.
// "modern": the same blocks under drifting, softly edged mist.
struct FogSettings {
    std::string style = "original";       // "original" | "modern"
    float color[3] = {0.020f, 0.018f, 0.016f};  // the fog's colour (0..1): what lies deep in it, and the mist
    float mist[3] = {-1.0f, -1.0f, -1.0f};      // the drifting layers' own colour (lighter: wisps show); below 0 = `color`
    float wisps = 0.45f;                  // how far the mist thins between its wisps, 0 (even) .. 1 (clear gaps)
    float opacity = 0.95f;                // over a fully fogged tile
    float speed = 0.06f;                  // drift, tiles per second
    float scale = 0.22f;                  // mist texture repeats per tile
    float height = 0.12f;                 // above the block tops (tiles)
    float layers = 2;                     // drifting layers, 1..3
    float glow[3] = {0.09f, 0.06f, 0.035f};  // the explored edge's rim (0 = none)
    float edge = 0.4f;                    // the mist's thickness on the first fogged tile, 0..1
    float depth = 4.0f;                   // tiles into the fog until it hides everything
};

// The ceiling seen from inside a creature ([ceiling]). The original has one: a height field a tile
// (CPCEngineInterface 0x5A1CA0 from CBridge 0x43C310, texture "Ceiling"), at the blocks' tops along
// the walls and at every tile's corners, half a tile higher in a tile's middle. NATIVE POLICY: drawn
// only while the camera is in a body (the original keeps it in the scene, unseen from above), and
// by default in a shape of ours - one vault over open space, higher the farther from a wall, so a
// hall is tall and the Dungeon Heart's arches stand under it (the original's cuts through them).
struct CeilingSettings {
    bool enabled = true;
    std::string shape = "vault";          // "vault" (ours) | "original": every tile its own shallow vault
    float rise = 0.5f;                    // "original": tiles from the blocks' tops to a tile's middle (the original's 0.5)
    float span = 1.2f;                    // "vault": tiles from the blocks' tops to its top, `reach` tiles from the nearest wall
    float reach = 3.0f;
    float repeat = 1.0f;                  // the texture's repeats a tile (policy: the original's is not decoded)
    std::string texture = "Ceiling";      // the engine texture's name
    bool operator==(const CeilingSettings& o) const {
        return enabled == o.enabled && shape == o.shape && rise == o.rise && span == o.span && reach == o.reach && repeat == o.repeat &&
               texture == o.texture;
    }
};

// Visual effects' look ([effects]): modern = soft round sprites that fade
// into the floor, blended ones drawn back to front after the opaque scene;
// false = the classic camera-facing quads.
struct EffectsSettings {
    bool modern = true;
};

// [glow] (the `glow` mod): how the light a creature carries (Creatures.kwd's, or a mod's light_* keys) is shown.
// NATIVE PRESENTATION throughout; off, the light alone as before. A creature's entry ([glow.creature."Name"]):
struct GlowCreature {
    // Where on its body the light is: the point of its model nearest this as it stands idle - tiles to its
    // right, forward, and up from its feet - followed through its moves (a staff's head, a tail, a censer).
    float at[3] = {0.0f, 0.0f, 0.5f};
    bool attached = true;        // false: at that place by its heading alone, whatever its limbs do
    float halo = 0.3f;           // the halo round it: its radius, tiles (0: none)
    float brightness = 1.0f;     // ... and how bright
    float core = -1.0f;          // the bright point in it: its radius (below 0: a third of the halo's; 0: none)
    float emissive = 0.8f;       // how brightly the body glows by itself at the light
    float reach = 0.3f;          // ... fading out this far from it (tiles); a shadow's ray stops as far short of the light
    std::string flicker;         // "steady", "flame", "pulse", "twinkle"; empty: by its light_flags (0x2 flame, 0x4 pulse)
    float rate = 1.0f;           // the flicker's speed
    float depth = 1.0f;          // ... and how deep it goes (0: steady)
    float motes = 0.0f;          // sparks it sheds a second (0: none)
    float moteLife = 1.6f;       // a spark's seconds
    float moteRise = -0.12f;     // tiles a second up (below 0: it sinks)
    float moteSize = 0.03f;      // its radius
    float moteSpread = 0.12f;    // how far from the light they start
    bool shadows = true;         // its light casts shadows ([glow] shadows too)
    float color[3] = {-1.0f, -1.0f, -1.0f};  // the halo's and sparks' own colour (below 0: the light's)
    bool operator==(const GlowCreature& o) const {
        return std::equal(at, at + 3, o.at) && std::equal(color, color + 3, o.color) &&
               std::tie(attached, halo, brightness, core, emissive, reach, flicker, rate, depth, motes, moteLife, moteRise, moteSize, moteSpread, shadows) ==
               std::tie(o.attached, o.halo, o.brightness, o.core, o.emissive, o.reach, o.flicker, o.rate, o.depth, o.motes, o.moteLife, o.moteRise, o.moteSize,
                        o.moteSpread, o.shadows);
    }
};
struct GlowSettings {
    bool enabled = false;
    float halo = 1.0f;            // every halo's brightness, multiplied
    float motes = 1.0f;           // every creature's sparks, multiplied
    bool shadows = true;          // the carried lights that ask to, cast
    std::map<std::string, GlowCreature> creatures;  // by Creatures.kwd name
    bool operator==(const GlowSettings& o) const { return enabled == o.enabled && halo == o.halo && motes == o.motes && shadows == o.shadows && creatures == o.creatures; }
};

// [audio]: how the game sounds (native_game/Audio); the samples are the original's.
struct AudioSettings {
    float volume = 1.0f;          // everything
    float speech = 1.0f, effects = 0.8f, music = 0.35f, interface = 0.7f;
    float hearTiles = 14.0f;      // effects fade out linearly to this distance from the camera
    float sameTiles = 3.0f;       // one sound set off many times at once, each within this of another: played once (below 0: each)
    std::string musicTrack = "1"; // unused: each level plays its own (Sounds::playMusic)
};

struct RenderSettings {
    dk2::render::LightingParams lighting;
    FogSettings fog;
    EffectsSettings effects;
    CeilingSettings ceiling;
    AudioSettings audio;
    GlowSettings glow;
    std::map<int, std::array<float, 3>> terrainLightColor;  // per Terrain.kwd id, replaces terrain_light
    std::map<int, float> terrainLightRadius, terrainLightIntensity;  // per id, replace [lighting.terrain] radius / intensity
    BackdropSettings backdrop;
    ReliefSettings relief;
};

// Overlays the keys found in `path` onto `settings`. On error `settings` is
// left unchanged and `error` names the file and the problem.
bool overlay(const char* path, RenderSettings& settings, std::string& error);

}  // namespace native_render_config
