#pragma once
// The host core: draws the frames a GameSession returns (DK2M command bytes)
// with Metal 4, in the process that plays the game. Plain C++ here; the Metal
// and Objective-C are in HostRenderer.mm and what it uses. The app around it
// owns the window and its CAMetalLayer (mac_main.mm; a UIKit shell on a
// tablet) and calls everything from one thread. Needs Metal 4: Apple silicon
// (A14, M1 or later) on macOS or iPadOS 26.
//
// Draws what the native game emits: CLEAR, CAMERA_SET, LIGHTS_SET,
// TEXTURE_UPDATE, PAGE_ATLAS_MAP (texture names, for the resource pack),
// DRAW_MESH_INLINE (flags LIT, ALPHA_BLEND, ADDITIVE, Z_ENABLE, Z_WRITE,
// DEPTH_SORT, LIQUID_WATER, LIQUID_LAVA, SOFT_PARTICLE, KEEP_HUE, VERTEX_SHADE, LIQUID_SHORE) and DRAW_UI. Other
// commands and flags are skipped.
#include "dk2_render/Relief.h"
#include "dk2_render/FrameProtocol.h"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace native_host {

struct HostOptions {
    int sampleCount = 4;        // multisampling of the world pass (1 = none)
    float renderScale = 1.0f;   // drawn pixels per pixel given to resize()
    bool bloom = true;          // a low glow around lava, fire and torches
    bool vsync = true;          // frames at the display's rate; off: as fast as they are drawn (may tear)
    // Ray-traced shadows, where the device can trace and while the GPU can
    // afford them (tracesShadows()).
    bool rtShadows = true;
    float rtStrength = 2.0f;    // render policy: 1 = the occluded lights' physical share
    int rtLights = 8;           // lights traced per pixel, 1..8
    double rtBudgetMs = 1000.0 / 60.0;  // a frame period they may not push past
    // Walls' shadows where rays are not traced (older Apple GPUs, WebGPU, or tracing off or suspended): a casting
    // light is followed per pixel through the map of solid blocks (FrameProtocol.h DK2M_COMMAND_WALL_MAP), with
    // rtStrength as traced shadows have it (shadowsWalls()). NATIVE PRESENTATION.
    bool wallShadows = true;
    // High-resolution replacements for named textures: a directory of
    // <texture name>.png. Empty: none.
    std::string resourcePack;
    // Mods' textures/ folders over it, later ones winning (Mods.h).
    std::vector<std::string> modTextures;
    // Relief (render.toml [relief] and [[relief.group]], the `relief` mod): a normal map made from each
    // texture it names, or a pack's <name>_n.png, bends the lights on the lit surfaces drawn with it, and
    // its gloss gives them a highlight (dk2_render/Relief.h). Off: none.
    dk2::render::ReliefConfig relief;
    // Models with surface maps (FrameProtocol.h DK2M_COMMAND_TEXTURE_MAPS: a mod's skinned models), lit per pixel
    // (graphics.model_lighting): 2 full - by their own normal maps, with highlights; 1 light - the light from above,
    // the creases and their 4 strongest own lights per pixel, no normal maps or highlights (the rest per vertex);
    // 0 off - per vertex, as every other model; -1 the host's choice (kModelLightingAuto).
    int modelLighting = -1;
};

class HostCore {
public:
    // `caMetalLayer`: the CAMetalLayer frames are presented on (the core sets
    // its device, format and size); nullptr for a core that only captures.
    static std::unique_ptr<HostCore> create(void* caMetalLayer, const HostOptions& options, std::string& error);
    ~HostCore();
    HostCore(const HostCore&) = delete;
    HostCore& operator=(const HostCore&) = delete;

    // The layer's size in pixels; frames are drawn at it times renderScale.
    void resize(std::uint32_t pixelsW, std::uint32_t pixelsH);

    // Whether the next frame's shadows are traced here. The game is told
    // (DK2M_INPUT_RT_SHADOWS) and leaves its own shadow decals out meanwhile.
    bool tracesShadows() const;
    // Whether the next frame's walls are shadowed here per pixel, from the map of solid blocks: the setting, while
    // nothing is traced. The game is told (DK2M_INPUT_WALL_SHADOWS) and sends that map (DK2M_COMMAND_WALL_MAP).
    bool shadowsWalls() const;
    // Whether this core poses models itself (FrameProtocol.h DK2M_COMMAND_DRAW_CLIP). The game is told
    // (DK2M_INPUT_POSES_CLIPS) and sends a model as its clip and frames, not its vertices.
    bool posesClips() const;
    // It skins models by bone matrices too (DK2M_INPUT_POSES_SKINS).
    bool posesSkins() const;
    // It draws the game's shadow masks from the models it poses (DK2M_INPUT_DRAWS_SHADOW_MASKS).
    bool drawsShadowMasks() const;

    // Settings that change while it runs (the Options screen): the bloom
    // targets are made or let go at the next frame, the shadow tracer made
    // the first time it is wanted, the render scale at the next resize().
    void setBloom(bool on);
    void setVsync(bool on);
    bool vsync() const;  // as set: a shell drives its frames by the display, or as fast as they go
    std::string lostReason() const;  // the GPU device was lost (out of memory, a driver reset): what to tell the player; "" if not
    void setRtShadows(bool on);
    void setRtStrength(float strength);
    void setRtLights(int lights);
    void setWallShadows(bool on);
    void setRenderScale(float scale);
    void setRelief(const dk2::render::ReliefConfig& relief);
    void setModelLighting(int level);  // HostOptions::modelLighting

    // One frame: GameSession::Frame's clear, camera and `commands` commands in
    // `bytes` (read before this returns), composed for a `width` x `height`
    // view. Textures are kept even when nothing can be drawn (no drawable).
    // With `capturePath` the frame is not presented but written there as a
    // PNG once the GPU has drawn it. False: malformed bytes, a GPU that
    // stopped answering or a failed capture.
    bool submit(const DK2MClearCommand& clear, const DK2MCameraSetCommand& camera, const std::uint8_t* bytes, std::size_t size,
                std::uint32_t commands, std::uint32_t width, std::uint32_t height, const char* capturePath = nullptr);

private:
    HostCore();
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace native_host
