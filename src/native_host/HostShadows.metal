// Ray-traced shadows, kept out of the
// mesh fragment shader: a ray query there costs on every pixel, traced or
// not. Three steps after the world pass (HostShadows.mm):
//   1. position pass  the opaque world draws again: world position (w = 1
//                     where covered) and normal
//   2. trace kernel   per half-resolution pixel, the strongest shadow-casting
//                     lights (Light.noShadow == 0) by the engine's own light
//                     term; one ray each; occluded terms darken
//   3. apply pass     full screen: scene colour *= the factor, upsampled from
//                     the 4 nearest half-resolution texels weighted by how
//                     close their world points are to the pixel's own
// The factor is 1 - min(maxDarkness, strength * sum(occluded light terms)).
// Compiled after HostShaderTypes.metal.
#include <metal_raytracing>
using namespace raytracing;

struct PositionVaryings {
    float4 position [[position]];
    float clipDistance [[clip_distance]];
    float3 world;
    float3 normal;
    float2 uv;
};

vertex PositionVaryings shadowPositionVertex(device const MeshVertex *vertices [[buffer(0)]], constant Camera &camera [[buffer(1)]],
                                             uint vertexID [[vertex_id]]) {
    const MeshVertex v = vertices[vertexID];
    PositionVaryings out;
    out.world = float3(v.position);
    out.normal = float3(v.normal);
    out.uv = float2(v.u, v.v);
    out.position = engineDepth(camera, camera.viewProj * float4(out.world, 1.0f));  // as the world pass
    out.clipDistance = out.position.w - 1e-3f;
    return out;
}

struct PositionOut {
    float4 world [[color(0)]];
    half4 normal [[color(1)]];
};

fragment PositionOut shadowPositionFragment(PositionVaryings in [[stage_in]]) {
    PositionOut out;
    out.world = float4(in.world, 1.0f);
    out.normal = half4(half3(normalize(in.normal)), 1.0h);
    return out;
}

// A material with cut-outs (wings, bars, coins): it is there only where its
// texture is solid, as the world pass drew it; seen from both sides.
constexpr sampler cutSampler(address::repeat, filter::linear, mip_filter::nearest);

fragment PositionOut shadowPositionCutFragment(PositionVaryings in [[stage_in]], bool front [[front_facing]],
                                               texture2d<half> tex [[texture(0)]]) {
    if (tex.sample(cutSampler, in.uv).a < 0.5h) discard_fragment();
    PositionOut out;
    out.world = float4(in.world, 1.0f);
    out.normal = half4(half3(normalize(in.normal) * (front ? 1.0f : -1.0f)), 1.0h);
    return out;
}

constant uint kCutTextures = 16;  // ShadowFrame::kCutTextures

struct TraceParams {  // HostShadows.mm's
    uint casterCount;
    uint maxLights;              // traced per pixel, at most kMaxTraced
    float strength;
    float maxDarkness;
    uint width, height;          // of the half-resolution factor
    uint fullWidth, fullHeight;  // of the position targets
    uint firstCut;               // geometries from this one on are cut-out textures' runs
    uint cutStart[kCutTextures]; // where each run begins in the caster indices
};

constant uint kMaxTraced = 8;

// The light term as the world pass adds it (strongest channel), 0 when the
// light does not reach the point.
static float lightTerm(float3 position, float3 normal, device const Light &light) {
    const float3 color = float3(light.color);
    return min(lightFactor(position, normal, light), 1.0f) * max3(color.r, color.g, color.b);
}

// Threadgroups of kTile x kTile pixels first cull the casting lights to the
// ones whose reach touches the tile's world bounds (together, up to
// kTileLights), then each pixel ranks only those.
constant uint kTile = 16;
constant uint kTileLights = 64;

kernel void shadowTrace(texture2d<float, access::read> worldTexture [[texture(0)]],
                        texture2d<half, access::read> normalTexture [[texture(1)]],
                        texture2d<half, access::write> factorTexture [[texture(2)]],
                        constant TraceParams &params [[buffer(0)]],
                        device const ushort *casters [[buffer(1)]],
                        constant LightsHeader &header [[buffer(2)]],
                        device const Light *lights [[buffer(3)]],
                        primitive_acceleration_structure accel [[buffer(4)]],
                        device const MeshVertex *vertices [[buffer(5)]],
                        device const uint *casterIndices [[buffer(6)]],
                        array<texture2d<half>, kCutTextures> cuts [[texture(3)]],
                        uint2 gid [[thread_position_in_grid]],
                        uint local [[thread_index_in_threadgroup]],
                        uint simdLane [[thread_index_in_simdgroup]],
                        uint simdGroup [[simdgroup_index_in_threadgroup]],
                        uint simdGroups [[simdgroups_per_threadgroup]]) {
    threadgroup float3 groupMin[kTile * kTile / 4], groupMax[kTile * kTile / 4];
    threadgroup float3 tileMin, tileMax;
    threadgroup atomic_uint tileCount;
    threadgroup ushort tileLights[kTileLights];

    const bool inside = gid.x < params.width && gid.y < params.height;
    // Each half-resolution texel samples the full-resolution pixel at 2x.
    const uint2 full = min(gid * 2u, uint2(params.fullWidth - 1, params.fullHeight - 1));
    const float4 world = inside ? worldTexture.read(full) : float4(0.0f);
    const bool covered = world.w != 0.0f;

    // Tile bounds of the covered pixels.
    const float big = 1e30f;
    float3 lo = covered ? world.xyz : float3(big), hi = covered ? world.xyz : float3(-big);
    lo = simd_min(lo);
    hi = simd_max(hi);
    if (simdLane == 0) { groupMin[simdGroup] = lo; groupMax[simdGroup] = hi; }
    if (local == 0) atomic_store_explicit(&tileCount, 0u, memory_order_relaxed);
    threadgroup_barrier(mem_flags::mem_threadgroup);
    if (local == 0) {
        float3 a = float3(big), b = float3(-big);
        for (uint g = 0; g < simdGroups; ++g) { a = min(a, groupMin[g]); b = max(b, groupMax[g]); }
        tileMin = a;
        tileMax = b;
    }
    threadgroup_barrier(mem_flags::mem_threadgroup);

    // The casting lights whose reach (sqrt distSqLimit) touches the tile.
    if (tileMin.x <= tileMax.x) {
        for (uint c = local; c < params.casterCount; c += kTile * kTile) {
            const uint i = casters[c];
            if (i >= header.count) continue;
            const float3 p = float3(lights[i].position);
            const float3 q = clamp(p, tileMin, tileMax);
            if (distance_squared(p, q) >= lights[i].distSqLimit) continue;
            const uint at = atomic_fetch_add_explicit(&tileCount, 1u, memory_order_relaxed);
            if (at < kTileLights) tileLights[at] = static_cast<ushort>(i);
        }
    }
    threadgroup_barrier(mem_flags::mem_threadgroup);
    if (!inside) return;
    if (!covered || is_null_primitive_acceleration_structure(accel)) {
        factorTexture.write(half4(1.0h), gid);
        return;
    }
    const uint count = min(atomic_load_explicit(&tileCount, memory_order_relaxed), kTileLights);
    const float3 position = world.xyz;
    const float3 normal = normalize(float3(normalTexture.read(full).xyz));

    // The strongest of the tile's lights at this point, strongest first.
    const uint wanted = min(params.maxLights, kMaxTraced);
    float term[kMaxTraced];
    uint index[kMaxTraced];
    uint found = 0;
    for (uint c = 0; c < count; ++c) {
        const uint i = tileLights[c];
        const float t = lightTerm(position, normal, lights[i]);
        if (t <= 0.0f) continue;
        uint slot = found < wanted ? found++ : wanted;
        if (slot == wanted) {
            if (!(t > term[wanted - 1])) continue;
            slot = wanted - 1;
        }
        while (slot > 0 && term[slot - 1] < t) {
            term[slot] = term[slot - 1];
            index[slot] = index[slot - 1];
            --slot;
        }
        term[slot] = t;
        index[slot] = i;
    }

    // Any hit ends a ray. A solid triangle is one at once; a triangle of a
    // cut-out material is a candidate, a hit where its texture is solid.
    float darkness = 0.0f;
    float3 kept = float3(0.0f), lost = float3(0.0f);  // a glow's shadow (glowShadow): the casters' light that reaches the point, a glow's that does not
    intersection_params rays;
    rays.assume_geometry_type(geometry_type::triangle);
    rays.accept_any_intersection(true);
    intersection_query<triangle_data> query;
    for (uint k = 0; k < found; ++k) {
        const float3 toLight = float3(lights[index[k]].position) - position;
        const float distance = length(toLight);
        const float skip = lightSkip(lights[index[k]]);
        if (distance <= skip + 0.05f) continue;
        const float3 direction = toLight / distance;
        // Off the surface toward the light; stop short of the light so its
        // own fixture (a torch mesh; the glowing body of the creature that carries it) does not shadow it.
        const float3 lift = normal * (dot(normal, direction) < 0.0f ? -1.0f : 1.0f);
        const ray shadowRay(position + lift * 0.02f, direction, 0.0f, distance - skip);
        query.reset(shadowRay, accel, rays);
        while (query.next()) {
            const uint run = query.get_candidate_geometry_id() - params.firstCut;
            if (run >= kCutTextures) continue;
            const uint at = params.cutStart[run] + 3u * query.get_candidate_primitive_id();
            const float2 b = query.get_candidate_triangle_barycentric_coord();
            const MeshVertex v0 = vertices[casterIndices[at]], v1 = vertices[casterIndices[at + 1u]], v2 = vertices[casterIndices[at + 2u]];
            const float2 uv = float2(v0.u, v0.v) * (1.0f - b.x - b.y) + float2(v1.u, v1.v) * b.x + float2(v2.u, v2.v) * b.y;
            if (cuts[run].sample(cutSampler, uv, level(0.0f)).a >= 0.5h) query.commit_triangle_intersection();
        }
        const bool shadowed = query.get_committed_intersection_type() != intersection_type::none;
        const float3 color = float3(lights[index[k]].color);
        const float3 light = color * (term[k] / max(max3(color.r, color.g, color.b), 1e-6f));
        if (lights[index[k]].glow != 0.0f) {
            if (shadowed) lost += light;
            else kept += light;
        } else if (shadowed) {
            darkness += term[k];
        } else {
            kept += light;
        }
    }
    const float3 factor = (1.0f - min(params.maxDarkness, params.strength * darkness)) * glowShadow(kept, lost, params.maxDarkness);
    factorTexture.write(half4(half3(factor), 1.0h), gid);
}

// Blended as dst * src: the factor darkens the resolved scene. Of the 4
// half-resolution texels around the pixel, each weighs bilinearly and by how
// near its world point is to this pixel's, so shadows do not bleed across
// edges.
constant float kUpsampleReach = 0.08f;  // world units: points further apart count little

fragment half4 shadowApplyFragment(ScreenVaryings in [[stage_in]], texture2d<half, access::read> factorTexture [[texture(0)]],
                                   texture2d<float, access::read> worldTexture [[texture(1)]]) {
    const uint2 fullSize = uint2(worldTexture.get_width(), worldTexture.get_height());
    const uint2 halfSize = uint2(factorTexture.get_width(), factorTexture.get_height());
    const uint2 pixel = min(uint2(in.position.xy), fullSize - 1u);
    const float4 own = worldTexture.read(pixel);
    if (own.w == 0.0f) return half4(1.0h);  // not world geometry
    const float2 at = (float2(pixel) + 0.5f) * 0.5f - 0.5f;  // in half-resolution texels
    const int2 base = int2(floor(at));
    const float2 f = at - float2(base);
    float3 sum = float3(0.0f);
    float weight = 0.0f;
    for (int j = 0; j < 2; ++j)
        for (int i = 0; i < 2; ++i) {
            const uint2 q = uint2(clamp(base + int2(i, j), int2(0), int2(halfSize) - 1));
            const float4 w = worldTexture.read(min(q * 2u, fullSize - 1u));
            if (w.w == 0.0f) continue;
            const float d2 = distance_squared(w.xyz, own.xyz);
            const float k = (i ? f.x : 1.0f - f.x) * (j ? f.y : 1.0f - f.y) * exp(-d2 / (kUpsampleReach * kUpsampleReach));
            sum += k * float3(factorTexture.read(q).rgb);
            weight += k;
        }
    return half4(weight > 1e-4f ? half3(sum / weight) : half3(1.0h), 1.0h);
}

// DK2_RT_DEBUG: red where the position pass saw the world, green the factor
// under it (green dark: shadowed), blue where the factor texel saw nothing.
fragment half4 shadowDebugFragment(ScreenVaryings in [[stage_in]], texture2d<half, access::read> factorTexture [[texture(0)]],
                                   texture2d<float, access::read> worldTexture [[texture(1)]]) {
    const uint2 fullSize = uint2(worldTexture.get_width(), worldTexture.get_height());
    const uint2 pixel = min(uint2(in.position.xy), fullSize - 1u);
    const float4 own = worldTexture.read(pixel);
    const uint2 q = min(pixel / 2u, uint2(factorTexture.get_width(), factorTexture.get_height()) - 1u);
    return half4(own.w != 0.0f ? 0.6h : 0.0h, factorTexture.read(q).r, worldTexture.read(min(q * 2u, fullSize - 1u)).w == 0.0f ? 0.6h : 0.0h, 1.0h);
}
