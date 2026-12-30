#include "FogOfWar.h"

#include "MapRenderer.h"

#include <algorithm>
#include <climits>
#include <cmath>
#include <cstring>

namespace native_game {
namespace {

constexpr int kMistSize = 128;     // texture side, tileable
constexpr int kMistLattice = 8;    // coarsest noise cells per side
constexpr float kBlockTop = -2.0f; // fog blocks' tops (up is -z)
constexpr float kSightOfEvilPeak = 5.0f;  // tiles: the original's ramp tops out at 0x500 / 256

template <class T> void put(std::vector<std::uint8_t>& out, const T& v) {
    const auto* b = reinterpret_cast<const std::uint8_t*>(&v);
    out.insert(out.end(), b, b + sizeof v);
}

// Tileable fractal value noise in alpha over a flat colour (the host takes
// only the alpha of a vertex colour, so the colour lives in the texture).
// `wisps`: how far it thins between its wisps (0 even, 1 clear gaps).
std::vector<std::uint8_t> mistPixels(const float rgb[3], float wisps) {
    std::vector<float> value(kMistSize * kMistSize, 0.0f);
    std::uint32_t seed = 0x2545F491u;
    const auto rnd = [&] { seed = seed * 1664525u + 1013904223u; return float(seed >> 8) / float(1u << 24); };
    float amplitude = 1.0f, total = 0.0f;
    for (int cells = kMistLattice; cells <= kMistSize / 4; cells *= 2, amplitude *= 0.5f) {
        std::vector<float> lattice(cells * cells);
        for (float& l : lattice) l = rnd();
        for (int y = 0; y < kMistSize; ++y)
            for (int x = 0; x < kMistSize; ++x) {
                const float fx = float(x) * cells / kMistSize, fy = float(y) * cells / kMistSize;
                const int x0 = int(fx), y0 = int(fy), x1 = (x0 + 1) % cells, y1 = (y0 + 1) % cells;
                const float tx = fx - x0, ty = fy - y0;
                const float sx = tx * tx * (3 - 2 * tx), sy = ty * ty * (3 - 2 * ty);
                const float a = lattice[y0 * cells + x0] + (lattice[y0 * cells + x1] - lattice[y0 * cells + x0]) * sx;
                const float b = lattice[y1 * cells + x0] + (lattice[y1 * cells + x1] - lattice[y1 * cells + x0]) * sx;
                value[y * kMistSize + x] += amplitude * (a + (b - a) * sy);
            }
        total += amplitude;
    }
    std::vector<std::uint8_t> bgra(kMistSize * kMistSize * 4, 0xFF);
    const auto c = [](float v) { return std::uint8_t(std::lround(std::clamp(v, 0.0f, 1.0f) * 255.0f)); };
    for (int i = 0; i < kMistSize * kMistSize; ++i) {
        bgra[i * 4 + 0] = c(rgb[2]);
        bgra[i * 4 + 1] = c(rgb[1]);
        bgra[i * 4 + 2] = c(rgb[0]);
        const float v = std::clamp((value[i] / total - 0.25f) / 0.6f, 0.0f, 1.0f);
        bgra[i * 4 + 3] = std::uint8_t(std::lround(255.0f * (1.0f - wisps + wisps * v)));
    }
    return bgra;
}

std::uint32_t argb(const float rgb[3], float alpha) {
    const auto c = [](float v) { return std::uint32_t(std::lround(std::clamp(v, 0.0f, 1.0f) * 255.0f)); };
    return c(alpha) << 24 | c(rgb[0]) << 16 | c(rgb[1]) << 8 | c(rgb[2]);
}

}  // namespace

FogOfWar::FogOfWar(const dk2::data::GameDefinitions& defs, CreatureModels& models, native_render_layer::Layer& layer,
                   const native_render_config::FogSettings& settings, dk2::game::PlayerId viewer)
    : settings_(settings), viewer_(viewer) {
    if (const dk2::data::Definition* fog = defs.terrain().findByName("Fog Of War")) fogTerrain_ = std::uint8_t(fog->id);
    const dk2::game::TerrainRules rules(defs);
    for (int id = 0; id < 256; ++id) revealedTerrain_[std::size_t(id)] = rules[std::uint8_t(id)].revealThroughFog();
    if (settings_.style == "modern") {
        // The drifting layers in their own colour when they have one ([fog] mist): lighter than
        // the fog under them, their wisps show over it.
        mistTexture_ = models.addTexture("native_fog_mist", kMistSize, kMistSize,
                                         mistPixels(settings_.mist[0] < 0.0f ? settings_.color : settings_.mist,
                                                    std::clamp(settings_.wisps, 0.0f, 1.0f)));
        rimTexture_ = models.addTexture("native_fog_rim", kMistSize, kMistSize, mistPixels(settings_.glow, 0.45f));
        const float flat[3] = {settings_.color[0], settings_.color[1], settings_.color[2]};
        std::vector<std::uint8_t> solid(4 * 4 * 4, 0xFF);  // the fog's colour, opaque: deep in it nothing shows
        for (int i = 0; i < 16; ++i) {
            solid[i * 4 + 0] = std::uint8_t(std::lround(std::clamp(flat[2], 0.0f, 1.0f) * 255.0f));
            solid[i * 4 + 1] = std::uint8_t(std::lround(std::clamp(flat[1], 0.0f, 1.0f) * 255.0f));
            solid[i * 4 + 2] = std::uint8_t(std::lround(std::clamp(flat[0], 0.0f, 1.0f) * 255.0f));
        }
        solidTexture_ = models.addTexture("native_fog_solid", 4, 4, solid);
        // Fog a creature perceives through the walls (0x48CC90: within its perception, not seen) stays fog
        // and is lit with the Claim Scan colour: CLAIM_SCAN_LIGHT_RED/GREEN/BLUE, 200/80/35 (the original's;
        // .cache/agent-fog/report.md 7). NATIVE POLICY: the original lights the tile; here a veil of that
        // colour lies on the fog over it (a light a tile would crowd the torches out of a draw's lights).
        std::vector<std::uint8_t> scan(4 * 4 * 4, 0xFF);
        for (int i = 0; i < 16; ++i) { scan[i * 4 + 0] = 35; scan[i * 4 + 1] = 80; scan[i * 4 + 2] = 200; }
        scanTexture_ = models.addTexture("native_fog_scan", 4, 4, scan);
        layer.addUnlitTexture(scanTexture_);
        layer.addUnlitTexture(mistTexture_);
        layer.addUnlitTexture(rimTexture_);
        layer.addUnlitTexture(solidTexture_);
    }
}

float FogOfWar::sightOfEvilRadius(const dk2::game::World& world) const {
    const dk2::game::Player* p = world.player(viewer_);
    if (p == nullptr || world.tick >= p->sightOfEvil.until || world.tick < p->sightOfEvil.from) return 0.0f;
    const double half = double(p->sightOfEvil.until - p->sightOfEvil.from) / 2.0;
    const double e = double(world.tick - p->sightOfEvil.from), left = double(p->sightOfEvil.until - world.tick);
    const double ramp = half > 0 ? std::min(e, left) / half : 0.0;  // grows, then shrinks (0x441B00)
    return float(ramp) * std::min(float(p->sightOfEvil.radius), kSightOfEvilPeak);
}

bool FogOfWar::known(const dk2::game::World& world, std::int32_t tile) const {
    if (world.exploredBy(tile, viewer_)) return true;
    const float r = sightOfEvilRadius(world);
    if (r <= 0.0f) return false;
    const dk2::game::Player* p = world.player(viewer_);
    const float dx = float(tile % world.width - p->sightOfEvil.x), dy = float(tile / world.width - p->sightOfEvil.y);
    return dx * dx + dy * dy < r * r;
}

const dk2::game::World& FogOfWar::view(const dk2::game::World& world) {
    if (!world.fogOfWar || lifted_) return world;
    if (viewTick_ == world.tick && view_.width == world.width) return view_;
    viewTick_ = world.tick;
    view_.width = world.width;
    view_.height = world.height;
    view_.tick = world.tick;  // the rooms' devices turn and play on the world's clock (MapRenderer::emitFixtures)
    view_.tiles = world.tiles;
    view_.rooms = world.rooms;
    view_.objects = world.objects;
    view_.players = world.players;
    view_.skirmish = world.skirmish;
    view_.localKeeper = world.localKeeper;
    view_.variables = world.variables;
    view_.fogOfWar = false;
    fogged_.assign(world.tiles.size(), 0);
    sensed_.assign(world.tiles.size(), 0);
    // A room is seen whole once any tile of it is (the original explores
    // whole rooms of constructions 3, 4 and 8, 0x4E8B80; NATIVE POLICY: all).
    std::vector<std::uint8_t> roomSeen(world.rooms.size(), 0);
    for (std::int32_t t = 0; t < std::int32_t(world.tiles.size()); ++t)
        if (world.tiles[t].roomIndex >= 0 && seen(world, t)) roomSeen[world.tiles[t].roomIndex] = 1;
    for (std::int32_t t = 0; t < std::int32_t(world.tiles.size()); ++t) {
        if (seen(world, t) || (world.tiles[t].roomIndex >= 0 && roomSeen[world.tiles[t].roomIndex])) continue;
        dk2::game::Tile& tile = view_.tiles[t];
        // Perceived (a creature within its perception, 0x48CC90): gold, gems, water, lava and rock
        // (REVEAL_THROUGH_FOG_OF_WAR) are drawn as they are, the rest stays fog.
        if (std::size_t(t) < world.perceived.size() && (world.perceived[std::size_t(t)] >> viewer_ & 1u) && viewer_ < 8 &&
            world.tiles[t].roomIndex < 0 && revealedTerrain_[world.tiles[t].terrain]) {
            tile.owner = 0;
            tile.tagged = 0;
            continue;
        }
        fogged_[t] = 1;
        sensed_[t] = std::size_t(t) < world.perceived.size() && viewer_ < 8 && (world.perceived[std::size_t(t)] >> viewer_ & 1u) ? 1 : 0;
        tile.terrain = fogTerrain_;
        tile.owner = 0;
        tile.roomIndex = -1;
        tile.tagged = 0;
    }
    for (std::size_t i = 0; i < view_.rooms.size(); ++i)
        if (!roomSeen[i]) view_.rooms[i].tiles.clear();  // unseen: no room to draw
    // How far each fogged tile lies from what is seen (8 neighbours, tiles), as the fog's thickness:
    // `edge` on the first fogged tile, whole `depth` tiles in. NATIVE POLICY: the modern look's.
    std::vector<int> dist(world.tiles.size(), 1 << 20);
    std::vector<std::int32_t> queue;
    for (std::int32_t t = 0; t < std::int32_t(world.tiles.size()); ++t)
        if (!fogged_[t]) { dist[t] = 0; queue.push_back(t); }
    for (std::size_t q = 0; q < queue.size(); ++q) {
        const std::int32_t t = queue[q];
        const int x = t % world.width, y = t / world.width;
        for (int dy = -1; dy <= 1; ++dy)
            for (int dx = -1; dx <= 1; ++dx) {
                if (!world.inside(x + dx, y + dy)) continue;
                const std::int32_t n = (y + dy) * world.width + x + dx;
                if (dist[n] > dist[t] + 1) { dist[n] = dist[t] + 1; queue.push_back(n); }
            }
    }
    thick_.assign(world.tiles.size(), 0.0f);
    const float edge = std::clamp(settings_.edge, 0.0f, 1.0f), depth = std::max(settings_.depth, 1.0f);
    for (std::size_t t = 0; t < thick_.size(); ++t)
        if (fogged_[t]) thick_[t] = queue.size() == 0 ? 1.0f : std::clamp(edge + (1.0f - edge) * float(dist[t] - 1) / depth, edge, 1.0f);
    return view_;
}

// Each layer: one quad a tile at its own height, corners as opaque as the
// share of fogged tiles around them (a soft edge spilling half a tile onto
// explored ground), the mist texture drifting its own way; then the edge's
// rim light, blended, strongest where the mist is half there.
void FogOfWar::emit(const dk2::game::World& world, const DK2MCameraSetCommand& camera, double seconds,
                    std::vector<std::uint8_t>& out, std::uint32_t& commands) {
    if (mistTexture_ == 0 || !world.fogOfWar || lifted_ || fogged_.size() != world.tiles.size()) return;
    const int w = world.width, h = world.height;
    const auto fog = [&](int x, int y) { return x < 0 || y < 0 || x >= w || y >= h || fogged_[y * w + x] != 0; };
    const auto thick = [&](int x, int y) { return x < 0 || y < 0 || x >= w || y >= h ? 1.0f : thick_[std::size_t(y * w + x)]; };
    const auto corner = [&](int x, int y) {  // corner (x, y): tiles (x-1..x, y-1..y), each as thick as its fog
        return (thick(x - 1, y - 1) + thick(x, y - 1) + thick(x - 1, y) + thick(x, y)) / 4.0f;
    };
    const auto cornerFogged = [&](int x, int y) {  // the share of fogged tiles, for the rim
        return (int(fog(x - 1, y - 1)) + int(fog(x, y - 1)) + int(fog(x - 1, y)) + int(fog(x, y))) / 4.0f;
    };
    static constexpr float kDrift[3][3] = {{1.0f, 0.35f, 1.0f}, {-0.6f, 0.8f, 1.7f}, {0.3f, -0.9f, 0.6f}};
    const int layers = std::clamp(int(settings_.layers), 1, 3);
    const bool glow = settings_.glow[0] + settings_.glow[1] + settings_.glow[2] > 0.0f;
    if (thick_.size() != world.tiles.size()) return;
    // pass -1: the opaque fog under the mist, as thick as it is deep (it hides the blocks far in).
    // ... and last, over the mist: the Claim Scan colour's veil where the fog is perceived.
    const auto sensed = [&](int x, int y) { return x >= 0 && y >= 0 && x < w && y < h && sensed_.size() == fogged_.size() && sensed_[std::size_t(y * w + x)] != 0; };
    const auto cornerSensed = [&](int x, int y) { return (int(sensed(x - 1, y - 1)) + int(sensed(x, y - 1)) + int(sensed(x - 1, y)) + int(sensed(x, y))) / 4.0f; };
    constexpr float kScanVeil = 0.30f;  // how much of the colour lies on the fog (by eye: the fog still reads as fog)
    const int scanPass = scanTexture_ != 0 ? layers + 1 : INT_MAX;
    for (int pass = -1; pass < layers + 1 + (scanTexture_ != 0 ? 1 : 0); ++pass) {
        if (pass == layers && !glow) continue;
        const bool rim = pass == layers, base = pass < 0, scan = pass == scanPass;
        const int l = rim || base ? 0 : pass;
        const float z = base ? kBlockTop - 0.02f : scan ? kBlockTop - settings_.height - 0.08f * float(layers) - 0.02f : kBlockTop - settings_.height - 0.08f * l;
        const float du = float(seconds) * settings_.speed * kDrift[l][0], dv = float(seconds) * settings_.speed * kDrift[l][1];
        const float scale = settings_.scale * kDrift[l][2];
        std::vector<DK2MMeshVertex> vertices;
        for (int y = 0; y < h; ++y)
            for (int x = 0; x < w; ++x) {
                float a[4] = {corner(x, y), corner(x + 1, y), corner(x + 1, y + 1), corner(x, y + 1)};
                if (rim) for (int k = 0; k < 4; ++k) a[k] = cornerFogged(k == 0 || k == 3 ? x : x + 1, k < 2 ? y : y + 1);
                if (scan) for (int k = 0; k < 4; ++k) a[k] = cornerSensed(k == 0 || k == 3 ? x : x + 1, k < 2 ? y : y + 1);
                if (base) for (float& v : a) v = std::max(0.0f, (v - std::clamp(settings_.edge, 0.0f, 0.99f)) / (1.0f - std::clamp(settings_.edge, 0.0f, 0.99f)));
                if (a[0] + a[1] + a[2] + a[3] == 0.0f || !tileInView(camera, x, y)) continue;
                if (rim && std::max({a[0], a[1], a[2], a[3]}) == 1.0f && std::min({a[0], a[1], a[2], a[3]}) == 1.0f) continue;
                static constexpr int kCorner[4][2] = {{0, 0}, {1, 0}, {1, 1}, {0, 1}};
                for (int k = 0; k < 4; ++k) {
                    DK2MMeshVertex v{};
                    v.px = float(x + kCorner[k][0]);
                    v.py = float(y + kCorner[k][1]);
                    v.pz = z;
                    v.nz = -1.0f;
                    v.u = v.px * scale + du;
                    v.v = v.py * scale + dv;
                    static constexpr float kWhite[3] = {1.0f, 1.0f, 1.0f};
                    v.base_color = scan ? argb(kWhite, a[k] * kScanVeil)
                                 : rim ? argb(settings_.glow, 2.0f * a[k] * (1.0f - a[k]))
                                 : base ? argb(settings_.color, a[k])
                                        : argb(settings_.color, a[k] * settings_.opacity / (l == 0 ? 1.0f : 1.6f));
                    vertices.push_back(v);
                }
            }
        constexpr std::size_t kQuadsPerDraw = 65536 / 4;  // 16-bit indices
        for (std::size_t first = 0; first < vertices.size(); first += 4 * kQuadsPerDraw) {
            const std::size_t quads = std::min(kQuadsPerDraw, (vertices.size() - first) / 4);
            DK2MDrawMeshInlineCommand draw{};
            draw.header.type = DK2M_COMMAND_DRAW_MESH_INLINE;
            draw.texture_id = scan ? scanTexture_ : rim ? rimTexture_ : base ? solidTexture_ : mistTexture_;
            draw.flags = DK2M_DRAW_MESH_ALPHA_BLEND | DK2M_DRAW_MESH_Z_ENABLE;  // additive would ignore the vertex alpha
            draw.tint = 0xFFFFFFFFu;
            draw.vertex_count = static_cast<std::uint32_t>(quads * 4);
            draw.index_count = static_cast<std::uint32_t>(quads * 6);
            const std::size_t indexBytes = draw.index_count * 2u, pad = (4 - indexBytes % 4) % 4;
            draw.header.size = static_cast<std::uint32_t>(sizeof draw + draw.vertex_count * sizeof(DK2MMeshVertex) + indexBytes + pad);
            put(out, draw);
            const auto* vb = reinterpret_cast<const std::uint8_t*>(vertices.data() + first);
            out.insert(out.end(), vb, vb + draw.vertex_count * sizeof(DK2MMeshVertex));
            for (std::size_t q = 0; q < quads; ++q)
                for (const std::uint16_t i : {0, 1, 2, 0, 2, 3}) put(out, static_cast<std::uint16_t>(q * 4 + i));
            out.insert(out.end(), pad, 0);
            ++commands;
        }
    }
}

}  // namespace native_game
