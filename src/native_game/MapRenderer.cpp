#include "MapRenderer.h"

#include <cstdlib>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace native_game {
namespace {

using Clock = std::chrono::steady_clock;

double msSince(Clock::time_point t) { return std::chrono::duration<double, std::milli>(Clock::now() - t).count(); }

// Height of the Keeper hand light above the floor (config/native-render.toml
// [lighting.hand] height default; presentation policy).
constexpr float kHandLightHeight = 1.25f;

// KTorch flame: 1.0 tile x scale 0.25, 20 frames; the step rate is not
// decoded (policy).
constexpr double kFlameFps = 15.0;
constexpr float kFlameHalfSize = 0.125f;

// The camera's eye, its z (up is negative): where the three planes of its matrix's x, y and w rows meet.
float eyeHeight(const DK2MCameraSetCommand& camera) {
    const float* m = camera.view_proj;  // column-major
    const double a[3][3] = {{m[0], m[4], m[8]}, {m[1], m[5], m[9]}, {m[3], m[7], m[11]}}, b[3] = {-m[12], -m[13], -m[15]};
    const auto det = [](const double r[3][3]) {
        return r[0][0] * (r[1][1] * r[2][2] - r[1][2] * r[2][1]) - r[0][1] * (r[1][0] * r[2][2] - r[1][2] * r[2][0]) +
               r[0][2] * (r[1][0] * r[2][1] - r[1][1] * r[2][0]);
    };
    const double whole = det(a);
    if (!(std::abs(whole) > 1e-12)) return -1e9f;  // no eye to find: as from above
    const double z[3][3] = {{a[0][0], a[0][1], b[0]}, {a[1][0], a[1][1], b[1]}, {a[2][0], a[2][1], b[2]}};
    return float(det(z) / whole);
}

}  // namespace

bool tileInView(const DK2MCameraSetCommand& camera, int x, int y, float top, float bottom) {
    const float* m = camera.view_proj;  // column-major
    int outside[5] = {};
    for (int c = 0; c < 8; ++c) {
        const float v[3] = {float(x + (c & 1)), float(y + ((c >> 1) & 1)), (c & 4) ? top : bottom};
        float clip[4];
        for (int i = 0; i < 4; ++i) clip[i] = m[i] * v[0] + m[4 + i] * v[1] + m[8 + i] * v[2] + m[12 + i];
        outside[0] += clip[0] < -clip[3];
        outside[1] += clip[0] > clip[3];
        outside[2] += clip[1] < -clip[3];
        outside[3] += clip[1] > clip[3];
        outside[4] += clip[3] <= 0.0f;
    }
    for (const int o : outside)
        if (o == 8) return false;
    return true;
}

MapRenderer::MapRenderer(const dk2::data::GameDefinitions& defs, const dk2::game::TerrainRules& rules,
                         const dk2::game::Balance& balance, CreatureModels& models, native_render_layer::Layer& layer,
                         int shadowLevel)
    : defs_(defs), rules_(rules), balance_(balance), models_(models), layer_(layer), shadowLevel_(shadowLevel) {
    if (shadowLevel_ > 0) {
        for (std::uint32_t m = 0; m < OriginalShadows::kMasks; ++m) layer_.addUnlitTexture(OriginalShadows::textureId(m));
        layer_.addUnlitTexture(DK2M_SHADOW_MASK_TEXTURE);  // the host's own masks
    }
    for (int f = 0; f < 20; ++f) {  // ktorch0..19, drawn unlit
        const std::uint32_t id = models_.textureId("ktorch" + std::to_string(f));
        if (id == 0) break;
        flameTextures_.push_back(id);
        layer_.addUnlitTexture(id);
    }
}

void MapRenderer::missing(const std::string& name) {
    if (missing_.insert(name).second) std::fprintf(stderr, "NATIVE_ROOMS missing piece %s\n", name.c_str());
}

void MapRenderer::update(const dk2::game::World& world) {
    tileKey_.resize(world.tiles.size() * 2);  // a tag changes no piece: tagging rebuilds nothing
    bool changed = false;
    for (std::size_t i = 0; i < world.tiles.size(); ++i) {
        const std::uint8_t key[2] = {world.tiles[i].terrain, world.tiles[i].owner};
        changed |= std::memcmp(&tileKey_[2 * i], key, 2) != 0;
        std::memcpy(&tileKey_[2 * i], key, 2);
    }
    std::vector<std::uint8_t> switches;  // the rooms' switches show on their pieces (a prison's bolt, a casino's indicator)
    for (const dk2::game::Room& r : world.rooms)
        switches.push_back(std::uint8_t(r.open | r.rigged << 1 | r.doorOpen() << 2 | (r.doorClosedAt > 0) << 3 | world.localHeartLost(r.owner) << 4));
    changed |= switches != switchKey_;
    switchKey_ = std::move(switches);
    if (!changed) return;
    ceilingStale_ = true;
    const auto start = Clock::now();
    buildRoomGeometry(world, defs_, rules_, balance_, geometry_);
    stats_.piecesMs += msSince(start);
    layer_.setOwnedCells(geometry_.cells);
    // The torches keep their flicker and the transient lights stay: setting the torches alone here put
    // out every carried light, and reset every torch, at each claimed tile.
    flickerMult_.resize(geometry_.lights.size(), 1.0f);
    publishLights();
    bake(world);
    ++stats_.rebuilds;
    stats_.rebuildMs += msSince(start);
}

// The colour a tile's pieces are drawn in (ARGB; white: as their art is): its room's ([rooms.*]
// tint), else its terrain's ([terrain.*] tint).
std::uint32_t MapRenderer::roomTint(const dk2::game::World& world, std::int32_t tile) const {
    if (tile < 0 || tile >= std::int32_t(world.tiles.size())) return 0xFFFFFFFFu;
    const dk2::game::Tile& t = world.tiles[std::size_t(tile)];
    if (t.roomIndex >= 0 && t.roomIndex < std::int32_t(world.rooms.size()))
        return 0xFF000000u | (std::uint32_t(balance_.behaviourOf(world.rooms[std::size_t(t.roomIndex)].definition).tint) & 0xFFFFFFu);
    const auto it = balance_.terrainTint.find(t.terrain);
    return it == balance_.terrainTint.end() ? 0xFFFFFFFFu : 0xFF000000u | (std::uint32_t(it->second) & 0xFFFFFFu);
}

// Static pieces are baked per tile; only tiles whose piece list changed are
// baked again. Objects animate and are emitted every frame.
void MapRenderer::bake(const dk2::game::World& world) {
    tiles_.resize(world.tiles.size());
    std::vector<std::vector<MeshPiece>> byTile(world.tiles.size());
    for (const MeshPiece& p : geometry_.pieces)
        if (p.object == 0 && world.inside(int(p.x), int(p.y))) byTile[std::size_t(int(p.y)) * world.width + int(p.x)].push_back(p);
    for (std::size_t t = 0; t < byTile.size(); ++t) {
        StaticTile& st = tiles_[t];
        const std::uint32_t tint = roomTint(world, std::int32_t(t));
        if (st.pieces == byTile[t] && st.tint == tint) continue;
        st.pieces = std::move(byTile[t]);
        st.tint = tint;
        const std::uint32_t had = st.commands;
        st.bytes.clear();
        st.commands = 0;
        for (const MeshPiece& p : st.pieces) {
            std::size_t at = st.bytes.size();
            if (!models_.emitMesh(p.mesh, p.x, p.y, p.z, p.yaw, st.bytes, st.commands)) missing(p.mesh);
            // A torch's holder casts no traced shadow (RoomGeometry.h MeshPiece::fixture).
            while (p.fixture && at + sizeof(DK2MDrawMeshInlineCommand) <= st.bytes.size()) {
                DK2MDrawMeshInlineCommand draw;
                std::memcpy(&draw, st.bytes.data() + at, sizeof draw);
                if (draw.header.size == 0) break;
                if (draw.header.type == DK2M_COMMAND_DRAW_MESH_INLINE) {
                    draw.flags |= DK2M_DRAW_MESH_NO_CAST;
                    std::memcpy(st.bytes.data() + at, &draw, sizeof draw);
                }
                at += draw.header.size;
            }
        }
        // A room's own colour ([rooms.*] tint: a mod's room has its base's pieces).
        for (std::size_t at = 0; tint != 0xFFFFFFFFu && at + sizeof(DK2MDrawMeshInlineCommand) <= st.bytes.size();) {
            DK2MDrawMeshInlineCommand draw;
            std::memcpy(&draw, st.bytes.data() + at, sizeof draw);
            if (draw.header.size == 0) break;
            if (draw.header.type == DK2M_COMMAND_DRAW_MESH_INLINE) {
                draw.tint = tint;
                std::memcpy(st.bytes.data() + at, &draw, sizeof draw);
            }
            at += draw.header.size;
        }
        // Its ids: the ones it has while they are enough; the ones no longer its draws are let go.
        st.keptSent = false;
        if (st.commands > st.keptRoom) {
            if (had != 0) droppedKept_.emplace_back(st.keptFirst, had);
            st.keptFirst = nextKept_;
            st.keptRoom = st.commands;
            nextKept_ += st.commands;
        } else if (had > st.commands) {
            droppedKept_.emplace_back(st.keptFirst + st.commands, had - st.commands);
        }
    }
}

// The ceiling's pieces (MapRenderer.h setCeiling), a tile at a time; only a tile whose heights changed is
// made again. Its heights and normals are those of a lattice of half tiles, the same from either side of
// an edge: so the pieces meet and are lit as one surface, and meet the blocks' tops along a wall.
void MapRenderer::bakeCeiling(const dk2::game::World& world) {
    const native_render_config::CeilingSettings& cfg = layer_.settings().ceiling;
    const bool all = !(cfg == ceilingBaked_) || ceilingTexture_ == 0 || ceiling_.size() != world.tiles.size();
    if (all) ceilingTexture_ = models_.textureId(cfg.texture);
    ceilingBaked_ = cfg;
    ceilingStale_ = false;
    ceiling_.resize(world.tiles.size());
    const float top = -2.0f;  // the blocks' tops (up is negative)
    const int w = world.width, h = world.height, lw = 2 * w + 1, lh = 2 * h + 1;
    std::vector<std::uint8_t> solid(std::size_t(w) * h);
    for (std::size_t t = 0; t < solid.size(); ++t) solid[t] = rules_[world.tiles[t].terrain].solid;
    const auto open = [&](int x, int y) { return x >= 0 && y >= 0 && x < w && y < h && !solid[std::size_t(y) * w + x]; };
    std::vector<float> lattice(std::size_t(lw) * lh, top);  // the point (i / 2, j / 2)
    if (cfg.shape == "original") {
        // CPCEngineInterface 0x5A1CA0 with the map element's four bits (+2 >> 12) at 0, as nothing found sets them:
        // a tile's middle half a tile up (its "at least 2.5"), an edge up where the tile across it is open, the
        // corners at the blocks' tops.
        const float high = top - cfg.rise;
        for (int j = 0; j < lh; ++j)
            for (int i = 0; i < lw; ++i) {
                const int x = i >> 1, y = j >> 1;
                const bool up = (i & 1) && (j & 1) ? open(x, y) : (i & 1) ? open(x, y - 1) && open(x, y) : (j & 1) ? open(x - 1, y) && open(x, y) : false;
                if (up) lattice[std::size_t(j) * lw + i] = high;
            }
    } else {
        // NATIVE POLICY "vault": the height grows with the way to the nearest block (or the map's edge), a parabola
        // that is level `reach` tiles out - a corridor is low, a hall tall.
        const int ring = int(std::ceil(cfg.reach));
        for (int j = 0; j < lh; ++j)
            for (int i = 0; i < lw; ++i) {
                const float px = 0.5f * float(i), py = 0.5f * float(j);
                float nearest = cfg.reach * cfg.reach;
                for (int ty = int(std::floor(py)) - ring; ty <= int(std::floor(py)) + ring; ++ty)
                    for (int tx = int(std::floor(px)) - ring; tx <= int(std::floor(px)) + ring; ++tx) {
                        if (open(tx, ty)) continue;
                        const float dx = std::max({float(tx) - px, 0.0f, px - float(tx + 1)}), dy = std::max({float(ty) - py, 0.0f, py - float(ty + 1)});
                        nearest = std::min(nearest, dx * dx + dy * dy);
                    }
                const float short_ = 1.0f - std::sqrt(nearest) / cfg.reach;
                lattice[std::size_t(j) * lw + i] = top - cfg.span * (1.0f - short_ * short_);
            }
    }
    const auto height = [&](int i, int j) { return lattice[std::size_t(std::clamp(j, 0, lh - 1)) * lw + std::clamp(i, 0, lw - 1)]; };
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            CeilingTile& ct = ceiling_[std::size_t(y) * w + x];
            const bool has = open(x, y) && ceilingTexture_ != 0;
            // What it is made from: its nine heights and, for its normals, the ring of points round them.
            std::array<float, 25> heights{};
            for (int b = -1; b < 4 && has; ++b)
                for (int a = -1; a < 4; ++a) heights[std::size_t((b + 1) * 5 + a + 1)] = height(2 * x + a, 2 * y + b);
            if (!all && has == !ct.bytes.empty() && (!has || heights == ct.heights)) continue;
            ct.heights = heights;
            ct.keptSent = false;
            if (ct.kept != 0) droppedKept_.emplace_back(ct.kept, 1u);  // (a changed piece is a new draw, as the map's are)
            ct.kept = 0;
            if (!has) {
                ct.bytes.clear();
                continue;
            }
            ct.kept = nextKept_++;
            DK2MMeshVertex vertices[9];
            for (int b = 0; b < 3; ++b)
                for (int a = 0; a < 3; ++a) {
                    const int i = 2 * x + a, j = 2 * y + b;
                    // Facing down: (-dz/dx, -dz/dy, 1), the slopes over the tile between the points either side.
                    const float nx = height(i - 1, j) - height(i + 1, j), ny = height(i, j - 1) - height(i, j + 1);
                    const float length = std::sqrt(nx * nx + ny * ny + 1.0f);
                    DK2MMeshVertex& v = vertices[b * 3 + a];
                    v = {};
                    v.px = float(x) + 0.5f * float(a);
                    v.py = float(y) + 0.5f * float(b);
                    v.pz = height(i, j);
                    v.nx = nx / length;
                    v.ny = ny / length;
                    v.nz = 1.0f / length;
                    v.u = v.px * cfg.repeat;
                    v.v = v.py * cfg.repeat;
                    v.base_color = 0xFFFFFFFFu;
                }
            // Each of its four cells cut across the tile's corner, edge to edge (with the corner down: a flat
            // middle and a facet to the corner). The hosts' front is clockwise: seen from below.
            std::uint16_t indices[24];
            std::size_t n = 0;
            for (int qb = 0; qb < 2; ++qb)
                for (int qa = 0; qa < 2; ++qa) {
                    const std::uint16_t p00 = std::uint16_t(qb * 3 + qa), p10 = p00 + 1, p01 = p00 + 3, p11 = p00 + 4;
                    for (const std::uint16_t index : (qa + qb) % 2 == 0 ? std::array<std::uint16_t, 6>{p00, p01, p10, p10, p01, p11}
                                                                         : std::array<std::uint16_t, 6>{p00, p11, p10, p00, p01, p11})
                        indices[n++] = index;
                }
            DK2MDrawMeshInlineCommand draw{};
            draw.header.type = DK2M_COMMAND_DRAW_MESH_INLINE;
            draw.header.size = std::uint32_t(sizeof draw + sizeof vertices + sizeof indices);
            draw.texture_id = ceilingTexture_;
            draw.flags = DK2M_DRAW_MESH_Z_ENABLE | DK2M_DRAW_MESH_Z_WRITE | DK2M_DRAW_MESH_NO_CAST;
            draw.tint = 0xFFFFFFFFu;
            draw.vertex_count = 9;
            draw.index_count = 24;
            ct.bytes.resize(draw.header.size);
            std::memcpy(ct.bytes.data(), &draw, sizeof draw);
            std::memcpy(ct.bytes.data() + sizeof draw, vertices, sizeof vertices);
            std::memcpy(ct.bytes.data() + sizeof draw + sizeof vertices, indices, sizeof indices);
        }
}

// The ceiling's pieces in view: kept draws, as the tiles' (emitGround).
void MapRenderer::emitCeiling(const dk2::game::World& world, const DK2MCameraSetCommand& camera, std::vector<std::uint8_t>& out,
                              std::uint32_t& commands) {
    if (ceilingStale_ || !(layer_.settings().ceiling == ceilingBaked_) || ceiling_.size() != world.tiles.size()) bakeCeiling(world);
    const float high = -2.0f - (ceilingBaked_.shape == "original" ? ceilingBaked_.rise : ceilingBaked_.span);
    for (std::size_t t = 0; t < ceiling_.size(); ++t) {
        CeilingTile& ct = ceiling_[t];
        if (ct.bytes.empty() || !tileInView(camera, int(t % world.width), int(t / world.width), high, -2.0f)) continue;
        DK2MKeptCommand kept{};
        kept.first_id = ct.kept;
        kept.count = 1;
        const auto put = [&](std::uint32_t type, std::size_t payload) {
            kept.header.type = type;
            kept.header.size = std::uint32_t(sizeof kept + payload);
            const auto* b = reinterpret_cast<const std::uint8_t*>(&kept);
            out.insert(out.end(), b, b + sizeof kept);
            ++commands;
        };
        if (!ct.keptSent) {
            put(DK2M_COMMAND_KEEP, ct.bytes.size());
            out.insert(out.end(), ct.bytes.begin(), ct.bytes.end());
            ct.keptSent = true;
        }
        put(DK2M_COMMAND_DRAW_KEPT, 0);
    }
}

// Torch flicker (static_createMeshes 0x5723D0): each torch light's multiplier
// steps by a random +-0.125 (the original's LCG) and stays in [0.5, 1];
// stepped 30 times a second (policy: the original steps once a frame).
void MapRenderer::flicker(double seconds) {
    if (seconds - lastFlicker_ < 1.0 / 30.0) return;
    lastFlicker_ = seconds;
    for (std::size_t i = 0; i < flickerMult_.size() && i < geometry_.flicker.size(); ++i) {
        if (!geometry_.flicker[i]) continue;
        flickerState_ = flickerState_ * 0x24A1u + 0x24DFu;
        flickerState_ = (flickerState_ >> 13) | (flickerState_ << 19);
        flickerMult_[i] = std::clamp(flickerMult_[i] + float(flickerState_) * 0x1p-34f - 0.125f, 0.5f, 1.0f);
    }
    publishLights();
}

// The layer's lights: the map's (torches at their flicker) and the transient ones (creatures', effects'),
// handed over whenever either changes - not only at a flicker step, which left the creatures' lights a
// frame behind, and out of a frame with a map rebuild.
void MapRenderer::publishLights() {
    flickeredLights_ = geometry_.lights;
    // A torch's steady light is what draws choose their lights by: a flicker step re-lights nothing but what holds its light in its vertices.
    for (dk2::render::PointLight& l : flickeredLights_) l.steady = l.intensity;
    for (std::size_t i = 0; i < flickeredLights_.size() && i < flickerMult_.size(); ++i) flickeredLights_[i].intensity *= flickerMult_[i];
    flickeredLights_.insert(flickeredLights_.end(), transientLights_.begin(), transientLights_.end());
    layer_.setExtraLights(flickeredLights_);
}

// Camera-facing additive quads, one draw per animation frame texture; all
// flames share one phase (createMeshes 0x43CC30).
void MapRenderer::emitFlames(const DK2MCameraSetCommand& camera, double seconds, std::vector<std::uint8_t>& out,
                             std::uint32_t& commands) {
    if (geometry_.flames.empty() || flameTextures_.empty()) return;
    const float* m = camera.view_proj;  // screen right and up in world space
    float right[3] = {m[0], m[4], m[8]}, up[3] = {m[1], m[5], m[9]};
    for (float* v : {right, up}) {
        const float n = std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
        if (n > 0) for (int k = 0; k < 3; ++k) v[k] /= n;
    }
    const std::size_t frame = static_cast<std::uint64_t>(seconds * kFlameFps) % flameTextures_.size();
    std::vector<DK2MMeshVertex> vertices;
    for (const Flame& f : geometry_.flames) {
        if (!tileInView(camera, int(f.x), int(f.y))) continue;
        static constexpr float kCorner[4][4] = {{-1, -1, 0, 1}, {1, -1, 1, 1}, {1, 1, 1, 0}, {-1, 1, 0, 0}};
        for (const auto& k : kCorner) {
            DK2MMeshVertex v{};
            v.px = f.x + (right[0] * k[0] + up[0] * k[1]) * kFlameHalfSize;
            v.py = f.y + (right[1] * k[0] + up[1] * k[1]) * kFlameHalfSize;
            v.pz = f.z + (right[2] * k[0] + up[2] * k[1]) * kFlameHalfSize;
            v.nz = -1.0f;
            v.u = k[2];
            v.v = k[3];
            v.base_color = 0xFFFFFFFFu;
            vertices.push_back(v);
        }
    }
    const auto put = [&out](const void* p, std::size_t n) {
        const auto* b = static_cast<const std::uint8_t*>(p);
        out.insert(out.end(), b, b + n);
    };
    constexpr std::size_t kQuadsPerDraw = 65536 / 4;  // 16-bit indices
    for (std::size_t first = 0; first < vertices.size(); first += 4 * kQuadsPerDraw) {
        const std::size_t quads = std::min(kQuadsPerDraw, (vertices.size() - first) / 4);
        DK2MDrawMeshInlineCommand draw{};
        draw.header.type = DK2M_COMMAND_DRAW_MESH_INLINE;
        draw.texture_id = flameTextures_[frame];
        draw.flags = DK2M_DRAW_MESH_ADDITIVE | DK2M_DRAW_MESH_Z_ENABLE;
        draw.tint = 0xFFFFFFFFu;
        draw.vertex_count = static_cast<std::uint32_t>(quads * 4);
        draw.index_count = static_cast<std::uint32_t>(quads * 6);
        const std::size_t indexBytes = draw.index_count * 2u, pad = (4 - indexBytes % 4) % 4;
        draw.header.size = static_cast<std::uint32_t>(sizeof draw + draw.vertex_count * sizeof(DK2MMeshVertex) + indexBytes + pad);
        put(&draw, sizeof draw);
        put(vertices.data() + first, draw.vertex_count * sizeof(DK2MMeshVertex));
        for (std::size_t q = 0; q < quads; ++q)
            for (const std::uint16_t i : {0, 1, 2, 0, 2, 3}) {
                const std::uint16_t index = static_cast<std::uint16_t>(q * 4 + i);
                put(&index, sizeof index);
            }
        out.insert(out.end(), pad, 0);
        ++commands;
    }
}

void MapRenderer::emitGround(const dk2::game::World& world, const DK2MCameraSetCommand& camera, std::optional<Point> hand,
                             std::vector<std::uint8_t>* models, std::vector<std::uint8_t>& out, std::uint32_t& commands) {
    // The tiles' baked draws are kept by the layer and the host: a frame names the ones in view
    // (16 bytes a tile) instead of carrying them. DK2_INLINE_MAP=1: carried every frame, as before, to compare.
    static const bool kInlineMap = std::getenv("DK2_INLINE_MAP") != nullptr;
    for (const auto& [first, count] : droppedKept_) {
        DK2MKeptCommand drop{};
        drop.header.type = DK2M_COMMAND_DROP_KEPT;
        drop.header.size = sizeof drop;
        drop.first_id = first;
        drop.count = count;
        const auto* b = reinterpret_cast<const std::uint8_t*>(&drop);
        out.insert(out.end(), b, b + sizeof drop);
        ++commands;
    }
    droppedKept_.clear();
    for (std::size_t t = 0; t < tiles_.size(); ++t) {
        StaticTile& st = tiles_[t];
        if (st.bytes.empty() || !tileInView(camera, int(t % world.width), int(t / world.width))) continue;
        if (kInlineMap) {
            out.insert(out.end(), st.bytes.begin(), st.bytes.end());
            commands += st.commands;
            continue;
        }
        DK2MKeptCommand kept{};
        kept.first_id = st.keptFirst;
        kept.count = st.commands;
        const auto put = [&](std::uint32_t type, std::size_t payload) {
            kept.header.type = type;
            kept.header.size = std::uint32_t(sizeof kept + payload);
            const auto* b = reinterpret_cast<const std::uint8_t*>(&kept);
            out.insert(out.end(), b, b + sizeof kept);
            ++commands;
        };
        if (!st.keptSent) {  // once after each baking: the tile's draws themselves
            put(DK2M_COMMAND_KEEP, st.bytes.size());
            out.insert(out.end(), st.bytes.begin(), st.bytes.end());
            st.keptSent = true;
        }
        put(DK2M_COMMAND_DRAW_KEPT, 0);
    }
    if (ceilingOn_ && layer_.settings().ceiling.enabled && eyeHeight(camera) > -2.0f) emitCeiling(world, camera, out, commands);
    // The original's dynamic shadows from the torches and the hand.
    stats_.shadowCasters = stats_.shadowDecals = 0;
    if (shadowLevel_ > 0 && originalShadows_) {
        shadowLights_.clear();
        for (const dk2::render::PointLight& l : geometry_.lights)
            if (l.shadow) shadowLights_.push_back(l);
        if (hand) {
            dk2::render::PointLight h;
            h.x = hand->x;
            h.y = hand->y;
            h.z = hand->z - kHandLightHeight;
            h.shadow = true;
            shadowLights_.push_back(h);
        }
        shadows_.render(casters_, shadowLights_, shadowLevel_,
                        [&](float x, float y) { return tileInView(camera, int(x), int(y)); },
                        [&](std::uint32_t texture, double u, double v) { return models_.pickAlpha(texture, u, v); },
                        models ? models->data() : nullptr, out, commands, hostMasks_,
                        [&](const std::uint8_t* clip, std::vector<float>& xyz, std::vector<std::uint32_t>& triangles, std::vector<float>& dots) {
                            return models_.poseOutline(clip, xyz, triangles, dots);
                        });
        stats_.shadowCasters = shadows_.lastCasters();
        stats_.shadowDecals = shadows_.lastDecals();
    }
}

void MapRenderer::emitFixtures(const dk2::game::World& world, const DK2MCameraSetCommand& camera, double seconds, double alpha,
                               std::vector<std::uint8_t>& out, std::uint32_t& commands) {
    emitFlames(camera, seconds, out, commands);
    flicker(seconds);
    struct Instanced {  // the rooms' objects posed by the host, as the world's are
        CreatureModels& models;
        ~Instanced() { models.setInstanced(false); }
    } instanced{models_};
    models_.setInstanced(instanced_);
    const double worldSeconds = (double(world.tick) + alpha) / dk2::game::kTicksPerSecond;  // the wheels turn on the world's clock (victims with them)
    for (const MeshPiece& p : geometry_.pieces) {
        const dk2::data::Definition* object = p.object ? defs_.objects().find(p.object) : nullptr;
        if (object == nullptr) continue;
        const double since = p.playFrom ? (double(world.tick - std::min(world.tick, p.playFrom)) + alpha) / dk2::game::kTicksPerSecond : seconds;
        if (!models_.emitObject(*object, since, p.x + p.offset[0], p.y + p.offset[1], p.z + p.offset[2],
                                p.yaw + float(worldSeconds) * p.spin + CreatureModels::kFacing, out, commands,
                                // additional resource k is art slot 4 + k (Objects.kwd: mesh 0x20, 84 bytes a slot)
                                p.art ? CreatureModels::kObjectMesh + std::size_t(4 + p.art) * 84 : CreatureModels::kObjectMesh,
                                nullptr, roomTint(world, world.inside(int(p.x), int(p.y)) ? int(p.y) * world.width + int(p.x) : -1), p.tilt[0],
                                p.tilt[1] + float(worldSeconds) * p.roll, p.frame, p.playFrom != 0))
            missing(object->name);
    }
}

MapRenderer::Stats MapRenderer::takeStats() {
    Stats s = stats_;
    stats_.rebuilds = 0;
    stats_.rebuildMs = stats_.piecesMs = 0.0;
    return s;
}

}  // namespace native_game
