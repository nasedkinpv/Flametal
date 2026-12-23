// The host core's shaders: the world pass, the interface pass and bloom,
// for what the native game emits: inline world-space draws that modulate one
// texture with the lit vertex colour. Compiled after HostShaderTypes.metal.

// The mesh pipeline drawing relief (MeshDraw flag 1 << 30): compiled in only there (HostRenderer.mm).
constant bool kReliefPass [[function_constant(0)]];
// A model's blended pipeline (cut-outs: the alpha test compiled in); its solid one may not discard (HostRenderer.mm).
constant bool kModelCutout [[function_constant(1)]];

struct MeshDraw {  // HostRenderer.mm's, one per draw
    packed_float3 ambient;
    uint tint;
    uint flags;  // DK2M_DRAW_MESH_*
    uint lightCount;
    ushort lightIndices[24];
    float reliefStrength, reliefCavity, gloss, shininess;  // its relief (dk2_render/Relief.h)
};

struct MeshVaryings {
    float4 position [[position]];
    float clipDistance [[clip_distance]];
    float4 color;
    float2 uv;
    float2 world;  // liquids: world XY; soft particles: the height in x
    float time [[flat]];
    uint flags [[flat]];
    float2 shore [[flat]];  // liquids: the shore map's texels a tile, and how much foam or crust (0: none)
    // Relief (MeshDraw flag 1 << 30): world position and normal for the lights done per pixel, the
    // draw (its lights, tint, relief). `color` is then the vertex's unclamped light.
    float3 reliefPosition, reliefNormal;
    uint draw [[flat]];
};

static float4 unpackColor(uint value) {  // ARGB
    return float4(float((value >> 16) & 0xFF), float((value >> 8) & 0xFF), float(value & 0xFF), float((value >> 24) & 0xFF)) / 255.0f;
}

// A light's colour at a point (HostShaderTypes.metal lightFactor), clipped at its whole colour.
// `soft` (per pixel): the clip eased from 3/4 up (C1), so a strong light's bright middle has no rim.
static float3 pointLight(float3 position, float3 normal, const device Light &light, bool soft = false) {
    const float factor = lightFactor(position, normal, light);
    if (factor <= 0.0f) return float3(0.0f);
    if (soft) return float3(light.color) * (factor < 0.75f ? factor : 1.0f - 0.0625f / (factor - 0.5f));
    return factor > 1.0f ? float3(light.color) : float3(light.color) * factor;
}

// The original's per-vertex point lights. `fillOnly`: the terrain fill lights alone (a relief
// draw's: its own lights are done per pixel, meshFragment).
static float3 accumulateLights(float3 position, float3 normal, float3 base, device const MeshDraw &draw, constant LightsHeader &header,
                               device const Light *lights, bool fillOnly) {
    float3 color = base + float3(header.ambientR, header.ambientG, header.ambientB);
    for (uint selection = 0; selection < (draw.lightCount & 0xFFFFu); ++selection) {  // (a model's: its own lights' count, its glow above)
        const uint index = draw.lightIndices[selection];
        if (index >= header.count || (fillOnly && lights[index].fill == 0.0f)) continue;
        color += pointLight(position, normal, lights[index]);
    }
    return color;
}

// Walls' shadows without ray tracing (NATIVE PRESENTATION; older Apple GPUs, and while tracing is off or suspended;
// WebGpuShaders.wgsl has the same, formula for formula). The map's solid blocks - rock, gold, walls - are a texture, a
// texel a tile (FrameProtocol.h DK2M_COMMAND_WALL_MAP): a block stands from the floor up to its top (Camera.walls.y;
// up is -z). A lit pixel walks the tiles between itself and each casting light of its draw; the length of that way
// inside blocks, under their tops, is the shadow - none at 0, whole from kWallSoft on, so a shadow's edge is soft (wider
// the further it falls from the corner that casts it) and smooth without a sample more. Then as the traced shadows
// darken (HostShadows.metal): the pixel keeps 1 - min(kWallMaxDarkness, strength x the kept lights' terms).
// The first kWallSkip of the way does not count (a wall's own stones standing a little inside its block), nor the
// last 0.15 before the light (its fixture; a glowing creature's own body: lightSkip), as a traced ray's.
constant float kWallSoft = 0.12f;
constant float kWallSkip = 0.06f;
constant float kWallMaxDarkness = 0.7f;  // HostShadows.mm kMaxDarkness

static float wallBlocked(float3 p, float3 n, float3 l, float skipAtLight, texture2d<float> wallMap, float4 walls) {
    const float3 toLight = l - p;
    const float dist = length(toLight);
    if (dist <= skipAtLight + 0.05f) return 0.0f;
    const float3 dir = toLight / dist;
    const float3 a = p + n * (dot(n, dir) < 0.0f ? -0.02f : 0.02f);  // off the surface, towards the light
    const float len = dist - skipAtLight;
    const float2 d = dir.xy * len;  // the way, t from 0 to 1
    const float dz = dir.z * len;
    const float cap = walls.y;
    const int2 size = int2(walls.zw);
    int2 cell = int2(floor(a.xy));
    const int2 stepBy = int2(d.x >= 0.0f ? 1 : -1, d.y >= 0.0f ? 1 : -1);
    const float2 inv = 1.0f / max(abs(d), float2(1e-6f));
    const float2 ahead = float2(cell) + 1.0f - a.xy, behind = a.xy - float2(cell);
    float2 next = float2(d.x >= 0.0f ? ahead.x : behind.x, d.y >= 0.0f ? ahead.y : behind.y) * inv;  // t at the next tile's edge, each way
    const float skip = kWallSkip / len;
    float t0 = 0.0f, inside = 0.0f;
    for (int i = 0; i < 12; ++i) {  // a light reaches under 4 tiles: at most 9 tiles on the way
        const float t1 = min(min(next.x, next.y), 1.0f);
        if (cell.x >= 0 && cell.y >= 0 && cell.x < size.x && cell.y < size.y && wallMap.read(uint2(cell)).r > 0.5f) {
            float s0 = max(t0, skip), s1 = t1;  // the part of this tile's stretch under the block's top
            if (dz > 1e-6f) s0 = max(s0, (cap - a.z) / dz);
            else if (dz < -1e-6f) s1 = min(s1, (cap - a.z) / dz);
            else if (a.z <= cap) s1 = s0;
            inside += max(s1 - s0, 0.0f) * len;
            if (inside >= kWallSoft) break;
        }
        if (t1 >= 1.0f) break;
        if (next.x < next.y) { cell.x += stepBy.x; next.x += inv.x; }
        else { cell.y += stepBy.y; next.y += inv.y; }
        t0 = t1;
    }
    return smoothstep(0.0f, kWallSoft, inside);
}

// What a lit pixel keeps of its colour (a creature's glow among the lights: a channel at a time, glowShadow).
static float3 wallShadow(float3 position, float3 normalIn, device const MeshDraw &draw, constant LightsHeader &header, device const Light *lights,
                        texture2d<float> wallMap, float4 walls) {
    if (walls.x <= 0.0f) return float3(1.0f);
    const float3 normal = normalize(normalIn);
    float darkness = 0.0f;
    float3 kept = float3(0.0f), lost = float3(0.0f);
    const uint count = min(draw.lightCount & 0xFFFFu, 24u);
    for (uint selection = 0; selection < count; ++selection) {
        const uint index = draw.lightIndices[selection];
        if (index >= header.count) continue;
        if (lights[index].noShadow != 0.0f) break;  // the list has its casters first (NativeLighting.cpp): no more of them
        const float3 color = float3(lights[index].color);
        const float reaches = min(lightFactor(position, normal, lights[index]), 1.0f);
        const float term = reaches * max3(color.r, color.g, color.b);
        if (term <= 0.004f) continue;
        const float blocked = wallBlocked(position, normal, float3(lights[index].position), lightSkip(lights[index]), wallMap, walls);
        if (lights[index].glow != 0.0f) {
            lost += color * (reaches * blocked);
            kept += color * (reaches * (1.0f - blocked));
            continue;
        }
        kept += color * (reaches * (1.0f - blocked));
        darkness += term * blocked;
        if (walls.x * darkness >= kWallMaxDarkness) break;  // as dark as it gets
    }
    return (1.0f - min(kWallMaxDarkness, walls.x * darkness)) * glowShadow(kept, lost, kWallMaxDarkness);
}

vertex MeshVaryings meshVertex(device const MeshVertex *vertices [[buffer(0)]],
                               constant Camera &camera [[buffer(1)]],
                               constant LightsHeader &lightsHeader [[buffer(2)]],
                               device const Light *lights [[buffer(3)]],
                               device const MeshDraw *draws [[buffer(4)]],
                               device const uint *owners [[buffer(6)]],
                               uint vertexID [[vertex_id]],
                               uint instanceID [[instance_id]]) {
    const MeshVertex v = vertices[vertexID];
    // A batch of kept draws drawn as one (HostRenderer.mm kBatchInstance): each vertex says whose it is.
    const uint drawID = instanceID >= 0x40000000u ? owners[vertexID] : instanceID;
    device const MeshDraw &draw = draws[drawID];
    const float3 position = float3(v.position);  // inline draws are world space
    const float4 base = unpackColor(v.baseColor);
    const float4 tint = unpackColor(draw.tint);
    const bool relief = kReliefPass;  // only relief draws in that pipeline
    float3 lit = base.rgb + float3(draw.ambient);
    if ((draw.flags & 1u) != 0u) lit = accumulateLights(position, float3(v.normal), lit, draw, lightsHeader, lights, relief);  // LIT
    // The glow its creature carries (DK2M_LIGHT_COUNT_GLOW, after its lights; config [glow]): the body near it glows by itself.
    if ((draw.flags & 1u) != 0u && (draw.lightCount & 0x80000000u) != 0u) {
        const uint g = draw.lightIndices[draw.lightCount & 0xFFFFu];
        if (g < lightsHeader.count) lit += ownGlow(position, lights[g]);
    }
    MeshVaryings out;
    out.reliefPosition = position;
    out.reliefNormal = float3(v.normal);
    out.draw = drawID;
    out.position = engineDepth(camera, camera.viewProj * float4(position, 1.0f));
    out.clipDistance = out.position.w - 1e-3f;  // the engine clipped at the camera plane before projecting
    // KEEP_HUE: light over 1 is scaled down whole instead of clipped a channel
    // at a time (NATIVE POLICY, [lighting] keep_hue): many lava lights stay orange.
    const float peak = max(lit.r, max(lit.g, lit.b));
    if ((draw.flags & 16384u) != 0u && peak > 1.0f) lit /= peak;
    // VERTEX_SHADE: the vertex alpha is the light it keeps (a shadow on a model), not opacity.
    const bool shade = (draw.flags & 32768u) != 0u;
    out.color = float4(saturate(lit) * tint.rgb * (shade ? base.a : 1.0f), (shade ? 1.0f : base.a) * tint.a);
    if (relief) out.color = float4(lit, base.a);  // the rest (tint, VERTEX_SHADE) in meshFragment
    out.uv = float2(v.u, v.v);
    out.world = float2(0.0f);
    out.shore = float2(0.0f);
    if ((draw.flags & (2048u | 4096u)) != 0u) {  // LIQUID_WATER, LIQUID_LAVA
        out.world = position.xy;
        if ((draw.flags & 65536u) != 0u)  // LIQUID_SHORE: the backdrop's, with a shore map
            out.shore = float2(camera.shoreCells, (draw.flags & 4096u) != 0u ? camera.lavaCrust : camera.waterFoam);
    }
    if ((draw.flags & 8192u) != 0u) out.world = float2(position.z, 0.0f);    // SOFT_PARTICLE
    out.time = camera.time;
    out.flags = draw.flags;
    return out;
}

// Water and lava (DK2LiquidShader.metal): the original texture sampled in
// world space as two layers of different size turned against each other, so
// neither a tile's nor the texture's repeat shows across a lake, drifting
// slowly through a broad, weak warp. NATIVE PRESENTATION throughout.
static float liquidHash(float2 p) {
    p = fract(p * float2(127.1f, 311.7f));
    p += dot(p, p + 19.19f);
    return fract(p.x * p.y);
}

static float liquidNoise(float2 p) {
    const float2 i = floor(p);
    const float2 f = fract(p);
    const float2 u = f * f * (3.0f - 2.0f * f);
    const float a = liquidHash(i);
    const float b = liquidHash(i + float2(1.0f, 0.0f));
    const float c = liquidHash(i + float2(0.0f, 1.0f));
    const float d = liquidHash(i + float2(1.0f, 1.0f));
    return mix(mix(a, b, u.x), mix(c, d, u.x), u.y);
}

// A liquid's texture. One that repeats (the game's own do; the host measures
// it, HostTextures `edgesMeet`) is sampled as it is. One whose edges do not
// quite meet (a pack's upscaled one) goes without its seams: itself,
// cross-faded in a band along its own edges into copies half a repeat away,
// whose edges lie elsewhere. Past the band it is the texture alone - blended
// over the whole repeat (as this was), only the middle of the texture ever
// showed, twice a repeat: scales, not a surface.
static float3 seamless(texture2d<float> tex, sampler smp, float2 uv, bool repeats) {
    if (repeats) return tex.sample(smp, uv).rgb;
    const float2 f = fract(uv);
    const float2 w = smoothstep(0.0f, 0.10f, min(f, 1.0f - f));  // 0 on its seam, 1 past the band
    return tex.sample(smp, uv).rgb * (w.x * w.y) + tex.sample(smp, uv + float2(0.5f, 0.0f)).rgb * ((1.0f - w.x) * w.y) +
           tex.sample(smp, uv + float2(0.0f, 0.5f)).rgb * (w.x * (1.0f - w.y)) +
           tex.sample(smp, uv + 0.5f).rgb * ((1.0f - w.x) * (1.0f - w.y));
}

static float liquidLuma(float3 c) { return dot(c, float3(0.30f, 0.59f, 0.11f)); }

// `lit`: water - its light times the draw's tint, the vertex alpha its depth;
// lava - the draw's tint, and in the alpha how hot the veins burn (0.5 = 1x).
// `shoreMap`, `shore`: where the liquid meets its bed or bank (the frame's
// DK2MLiquidShoreCommand; MeshVaryings::shore): red, how far that is from
// here in tiles; green, the most it gets to be near here.
static float4 liquid(texture2d<float> tex, sampler smp, float2 world, float t, float4 lit, bool lava, bool repeats,
                     texture2d<float> shoreMap, float2 shore) {
    float2 bank = float2(1.0f);
    if (shore.y > 0.0f)
        bank = shoreMap.sample(smp, (world * shore.x + 0.5f) / float2(shoreMap.get_width(), shoreMap.get_height()), level(0.0f)).rg;
    if (lava) {
        // The crust: the texture at two sizes turned against each other, one
        // or the other by a broad slow mask, so no repeat lines up across a
        // lake; both creep with a weak warp.
        const float2 warp = float2(liquidNoise(world * 0.21f + float2(0.0f, t * 0.011f)),
                                   liquidNoise(world * 0.21f + float2(5.2f, 3.1f - t * 0.009f))) - 0.5f;
        const float2 creep = float2(t * 0.0035f, t * 0.0021f);
        const float2 uv1 = world * 0.5f + warp * 0.20f + creep;
        const float2 uv2 = float2(world.x * 0.27f - world.y * 0.16f, world.x * 0.16f + world.y * 0.27f) + warp * 0.26f - creep * 0.8f + 0.31f;
        const float patch = smoothstep(0.42f, 0.58f, liquidNoise(world * 0.29f + float2(11.0f + t * 0.004f, 4.0f)));
        const float3 crust = mix(seamless(tex, smp, uv1, repeats), seamless(tex, smp, uv2, repeats), patch);
        const float luma = liquidLuma(crust);
        // Heat wells up in slow, broad swells: there the cracks widen and
        // burn, between them the crust darkens.
        const float heat = 0.62f * liquidNoise(world * 0.14f + float2(t * 0.013f, -t * 0.008f)) +
                           0.38f * liquidNoise(world * 0.37f - float2(t * 0.010f, t * 0.016f));
        const float pulse = 0.5f + 0.5f * sin(t * 0.45f + heat * 9.0f);
        const float glow = lit.a * 2.0f;
        const float vein = smoothstep(0.34f, 0.80f, luma);
        float3 c = crust * mix(0.50f, 1.10f, smoothstep(0.25f, 0.75f, heat));
        c += float3(1.0f, 0.36f, 0.05f) * vein * (0.10f + 0.55f * heat + 0.12f * pulse) * glow;
        c += float3(0.16f, 0.035f, 0.0f) * (1.0f - vein) * (0.35f + 0.65f * heat) * glow;  // the crust smoulders
        c.g = min(c.g, c.r * 0.66f);  // stays fire-coloured
        c.b = min(c.b, c.g * 0.45f);
        // Along the bank the lava has cooled: dark rock scabs over it in
        // plates (the texture's own, their cracks going out toward the bank),
        // broken up by a noise that stays where it is, with a hot seam where
        // the scab gives way to the open lava. It takes at most the near half
        // of the room there is, so a narrow channel still runs.
        if (bank.x < 1.0f) {
            const float width = min(0.14f + 0.5f * shore.y, bank.y * 0.5f);
            const float broad = liquidNoise(world * 1.9f + 31.0f);
            const float fine = liquidNoise(world * 6.3f + warp * 1.5f + 7.0f);
            float scab = (1.0f - bank.x / width) * (0.35f + 1.35f * broad) + (fine - 0.5f) * 0.4f - vein * 0.25f;
            const float strength = saturate(shore.y * 2.5f);
            const float seam = smoothstep(0.0f, 0.10f, scab) * (1.0f - smoothstep(0.10f, 0.26f, scab));
            scab = smoothstep(0.06f, 0.30f, scab) * strength;
            const float grain = 0.7f + 0.6f * liquidNoise(world * 13.0f);
            float3 rock = mix(float3(luma), crust, 0.5f) * float3(0.30f, 0.22f, 0.18f) * grain + float3(0.028f, 0.018f, 0.014f);
            rock += float3(0.55f, 0.13f, 0.02f) * vein * vein * (1.0f - scab) * 0.5f * glow;  // a crack not yet out
            c = mix(c, rock, scab);
            c += float3(0.95f, 0.30f, 0.04f) * seam * (0.22f + 0.28f * heat) * glow * strength;
        }
        return float4(c * lit.rgb, 1.0f);  // self-lit
    }
    t *= 0.6f;  // calm dungeon water
    // The ripples: the texture at two sizes turned against each other (no
    // common repeat, so no tile's pattern shows), drifting apart.
    // The layers run against each other at about a tile in 12 and in 17 seconds: ripples that
    // cross and shimmer in place, whatever the texture (the game's own is 32 frames 10 a second;
    // a pack's or a mod's is one picture, and at the creep this had it stood still).
    const float2 warp = float2(liquidNoise(world * 0.16f + t * 0.060f), liquidNoise(world * 0.16f + 7.3f - t * 0.050f)) - 0.5f;
    const float2 drift = float2(t * 0.100f, t * 0.055f);
    const float2 uv1 = float2(world.x * 0.71f + world.y * 0.19f, world.y * 0.71f - world.x * 0.19f) + warp * 0.08f + drift;
    const float2 uv2 = float2(world.x * 0.37f - world.y * 0.25f, world.x * 0.25f + world.y * 0.37f) + 0.37f - warp * 0.06f - drift * 0.7f;
    const float3 a = seamless(tex, smp, uv1, repeats);
    const float3 b = seamless(tex, smp, uv2, repeats);
    const float3 ripple = mix(a, b, 0.42f);
    // The texture is soft and even (its luma about 0.45); its lines are drawn out, brighter crests and darker troughs.
    float3 c = ripple * lit.rgb * clamp(1.0f + 2.8f * (liquidLuma(ripple) - 0.45f), 0.5f, 1.4f);
    // Light on the ripples: thin bright threads along the contours of two slow
    // noise fields that cross, strongest in the shallows.
    const float2 q = world + warp * 0.9f;
    const float n1 = liquidNoise(q * 1.7f + float2(t * 0.11f, t * 0.07f));
    const float n2 = liquidNoise(float2(q.x * 1.1f - q.y * 0.9f, q.x * 0.9f + q.y * 1.1f) - float2(t * 0.09f, -t * 0.06f) + 3.7f);
    const float threads = pow(1.0f - abs(2.0f * n1 - 1.0f), 7.0f) + pow(1.0f - abs(2.0f * n2 - 1.0f), 7.0f);
    const float depth = saturate((lit.a - 0.5f) / 0.47f);  // the vertex alpha: deeper is darker
    c += lit.rgb * threads * mix(0.10f, 0.045f, depth);
    c *= 0.92f + 0.16f * liquidNoise(world * 0.12f + float2(t * 0.006f, -t * 0.004f));  // a broad, slow sheen
    c *= mix(1.0f, 0.62f, depth);
    // Foam where the water meets its bank. Not a band but lace: thin threads
    // (the contours of two noise fields carried by the ripples' warp and
    // drift) that thicken to a wet, bubbly edge right at the bank and thin
    // out to nothing over the band's width, gathered in patches along the
    // shore and breathing in and out. Lit as the water is, so it is no
    // brighter than the place - it does not glow in the dark - and at most
    // the near half of the room there is, so a narrow channel is not all foam.
    float alpha = lit.a;
    if (bank.x < 1.0f) {
        const float width = min(0.12f + 0.44f * shore.y, bank.y * 0.5f);
        const float breath = 0.5f + 0.5f * sin(t * 1.5f + 6.2831853f * liquidNoise(world * 0.33f));
        const float band = saturate(1.0f - bank.x / (width * (0.75f + 0.5f * breath)));  // 1 at the bank, 0 where it ends
        const float2 fq = world * 4.6f + warp * 2.4f + drift * 3.5f;
        const float l1 = liquidNoise(fq);
        const float l2 = liquidNoise(float2(fq.x * 1.36f - fq.y * 1.02f, fq.x * 1.02f + fq.y * 1.36f) - drift * 6.0f + 9.1f);
        const float lace = pow(1.0f - abs(2.0f * l1 - 1.0f), 4.0f) + 0.7f * pow(1.0f - abs(2.0f * l2 - 1.0f), 6.0f);
        const float patches = smoothstep(0.25f, 0.75f, liquidNoise(q * 1.3f + float2(t * 0.05f, -t * 0.04f)));
        float foam = band * band * (0.3f + 0.7f * patches) * (0.4f + 1.3f * lace)   // the lace, thinning outward
                   + smoothstep(0.72f, 1.0f, band + (l1 - 0.5f) * 0.9f) * (0.08f + 0.32f * patches) * (0.5f + lace);  // the wet edge, broken
        foam = saturate(foam) * saturate(shore.y * 2.5f);
        c = mix(c, lit.rgb * float3(0.70f, 0.70f, 0.66f), foam * 0.85f);
        alpha = mix(alpha, 1.0f, foam * 0.35f);
    }
    return float4(c, alpha);
}

// Relief (NATIVE PRESENTATION, the `relief` mod): the draw's own lights - torches, the hand,
// creatures' and effects' - each lit per pixel by the original's formula, scaled by the map's
// normal against the surface's; the terrain fill lights and the ambient stay per vertex (the vertex shader), bent as from
// above. The map's
// normal is set in the surface's frame: the directions of +u and +v on it, solved from how
// position and UV change across the pixel (exact whatever the screen's or world's handedness,
// mirrored UVs too). Crevices keep less of the light, ridges a little more.
// Gloss (map alpha x the draw's gloss): a normalized Blinn-Phong highlight from the draw's 4 strongest
// lights and from the fill as from above, into `spec` (added over the picture, metal: tinted by it).
static float3 reliefLight(MeshVaryings in, texture2d<float> reliefMap, sampler smp, const MeshDraw draw, constant LightsHeader &header,
                          device const Light *lights, float3 eye, thread float3 &spec) {
    const float3 n0 = normalize(in.reliefNormal);
    float3 slope = float3(0.0f);  // the map's tilt on the surface (zero on average)
    const float4 map = reliefMap.sample(smp, in.uv);  // R, G: x, y of the normal (towards +u, +v); B: height
    // The crevices from a coarser level of the map: their shape, not the texel grain (speckles).
    const float height = reliefMap.sample(smp, in.uv, bias(2.0f)).b;
    const float3 dp1 = dfdx(in.reliefPosition), dp2 = dfdy(in.reliefPosition);
    const float2 duv1 = dfdx(in.uv), duv2 = dfdy(in.uv);
    const float det = duv1.x * duv2.y - duv1.y * duv2.x;
    if (abs(det) > 1e-12f) {
        float3 t = (dp1 * duv2.y - dp2 * duv1.y) / det, b = (dp2 * duv1.x - dp1 * duv2.x) / det;  // d position / du, / dv
        t -= n0 * dot(n0, t);
        b -= n0 * dot(n0, b);
        if (dot(t, t) > 1e-16f && dot(b, b) > 1e-16f) {
            const float2 xy = (map.rg * 2.0f - 1.0f) * draw.reliefStrength;
            slope = normalize(t) * xy.x + normalize(b) * xy.y;
        }
    }
    // The fill and ambient light comes from no one place: bent towards straight up (world -z), the
    // way light falls into a dungeon, so a wall's stones show on walls too - fixed, so nothing swims.
    const float3 up = float3(0.0f, 0.0f, -1.0f);
    float3 lit = in.color.rgb * clamp(1.0f + 1.2f * dot(slope, up), 0.4f, 1.6f);
    // Each light as the original lights the flat surface (its falloff, its clipping at full), then
    // bent by how much more or less the map's normal faces it: the relief shows in a light's bright
    // middle too, and no rim of pixels flips in and out of that clip.
    const float gloss = draw.gloss * map.a;
    const float3 n = normalize(n0 + slope), v = normalize(eye - in.reliefPosition);
    const float norm = (draw.shininess + 8.0f) / (8.0f * M_PI_F);  // Blinn-Phong, energy-normalized
    spec = float3(0.0f);
    for (uint selection = 0, glints = 0; selection < draw.lightCount; ++selection) {
        const uint index = draw.lightIndices[selection];
        if (index >= header.count || lights[index].fill != 0.0f) continue;
        const float3 flat = pointLight(in.reliefPosition, n0, lights[index], true);
        if (all(flat == 0.0f)) continue;
        // (n0 + slope, unnormalized: 1 + its tilt towards the light, 1 on average - no darkening.)
        const float3 l = normalize(float3(lights[index].position) - in.reliefPosition);
        lit += flat * clamp(1.0f + dot(slope, l) / max(dot(n0, l), 0.25f), 0.0f, 2.0f);
        if (gloss > 0.0f && glints++ < 4u && dot(n, l) > 0.0f)  // the list's first: casters, then the strongest
            spec += flat * (gloss * norm * powr(saturate(dot(n, normalize(l + v))), draw.shininess));
    }
    // The fill and ambient light glints too, as from above (as it is bent above): most of a dungeon's
    // light, so gold and gems shine away from a torch or the hand as well - half as strong.
    if (gloss > 0.0f) spec += in.color.rgb * (0.5f * gloss * norm * powr(saturate(dot(n, normalize(up + v))), draw.shininess));
    const float crevice = 1.0f + draw.reliefCavity * clamp((height - 0.5f) * 2.5f, -0.6f, 0.6f);
    spec *= crevice;
    return lit * crevice;
}

fragment float4 meshFragment(MeshVaryings in [[stage_in]], texture2d<float> tex [[texture(0)]], texture2d<float> shoreMap [[texture(1)]],
                             texture2d<float> reliefMap [[texture(2)]], texture2d<float> wallMap [[texture(4)]], sampler smp [[sampler(0)]],
                             constant Camera &camera [[buffer(1)]], constant LightsHeader &lightsHeader [[buffer(2)]],
                             device const Light *lights [[buffer(3)]], device const MeshDraw *draws [[buffer(4)]]) {
    float4 color = tex.sample(smp, in.uv) * in.color;
    if (kReliefPass) {
        const MeshDraw draw = draws[in.draw];
        float3 spec;
        float3 lit = reliefLight(in, reliefMap, smp, draw, lightsHeader, lights, camera.eye.xyz, spec);
        const float peak = max(lit.r, max(lit.g, lit.b));
        if ((in.flags & 16384u) != 0u && peak > 1.0f) lit /= peak;  // KEEP_HUE, as the vertex shader
        const float4 tint = unpackColor(draw.tint);
        const bool shade = (in.flags & 32768u) != 0u;  // VERTEX_SHADE: the vertex alpha is the light it keeps
        const float4 picture = tex.sample(smp, in.uv);
        const float kept = shade ? in.color.a : 1.0f;
        color = picture * float4(saturate(lit) * tint.rgb * kept, (shade ? 1.0f : in.color.a) * tint.a);
        // The highlight over the picture: the light's colour, or a metal's own (gold's yellow).
        color.rgb += spec * tint.rgb * kept * ((in.flags & (1u << 29)) != 0u ? picture.rgb : float3(1.0f));
    }
    if ((in.flags & 8u) != 0u && color.a < 0.5f) discard_fragment();  // ALPHA_TEST: a texture's cut-outs
    if ((in.flags & (2048u | 4096u)) != 0u) color = liquid(tex, smp, in.world, in.time, in.color, (in.flags & 4096u) != 0u, (in.flags & 0x80000000u) != 0u,
                                                             shoreMap, in.shore);
    // Effect sprites: a round soft edge, and a soft fade into the floor
    // (world z = -1, up negative). Additive ones fade their colour too.
    if ((in.flags & 8192u) != 0u) {
        const float2 q = in.uv * 2.0f - 1.0f;
        const float edge = 1.0f - smoothstep(0.55f, 1.0f, length(q));
        const float soft = saturate((-1.0f - in.world.x) / 0.2f);
        const float m = edge * soft;
        color.a *= m;
        if ((in.flags & 4u) != 0u) color.rgb *= m;
    }
    if ((in.flags & 1u) != 0u && camera.walls.x > 0.0f)  // LIT: the walls' shadows
        color.rgb *= wallShadow(in.reliefPosition, in.reliefNormal, draws[in.draw], lightsHeader, lights, wallMap, camera.walls);
    return color;
}

// Models with surface maps (FrameProtocol.h DK2M_COMMAND_TEXTURE_MAPS: a mod's skinned models; NATIVE
// PRESENTATION, graphics.model_lighting): lit per pixel by the surface's own normal - its normal map's,
// in the frame of the tangents the pose turned with it - by the original's lights, as relief lights the
// dungeon (reliefLight). The fill lights and the ambient (the dungeon's even light: most of what lights a
// creature) stay per vertex, by the geometry's normal; per pixel they fall from above, a face turned up
// taking more and one turned down less (kModelUp, kModelDown), a crease keeps less (the occlusion map) and
// so does what is near the floor (kModelContact: where no shadows are traced, the only thing that sets a
// model on the ground). The
// draw's own lights (torches, the hand, a creature's glow) each as the original lights the smooth
// surface, bent by how much more or less the mapped normal faces it. Highlights by the roughness and
// metal: dielectrics a faint sheen, metal its own colour.
// MeshDraw.relief holds the maps' factors here: normal scale, occlusion, roughness, metallic.
constant uint kModelMapped = 1u << 27;   // MeshDraw.flags (HostRenderer.mm): it has a normal map
constant float kModelUp = 1.3f, kModelDown = 0.6f;   // the even light's fall from above: a face turned up, one turned down (a side keeps it all)
constant float kModelGlowRim = 0.35f;    // its own glow (DK2M_LIGHT_COUNT_GLOW) on the faces turned from the eye, at most,
constant float kModelGlowReach = 0.6f;   // ... fading out this far (tiles) from the glow: not over a dragon's whole wings
constant float kModelBend = 1.5f;        // the most a light's term is bent up by the mapped normal facing it more
constant float kModelSheen = 0.08f;      // a dielectric's share of a highlight (glTF's F0 is 0.04: leather and skin a little more)
constant float kModelContact = 0.6f, kModelContactHeight = 0.3f;  // the even light kept at the floor, and how high up it is all back

struct ModelVaryings {
    float4 position [[position]];
    float clipDistance [[clip_distance]];
    float4 color;    // the fill lights and the ambient at the vertex (unclamped); its alpha
    float occlusion; // the vertex's own (its colour: FrameProtocol.h v26)
    float2 uv;
    float3 world, normal;
    float4 tangent;  // world space, w the bitangent's side; 0: none (the triangle's own frame)
    uint draw [[flat]];
};

vertex ModelVaryings modelVertex(device const MeshVertex *vertices [[buffer(0)]], constant Camera &camera [[buffer(1)]],
                                 constant LightsHeader &lightsHeader [[buffer(2)]], device const Light *lights [[buffer(3)]],
                                 device const MeshDraw *draws [[buffer(4)]], device const float4 *tangents [[buffer(5)]],
                                 uint vertexID [[vertex_id]], uint drawID [[instance_id]]) {
    const MeshVertex v = vertices[vertexID];
    device const MeshDraw &draw = draws[drawID];
    const float3 position = float3(v.position);
    const float4 base = unpackColor(v.baseColor);
    ModelVaryings out;
    // A sheet seen from either side (two-sided: a wing, a cape) is lit on the side the eye is on (modelFragment's mirror).
    float3 normal = float3(v.normal);
    if ((draw.flags & (1u << 23)) != 0u) {
        const float3 e = normalize(camera.eye.xyz - position);
        normal -= 2.0f * min(dot(normalize(normal), e), 0.0f) * e;
    }
    // The fill and ambient, and its own lights past those lit per pixel (lightCount bits 16-23: they come first; the
    // light tier lights 4 per pixel, HostRenderer.mm modelLights).
    float3 color = float3(draw.ambient) + float3(lightsHeader.ambientR, lightsHeader.ambientG, lightsHeader.ambientB);
    for (uint selection = (draw.lightCount >> 16) & 0xFFu; selection < (draw.lightCount & 0xFFFFu); ++selection) {
        const uint index = draw.lightIndices[selection];
        if (index < lightsHeader.count) color += pointLight(position, normal, lights[index]);
    }
    out.color = float4(color, base.a);
    out.occlusion = base.r;
    out.position = engineDepth(camera, camera.viewProj * float4(position, 1.0f));
    out.clipDistance = out.position.w - 1e-3f;
    out.uv = float2(v.u, v.v);
    out.world = position;
    out.normal = float3(v.normal);
    out.tangent = vertexID >= camera.posedBase ? tangents[vertexID - camera.posedBase] : float4(0.0f);
    out.draw = drawID;
    return out;
}

fragment float4 modelFragment(ModelVaryings in [[stage_in]], texture2d<float> tex [[texture(0)]], texture2d<float> normalMap [[texture(2)]],
                              texture2d<float> surfaceMap [[texture(3)]], texture2d<float> wallMap [[texture(4)]], sampler smp [[sampler(0)]],
                              constant Camera &camera [[buffer(1)]],
                              constant LightsHeader &header [[buffer(2)]], device const Light *lights [[buffer(3)]],
                              device const MeshDraw *draws [[buffer(4)]]) {
    device const MeshDraw &draw = draws[in.draw];
    const float4 picture = tex.sample(smp, in.uv);
    const float4 tint = unpackColor(draw.tint);
    const bool shade = (draw.flags & 32768u) != 0u;  // VERTEX_SHADE: the vertex alpha is the light it keeps
    const float alpha = picture.a * (shade ? 1.0f : in.color.a) * tint.a;
    if (kModelCutout && (draw.flags & 8u) != 0u && alpha < 0.5f) discard_fragment();  // ALPHA_TEST
    float3 n0 = normalize(in.normal);
    float3 n = n0;
    if ((draw.flags & kModelMapped) != 0u) {
        float3 t, b;
        if (dot(in.tangent.xyz, in.tangent.xyz) > 1e-8f) {
            t = in.tangent.xyz - n0 * dot(n0, in.tangent.xyz);
            b = cross(n0, normalize(t)) * (in.tangent.w < 0.0f ? -1.0f : 1.0f);
        } else {  // the triangle's own: how position and UV change across the pixel (+u, and the picture's top)
            const float3 dp1 = dfdx(in.world), dp2 = dfdy(in.world);
            const float2 duv1 = dfdx(in.uv), duv2 = dfdy(in.uv);
            const float det = duv1.x * duv2.y - duv1.y * duv2.x;
            const float k = abs(det) > 1e-12f ? 1.0f / det : 0.0f;
            t = (dp1 * duv2.y - dp2 * duv1.y) * k;
            b = -(dp2 * duv1.x - dp1 * duv2.x) * k;
            t -= n0 * dot(n0, t);
            b -= n0 * dot(n0, b);
        }
        float3 m = normalMap.sample(smp, in.uv).rgb * 2.0f - 1.0f;
        m.xy *= draw.reliefStrength;  // the map's scale
        if (dot(t, t) > 1e-16f && dot(b, b) > 1e-16f) n = normalize(normalize(t) * m.x + normalize(b) * m.y + n0 * max(m.z, 0.05f));
    }
    // A two-sided sheet seen from its back (glTF's doubleSided) is lit as the side the eye is on: its normal mirrored
    // in the plane across the line of sight, which leaves one seen edge-on as it is (no jump as a wing turns over).
    // Lit by the far side's normal, a dragon's wing took its glow's rim and the torches as if lit from behind - glaring.
    if ((draw.flags & (1u << 23)) != 0u) {
        const float3 e = normalize(camera.eye.xyz - in.world);
        const float back = min(dot(n0, e), 0.0f);
        n0 = normalize(n0 - 2.0f * back * e);
        n = normalize(n - 2.0f * back * e);
    }
    const float3 surface = surfaceMap.sample(smp, in.uv).rgb;
    // The picture's occlusion, and the vertex's own (its colour; FrameProtocol.h v26).
    const float occlusion = mix(1.0f, surface.r, draw.reliefCavity) * in.occlusion;
    const float roughness = clamp(surface.g * draw.gloss, 0.05f, 1.0f);
    const float metal = saturate(surface.b * draw.shininess);
    const float alpha2 = roughness * roughness * roughness * roughness;
    const float shininess = clamp(2.0f / alpha2 - 2.0f, 1.0f, 512.0f);  // Blinn-Phong's for GGX's roughness
    const float norm = (shininess + 8.0f) / (8.0f * M_PI_F) * mix(kModelSheen, 1.0f, metal);
    const float3 up = float3(0.0f, 0.0f, -1.0f), v = normalize(camera.eye.xyz - in.world);
    // Near the floor (world z -1, up negative) the floor hides half the even light: a creature stands on it, not over it.
    const float contact = (draw.flags & (1u << 24)) != 0u ? 1.0f : mix(kModelContact, 1.0f, smoothstep(0.0f, kModelContactHeight, -1.0f - in.world.z));
    const float3 even = in.color.rgb * occlusion * contact;
    float3 lit = (draw.flags & (1u << 25)) != 0u ? even : even * mix(kModelDown, kModelUp, 0.5f + 0.5f * dot(n, up));
    const bool shine = (draw.flags & (1u << 26)) == 0u;  // highlights (not in the light tier, nor with DK2_MODEL_OFF=spec)
    float3 spec = shine ? even * (norm * powr(saturate(dot(n, normalize(up + v))), shininess)) : float3(0.0f);
    for (uint selection = 0, glints = 0; selection < ((draw.lightCount >> 16) & 0xFFu); ++selection) {  // its own lights: first (HostRenderer.mm modelLights)
        const uint index = draw.lightIndices[selection];
        if (index >= header.count) continue;
        const float3 flat = pointLight(in.world, n0, lights[index], true);
        if (all(flat == 0.0f)) continue;
        const float3 l = normalize(float3(lights[index].position) - in.world);
        lit += flat * clamp(dot(n, l) / max(dot(n0, l), 0.25f), 0.0f, kModelBend);
        if (shine && glints++ < 4u && dot(n, l) > 0.0f) spec += flat * (norm * powr(saturate(dot(n, normalize(l + v))), shininess));
    }
    // The glow it carries (a light inside its own box, not one of its lights: NativeLighting relightClip): a hint of it
    // round its outline, as if it lit the air about it - the doctor's censer green, the dragon's embers.
    if ((draw.lightCount & 0x80000000u) != 0u) {
        const uint g = draw.lightIndices[draw.lightCount & 0xFFFFu];
        if (g < header.count) {
            const float near = saturate(1.0f - distance(float3(lights[g].position), in.world) / kModelGlowReach);
            lit += min(float3(lights[g].color), 1.0f) * (kModelGlowRim * near * occlusion * powr(1.0f - saturate(dot(n, v)), 3.0f));
            lit += ownGlow(in.world, lights[g]);  // and, shown as its glow (config [glow]), the body near it by itself
        }
    }
    lit *= 1.0f - 0.5f * metal;  // metal is mostly its highlight
    const float peak = max(lit.r, max(lit.g, lit.b));
    if ((draw.flags & 16384u) != 0u && peak > 1.0f) lit /= peak;  // KEEP_HUE
    const float kept = shade ? in.color.a : 1.0f;
    float4 color = float4(picture.rgb * saturate(lit) * tint.rgb * kept, alpha);
    color.rgb += spec * tint.rgb * kept * mix(float3(1.0f), picture.rgb, metal);
    color.rgb *= wallShadow(in.world, in.normal, draw, header, lights, wallMap, camera.walls);
    return color;
}

// The interface (DK2M_COMMAND_DRAW_UI): screen-space triangles over the
// finished frame, positions in frame pixels from the top left, straight alpha.
struct UiVertex {  // DK2MUiVertex
    packed_float2 position;
    packed_float2 uv;
    uint color;
};

struct UiVaryings {
    float4 position [[position]];
    float2 uv;
    float4 color;
};

vertex UiVaryings uiVertex(uint vertexID [[vertex_id]], device const UiVertex *vertices [[buffer(0)]],
                           constant float2 &frameSize [[buffer(1)]]) {
    const UiVertex v = vertices[vertexID];
    UiVaryings out;
    out.position = float4(float2(v.position) / frameSize * float2(2.0f, -2.0f) + float2(-1.0f, 1.0f), 0.0f, 1.0f);
    out.uv = float2(v.uv);
    out.color = unpack_unorm4x8_to_float(v.color);
    return out;
}

fragment float4 uiFragment(UiVaryings in [[stage_in]], texture2d<float> image [[texture(0)]], sampler smp [[sampler(0)]]) {
    return image.sample(smp, in.uv) * in.color;
}

// Bloom: a low glow for lava, fire and torches. The bright part of the scene
// (by its strongest channel: the game's fire is saturated colour, not light
// above 1), blurred at half resolution in two passes, added back.
vertex ScreenVaryings screenVertex(uint vertexID [[vertex_id]]) {
    const float2 uv = float2((vertexID << 1) & 2, vertexID & 2);
    ScreenVaryings out;
    out.position = float4(uv * float2(2.0f, -2.0f) + float2(-1.0f, 1.0f), 0.0f, 1.0f);
    out.uv = uv;
    return out;
}

constant float kBloomThreshold = 0.65f;
constant float kBloomIntensity = 0.35f;
constant float kBloomWeights[5] = {0.227027f, 0.1945946f, 0.1216216f, 0.054054f, 0.016216f};  // 9 taps

fragment float4 bloomThreshold(ScreenVaryings in [[stage_in]], texture2d<float> scene [[texture(0)]], sampler smp [[sampler(0)]]) {
    const float4 color = scene.sample(smp, in.uv);
    const float brightness = max(color.r, max(color.g, color.b));
    return float4(color.rgb * saturate((brightness - kBloomThreshold) / (1.0f - kBloomThreshold)), 1.0f);
}

static float4 bloomBlur(texture2d<float> source, sampler smp, float2 uv, float2 texel) {
    float3 sum = source.sample(smp, uv).rgb * kBloomWeights[0];
    for (int i = 1; i < 5; ++i)
        sum += (source.sample(smp, uv + texel * float(i)).rgb + source.sample(smp, uv - texel * float(i)).rgb) * kBloomWeights[i];
    return float4(sum, 1.0f);
}

fragment float4 bloomBlurHorizontal(ScreenVaryings in [[stage_in]], texture2d<float> source [[texture(0)]], sampler smp [[sampler(0)]]) {
    return bloomBlur(source, smp, in.uv, float2(1.0f / float(source.get_width()), 0.0f));
}

fragment float4 bloomBlurVertical(ScreenVaryings in [[stage_in]], texture2d<float> source [[texture(0)]], sampler smp [[sampler(0)]]) {
    return bloomBlur(source, smp, in.uv, float2(0.0f, 1.0f / float(source.get_height())));
}

fragment float4 bloomComposite(ScreenVaryings in [[stage_in]], texture2d<float> scene [[texture(0)]], texture2d<float> bloom [[texture(1)]],
                               sampler smp [[sampler(0)]]) {
    const float4 color = scene.sample(smp, in.uv);
    return float4(color.rgb + bloom.sample(smp, in.uv).rgb * kBloomIntensity, color.a);
}

// The game's own shadows' masks (FrameProtocol.h DK2M_COMMAND_SHADOW_MASK): a model's posed draws seen
// from the light's side, into the mask's cell of the atlas (the pass's viewport) - black, its alpha
// the coverage (the pass's samples); a material with cut-outs where its texture is solid.
struct MaskView {  // HostRenderer.mm's, one a mask
    float4 centreRadius;
    float4 axes;  // across.xy, along.xy
    float sa, ca, pad0, pad1;
};
struct MaskVaryings {
    float4 position [[position]];
    float2 uv;
};
vertex MaskVaryings maskVertex(device const MeshVertex *vertices [[buffer(0)]], device const MaskView *views [[buffer(1)]],
                               uint vertexID [[vertex_id]], uint viewID [[instance_id]]) {
    const MeshVertex v = vertices[vertexID];
    const MaskView view = views[viewID];
    const float3 rel = float3(v.position) - view.centreRadius.xyz;
    const float k = 125.0f / (128.0f * view.centreRadius.w);
    MaskVaryings out;
    out.position = float4(dot(rel.xy, view.axes.xy) * k, -(dot(rel.xy, view.axes.zw) * view.ca - rel.z * view.sa) * k, 0.5f, 1.0f);
    out.uv = float2(v.u, v.v);
    return out;
}
fragment float4 maskFragment(MaskVaryings in [[stage_in]], texture2d<float> tex [[texture(0)]], sampler smp [[sampler(0)]]) {
    if (tex.sample(smp, in.uv).a < 0.5f) discard_fragment();  // a solid draw's is the white texture
    return float4(0.0f, 0.0f, 0.0f, 1.0f);
}

// Models posed here (FrameProtocol.h DK2M_COMMAND_DRAW_CLIP): a vertex of a registered clip - its
// point in two of the clip's frames, blended, through the model's place - written as the world-space
// MeshVertex an inline draw would have brought, into the frame's own vertices: the world pass and
// the shadows read them there as they read any others.
struct ClipVertex {  // DK2MClipVertex
    uint point;
    packed_float3 normal;
    float u, v;
    uint baseColor;
};
struct ClipPose {  // HostRenderer.mm's, one a posed surface
    float4 rows[3];        // the model's place: world = rows . (local, 1)
    uint pointsA, pointsB; // where the two frames' points begin, in floats
    float blend;
    uint firstVertex;      // the surface's first vertex in the clips' vertices
    uint outBase;          // its first vertex among the frame's posed ones
    uint lit;              // lit by the frame's lights: they and the ambient supply the colour, the vertex's own is left out (2: kept, a model's occlusion)
    uint pointsFrom;       // between two moves: the old one's frame,
    float fromWeight;      // and how much of it is left (0: none)
    uint bones;            // a skin's: where its matrices begin in `bones`, in floats, + 1 (0: a clip's frames)
    uint skin;             // and where its points' joints and weights begin in `points`
    uint tangents;         // where its vertices' tangents begin in `clipTangents`, + 1 (0: none)
    uint pad1;
};
struct ClipFrame { uint vertices, pad0, pad1, pad2; };  // how many vertices this frame poses

kernel void poseClips(device const float *points [[buffer(0)]],
                      device const ClipVertex *clipVertices [[buffer(1)]],
                      device const ClipPose *poses [[buffer(2)]],
                      device const uint *owners [[buffer(3)]],
                      device MeshVertex *posed [[buffer(4)]],
                      constant ClipFrame &frame [[buffer(5)]],
                      device const float *bones [[buffer(6)]],
                      device const float4 *clipTangents [[buffer(7)]],
                      device float4 *posedTangents [[buffer(8)]],
                      uint3 gid [[thread_position_in_grid]]) {
    const uint i = gid.x;
    if (i >= frame.vertices) return;
    const ClipPose pose = poses[owners[i]];
    const ClipVertex v = clipVertices[pose.firstVertex + (i - pose.outBase)];
    const uint a = pose.pointsA + 3u * v.point, b = pose.pointsB + 3u * v.point;
    const uint c = pose.pointsFrom + 3u * v.point;
    float3 local = mix(mix(float3(points[a], points[a + 1u], points[a + 2u]), float3(points[b], points[b + 1u], points[b + 2u]), pose.blend),
                             float3(points[c], points[c + 1u], points[c + 2u]), pose.fromWeight);
    float3 n = float3(v.normal);
    float4 tangent = pose.tangents != 0u ? clipTangents[pose.tangents - 1u + (i - pose.outBase)] : float4(0.0f);
    if (pose.bones != 0u) {
        // A skin's (DK2MDrawClipCommand.bone_count): the bind-pose point and normal through its joints'
        // matrices by their weights; the normal kept at length 1.
        const uint s = pose.skin + 8u * v.point;
        float4 m0 = 0.0f, m1 = 0.0f, m2 = 0.0f;
        for (uint k = 0u; k < 4u; ++k) {
            const float w = points[s + 4u + k];
            const uint j = (pose.bones - 1u) + 12u * uint(points[s + k]);
            m0 += w * float4(bones[j], bones[j + 1u], bones[j + 2u], bones[j + 3u]);
            m1 += w * float4(bones[j + 4u], bones[j + 5u], bones[j + 6u], bones[j + 7u]);
            m2 += w * float4(bones[j + 8u], bones[j + 9u], bones[j + 10u], bones[j + 11u]);
        }
        const float4 bind = float4(points[a], points[a + 1u], points[a + 2u], 1.0f);
        local = float3(dot(m0, bind), dot(m1, bind), dot(m2, bind));
        const float3 turned = float3(dot(m0.xyz, n), dot(m1.xyz, n), dot(m2.xyz, n));
        n = turned / max(length(turned), 1e-9f);
        tangent.xyz = float3(dot(m0.xyz, tangent.xyz), dot(m1.xyz, tangent.xyz), dot(m2.xyz, tangent.xyz));
    }
    const float4 at = float4(local, 1.0f);
    // The normal turns with the model and keeps its length (the matrix carries the model's size too).
    const float size = max(length(float3(pose.rows[0].x, pose.rows[1].x, pose.rows[2].x)), 1e-9f);
    MeshVertex out;
    out.position = float3(dot(pose.rows[0], at), dot(pose.rows[1], at), dot(pose.rows[2], at));
    out.normal = float3(dot(pose.rows[0].xyz, n), dot(pose.rows[1].xyz, n), dot(pose.rows[2].xyz, n)) / size;
    out.u = v.u;
    out.v = v.v;
    // As the lighting pass leaves an inline draw's: lit, no colour of its own - but a model lit per pixel (2) keeps it, its occlusion.
    out.baseColor = pose.lit == 1u ? (v.baseColor & 0xFF000000u) : v.baseColor;
    posed[i] = out;
    // The tangent turns as the normal does (no length kept: the model shader squares it to the normal).
    const float3 t = float3(dot(pose.rows[0].xyz, tangent.xyz), dot(pose.rows[1].xyz, tangent.xyz), dot(pose.rows[2].xyz, tangent.xyz));
    posedTangents[i] = float4(t, tangent.w);
}
