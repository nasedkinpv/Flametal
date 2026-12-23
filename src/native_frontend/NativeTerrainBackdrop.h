#pragma once
// Producer glue for dk2_render/TerrainBackdrop: textures from the original
// engine texture cache (by name, config/native-render.toml [backdrop]), the
// terrain id of every map tile (TerrainGrid), and the set of cells already
// drawn by real geometry in the incoming stream (derived from its draws).
#include "NativeRenderConfig.h"
#include "NativeTerrainGrid.h"
#include "dk2_data/TerrainBank.h"
#include "dk2_data/TextureCache.h"
#include "dk2_render/TerrainBackdrop.h"
#include "dk2_render/FrameProtocol.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdlib>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include <map>
#include <string>
#include <vector>

namespace native_terrain_backdrop {

inline constexpr std::uint32_t kWireBase = 90001u;  // above every scene/profile wire id in use
inline constexpr std::uint32_t kShoreWire = 90000u;  // the liquids' shore map

struct NamedTexture {
    std::uint32_t wireId = 0;
    std::uint16_t width = 0, height = 0;
    std::string name;
};

struct State {
    bool enabled = false;
    bool modernLiquids = true;
    float waterAlpha = 0.55f, deepWaterAlpha = 0.97f;
    std::uint32_t waterTint = 0xFFFFFFFFu, lavaTint = 0x80FFFFFFu;  // BackdropParams'
    // The liquids' shore (dk2_render buildLiquidShore): its lattice as the
    // host takes it, kept and mended where the terrain or the beds change,
    // sent when it has changed (and to a new host).
    float waterFoam = 0.5f, lavaCrust = 0.5f;
    dk2::render::LiquidShoreParams shore;
    std::vector<float> beds;               // the app's (setBeds); empty: none
    std::vector<std::uint8_t> shorePixels, shoreTerrain;
    int shoreWidth = 0, shoreHeight = 0;
    int bedsDirty[4] = {0, 0, -1, -1};     // tiles x0, y0, x1, y1 whose beds changed since the lattice was mended
    bool shoreSent = false;
    bool shoreAny = false;                 // the map has a liquid at all
    std::array<dk2::render::BackdropTerrainStyle, 256> styles{};
    std::vector<std::uint8_t> textureCommands;  // TEXTURE_UPDATEs, prepended every frame
    std::uint32_t textureCommandCount = 0;
    std::vector<NamedTexture> textures;
    std::vector<std::uint8_t> terrain, sceneDraws;  // grid-sized
    struct KeptCells { int x0 = 0, y0 = 0, x1 = -1, y1 = -1; };  // the cells a kept draw of the app's covers (none: x1 < x0)
    std::vector<KeptCells> keptCells;  // by id
    dk2::render::BackdropStats stats;
    std::uint32_t frames = 0;
    std::vector<std::uint32_t> unlitTextures;  // emissive styles' textures (for the lighting pass)
    // Animated floors (water): each frame's pixels, written over the texture's
    // bytes in textureCommands before they go out.
    struct Animation {
        std::size_t offset = 0;
        std::vector<std::vector<std::uint8_t>> frames;
        double fps = 0;
        std::size_t shown = SIZE_MAX;  // frame last sent
    };
    bool texturesSent = false;  // to this host session (NativeRenderLayer clears it for a new host)
    std::vector<Animation> animations;
    std::chrono::steady_clock::time_point start = std::chrono::steady_clock::now();
    std::uint64_t fixedFrames = 0;  // frames made, for DK2_FIXED_FRAME_MS
    // Last built draws and their inputs: rebuilt only when a cell's terrain
    // or Scene ownership changes.
    std::vector<std::uint8_t> builtTerrain, builtSceneDraws;
    int builtWidth = 0, builtHeight = 0;
    std::vector<std::uint8_t> builtDraws;
    std::uint32_t builtDrawCount = 0;
    struct BuiltDraw {  // one command of builtDraws and its vertices' bounds, for the view test
        std::size_t offset = 0, size = 0;
        float lo[3] = {}, hi[3] = {};
        std::uint32_t id = 0;  // what it is kept under (DK2M_COMMAND_KEEP)
        bool sent = false;     // brought to the stream since it was built
    };
    // The draws are kept by the lighting and the host: a frame names the ones in view. An id goes with
    // a draw's bytes (their sum), so a draw the map's rebuilding left as it was stays the kept one it
    // is - lit, and with the host. The layer's ids are the upper half (the app's the lower).
    std::vector<std::uint32_t> spareIds, droppedIds;
    std::uint32_t nextId = 0x80000000u;
    std::vector<BuiltDraw> builtIndex;
    bool built = false;
    std::uint32_t bankTexture = 0;
};

inline std::vector<std::uint8_t> readAll(const char* path) {
    std::ifstream f(path, std::ios::binary);
    return std::vector<std::uint8_t>((std::istreambuf_iterator<char>(f)), {});
}

inline bool init(State& s, const native_render_config::BackdropSettings& cfg, const char* terrainKwd,
                 const char* textureIndex, const char* textureData, std::string& error) {
    s = State{};
    if (!cfg.enabled) return true;
    dk2::data::TerrainBank bank;
    const auto kwd = readAll(terrainKwd);
    if (!bank.parse(kwd.data(), kwd.size())) { error = std::string("backdrop: not a Terrain.kwd bank: ") + terrainKwd; return false; }
    dk2::data::TextureCache cache;
    const auto index = readAll(textureIndex);
    if (!cache.parseIndex(index.data(), index.size())) { error = std::string("backdrop: bad texture index ") + textureIndex; return false; }
    const auto data = readAll(textureData);
    if (data.empty()) { error = std::string("backdrop: cannot read ") + textureData; return false; }

    std::map<std::string, std::uint32_t> wireByName;
    std::map<std::string, std::size_t> pixelsAt;  // where each texture's pixels sit in textureCommands
    const auto textureId = [&](const std::string& name) -> std::uint32_t {
        if (name.empty()) return 0;
        if (auto it = wireByName.find(name); it != wireByName.end()) return it->second;
        dk2::native_texture::OwnedTqiaTexture tex;
        if (!cache.acquire(data.data(), data.size(), name, cfg.mip, tex)) {
            std::fprintf(stderr, "NATIVE_BACKDROP missing texture %s\n", name.c_str());
            return wireByName[name] = 0;
        }
        const std::uint32_t id = kWireBase + static_cast<std::uint32_t>(s.textures.size());
        DK2MTextureUpdateCommand up{};
        up.header.type = DK2M_COMMAND_TEXTURE_UPDATE;
        up.header.size = static_cast<std::uint32_t>(sizeof up + tex.pixels.size());
        up.texture_id = id;
        up.width = tex.width;
        up.height = tex.height;
        up.row_pitch = static_cast<std::uint32_t>(tex.rowStrideBytes);
        up.data_size = static_cast<std::uint32_t>(tex.pixels.size());
        const auto* hp = reinterpret_cast<const std::uint8_t*>(&up);
        s.textureCommands.insert(s.textureCommands.end(), hp, hp + sizeof up);
        pixelsAt[name] = s.textureCommands.size();
        s.textureCommands.insert(s.textureCommands.end(), tex.pixels.begin(), tex.pixels.end());
        ++s.textureCommandCount;
        s.textures.push_back({id, static_cast<std::uint16_t>(tex.width), static_cast<std::uint16_t>(tex.height), name});
        return wireByName[name] = id;
    };
    for (int id = 0; id < 256; ++id) {
        const dk2::data::TerrainDefinition* def = bank.find(static_cast<std::uint8_t>(id));
        if (def == nullptr) continue;
        const bool solid = (def->flags & 0x1u) != 0u;  // Terrain.kwd flags bit 0: solid block
        const auto own = cfg.terrain.find(id);
        const native_render_config::BackdropTerrain& entry =
            own != cfg.terrain.end() ? own->second : (solid ? cfg.defaultSolid : cfg.defaultOpen);
        dk2::render::BackdropTerrainStyle& style = s.styles[static_cast<std::size_t>(id)];
        style.present = true;
        style.solid = solid;
        style.liquid = entry.liquid;
        style.topTexture = textureId(entry.top);
        style.wallTexture = textureId(entry.wall);
        style.floorTexture = textureId(entry.floor);
        style.emissive = entry.emissive;
        if (entry.emissive && style.floorTexture != 0) s.unlitTextures.push_back(style.floorTexture);
        if (entry.frames > 1 && entry.fps > 0 && style.floorTexture != 0) {
            std::string stem = entry.floor;
            while (!stem.empty() && stem.back() >= '0' && stem.back() <= '9') stem.pop_back();
            State::Animation anim{pixelsAt[entry.floor], {}, entry.fps};
            for (std::uint32_t k = 0; k < entry.frames; ++k) {
                dk2::native_texture::OwnedTqiaTexture tex;
                if (cache.acquire(data.data(), data.size(), stem + std::to_string(k), cfg.mip, tex)) anim.frames.push_back(std::move(tex.pixels));
            }
            const std::size_t bytes = anim.frames.empty() ? 0 : anim.frames.front().size();
            bool same = bytes != 0;
            for (const auto& f : anim.frames) same = same && f.size() == bytes;
            if (same && anim.frames.size() > 1) s.animations.push_back(std::move(anim));
        }
    }
    s.bankTexture = textureId(cfg.bank);
    s.modernLiquids = cfg.modernLiquids;
    s.waterAlpha = cfg.waterAlpha;
    s.deepWaterAlpha = cfg.deepWaterAlpha;
    const auto argb = [](float alpha, const float rgb[3]) {
        std::uint32_t c = std::uint32_t(std::clamp(alpha, 0.0f, 1.0f) * 255.0f + 0.5f) << 24;
        for (int k = 0; k < 3; ++k) c |= std::uint32_t(std::clamp(rgb[k], 0.0f, 1.0f) * 255.0f + 0.5f) << (16 - 8 * k);
        return c;
    };
    s.waterTint = argb(1.0f, cfg.waterTint);
    s.waterFoam = cfg.waterFoam;
    s.lavaCrust = cfg.lavaCrust;
    s.lavaTint = argb(cfg.lavaGlow * 0.5f, cfg.lavaTint);  // the glow rides in the alpha: 0.5 = as the shader has it
    s.enabled = true;
    return true;
}

// Cells the Scene draws: the cell under the centre of every inline draw that
// has real XY area (floors, caps, room models, actors). Zero-area draws are
// wall planes on cell edges and would mark the neighbour.
inline bool markSceneCells(State& s, int width, int height, const std::uint8_t* in, std::size_t bytes,
                           std::uint32_t commands) {
    s.sceneDraws.assign(static_cast<std::size_t>(width) * height, 0);
    // The cells one inline draw covers: its own (a piece within a tile), or every cell under it.
    const auto cellsOf = [](const std::uint8_t* p, std::size_t size, State::KeptCells& cells) {
        DK2MDrawMeshInlineCommand d;
        std::memcpy(&d, p, sizeof d);
        if (size < sizeof d || std::size_t(d.vertex_count) * sizeof(DK2MMeshVertex) > size - sizeof d) return false;
        float lo[2] = {1e9f, 1e9f}, hi[2] = {-1e9f, -1e9f};
        for (std::uint32_t v = 0; v < d.vertex_count; ++v) {
            DK2MMeshVertex mv;
            std::memcpy(&mv, p + sizeof d + std::size_t(v) * sizeof mv, sizeof mv);
            lo[0] = std::min(lo[0], mv.px); hi[0] = std::max(hi[0], mv.px);
            lo[1] = std::min(lo[1], mv.py); hi[1] = std::max(hi[1], mv.py);
        }
        cells = State::KeptCells{};  // none
        if (d.vertex_count != 0 && hi[0] - lo[0] > 0.01f && hi[1] - lo[1] > 0.01f) {
            if (hi[0] - lo[0] <= 1.5f && hi[1] - lo[1] <= 1.5f) {
                cells.x0 = cells.x1 = static_cast<int>(std::floor((lo[0] + hi[0]) * 0.5f));
                cells.y0 = cells.y1 = static_cast<int>(std::floor((lo[1] + hi[1]) * 0.5f));
                if (cells.x0 < 0 || cells.y0 < 0) cells = State::KeptCells{};
            } else {
                cells.x0 = std::max(0, int(std::ceil(lo[0] - 0.5f)));
                cells.y0 = std::max(0, int(std::ceil(lo[1] - 0.5f)));
                cells.x1 = int(std::floor(hi[0] - 0.5f));
                cells.y1 = int(std::floor(hi[1] - 0.5f));
            }
        }
        return true;
    };
    const auto mark = [&](const State::KeptCells& cells) {
        for (int y = cells.y0; y <= cells.y1 && y < height; ++y)
            for (int x = cells.x0; x <= cells.x1 && x < width; ++x) s.sceneDraws[std::size_t(y) * width + x] = 1;
    };
    std::size_t off = 0;
    for (std::uint32_t c = 0; c < commands; ++c) {
        if (bytes - off < sizeof(DK2MCommandHeader)) return false;
        DK2MCommandHeader h;
        std::memcpy(&h, in + off, sizeof h);
        if (h.size < sizeof h || h.size > bytes - off) return false;
        if (h.type == DK2M_COMMAND_DRAW_MESH_INLINE && h.size >= sizeof(DK2MDrawMeshInlineCommand)) {
            State::KeptCells cells;
            if (!cellsOf(in + off, h.size, cells)) return false;
            mark(cells);
        } else if ((h.type == DK2M_COMMAND_KEEP || h.type == DK2M_COMMAND_DRAW_KEPT || h.type == DK2M_COMMAND_DROP_KEPT) && h.size >= sizeof(DK2MKeptCommand)) {
            // The app's kept draws: their cells are found when they are brought, and marked when they are drawn.
            DK2MKeptCommand k;
            std::memcpy(&k, in + off, sizeof k);
            if ((k.first_id >> 31) != 0 || k.count > (1u << 22) || k.first_id > (1u << 22) - k.count) return false;
            if (h.type == DK2M_COMMAND_KEEP) {
                if (s.keptCells.size() < k.first_id + k.count) s.keptCells.resize(k.first_id + k.count);
                std::size_t at = off + sizeof k;
                for (std::uint32_t i = 0; i < k.count; ++i) {
                    DK2MCommandHeader d;
                    if (off + h.size - at < sizeof(DK2MDrawMeshInlineCommand)) return false;
                    std::memcpy(&d, in + at, sizeof d);
                    if (d.size > off + h.size - at || !cellsOf(in + at, d.size, s.keptCells[k.first_id + i])) return false;
                    at += d.size;
                }
            } else {
                for (std::uint32_t i = k.first_id; i < k.first_id + k.count && i < s.keptCells.size(); ++i) {
                    if (h.type == DK2M_COMMAND_DRAW_KEPT) mark(s.keptCells[i]);
                    else s.keptCells[i] = State::KeptCells{};
                }
            }
        }
        off += h.size;
    }
    return off == bytes;
}

// The beds under the liquids, from the app: the top of what lies under the
// surface at each lattice point ((width * cells + 1) x (height * cells + 1),
// TerrainBackdrop.h), and the tiles where it changed.
inline void setBeds(State& s, std::vector<float> beds, int x0, int y0, int x1, int y1) {
    s.beds = std::move(beds);
    if (s.bedsDirty[2] < s.bedsDirty[0]) { s.bedsDirty[0] = x0; s.bedsDirty[1] = y0; s.bedsDirty[2] = x1; s.bedsDirty[3] = y1; return; }
    s.bedsDirty[0] = std::min(s.bedsDirty[0], x0); s.bedsDirty[1] = std::min(s.bedsDirty[1], y0);
    s.bedsDirty[2] = std::max(s.bedsDirty[2], x1); s.bedsDirty[3] = std::max(s.bedsDirty[3], y1);
}

// The shore lattice, mended over the tiles whose terrain or beds changed. True when the map
// did change (rock dug far from any liquid changes nothing, and nothing is sent again).
inline bool mendShore(State& s, const native_render_layer::TerrainGrid& grid) {
    const int cells = s.shore.cells;
    const bool fresh = s.shoreWidth != grid.width || s.shoreHeight != grid.height || s.shoreTerrain.size() != s.terrain.size();
    int x0 = grid.width, y0 = grid.height, x1 = -1, y1 = -1;
    if (fresh) {
        s.shorePixels.clear();
        x0 = y0 = 0; x1 = grid.width - 1; y1 = grid.height - 1;
    } else {
        for (int y = 0; y < grid.height; ++y)
            for (int x = 0; x < grid.width; ++x)
                if (s.terrain[std::size_t(y) * grid.width + x] != s.shoreTerrain[std::size_t(y) * grid.width + x]) {
                    x0 = std::min(x0, x); y0 = std::min(y0, y); x1 = std::max(x1, x); y1 = std::max(y1, y);
                }
        if (s.bedsDirty[2] >= s.bedsDirty[0]) {
            x0 = std::min(x0, s.bedsDirty[0]); y0 = std::min(y0, s.bedsDirty[1]);
            x1 = std::max(x1, s.bedsDirty[2]); y1 = std::max(y1, s.bedsDirty[3]);
        }
    }
    s.bedsDirty[0] = s.bedsDirty[1] = 0; s.bedsDirty[2] = s.bedsDirty[3] = -1;
    if (x1 < x0) return false;
    const bool haveBeds = s.beds.size() == (std::size_t(grid.width) * cells + 1) * (std::size_t(grid.height) * cells + 1);
    const bool changed = dk2::render::buildLiquidShore(grid.width, grid.height, s.terrain.data(), s.styles,
                                                       haveBeds ? s.beds.data() : nullptr, s.shore, x0, y0, x1, y1, s.shorePixels);
    s.shoreAny = false;
    for (const std::uint8_t id : s.terrain) s.shoreAny = s.shoreAny || (s.styles[id].present && s.styles[id].liquid);
    s.shoreTerrain = s.terrain;
    s.shoreWidth = grid.width;
    s.shoreHeight = grid.height;
    return changed;
}

// Whether a box can be in view: not every corner beyond the same side of the clip volume.
inline bool boxInView(const DK2MCameraSetCommand& camera, const float lo[3], const float hi[3]) {
    const float* m = camera.view_proj;  // column-major
    int outside[5] = {};
    for (int c = 0; c < 8; ++c) {
        const float v[3] = {c & 1 ? hi[0] : lo[0], c & 2 ? hi[1] : lo[1], c & 4 ? hi[2] : lo[2]};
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

// out = backdrop texture uploads + `in` + backdrop draws (with a camera: those that can be in its view).
// Adds the backdrop's commands to the frame's stream where it is, behind what it holds (nothing of
// the stream is copied; a host takes its textures before it draws, wherever they lie).
inline bool compose(State& s, const native_render_layer::TerrainGrid& grid, std::vector<std::uint8_t>& stream,
                    std::uint32_t commands, std::uint32_t& outCommands,
                    bool streamDrawsTerrain = true, const std::vector<std::uint8_t>* ownedCells = nullptr,
                    const DK2MCameraSetCommand* camera = nullptr) {
    std::vector<std::uint8_t>& out = stream;
    if (streamDrawsTerrain) {
        if (!markSceneCells(s, grid.width, grid.height, stream.data(), stream.size(), commands)) return false;
    } else {
        s.sceneDraws.assign(static_cast<std::size_t>(grid.width) * grid.height, 0);
    }
    if (ownedCells != nullptr && ownedCells->size() == s.sceneDraws.size())  // cells the app draws itself (rooms)
        for (std::size_t i = 0; i < s.sceneDraws.size(); ++i) s.sceneDraws[i] |= (*ownedCells)[i];
    s.terrain.assign(grid.terrain, grid.terrain + static_cast<std::size_t>(grid.width) * grid.height);
    if (!s.built || s.builtWidth != grid.width || s.terrain != s.builtTerrain || s.sceneDraws != s.builtSceneDraws) {
        dk2::render::BackdropParams params;
        params.bankTexture = s.bankTexture;
        params.modernLiquids = s.modernLiquids;
        params.waterAlpha = s.waterAlpha;
        params.deepWaterAlpha = s.deepWaterAlpha;
        params.waterTint = s.waterTint;
        params.lavaTint = s.lavaTint;
        const std::vector<std::uint8_t> before = std::move(s.builtDraws);
        s.builtDraws.clear();
        s.builtDrawCount = 0;
        if (!dk2::render::buildTerrainBackdrop(grid.width, grid.height, s.terrain.data(), s.sceneDraws.data(), s.styles,
                                               params, s.builtDraws, s.builtDrawCount, &s.stats))
            return false;
        // Where each draw is: the whole map's draws are built once, a frame takes those in view.
        // The draws of the last building by their bytes: the ones built again keep their ids.
        std::multimap<std::pair<std::uint64_t, std::uint64_t>, std::pair<std::uint32_t, bool>> was;
        for (const State::BuiltDraw& b : s.builtIndex) {
            if (b.offset + b.size > before.size()) break;
            std::pair<std::uint64_t, std::uint64_t> sum;
            dk2::render::contentSum(before.data() + b.offset, b.size, sum.first, sum.second);
            was.emplace(sum, std::make_pair(b.id, b.sent));  // two alike: each its own id
        }
        s.builtIndex.clear();
        for (std::size_t off = 0; off < s.builtDraws.size();) {
            DK2MDrawMeshInlineCommand d;
            std::memcpy(&d, s.builtDraws.data() + off, sizeof d);
            State::BuiltDraw b{off, d.header.size, {1e9f, 1e9f, 1e9f}, {-1e9f, -1e9f, -1e9f}};
            for (std::uint32_t v = 0; v < d.vertex_count; ++v) {
                DK2MMeshVertex mv;
                std::memcpy(&mv, s.builtDraws.data() + off + sizeof d + std::size_t(v) * sizeof mv, sizeof mv);
                const float p[3] = {mv.px, mv.py, mv.pz};
                for (int k = 0; k < 3; ++k) { b.lo[k] = std::min(b.lo[k], p[k]); b.hi[k] = std::max(b.hi[k], p[k]); }
            }
            std::pair<std::uint64_t, std::uint64_t> sum;
            dk2::render::contentSum(s.builtDraws.data() + off, d.header.size, sum.first, sum.second);
            if (const auto it = was.find(sum); it != was.end()) {  // as it was: the same kept draw
                b.id = it->second.first;
                b.sent = it->second.second;
                was.erase(it);
            } else if (!s.spareIds.empty()) {
                b.id = s.spareIds.back();
                s.spareIds.pop_back();
            } else {
                b.id = s.nextId++;
            }
            s.builtIndex.push_back(b);
            off += d.header.size;
        }
        for (const auto& [sum, old] : was) {  // no longer built: let go, their ids free for the next
            (void)sum;
            if (old.second) s.droppedIds.push_back(old.first);
            s.spareIds.push_back(old.first);
        }
        s.builtTerrain = s.terrain;
        s.builtSceneDraws = s.sceneDraws;
        s.builtWidth = grid.width;
        s.builtHeight = grid.height;
        s.built = true;
    }
    // DK2_FIXED_FRAME_MS=N (captures, HostPlayer.h): the animated textures - water's frames - go N ms a frame too.
    static const double fixedMs = [] { const char* v = std::getenv("DK2_FIXED_FRAME_MS"); return v != nullptr ? std::atof(v) : 0.0; }();
    const double seconds = fixedMs > 0.0 ? double(s.fixedFrames++) * fixedMs / 1000.0
                                         : std::chrono::duration<double>(std::chrono::steady_clock::now() - s.start).count();
    // Textures once per host session; afterwards only an animated texture
    // whose frame changed (its TEXTURE_UPDATE again, with the new pixels).
    std::uint32_t textureCommands = 0;
    for (State::Animation& a : s.animations) {
        const std::size_t frame = std::size_t(seconds * a.fps) % a.frames.size();
        const auto& f = a.frames[frame];
        std::memcpy(s.textureCommands.data() + a.offset, f.data(), f.size());
        if (s.texturesSent && frame != a.shown) {
            const std::size_t header = a.offset - sizeof(DK2MTextureUpdateCommand);
            out.insert(out.end(), s.textureCommands.begin() + std::ptrdiff_t(header),
                         s.textureCommands.begin() + std::ptrdiff_t(a.offset + f.size()));
            ++textureCommands;
        }
        a.shown = frame;
    }
    if (!s.texturesSent) {
        out.insert(out.end(), s.textureCommands.begin(), s.textureCommands.end());
        textureCommands = s.textureCommandCount;
        s.texturesSent = true;
        s.shoreSent = false;
    }
    // The liquids' shore: its map when it has changed, and each frame the command that names it.
    if (s.modernLiquids && (s.waterFoam > 0.0f || s.lavaCrust > 0.0f)) {
        if (mendShore(s, grid)) s.shoreSent = false;
    }
    if (s.modernLiquids && s.shoreAny && (s.waterFoam > 0.0f || s.lavaCrust > 0.0f)) {
        const auto put = [&out](const void* p, std::size_t n) {
            const auto* b = static_cast<const std::uint8_t*>(p);
            out.insert(out.end(), b, b + n);
        };
        if (!s.shoreSent) {
            DK2MTextureUpdateCommand up{};
            up.header.type = DK2M_COMMAND_TEXTURE_UPDATE;
            up.header.size = static_cast<std::uint32_t>(sizeof up + s.shorePixels.size());
            up.texture_id = kShoreWire;
            up.width = static_cast<std::uint32_t>(grid.width * s.shore.cells + 1);
            up.height = static_cast<std::uint32_t>(grid.height * s.shore.cells + 1);
            up.row_pitch = up.width * 4u;
            up.data_size = static_cast<std::uint32_t>(s.shorePixels.size());
            put(&up, sizeof up);
            put(s.shorePixels.data(), s.shorePixels.size());
            ++textureCommands;
            s.shoreSent = true;
        }
        DK2MLiquidShoreCommand shore{};
        shore.header.type = DK2M_COMMAND_LIQUID_SHORE;
        shore.header.size = sizeof shore;
        shore.texture_id = kShoreWire;
        shore.cells = float(s.shore.cells);
        shore.water_foam = std::clamp(s.waterFoam, 0.0f, 1.0f);
        shore.lava_crust = std::clamp(s.lavaCrust, 0.0f, 1.0f);
        put(&shore, sizeof shore);
        ++textureCommands;
    }
    // Its draws: kept ones - each brought once (KEEP), then named while in view (DRAW_KEPT, runs of ids together).
    std::uint32_t drawn = 0;
    const auto kept = [&](std::uint32_t type, std::uint32_t first, std::uint32_t count, std::size_t payload) {
        DK2MKeptCommand k{};
        k.header.type = type;
        k.header.size = std::uint32_t(sizeof k + payload);
        k.first_id = first;
        k.count = count;
        const auto* b = reinterpret_cast<const std::uint8_t*>(&k);
        out.insert(out.end(), b, b + sizeof k);
        ++drawn;
    };
    for (const std::uint32_t id : s.droppedIds) kept(DK2M_COMMAND_DROP_KEPT, id, 1, 0);
    s.droppedIds.clear();
    std::uint32_t runFirst = 0, runCount = 0;
    for (State::BuiltDraw& b : s.builtIndex) {
        if (camera != nullptr && !boxInView(*camera, b.lo, b.hi)) continue;
        if (!b.sent) {
            kept(DK2M_COMMAND_KEEP, b.id, 1, b.size);
            out.insert(out.end(), s.builtDraws.begin() + std::ptrdiff_t(b.offset), s.builtDraws.begin() + std::ptrdiff_t(b.offset + b.size));
            b.sent = true;
        }
        if (runCount != 0 && b.id == runFirst + runCount) { ++runCount; continue; }
        if (runCount != 0) kept(DK2M_COMMAND_DRAW_KEPT, runFirst, runCount, 0);
        runFirst = b.id;
        runCount = 1;
    }
    if (runCount != 0) kept(DK2M_COMMAND_DRAW_KEPT, runFirst, runCount, 0);
    outCommands = textureCommands + commands + drawn;
    if (s.frames++ == 0) {
        int owned = 0;
        for (const auto v : s.sceneDraws) owned += v;
        std::fprintf(stderr, "NATIVE_BACKDROP {\"textures\":%u,\"draws\":%u,\"quads\":%u,\"scene_cells\":%d}\n",
                     s.textureCommandCount, s.stats.draws, s.stats.quads, owned);
    }
    return true;
}

}  // namespace native_terrain_backdrop
