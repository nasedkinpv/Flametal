#import "HostShadows.h"

#import "HostMetal.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace native_host {
namespace {

struct TraceParams {  // HostShadows.metal's
    std::uint32_t casterCount, maxLights;
    float strength, maxDarkness;
    std::uint32_t width, height;          // the half-resolution factor
    std::uint32_t fullWidth, fullHeight;  // the position targets
    std::uint32_t firstCut;               // the structure's geometries from this one on are cut-out textures' runs
    std::uint32_t cutStart[ShadowFrame::kCutTextures];  // where each run begins in the caster indices
};

constexpr NSUInteger kMaxCastingLights = 1024;
constexpr NSUInteger kTile = 16;         // shadowTrace's threadgroup edge
constexpr float kMaxDarkness = 0.7f;

// The frame's casting triangles as Metal builds them into a structure.
MTL4PrimitiveAccelerationStructureDescriptor* casters(const ShadowFrame& frame) {
    // The solid triangles are one opaque geometry (no work at a hit); each cut-out texture's run
    // one that is not, so the trace kernel is asked about every candidate (HostShadows.metal).
    NSMutableArray* geometries = [NSMutableArray array];
    const auto run = [&](NSUInteger firstTriangle, NSUInteger triangles, BOOL opaque) {
        if (triangles == 0) return;
        MTL4AccelerationStructureTriangleGeometryDescriptor* g = [[MTL4AccelerationStructureTriangleGeometryDescriptor alloc] init];
        g.vertexBuffer = MTL4BufferRange{frame.vertices, frame.vertexBytes};
        g.vertexFormat = MTLAttributeFormatFloat3;  // a vertex begins with its position
        g.vertexStride = sizeof(DK2MMeshVertex);
        g.indexType = MTLIndexTypeUInt32;
        g.indexBuffer = MTL4BufferRange{frame.casterIndices + firstTriangle * 3 * sizeof(std::uint32_t), triangles * 3 * sizeof(std::uint32_t)};
        g.triangleCount = triangles;
        g.opaque = opaque;
        [geometries addObject:g];
    };
    run(0, frame.solidTriangles, YES);
    NSUInteger at = frame.solidTriangles;
    for (std::uint32_t c = 0; c < frame.cutCount; ++c) {
        run(at, frame.cutTriangles[c], NO);
        at += frame.cutTriangles[c];
    }
    MTL4PrimitiveAccelerationStructureDescriptor* d = [[MTL4PrimitiveAccelerationStructureDescriptor alloc] init];
    d.geometryDescriptors = geometries;
    return d;
}

}  // namespace

std::unique_ptr<Shadows> Shadows::create(id<MTLDevice> device, id<MTL4Compiler> compiler, MTL4FunctionDescriptor* screenVertex,
                                         const char* shaderSource, id<MTLResidencySet> residency, NSUInteger slots) {
    // Metal 4 traces only in hardware (Apple9: M3, A17 Pro and later); an M1
    // or M2 says supportsRaytracing (Metal 3's emulation) but its Metal 4
    // structures stay empty - no shadows, and the original's hidden.
    if (!device.supportsRaytracing || ![device supportsFamily:MTLGPUFamilyApple9]) return nullptr;
    NSError* error = nil;
    id<MTLLibrary> library = newShaderLibrary(compiler, shaderSource, &error);
    if (library == nil) {
        std::fprintf(stderr, "NATIVE_HOST shadow shaders: %s\n", error.localizedDescription.UTF8String ?: "did not build");
        return nullptr;
    }
    std::unique_ptr<Shadows> s(new Shadows);
    s->device_ = device;
    s->residency_ = residency;

    MTL4RenderPipelineDescriptor* position = [[MTL4RenderPipelineDescriptor alloc] init];
    position.vertexFunctionDescriptor = shaderFunction(library, @"shadowPositionVertex");
    position.fragmentFunctionDescriptor = shaderFunction(library, @"shadowPositionFragment");
    position.colorAttachments[0].pixelFormat = MTLPixelFormatRGBA32Float;
    position.colorAttachments[1].pixelFormat = MTLPixelFormatRGBA16Float;
    s->positionPipeline_ = [compiler newRenderPipelineStateWithDescriptor:position compilerTaskOptions:nil error:&error];
    position.fragmentFunctionDescriptor = shaderFunction(library, @"shadowPositionCutFragment");
    s->positionCutPipeline_ = [compiler newRenderPipelineStateWithDescriptor:position compilerTaskOptions:nil error:&error];

    MTL4ComputePipelineDescriptor* trace = [[MTL4ComputePipelineDescriptor alloc] init];
    trace.computeFunctionDescriptor = shaderFunction(library, @"shadowTrace");
    s->tracePipeline_ = [compiler newComputePipelineStateWithDescriptor:trace compilerTaskOptions:nil error:&error];

    MTL4RenderPipelineDescriptor* apply = [[MTL4RenderPipelineDescriptor alloc] init];
    apply.vertexFunctionDescriptor = screenVertex;
    apply.fragmentFunctionDescriptor = shaderFunction(library, @"shadowApplyFragment");
    MTL4RenderPipelineColorAttachmentDescriptor* color = apply.colorAttachments[0];
    color.pixelFormat = MTLPixelFormatBGRA8Unorm;
    color.blendingState = MTL4BlendStateEnabled;  // the scene times the factor
    color.sourceRGBBlendFactor = color.sourceAlphaBlendFactor = MTLBlendFactorZero;
    color.destinationRGBBlendFactor = MTLBlendFactorSourceColor;
    color.destinationAlphaBlendFactor = MTLBlendFactorOne;
    if (std::getenv("DK2_RT_DEBUG")) {  // ponytail: a look at the stages (red: world seen, green: the factor), no blend
        apply.fragmentFunctionDescriptor = shaderFunction(library, @"shadowDebugFragment");
        color.blendingState = MTL4BlendStateDisabled;
    }
    s->applyPipeline_ = [compiler newRenderPipelineStateWithDescriptor:apply compilerTaskOptions:nil error:&error];

    MTLDepthStencilDescriptor* depth = [[MTLDepthStencilDescriptor alloc] init];
    depth.depthCompareFunction = MTLCompareFunctionLessEqual;
    depth.depthWriteEnabled = YES;
    s->depthState_ = [device newDepthStencilStateWithDescriptor:depth];
    s->positionTable_ = newArgumentTable(device, 2, 1, 0);
    s->traceTable_ = newArgumentTable(device, 7, 3 + ShadowFrame::kCutTextures, 0);
    s->applyTable_ = newArgumentTable(device, 0, 2, 0);
    if (s->positionPipeline_ == nil || s->positionCutPipeline_ == nil || s->tracePipeline_ == nil || s->applyPipeline_ == nil ||
        s->positionTable_ == nil ||
        s->traceTable_ == nil || s->applyTable_ == nil || s->tracePipeline_.maxTotalThreadsPerThreadgroup < kTile * kTile)
        return nullptr;

    // One structure per frame in flight, cut for the most triangles a frame
    // may cast with: its size is asked of the device once.
    ShadowFrame largest;
    largest.vertexBytes = kMaxCasterTriangles * 3 * sizeof(DK2MMeshVertex);
    largest.casterTriangles = kMaxCasterTriangles;
    largest.cutCount = ShadowFrame::kCutTextures;  // with every run a geometry of its own
    for (std::uint32_t& triangles : largest.cutTriangles) triangles = 1024;
    largest.solidTriangles = kMaxCasterTriangles - 1024 * ShadowFrame::kCutTextures;
    const MTLAccelerationStructureSizes sizes = [device accelerationStructureSizesWithDescriptor:casters(largest)];
    s->structureSize_ = sizes.accelerationStructureSize;
    s->scratchSize_ = std::max<NSUInteger>(sizes.buildScratchBufferSize, 16);
    for (NSUInteger i = 0; i < slots; ++i) {
        id<MTLAccelerationStructure> structure = [device newAccelerationStructureWithSize:s->structureSize_];
        id<MTLBuffer> scratch = [device newBufferWithLength:s->scratchSize_ options:MTLResourceStorageModePrivate];
        id<MTLBuffer> uniforms = [device newBufferWithLength:sizeof(TraceParams) + kMaxCastingLights * sizeof(std::uint16_t)
                                                     options:MTLResourceStorageModeShared];
        if (structure == nil || scratch == nil || uniforms == nil) return nullptr;
        s->structures_.push_back(structure);
        s->scratch_.push_back(scratch);
        s->uniforms_.push_back(uniforms);
        [residency addAllocation:structure];
        [residency addAllocation:scratch];
        [residency addAllocation:uniforms];
    }
    return s;
}

// World, normal and depth at the scene's size, the factor at half of it.
bool Shadows::resize(NSUInteger width, NSUInteger height) {
    if (world_ != nil && world_.width == width && world_.height == height) return true;
    for (id<MTLTexture> old : {world_, normal_, factor_})  // the depth is never stored: no allocation
        if (old != nil) [residency_ removeAllocation:old];
    const MTLTextureUsage drawnAndRead = MTLTextureUsageRenderTarget | MTLTextureUsageShaderRead;
    world_ = newTarget(device_, MTLPixelFormatRGBA32Float, width, height, drawnAndRead);
    normal_ = newTarget(device_, MTLPixelFormatRGBA16Float, width, height, drawnAndRead);
    depth_ = newTarget(device_, MTLPixelFormatDepth32Float, width, height, MTLTextureUsageRenderTarget, MTLStorageModeMemoryless);
    factor_ = newTarget(device_, MTLPixelFormatRGBA16Float, std::max<NSUInteger>(1, width / 2), std::max<NSUInteger>(1, height / 2),
                        MTLTextureUsageShaderWrite | MTLTextureUsageShaderRead);
    if (world_ == nil || normal_ == nil || depth_ == nil || factor_ == nil) {
        world_ = nil;
        return false;
    }
    for (id<MTLTexture> target : {world_, normal_, factor_}) [residency_ addAllocation:target];
    return true;
}

void Shadows::encode(id<MTL4CommandBuffer> commandBuffer, const ShadowFrame& frame) {
    static bool told = false;
    const auto skip = [&](const char* why) {
        if (!told && std::getenv("DK2_RT_DEBUG")) std::fprintf(stderr, "rt shadows: frame skipped: %s (%lu casters)\n", why, (unsigned long)frame.casterTriangles);
        told = true;
    };
    if (world_ == nil || frame.casterTriangles == 0 || frame.slot >= structures_.size()) return skip("no targets or casters");
    MTL4PrimitiveAccelerationStructureDescriptor* descriptor = casters(frame);
    const MTLAccelerationStructureSizes sizes = [device_ accelerationStructureSizesWithDescriptor:descriptor];
    if (sizes.accelerationStructureSize > structureSize_ || sizes.buildScratchBufferSize > scratchSize_) return skip("structure too big");

    // The lights that cast (the game leaves fill lights at no_shadow != 0).
    std::uint8_t* const uniforms = static_cast<std::uint8_t*>(uniforms_[frame.slot].contents);
    std::uint16_t* const casting = reinterpret_cast<std::uint16_t*>(uniforms + sizeof(TraceParams));
    TraceParams params{};
    for (std::uint32_t i = 0; i < frame.lightCount && params.casterCount < kMaxCastingLights; ++i) {
        DK2MLight light;
        std::memcpy(&light, frame.lightRecords + std::size_t(i) * sizeof light, sizeof light);
        if (light.no_shadow == 0.0f) casting[params.casterCount++] = std::uint16_t(i);
    }
    params.maxLights = std::clamp<std::uint32_t>(frame.maxLights, 1, 8);
    params.strength = frame.strength;
    params.maxDarkness = kMaxDarkness;
    params.width = std::uint32_t(factor_.width);
    params.height = std::uint32_t(factor_.height);
    params.fullWidth = std::uint32_t(world_.width);
    params.fullHeight = std::uint32_t(world_.height);
    params.firstCut = frame.solidTriangles > 0 ? 1 : 0;
    std::uint32_t cutAt = std::uint32_t(frame.solidTriangles) * 3;
    for (std::uint32_t c = 0, geometry = 0; c < frame.cutCount; ++c) {
        if (frame.cutTriangles[c] != 0) params.cutStart[geometry++] = cutAt;  // an empty run has no geometry
        cutAt += frame.cutTriangles[c] * 3;
    }
    std::memcpy(uniforms, &params, sizeof params);

    // The structure. Nothing waits here: the last frame that read this slot's
    // has finished (the core's frames-in-flight wait).
    id<MTL4ComputeCommandEncoder> build = [commandBuffer computeCommandEncoder];
    waitFor(build, MTLStageDispatch, MTLStageAccelerationStructure);  // vertices the core posed this frame (poseClips)
    [build buildAccelerationStructure:structures_[frame.slot]
                           descriptor:descriptor
                        scratchBuffer:MTL4BufferRange{scratch_[frame.slot].gpuAddress, scratchSize_}];
    [build endEncoding];

    // 1. Where the opaque world is, and how it faces.
    [positionTable_ setAddress:frame.vertices atIndex:0];
    [positionTable_ setAddress:frame.camera atIndex:1];
    MTL4RenderPassDescriptor* pass = [[MTL4RenderPassDescriptor alloc] init];
    pass.colorAttachments[0].texture = world_;
    pass.colorAttachments[1].texture = normal_;
    for (int i = 0; i < 2; ++i) {
        pass.colorAttachments[i].loadAction = MTLLoadActionClear;
        pass.colorAttachments[i].storeAction = MTLStoreActionStore;
        pass.colorAttachments[i].clearColor = MTLClearColorMake(0, 0, 0, 0);
    }
    pass.depthAttachment.texture = depth_;
    pass.depthAttachment.loadAction = MTLLoadActionClear;
    pass.depthAttachment.storeAction = MTLStoreActionDontCare;
    pass.depthAttachment.clearDepth = 1.0;
    id<MTL4RenderCommandEncoder> position = [commandBuffer renderCommandEncoderWithDescriptor:pass];
    waitFor(position, MTLStageDispatch, MTLStageVertex);  // the same vertices
    [position setRenderPipelineState:positionPipeline_];
    [position setDepthStencilState:depthState_];
    [position setFrontFacingWinding:MTLWindingClockwise];
    [position setCullMode:MTLCullModeBack];
    [position setArgumentTable:positionTable_ atStages:MTLRenderStageVertex | MTLRenderStageFragment];
    [positionTable_ setTexture:world_.gpuResourceID atIndex:0];  // bound, unread by the solid draws
    id<MTLTexture> cut = nil;
    for (const ShadowDraw& draw : *frame.draws) {
        if (draw.cut != cut) {  // a material with cut-outs is there where its texture is, seen from both sides
            cut = draw.cut;
            [position setRenderPipelineState:cut != nil ? positionCutPipeline_ : positionPipeline_];
            [position setCullMode:cut != nil ? MTLCullModeNone : MTLCullModeBack];
            if (cut != nil) [positionTable_ setTexture:cut.gpuResourceID atIndex:0];
        }
        [position drawIndexedPrimitives:MTLPrimitiveTypeTriangle
                             indexCount:draw.indexCount
                              indexType:draw.wide ? MTLIndexTypeUInt32 : MTLIndexTypeUInt16
                            indexBuffer:draw.indices
                      indexBufferLength:draw.indexCount * (draw.wide ? 4 : 2)
                          instanceCount:1
                             baseVertex:draw.baseVertex
                           baseInstance:0];
    }
    [position endEncoding];

    // 2. The factor: per half-resolution pixel, its strongest lights traced.
    const MTLGPUAddress uniformsAddress = uniforms_[frame.slot].gpuAddress;
    [traceTable_ setAddress:uniformsAddress atIndex:0];
    [traceTable_ setAddress:uniformsAddress + sizeof(TraceParams) atIndex:1];
    [traceTable_ setAddress:frame.lightsHeader atIndex:2];
    [traceTable_ setAddress:frame.lights atIndex:3];
    [traceTable_ setResource:structures_[frame.slot].gpuResourceID atBufferIndex:4];
    [traceTable_ setTexture:world_.gpuResourceID atIndex:0];
    [traceTable_ setTexture:normal_.gpuResourceID atIndex:1];
    [traceTable_ setTexture:factor_.gpuResourceID atIndex:2];
    [traceTable_ setAddress:frame.vertices atIndex:5];
    [traceTable_ setAddress:frame.casterIndices atIndex:6];
    for (std::uint32_t c = 0, geometry = 0; c < ShadowFrame::kCutTextures; ++c) {  // in the geometries' order; the rest bound, unread
        id<MTLTexture> texture = nil;
        while (geometry < frame.cutCount && texture == nil) {
            if (frame.cutTriangles[geometry] != 0) texture = frame.cutTextures[geometry];
            ++geometry;
        }
        [traceTable_ setTexture:(texture != nil ? texture : world_).gpuResourceID atIndex:3 + c];
    }
    id<MTL4ComputeCommandEncoder> trace = [commandBuffer computeCommandEncoder];
    waitFor(trace, MTLStageFragment | MTLStageAccelerationStructure, MTLStageDispatch);
    [trace setComputePipelineState:tracePipeline_];
    [trace setArgumentTable:traceTable_];
    // Whole tiles: the kernel culls lights per threadgroup.
    [trace dispatchThreadgroups:MTLSizeMake((factor_.width + kTile - 1) / kTile, (factor_.height + kTile - 1) / kTile, 1)
          threadsPerThreadgroup:MTLSizeMake(kTile, kTile, 1)];
    [trace endEncoding];

    // 3. Onto the scene.
    [applyTable_ setTexture:factor_.gpuResourceID atIndex:0];
    [applyTable_ setTexture:world_.gpuResourceID atIndex:1];
    MTL4RenderPassDescriptor* applyPass = [[MTL4RenderPassDescriptor alloc] init];
    applyPass.colorAttachments[0].texture = frame.target;
    applyPass.colorAttachments[0].loadAction = MTLLoadActionLoad;
    applyPass.colorAttachments[0].storeAction = MTLStoreActionStore;
    id<MTL4RenderCommandEncoder> apply = [commandBuffer renderCommandEncoderWithDescriptor:applyPass];
    waitFor(apply, MTLStageDispatch | MTLStageFragment, MTLStageFragment);
    [apply setRenderPipelineState:applyPipeline_];
    [apply setArgumentTable:applyTable_ atStages:MTLRenderStageFragment];
    [apply drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:3];
    [apply endEncoding];
}

}  // namespace native_host
