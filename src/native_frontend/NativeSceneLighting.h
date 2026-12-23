#pragma once
// Producer glue: map terrain + Terrain.kwd -> light sources, then the portable
// dk2_render relight pass over the world command stream.
//
// Sources, per frame, read-only from the terrain grid:
// - every non-solid cell whose terrain type has the Terrain.kwd light flag
//   emits its terrainLight colour at lightHeight above the cell centre;
// - cells whose type has the ambient flag add ambientLight to draws over them;
// - the Keeper hand light follows the cursor on the floor plane.
// Radius/intensity/global ambient are render policy (config/native-render.toml),
// not recovered original light placement.
#include "NativeInteractiveSelection.h"
#include "NativeRenderConfig.h"
#include "NativeTerrainGrid.h"
#include "dk2_data/TerrainBank.h"
#include "dk2_render/NativeLighting.h"

#include <cstdlib>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

namespace native_scene_lighting {

inline constexpr std::uint32_t kSolidFlag = 0x1u;  // Terrain.kwd flags bit 0 (Rock, Gold, walls...)

struct State {
    bool enabled = false;
    dk2::data::TerrainBank bank;
    dk2::render::LightingParams params;
    native_render_config::RenderSettings settings;  // full layered config (lighting + backdrop)
    std::vector<dk2::render::PointLight> lights;
    std::vector<dk2::render::PointLight> fill;  // terrain lights before the budget cut
    std::vector<dk2::render::PointLight> extra;  // from the app (room torches), added every frame
    std::vector<std::uint8_t> out;
    std::vector<float> ambient;  // per tile rgb, grid-sized
    int gridWidth = 0, gridHeight = 0;
    dk2::render::RelightStats stats;
    std::uint32_t frames = 0;
    std::array<std::uint32_t, 256> byType{};  // lights emitted per terrain id (first frame log)
    // Without traced shadows: lights do not reach a draw through solid cells (walls cast their
    // shadow a draw at a time), as the original's lights stop at walls.
    bool wallOcclusion = false;
    // ... but for the lights that cast, where the host shadows the walls per pixel by the map of solid
    // blocks (DK2M_INPUT_WALL_SHADOWS; NativeRenderLayer putWallMap): those reach the draw whole.
    bool hostWallShadows = false;
    std::vector<std::uint8_t> solid;  // per cell, this frame's grid
    // Draws are lit again only when they or something in their reach changed (dk2::render::RelightCache):
    // the lights are compared there; a cell whose terrain changed - its wall, its ambient - is told here.
    dk2::render::RelightCache cache;
    std::vector<std::uint8_t> terrain;  // the last frame's grid
};

// A light kept from a point by a solid cell on the line between them, the two end cells aside.
// A solid cell the line crosses below the blocks' tops (z -2; up is negative): over the tops - the
// hand over rock lighting the rock around - nothing is in the way.
inline bool wallBetween(void* ctx, float lx, float ly, float lz, float px, float py, float pz) {
    const auto* s = static_cast<const State*>(ctx);
    const int x0 = int(std::floor(lx)), y0 = int(std::floor(ly)), x1 = int(std::floor(px)), y1 = int(std::floor(py));
    const int steps = std::max(std::abs(x1 - x0), std::abs(y1 - y0)) * 2;
    for (int i = 1; i < steps; ++i) {
        const float t = float(i) / float(steps);
        const int x = int(std::floor(lx + (px - lx) * t)), y = int(std::floor(ly + (py - ly) * t));
        if ((x == x0 && y == y0) || (x == x1 && y == y1)) continue;
        if (x < 0 || y < 0 || x >= s->gridWidth || y >= s->gridHeight) continue;
        if (s->solid[std::size_t(y) * s->gridWidth + x] && lz + (pz - lz) * t > native_interactive_selection::kFloorZ - 1.0f) return true;
    }
    return false;
}

inline bool init(State& s, const char* terrainKwd, const std::vector<const char*>& configs,
                 std::string& error) {
    std::ifstream f(terrainKwd, std::ios::binary);
    const std::vector<std::uint8_t> bytes((std::istreambuf_iterator<char>(f)), {});
    if (!f.good() && !f.eof()) { error = std::string("cannot read ") + terrainKwd; return false; }
    if (!s.bank.parse(bytes.data(), bytes.size())) { error = std::string("not a Terrain.kwd bank: ") + terrainKwd; return false; }
    for (const char* path : configs)
        if (!native_render_config::overlay(path, s.settings, error)) return false;
    s.params = s.settings.lighting;
    s.enabled = s.params.enabled;
    return true;
}

inline void cellAmbient(void* ctx, int x, int y, float rgb[3]) {
    const auto* s = static_cast<const State*>(ctx);
    if (x < 0 || y < 0 || x >= s->gridWidth || y >= s->gridHeight) return;
    const float* a = &s->ambient[(static_cast<std::size_t>(y) * s->gridWidth + x) * 3u];
    rgb[0] = a[0]; rgb[1] = a[1]; rgb[2] = a[2];
}

// Rebuilds the light set from the grid and relights `in`. On success the lit
// stream is in s.out and its command count in outCommands.
inline bool relight(State& s, const native_render_layer::TerrainGrid& grid, const DK2MCameraSetCommand& camera,
             bool cursorValid, float cursorX, float cursorY,
             const std::uint8_t* in, std::size_t bytes, std::uint32_t commands,
             std::uint32_t& outCommands) {
    s.params.hostShadowsCasters = s.wallOcclusion && s.hostWallShadows;
    const dk2::render::LightingParams& p = s.params;
    // Only cells near rendered geometry can light it: bound the scan by the
    // world XY extent of the inline draws, grown by the largest light radius.
    float lo[2] = {1e9f, 1e9f}, hi[2] = {-1e9f, -1e9f};
    if (!dk2::render::inlineDrawBoundsXY(in, bytes, commands, lo, hi, &s.cache)) return false;
    float reach = std::max(p.terrainRadius, 1.0f);
    for (const auto& [id, radius] : s.settings.terrainLightRadius) reach = std::max(reach, radius);
    reach = std::min(reach, 4.0f);  // a light's radius stays under the falloff table's 4
    const int x0 = std::max(0, static_cast<int>(std::floor(lo[0] - reach)));
    const int y0 = std::max(0, static_cast<int>(std::floor(lo[1] - reach)));
    const int x1 = std::min(grid.width - 1, static_cast<int>(std::floor(hi[0] + reach)));
    const int y1 = std::min(grid.height - 1, static_cast<int>(std::floor(hi[1] + reach)));
    s.lights.clear();
    s.fill.clear();
    s.gridWidth = grid.width;
    s.gridHeight = grid.height;
    s.ambient.assign(static_cast<std::size_t>(grid.width) * grid.height * 3u, 0.0f);
    s.byType.fill(0u);
    for (int y = y0; y <= y1; ++y) {
        for (int x = x0; x <= x1; ++x) {
            const std::uint8_t terrain = grid.at(x, y);
            const dk2::data::TerrainDefinition* d = s.bank.find(terrain);
            if (d == nullptr) continue;
            if (d->hasAmbient()) {
                float* a = &s.ambient[(static_cast<std::size_t>(y) * grid.width + x) * 3u];
                for (int k = 0; k < 3; ++k) a[k] = d->ambientLight[k] / 255.0f * p.terrainAmbientScale;
            }
            if (!d->emitsLight() || (d->flags & kSolidFlag)) continue;
            dk2::render::PointLight l;
            l.x = x + 0.5f;
            l.y = y + 0.5f;
            l.z = -static_cast<float>(d->lightHeight) / 4096.0f;
            l.r = d->terrainLight[0] / 255.0f * p.terrainColorScale;
            l.g = d->terrainLight[1] / 255.0f * p.terrainColorScale;
            l.b = d->terrainLight[2] / 255.0f * p.terrainColorScale;
            if (const auto o = s.settings.terrainLightColor.find(terrain); o != s.settings.terrainLightColor.end()) {
                l.r = o->second[0] * p.terrainColorScale;
                l.g = o->second[1] * p.terrainColorScale;
                l.b = o->second[2] * p.terrainColorScale;
            }
            l.radius = p.terrainRadius;
            l.shadow = p.terrainShadows;
            l.fill = true;
            l.intensity = p.terrainIntensity;
            if (const auto o = s.settings.terrainLightRadius.find(terrain); o != s.settings.terrainLightRadius.end()) l.radius = o->second;
            if (const auto o = s.settings.terrainLightIntensity.find(terrain); o != s.settings.terrainLightIntensity.end()) l.intensity = o->second;
            s.fill.push_back(l);
            ++s.byType[terrain];
        }
    }
    // Up to 8192 lights a frame (the old Wine bridge took 1024: far out, floors past it went black), one slot kept for the hand light.
    // Lights in view come first (app lights such as torches before terrain
    // fill), then the rest: a map full of torches must not starve the view.
    constexpr std::size_t kFrameLights = 8192u;
    const auto inView = [&](const dk2::render::PointLight& l) {
        const float* m = camera.view_proj;  // column-major
        float c[4];
        for (int i = 0; i < 4; ++i) c[i] = m[i] * l.x + m[4 + i] * l.y + m[8 + i] * l.z + m[12 + i];
        const float margin = c[3] * 1.4f;  // the light's reach spills past the screen edge
        return c[3] > 0.0f && std::abs(c[0]) <= margin && std::abs(c[1]) <= margin;
    };
    const auto near = [&](const dk2::render::PointLight& l) {  // near drawn geometry at all
        return l.x >= x0 && l.x <= x1 + 1 && l.y >= y0 && l.y <= y1 + 1;
    };
    for (int pass = 0; pass < 4; ++pass) {
        const bool wantView = pass < 2;
        for (const dk2::render::PointLight& l : pass % 2 == 0 ? s.extra : s.fill) {
            if (s.lights.size() + 1 >= kFrameLights) break;
            if (!near(l) || inView(l) != wantView) continue;
            s.lights.push_back(l);
            if (pass % 2 == 0) {  // the app's lights, by [lighting.torch]
                dk2::render::PointLight& torch = s.lights.back();
                torch.intensity *= p.torchIntensity;
                torch.steady *= p.torchIntensity;
                torch.radius *= p.torchRadius;
                torch.r *= p.torchTint[0];
                torch.g *= p.torchTint[1];
                torch.b *= p.torchTint[2];
            }
        }
    }
    double wx = 0.0, wy = 0.0;
    if (cursorValid && p.handIntensity > 0.0f &&
        native_interactive_selection::pickFloor(camera, cursorX, cursorY, wx, wy)) {
        // Its height is above what the cursor is on: a block's top (z = floor - 1) under it too, not only
        // the floor - else over rock it hangs a quarter tile off the top and lights a hard disc.
        float surface = native_interactive_selection::kFloorZ;
        if (double tx = 0.0, ty = 0.0; native_interactive_selection::pickPlane(camera, cursorX, cursorY, double(surface) - 1.0, tx, ty) &&
                                       tx >= 0.0 && ty >= 0.0 && tx < grid.width && ty < grid.height) {
            const dk2::data::TerrainDefinition* d = s.bank.find(grid.at(int(tx), int(ty)));
            if (d != nullptr && (d->flags & kSolidFlag)) { wx = tx; wy = ty; surface -= 1.0f; }
        }
        dk2::render::PointLight hand;
        hand.x = static_cast<float>(wx);
        hand.y = static_cast<float>(wy);
        hand.z = surface - p.handHeight;
        hand.r = p.handColor[0];
        hand.g = p.handColor[1];
        hand.b = p.handColor[2];
        hand.radius = p.handRadius;
        hand.intensity = p.handIntensity;
        hand.shadow = true;
        s.lights.push_back(hand);
    }
    if (s.wallOcclusion) {
        s.solid.assign(std::size_t(grid.width) * grid.height, 0);
        for (int y = 0; y < grid.height; ++y)
            for (int x = 0; x < grid.width; ++x)
                if (const dk2::data::TerrainDefinition* d = s.bank.find(grid.at(x, y)); d != nullptr && (d->flags & kSolidFlag))
                    s.solid[std::size_t(y) * grid.width + x] = 1;
    }
    if (s.terrain.size() != std::size_t(grid.width) * grid.height) {
        s.terrain.assign(std::size_t(grid.width) * grid.height, 0);
        s.cache.clear();
    }
    for (int y = 0; y < grid.height; ++y)
        for (int x = 0; x < grid.width; ++x) {
            std::uint8_t& was = s.terrain[std::size_t(y) * grid.width + x];
            if (was == grid.at(x, y)) continue;
            was = grid.at(x, y);
            s.cache.touch(x, y);
        }
    static const bool kLightAll = std::getenv("DK2_RELIGHT_ALL") != nullptr;  // every draw lit every frame, to compare
    s.cache.lightAll = kLightAll;
    const bool ok = dk2::render::relightCommands(in, bytes, commands, s.lights, p, cellAmbient, &s,
                                                 s.out, outCommands, &s.stats, s.wallOcclusion ? wallBetween : nullptr, &s, &s.cache);
    if (ok && s.frames++ == 0) {
        std::string types;
        for (std::size_t id = 0; id < s.byType.size(); ++id)
            if (s.byType[id] != 0u)
                types += (types.empty() ? "" : ",") + std::string("\"") + std::to_string(id) + "\":" + std::to_string(s.byType[id]);
        std::fprintf(stderr, "NATIVE_LIGHTING {\"lights\":%u,\"inline_draws\":%u,\"lit_draws\":%u,\"max_per_draw\":%u,\"overflow_draws\":%u,\"by_type\":{%s}}\n",
                     s.stats.lights, s.stats.inlineDraws, s.stats.litDraws, s.stats.maxLightsOnDraw, s.stats.overflowDraws, types.c_str());
    }
    return ok;
}

}  // namespace native_scene_lighting
