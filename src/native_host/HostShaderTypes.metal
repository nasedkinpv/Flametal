// The host core's shader types: what the world pass (HostShaders.metal) and
// the shadow passes (HostShadows.metal) both read from a frame's buffer.
// CMakeLists.txt puts this file in front of each of them; the sources are
// compiled when the core starts (HostRenderer.mm), so there is no metallib
// to ship.
#include <metal_stdlib>
using namespace metal;

struct Camera {  // DK2MCameraSetCommand: view_proj and the piecewise depth
    float4x4 viewProj;
    float zMul2, zAdd2;   // near branch, linear
    float zAdd3, zMul3F;  // far branch, hyperbolic
    float farThreshold;   // view z above it takes the far branch
    float depthCap;
    float time;        // the host's clock for liquids
    uint posedBase;    // the frame's first posed vertex: a posed one's tangent is tangents[vertex - posedBase]
    // The liquids' shore (DK2MLiquidShoreCommand): its map's texels a tile,
    // and how much foam the water and crust the lava take (0: none).
    float shoreCells, waterFoam, lavaCrust, pad1;
    float4 eye;  // the camera's place (xyz): the relief's highlights
    // Walls' shadows where nothing is traced (HostShaders.metal wallShadow): their strength (0: none), the blocks'
    // tops (z), the map's width and height in tiles.
    float4 walls;
};

struct LightsHeader {  // DK2MLightsSetCommand and its falloff table
    uint count;
    float ambientR, ambientG, ambientB;
    float lut[256];
};

struct Light {  // DK2MLight
    packed_float3 position;
    packed_float3 color;
    float distSqLimit, attenScale, facingScale;
    float noShadow, fill, glow;  // fill: a terrain fill light; glow: a carried light shown as its bearer's glow (below)
};

// A light a creature carries, shown as its body's glow (FrameProtocol.h DK2MLight.glow, config [glow]; NATIVE
// PRESENTATION): `glow` holds how far round the light the body glows by itself (tiles) and how bright.
static float glowReach(float glow) { return glow - 4.0f * floor(glow * 0.25f); }
static float glowEmissive(float glow) { return floor(glow * 0.25f) / 64.0f; }
// How far short of a light a shadow's way to it stops: a torch's fixture, or the glowing body that bears it.
static float lightSkip(device const Light &light) { return max(0.15f, glowReach(light.glow)); }
// The shadow of such a light (NATIVE PRESENTATION). The other casters' shadows darken a pixel whole, by their own
// light's term - made for torches, all one colour and much alike. A glow is any colour and may be far the strongest
// light about, or lost among torches: its shadow is what the pixel keeps once its light is gone - a channel at a time,
// (the casters' light that still reaches it + the rest) / (that + the glow's kept from it). So in its shadow a place
// lit by torches too stays as bright as the torches make it, and not the glow's colour. `kGlowShadowRest`: the light
// that is not the casters' (the ambient, the terrain's fill), not known where shadows are made - a guess.
constant float kGlowShadowRest = 0.6f;
static float3 glowShadow(float3 kept, float3 lost, float maxDarkness) {
    return max((kept + kGlowShadowRest) / (kept + lost + kGlowShadowRest), 1.0f - maxDarkness);
}
// What a point of its bearer's body has of its glow by itself: the light's colour, whole at the light and none `reach` away.
static float3 ownGlow(float3 position, device const Light &light) {
    const float reach = glowReach(light.glow);
    if (reach <= 0.0f) return float3(0.0f);
    const float near = saturate(1.0f - distance(float3(light.position), position) / reach);
    return min(float3(light.color), 1.0f) * (glowEmissive(light.glow) * near * near);
}

// One of the original's point lights at a point facing `normal` (Obj57BCB0 calculateLighting), before
// it is clipped at the light's whole colour: (r2 - d2) x lut x (n . (L - P)); 0 out of reach or facing
// away. The engine's table, lut[floor(16 d2)] = 0.25 + 16 / floor(16 d2), steps by 1/16 of a tile
// squared - lit per pixel those steps are rings round a light near a surface. NATIVE PRESENTATION:
// its curve, 0.25 + 1 / d2 (equal at each step's start; under the light, where the table held -inf,
// the whole light). The one formula of the world pass, the shadows and the CPU's (NativeLighting.cpp
// addLight, which mirrors it).
static float lightFactor(float3 position, float3 normal, device const Light &light) {
    const float3 d = position - float3(light.position);
    const float d2 = dot(d, d);
    if (!(d2 < light.distSqLimit) || d2 >= 16.0f) return 0.0f;
    if (d2 < 1e-6f) return 1e6f;
    const float facing = dot(normal, -d) * light.facingScale;
    if (facing <= 0.0f) return 0.0f;
    return (light.distSqLimit - d2) * (0.25f + 1.0f / d2) * light.attenScale * facing;
}

struct MeshVertex {  // DK2MMeshVertex
    packed_float3 position;
    packed_float3 normal;
    float u, v;
    uint baseColor;
};

// The engine's piecewise depth: the matrix row only covers the far
// (hyperbolic) branch, near geometry takes the linear one. `clip` is
// viewProj * world; returns it with that depth.
static float4 engineDepth(constant Camera &camera, float4 clip) {
    const float viewZ = clip.w;
    const float depth = camera.farThreshold < viewZ ? camera.zAdd3 - camera.zMul3F / viewZ : camera.zMul2 * viewZ + camera.zAdd2;
    clip.z = min(depth, camera.depthCap) * viewZ;
    return clip;
}

// One triangle over the whole target, for the full-screen passes.
struct ScreenVaryings {
    float4 position [[position]];
    float2 uv;  // from the top left
};

