#pragma once
// Ray-traced shadows for the host core:
// after the world pass, this frame's opaque geometry (and its materials with
// cut-outs, by their textures) as an acceleration structure, a position pass
// of the draws that wrote depth, a half-resolution trace
// kernel and a depth-aware multiply onto the scene colour (HostShadows.metal).
// The core records the draws and hands over its frame buffer; this class owns
// its targets, pipelines and structures.
#import <Metal/Metal.h>

#include "HostCore.h"

#include <memory>
#include <vector>

namespace native_host {

// Keeps the traced shadows on while the GPU can afford them and suspends them
// (the game then draws the original's cheap ones) when they cost a frame
// budget's worth. Fed every frame's period.
//   watch   on: the mean of `kWindow` frames; within budget, keep watching;
//   probe   over budget: off for `kWindow` frames, measuring again;
//   decide  if tracing costs more than max(2 ms, 25%) of the frame without
//           it, stay off; otherwise back on (the scene itself is heavy);
//           either way the next look is `kRecheckFrames` later.
class ShadowGovernor {
public:
    static constexpr int kWindow = 120;
    static constexpr int kRecheckFrames = 60 * 30;
    double budgetMs = 1000.0 / 60.0;

    // ms: one frame's period; returns whether shadows may be traced.
    bool sample(double ms) {
        if (cooldown_ > 0) { --cooldown_; return allowed_; }
        sum_ += ms;
        if (++count_ < kWindow) return allowed_;
        const double mean = sum_ / count_;
        sum_ = 0;
        count_ = 0;
        if (probing_) {
            lastCostMs_ = traced_ - mean;
            allowed_ = !(lastCostMs_ > 2.0 && lastCostMs_ > 0.25 * mean);
            probing_ = false;
            cooldown_ = kRecheckFrames;
        } else if (allowed_ && mean > budgetMs * 0.85) {
            traced_ = mean;
            allowed_ = false;
            probing_ = true;
        } else if (!allowed_ && mean + lastCostMs_ <= budgetMs * 0.85) {
            // A recheck after a suspension (measured without tracing): back
            // on only if the frame would now fit with what tracing cost last
            // time, so a heavy scene does not switch the shadows on and off
            // for ever.
            allowed_ = true;
        }
        return allowed_;
    }
    bool allowed() const { return allowed_; }

private:
    bool allowed_ = true, probing_ = false;
    double sum_ = 0, traced_ = 0, lastCostMs_ = 0;
    int count_ = 0, cooldown_ = 0;
};

struct ShadowDraw {  // a world draw that wrote depth, for the position pass
    MTLGPUAddress indices;  // its uint16 indices
    std::uint32_t indexCount, baseVertex;
    id<MTLTexture> cut = nil;  // a material with cut-outs: it is there only where this texture is solid
    bool wide = false;         // uint32 indices (a batch of kept draws: HostRenderer.mm)
};

struct ShadowFrame {
    NSUInteger slot = 0;                    // the frame in flight
    MTLGPUAddress vertices = 0;             // the frame's mesh vertices (DK2MMeshVertex)
    NSUInteger vertexBytes = 0;
    MTLGPUAddress casterIndices = 0;        // uint32 into them: the triangles that cast
    NSUInteger casterTriangles = 0;         // all of them: the solid ones, then each cut-out texture's
    // Materials with cut-outs (wings, bars, cobwebs, coins) cast by their textures: their
    // triangles follow the solid ones, a run for each texture, and a ray that meets one asks
    // the texture whether it is there.
    static constexpr std::uint32_t kCutTextures = 16;  // a frame's; past them a cut-out material casts nothing
    NSUInteger solidTriangles = 0;
    std::uint32_t cutCount = 0;
    id<MTLTexture> cutTextures[kCutTextures] = {};
    std::uint32_t cutTriangles[kCutTextures] = {};
    MTLGPUAddress camera = 0, lightsHeader = 0, lights = 0;
    const std::uint8_t* lightRecords = nullptr;  // the DK2MLight records, as sent
    std::uint32_t lightCount = 0;
    id<MTLTexture> target = nil;            // the resolved scene colour to darken
    const std::vector<ShadowDraw>* draws = nullptr;
    std::uint32_t maxLights = 8;            // traced per pixel (1..8)
    float strength = 1.0f;
};

class Shadows {
public:
    static constexpr NSUInteger kMaxCasterTriangles = 128 * 1024;  // per frame; more are left out

    // nullptr when the device cannot trace or the shaders do not build. The
    // allocations go into `residency`. `screenVertex`: the core's
    // full-screen triangle.
    static std::unique_ptr<Shadows> create(id<MTLDevice> device, id<MTL4Compiler> compiler, MTL4FunctionDescriptor* screenVertex,
                                           const char* shaderSource, id<MTLResidencySet> residency, NSUInteger slots);
    // Targets for a scene of this size; no frame may be in flight.
    bool resize(NSUInteger width, NSUInteger height);
    void encode(id<MTL4CommandBuffer> commandBuffer, const ShadowFrame& frame);

private:
    Shadows() = default;

    id<MTLDevice> device_;
    id<MTLResidencySet> residency_;
    id<MTLRenderPipelineState> positionPipeline_, positionCutPipeline_, applyPipeline_;
    id<MTLComputePipelineState> tracePipeline_;
    id<MTLDepthStencilState> depthState_;
    id<MTL4ArgumentTable> positionTable_, traceTable_, applyTable_;
    id<MTLTexture> world_, normal_, depth_, factor_;
    std::vector<id<MTLAccelerationStructure>> structures_;  // per slot
    std::vector<id<MTLBuffer>> scratch_, uniforms_;          // per slot: the build's; trace parameters and casting lights
    NSUInteger structureSize_ = 0, scratchSize_ = 0;
};

}  // namespace native_host
