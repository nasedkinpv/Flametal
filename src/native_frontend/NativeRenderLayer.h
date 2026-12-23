#pragma once
// Native render layer: everything the producer adds to a published frame on
// top of the Scene's own world stream. One object, one call per frame:
//
//   world stream (after CLEAR + CAMERA)
//     -> terrain backdrop   (cells the Scene does not draw yet)
//     -> upload filter      (--upload-once: textures the host already holds)
//     -> lighting           (--native-lighting: LIGHTS_SET, lit draws)
//     -> texture names      (--texture-names: PAGE_ATLAS_MAP for HD packs/mods)
//
// Adding a render feature means adding a pass here, not another block in the
// interactive loop. Passes only read the Scene; none of them changes it.
// Configuration: config/native-render.toml layered with mods' render.toml.
#include "NativeSceneLighting.h"
#include "NativeTerrainBackdrop.h"
#include "dk2_render/NativeLighting.h"
#include "dk2_render/FrameProtocol.h"

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <unordered_map>
#include <vector>

namespace native_render_layer {

struct Options {
    bool lighting = false;       // --native-lighting: also loads the render config and the backdrop
    bool textureNames = false;   // --texture-names
    bool uploadOnce = false;     // --upload-once
    // The incoming stream already draws some terrain cells (the old Scene);
    // the backdrop skips those. False when the stream only holds actors.
    bool streamDrawsTerrain = true;
    const char* terrainKwd = nullptr;
    const char* textureIndex = nullptr;
    const char* textureData = nullptr;
    std::vector<const char*> configs;  // --render-config files, in order
};

class Layer {
public:
    // A terrain record as a mod left it (Terrain.kwd layout), for its light and ambient. `base`: the
    // terrain it was made from (0: none), whose look in the render config it takes - its colour,
    // reach and light in [lighting.terrain_*], its backdrop style (a liquid stays a liquid).
    void putTerrain(const std::uint8_t* record, std::size_t size, std::uint8_t base = 0) {
        if (size <= 0x1d6) return;
        const std::uint8_t id = record[0x1d6];
        lighting_.bank.add(record, size, true);
        if (base == 0 || base == id) return;
        auto& s = lighting_.settings;
        for (auto* table : {&s.terrainLightRadius, &s.terrainLightIntensity})
            if (const auto it = table->find(base); it != table->end() && !table->count(id)) (*table)[id] = it->second;
        // Its base's light colour in the config only while it gives its base's light: a mod's own
        // light (its `light` key) is the light it gives.
        const dk2::data::TerrainDefinition *own = lighting_.bank.find(id), *from = lighting_.bank.find(base);
        const bool sameLight = own && from && std::equal(std::begin(own->terrainLight), std::end(own->terrainLight), std::begin(from->terrainLight));
        if (const auto it = s.terrainLightColor.find(base); sameLight && it != s.terrainLightColor.end() && !s.terrainLightColor.count(id))
            s.terrainLightColor[id] = it->second;
        if (backdrop_.styles[base].present && !backdrop_.styles[id].present) backdrop_.styles[id] = backdrop_.styles[base];
    }
    bool init(const Options& o, std::string& error) {
        options_ = o;
        if (!o.lighting) return true;
        if (o.terrainKwd == nullptr) { error = "--native-lighting requires the counted room profile (Terrain.kwd)"; return false; }
        if (!native_scene_lighting::init(lighting_, o.terrainKwd, o.configs, error)) return false;
        if (lighting_.settings.backdrop.enabled) {
            if (o.textureIndex == nullptr || o.textureData == nullptr) {
                error = "backdrop requires the counted texture cache (EngineTextures.dir/.dat)";
                return false;
            }
            if (!native_terrain_backdrop::init(backdrop_, lighting_.settings.backdrop, o.terrainKwd,
                                               o.textureIndex, o.textureData, error))
                return false;
            lighting_.params.unlitTextures = backdrop_.unlitTextures;
        }
        return true;
    }

    // The render configs again (a graphics mod switched): the lighting takes
    // them from the next frame; fog, effects and the backdrop keep theirs
    // until the next level. The paths must outlive the layer, as init's.
    bool reloadLighting(const std::vector<const char*>& configs, std::string& error) {
        if (!options_.lighting) return true;
        native_render_config::RenderSettings fresh;
        for (const char* path : configs)
            if (!native_render_config::overlay(path, fresh, error)) return false;
        std::vector<std::uint32_t> unlit = std::move(lighting_.params.unlitTextures);
        lighting_.settings.lighting = fresh.lighting;
        lighting_.settings.terrainLightColor = fresh.terrainLightColor;
        lighting_.settings.terrainLightRadius = fresh.terrainLightRadius;
        lighting_.settings.terrainLightIntensity = fresh.terrainLightIntensity;
        lighting_.settings.ceiling = fresh.ceiling;  // the first-person ceiling: at once (native_game MapRenderer)
        lighting_.settings.glow = fresh.glow;  // how the creatures' lights are shown: at once too (native_game WorldStream)
        lighting_.params = fresh.lighting;
        lighting_.params.unlitTextures = std::move(unlit);
        lighting_.enabled = lighting_.params.enabled;
        options_.configs = configs;
        return true;
    }

    // Cells the app draws itself (the backdrop skips their floor) and extra
    // point lights (room torches); both stay until set again.
    void setOwnedCells(std::vector<std::uint8_t> cells) { ownedCells_ = std::move(cells); }
    void setExtraLights(std::vector<dk2::render::PointLight> lights) { lighting_.extra = std::move(lights); }
    // The beds under the liquids, for their shore (native_terrain_backdrop::setBeds).
    void setLiquidBeds(std::vector<float> beds, int x0, int y0, int x1, int y1) {
        native_terrain_backdrop::setBeds(backdrop_, std::move(beds), x0, y0, x1, y1);
    }
    int liquidBedCells() const { return backdrop_.shore.cells; }
    const native_render_config::RenderSettings& settings() const { return lighting_.settings; }
    // Textures drawn at full brightness, not lit (flames, glows), added to the backdrop's.
    void addUnlitTexture(std::uint32_t wireId) {
        if (wireId != 0) lighting_.params.unlitTextures.push_back(wireId);
    }

    void setCursor(bool valid, float x, float y) {
        cursorValid_ = valid;
        cursorX_ = x;
        cursorY_ = y;
    }

    // `stream` is the world stream after CLEAR and CAMERA, `commands` of them: the layer's own
    // commands are added to it where it is (the app's bytes are not copied about). On success
    // `bytes/size/commands` are the layer's output (valid until the next call).
    // `sceneNames` is the capture's named-texture list (wireId/width/height/name[64]).
    template <class SceneNames>
    bool process(const TerrainGrid& grid, const DK2MCameraSetCommand& camera, std::uint32_t consumerSession,
                 const SceneNames& sceneNames, std::vector<std::uint8_t>& stream, const std::uint8_t*& bytes, std::size_t& size,
                 std::uint32_t& commands) {
        if (consumerSession != session_) {  // a new host holds nothing yet
            sentTextures_.clear();
            backdrop_.texturesSent = false;
            lighting_.cache.newHost();  // the kept draws too
            wallSent_ = false;
            namesSent_ = false;
            session_ = consumerSession;
        }
        std::uint32_t next = 0;
        if (wallMap_ && options_.lighting) putWallMap(grid, stream, commands);
        if (backdrop_.enabled) {
            if (!native_terrain_backdrop::compose(backdrop_, grid, stream, commands, next, options_.streamDrawsTerrain, &ownedCells_, &camera))
                return false;
            commands = next;
        }
        bytes = stream.data(); size = stream.size();
        if (options_.uploadOnce) {
            // Safe because one publication is in flight at a time: every
            // published frame is consumed, so nothing sent can be skipped.
            // A texture the host has is struck out where it lies: the stream is not copied.
            if (!dk2::render::filterRepeatedUploads(bytes, size, commands, sentTextures_, filtered_, next, stream.data())) return false;
            if (next != commands) { bytes = filtered_.data(); size = filtered_.size(); commands = next; }  // no stream to strike in: copied
        }
        if (lighting_.enabled) {
            if (!native_scene_lighting::relight(lighting_, grid, camera, cursorValid_, cursorX_, cursorY_,
                                                bytes, size, commands, next))
                return false;
            bytes = lighting_.out.data(); size = lighting_.out.size(); commands = next;
        }
        if (options_.textureNames) prependNames(sceneNames, bytes, size, commands);
        return true;
    }

    void setWallOcclusion(bool on) { lighting_.wallOcclusion = on; }  // without traced shadows
    // The host shadows the walls per pixel (DK2M_INPUT_WALL_SHADOWS): the map of solid blocks goes with every frame.
    void setWallMap(bool on) { wallMap_ = lighting_.hostWallShadows = on; }

private:
    // The map's solid blocks for the host (DK2MWallMapCommand): its texture when a tile has changed (or the host
    // is new), the command that names it every frame.
    void putWallMap(const TerrainGrid& grid, std::vector<std::uint8_t>& stream, std::uint32_t& commands) {
        if (grid.width <= 0 || grid.height <= 0 || grid.terrain == nullptr) return;
        bool solidId[256];
        for (int id = 0; id < 256; ++id) {
            const dk2::data::TerrainDefinition* d = lighting_.bank.find(std::uint8_t(id));
            solidId[id] = d != nullptr && (d->flags & native_scene_lighting::kSolidFlag) != 0u;
        }
        const std::size_t tiles = std::size_t(grid.width) * grid.height;
        bool changed = !wallSent_ || wallWidth_ != grid.width || wallSolid_.size() != tiles;
        wallSolid_.resize(tiles);
        for (std::size_t i = 0; i < tiles; ++i) {
            const std::uint8_t solid = solidId[grid.terrain[i]] ? 255 : 0;
            changed = changed || wallSolid_[i] != solid;
            wallSolid_[i] = solid;
        }
        wallWidth_ = grid.width;
        const auto put = [&stream](const void* p, std::size_t n) {
            const auto* b = static_cast<const std::uint8_t*>(p);
            stream.insert(stream.end(), b, b + n);
        };
        if (changed) {
            DK2MTextureUpdateCommand up{};
            up.header.type = DK2M_COMMAND_TEXTURE_UPDATE;
            up.header.size = std::uint32_t(sizeof up + tiles * 4);
            up.texture_id = DK2M_WALL_MAP_TEXTURE;
            up.width = std::uint32_t(grid.width);
            up.height = std::uint32_t(grid.height);
            up.row_pitch = up.width * 4u;
            up.data_size = std::uint32_t(tiles * 4);
            put(&up, sizeof up);
            const std::size_t at = stream.size();
            stream.resize(at + tiles * 4);
            for (std::size_t i = 0; i < tiles; ++i) {
                std::uint8_t* px = stream.data() + at + i * 4;
                px[0] = px[1] = px[2] = wallSolid_[i];
                px[3] = 255;
            }
            ++commands;
            wallSent_ = true;
        }
        DK2MWallMapCommand map{};
        map.header.type = DK2M_COMMAND_WALL_MAP;
        map.header.size = sizeof map;
        map.texture_id = DK2M_WALL_MAP_TEXTURE;
        map.width = std::uint32_t(grid.width);
        map.height = std::uint32_t(grid.height);
        map.cap_z = native_interactive_selection::kFloorZ - 1.0f;  // a block is a tile high (wallBetween's)
        put(&map, sizeof map);
        ++commands;
    }

    template <class SceneNames>
    void prependNames(const SceneNames& sceneNames, const std::uint8_t*& bytes, std::size_t& size,
                      std::uint32_t& commands) {
        std::vector<std::uint8_t> latest;
        std::string list;
        std::uint32_t count = 0;
        const auto add = [&](std::uint32_t wireId, std::uint16_t w, std::uint16_t h, const char* name) {
            DK2MCommandHeader header{};
            header.type = DK2M_COMMAND_PAGE_ATLAS_MAP;
            header.size = static_cast<std::uint32_t>(sizeof header + sizeof(DK2MPageAtlasMapCommand));
            DK2MPageAtlasMapCommand map{};
            map.textureId = wireId;
            map.w = w;
            map.h = h;
            std::strncpy(map.name, name, sizeof map.name - 1);
            const auto* hp = reinterpret_cast<const std::uint8_t*>(&header);
            const auto* mp = reinterpret_cast<const std::uint8_t*>(&map);
            latest.insert(latest.end(), hp, hp + sizeof header);
            latest.insert(latest.end(), mp, mp + sizeof map);
            list += (list.empty() ? "\"" : ",\"") + std::string(map.name) + "\"";
            ++count;
        };
        for (const auto& n : sceneNames) add(n.wireId, n.width, n.height, n.name);
        for (const auto& t : backdrop_.textures)
            add(t.wireId, t.width, t.height, t.name.c_str());
        if (count != 0 && latest != names_) {
            if (names_.empty()) std::fprintf(stderr, "NATIVE_TEXTURE_NAMES [%s]\n", list.c_str());  // for modders
            names_.swap(latest);
            nameCommands_ = count;
            namesSent_ = false;  // a changed texture set is announced again
        }
        if (names_.empty() || (namesSent_ && options_.uploadOnce)) return;
        named_.assign(names_.begin(), names_.end());
        named_.insert(named_.end(), bytes, bytes + size);
        bytes = named_.data();
        size = named_.size();
        commands += nameCommands_;
        namesSent_ = true;
    }

    Options options_;
    native_scene_lighting::State lighting_;
    std::vector<std::uint8_t> ownedCells_;
    native_terrain_backdrop::State backdrop_;
    bool cursorValid_ = false;
    float cursorX_ = 0.0f, cursorY_ = 0.0f;
    std::uint32_t session_ = 0;
    std::unordered_map<std::uint32_t, std::uint64_t> sentTextures_;
    std::vector<std::uint8_t> filtered_, names_, named_;
    std::uint32_t nameCommands_ = 0;
    bool namesSent_ = false;
    bool wallMap_ = false, wallSent_ = false;
    std::vector<std::uint8_t> wallSolid_;  // per tile, as the host has it
    int wallWidth_ = 0;
};

}  // namespace native_render_layer
