// The WebGPU host's shaders (WGSL): the world pass, the interface and bloom - the Metal host's
// (src/native_host/HostShaders.metal) carried over formula for formula; keep them in step until
// both come from one source (plans/portability.md).

struct Camera {  // the Metal host's Camera: DK2MCameraSetCommand plus the host's
    viewProj: mat4x4<f32>,
    zMul2: f32, zAdd2: f32,   // near branch, linear
    zAdd3: f32, zMul3F: f32,  // far branch, hyperbolic
    farThreshold: f32,
    depthCap: f32,
    time: f32,
    posedBase: u32,  // the frame's first posed vertex: a posed one's tangent is tangents[vertex - posedBase]
    shoreCells: f32, waterFoam: f32, lavaCrust: f32, pad1: f32,
    eye: vec4<f32>,
    walls: vec4<f32>,  // walls' shadows (wallShadow): their strength (0: none), the blocks' tops, the map's width and height
};
struct LightsHeader { count: u32, ambientR: f32, ambientG: f32, ambientB: f32 };

@group(0) @binding(0) var<uniform> camera: Camera;
@group(0) @binding(1) var<storage, read> lightsHeader: LightsHeader;
@group(0) @binding(2) var<storage, read> lights: array<u32>;    // DK2MLight, 12 words each
@group(0) @binding(3) var<storage, read> draws: array<u32>;     // MeshDraw, 22 words each
@group(0) @binding(4) var<storage, read> vertices: array<u32>;  // DK2MMeshVertex, 9 words each
@group(0) @binding(5) var smp: sampler;                          // repeat, trilinear, anisotropic
@group(0) @binding(6) var shoreMap: texture_2d<f32>;
@group(0) @binding(7) var clampSmp: sampler;
@group(1) @binding(0) var tex: texture_2d<f32>;
@group(2) @binding(0) var reliefMap: texture_2d<f32>;  // relief pipelines only (meshReliefFragment); a model's normal map (modelFragment)
@group(3) @binding(0) var surfaceMap: texture_2d<f32>;  // a model's: occlusion, roughness, metal (modelFragment)
@group(0) @binding(8) var<storage, read> tangents: array<vec4<f32>>;  // the posed vertices' (poseClips), from posedBase
@group(0) @binding(9) var wallMap: texture_2d<f32>;  // the map's solid blocks, a texel a tile (DK2M_COMMAND_WALL_MAP)

const kLightWords: u32 = 12u;
const kDrawWords: u32 = 22u;
const kVertexWords: u32 = 9u;

fn f(words: u32) -> f32 { return bitcast<f32>(words); }
fn lightF(i: u32, k: u32) -> f32 { return f(lights[i * kLightWords + k]); }
fn drawWord(d: u32, k: u32) -> u32 { return draws[d * kDrawWords + k]; }

fn unpackColor(value: u32) -> vec4<f32> {  // ARGB
    return vec4<f32>(f32((value >> 16u) & 0xFFu), f32((value >> 8u) & 0xFFu), f32(value & 0xFFu), f32((value >> 24u) & 0xFFu)) / 255.0;
}

// The engine's piecewise depth (HostShaderTypes.metal engineDepth).
fn engineDepth(clipIn: vec4<f32>) -> vec4<f32> {
    var clip = clipIn;
    let viewZ = clip.w;
    let depth = select(camera.zMul2 * viewZ + camera.zAdd2, camera.zAdd3 - camera.zMul3F / viewZ, camera.farThreshold < viewZ);
    clip.z = min(depth, camera.depthCap) * viewZ;
    return clip;
}

// One of the original's point lights before its clip (HostShaderTypes.metal lightFactor).
fn lightFactor(position: vec3<f32>, normal: vec3<f32>, i: u32) -> f32 {
    let d = position - vec3<f32>(lightF(i, 0u), lightF(i, 1u), lightF(i, 2u));
    let d2 = dot(d, d);
    let limit = lightF(i, 6u);
    if (!(d2 < limit) || d2 >= 16.0) { return 0.0; }
    if (d2 < 1e-6) { return 1e6; }
    let facing = dot(normal, -d) * lightF(i, 8u);
    if (facing <= 0.0) { return 0.0; }
    return (limit - d2) * (0.25 + 1.0 / d2) * lightF(i, 7u) * facing;
}

// A light a creature carries, shown as its body's glow (FrameProtocol.h DK2MLight.glow, word 11; config [glow];
// HostShaderTypes.metal glowReach, glowEmissive, lightSkip, ownGlow - formula for formula; NATIVE PRESENTATION).
fn glowReach(glow: f32) -> f32 { return glow - 4.0 * floor(glow * 0.25); }
fn glowEmissive(glow: f32) -> f32 { return floor(glow * 0.25) / 64.0; }
// How far short of a light a shadow's way to it stops: a torch's fixture, or the glowing body that bears it.
fn lightSkip(i: u32) -> f32 { return max(0.15, glowReach(lightF(i, 11u))); }
// The shadow of such a light: what the pixel keeps once its light is gone, a channel at a time (HostShaderTypes.metal
// glowShadow: the casters' light that still reaches it + the rest, over that + the glow's kept from it).
const kGlowShadowRest: f32 = 0.6;
fn glowShadow(kept: vec3<f32>, lost: vec3<f32>, maxDarkness: f32) -> vec3<f32> {
    return max((kept + kGlowShadowRest) / (kept + lost + kGlowShadowRest), vec3<f32>(1.0 - maxDarkness));
}
// What a point of its bearer's body has of its glow by itself: the light's colour, whole at the light and none `reach` away.
fn ownGlow(position: vec3<f32>, i: u32) -> vec3<f32> {
    let glow = lightF(i, 11u);
    let reach = glowReach(glow);
    if (reach <= 0.0) { return vec3<f32>(0.0); }
    let near = saturate(1.0 - distance(vec3<f32>(lightF(i, 0u), lightF(i, 1u), lightF(i, 2u)), position) / reach);
    return min(vec3<f32>(lightF(i, 3u), lightF(i, 4u), lightF(i, 5u)), vec3<f32>(1.0)) * (glowEmissive(glow) * near * near);
}

// Walls' shadows without ray tracing (HostShaders.metal wallShadow, formula for formula; NATIVE PRESENTATION).
const kWallSoft: f32 = 0.12;
const kWallSkip: f32 = 0.06;
const kWallMaxDarkness: f32 = 0.7;

// How much of the way from `p` to the light at `l` lies inside the blocks: 0 clear .. 1 shadowed.
fn wallBlocked(p: vec3<f32>, n: vec3<f32>, l: vec3<f32>, skipAtLight: f32) -> f32 {
    let toLight = l - p;
    let dist = length(toLight);
    if (dist <= skipAtLight + 0.05) { return 0.0; }
    let dir = toLight / dist;
    let a = p + n * select(0.02, -0.02, dot(n, dir) < 0.0);
    let len = dist - skipAtLight;
    let d = dir.xy * len;
    let dz = dir.z * len;
    let cap = camera.walls.y;
    let size = vec2<i32>(camera.walls.zw);
    var cell = vec2<i32>(floor(a.xy));
    let stepBy = vec2<i32>(select(-1, 1, d.x >= 0.0), select(-1, 1, d.y >= 0.0));
    let inv = 1.0 / max(abs(d), vec2<f32>(1e-6));
    let ahead = vec2<f32>(cell) + 1.0 - a.xy;
    let behind = a.xy - vec2<f32>(cell);
    var next = vec2<f32>(select(behind.x, ahead.x, d.x >= 0.0), select(behind.y, ahead.y, d.y >= 0.0)) * inv;
    let skip = kWallSkip / len;
    var t0 = 0.0;
    var inside = 0.0;
    for (var i = 0; i < 12; i++) {
        let t1 = min(min(next.x, next.y), 1.0);
        if (cell.x >= 0 && cell.y >= 0 && cell.x < size.x && cell.y < size.y && textureLoad(wallMap, cell, 0).r > 0.5) {
            var s0 = max(t0, skip);
            var s1 = t1;
            if (dz > 1e-6) { s0 = max(s0, (cap - a.z) / dz); }
            else if (dz < -1e-6) { s1 = min(s1, (cap - a.z) / dz); }
            else if (a.z <= cap) { s1 = s0; }
            inside += max(s1 - s0, 0.0) * len;
            if (inside >= kWallSoft) { break; }
        }
        if (t1 >= 1.0) { break; }
        if (next.x < next.y) { cell.x += stepBy.x; next.x += inv.x; }
        else { cell.y += stepBy.y; next.y += inv.y; }
        t0 = t1;
    }
    return smoothstep(0.0, kWallSoft, inside);
}

// What a lit pixel keeps of its colour: 1 less the casting lights the walls keep from it, as traced shadows take them.
fn wallShadow(position: vec3<f32>, normalIn: vec3<f32>, d: u32) -> vec3<f32> {
    if (camera.walls.x <= 0.0) { return vec3<f32>(1.0); }
    let normal = normalize(normalIn);
    var darkness = 0.0;
    var kept = vec3<f32>(0.0);
    var lost = vec3<f32>(0.0);
    let count = min(drawWord(d, 5u) & 0xFFFFu, 24u);
    for (var s = 0u; s < count; s++) {
        let index = (drawWord(d, 6u + s / 2u) >> ((s & 1u) * 16u)) & 0xFFFFu;
        if (index >= lightsHeader.count) { continue; }
        if (lightF(index, 9u) != 0.0) { break; }  // word 9, it casts none: the list has its casters first (NativeLighting.cpp)
        let color = vec3<f32>(lightF(index, 3u), lightF(index, 4u), lightF(index, 5u));
        let reaches = min(lightFactor(position, normal, index), 1.0);
        let term = reaches * max(color.r, max(color.g, color.b));
        if (term <= 0.004) { continue; }
        let blocked = wallBlocked(position, normal, vec3<f32>(lightF(index, 0u), lightF(index, 1u), lightF(index, 2u)), lightSkip(index));
        if (lightF(index, 11u) != 0.0) {  // a creature's glow
            lost += color * (reaches * blocked);
            kept += color * (reaches * (1.0 - blocked));
            continue;
        }
        kept += color * (reaches * (1.0 - blocked));
        darkness += term * blocked;
        if (camera.walls.x * darkness >= kWallMaxDarkness) { break; }  // as dark as it gets
    }
    return (1.0 - min(kWallMaxDarkness, camera.walls.x * darkness)) * glowShadow(kept, lost, kWallMaxDarkness);
}

struct MeshVaryings {
    @builtin(position) position: vec4<f32>,
    @location(0) color: vec4<f32>,
    @location(1) uv: vec2<f32>,
    @location(2) world: vec2<f32>,                   // liquids: world XY; soft particles: the height in x
    @location(3) @interpolate(flat) time: f32,
    @location(4) @interpolate(flat) flags: u32,
    @location(5) @interpolate(flat) shore: vec2<f32>,
    // Relief (MeshDraw flag 1 << 30): world position and normal for the lights done per pixel, and
    // the draw (its lights, tint, relief). `color` is then the vertex's unclamped light.
    @location(6) reliefPosition: vec3<f32>,
    @location(7) reliefNormal: vec3<f32>,
    @location(8) @interpolate(flat) draw: u32,
};

@vertex
fn meshVertex(@builtin(vertex_index) vertexID: u32, @builtin(instance_index) drawID: u32) -> MeshVaryings {
    return meshVertexAt(vertexID, drawID, false);
}
@vertex
fn meshReliefVertex(@builtin(vertex_index) vertexID: u32, @builtin(instance_index) drawID: u32) -> MeshVaryings {
    return meshVertexAt(vertexID, drawID, true);
}

// `relief`: the terrain fill lights alone (a relief draw's own lights are done per pixel).
fn meshVertexAt(vertexID: u32, drawID: u32, relief: bool) -> MeshVaryings {
    let v = vertexID * kVertexWords;
    let position = vec3<f32>(f(vertices[v]), f(vertices[v + 1u]), f(vertices[v + 2u]));
    let normal = vec3<f32>(f(vertices[v + 3u]), f(vertices[v + 4u]), f(vertices[v + 5u]));
    let base = unpackColor(vertices[v + 8u]);
    let flags = drawWord(drawID, 4u);
    let tint = unpackColor(drawWord(drawID, 3u));
    var lit = base.rgb + vec3<f32>(f(drawWord(drawID, 0u)), f(drawWord(drawID, 1u)), f(drawWord(drawID, 2u)));
    if ((flags & 1u) != 0u) {  // LIT: the frame's ambient and the draw's lights
        lit += vec3<f32>(lightsHeader.ambientR, lightsHeader.ambientG, lightsHeader.ambientB);
        let words = drawWord(drawID, 5u);
        let count = min(words & 0xFFFFu, 24u);
        for (var s = 0u; s < count; s++) {
            let index = (drawWord(drawID, 6u + s / 2u) >> ((s & 1u) * 16u)) & 0xFFFFu;
            if (index >= lightsHeader.count || (relief && lightF(index, 10u) == 0.0)) { continue; }  // word 10: fill
            let factor = lightFactor(position, normal, index);
            if (factor <= 0.0) { continue; }
            lit += vec3<f32>(lightF(index, 3u), lightF(index, 4u), lightF(index, 5u)) * min(factor, 1.0);
        }
        // The glow its creature carries (DK2M_LIGHT_COUNT_GLOW, after its lights; config [glow]): the body near it glows by itself.
        if ((words & 0x80000000u) != 0u && count < 24u) {
            let g = (drawWord(drawID, 6u + count / 2u) >> ((count & 1u) * 16u)) & 0xFFFFu;
            if (g < lightsHeader.count) { lit += ownGlow(position, g); }
        }
    }
    var out: MeshVaryings;
    out.position = engineDepth(camera.viewProj * vec4<f32>(position, 1.0));
    // KEEP_HUE: light over 1 scaled down whole, not clipped a channel at a time.
    let peak = max(lit.r, max(lit.g, lit.b));
    if ((flags & 16384u) != 0u && peak > 1.0) { lit /= peak; }
    // VERTEX_SHADE: the vertex alpha is the light it keeps, not opacity.
    let shade = (flags & 32768u) != 0u;
    out.color = vec4<f32>(saturate(lit) * tint.rgb * select(1.0, base.a, shade), select(base.a, 1.0, shade) * tint.a);
    if (relief) { out.color = vec4<f32>(lit, base.a); }  // the rest (tint, VERTEX_SHADE) in meshReliefFragment
    out.reliefPosition = position;
    out.reliefNormal = normal;
    out.draw = drawID;
    out.uv = vec2<f32>(f(vertices[v + 6u]), f(vertices[v + 7u]));
    out.world = vec2<f32>(0.0);
    out.shore = vec2<f32>(0.0);
    if ((flags & (2048u | 4096u)) != 0u) {  // LIQUID_WATER, LIQUID_LAVA
        out.world = position.xy;
        if ((flags & 65536u) != 0u) {  // LIQUID_SHORE
            out.shore = vec2<f32>(camera.shoreCells, select(camera.waterFoam, camera.lavaCrust, (flags & 4096u) != 0u));
        }
    }
    if ((flags & 8192u) != 0u) { out.world = vec2<f32>(position.z, 0.0); }  // SOFT_PARTICLE
    out.time = camera.time;
    out.flags = flags;
    return out;
}

// Water and lava (HostShaders.metal liquid): NATIVE PRESENTATION.
fn liquidHash(pIn: vec2<f32>) -> f32 {
    var p = fract(pIn * vec2<f32>(127.1, 311.7));
    p += dot(p, p + 19.19);
    return fract(p.x * p.y);
}
fn liquidNoise(p: vec2<f32>) -> f32 {
    let i = floor(p);
    let fr = fract(p);
    let u = fr * fr * (3.0 - 2.0 * fr);
    let a = liquidHash(i);
    let b = liquidHash(i + vec2<f32>(1.0, 0.0));
    let c = liquidHash(i + vec2<f32>(0.0, 1.0));
    let d = liquidHash(i + vec2<f32>(1.0, 1.0));
    return mix(mix(a, b, u.x), mix(c, d, u.x), u.y);
}
// Gradients outside uniform control flow are not allowed in WGSL: liquids sample at level 0
// explicitly through textureSampleGrad with the pixel's own derivatives (taken up front).
fn sampleAt(uv: vec2<f32>, ddx: vec2<f32>, ddy: vec2<f32>) -> vec3<f32> { return textureSampleGrad(tex, smp, uv, ddx, ddy).rgb; }
fn seamless(uv: vec2<f32>, repeats: bool, ddx: vec2<f32>, ddy: vec2<f32>) -> vec3<f32> {
    if (repeats) { return sampleAt(uv, ddx, ddy); }
    let fr = fract(uv);
    let w = smoothstep(vec2<f32>(0.0), vec2<f32>(0.10), min(fr, 1.0 - fr));
    return sampleAt(uv, ddx, ddy) * (w.x * w.y) + sampleAt(uv + vec2<f32>(0.5, 0.0), ddx, ddy) * ((1.0 - w.x) * w.y) +
           sampleAt(uv + vec2<f32>(0.0, 0.5), ddx, ddy) * (w.x * (1.0 - w.y)) + sampleAt(uv + 0.5, ddx, ddy) * ((1.0 - w.x) * (1.0 - w.y));
}
fn liquidLuma(c: vec3<f32>) -> f32 { return dot(c, vec3<f32>(0.30, 0.59, 0.11)); }

fn liquid(world: vec2<f32>, tIn: f32, lit: vec4<f32>, lava: bool, repeats: bool, shore: vec2<f32>, ddx: vec2<f32>, ddy: vec2<f32>) -> vec4<f32> {
    var t = tIn;
    var bank = vec2<f32>(1.0);
    if (shore.y > 0.0) {
        let size = vec2<f32>(textureDimensions(shoreMap));
        bank = textureSampleLevel(shoreMap, clampSmp, (world * shore.x + 0.5) / size, 0.0).rg;
    }
    if (lava) {
        let warp = vec2<f32>(liquidNoise(world * 0.21 + vec2<f32>(0.0, t * 0.011)), liquidNoise(world * 0.21 + vec2<f32>(5.2, 3.1 - t * 0.009))) - 0.5;
        let creep = vec2<f32>(t * 0.0035, t * 0.0021);
        let uv1 = world * 0.5 + warp * 0.20 + creep;
        let uv2 = vec2<f32>(world.x * 0.27 - world.y * 0.16, world.x * 0.16 + world.y * 0.27) + warp * 0.26 - creep * 0.8 + 0.31;
        let patchMask = smoothstep(0.42, 0.58, liquidNoise(world * 0.29 + vec2<f32>(11.0 + t * 0.004, 4.0)));
        let crust = mix(seamless(uv1, repeats, ddx * 0.5, ddy * 0.5), seamless(uv2, repeats, ddx * 0.32, ddy * 0.32), patchMask);
        let luma = liquidLuma(crust);
        let heat = 0.62 * liquidNoise(world * 0.14 + vec2<f32>(t * 0.013, -t * 0.008)) + 0.38 * liquidNoise(world * 0.37 - vec2<f32>(t * 0.010, t * 0.016));
        let pulse = 0.5 + 0.5 * sin(t * 0.45 + heat * 9.0);
        let glow = lit.a * 2.0;
        let vein = smoothstep(0.34, 0.80, luma);
        var c = crust * mix(0.50, 1.10, smoothstep(0.25, 0.75, heat));
        c += vec3<f32>(1.0, 0.36, 0.05) * vein * (0.10 + 0.55 * heat + 0.12 * pulse) * glow;
        c += vec3<f32>(0.16, 0.035, 0.0) * (1.0 - vein) * (0.35 + 0.65 * heat) * glow;
        c.g = min(c.g, c.r * 0.66);
        c.b = min(c.b, c.g * 0.45);
        if (bank.x < 1.0) {
            let width = min(0.14 + 0.5 * shore.y, bank.y * 0.5);
            let broad = liquidNoise(world * 1.9 + 31.0);
            let fine = liquidNoise(world * 6.3 + warp * 1.5 + 7.0);
            var scab = (1.0 - bank.x / width) * (0.35 + 1.35 * broad) + (fine - 0.5) * 0.4 - vein * 0.25;
            let strength = saturate(shore.y * 2.5);
            let seam = smoothstep(0.0, 0.10, scab) * (1.0 - smoothstep(0.10, 0.26, scab));
            scab = smoothstep(0.06, 0.30, scab) * strength;
            let grain = 0.7 + 0.6 * liquidNoise(world * 13.0);
            var rock = mix(vec3<f32>(luma), crust, 0.5) * vec3<f32>(0.30, 0.22, 0.18) * grain + vec3<f32>(0.028, 0.018, 0.014);
            rock += vec3<f32>(0.55, 0.13, 0.02) * vein * vein * (1.0 - scab) * 0.5 * glow;
            c = mix(c, rock, scab);
            c += vec3<f32>(0.95, 0.30, 0.04) * seam * (0.22 + 0.28 * heat) * glow * strength;
        }
        return vec4<f32>(c * lit.rgb, 1.0);
    }
    t *= 0.6;
    let warp = vec2<f32>(liquidNoise(world * 0.16 + t * 0.060), liquidNoise(world * 0.16 + 7.3 - t * 0.050)) - 0.5;
    let drift = vec2<f32>(t * 0.100, t * 0.055);
    let uv1 = vec2<f32>(world.x * 0.71 + world.y * 0.19, world.y * 0.71 - world.x * 0.19) + warp * 0.08 + drift;
    let uv2 = vec2<f32>(world.x * 0.37 - world.y * 0.25, world.x * 0.25 + world.y * 0.37) + 0.37 - warp * 0.06 - drift * 0.7;
    let a = seamless(uv1, repeats, ddx * 0.73, ddy * 0.73);
    let b = seamless(uv2, repeats, ddx * 0.45, ddy * 0.45);
    let ripple = mix(a, b, 0.42);
    var c = ripple * lit.rgb * clamp(1.0 + 2.8 * (liquidLuma(ripple) - 0.45), 0.5, 1.4);
    let q = world + warp * 0.9;
    let n1 = liquidNoise(q * 1.7 + vec2<f32>(t * 0.11, t * 0.07));
    let n2 = liquidNoise(vec2<f32>(q.x * 1.1 - q.y * 0.9, q.x * 0.9 + q.y * 1.1) - vec2<f32>(t * 0.09, -t * 0.06) + 3.7);
    let threads = pow(1.0 - abs(2.0 * n1 - 1.0), 7.0) + pow(1.0 - abs(2.0 * n2 - 1.0), 7.0);
    let depth = saturate((lit.a - 0.5) / 0.47);
    c += lit.rgb * threads * mix(0.10, 0.045, depth);
    c *= 0.92 + 0.16 * liquidNoise(world * 0.12 + vec2<f32>(t * 0.006, -t * 0.004));
    c *= mix(1.0, 0.62, depth);
    var alpha = lit.a;
    if (bank.x < 1.0) {
        let width = min(0.12 + 0.44 * shore.y, bank.y * 0.5);
        let breath = 0.5 + 0.5 * sin(t * 1.5 + 6.2831853 * liquidNoise(world * 0.33));
        let band = saturate(1.0 - bank.x / (width * (0.75 + 0.5 * breath)));
        let fq = world * 4.6 + warp * 2.4 + drift * 3.5;
        let l1 = liquidNoise(fq);
        let l2 = liquidNoise(vec2<f32>(fq.x * 1.36 - fq.y * 1.02, fq.x * 1.02 + fq.y * 1.36) - drift * 6.0 + 9.1);
        let lace = pow(1.0 - abs(2.0 * l1 - 1.0), 4.0) + 0.7 * pow(1.0 - abs(2.0 * l2 - 1.0), 6.0);
        let patches = smoothstep(0.25, 0.75, liquidNoise(q * 1.3 + vec2<f32>(t * 0.05, -t * 0.04)));
        var foam = band * band * (0.3 + 0.7 * patches) * (0.4 + 1.3 * lace) + smoothstep(0.72, 1.0, band + (l1 - 0.5) * 0.9) * (0.08 + 0.32 * patches) * (0.5 + lace);
        foam = saturate(foam) * saturate(shore.y * 2.5);
        c = mix(c, lit.rgb * vec3<f32>(0.70, 0.70, 0.66), foam * 0.85);
        alpha = mix(alpha, 1.0, foam * 0.35);
    }
    return vec4<f32>(c, alpha);
}

@fragment
fn meshFragment(in: MeshVaryings) -> @location(0) vec4<f32> {
    // Every sample's gradients from uniform control flow (WGSL's rule), then the branches.
    let duvx = dpdx(in.uv);
    let duvy = dpdy(in.uv);
    let dwx = dpdx(in.world);
    let dwy = dpdy(in.world);
    var color = textureSampleGrad(tex, smp, in.uv, duvx, duvy) * in.color;
    if ((in.flags & 8u) != 0u && color.a < 0.5) { discard; }  // ALPHA_TEST
    if ((in.flags & (2048u | 4096u)) != 0u) {
        color = liquid(in.world, in.time, in.color, (in.flags & 4096u) != 0u, (in.flags & 0x80000000u) != 0u, in.shore, dwx, dwy);
    }
    if ((in.flags & 8192u) != 0u) {  // effect sprites: a round soft edge, a soft fade into the floor
        let q = in.uv * 2.0 - 1.0;
        let edge = 1.0 - smoothstep(0.55, 1.0, length(q));
        let soft = saturate((-1.0 - in.world.x) / 0.2);
        let m = edge * soft;
        color.a *= m;
        if ((in.flags & 4u) != 0u) { color = vec4<f32>(color.rgb * m, color.a); }
    }
    if ((in.flags & 1u) != 0u) { color = vec4<f32>(color.rgb * wallShadow(in.reliefPosition, in.reliefNormal, in.draw), color.a); }  // LIT
    return color;
}

// Models with surface maps (FrameProtocol.h DK2M_COMMAND_TEXTURE_MAPS: a mod's skinned models; NATIVE
// PRESENTATION, graphics.model_lighting): HostShaders.metal modelVertex / modelFragment, formula for formula -
// lit per pixel by the normal map's normal in the tangents' frame; the fill and ambient per vertex, falling
// from above, kept less in creases and near the floor; the draw's own lights per pixel; highlights by the
// roughness and metal. The draw's relief words (18..21) hold the maps' factors: normal scale, occlusion,
// roughness, metallic.
const kModelMapped: u32 = 134217728u;  // 1 << 27: it has a normal map
const kModelUp: f32 = 1.3;
const kModelDown: f32 = 0.6;
const kModelGlowReach: f32 = 0.6;
const kModelBend: f32 = 1.5;
const kModelSheen: f32 = 0.08;
const kModelGlowRim: f32 = 0.35;
const kModelContact: f32 = 0.6;
const kModelContactHeight: f32 = 0.3;
// The blended pipeline's (cut-outs: the alpha test); the solid one may not discard (WebGpuCore.cpp), so the hidden
// layers of a model (hair, spines, wings) are not lit.
override modelCutout: bool = false;

struct ModelVaryings {
    @builtin(position) position: vec4<f32>,
    @location(0) color: vec4<f32>,
    @location(1) uv: vec2<f32>,
    @location(2) world: vec3<f32>,
    @location(3) normal: vec3<f32>,
    @location(4) tangent: vec4<f32>,
    @location(5) @interpolate(flat) draw: u32,
    @location(6) occlusion: f32,  // the vertex's own (its colour: FrameProtocol.h v26)
};

@vertex
fn modelVertex(@builtin(vertex_index) vertexID: u32, @builtin(instance_index) drawID: u32) -> ModelVaryings {
    let v = vertexID * kVertexWords;
    let position = vec3<f32>(f(vertices[v]), f(vertices[v + 1u]), f(vertices[v + 2u]));
    let normal = vec3<f32>(f(vertices[v + 3u]), f(vertices[v + 4u]), f(vertices[v + 5u]));
    let base = unpackColor(vertices[v + 8u]);
    var lit = vec3<f32>(f(drawWord(drawID, 0u)), f(drawWord(drawID, 1u)), f(drawWord(drawID, 2u)));
    lit += vec3<f32>(lightsHeader.ambientR, lightsHeader.ambientG, lightsHeader.ambientB);
    // A sheet seen from either side (two-sided: a wing, a cape) is lit on the side the eye is on (modelFragment's mirror).
    var lightNormal = normal;
    if ((drawWord(drawID, 4u) & 8388608u) != 0u) {
        let e = normalize(camera.eye.xyz - position);
        lightNormal -= 2.0 * min(dot(normalize(normal), e), 0.0) * e;
    }
    // The fill, and its own lights past those lit per pixel (word 5's bits 16-23: they come first; the light tier
    // lights 4 per pixel, WebGpuCore.cpp).
    let count = min(drawWord(drawID, 5u) & 0xFFFFu, 24u);
    for (var s = (drawWord(drawID, 5u) >> 16u) & 0xFFu; s < count; s++) {
        let index = (drawWord(drawID, 6u + s / 2u) >> ((s & 1u) * 16u)) & 0xFFFFu;
        if (index >= lightsHeader.count) { continue; }
        let factor = lightFactor(position, lightNormal, index);
        if (factor <= 0.0) { continue; }
        lit += vec3<f32>(lightF(index, 3u), lightF(index, 4u), lightF(index, 5u)) * min(factor, 1.0);
    }
    var out: ModelVaryings;
    out.position = engineDepth(camera.viewProj * vec4<f32>(position, 1.0));
    out.color = vec4<f32>(lit, base.a);
    out.occlusion = base.r;
    out.uv = vec2<f32>(f(vertices[v + 6u]), f(vertices[v + 7u]));
    out.world = position;
    out.normal = normal;
    out.tangent = vec4<f32>(0.0);
    if (vertexID >= camera.posedBase && vertexID - camera.posedBase < arrayLength(&tangents)) { out.tangent = tangents[vertexID - camera.posedBase]; }
    out.draw = drawID;
    return out;
}

@fragment
fn modelFragment(in: ModelVaryings) -> @location(0) vec4<f32> {
    // Every sample's gradients from uniform control flow (WGSL's rule), then the branches.
    let duvx = dpdx(in.uv);
    let duvy = dpdy(in.uv);
    let dp1 = dpdx(in.world);
    let dp2 = dpdy(in.world);
    let picture = textureSampleGrad(tex, smp, in.uv, duvx, duvy);
    let mapped = textureSampleGrad(reliefMap, smp, in.uv, duvx, duvy).rgb;
    let surface = textureSampleGrad(surfaceMap, smp, in.uv, duvx, duvy).rgb;
    let d = in.draw;
    let flags = drawWord(d, 4u);
    let tint = unpackColor(drawWord(d, 3u));
    let shade = (flags & 32768u) != 0u;  // VERTEX_SHADE: the vertex alpha is the light it keeps
    let alpha = picture.a * select(in.color.a, 1.0, shade) * tint.a;
    var n0 = normalize(in.normal);
    var n = n0;
    if ((flags & kModelMapped) != 0u) {
        var t: vec3<f32>;
        var b: vec3<f32>;
        if (dot(in.tangent.xyz, in.tangent.xyz) > 1e-8) {
            t = in.tangent.xyz - n0 * dot(n0, in.tangent.xyz);
            b = cross(n0, normalize(t)) * select(1.0, -1.0, in.tangent.w < 0.0);
        } else {  // the triangle's own: how position and UV change across the pixel (+u, and the picture's top)
            let det = duvx.x * duvy.y - duvx.y * duvy.x;
            let k = select(0.0, 1.0 / det, abs(det) > 1e-12);
            t = (dp1 * duvy.y - dp2 * duvx.y) * k;
            b = -(dp2 * duvx.x - dp1 * duvy.x) * k;
            t -= n0 * dot(n0, t);
            b -= n0 * dot(n0, b);
        }
        var m = mapped * 2.0 - 1.0;
        let scale = f(drawWord(d, 18u));
        m = vec3<f32>(m.xy * scale, max(m.z, 0.05));
        if (dot(t, t) > 1e-16 && dot(b, b) > 1e-16) { n = normalize(normalize(t) * m.x + normalize(b) * m.y + n0 * m.z); }
    }
    // A two-sided sheet seen from its back: lit as the side the eye is on, its normal mirrored in the plane across
    // the line of sight (one seen edge-on keeps its own: no jump as a wing turns over).
    if ((flags & 8388608u) != 0u) {
        let e = normalize(camera.eye.xyz - in.world);
        let back = min(dot(n0, e), 0.0);
        n0 = normalize(n0 - 2.0 * back * e);
        n = normalize(n - 2.0 * back * e);
    }
    // The picture's occlusion, and the vertex's own (its colour; FrameProtocol.h v26).
    let occlusion = mix(1.0, surface.r, f(drawWord(d, 19u))) * in.occlusion;
    let roughness = clamp(surface.g * f(drawWord(d, 20u)), 0.05, 1.0);
    let metal = saturate(surface.b * f(drawWord(d, 21u)));
    let alpha2 = roughness * roughness * roughness * roughness;
    let shininess = clamp(2.0 / alpha2 - 2.0, 1.0, 512.0);  // Blinn-Phong's for GGX's roughness
    let norm = (shininess + 8.0) / (8.0 * 3.14159265) * mix(kModelSheen, 1.0, metal);
    let up = vec3<f32>(0.0, 0.0, -1.0);
    let v = normalize(camera.eye.xyz - in.world);
    // Near the floor (world z -1, up negative) the floor hides half the even light.
    let contact = select(mix(kModelContact, 1.0, smoothstep(0.0, kModelContactHeight, -1.0 - in.world.z)), 1.0, (flags & 16777216u) != 0u);
    let even = in.color.rgb * occlusion * contact;
    var lit = select(even * mix(kModelDown, kModelUp, 0.5 + 0.5 * dot(n, up)), even, (flags & 33554432u) != 0u);
    let shine = (flags & 67108864u) == 0u;  // highlights (not in the light tier, nor with DK2_MODEL_OFF=spec)
    var spec = vec3<f32>(0.0);
    if (shine) { spec = even * (norm * pow(saturate(dot(n, normalize(up + v))), shininess)); }
    var glints = 0u;
    let count = min((drawWord(d, 5u) >> 16u) & 0xFFu, 24u);  // its own lights: first (WebGpuCore.cpp modelLights)
    for (var s = 0u; s < count; s++) {
        let index = (drawWord(d, 6u + s / 2u) >> ((s & 1u) * 16u)) & 0xFFFFu;
        if (index >= lightsHeader.count) { continue; }
        let flat = softLight(in.world, n0, index);
        if (all(flat == vec3<f32>(0.0))) { continue; }
        let l = normalize(vec3<f32>(lightF(index, 0u), lightF(index, 1u), lightF(index, 2u)) - in.world);
        lit += flat * clamp(dot(n, l) / max(dot(n0, l), 0.25), 0.0, kModelBend);
        let g = glints;
        glints++;
        if (shine && g < 4u && dot(n, l) > 0.0) { spec += flat * (norm * pow(saturate(dot(n, normalize(l + v))), shininess)); }
    }
    // The glow it carries (DK2M_LIGHT_COUNT_GLOW, after its lights): a hint of it round its outline.
    let words = drawWord(d, 5u);
    if ((words & 0x80000000u) != 0u) {
        let s = words & 0xFFFFu;
        let g = (drawWord(d, 6u + s / 2u) >> ((s & 1u) * 16u)) & 0xFFFFu;
        if (g < lightsHeader.count) {
            let near = saturate(1.0 - distance(vec3<f32>(lightF(g, 0u), lightF(g, 1u), lightF(g, 2u)), in.world) / kModelGlowReach);
            lit += min(vec3<f32>(lightF(g, 3u), lightF(g, 4u), lightF(g, 5u)), vec3<f32>(1.0)) * (kModelGlowRim * near * occlusion * pow(1.0 - saturate(dot(n, v)), 3.0));
            lit += ownGlow(in.world, g);  // and, shown as its glow (config [glow]), the body near it by itself
        }
    }
    lit *= 1.0 - 0.5 * metal;  // metal is mostly its highlight
    let peak = max(lit.r, max(lit.g, lit.b));
    if ((flags & 16384u) != 0u && peak > 1.0) { lit /= peak; }  // KEEP_HUE
    let kept = select(1.0, in.color.a, shade);
    var color = vec4<f32>(picture.rgb * saturate(lit) * tint.rgb * kept, alpha);
    color = vec4<f32>(color.rgb + spec * tint.rgb * kept * mix(vec3<f32>(1.0), picture.rgb, metal), color.a);
    if (modelCutout && (flags & 8u) != 0u && alpha < 0.5) { discard; }  // ALPHA_TEST
    color = vec4<f32>(color.rgb * wallShadow(in.world, in.normal, d), color.a);
    return color;
}

// A light's colour at a pixel: clipped at its whole colour, the clip eased from 3/4 up (C1), so a
// strong light's bright middle has no rim (HostShaders.metal pointLight, soft).
fn softLight(position: vec3<f32>, normal: vec3<f32>, i: u32) -> vec3<f32> {
    let factor = lightFactor(position, normal, i);
    if (factor <= 0.0) { return vec3<f32>(0.0); }
    let color = vec3<f32>(lightF(i, 3u), lightF(i, 4u), lightF(i, 5u));
    return color * select(1.0 - 0.0625 / (factor - 0.5), factor, factor < 0.75);
}

// Relief (NATIVE PRESENTATION, the `relief` mod; HostShaders.metal reliefLight, formula for formula):
// the draw's own lights per pixel, bent by the map's normal set in the surface's frame (solved from
// how position and UV change across the pixel); the fill and ambient per vertex, bent as from above;
// crevices darker; gloss (the map's alpha x the draw's) a normalized Blinn-Phong highlight.
@fragment
fn meshReliefFragment(in: MeshVaryings) -> @location(0) vec4<f32> {
    let duvx = dpdx(in.uv);
    let duvy = dpdy(in.uv);
    let dp1 = dpdx(in.reliefPosition);
    let dp2 = dpdy(in.reliefPosition);
    let picture = textureSampleGrad(tex, smp, in.uv, duvx, duvy);
    let map = textureSampleGrad(reliefMap, smp, in.uv, duvx, duvy);  // R, G: x, y of the normal; B: height
    let height = textureSampleBias(reliefMap, smp, in.uv, 2.0).b;     // crevices from a coarser level
    let d = in.draw;
    let strength = f(drawWord(d, 18u));
    let cavity = f(drawWord(d, 19u));
    let glossK = f(drawWord(d, 20u));
    let shininess = f(drawWord(d, 21u));
    let n0 = normalize(in.reliefNormal);
    var slope = vec3<f32>(0.0);
    let det = duvx.x * duvy.y - duvx.y * duvy.x;
    if (abs(det) > 1e-12) {
        var t = (dp1 * duvy.y - dp2 * duvx.y) / det;  // d position / du
        var b = (dp2 * duvx.x - dp1 * duvy.x) / det;  // d position / dv
        t -= n0 * dot(n0, t);
        b -= n0 * dot(n0, b);
        if (dot(t, t) > 1e-16 && dot(b, b) > 1e-16) {
            let xy = (map.rg * 2.0 - 1.0) * strength;
            slope = normalize(t) * xy.x + normalize(b) * xy.y;
        }
    }
    let up = vec3<f32>(0.0, 0.0, -1.0);
    var lit = in.color.rgb * clamp(1.0 + 1.2 * dot(slope, up), 0.4, 1.6);
    let gloss = glossK * map.a;
    let n = normalize(n0 + slope);
    let v = normalize(camera.eye.xyz - in.reliefPosition);
    let norm = (shininess + 8.0) / (8.0 * 3.14159265);
    var spec = vec3<f32>(0.0);
    var glints = 0u;
    let count = min(drawWord(d, 5u), 24u);
    for (var s = 0u; s < count; s++) {
        let index = (drawWord(d, 6u + s / 2u) >> ((s & 1u) * 16u)) & 0xFFFFu;
        if (index >= lightsHeader.count || lightF(index, 10u) != 0.0) { continue; }
        let flat = softLight(in.reliefPosition, n0, index);
        if (all(flat == vec3<f32>(0.0))) { continue; }
        let l = normalize(vec3<f32>(lightF(index, 0u), lightF(index, 1u), lightF(index, 2u)) - in.reliefPosition);
        lit += flat * clamp(1.0 + dot(slope, l) / max(dot(n0, l), 0.25), 0.0, 2.0);
        if (gloss > 0.0) {  // the list's first 4: casters, then the strongest
            let g = glints;
            glints++;
            if (g < 4u && dot(n, l) > 0.0) { spec += flat * (gloss * norm * pow(saturate(dot(n, normalize(l + v))), shininess)); }
        }
    }
    if (gloss > 0.0) { spec += in.color.rgb * (0.5 * gloss * norm * pow(saturate(dot(n, normalize(up + v))), shininess)); }
    let crevice = 1.0 + cavity * clamp((height - 0.5) * 2.5, -0.6, 0.6);
    spec *= crevice;
    lit *= crevice;
    let peak = max(lit.r, max(lit.g, lit.b));
    if ((in.flags & 16384u) != 0u && peak > 1.0) { lit /= peak; }  // KEEP_HUE
    let tint = unpackColor(drawWord(d, 3u));
    let shade = (in.flags & 32768u) != 0u;  // VERTEX_SHADE: the vertex alpha is the light it keeps
    let kept = select(1.0, in.color.a, shade);
    var color = picture * vec4<f32>(saturate(lit) * tint.rgb * kept, select(in.color.a, 1.0, shade) * tint.a);
    // The highlight over the picture: the light's colour, or a metal's own (gold's yellow).
    color = vec4<f32>(color.rgb + spec * tint.rgb * kept * select(vec3<f32>(1.0), picture.rgb, (in.flags & (1u << 29u)) != 0u), color.a);
    color = vec4<f32>(color.rgb * wallShadow(in.reliefPosition, in.reliefNormal, d), color.a);
    return color;
}

//==== UI (a module of its own: its bindings reuse the world's numbers)
// The interface: screen-space triangles over the finished frame, straight alpha.
struct UiVaryings {
    @builtin(position) position: vec4<f32>,
    @location(0) uv: vec2<f32>,
    @location(1) color: vec4<f32>,
};
@group(0) @binding(0) var<uniform> frameSize: vec4<f32>;  // xy: the frame's size in its pixels
@group(0) @binding(1) var uiSmp: sampler;
@group(1) @binding(0) var uiTex: texture_2d<f32>;

@vertex
fn uiVertex(@location(0) position: vec2<f32>, @location(1) uv: vec2<f32>, @location(2) color: vec4<f32>) -> UiVaryings {
    var out: UiVaryings;
    out.position = vec4<f32>(position / frameSize.xy * vec2<f32>(2.0, -2.0) + vec2<f32>(-1.0, 1.0), 0.0, 1.0);
    out.uv = uv;
    out.color = color;
    return out;
}
@fragment
fn uiFragment(in: UiVaryings) -> @location(0) vec4<f32> { return textureSample(uiTex, uiSmp, in.uv) * in.color; }

//==== BLOOM
// Bloom (HostShaders.metal): the bright part, blurred at half size in two passes, added back.
struct ScreenVaryings { @builtin(position) position: vec4<f32>, @location(0) uv: vec2<f32> };
@group(0) @binding(0) var bloomSource: texture_2d<f32>;
@group(0) @binding(1) var bloomExtra: texture_2d<f32>;
@group(0) @binding(2) var bloomSmp: sampler;
const kBloomThreshold: f32 = 0.65;
const kBloomIntensity: f32 = 0.35;

@vertex
fn screenVertex(@builtin(vertex_index) vertexID: u32) -> ScreenVaryings {
    let uv = vec2<f32>(f32((vertexID << 1u) & 2u), f32(vertexID & 2u));
    var out: ScreenVaryings;
    out.position = vec4<f32>(uv * vec2<f32>(2.0, -2.0) + vec2<f32>(-1.0, 1.0), 0.0, 1.0);
    out.uv = uv;
    return out;
}
@fragment
fn bloomThreshold(in: ScreenVaryings) -> @location(0) vec4<f32> {
    let color = textureSample(bloomSource, bloomSmp, in.uv);
    let brightness = max(color.r, max(color.g, color.b));
    return vec4<f32>(color.rgb * saturate((brightness - kBloomThreshold) / (1.0 - kBloomThreshold)), 1.0);
}
fn bloomBlur(uv: vec2<f32>, texel: vec2<f32>) -> vec4<f32> {
    let weights = array<f32, 5>(0.227027, 0.1945946, 0.1216216, 0.054054, 0.016216);
    var sum = textureSample(bloomSource, bloomSmp, uv).rgb * weights[0];
    for (var i = 1; i < 5; i++) {
        sum += (textureSample(bloomSource, bloomSmp, uv + texel * f32(i)).rgb + textureSample(bloomSource, bloomSmp, uv - texel * f32(i)).rgb) * weights[i];
    }
    return vec4<f32>(sum, 1.0);
}
@fragment
fn bloomBlurHorizontal(in: ScreenVaryings) -> @location(0) vec4<f32> {
    return bloomBlur(in.uv, vec2<f32>(1.0 / f32(textureDimensions(bloomSource).x), 0.0));
}
@fragment
fn bloomBlurVertical(in: ScreenVaryings) -> @location(0) vec4<f32> {
    return bloomBlur(in.uv, vec2<f32>(0.0, 1.0 / f32(textureDimensions(bloomSource).y)));
}
@fragment
fn bloomComposite(in: ScreenVaryings) -> @location(0) vec4<f32> {
    let color = textureSample(bloomSource, bloomSmp, in.uv);
    return vec4<f32>(color.rgb + textureSample(bloomExtra, bloomSmp, in.uv).rgb * kBloomIntensity, color.a);
}

//==== POSE
// Models posed here (FrameProtocol.h DK2M_COMMAND_DRAW_CLIP; the Metal host's poseClips, formula for
// formula): a vertex of a registered clip - its point in two of the clip's frames, blended, through
// the model's place - written as the world-space vertex an inline draw would have brought, into the
// frame's own vertices, where the world pass reads it as any other.
@group(0) @binding(0) var<storage, read> clipPoints: array<f32>;       // every clip's points a frame, 3 floats each
@group(0) @binding(1) var<storage, read> clipVertices: array<u32>;     // DK2MClipVertex, 7 words each
@group(0) @binding(2) var<storage, read> clipPoses: array<u32>;        // WebGpuCore.cpp's ClipPose, 24 words each; then the skins' bone matrices
@group(0) @binding(3) var<storage, read> clipOwners: array<u32>;       // who poses each posed vertex
@group(0) @binding(4) var<storage, read_write> frameVertices: array<u32>;  // DK2MMeshVertex, 9 words each
@group(0) @binding(5) var<uniform> clipFrame: vec4<u32>;               // x: how many are posed, y: the first one's place in the frame's
@group(0) @binding(6) var<storage, read> clipTangents: array<vec4<f32>>;          // the clips' vertices' tangents (v25), where they have them
@group(0) @binding(7) var<storage, read_write> posedTangents: array<vec4<f32>>;   // the posed vertices' (the world pass's `tangents`)

fn poseF(p: u32, k: u32) -> f32 { return bitcast<f32>(clipPoses[p * 24u + k]); }

@compute @workgroup_size(64)
fn poseClips(@builtin(global_invocation_id) gid: vec3<u32>) {
    let i = gid.x;
    if (i >= clipFrame.x) { return; }
    let p = clipOwners[i];
    let row0 = vec4<f32>(poseF(p, 0u), poseF(p, 1u), poseF(p, 2u), poseF(p, 3u));
    let row1 = vec4<f32>(poseF(p, 4u), poseF(p, 5u), poseF(p, 6u), poseF(p, 7u));
    let row2 = vec4<f32>(poseF(p, 8u), poseF(p, 9u), poseF(p, 10u), poseF(p, 11u));
    let v = (clipPoses[p * 24u + 15u] + (i - clipPoses[p * 24u + 16u])) * 7u;
    let point = clipVertices[v];
    let a = clipPoses[p * 24u + 12u] + 3u * point;
    let b = clipPoses[p * 24u + 13u] + 3u * point;
    let c = clipPoses[p * 24u + 18u] + 3u * point;  // between two moves: the old one's frame, and how much of it is left
    let local = mix(mix(vec3<f32>(clipPoints[a], clipPoints[a + 1u], clipPoints[a + 2u]),
                        vec3<f32>(clipPoints[b], clipPoints[b + 1u], clipPoints[b + 2u]), poseF(p, 14u)),
                    vec3<f32>(clipPoints[c], clipPoints[c + 1u], clipPoints[c + 2u]), poseF(p, 19u));
    var at = vec4<f32>(local, 1.0);
    // The normal turns with the model and keeps its length (the matrix carries the model's size too).
    let size = max(length(vec3<f32>(row0.x, row1.x, row2.x)), 1e-9);
    var n = vec3<f32>(bitcast<f32>(clipVertices[v + 1u]), bitcast<f32>(clipVertices[v + 2u]), bitcast<f32>(clipVertices[v + 3u]));
    let tangentsAt = clipPoses[p * 24u + 22u];  // + 1 (0: none)
    var tangent = vec4<f32>(0.0);
    if (tangentsAt != 0u) { tangent = clipTangents[tangentsAt - 1u + (i - clipPoses[p * 24u + 16u])]; }
    let bones = clipPoses[p * 24u + 20u];
    if (bones != 0u) {
        // A skin's (DK2MDrawClipCommand.bone_count): the bind-pose point and normal through its joints'
        // matrices by their weights; the normal kept at length 1.
        let s = clipPoses[p * 24u + 21u] + 8u * point;
        var m0 = vec4<f32>(0.0);
        var m1 = vec4<f32>(0.0);
        var m2 = vec4<f32>(0.0);
        for (var k = 0u; k < 4u; k++) {
            let w = clipPoints[s + 4u + k];
            let j = bones + 12u * u32(clipPoints[s + k]);
            m0 += w * vec4<f32>(bitcast<f32>(clipPoses[j]), bitcast<f32>(clipPoses[j + 1u]), bitcast<f32>(clipPoses[j + 2u]), bitcast<f32>(clipPoses[j + 3u]));
            m1 += w * vec4<f32>(bitcast<f32>(clipPoses[j + 4u]), bitcast<f32>(clipPoses[j + 5u]), bitcast<f32>(clipPoses[j + 6u]), bitcast<f32>(clipPoses[j + 7u]));
            m2 += w * vec4<f32>(bitcast<f32>(clipPoses[j + 8u]), bitcast<f32>(clipPoses[j + 9u]), bitcast<f32>(clipPoses[j + 10u]), bitcast<f32>(clipPoses[j + 11u]));
        }
        let bind = vec4<f32>(clipPoints[a], clipPoints[a + 1u], clipPoints[a + 2u], 1.0);
        at = vec4<f32>(dot(m0, bind), dot(m1, bind), dot(m2, bind), 1.0);
        let turned = vec3<f32>(dot(m0.xyz, n), dot(m1.xyz, n), dot(m2.xyz, n));
        n = turned / max(length(turned), 1e-9);
        tangent = vec4<f32>(dot(m0.xyz, tangent.xyz), dot(m1.xyz, tangent.xyz), dot(m2.xyz, tangent.xyz), tangent.w);
    }
    let normal = vec3<f32>(dot(row0.xyz, n), dot(row1.xyz, n), dot(row2.xyz, n)) / size;
    let o = (clipFrame.y + i) * 9u;
    frameVertices[o] = bitcast<u32>(dot(row0, at));
    frameVertices[o + 1u] = bitcast<u32>(dot(row1, at));
    frameVertices[o + 2u] = bitcast<u32>(dot(row2, at));
    frameVertices[o + 3u] = bitcast<u32>(normal.x);
    frameVertices[o + 4u] = bitcast<u32>(normal.y);
    frameVertices[o + 5u] = bitcast<u32>(normal.z);
    frameVertices[o + 6u] = clipVertices[v + 4u];
    frameVertices[o + 7u] = clipVertices[v + 5u];
    // Lit by the frame's lights: they and the ambient supply the colour, the vertex's own is left out.
    // (2: a model lit per pixel keeps it - its occlusion, FrameProtocol.h v26.)
    frameVertices[o + 8u] = select(clipVertices[v + 6u], clipVertices[v + 6u] & 0xFF000000u, clipPoses[p * 24u + 17u] == 1u);
    // The tangent turns as the normal does (no length kept: the model shader squares it to the normal).
    posedTangents[i] = vec4<f32>(dot(row0.xyz, tangent.xyz), dot(row1.xyz, tangent.xyz), dot(row2.xyz, tangent.xyz), tangent.w);
}

//==== MASK
// The game's own shadows' masks (FrameProtocol.h DK2M_COMMAND_SHADOW_MASK; the Metal host's maskVertex,
// formula for formula): a model's posed draws seen from the light's side, into the mask's cell of the
// atlas (the pass's viewport) - black, its alpha the coverage (the pass's samples); a material with
// cut-outs where its texture is solid.
@group(0) @binding(0) var<storage, read> maskVertices: array<u32>;      // the frame's DK2MMeshVertex, 9 words each
@group(0) @binding(1) var<storage, read> maskViews: array<vec4<f32>>;   // 3 a mask: centre and radius; across, along; sa, ca
@group(0) @binding(2) var maskSmp: sampler;
@group(1) @binding(0) var maskTex: texture_2d<f32>;                     // a solid draw's: the white texture

struct MaskVaryings {
    @builtin(position) position: vec4<f32>,
    @location(0) uv: vec2<f32>,
};

@vertex
fn maskVertex(@builtin(vertex_index) vertex: u32, @builtin(instance_index) mask: u32) -> MaskVaryings {
    let v = vertex * 9u;
    let centre = maskViews[mask * 3u];
    let axes = maskViews[mask * 3u + 1u];
    let tilt = maskViews[mask * 3u + 2u];
    let rel = vec3<f32>(bitcast<f32>(maskVertices[v]), bitcast<f32>(maskVertices[v + 1u]), bitcast<f32>(maskVertices[v + 2u])) - centre.xyz;
    let k = 125.0 / (128.0 * centre.w);
    var out: MaskVaryings;
    out.position = vec4<f32>(dot(rel.xy, axes.xy) * k, -(dot(rel.xy, axes.zw) * tilt.y - rel.z * tilt.x) * k, 0.5, 1.0);
    out.uv = vec2<f32>(bitcast<f32>(maskVertices[v + 6u]), bitcast<f32>(maskVertices[v + 7u]));
    return out;
}

@fragment
fn maskFragment(in: MaskVaryings) -> @location(0) vec4<f32> {
    if (textureSample(maskTex, maskSmp, in.uv).a < 0.5) { discard; }
    return vec4<f32>(0.0, 0.0, 0.0, 1.0);
}
