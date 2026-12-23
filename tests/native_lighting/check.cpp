// Self-check for dk2_render/NativeLighting and dk2_data/TerrainBank.
//   check [Terrain.kwd [EngineTextures.dir EngineTextures.dat]]
// Exit 0 on success; prints the first failed condition otherwise.
#include "dk2_data/TerrainBank.h"
#include "dk2_data/TextureCache.h"
#include "dk2_render/NativeLighting.h"
#include "dk2_render/TerrainBackdrop.h"
#include "dk2_render/FrameProtocol.h"

#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include <unordered_map>
#include <vector>

#define CHECK(c) do { if (!(c)) { std::fprintf(stderr, "FAIL %s:%d %s\n", __FILE__, __LINE__, #c); return 1; } } while (0)

namespace {

template <class T> void put(std::vector<std::uint8_t>& b, const T& v) {
    const auto* p = reinterpret_cast<const std::uint8_t*>(&v);
    b.insert(b.end(), p, p + sizeof v);
}

// One CLEAR, one floor quad at cell (3,4) z=-1 facing up (-z), one RENDER_STATE.
std::vector<std::uint8_t> stream() {
    std::vector<std::uint8_t> b;
    DK2MClearCommand clear{};
    clear.header.type = DK2M_COMMAND_CLEAR;
    clear.header.size = sizeof clear;
    put(b, clear);
    DK2MDrawMeshInlineCommand draw{};
    draw.header.type = DK2M_COMMAND_DRAW_MESH_INLINE;
    draw.vertex_count = 4;
    draw.index_count = 6;
    draw.header.size = sizeof draw + 4 * sizeof(DK2MMeshVertex) + 12;
    draw.tint = 0xFFFFFFFFu;
    put(b, draw);
    const float xy[4][2] = {{3, 4}, {4, 4}, {4, 5}, {3, 5}};
    for (auto& p : xy) {
        DK2MMeshVertex v{p[0], p[1], -1.0f, 0, 0, -1.0f, 0, 0, 0x80FFFFFFu};
        put(b, v);
    }
    const std::uint16_t idx[6] = {0, 1, 2, 0, 2, 3};
    put(b, idx);
    DK2MRenderStateCommand rs{};
    rs.header.type = DK2M_COMMAND_RENDER_STATE;
    rs.header.size = sizeof rs;
    put(b, rs);
    return b;
}

void ambient(void*, int x, int y, float rgb[3]) {
    rgb[0] = (x == 3 && y == 4) ? 0.5f : 0.0f;
    rgb[1] = rgb[2] = 0.0f;
}

}  // namespace

int main(int argc, char** argv) {
    float lut[256];
    dk2::render::buildOriginalFalloffLut(lut);
    CHECK(std::isinf(lut[0]) && lut[0] < 0);
    CHECK(lut[1] == 16.25f);
    CHECK(std::fabs(lut[255] - 0.3127451f) < 1e-6f);

    const auto in = stream();
    dk2::render::LightingParams params;
    std::vector<dk2::render::PointLight> lights(2);
    lights[0] = {3.5f, 4.5f, -1.5f, 1, 0.5f, 0.25f, 2.5f, 0.5f};   // over the quad
    lights[1] = {30.0f, 30.0f, -1.5f, 1, 1, 1, 2.5f, 0.5f};        // far away
    std::vector<std::uint8_t> out;
    std::uint32_t outCommands = 0;
    dk2::render::RelightStats stats;
    CHECK(dk2::render::relightCommands(in.data(), in.size(), 3, lights, params, ambient, nullptr,
                                       out, outCommands, &stats));
    CHECK(outCommands == 4);
    CHECK(stats.inlineDraws == 1 && stats.litDraws == 1 && stats.lights == 2 && stats.maxLightsOnDraw == 1);

    DK2MLightsSetCommand set;
    std::memcpy(&set, out.data(), sizeof set);
    CHECK(set.header.type == DK2M_COMMAND_LIGHTS_SET && set.light_count == 2);
    CHECK(set.header.size == sizeof set + 256 * sizeof(float) + 2 * sizeof(DK2MLight));
    float wireLut1;
    std::memcpy(&wireLut1, out.data() + sizeof set + sizeof(float), sizeof wireLut1);
    CHECK(wireLut1 == 16.25f);

    const std::size_t drawAt = set.header.size + sizeof(DK2MClearCommand);
    DK2MDrawMeshInlineCommand draw;
    std::memcpy(&draw, out.data() + drawAt, sizeof draw);
    CHECK(draw.header.type == DK2M_COMMAND_DRAW_MESH_INLINE);
    CHECK((draw.flags & DK2M_DRAW_MESH_LIT) != 0);
    CHECK(draw.light_count == 1 && draw.light_indices[0] == 0);
    CHECK(std::fabs(draw.ambient_r - (params.ambient[0] + 0.5f)) < 1e-6f);
    DK2MMeshVertex v0;
    std::memcpy(&v0, out.data() + drawAt + sizeof draw, sizeof v0);
    CHECK(v0.base_color == 0x80000000u);  // alpha kept, rgb from lights only
    CHECK(out.size() == in.size() + set.header.size);
    CHECK(std::memcmp(in.data(), out.data() + set.header.size, sizeof(DK2MClearCommand)) == 0);

    // The light record reproduces `intensity` one unit away, facing the surface.
    DK2MLight w;
    std::memcpy(&w, out.data() + sizeof set + 256 * sizeof(float), sizeof w);
    const float d2 = 1.0f;
    const float factor = (w.dist_sq_limit - d2) * lut[16] * w.atten_scale * 1.0f * w.facing_scale;
    CHECK(std::fabs(factor - 0.5f) < 1e-5f);

    // Malformed: command count past the end, and a truncated size.
    CHECK(!dk2::render::relightCommands(in.data(), in.size(), 4, lights, params, nullptr, nullptr, out, outCommands));
    CHECK(out.empty() && outCommands == 0);
    auto bad = in;
    bad[sizeof(DK2MClearCommand) + 4] = 0xFF;  // DRAW size low byte
    CHECK(!dk2::render::relightCommands(bad.data(), bad.size(), 3, lights, params, nullptr, nullptr, out, outCommands));

    // More lights in reach than a draw's list holds. Water is lit here, a vertex
    // at a time by all of them, so two draws of one surface agree on the corners
    // they share; any other draw keeps 24 and takes the rest in its base colour.
    {
        std::vector<std::uint8_t> b;
        const auto quad = [&b](float x, std::uint32_t flags) {
            DK2MDrawMeshInlineCommand d{};
            d.header.type = DK2M_COMMAND_DRAW_MESH_INLINE;
            d.vertex_count = 4;
            d.index_count = 6;
            d.header.size = sizeof d + 4 * sizeof(DK2MMeshVertex) + 12;
            d.flags = flags;
            d.tint = 0xFFFFFFFFu;
            put(b, d);
            const float xy[4][2] = {{x, 0}, {x + 1, 0}, {x + 1, 1}, {x, 1}};
            for (auto& q : xy) put(b, DK2MMeshVertex{q[0], q[1], -0.8f, 0, 0, -1.0f, 0, 0, 0xC0FFFFFFu});
            const std::uint16_t idx[6] = {0, 1, 2, 0, 2, 3};
            put(b, idx);
        };
        quad(0, DK2M_DRAW_MESH_LIQUID_WATER);
        quad(1, DK2M_DRAW_MESH_LIQUID_WATER);
        quad(0, 0);
        std::vector<dk2::render::PointLight> many;
        for (int y = -2; y < 3; ++y)
            for (int x = -3; x < 5; ++x) many.push_back({x + 0.5f, y + 0.5f, -1.5f, 0.2f, 0.4f, 0.6f, 2.5f, 0.5f});
        dk2::render::RelightStats rs;
        CHECK(dk2::render::relightCommands(b.data(), b.size(), 3, many, params, nullptr, nullptr, out, outCommands, &rs));
        CHECK(rs.litDraws == 3 && rs.overflowDraws == 1 && rs.maxLightsOnDraw == DK2M_MAX_LIGHTS_PER_DRAW);
        DK2MLightsSetCommand ls;
        std::memcpy(&ls, out.data(), sizeof ls);
        DK2MDrawMeshInlineCommand d[3];
        DK2MMeshVertex v[3][4];
        std::size_t at = ls.header.size;
        for (int i = 0; i < 3; ++i) {
            std::memcpy(&d[i], out.data() + at, sizeof d[i]);
            std::memcpy(v[i], out.data() + at + sizeof d[i], sizeof v[i]);
            at += d[i].header.size;
        }
        const std::uint32_t lit = DK2M_DRAW_MESH_LIT | DK2M_DRAW_MESH_KEEP_HUE;
        CHECK((d[0].flags & lit) == lit && d[0].light_count == 0 && d[1].light_count == 0);
        CHECK(v[0][1].base_color == v[1][0].base_color && v[0][2].base_color == v[1][3].base_color);  // the shared edge
        CHECK((v[0][1].base_color & 0x00FFFFFFu) != 0 && (v[0][1].base_color >> 24) == 0xC0);
        CHECK(d[2].light_count == DK2M_MAX_LIGHTS_PER_DRAW);
        CHECK(((v[2][0].base_color | v[2][1].base_color | v[2][2].base_color | v[2][3].base_color) & 0x00FFFFFFu) != 0);
        dk2::render::LightingParams clip = params;
        clip.keepHue = false;  // the original's clip: no flag
        CHECK(dk2::render::relightCommands(b.data(), b.size(), 3, many, clip, nullptr, nullptr, out, outCommands));
        std::memcpy(&d[0], out.data() + ls.header.size, sizeof d[0]);
        CHECK((d[0].flags & lit) == DK2M_DRAW_MESH_LIT);
    }

    // The cache: a frame from it is the frame lit afresh, byte for byte - the same frame again (the
    // draw reused), a torch flickering (reused: its list is slots, the light is the frame's), the
    // ambient under it changed and told (lit again), a far light gone (reused; its slot dark).
    {
        dk2::render::RelightCache cache;
        std::vector<std::uint8_t> kept, fresh;
        std::uint32_t n = 0;
        static float under = 0.5f;
        const auto cell = [](void*, int x, int y, float rgb[3]) { rgb[0] = (x == 3 && y == 4) ? under : 0.0f; rgb[1] = rgb[2] = 0.0f; };
        std::vector<dk2::render::PointLight> torches = lights;
        torches[0].steady = torches[0].intensity;
        const auto same = [&] {
            return dk2::render::relightCommands(in.data(), in.size(), 3, torches, params, cell, nullptr, kept, n, nullptr, nullptr, nullptr, &cache) &&
                   dk2::render::relightCommands(in.data(), in.size(), 3, torches, params, cell, nullptr, fresh, n) && kept == fresh;
        };
        CHECK(same() && cache.reused == 0 && cache.relit == 1);
        CHECK(same() && cache.reused == 1 && cache.relit == 0);
        torches[0].intensity = 0.3f;
        CHECK(same() && cache.reused == 1);
        under = 0.25f;
        cache.touch(3, 4);
        CHECK(same() && cache.reused == 0);
        torches.pop_back();
        CHECK(dk2::render::relightCommands(in.data(), in.size(), 3, torches, params, cell, nullptr, kept, n, nullptr, nullptr, nullptr, &cache));
        CHECK(cache.reused == 1 && n == 4);
        torches[0].x = 3.6f;  // moved: lit again
        CHECK(dk2::render::relightCommands(in.data(), in.size(), 3, torches, params, cell, nullptr, kept, n, nullptr, nullptr, nullptr, &cache));
        CHECK(cache.reused == 0);
    }

    // Upload filter: a repeated identical texture is dropped, a changed one kept.
    {
        std::vector<std::uint8_t> tex;
        DK2MTextureUpdateCommand up{};
        up.header.type = DK2M_COMMAND_TEXTURE_UPDATE;
        up.header.size = sizeof up + 16;
        up.texture_id = 7; up.width = 2; up.height = 2; up.row_pitch = 8; up.data_size = 16;
        put(tex, up);
        for (int i = 0; i < 16; ++i) tex.push_back(static_cast<std::uint8_t>(i));
        tex.insert(tex.end(), in.begin(), in.end());  // plus the 3-command world stream
        std::unordered_map<std::uint32_t, std::uint64_t> sent;
        std::vector<std::uint8_t> f;
        std::uint32_t kept = 0;
        CHECK(dk2::render::filterRepeatedUploads(tex.data(), tex.size(), 4, sent, f, kept));
        CHECK(kept == 4 && f.empty());  // nothing dropped: the stream is `tex` itself
        CHECK(dk2::render::filterRepeatedUploads(tex.data(), tex.size(), 4, sent, f, kept));
        CHECK(kept == 3 && f.size() == in.size() && std::memcmp(f.data(), in.data(), in.size()) == 0);
        tex[sizeof up + 3] ^= 0xFF;
        CHECK(dk2::render::filterRepeatedUploads(tex.data(), tex.size(), 4, sent, f, kept));
        CHECK(kept == 4);
        CHECK(!dk2::render::filterRepeatedUploads(tex.data(), tex.size(), 5, sent, f, kept));
    }

    // Terrain backdrop: 3x3 map, rock in the middle, floor around it, one
    // liquid corner; the Scene draws cell (2,0).
    {
        std::array<dk2::render::BackdropTerrainStyle, 256> styles{};
        styles[2] = {true, true, false, false, 11, 12, 0};   // rock: top 11, wall 12
        styles[3] = {true, false, false, false, 0, 0, 13};   // floor 13
        styles[5] = {true, false, true, true, 0, 0, 14};     // liquid 14
        const std::uint8_t terrain[9] = {3, 3, 3, 3, 2, 3, 5, 3, 3};
        std::uint8_t scene[9] = {0, 0, 1, 0, 0, 0, 0, 0, 0};
        dk2::render::BackdropParams bp;
        bp.chunk = 8;
        bp.bankTexture = 15;
        std::vector<std::uint8_t> cmds;
        std::uint32_t count = 0;
        dk2::render::BackdropStats bs;
        CHECK(dk2::render::buildTerrainBackdrop(3, 3, terrain, scene, styles, bp, cmds, count, &bs));
        // rock: 1 cap + 4 walls; floors: 9 - rock - liquid - scene cell = 6; liquid: 1 + 2 banks.
        CHECK(bs.quads == 1 + 4 + 6 + 1 + 2);
        CHECK(count == 5 && bs.draws == 5);  // one draw per texture (11, 12, 13, 14, 15)
        std::size_t off = 0, quads = 0;
        for (std::uint32_t c = 0; c < count; ++c) {
            DK2MDrawMeshInlineCommand d;
            std::memcpy(&d, cmds.data() + off, sizeof d);
            CHECK(d.header.type == DK2M_COMMAND_DRAW_MESH_INLINE && d.index_count == d.vertex_count / 4 * 6);
            quads += d.vertex_count / 4;
            off += d.header.size;
        }
        CHECK(off == cmds.size() && quads == bs.quads);
        CHECK(!dk2::render::buildTerrainBackdrop(0, 3, terrain, scene, styles, bp, cmds, count));
    }

    // The liquids' shore: a lake 4 wide beside a channel 1 wide, land round them, no beds
    // (the tiles' edges are the shore). 0 on the bank, rising inward to a tile at most; the
    // channel has half a tile to its middle and so little room; mended over one tile, the
    // map comes out as built whole.
    {
        std::array<dk2::render::BackdropTerrainStyle, 256> styles{};
        styles[2] = {true, true, false, false, 11, 12, 0};
        styles[4] = {true, false, true, false, 0, 0, 14};   // water
        styles[5] = {true, false, true, true, 0, 0, 15};    // lava
        const int w = 9, h = 6;
        std::uint8_t terrain[w * h];
        for (int y = 0; y < h; ++y)
            for (int x = 0; x < w; ++x)
                terrain[y * w + x] = (y >= 1 && y <= 4 && x >= 1 && x <= 4) ? 4 : (y == 2 && x >= 5 && x <= 7) ? 4 : 2;
        dk2::render::LiquidShoreParams sp;
        std::vector<std::uint8_t> px;
        CHECK(dk2::render::buildLiquidShore(w, h, terrain, styles, nullptr, sp, 0, 0, w - 1, h - 1, px));
        const int lw = w * sp.cells + 1;
        CHECK(px.size() == std::size_t(lw) * (h * sp.cells + 1) * 4);
        const auto red = [&](float x, float y) { return px[(std::size_t(y * sp.cells) * lw + std::size_t(x * sp.cells)) * 4 + 2]; };
        const auto green = [&](float x, float y) { return px[(std::size_t(y * sp.cells) * lw + std::size_t(x * sp.cells)) * 4 + 1]; };
        CHECK(red(1, 3) == 0 && red(0.5f, 0.5f) == 0);          // on the bank; on land
        CHECK(red(3, 3) == 255 && green(3, 3) == 255);          // two tiles in: a tile or more
        CHECK(std::abs(int(red(1.5f, 3)) - 128) <= 2);          // half a tile in
        CHECK(std::abs(int(red(6.5f, 2.5f)) - 128) <= 2 && green(6.5f, 2.5f) <= 130);  // the channel's middle: its room is that half
        CHECK(red(2, 2.5f) == red(2, 3.5f));                    // one function of the place, whatever the tile
        std::vector<std::uint8_t> mended = px;
        terrain[2 * w + 7] = 5;  // the channel's end turns to lava: a shore between the two
        CHECK(dk2::render::buildLiquidShore(w, h, terrain, styles, nullptr, sp, 7, 2, 7, 2, mended));
        std::vector<std::uint8_t> whole;
        dk2::render::buildLiquidShore(w, h, terrain, styles, nullptr, sp, 0, 0, w - 1, h - 1, whole);
        CHECK(mended == whole);
        CHECK(whole[(std::size_t(2.5f * sp.cells) * lw + 7 * sp.cells) * 4 + 2] == 0);  // dry where water meets lava
        CHECK(!dk2::render::buildLiquidShore(w, h, terrain, styles, nullptr, sp, 0, 0, 0, 0, mended));  // nothing changed
    }

    dk2::data::TerrainBank bank;
    CHECK(!bank.parse(in.data(), in.size()));
    if (argc > 1) {
        std::ifstream f(argv[1], std::ios::binary);
        const std::vector<std::uint8_t> kwd((std::istreambuf_iterator<char>(f)), {});
        CHECK(bank.parse(kwd.data(), kwd.size()));
        const auto* claimed = bank.find(8);
        CHECK(claimed && std::strcmp(claimed->name, "Claimed Path") == 0);
        CHECK(claimed->emitsLight() && !claimed->hasAmbient() && claimed->lightHeight == 6144);
        CHECK(claimed->terrainLight[0] == 115 && claimed->terrainLight[1] == 97 && claimed->terrainLight[2] == 65);
        const auto* treasury = bank.find(10);
        CHECK(treasury && treasury->hasAmbient() && treasury->ambientLight[1] == 20);
        const auto* rock = bank.find(2);
        CHECK(rock && !rock->emitsLight() && (rock->flags & 1u));
        std::printf("terrain bank: %zu definitions\n", bank.count());
    }
    if (argc > 3) {
        const auto readAll = [](const char* p) {
            std::ifstream f(p, std::ios::binary);
            return std::vector<std::uint8_t>((std::istreambuf_iterator<char>(f)), {});
        };
        const auto index = readAll(argv[2]);
        const auto data = readAll(argv[3]);
        dk2::data::TextureCache cache;
        CHECK(cache.parseIndex(index.data(), index.size()));
        CHECK(cache.contains("t_rock_TOP2", 0));  // case folded
        dk2::native_texture::OwnedTqiaTexture tex;
        std::uint32_t mip = 9;
        CHECK(cache.acquire(data.data(), data.size(), "T_Rock_top2", 0, tex, &mip));
        CHECK(mip == 0 && tex.width >= 32 && tex.pixels.size() == std::size_t(tex.width) * tex.height * 4);
        std::printf("texture cache: T_Rock_top2 %ux%u\n", tex.width, tex.height);
        CHECK(!cache.acquire(data.data(), data.size(), "No Such Texture", 0, tex));
        auto bad = index;
        bad[4] ^= 1;  // declared extent
        CHECK(!cache.parseIndex(bad.data(), bad.size()) && cache.size() == 0);
    }
    std::printf("native lighting check: ok\n");
    return 0;
}
