#include "dk2_render/TerrainBackdrop.h"

#include "dk2_render/FrameProtocol.h"

#include <algorithm>
#include <cstring>
#include <deque>
#include <map>
#include <tuple>

namespace dk2::render {
namespace {

struct Quad {
    float p[4][3];
    float n[3];
};

struct Group {
    std::vector<Quad> quads;
};

// texture, chunk x, chunk y, liquid kind (0 ground, 1 water, 2 lava)
using Key = std::tuple<std::uint32_t, int, int, int>;

void putQuad(std::map<Key, Group>& groups, std::uint32_t texture, int cx, int cy, const Quad& q, int liquid = 0) {
    if (texture == 0) return;
    groups[Key{texture, cx, cy, liquid}].quads.push_back(q);
}

template <class T>
void append(std::vector<std::uint8_t>& out, const T& v) {
    const auto* b = reinterpret_cast<const std::uint8_t*>(&v);
    out.insert(out.end(), b, b + sizeof v);
}

}  // namespace

bool buildTerrainBackdrop(int width, int height, const std::uint8_t* terrain,
                          const std::uint8_t* sceneDraws,
                          const std::array<BackdropTerrainStyle, 256>& styles,
                          const BackdropParams& params, std::vector<std::uint8_t>& out,
                          std::uint32_t& commands, BackdropStats* stats) {
    if (width <= 0 || height <= 0 || terrain == nullptr || sceneDraws == nullptr || params.chunk <= 0)
        return false;
    const auto at = [&](int x, int y) -> const BackdropTerrainStyle* {
        if (x < 0 || y < 0 || x >= width || y >= height) return nullptr;
        const BackdropTerrainStyle& s = styles[terrain[y * width + x]];
        return s.present ? &s : nullptr;
    };
    const float zf = params.floorZ, zc = params.capZ, zl = params.liquidZ;
    // Water depth: tiles from the nearest ground (Chebyshev, capped), for the
    // modern water's opacity.
    constexpr int kDeep = 3;
    std::vector<std::uint8_t> shore(static_cast<std::size_t>(width) * height, 0);
    if (params.modernLiquids) {
        std::deque<int> open;
        for (int i = 0; i < width * height; ++i) {
            const BackdropTerrainStyle& s = styles[terrain[i]];
            const bool water = s.present && s.liquid && !s.emissive;
            shore[i] = water ? kDeep : 0;
            if (!water) open.push_back(i);
        }
        while (!open.empty()) {
            const int i = open.front();
            open.pop_front();
            const int x = i % width, y = i / width;
            for (int dy = -1; dy <= 1; ++dy)
                for (int dx = -1; dx <= 1; ++dx) {
                    const int nx = x + dx, ny = y + dy;
                    if (nx < 0 || ny < 0 || nx >= width || ny >= height) continue;
                    const int n = ny * width + nx;
                    if (shore[n] > shore[i] + 1) { shore[n] = std::uint8_t(shore[i] + 1); open.push_back(n); }
                }
        }
    }
    // A corner's opacity: the level's bed pieces lie only under water tiles
    // beside ground (RoomGeometry liquidBed, 0x43E440), so water reaches
    // deepWaterAlpha at every corner that touches a tile two or more out
    // (nothing under it to see) and is waterAlpha where it meets the ground.
    const auto waterAlphaAt = [&](float px, float py) {
        const int cx = int(px), cy = int(py);
        int nearest = kDeep, farthest = 0;
        for (int dy = -1; dy <= 0; ++dy)
            for (int dx = -1; dx <= 0; ++dx) {
                const int x = cx + dx, y = cy + dy;
                const int d = (x < 0 || y < 0 || x >= width || y >= height) ? 0 : shore[y * width + x];
                nearest = std::min(nearest, d);
                farthest = std::max(farthest, d);
            }
        const float depth = farthest >= 2 ? 1.0f : nearest == 0 ? 0.0f : 0.6f;
        return params.waterAlpha + (params.deepWaterAlpha - params.waterAlpha) * depth;
    };

    std::map<Key, Group> groups;
    for (int y = 0; y < height; ++y) {
        for (int x = 0; x < width; ++x) {
            if (sceneDraws[y * width + x]) continue;
            const BackdropTerrainStyle* s = at(x, y);
            if (s == nullptr) continue;
            const int cx = x / params.chunk, cy = y / params.chunk;
            const float x0 = float(x), x1 = float(x + 1), y0 = float(y), y1 = float(y + 1);
            if (s->solid) {
                putQuad(groups, s->topTexture, cx, cy,
                        Quad{{{x0, y0, zc}, {x1, y0, zc}, {x1, y1, zc}, {x0, y1, zc}}, {0, 0, -1}});
                // Side walls toward open neighbours, from the cap down to the
                // neighbour's ground (floor or liquid bed).
                struct Side { int dx, dy; float ax, ay, bx, by, nx, ny; };
                const Side sides[4] = {
                    {0, -1, x1, y0, x0, y0, 0, -1},
                    {1, 0, x1, y1, x1, y0, 1, 0},
                    {0, 1, x0, y1, x1, y1, 0, 1},
                    {-1, 0, x0, y0, x0, y1, -1, 0},
                };
                for (const Side& e : sides) {
                    const BackdropTerrainStyle* n = at(x + e.dx, y + e.dy);
                    if (n == nullptr || n->solid) continue;
                    const float bottom = n->liquid ? zl : zf;
                    putQuad(groups, s->wallTexture, cx, cy,
                            Quad{{{e.ax, e.ay, zc}, {e.bx, e.by, zc}, {e.bx, e.by, bottom}, {e.ax, e.ay, bottom}},
                                 {e.nx, e.ny, 0}});
                }
            } else {
                const float z = s->liquid ? zl : zf;
                const int liquid = s->liquid && params.modernLiquids ? (s->emissive ? 2 : 1) : 0;
                putQuad(groups, s->floorTexture, cx, cy,
                        Quad{{{x0, y0, z}, {x1, y0, z}, {x1, y1, z}, {x0, y1, z}}, {0, 0, -1}}, liquid);
                if (s->liquid) {
                    // Banks: from the neighbouring ground down to the liquid,
                    // facing into this cell (also next to Scene-drawn floors).
                    struct Side { int dx, dy; float ax, ay, bx, by, nx, ny; };
                    const Side sides[4] = {
                        {0, -1, x0, y0, x1, y0, 0, 1},
                        {1, 0, x1, y0, x1, y1, -1, 0},
                        {0, 1, x1, y1, x0, y1, 0, -1},
                        {-1, 0, x0, y1, x0, y0, 1, 0},
                    };
                    for (const Side& e : sides) {
                        const BackdropTerrainStyle* n = at(x + e.dx, y + e.dy);
                        if (n == nullptr || n->liquid) continue;
                        // Solid neighbours drawn by the backdrop already reach
                        // the liquid; Scene-drawn ones stop at the floor plane.
                        if (n->solid && !sceneDraws[(y + e.dy) * width + (x + e.dx)]) continue;
                        putQuad(groups, params.bankTexture, cx, cy,
                                Quad{{{e.ax, e.ay, zf}, {e.bx, e.by, zf}, {e.bx, e.by, zl}, {e.ax, e.ay, zl}},
                                     {e.nx, e.ny, 0}});
                    }
                }
            }
        }
    }

    constexpr std::size_t kMaxQuadsPerDraw = 65536u / 4u;
    BackdropStats local{};
    for (const auto& [key, group] : groups) {
        for (std::size_t first = 0; first < group.quads.size(); first += kMaxQuadsPerDraw) {
            const std::size_t n = std::min(kMaxQuadsPerDraw, group.quads.size() - first);
            const std::uint32_t vertexCount = static_cast<std::uint32_t>(n * 4);
            const std::uint32_t indexCount = static_cast<std::uint32_t>(n * 6);
            const std::size_t indexBytes = indexCount * sizeof(std::uint16_t);
            const std::size_t pad = (4 - indexBytes % 4) % 4;
            DK2MDrawMeshInlineCommand draw{};
            draw.header.type = DK2M_COMMAND_DRAW_MESH_INLINE;
            draw.header.size = static_cast<std::uint32_t>(sizeof draw + vertexCount * sizeof(DK2MMeshVertex) + indexBytes + pad);
            const int liquid = std::get<3>(key);
            draw.texture_id = std::get<0>(key);
            draw.flags = params.drawFlags;
            draw.tint = 0xFFFFFFFFu;
            if (liquid == 1) {  // translucent over its bed: blended, depth-tested, no depth write
                draw.flags = (params.drawFlags & ~std::uint32_t(DK2M_DRAW_MESH_Z_WRITE)) | DK2M_DRAW_MESH_ALPHA_BLEND |
                             DK2M_DRAW_MESH_LIQUID_WATER | DK2M_DRAW_MESH_LIQUID_SHORE;
                draw.tint = params.waterTint;
            } else if (liquid == 2) {
                draw.flags = params.drawFlags | DK2M_DRAW_MESH_LIQUID_LAVA | DK2M_DRAW_MESH_LIQUID_SHORE;
                draw.tint = params.lavaTint;
            }
            draw.vertex_count = vertexCount;
            draw.index_count = indexCount;
            append(out, draw);
            static const float uv[4][2] = {{0, 0}, {1, 0}, {1, 1}, {0, 1}};
            for (std::size_t q = first; q < first + n; ++q) {
                const Quad& quad = group.quads[q];
                for (int k = 0; k < 4; ++k) {
                    // Liquids: world-space UVs, continuous across tiles (no per-tile restart).
                    const float u = liquid ? quad.p[k][0] : uv[k][0], v0 = liquid ? quad.p[k][1] : uv[k][1];
                    std::uint32_t color = 0xFFFFFFFFu;
                    if (liquid == 1) {  // water opacity by depth, in the vertex alpha
                        const float a = std::clamp(waterAlphaAt(quad.p[k][0], quad.p[k][1]), 0.0f, 1.0f);
                        color = (static_cast<std::uint32_t>(a * 255.0f + 0.5f) << 24) | 0x00FFFFFFu;
                    }
                    DK2MMeshVertex v{quad.p[k][0], quad.p[k][1], quad.p[k][2],
                                     quad.n[0], quad.n[1], quad.n[2], u, v0, color};
                    append(out, v);
                }
            }
            for (std::size_t q = 0; q < n; ++q) {
                const std::uint16_t b = static_cast<std::uint16_t>(q * 4);
                const std::uint16_t idx[6] = {b, std::uint16_t(b + 1), std::uint16_t(b + 2),
                                              b, std::uint16_t(b + 2), std::uint16_t(b + 3)};
                append(out, idx);
            }
            out.insert(out.end(), pad, 0);
            ++commands;
            ++local.draws;
            local.quads += static_cast<std::uint32_t>(n);
        }
    }
    if (stats != nullptr) *stats = local;
    return true;
}

bool buildLiquidShore(int width, int height, const std::uint8_t* terrain,
                      const std::array<BackdropTerrainStyle, 256>& styles, const float* bed,
                      const LiquidShoreParams& params, int x0, int y0, int x1, int y1,
                      std::vector<std::uint8_t>& pixels) {
    const int R = std::max(params.cells, 1);
    const int latticeW = width * R + 1, latticeH = height * R + 1;
    bool changed = false;
    if (pixels.size() != std::size_t(latticeW) * latticeH * 4) {
        pixels.assign(std::size_t(latticeW) * latticeH * 4, 0);
        for (std::size_t i = 3; i < pixels.size(); i += 4) pixels[i] = 255;
        changed = true;
    }
    if (width <= 0 || height <= 0 || terrain == nullptr) return changed;
    // Worked out over the changed tiles and four more each way (a distance
    // counts up to one tile and the room is looked for within one), written
    // back without the outer two of those, which lack their own surroundings.
    constexpr int kReach = 4, kKeep = 2;
    const int tx0 = std::max(x0 - kReach, 0), ty0 = std::max(y0 - kReach, 0);
    const int tx1 = std::min(x1 + kReach, width - 1), ty1 = std::min(y1 + kReach, height - 1);
    if (tx0 > tx1 || ty0 > ty1) return changed;
    const int i0 = tx0 * R, j0 = ty0 * R, w = (tx1 - tx0 + 1) * R + 1, h = (ty1 - ty0 + 1) * R + 1;
    enum : int { kUnknown = -1, kLand = 0, kWater = 1, kLava = 2 };
    const auto kindAt = [&](int x, int y) -> int {
        if (x < 0 || y < 0 || x >= width || y >= height) return kUnknown;
        const BackdropTerrainStyle& s = styles[terrain[y * width + x]];
        if (!s.present) return kUnknown;
        if (!s.solid && s.liquid) return s.emissive ? kLava : kWater;
        return s.topTexture == 0 && s.wallTexture == 0 && s.floorTexture == 0 ? kUnknown : kLand;
    };
    // Each point's depth under the surface (negative: dry) and whether it is on a liquid at all.
    std::vector<float> depth(std::size_t(w) * h), far(std::size_t(w) * h);
    std::vector<std::uint8_t> liquid(std::size_t(w) * h, 0);
    for (int j = 0; j < h; ++j)
        for (int i = 0; i < w; ++i) {
            const int li = i0 + i, lj = j0 + j;
            // The one, two or four tiles the point is in or on the border of.
            const int ax = li % R == 0 ? li / R - 1 : li / R, bx = li / R, ay = lj % R == 0 ? lj / R - 1 : lj / R, by = lj / R;
            bool land = false, water = false, lava = false;
            for (int y = ay; y <= by; ++y)
                for (int x = ax; x <= bx; ++x) {
                    const int k = kindAt(x, y);
                    land |= k == kLand;
                    water |= k == kWater;
                    lava |= k == kLava;
                }
            const std::size_t at = std::size_t(j) * w + i;
            // A tile's border with land is dry: with beds, as far above the surface as the
            // floor is (the beds rise to it there); without, just at it - the border is the shore.
            const float dry = bed != nullptr ? -0.2f : 0.0f;
            if (!water && !lava) { depth[at] = land ? dry : 0.3f; continue; }
            liquid[at] = 1;
            const float z = bed != nullptr ? bed[std::size_t(lj) * latticeW + li] : kNoBed;
            depth[at] = land ? dry : water && lava ? dry * 0.5f : z >= kNoBed ? 0.3f : z - params.liquidZ;
        }
    // The distance to the nearest dry point: next to one, the part of the
    // step that is under the surface; from there on by steps (two sweeps,
    // straight and diagonal).
    const float step = 1.0f / float(R), diagonal = step * 1.41421356f;
    static constexpr int kN[8][2] = {{-1, -1}, {0, -1}, {1, -1}, {-1, 0}, {1, 0}, {-1, 1}, {0, 1}, {1, 1}};
    for (int j = 0; j < h; ++j)
        for (int i = 0; i < w; ++i) {
            const std::size_t at = std::size_t(j) * w + i;
            far[at] = 1.0f;
            if (!liquid[at] || depth[at] <= 0.0f) { far[at] = liquid[at] ? 0.0f : 1.0f; continue; }
            for (const auto& n : kN) {
                const int x = i + n[0], y = j + n[1];
                if (x < 0 || y < 0 || x >= w || y >= h) continue;
                const std::size_t q = std::size_t(y) * w + x;
                if (depth[q] > 0.0f) continue;  // under the surface too, or ground that is no bank
                const float part = depth[at] / (depth[at] - depth[q]);
                far[at] = std::min(far[at], part * (n[0] != 0 && n[1] != 0 ? diagonal : step));
            }
        }
    const auto relax = [&](int i, int j, int first, int last) {
        const std::size_t at = std::size_t(j) * w + i;
        if (!liquid[at] || depth[at] <= 0.0f) return;
        for (int k = first; k <= last; ++k) {
            const int x = i + kN[k][0], y = j + kN[k][1];
            if (x < 0 || y < 0 || x >= w || y >= h) continue;
            const std::size_t q = std::size_t(y) * w + x;
            if (!liquid[q] || depth[q] <= 0.0f) continue;
            far[at] = std::min(far[at], far[q] + (kN[k][0] != 0 && kN[k][1] != 0 ? diagonal : step));
        }
    };
    for (int j = 0; j < h; ++j)
        for (int i = 0; i < w; ++i) relax(i, j, 0, 3);
    for (int j = h - 1; j >= 0; --j)
        for (int i = w - 1; i >= 0; --i) relax(i, j, 4, 7);
    // The room: the greatest distance within three quarters of a tile, each way in turn.
    const int span = std::max(R * 3 / 4, 1);
    std::vector<float> rows(far.size()), room(far.size());
    for (int j = 0; j < h; ++j)
        for (int i = 0; i < w; ++i) {
            float m = 0.0f;
            for (int x = std::max(i - span, 0); x <= std::min(i + span, w - 1); ++x)
                if (liquid[std::size_t(j) * w + x]) m = std::max(m, far[std::size_t(j) * w + x]);
            rows[std::size_t(j) * w + i] = m;
        }
    for (int j = 0; j < h; ++j)
        for (int i = 0; i < w; ++i) {
            float m = 0.0f;
            for (int y = std::max(j - span, 0); y <= std::min(j + span, h - 1); ++y) m = std::max(m, rows[std::size_t(y) * w + i]);
            room[std::size_t(j) * w + i] = m;
        }
    const int kx0 = x0 - kKeep <= 0 ? 0 : (x0 - kKeep) * R, ky0 = y0 - kKeep <= 0 ? 0 : (y0 - kKeep) * R;
    const int kx1 = x1 + kKeep >= width - 1 ? latticeW - 1 : (x1 + kKeep + 1) * R;
    const int ky1 = y1 + kKeep >= height - 1 ? latticeH - 1 : (y1 + kKeep + 1) * R;
    const auto byte = [](float v) { return std::uint8_t(std::clamp(v, 0.0f, 1.0f) * 255.0f + 0.5f); };
    for (int j = std::max(ky0, j0); j <= std::min(ky1, j0 + h - 1); ++j)
        for (int i = std::max(kx0, i0); i <= std::min(kx1, i0 + w - 1); ++i) {
            const std::size_t at = std::size_t(j - j0) * w + (i - i0);
            std::uint8_t* p = &pixels[(std::size_t(j) * latticeW + i) * 4];
            const std::uint8_t green = liquid[at] ? byte(room[at]) : 0, red = liquid[at] ? byte(far[at]) : 0;
            changed = changed || p[1] != green || p[2] != red;
            p[1] = green;
            p[2] = red;
        }
    return changed;
}

}  // namespace dk2::render
