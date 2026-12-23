// The host core over Metal 4 (MTL4CommandQueue, MTL4RenderCommandEncoder,
// MTL4ArgumentTable, MTL4Compiler): the same code on macOS and iPadOS 26.
// A frame is one walk over its commands (textures taken at once, draws
// noted), one copy of its geometry into the frame's buffer, and these passes
// in one command buffer:
//   world     multisampled: draws in stream order, the DEPTH_SORT ones after
//             them back to front
//   shadows   traced against the frame's opaque geometry (HostShadows.h)
//   bloom     the bright part of the scene, blurred, added back
//   interface over the finished image
// Metal 4 keeps no track of resources: everything a frame uses is in one
// residency set, a pass that reads what an earlier one wrote says so
// (waitFor), and nothing a frame in flight uses is let go before the GPU has
// finished that frame.
#import <CoreGraphics/CoreGraphics.h>
#import <Foundation/Foundation.h>
#import <ImageIO/ImageIO.h>
#import <Metal/Metal.h>
#import <QuartzCore/CAMetalLayer.h>
#include <TargetConditionals.h>
#include <simd/simd.h>

#include "HostCore.h"
#import "HostMetal.h"
#import "HostShadows.h"
#import "HostTextures.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <memory>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <limits>
#include <unordered_map>
#include <string>
#include <vector>

#include "HostShaders.inc"  // kShaderSource, kShadowShaderSource: the .metal files, embedded by CMake

namespace native_host {
namespace {

using Clock = std::chrono::steady_clock;

constexpr NSUInteger kFramesInFlight = 3;
constexpr MTLPixelFormat kColorFormat = MTLPixelFormatBGRA8Unorm;
constexpr std::uint32_t kLiquidTextureRepeats = 1u << 31;  // MeshDraw.flags, set here: see where it is
constexpr std::uint32_t kRelief = 1u << 30;                // MeshDraw.flags: its texture has a relief map (bound at 2)
constexpr std::uint32_t kReliefMetal = 1u << 29;           // ... whose highlight takes the picture's colour
constexpr std::uint32_t kModel = 1u << 28;                 // MeshDraw.flags: a model lit per pixel by its surface maps (modelFragment)
constexpr std::uint32_t kModelMapped = 1u << 27;           // ... with a normal map (bound at 2; its surface map at 3)
constexpr std::uint32_t kModelNoSpec = 1u << 26, kModelNoForm = 1u << 25, kModelNoContact = 1u << 24;  // DK2_MODEL_OFF (measuring)
constexpr std::uint32_t kModelTwoSided = 1u << 23;         // ... a sheet lit on the side the eye is on (DK2M_TEXTURE_MAPS_TWO_SIDED)

// DK2_MODEL_OFF=ao,normal,metal,spec,form,contact,rim,twosided,pixellights,rtget,rtcast (measuring; HostShaders.metal modelFragment): a
// model's terms switched off one by one - its occlusion, normal map, metal, highlights, the light's fall from above,
// the darkening near the floor, its glow's rim, the traced shadows it takes, the ones it casts.
bool modelOff(const char* term) {
    static const std::string off = [] { const char* v = std::getenv("DK2_MODEL_OFF"); return v != nullptr ? "," + std::string(v) + "," : std::string(); }();
    return !off.empty() && off.find("," + std::string(term) + ",") != std::string::npos;
}

// Mirrors of the shaders' structs.
struct MeshDraw {
    float ambient[3];
    std::uint32_t tint, flags, lightCount;
    std::uint16_t lightIndices[DK2M_MAX_LIGHTS_PER_DRAW];
    float relief[4];  // strength, cavity, gloss, shininess (dk2_render/Relief.h)
};
struct LightsHeader {
    std::uint32_t count;
    float ambient[3];
    float lut[256];
};
struct Camera {
    float viewProj[16];
    float depth[6];
    float time;
    std::uint32_t posedBase;  // the frame's first posed vertex (its tangents are the posed vertices')
    float shoreCells, waterFoam, lavaCrust, pad1;
    float eye[4];  // the camera's place (xyz), for the relief's highlights
    float walls[4];  // walls' shadows from the map of solid blocks: their strength (0: none), the blocks' tops, the map's width and height
};
static_assert(sizeof(MeshDraw) == 88 && sizeof(LightsHeader) == 1040 && sizeof(Camera) == 144, "HostShaders.metal must match");
static_assert(sizeof(DK2MMeshVertex) == 36 && sizeof(DK2MLight) == 48 && sizeof(DK2MUiVertex) == 20, "HostShaders.metal must match");

// Models the core poses (FrameProtocol.h DK2M_COMMAND_DRAW_CLIP; HostShaders.metal poseClips).
struct ClipPose {
    float rows[12];
    std::uint32_t pointsA, pointsB;
    float blend;
    std::uint32_t firstVertex, outBase, lit;
    std::uint32_t pointsFrom;  // the move it comes from: its frame's points
    float fromWeight;          // and how much of that pose is left
    std::uint32_t bones;       // a skin's: where its matrices begin among the frame's, in floats, + 1 (0: a clip's frames)
    std::uint32_t skin;        // and where its points' joints and weights begin in the clips' points, in floats
    std::uint32_t tangents;    // where its vertices' tangents begin in the clips' tangents, + 1 (0: none)
    std::uint32_t pad;
};
struct ClipFrame { std::uint32_t vertices, pad[3]; };
// The game's shadow masks drawn here (DK2M_COMMAND_SHADOW_MASK; HostShaders.metal maskVertex).
struct MaskView { float centreRadius[4], axes[4], sa, ca, pad[2]; };
constexpr NSUInteger kMaskCell = 32, kMaskSamples = 4;  // a mask's texels a side, as the game's own; its coverage from 4 samples
static_assert(sizeof(ClipPose) == 96 && sizeof(DK2MClipVertex) == 28 && sizeof(ClipFrame) == 16, "HostShaders.metal must match");
struct Clip {  // a registered clip: where its points and vertices are in the clips' buffers, its indices here
    std::uint32_t pointsAt = 0, pointCount = 0, frameCount = 0, verticesAt = 0, vertexCount = 0;
    std::uint32_t joints = 0;  // a skin's (its points' joints and weights lie after its one frame)
    std::uint32_t tangentsAt = 0;  // where its vertices' tangents begin in the clips' tangents, + 1 (0: none)
    std::vector<std::uint16_t> indices;
};

struct Draw {  // a mesh draw, ready to encode
    id<MTLTexture> texture, relief;  // relief: its normal map, nil none
    id<MTLTexture> surface;          // a model's (kModel): its surface map; `relief` its normal map
    std::size_t indexOffset;
    std::uint32_t indexCount, baseVertex;
    std::uint32_t instance;  // the shader's index of the draw: its MeshDraw's place
    float viewZ;  // DEPTH_SORT draws: the centre's view depth
    std::uint8_t blend, depth;  // indices of the pipeline and the depth state
    bool sorted;
    bool skip;  // DK2_LIGHT_ONLY: not drawn
    bool batched;  // a kept draw drawn with others of its texture as one (Impl::Batch)
};
constexpr std::uint32_t kBatchInstance = 0x40000000u;  // a batch's instance id: meshVertex takes each vertex's draw from the owners

template <class T>
T load(const std::uint8_t* p) {
    T value;
    std::memcpy(&value, p, sizeof value);
    return value;
}

constexpr std::size_t align(std::size_t n, std::size_t to) { return (n + to - 1) & ~(to - 1); }

// A model's lights (modelFragment): its own - not the terrain's fill - first, and how many of them in lightCount's
// bits 16-23, so a pixel goes through those alone (the vertex takes the rest); the order otherwise kept (the
// casters, then the strongest first: NativeLighting). At most `perPixel` of them per pixel. (Bit 31, set by the
// caller: its own glow follows them, DK2M_LIGHT_COUNT_GLOW.)
constexpr std::uint32_t kModelLightLights = 4;  // the light tier's lights per pixel
void modelLights(MeshDraw& draw, const std::uint8_t* records, std::uint32_t count, std::uint32_t perPixel) {
    std::uint16_t own[DK2M_MAX_LIGHTS_PER_DRAW], fill[DK2M_MAX_LIGHTS_PER_DRAW];
    std::uint32_t owns = 0, fills = 0;
    for (std::uint32_t s = 0; s < draw.lightCount; ++s) {
        const std::uint16_t i = draw.lightIndices[s];
        const bool isFill = records == nullptr || i >= count || load<DK2MLight>(records + std::size_t(i) * sizeof(DK2MLight)).fill != 0.0f;
        (isFill ? fill[fills++] : own[owns++]) = i;
    }
    std::memcpy(draw.lightIndices, own, owns * sizeof(std::uint16_t));
    std::memcpy(draw.lightIndices + owns, fill, fills * sizeof(std::uint16_t));
    draw.lightCount |= std::min(owns, perPixel) << 16;
}

// DK2_LIGHT_PROBE=N: a skinned model's light as the world pass gives it, at the middle of its box, for a
// surface facing each of six ways (+x, -x, +y, -y, up, down): the ambient, the fill lights' and the
// point lights' (luminance), every N frames, and its list of lights (as a number). How much of a model's light depends
// on which way it faces; whether its list changes from frame to frame.
void probeLight(std::uint64_t frame, const DK2MDrawClipCommand& c, const LightsHeader& header, const std::uint8_t* records, std::uint32_t count) {
    static const int every = [] { const char* v = std::getenv("DK2_LIGHT_PROBE"); return v != nullptr ? std::max(1, std::atoi(v)) : 0; }();
    if (every == 0 || frame % std::uint64_t(every) != 0) return;
    const float p[3] = {(c.lo[0] + c.hi[0]) * 0.5f, (c.lo[1] + c.hi[1]) * 0.5f, (c.lo[2] + c.hi[2]) * 0.5f};
    const float dirs[6][3] = {{1, 0, 0}, {-1, 0, 0}, {0, 1, 0}, {0, -1, 0}, {0, 0, -1}, {0, 0, 1}};
    const auto luma = [](const float* rgb) { return 0.30f * rgb[0] + 0.59f * rgb[1] + 0.11f * rgb[2]; };
    float ambient[3] = {header.ambient[0] + c.ambient_r, header.ambient[1] + c.ambient_g, header.ambient[2] + c.ambient_b};
    float fill[6] = {}, point[6] = {}, total[6] = {};
    for (int k = 0; k < 6; ++k) {
        float sumFill[3] = {}, sumPoint[3] = {};
        for (std::uint32_t s = 0; s < std::min<std::uint32_t>(c.light_count & 0xFFFFu, DK2M_MAX_LIGHTS_PER_DRAW); ++s) {
            if (c.light_indices[s] >= count) continue;
            const auto l = load<DK2MLight>(records + std::size_t(c.light_indices[s]) * sizeof(DK2MLight));
            const float d[3] = {p[0] - l.px, p[1] - l.py, p[2] - l.pz};
            const float d2 = d[0] * d[0] + d[1] * d[1] + d[2] * d[2];
            if (!(d2 < l.dist_sq_limit) || d2 >= 16.0f) continue;
            const float facing = -(dirs[k][0] * d[0] + dirs[k][1] * d[1] + dirs[k][2] * d[2]) * l.facing_scale;
            if (facing <= 0.0f) continue;
            const float f = std::min((l.dist_sq_limit - d2) * (0.25f + 1.0f / std::max(d2, 1e-6f)) * l.atten_scale * facing, 1.0f);
            float* into = l.fill != 0.0f ? sumFill : sumPoint;
            into[0] += l.r * f, into[1] += l.g * f, into[2] += l.b * f;
        }
        fill[k] = luma(sumFill);
        point[k] = luma(sumPoint);
        float all[3];
        for (int i = 0; i < 3; ++i) all[i] = std::min(ambient[i] + sumFill[i] + sumPoint[i], 1.0f);
        total[k] = luma(all);
    }
    if (std::getenv("DK2_LIGHT_PROBE_LIST"))  // each light: its index, fill or not, place, and its term on a face turned up
        for (std::uint32_t s = 0; s < std::min<std::uint32_t>(c.light_count & 0xFFFFu, DK2M_MAX_LIGHTS_PER_DRAW); ++s) {
            if (c.light_indices[s] >= count) continue;
            const auto l = load<DK2MLight>(records + std::size_t(c.light_indices[s]) * sizeof(DK2MLight));
            const float d[3] = {p[0] - l.px, p[1] - l.py, p[2] - l.pz};
            const float d2 = d[0] * d[0] + d[1] * d[1] + d[2] * d[2];
            const float f = d2 < l.dist_sq_limit && d[2] > 0 ? std::min((l.dist_sq_limit - d2) * (0.25f + 1.0f / std::max(d2, 1e-6f)) * l.atten_scale * d[2], 1.0f) : 0.0f;
            std::fprintf(stderr, "NATIVE_LIGHT_ITEM {\"frame\":%llu,\"at\":[%.2f,%.2f],\"i\":%u,\"fill\":%d,\"l\":[%.2f,%.2f,%.2f],\"up\":%.3f}\n",
                         (unsigned long long)frame, p[0], p[1], c.light_indices[s], l.fill != 0.0f, l.px, l.py, l.pz, f);
        }
    std::uint32_t sum = 0;  // which lights, as a number
    for (std::uint32_t s = 0; s < std::min<std::uint32_t>(c.light_count & 0xFFFFu, DK2M_MAX_LIGHTS_PER_DRAW); ++s) sum = sum * 31u + c.light_indices[s];
    std::fprintf(stderr, "NATIVE_LIGHT_PROBE {\"frame\":%llu,\"list\":%u,\"at\":[%.2f,%.2f,%.2f],\"lights\":%u,\"ambient\":%.3f,\"fill\":[%.3f,%.3f,%.3f,%.3f,%.3f,%.3f],"
                 "\"point\":[%.3f,%.3f,%.3f,%.3f,%.3f,%.3f],\"total\":[%.3f,%.3f,%.3f,%.3f,%.3f,%.3f]}\n",
                 (unsigned long long)frame, sum, p[0], p[1], p[2], c.light_count & 0xFFFFu, luma(ambient), fill[0], fill[1], fill[2], fill[3], fill[4], fill[5], point[0], point[1], point[2],
                 point[3], point[4], point[5], total[0], total[1], total[2], total[3], total[4], total[5]);
}

bool writePNG(const char* path, const std::uint8_t* bgra, std::size_t width, std::size_t height, std::size_t pitch) {
    CGColorSpaceRef space = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
    CGDataProviderRef provider = CGDataProviderCreateWithData(nullptr, bgra, pitch * height, nullptr);
    CGImageRef image = CGImageCreate(width, height, 8, 32, pitch, space, kCGBitmapByteOrder32Little | kCGImageAlphaNoneSkipFirst, provider,
                                     nullptr, false, kCGRenderingIntentDefault);
    NSURL* url = [NSURL fileURLWithPath:@(path)];
    CGImageDestinationRef destination = CGImageDestinationCreateWithURL((__bridge CFURLRef)url, CFSTR("public.png"), 1, nullptr);
    bool ok = image != nullptr && destination != nullptr;
    if (ok) {
        CGImageDestinationAddImage(destination, image, nullptr);
        ok = CGImageDestinationFinalize(destination);
    }
    if (destination != nullptr) CFRelease(destination);
    CGImageRelease(image);
    CGDataProviderRelease(provider);
    CGColorSpaceRelease(space);
    return ok;
}

}  // namespace

struct HostCore::Impl {
    HostOptions options;
    CAMetalLayer* layer = nil;
    id<MTLDevice> device;
    id<MTL4CommandQueue> queue;
    id<MTL4CommandBuffer> commandBuffer;                   // encoded anew every frame
    id<MTL4CommandAllocator> allocators[kFramesInFlight];  // a frame's commands, until the GPU has run them
    id<MTLSharedEvent> completed;                          // the number of frames the GPU has finished
    id<MTLResidencySet> resources;                         // every buffer and texture the frames use
    id<MTLBuffer> buffers[kFramesInFlight];  // a frame's draws, camera, lights, vertices, indices and interface
    std::vector<id<MTLTexture>> retired[kFramesInFlight];  // replaced textures the frames in flight may still read
    id<MTLRenderPipelineState> meshPipelines[6];           // opaque, alpha blended, additive; opaque with relief; models opaque, blended
    id<MTLRenderPipelineState> uiPipeline, bloomPipelines[4];  // bloom: threshold, two blurs, composite
    id<MTLDepthStencilState> depthStates[3];               // no test, test, test and write
    id<MTL4ArgumentTable> worldTable, uiTable, bloomTable;
    id<MTLSamplerState> sampler, clampSampler;
    id<MTLTexture> white, multisample, depth, scene, bloom[2], captureTarget;
    std::unique_ptr<Textures> textures;
    std::unique_ptr<Shadows> shadows;  // null: no shadows are traced
    bool rtOn = true;                  // the setting: traced shadows wanted
    bool retarget = false;             // the passes' targets are to be made again (bloom switched)
    id<MTL4Compiler> compiler;         // kept to make the tracer later, when it is switched on
    id<MTLLibrary> library;
    ShadowGovernor governor;
    // The GPU's time on each frame (its commit feedback, on Metal's queue): logged as NATIVE_GPU every
    // 300 frames - the average and the worst, in ms, and whether relief and traced shadows were on.
    struct GpuTimes { std::atomic<std::uint64_t> sumUs{0}, maxUs{0}; std::atomic<std::uint32_t> frames{0}; };
    std::shared_ptr<GpuTimes> gpuTimes = std::make_shared<GpuTimes>();
    std::uint64_t frame = 0;           // frames committed
    std::uint32_t pixelsW = 0, pixelsH = 0;
    Clock::time_point start = Clock::now(), lastFrame = start;
    std::uint64_t fixedFrames = 0;  // frames drawn, for DK2_FIXED_FRAME_MS
    // The clips: every registered clip's points (floats) and vertices (DK2MClipVertex), end to end in
    // two buffers that only grow; a grown buffer's predecessor leaves with the frames that may read it.
    // The shadow masks: a cell each of one atlas, drawn from the posed models before the world samples it.
    id<MTLRenderPipelineState> maskPipeline;
    id<MTL4ArgumentTable> maskTable;
    id<MTLTexture> maskAtlas, maskSamples;
    std::vector<const std::uint8_t*> maskCommands;
    // The kept draws (DK2M_COMMAND_KEEP), by id. Each has a place of its own at the front of the frame's buffer -
    // its vertices, its indices, its MeshDraw - the same place in every frame slot's buffer, written into a slot's
    // buffer when it came or changed since that slot last held it: a frame that draws it copies nothing (as the
    // WebGPU host; until 2026-12-02 every kept draw was copied and made ready again every frame). What it draws with
    // (its textures, relief, pipeline) is kept too, until its lighting or the textures change.
    struct KeptDraw {
        std::vector<std::uint8_t> bytes;  // the inline draw, as it came
        std::uint32_t slot = 0;           // its MeshDraw's place
        std::uint32_t vertexAt = 0, vertexRoom = 0, indexAt = 0, indexRoom = 0;  // its place and room: vertices, 16-bit indices
        bool placed = false;
        float centre[3] = {0, 0, 0};
        std::uint32_t geometry = 1, lighting = 1, uniformVersion = 0;  // raised when its vertices, its lighting, its MeshDraw change
        std::uint32_t geometryEra[kFramesInFlight] = {}, geometryIn[kFramesInFlight] = {};  // what each frame slot's buffer holds of it
        std::uint32_t uniformEra[kFramesInFlight] = {}, uniformIn[kFramesInFlight] = {};
        std::uint32_t prepared = 0;       // the lighting `uniform` and `draw` were made for
        std::uint64_t epoch = 0;          // ... and the textures' state
        MeshDraw uniform{};
        Draw draw{};
        std::uint32_t indexCount = 0;     // its command's, at hand (the bytes are not looked at to draw it again)
        bool opaque = false;              // it may cast (the traced shadows' count of indices)
        bool solid = false, cutout = false;  // `draw` goes with its texture's batch; it is alpha-tested
        std::vector<std::uint32_t> wide;  // its indices among the buffer's vertices (for a batch), made when first batched in this place
        std::uint32_t wideFor = 0;        // the `geometry` they were made for
    };
    std::unordered_map<std::uint32_t, KeptDraw> kept;
    std::vector<KeptDraw*> meshKept;      // beside meshCommands: the kept draw each is, or null
    // The kept draws that are solid (they test and write depth, nothing blended) go to the GPU a texture at a time, not
    // one by one: a frame's draws of one texture and relief are one batch - their triangles, as indices among the
    // buffer's vertices, end to end - and each vertex says which MeshDraw is its own (the owners, written with its
    // vertices). Level10 seen whole is 13,800 draws, 13,000 of them kept: encoding those one by one was half the
    // frame's submit (measured 2026-12-02: 5.3 ms, 2.8 without them).
    struct Batch {
        id<MTLTexture> texture, relief;
        bool cutout;                       // an alpha-tested material: for the traced shadows' position pass
        std::uint32_t count = 0, first = 0, filled = 0;  // its indices, among the frame's batch indices
    };
    struct BatchItem { KeptDraw* kept; std::uint32_t batch; };
    std::vector<Batch> batches, lastBatches;
    std::vector<std::uint32_t> batchOrder;
    std::vector<BatchItem> lastBatchItems;
    std::uint64_t keptGeometryChanges = 0, lastGeometryChanges = 0;  // counts the kept draws' vertices coming, changing, moving
    std::uint64_t batchSequence = 0;                                 // counts the changes of the batches' indices
    std::uint64_t slotBatchSequence[kFramesInFlight] = {};           // what each frame slot's buffer holds of them
    std::uint32_t slotBatchEra[kFramesInFlight] = {};
    std::vector<BatchItem> batchItems;
    KeptDraw gone;                        // what a draw dropped within the frame that named it points at (no bytes: passed over)
    std::vector<std::uint32_t> keptSpareSlots;
    std::uint32_t keptSlots = 0, keptSlotRoom = 0;        // MeshDraws: used, and the part's size
    std::uint32_t keptVertices = 0, keptVertexRoom = 0;   // vertices placed, and the part's size
    std::uint32_t keptIndices = 0, keptIndexRoom = 0;     // 16-bit indices likewise (even)
    std::uint32_t keptWaste = 0;                          // vertices of places given up (a draw replaced by a bigger one, dropped)
    std::uint32_t keptLayout = 1;                         // raised when the parts' sizes change: every place moves
    std::uint32_t slotLayout[kFramesInFlight] = {}, slotEra[kFramesInFlight] = {};  // the layout a slot's buffer has; raised when all it held is void
    // By id without the map (a frame names thousands): the app's ids count from 0, the render layer's from 1 << 31.
    std::vector<KeptDraw*> keptById[2];
    KeptDraw*& keptSlotOf(std::uint32_t id) {
        std::vector<KeptDraw*>& table = keptById[id >> 31];
        const std::uint32_t at = id & 0x7FFFFFFFu;
        if (at >= table.size()) table.resize(std::size_t(at) + 1 + table.size() / 2, nullptr);
        return table[at];
    }
    KeptDraw* keptAt(std::uint32_t id) const {
        const std::vector<KeptDraw*>& table = keptById[id >> 31];
        const std::uint32_t at = id & 0x7FFFFFFFu;
        if (at < table.size()) return table[at];
        if (at < (1u << 22)) return nullptr;
        const auto it = kept.find(id);  // (an id beyond the table's: none is given so today)
        return it != kept.end() ? const_cast<KeptDraw*>(&it->second) : nullptr;
    }
    void dropKept(std::unordered_map<std::uint32_t, KeptDraw>::iterator it) {
        if ((it->first & 0x7FFFFFFFu) < (1u << 22)) keptSlotOf(it->first) = nullptr;
        for (KeptDraw*& drawn : meshKept)  // named earlier in this very frame: not drawn after all
            if (drawn == &it->second) drawn = &gone;
        keptSpareSlots.push_back(it->second.slot);
        if (it->second.placed) keptWaste += it->second.vertexRoom;
        kept.erase(it);
    }
    struct CasterDraw { std::uint32_t caster, draw; bool cutout; };
    std::vector<CasterDraw> casterDraws;
    id<MTLComputePipelineState> posePipeline;
    id<MTL4ArgumentTable> poseTable;
    id<MTLBuffer> clipPoints, clipVertices, clipTangents;
    std::size_t clipFloats = 0, clipVertexCount = 0, clipTangentCount = 0;
    std::unordered_map<std::uint32_t, DK2MTextureMapsCommand> textureMaps;  // DK2M_COMMAND_TEXTURE_MAPS, by the texture drawn
    std::unordered_map<std::uint32_t, Clip> clips;
    std::vector<id<MTLBuffer>> retiredBuffers[kFramesInFlight];
    std::vector<id<MTLBuffer>> outgrown;  // replaced this frame

    // Room for `bytes` more in a clips' buffer holding `used`: a larger one with the old contents when it is full.
    bool grow(id<MTLBuffer> __strong& buffer, std::size_t used, std::size_t bytes) {
        if (buffer != nil && used + bytes <= buffer.length) return true;
        const std::size_t length = std::max<std::size_t>((used + bytes) * 2, 4u << 20);
        id<MTLBuffer> larger = [device newBufferWithLength:length options:MTLResourceStorageModeShared];
        if (larger == nil) return false;
        if (buffer != nil) {
            std::memcpy(larger.contents, buffer.contents, used);
            outgrown.push_back(buffer);
        }
        [resources addAllocation:larger];
        buffer = larger;
        return true;
    }
    // A clip from its command (checked by the caller: the payload is all there).
    bool registerClip(const DK2MClipRegisterCommand& r, const std::uint8_t* payload) {
        const std::size_t floats = std::size_t(r.frame_count) * r.point_count * 3 + (r.joint_count != 0 ? std::size_t(r.point_count) * 8 : 0);
        const bool tangents = r.tangent_count == r.vertex_count && r.vertex_count != 0;
        if (!grow(clipPoints, clipFloats * sizeof(float), floats * sizeof(float)) ||
            !grow(clipVertices, clipVertexCount * sizeof(DK2MClipVertex), std::size_t(r.vertex_count) * sizeof(DK2MClipVertex)) ||
            !grow(clipTangents, clipTangentCount * 16, tangents ? std::size_t(r.vertex_count) * 16 : 16))
            return false;
        Clip clip;
        clip.joints = r.joint_count;
        clip.pointsAt = std::uint32_t(clipFloats);
        clip.pointCount = r.point_count;
        clip.frameCount = r.frame_count;
        clip.verticesAt = std::uint32_t(clipVertexCount);
        clip.vertexCount = r.vertex_count;
        std::memcpy(static_cast<std::uint8_t*>(clipPoints.contents) + clipFloats * sizeof(float), payload, floats * sizeof(float));
        for (std::size_t i = 0; r.joint_count != 0 && i < std::size_t(r.point_count) * 8; ++i) {  // a joint the skin has; a weight that is a number
            float& f = static_cast<float*>(clipPoints.contents)[clipFloats + std::size_t(r.point_count) * 3 + i];
            f = i % 8 < 4 ? (f >= 0.0f && f < float(r.joint_count) ? std::floor(f) : 0.0f) : (f >= 0.0f && f <= 1.0f ? f : 0.0f);
        }
        payload += floats * sizeof(float);
        // A vertex names its point: one out of the clip's would read another clip's.
        auto* vertices = static_cast<DK2MClipVertex*>(clipVertices.contents) + clipVertexCount;
        std::memcpy(vertices, payload, std::size_t(r.vertex_count) * sizeof(DK2MClipVertex));
        for (std::uint32_t v = 0; v < r.vertex_count; ++v)
            if (vertices[v].point >= r.point_count) vertices[v].point = 0;
        payload += std::size_t(r.vertex_count) * sizeof(DK2MClipVertex);
        clip.indices.resize(r.index_count);
        std::memcpy(clip.indices.data(), payload, std::size_t(r.index_count) * 2);
        payload += align(std::size_t(r.index_count) * 2, 4);
        if (tangents) {  // after the indices (FrameProtocol.h v25)
            std::memcpy(static_cast<std::uint8_t*>(clipTangents.contents) + clipTangentCount * 16, payload, std::size_t(r.vertex_count) * 16);
            clip.tangentsAt = std::uint32_t(clipTangentCount) + 1;
            clipTangentCount += r.vertex_count;
        }
        clipFloats += floats;
        clipVertexCount += r.vertex_count;
        clips[r.clip_id] = std::move(clip);
        return true;
    }
    // The models' lighting (HostOptions::modelLighting): the player's, else full where the GPU traces rays (Apple 9
    // on: M3, A17 Pro and later), light on the Apple GPUs before (measured on an M1 iPad, 50 models in view: full
    // missed 60 fps once warm, light and off held it).
    int autoModelLevel = 2;
    int modelLevel() const { return options.modelLighting >= 0 ? std::min(options.modelLighting, 2) : autoModelLevel; }
    // Whether a draw of this texture and these flags is a model lit per pixel (modelFragment).
    bool modelDraw(std::uint32_t texture, std::uint32_t flags) const {
        return modelLevel() > 0 && (flags & DK2M_DRAW_MESH_LIT) && textureMaps.count(texture) != 0 &&
               !(flags & (DK2M_DRAW_MESH_LIQUID_WATER | DK2M_DRAW_MESH_LIQUID_LAVA | DK2M_DRAW_MESH_ADDITIVE | DK2M_DRAW_MESH_SOFT_PARTICLE));
    }
    // The clip a DRAW_CLIP draws, when the command stays inside it; else null (the draw is left out).
    const Clip* clipOf(const DK2MDrawClipCommand& d) const {
        const auto it = clips.find(d.clip_id);
        if (it == clips.end()) return nullptr;
        const Clip& c = it->second;
        if (d.vertex_count == 0 || d.index_count == 0 || d.vertex_count > c.vertexCount || d.first_vertex > c.vertexCount - d.vertex_count ||
            d.index_count > c.indices.size() || d.first_index > c.indices.size() - d.index_count || d.frame_a >= c.frameCount ||
            d.frame_b >= c.frameCount || (c.joints != 0) != (d.bone_count != 0) || d.bone_count < c.joints ||
            (d.header.size < sizeof d + std::uint64_t(d.bone_count) * 48 && d.header.size != sizeof d))  // its matrices, or the last ones brought
            return nullptr;
        return &c;
    }

    std::vector<const std::uint8_t*> meshCommands, uiCommands;
    std::vector<Draw> draws;
    std::vector<std::uint32_t> sorted;
    std::vector<ShadowDraw> shadowDraws;
    std::vector<std::uint32_t> casterScratch;                            // a draw's caster indices, checked before they are taken
    std::vector<std::uint32_t> cutIndices[ShadowFrame::kCutTextures];    // the casting triangles of each cut-out texture
    id<MTLTexture> cutTextures[ShadowFrame::kCutTextures];
    std::uint32_t cutCount = 0;

    id<MTLTexture> texture(std::uint32_t wireId) const {
        if (wireId == DK2M_SHADOW_MASK_TEXTURE && maskAtlas != nil) return maskAtlas;
        id<MTLTexture> found = wireId != 0 ? textures->find(wireId) : nil;
        return found != nil ? found : white;
    }

    // The GPU has finished the first `frames` frames.
    bool finished(std::uint64_t frames) const { return frames == 0 || [completed waitUntilSignaledValue:frames timeoutMS:1000]; }

    // What the passes draw into, for a target of this size.
    bool targets(NSUInteger width, NSUInteger height) {
        if (!retarget && depth != nil && depth.width == width && depth.height == height) return true;
        if (!finished(frame)) return false;  // frames in flight draw into the last ones
        retarget = false;
        for (id<MTLTexture> old : {scene, bloom[0], bloom[1]})
            if (old != nil) [resources removeAllocation:old];
        const NSUInteger samples = NSUInteger(options.sampleCount);
        MTLStorageMode transient = MTLStorageModePrivate;
#if !TARGET_OS_SIMULATOR
        transient = MTLStorageModeMemoryless;  // resolved or dropped when the pass ends
#endif
        depth = newTarget(device, MTLPixelFormatDepth32Float, width, height, MTLTextureUsageRenderTarget, transient, samples);
        multisample = samples > 1 ? newTarget(device, kColorFormat, width, height, MTLTextureUsageRenderTarget, transient, samples) : nil;
        scene = bloom[0] = bloom[1] = nil;
        if (options.bloom) {
            const MTLTextureUsage drawnAndRead = MTLTextureUsageRenderTarget | MTLTextureUsageShaderRead;
            scene = newTarget(device, kColorFormat, width, height, drawnAndRead);
            for (id<MTLTexture> __strong& half : bloom)
                half = newTarget(device, kColorFormat, std::max<NSUInteger>(1, width / 2), std::max<NSUInteger>(1, height / 2), drawnAndRead);
            for (id<MTLTexture> made : {scene, bloom[0], bloom[1]}) {
                if (made == nil) return false;
                [resources addAllocation:made];
            }
        }
        if (shadows && !shadows->resize(width, height)) shadows.reset();
        return depth != nil && (samples == 1 || multisample != nil);
    }

    void encodeBloom(id<MTLTexture> target) {
        const struct { id<MTLTexture> source, into; } steps[4] = {{scene, bloom[0]}, {bloom[0], bloom[1]}, {bloom[1], bloom[0]}, {scene, target}};
        [bloomTable setTexture:bloom[0].gpuResourceID atIndex:1];  // the composite's second input
        for (int i = 0; i < 4; ++i) {
            [bloomTable setTexture:steps[i].source.gpuResourceID atIndex:0];
            MTL4RenderPassDescriptor* pass = [[MTL4RenderPassDescriptor alloc] init];
            pass.colorAttachments[0].texture = steps[i].into;
            pass.colorAttachments[0].loadAction = MTLLoadActionDontCare;
            pass.colorAttachments[0].storeAction = MTLStoreActionStore;
            id<MTL4RenderCommandEncoder> encoder = [commandBuffer renderCommandEncoderWithDescriptor:pass];
            waitFor(encoder, MTLStageFragment, MTLStageFragment);  // the pass before drew the source
            [encoder setRenderPipelineState:bloomPipelines[i]];
            [encoder setArgumentTable:bloomTable atStages:MTLRenderStageFragment];
            [encoder drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:3];
            [encoder endEncoding];
        }
    }

    // The interface, in command order: each batch's vertices and indices
    // copied into the frame's buffer from `at` on, clipped to its rectangle.
    void encodeUi(id<MTLTexture> target, id<MTLBuffer> buffer, std::size_t at, float width, float height) {
        MTL4RenderPassDescriptor* pass = [[MTL4RenderPassDescriptor alloc] init];
        pass.colorAttachments[0].texture = target;
        pass.colorAttachments[0].loadAction = MTLLoadActionLoad;
        pass.colorAttachments[0].storeAction = MTLStoreActionStore;
        id<MTL4RenderCommandEncoder> encoder = [commandBuffer renderCommandEncoderWithDescriptor:pass];
        waitFor(encoder, MTLStageFragment, MTLStageFragment);  // the image so far
        std::uint8_t* const base = static_cast<std::uint8_t*>(buffer.contents);
        const MTLGPUAddress gpu = buffer.gpuAddress;
        const float frameSize[2] = {width, height};
        const float sx = float(target.width) / width, sy = float(target.height) / height;
        std::memcpy(base + at, frameSize, sizeof frameSize);
        [uiTable setAddress:gpu + at atIndex:1];
        at += 16;
        [encoder setRenderPipelineState:uiPipeline];
        [encoder setArgumentTable:uiTable atStages:MTLRenderStageVertex | MTLRenderStageFragment];
        for (const std::uint8_t* p : uiCommands) {
            const auto d = load<DK2MDrawUiCommand>(p);
            MTLScissorRect scissor{0, 0, target.width, target.height};
            if (d.clip_w != 0 && d.clip_h != 0) {  // in frame pixels
                const NSUInteger x = std::min<NSUInteger>(NSUInteger(d.clip_x * sx), target.width);
                const NSUInteger y = std::min<NSUInteger>(NSUInteger(d.clip_y * sy), target.height);
                scissor = {x, y, std::min<NSUInteger>(NSUInteger(d.clip_w * sx + 0.5f), target.width - x),
                           std::min<NSUInteger>(NSUInteger(d.clip_h * sy + 0.5f), target.height - y)};
                if (scissor.width == 0 || scissor.height == 0) continue;
            }
            const std::size_t vertices = std::size_t(d.vertex_count) * sizeof(DK2MUiVertex), indices = std::size_t(d.index_count) * 2;
            const std::size_t indexAt = at + align(vertices, 4);
            std::memcpy(base + at, p + sizeof d, vertices);
            std::memcpy(base + indexAt, p + sizeof d + vertices, indices);
            [uiTable setAddress:gpu + at atIndex:0];
            [uiTable setTexture:texture(d.texture_id).gpuResourceID atIndex:0];
            [encoder setScissorRect:scissor];
            [encoder drawIndexedPrimitives:MTLPrimitiveTypeTriangle
                                indexCount:d.index_count
                                 indexType:MTLIndexTypeUInt16
                               indexBuffer:gpu + indexAt
                         indexBufferLength:indices];
            at = indexAt + align(indices, 4);
        }
        [encoder endEncoding];
    }
};

HostCore::HostCore() : impl_(new Impl) {}

HostCore::~HostCore() { impl_->finished(impl_->frame); }  // the GPU still reads what goes away here

std::unique_ptr<HostCore> HostCore::create(void* caMetalLayer, const HostOptions& options, std::string& error) {
    @autoreleasepool {
        std::unique_ptr<HostCore> core(new HostCore);
        Impl& m = *core->impl_;
        m.options = options;
        m.layer = (__bridge CAMetalLayer*)caMetalLayer;
        m.device = m.layer.device ?: MTLCreateSystemDefaultDevice();
        if (m.device == nil || ![m.device supportsFamily:MTLGPUFamilyMetal4]) { error = "this device has no Metal 4"; return nullptr; }
        m.autoModelLevel = [m.device supportsFamily:MTLGPUFamilyApple9] ? 2 : 1;
        std::fprintf(stderr, "NATIVE_HOST model lighting %s\n", m.modelLevel() == 2 ? "full" : m.modelLevel() == 1 ? "light" : "off");
        NSError* failure = nil;
        m.queue = [m.device newMTL4CommandQueue];
        m.commandBuffer = [m.device newCommandBuffer];
        m.completed = [m.device newSharedEvent];
        m.resources = [m.device newResidencySetWithDescriptor:[[MTLResidencySetDescriptor alloc] init] error:&failure];
        for (id<MTL4CommandAllocator> __strong& allocator : m.allocators) allocator = [m.device newCommandAllocator];
        if (m.queue == nil || m.commandBuffer == nil || m.completed == nil || m.resources == nil || m.allocators[kFramesInFlight - 1] == nil) {
            error = "Metal 4 command queue";
            return nullptr;
        }
        [m.queue addResidencySet:m.resources];
        if (m.layer != nil) {
            m.layer.device = m.device;
            m.layer.pixelFormat = kColorFormat;
#if TARGET_OS_OSX
            m.layer.displaySyncEnabled = options.vsync;
#endif
            [m.queue addResidencySet:m.layer.residencySet];  // its drawables
        }
        if (![m.device supportsTextureSampleCount:NSUInteger(std::max(options.sampleCount, 1))]) m.options.sampleCount = 1;
        m.options.sampleCount = std::max(m.options.sampleCount, 1);

        id<MTL4Compiler> compiler = [m.device newCompilerWithDescriptor:[[MTL4CompilerDescriptor alloc] init] error:&failure];
        id<MTLLibrary> library = compiler != nil ? newShaderLibrary(compiler, kShaderSource, &failure) : nil;
        if (library == nil) { error = std::string("shaders: ") + failure.localizedDescription.UTF8String; return nullptr; }
        enum Blend { Opaque, Alpha, Additive };
        // `relief` (the mesh shaders' function constant 0): a pipeline with the relief's per-pixel lights
        // compiled in; the others carry none of it (Apple: function constants over runtime branches).
        // `cutout` (constant 1): a model's fragment function with its alpha test compiled in, for its blended pipeline only - a
        // fragment function that may discard keeps the GPU from hiding the surfaces behind (Apple's hidden surface removal),
        // and a model's layers (hair, spines, wings) would all be lit.
        const auto pipeline = [&](NSString* vertex, NSString* fragment, NSUInteger samples, Blend blend, int relief = -1, int cutout = -1) {
            MTL4RenderPipelineDescriptor* d = [[MTL4RenderPipelineDescriptor alloc] init];
            d.vertexFunctionDescriptor = relief < 0 ? shaderFunction(library, vertex) : specializedFunction(library, vertex, relief == 1);
            d.fragmentFunctionDescriptor = cutout >= 0 ? specializedFunction(library, fragment, cutout == 1, 1)
                                           : relief < 0 ? shaderFunction(library, fragment) : specializedFunction(library, fragment, relief == 1);
            d.rasterSampleCount = samples;
            MTL4RenderPipelineColorAttachmentDescriptor* color = d.colorAttachments[0];
            color.pixelFormat = kColorFormat;
            if (blend != Opaque) {
                color.blendingState = MTL4BlendStateEnabled;
                color.sourceRGBBlendFactor = blend == Alpha ? MTLBlendFactorSourceAlpha : MTLBlendFactorOne;
                color.destinationRGBBlendFactor = color.destinationAlphaBlendFactor =
                    blend == Alpha ? MTLBlendFactorOneMinusSourceAlpha : MTLBlendFactorOne;
                color.sourceAlphaBlendFactor = MTLBlendFactorOne;
            }
            return [compiler newRenderPipelineStateWithDescriptor:d compilerTaskOptions:nil error:&failure];
        };
        const NSUInteger samples = NSUInteger(m.options.sampleCount);
        bool built = true;
        for (int i = 0; i < 4; ++i)
            built = (m.meshPipelines[i] = pipeline(@"meshVertex", @"meshFragment", samples, Blend(i % 3), i == 3 ? 1 : 0)) != nil && built;
        for (int i = 4; i < 6; ++i) built = (m.meshPipelines[i] = pipeline(@"modelVertex", @"modelFragment", samples, Blend(i - 4), -1, i - 4)) != nil && built;
        built = (m.uiPipeline = pipeline(@"uiVertex", @"uiFragment", 1, Alpha)) != nil && built;
        NSString* const bloomFragments[4] = {@"bloomThreshold", @"bloomBlurHorizontal", @"bloomBlurVertical", @"bloomComposite"};
        for (int i = 0; i < 4; ++i) built = (m.bloomPipelines[i] = pipeline(@"screenVertex", bloomFragments[i], 1, Opaque)) != nil && built;
        {
            MTL4ComputePipelineDescriptor* pose = [[MTL4ComputePipelineDescriptor alloc] init];
            pose.computeFunctionDescriptor = shaderFunction(library, @"poseClips");
            built = (m.posePipeline = [compiler newComputePipelineStateWithDescriptor:pose compilerTaskOptions:nil error:&failure]) != nil && built;
        }
        built = (m.maskPipeline = pipeline(@"maskVertex", @"maskFragment", kMaskSamples, Opaque)) != nil && built;
        if (!built) { error = std::string("pipelines: ") + failure.localizedDescription.UTF8String; return nullptr; }

        for (int i = 0; i < 3; ++i) {
            MTLDepthStencilDescriptor* d = [[MTLDepthStencilDescriptor alloc] init];
            d.depthCompareFunction = i == 0 ? MTLCompareFunctionAlways : MTLCompareFunctionLessEqual;
            d.depthWriteEnabled = i == 2;
            m.depthStates[i] = [m.device newDepthStencilStateWithDescriptor:d];
        }
        MTLSamplerDescriptor* s = [[MTLSamplerDescriptor alloc] init];
        s.supportArgumentBuffers = YES;  // bound through an argument table
        s.minFilter = s.magFilter = MTLSamplerMinMagFilterLinear;
        s.sAddressMode = s.tAddressMode = MTLSamplerAddressModeClampToEdge;
        m.clampSampler = [m.device newSamplerStateWithDescriptor:s];
        s.sAddressMode = s.tAddressMode = MTLSamplerAddressModeRepeat;
        s.mipFilter = MTLSamplerMipFilterLinear;
        s.maxAnisotropy = 8;
        m.sampler = [m.device newSamplerStateWithDescriptor:s];
        m.worldTable = newArgumentTable(m.device, 7, 5, 1);  // textures: the draw's, the liquids' shore map, its relief (or normal) map, a model's surface map, the map of solid blocks
        m.uiTable = newArgumentTable(m.device, 2, 1, 1);
        m.bloomTable = newArgumentTable(m.device, 0, 2, 1);
        m.poseTable = newArgumentTable(m.device, 9, 0, 0);
        m.maskTable = newArgumentTable(m.device, 2, 1, 1);
        const NSUInteger atlas = kMaskCell * DK2M_SHADOW_MASK_CELLS;
        m.maskAtlas = newTarget(m.device, kColorFormat, atlas, atlas, MTLTextureUsageRenderTarget | MTLTextureUsageShaderRead);
        m.maskSamples = newTarget(m.device, kColorFormat, atlas, atlas, MTLTextureUsageRenderTarget, MTLStorageModePrivate, kMaskSamples);
        MTLTextureDescriptor* w = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:kColorFormat width:1 height:1 mipmapped:NO];
        m.white = [m.device newTextureWithDescriptor:w];
        if (m.maskTable == nil || m.maskAtlas == nil || m.maskSamples == nil || m.poseTable == nil || m.worldTable == nil || m.uiTable == nil || m.bloomTable == nil || m.sampler == nil || m.clampSampler == nil || m.white == nil) {
            error = "Metal 4 argument tables";
            return nullptr;
        }
        [m.worldTable setSamplerState:m.sampler.gpuResourceID atIndex:0];
        [m.uiTable setSamplerState:m.clampSampler.gpuResourceID atIndex:0];
        [m.bloomTable setSamplerState:m.clampSampler.gpuResourceID atIndex:0];
        const std::uint32_t whitePixel = 0xFFFFFFFFu;
        [m.white replaceRegion:MTLRegionMake2D(0, 0, 1, 1) mipmapLevel:0 withBytes:&whitePixel bytesPerRow:4];
        [m.resources addAllocation:m.white];
        [m.resources addAllocation:m.maskAtlas];
        [m.maskTable setSamplerState:m.sampler.gpuResourceID atIndex:0];

        {
            std::vector<std::string> packs = options.modTextures;  // the last mod's first, the player's pack last
            std::reverse(packs.begin(), packs.end());
            if (!options.resourcePack.empty()) packs.push_back(options.resourcePack);
            m.textures = std::make_unique<Textures>(m.device, std::move(packs));
            m.textures->setRelief(options.relief);
        }
        m.governor.budgetMs = options.rtBudgetMs;
        m.compiler = compiler;
        m.library = library;
        m.rtOn = options.rtShadows;
        if (options.rtShadows)  // null where the device cannot trace: the game's own shadows stay
            m.shadows = Shadows::create(m.device, compiler, shaderFunction(library, @"screenVertex"), kShadowShaderSource, m.resources,
                                        kFramesInFlight);
        return core;
    }
}

void HostCore::resize(std::uint32_t pixelsW, std::uint32_t pixelsH) {
    Impl& m = *impl_;
    const auto scaled = [&](std::uint32_t n) { return std::max(1u, std::uint32_t(float(n) * m.options.renderScale + 0.5f)); };
    if (scaled(pixelsW) == m.pixelsW && scaled(pixelsH) == m.pixelsH) return;
    m.pixelsW = scaled(pixelsW);
    m.pixelsH = scaled(pixelsH);
    m.layer.drawableSize = CGSizeMake(m.pixelsW, m.pixelsH);
}

bool HostCore::posesClips() const { return true; }
bool HostCore::posesSkins() const { return true; }
bool HostCore::drawsShadowMasks() const { return true; }
bool HostCore::tracesShadows() const { return impl_->rtOn && impl_->shadows != nullptr && impl_->governor.allowed(); }
bool HostCore::shadowsWalls() const { return impl_->options.wallShadows && !tracesShadows(); }

// Off: the layer presents at once instead of at the display's refresh (macOS; iPadOS has no such
// switch). The Mac shell's display link still paces its frames, so this mostly lowers latency.
bool HostCore::vsync() const { return impl_->options.vsync; }
std::string HostCore::lostReason() const { return {}; }  // Metal: a lost device ends in the command buffer's error
void HostCore::setVsync(bool on) {
    Impl& m = *impl_;
    m.options.vsync = on;
#if TARGET_OS_OSX
    if (m.layer != nil) m.layer.displaySyncEnabled = on;
#endif
}

void HostCore::setBloom(bool on) {
    Impl& m = *impl_;
    if (m.options.bloom == on) return;
    m.options.bloom = on;
    m.retarget = true;
}

void HostCore::setRtShadows(bool on) {
    Impl& m = *impl_;
    m.rtOn = on;
    if (on && m.shadows == nullptr && m.compiler != nil && m.library != nil) {  // first wanted now: made, sized at the next frame
        m.shadows = Shadows::create(m.device, m.compiler, shaderFunction(m.library, @"screenVertex"), kShadowShaderSource, m.resources,
                                    kFramesInFlight);
        m.retarget = true;
    }
}

void HostCore::setWallShadows(bool on) { impl_->options.wallShadows = on; }
void HostCore::setRtStrength(float strength) { impl_->options.rtStrength = strength; }
void HostCore::setRtLights(int lights) { impl_->options.rtLights = std::clamp(lights, 1, 8); }
void HostCore::setModelLighting(int level) { impl_->options.modelLighting = level; }
void HostCore::setRelief(const dk2::render::ReliefConfig& relief) {
    Impl& m = *impl_;
    m.options.relief = relief;
    if (m.textures) m.textures->setRelief(relief);
}

void HostCore::setRenderScale(float scale) {
    Impl& m = *impl_;
    m.options.renderScale = std::clamp(scale, 0.25f, 2.0f);
    m.pixelsW = m.pixelsH = 0;  // resize() sizes the layer again
}

bool HostCore::submit(const DK2MClearCommand& clearIn, const DK2MCameraSetCommand& cameraIn, const std::uint8_t* bytes, std::size_t size,
                      std::uint32_t commands, std::uint32_t width, std::uint32_t height, const char* capturePath) {
    Impl& m = *impl_;
    ++m.fixedFrames;  // every frame handed over, drawn or not (DK2_FIXED_FRAME_MS: the game's clock counts them all too)
    @autoreleasepool {
        // The walk: what a command needs of the frame's buffer; textures at once.
        DK2MClearCommand clear = clearIn;
        DK2MCameraSetCommand cameraSet = cameraIn;
        DK2MLiquidShoreCommand shore{};
        DK2MWallMapCommand wallMap{};
        const std::uint8_t* lights = nullptr;
        std::uint32_t lightCount = 0;
        std::size_t vertexBytes = 0, indexBytes = 0, uiBytes = 0, opaqueIndices = 0, posedVertices = 0, poseCount = 0, boneFloats = 0;
    std::uint32_t bonesBrought = 0;  // how many matrices the last skinned draw that brought any had
        // An inline draw into the frame: the stream's own, or a kept one's bytes (they stay put until the frame is built).
        const auto takeInline = [&](const std::uint8_t* p, std::size_t size, Impl::KeptDraw* kept = nullptr) {
            const auto d = load<DK2MDrawMeshInlineCommand>(p);
            const std::uint64_t vertices = std::uint64_t(d.vertex_count) * sizeof(DK2MMeshVertex);
            const std::uint64_t indices = align(std::uint64_t(d.index_count) * 2, 4);
            if (d.vertex_count == 0 || d.index_count == 0 || sizeof d + vertices + indices > size) return;
            m.meshCommands.push_back(p);
            m.meshKept.push_back(kept);
            if (kept == nullptr) {  // (a kept draw has its place already)
                vertexBytes += vertices;
                indexBytes += indices;
            }
            if ((d.flags & (DK2M_DRAW_MESH_ALPHA_BLEND | DK2M_DRAW_MESH_ADDITIVE)) == 0 || (d.flags & DK2M_DRAW_MESH_ALPHA_TEST) != 0)
                opaqueIndices += d.index_count;  // what may cast: the solid draws and the ones with cut-outs
        };
        m.meshCommands.clear();
        m.meshKept.clear();
        m.maskCommands.clear();
        m.uiCommands.clear();
        m.textures->beginFrame();
        std::size_t offset = 0;
        for (std::uint32_t c = 0; c < commands; ++c) {
            if (size - offset < sizeof(DK2MCommandHeader)) return false;
            const DK2MCommandHeader header = load<DK2MCommandHeader>(bytes + offset);
            if (header.size < sizeof header || header.size > size - offset) return false;
            const std::uint8_t* p = bytes + offset;
            offset += header.size;
            if (header.type == DK2M_COMMAND_CLEAR && header.size == sizeof clear) {
                clear = load<DK2MClearCommand>(p);
            } else if (header.type == DK2M_COMMAND_CAMERA_SET && header.size == sizeof cameraSet) {
                cameraSet = load<DK2MCameraSetCommand>(p);
            } else if (header.type == DK2M_COMMAND_TEXTURE_UPDATE && header.size >= sizeof(DK2MTextureUpdateCommand)) {
                const auto u = load<DK2MTextureUpdateCommand>(p);
                if (u.texture_id != 0 && u.width != 0 && u.height != 0 && u.row_pitch >= std::uint64_t(u.width) * 4 &&
                    u.data_size >= std::uint64_t(u.row_pitch) * u.height && sizeof u + std::uint64_t(u.data_size) <= header.size)
                    m.textures->upload(u, p + sizeof u);
            } else if (header.type == DK2M_COMMAND_PAGE_ATLAS_MAP && header.size == sizeof header + sizeof(DK2MPageAtlasMapCommand)) {
                m.textures->name(load<DK2MPageAtlasMapCommand>(p + sizeof header));
            } else if (header.type == DK2M_COMMAND_LIGHTS_SET && header.size >= sizeof(DK2MLightsSetCommand)) {
                const auto l = load<DK2MLightsSetCommand>(p);
                if (sizeof l + sizeof(LightsHeader::lut) + std::uint64_t(l.light_count) * sizeof(DK2MLight) <= header.size) {
                    lights = p;
                    lightCount = l.light_count;
                }
            } else if (header.type == DK2M_COMMAND_LIQUID_SHORE && header.size == sizeof shore) {
                shore = load<DK2MLiquidShoreCommand>(p);
            } else if (header.type == DK2M_COMMAND_WALL_MAP && header.size == sizeof wallMap) {
                wallMap = load<DK2MWallMapCommand>(p);
            } else if (header.type == DK2M_COMMAND_DRAW_MESH_INLINE && header.size >= sizeof(DK2MDrawMeshInlineCommand)) {
                takeInline(p, header.size);
            } else if (header.type == DK2M_COMMAND_KEEP && header.size >= sizeof(DK2MKeptCommand)) {
                // Kept from frame to frame (FrameProtocol.h): the draws as they came, drawn when a DRAW_KEPT
                // names them; each takes its place in the buffers when it is first drawn (Impl::KeptDraw).
                const auto k = load<DK2MKeptCommand>(p);
                std::size_t at = sizeof k;
                for (std::uint32_t i = 0; i < k.count && header.size - at >= sizeof(DK2MDrawMeshInlineCommand); ++i) {
                    const auto d = load<DK2MDrawMeshInlineCommand>(p + at);
                    if (d.header.type != DK2M_COMMAND_DRAW_MESH_INLINE || d.header.size < sizeof d || d.header.size > header.size - at) break;
                    const std::uint64_t vertices = std::uint64_t(d.vertex_count) * sizeof(DK2MMeshVertex);
                    const bool whole = d.vertex_count != 0 && d.index_count != 0 && sizeof d + vertices + align(std::uint64_t(d.index_count) * 2, 4) <= d.header.size;
                    const auto found = m.kept.find(k.first_id + i);
                    if (!whole) {  // nothing to draw: as if dropped
                        if (found != m.kept.end()) m.dropKept(found);
                    } else {
                        Impl::KeptDraw& draw = found != m.kept.end() ? found->second : m.kept[k.first_id + i];
                        if (found == m.kept.end()) {
                            if (((k.first_id + i) & 0x7FFFFFFFu) < (1u << 22)) m.keptSlotOf(k.first_id + i) = &draw;
                            if (!m.keptSpareSlots.empty()) { draw.slot = m.keptSpareSlots.back(); m.keptSpareSlots.pop_back(); }
                            else draw.slot = m.keptSlots++;
                        }
                        draw.bytes.assign(p + at, p + at + d.header.size);
                        if (draw.placed && (d.vertex_count > draw.vertexRoom || align(d.index_count, 2) > draw.indexRoom)) {
                            m.keptWaste += draw.vertexRoom;  // a bigger one: a new place when it is drawn
                            draw.placed = false;
                        }
                        ++draw.geometry;
                        ++draw.lighting;
                        ++m.keptGeometryChanges;
                        draw.indexCount = d.index_count;
                        draw.opaque = (d.flags & (DK2M_DRAW_MESH_ALPHA_BLEND | DK2M_DRAW_MESH_ADDITIVE)) == 0 || (d.flags & DK2M_DRAW_MESH_ALPHA_TEST) != 0;
                        double sum[3] = {0, 0, 0};
                        for (std::uint32_t v = 0; v < d.vertex_count; ++v) {
                            const auto xyz = load<std::array<float, 3>>(p + at + sizeof d + std::size_t(v) * sizeof(DK2MMeshVertex));
                            for (int c = 0; c < 3; ++c) sum[c] += xyz[c];
                        }
                        for (int c = 0; c < 3; ++c) draw.centre[c] = float(sum[c] / d.vertex_count);
                    }
                    at += d.header.size;
                }
            } else if (header.type == DK2M_COMMAND_KEPT_LIGHTS && header.size >= sizeof(DK2MKeptLightsCommand)) {
                const auto l = load<DK2MKeptLightsCommand>(p);
                if (const auto it = m.kept.find(l.id); it != m.kept.end()) {
                    auto d = load<DK2MDrawMeshInlineCommand>(it->second.bytes.data());
                    d.flags = l.flags;
                    d.ambient_r = l.ambient_r, d.ambient_g = l.ambient_g, d.ambient_b = l.ambient_b;
                    d.light_count = l.light_count;
                    std::memcpy(d.light_indices, l.light_indices, sizeof d.light_indices);
                    std::memcpy(it->second.bytes.data(), &d, sizeof d);
                    ++it->second.lighting;
                    it->second.opaque = (d.flags & (DK2M_DRAW_MESH_ALPHA_BLEND | DK2M_DRAW_MESH_ADDITIVE)) == 0 || (d.flags & DK2M_DRAW_MESH_ALPHA_TEST) != 0;
                }
            } else if (header.type == DK2M_COMMAND_DROP_KEPT && header.size >= sizeof(DK2MKeptCommand)) {
                const auto k = load<DK2MKeptCommand>(p);
                if (k.count == DK2M_KEPT_ALL) {  // every one: their places are free again
                    for (Impl::KeptDraw*& drawn : m.meshKept)
                        if (drawn != nullptr) drawn = &m.gone;
                    m.kept.clear();
                    m.keptById[0].clear();
                    m.keptById[1].clear();
                    m.keptSpareSlots.clear();
                    m.keptSlots = m.keptVertices = m.keptIndices = m.keptWaste = 0;
                    continue;
                }
                for (std::uint32_t i = 0; i < k.count; ++i)
                    if (const auto it = m.kept.find(k.first_id + i); it != m.kept.end()) m.dropKept(it);
            } else if (header.type == DK2M_COMMAND_DRAW_KEPT && header.size >= sizeof(DK2MKeptCommand)) {
                const auto k = load<DK2MKeptCommand>(p);
                for (std::uint32_t i = 0; i < k.count; ++i)
                    if (Impl::KeptDraw* const draw = m.keptAt(k.first_id + i); draw != nullptr) {  // (whole: looked at when it was kept)
                        m.meshCommands.push_back(draw->bytes.data());
                        m.meshKept.push_back(draw);
                        if (draw->opaque) opaqueIndices += draw->indexCount;
                    }
            } else if (header.type == DK2M_COMMAND_TEXTURE_MAPS && header.size >= sizeof(DK2MTextureMapsCommand)) {
                const auto t = load<DK2MTextureMapsCommand>(p);
                if (t.texture_id != 0) m.textureMaps[t.texture_id] = t;
            } else if (header.type == DK2M_COMMAND_CLIP_REGISTER && header.size >= sizeof(DK2MClipRegisterCommand)) {
                const auto r = load<DK2MClipRegisterCommand>(p);
                const std::uint64_t payload = std::uint64_t(r.frame_count) * r.point_count * 12 + std::uint64_t(r.vertex_count) * sizeof(DK2MClipVertex) +
                                              align(std::uint64_t(r.index_count) * 2, 4) + (r.joint_count != 0 ? std::uint64_t(r.point_count) * 32 : 0) +
                                              (r.tangent_count == r.vertex_count ? std::uint64_t(r.tangent_count) * 16 : 0);
                if (r.clip_id != 0 && r.joint_count <= 256 && (r.joint_count == 0 || r.frame_count == 1) && r.point_count != 0 && r.frame_count != 0 && r.point_count <= 0xFFFFu && r.frame_count <= 0xFFFFu &&
                    r.vertex_count <= (1u << 20) && r.index_count <= (1u << 22) && sizeof r + payload <= header.size)
                    m.registerClip(r, p + sizeof r);
            } else if (header.type == DK2M_COMMAND_SHADOW_MASK && header.size >= sizeof(DK2MShadowMaskCommand)) {
                const auto s = load<DK2MShadowMaskCommand>(p);
                if (s.mask < DK2M_SHADOW_MASK_CELLS * DK2M_SHADOW_MASK_CELLS && s.radius > 0.0f) m.maskCommands.push_back(p);
            } else if (header.type == DK2M_COMMAND_DRAW_CLIP && header.size >= sizeof(DK2MDrawClipCommand)) {
                const auto d = load<DK2MDrawClipCommand>(p);
                if (m.clipOf(d) == nullptr) { bonesBrought = 0; continue; }  // registered with the frame that first draws it: an unknown clip is a broken stream's
                const bool brings = d.bone_count != 0 && d.header.size > sizeof d;
                if (brings) bonesBrought = d.bone_count;
                else if (d.bone_count > bonesBrought) continue;  // a skin's surface with no matrices before it
                m.meshCommands.push_back(p);
                m.meshKept.push_back(nullptr);
                posedVertices += d.vertex_count;
                if (brings) boneFloats += std::size_t(d.bone_count) * 12;
                ++poseCount;
                indexBytes += align(std::uint64_t(d.index_count) * 2, 4);
                if ((d.flags & (DK2M_DRAW_MESH_ALPHA_BLEND | DK2M_DRAW_MESH_ADDITIVE)) == 0 || (d.flags & DK2M_DRAW_MESH_ALPHA_TEST) != 0)
                    opaqueIndices += d.index_count;
            } else if (header.type == DK2M_COMMAND_DRAW_UI && header.size >= sizeof(DK2MDrawUiCommand)) {
                const auto d = load<DK2MDrawUiCommand>(p);
                const std::uint64_t vertices = std::uint64_t(d.vertex_count) * sizeof(DK2MUiVertex);
                const std::uint64_t indices = std::uint64_t(d.index_count) * 2;
                if (d.index_count == 0 || sizeof d + vertices + indices > header.size) continue;
                m.uiCommands.push_back(p);
                uiBytes += align(vertices, 4) + align(indices, 4);
            }
        }
        m.textures->endFrame();
        if (offset != size) return false;

        // Where the frame goes: the layer's next drawable, or a texture of
        // its size for a capture.
        id<CAMetalDrawable> drawable = nil;
        id<MTLTexture> target = nil;
        id<MTLBuffer> pixels = nil;  // a capture's
        if (capturePath != nullptr) {
            m.textures->waitForPack();  // the image shows every replacement
            const NSUInteger w = m.pixelsW != 0 ? m.pixelsW : width, h = m.pixelsH != 0 ? m.pixelsH : height;
            if (w != 0 && h != 0 && (m.captureTarget == nil || m.captureTarget.width != w || m.captureTarget.height != h)) {
                if (m.captureTarget != nil) [m.resources removeAllocation:m.captureTarget];  // no frame in flight draws a capture
                m.captureTarget = newTarget(m.device, kColorFormat, w, h, MTLTextureUsageRenderTarget);
                if (m.captureTarget != nil) [m.resources addAllocation:m.captureTarget];
            }
            target = m.captureTarget;
            if (target != nil) pixels = [m.device newBufferWithLength:target.width * 4 * target.height options:MTLResourceStorageModeShared];
            if (pixels == nil) return false;
        } else {
            drawable = [m.layer nextDrawable];
            target = drawable.texture;
        }
        if (target == nil || width == 0 || height == 0) return true;  // nothing to draw on (no layer, a hidden window)

        // At most kFramesInFlight frames are with the GPU: the one that last
        // used this slot's allocator, buffer and structure has finished, and
        // so has every frame that read the textures replaced during it.
        const NSUInteger slot = m.frame % kFramesInFlight;
        if (m.frame >= kFramesInFlight && !m.finished(m.frame - kFramesInFlight + 1)) return false;
        for (id<MTLTexture> old : m.retired[slot]) [m.resources removeAllocation:old];
        m.retired[slot].clear();
        for (id<MTLBuffer> old : m.retiredBuffers[slot]) [m.resources removeAllocation:old];
        m.retiredBuffers[slot].swap(m.outgrown);  // a clips' buffer outgrown this frame: frames in flight may still pose from it
        m.outgrown.clear();
        if (!m.targets(target.width, target.height)) return false;
        const NSUInteger samples = NSUInteger(m.options.sampleCount);
        const bool tracing = tracesShadows();
        id<MTLTexture> resolved = m.options.bloom ? m.scene : target;  // the world's image, before bloom

        // The frame's buffer: draws, camera, lights, vertices, indices, the
        // indices of what casts shadows, interface.
        const std::size_t casterCapacity = tracing ? std::min<std::size_t>(opaqueIndices, Shadows::kMaxCasterTriangles * 3) : 0;
        // The kept draws' parts first - their vertices (the buffer's start: every vertex of the frame is counted from
        // it), their indices, their MeshDraws - at places that stay theirs from frame to frame; the frame's own after.
        // DK2_KEPT_REPACK=N: packed again once N vertices' places were given up, to try it (half the part otherwise).
        static const char* const kRepackAt = std::getenv("DK2_KEPT_REPACK");
        if (kRepackAt != nullptr ? m.keptWaste >= std::uint32_t(std::atoi(kRepackAt)) && m.keptWaste != 0
                                 : m.keptWaste > 4096 && m.keptWaste > m.keptVertices / 2) {
            m.keptVertices = m.keptIndices = m.keptWaste = 0;
            for (auto& [id, k] : m.kept) k.placed = false;
        }
        std::size_t frameDraws = 0;
        for (Impl::KeptDraw* k : m.meshKept) {
            if (k == nullptr) { ++frameDraws; continue; }
            if (k->placed || k->bytes.empty()) continue;
            const auto d = load<DK2MDrawMeshInlineCommand>(k->bytes.data());
            k->vertexAt = m.keptVertices;
            k->vertexRoom = d.vertex_count;
            k->indexAt = m.keptIndices;
            k->indexRoom = std::uint32_t(align(d.index_count, 2));
            m.keptVertices += k->vertexRoom;
            m.keptIndices += k->indexRoom;
            k->placed = true;
            ++k->geometry;
            ++m.keptGeometryChanges;
        }
        if (m.keptVertices > m.keptVertexRoom) { m.keptVertexRoom = std::uint32_t(align(std::size_t(m.keptVertices) * 3 / 2 + 4096, 4)); ++m.keptLayout; }
        if (m.keptIndices > m.keptIndexRoom) { m.keptIndexRoom = std::uint32_t(align(std::size_t(m.keptIndices) * 3 / 2 + 8192, 4)); ++m.keptLayout; }
        if (m.keptSlots > m.keptSlotRoom) { m.keptSlotRoom = m.keptSlots * 3 / 2 + 1024; ++m.keptLayout; }
        const std::size_t keptIndexOffset = align(std::size_t(m.keptVertexRoom) * sizeof(DK2MMeshVertex), 16);
        const std::size_t ownerBase = align(keptIndexOffset + std::size_t(m.keptIndexRoom) * 2, 16);  // whose each kept vertex is (a MeshDraw's place)
        // The batches' indices (uint32): room for every kept draw's, so a frame whose batches are the last one's writes none.
        const std::size_t batchOffset = align(ownerBase + std::size_t(m.keptVertexRoom) * sizeof(std::uint32_t), 16);
        const std::size_t drawsOffset = align(batchOffset + std::size_t(m.keptIndexRoom) * sizeof(std::uint32_t), 16);
        const std::size_t cameraOffset = align(drawsOffset + (m.keptSlotRoom + frameDraws) * sizeof(MeshDraw), 16);
        const std::size_t headerOffset = cameraOffset + sizeof(Camera);
        const std::size_t lightsOffset = headerOffset + sizeof(LightsHeader);
        // (A whole number of vertices from the buffer's start: the frame's own are counted on from the kept ones.)
        const std::size_t vertexOffset = (lightsOffset + align(std::max<std::size_t>(lightCount, 1) * sizeof(DK2MLight), 16) + sizeof(DK2MMeshVertex) - 1) /
                                         sizeof(DK2MMeshVertex) * sizeof(DK2MMeshVertex);
        const std::uint32_t vertexBase = std::uint32_t(vertexOffset / sizeof(DK2MMeshVertex));  // the frame's first own vertex
        // The posed vertices after the inline ones, in the same run: every draw indexes one vertex buffer.
        const std::uint32_t inlineVertices = std::uint32_t(vertexBytes / sizeof(DK2MMeshVertex));
        const std::size_t indexOffset = vertexOffset + align(vertexBytes + posedVertices * sizeof(DK2MMeshVertex), 16);
        const std::size_t casterOffset = indexOffset + align(indexBytes, 16);
        const std::size_t uiOffset = casterOffset + align(casterCapacity * sizeof(std::uint32_t), 16);
        const std::size_t poseOffset = uiOffset + 16 + align(uiBytes, 16) + 16;  // the poses, who poses each vertex, how many
        const std::size_t ownerOffset = poseOffset + align(std::max<std::size_t>(poseCount, 1) * sizeof(ClipPose), 16);
        const std::size_t clipFrameOffset = ownerOffset + align(std::max<std::size_t>(posedVertices, 1) * sizeof(std::uint32_t), 16);
        const std::size_t maskOffset = clipFrameOffset + align(sizeof(ClipFrame), 16);  // the shadow masks' views
        const std::size_t boneOffset = maskOffset + std::max<std::size_t>(m.maskCommands.size(), 1) * sizeof(MaskView);  // the skins' bone matrices
        const std::size_t tangentOffset = boneOffset + align(std::max<std::size_t>(boneFloats, 1) * sizeof(float), 16);  // the posed vertices' tangents
        const std::size_t total = tangentOffset + std::max<std::size_t>(posedVertices, 1) * 16;
        id<MTLBuffer> __strong& buffer = m.buffers[slot];
        if (buffer == nil || buffer.length < total) {
            if (buffer != nil) [m.resources removeAllocation:buffer];
            buffer = [m.device newBufferWithLength:std::max<std::size_t>(total + total / 2, 1 << 20) options:MTLResourceStorageModeShared];
            if (buffer == nil) return false;
            [m.resources addAllocation:buffer];
            m.slotLayout[slot] = 0;  // a new buffer holds nothing
        }
        if (m.slotLayout[slot] != m.keptLayout) {  // the kept draws' places moved, or the buffer is new: each written again as it is drawn
            m.slotLayout[slot] = m.keptLayout;
            ++m.slotEra[slot];
        }
        const std::uint32_t era = m.slotEra[slot];
        std::uint8_t* const base = static_cast<std::uint8_t*>(buffer.contents);
        const MTLGPUAddress gpu = buffer.gpuAddress;

        Camera camera{};
        std::memcpy(&camera, cameraSet.view_proj, 22 * sizeof(float));  // view_proj and the depth constants
        // DK2_FIXED_FRAME_MS=N (captures, HostPlayer.h): the liquids' clock goes N ms a frame too, so a picture
        // of lava or water is the same from run to run.
        static const double fixedMs = [] { const char* v = std::getenv("DK2_FIXED_FRAME_MS"); return v != nullptr ? std::atof(v) : 0.0; }();
        camera.time = fixedMs > 0.0 ? float(double(m.fixedFrames) * fixedMs / 1000.0) : std::chrono::duration<float>(Clock::now() - m.start).count();
        camera.posedBase = vertexBase + std::uint32_t(vertexBytes / sizeof(DK2MMeshVertex));
        {  // the eye: where the clip x, y and w planes meet (rows 0, 1, 3 of the column-major matrix)
            const float* v = cameraSet.view_proj;
            const auto row = [&](int i) { return simd_make_float4(v[i], v[4 + i], v[8 + i], v[12 + i]); };
            const simd_float4 r0 = row(0), r1 = row(1), r3 = row(3);
            const simd_float3x3 a = simd_matrix_from_rows(r0.xyz, r1.xyz, r3.xyz);
            if (std::abs(simd_determinant(a)) > 1e-12f) {
                const simd_float3 eye = simd_mul(simd_inverse(a), simd_make_float3(-r0.w, -r1.w, -r3.w));
                camera.eye[0] = eye.x, camera.eye[1] = eye.y, camera.eye[2] = eye.z;
            }
        }
        id<MTLTexture> shoreMap = shore.texture_id != 0 ? m.textures->find(shore.texture_id) : nil;
        if (shoreMap != nil) {  // without its map the liquids have no shore
            camera.shoreCells = shore.cells;
            camera.waterFoam = shore.water_foam;
            camera.lavaCrust = shore.lava_crust;
        }
        // Walls' shadows where nothing is traced (HostShaders.metal wallShadow): by the map of solid blocks the game sent.
        static const bool wallsOff = std::getenv("DK2_WALL_SHADOWS_OFF") != nullptr;  // (measuring: the map is sent, not used)
        id<MTLTexture> wallTexture = m.options.wallShadows && !tracing && !wallsOff && wallMap.texture_id != 0 && wallMap.width != 0 && wallMap.height != 0
                                         ? m.textures->find(wallMap.texture_id) : nil;
        if (wallTexture != nil) {
            camera.walls[0] = m.options.rtStrength;
            camera.walls[1] = wallMap.cap_z;
            camera.walls[2] = float(wallMap.width);
            camera.walls[3] = float(wallMap.height);
        }
        std::memcpy(base + cameraOffset, &camera, sizeof camera);
        LightsHeader lightsHeader{};
        if (lights != nullptr) {
            const auto l = load<DK2MLightsSetCommand>(lights);
            lightsHeader.count = lightCount;
            lightsHeader.ambient[0] = l.ambient_r;
            lightsHeader.ambient[1] = l.ambient_g;
            lightsHeader.ambient[2] = l.ambient_b;
            lights += sizeof l;
            std::memcpy(lightsHeader.lut, lights, sizeof lightsHeader.lut);
            lights += sizeof lightsHeader.lut;  // the light records
            std::memcpy(base + lightsOffset, lights, std::size_t(lightCount) * sizeof(DK2MLight));
        }
        std::memcpy(base + headerOffset, &lightsHeader, sizeof lightsHeader);
        m.draws.clear();
        m.sorted.clear();
        m.shadowDraws.clear();
        m.casterDraws.clear();
        std::uint32_t vertexCount = 0, posedAt = 0, poseAt = 0, boneAt = 0, bonesOf = 0;
        std::size_t indexAt = indexOffset, casterIndices = 0, cutTotal = 0;
        for (std::uint32_t c = 0; c < m.cutCount; ++c) {
            m.cutIndices[c].clear();
            m.cutTextures[c] = nil;
        }
        m.cutCount = 0;
        const std::uint64_t textureEpoch = m.textures->epoch;
        std::uint32_t frameAt = 0;  // the frame's own draws so far
        struct BatchKey {
            void *texture, *relief;
            bool cutout;
            bool operator==(const BatchKey& o) const { return texture == o.texture && relief == o.relief && cutout == o.cutout; }
        };
        struct BatchHash {
            std::size_t operator()(const BatchKey& k) const { return std::hash<void*>()(k.texture) * 31 + std::hash<void*>()(k.relief) * 7 + (k.cutout ? 1 : 0); }
        };
        std::unordered_map<BatchKey, std::uint32_t, BatchHash> batchOf;
        std::uint32_t lastBatch = ~0u;  // (neighbours in the stream are mostly of one texture)
        m.batches.clear();
        m.batchItems.clear();
        // DK2_KEPT_UNBATCHED=1: each kept draw on its own, as before (to compare).
        static const bool kUnbatched = std::getenv("DK2_KEPT_UNBATCHED") != nullptr || std::getenv("DK2_LIGHT_ONLY") != nullptr;
        const auto toBatch = [&](Impl::KeptDraw* kept, id<MTLTexture> texture, id<MTLTexture> relief, bool cut, std::uint32_t indexCount) {
            std::uint32_t b = lastBatch;
            if (b >= m.batches.size() || m.batches[b].texture != texture || m.batches[b].relief != relief || m.batches[b].cutout != cut) {
                const BatchKey key{(__bridge void*)texture, (__bridge void*)relief, cut};
                const auto [it, added] = batchOf.try_emplace(key, std::uint32_t(m.batches.size()));
                if (added) m.batches.push_back({texture, relief, cut});
                b = it->second;
            }
            lastBatch = b;
            m.batches[b].count += indexCount;
            m.batchItems.push_back({kept, b});
        };
        for (std::size_t command = 0; command < m.meshCommands.size(); ++command) {
            // A draw is an inline one - its vertices and indices behind it - or a posed one: a clip's
            // surface, its vertices posed by the GPU into the frame's (poseClips), its indices the
            // clip's - or a kept one: an inline draw whose vertices, indices and MeshDraw have their
            // places. Past that they are one: `d` is the inline command either way.
            const std::uint8_t* const p = m.meshCommands[command];
            Impl::KeptDraw* const kept = m.meshKept[command];
            if (kept != nullptr && kept->bytes.empty()) continue;  // dropped after it was named
            // A kept draw this slot's buffer holds as it is, ready and solid: into its texture's batch, and no more
            // (the traced shadows look at every draw's triangles: not then).
            if (kept != nullptr && !tracing && kept->solid && !kUnbatched && kept->prepared == kept->lighting && kept->epoch == textureEpoch &&
                kept->geometryEra[slot] == era && kept->geometryIn[slot] == kept->geometry && kept->uniformEra[slot] == era &&
                kept->uniformIn[slot] == kept->uniformVersion) {
                toBatch(kept, kept->draw.texture, kept->draw.relief, kept->cutout, kept->indexCount);
                continue;
            }
            const bool posed = load<DK2MCommandHeader>(p).type == DK2M_COMMAND_DRAW_CLIP;
            DK2MDrawMeshInlineCommand d{};
            const std::uint8_t* payload = nullptr;       // an inline draw's vertices
            const std::uint8_t* indexSource = nullptr;   // uint16 indices from the draw's first vertex
            std::uint32_t firstVertex = vertexBase + vertexCount;  // among the buffer's vertices
            std::size_t drawIndexOffset = indexAt;       // where its indices are in the buffer
            float boxLow[3] = {0, 0, 0}, boxHigh[3] = {0, 0, 0};  // a posed draw's box
            if (posed) {
                const auto c = load<DK2MDrawClipCommand>(p);
                const Clip& clip = *m.clipOf(c);  // checked when the command was taken
                d.texture_id = c.texture_id;
                d.flags = c.flags;
                d.tint = c.tint;
                d.vertex_count = c.vertex_count;
                d.index_count = c.index_count;
                d.ambient_r = c.ambient_r, d.ambient_g = c.ambient_g, d.ambient_b = c.ambient_b;
                d.light_count = c.light_count;
                std::memcpy(d.light_indices, c.light_indices, sizeof d.light_indices);
                std::memcpy(boxLow, c.lo, sizeof boxLow);
                std::memcpy(boxHigh, c.hi, sizeof boxHigh);
                indexSource = reinterpret_cast<const std::uint8_t*>(clip.indices.data() + c.first_index);
                firstVertex = vertexBase + inlineVertices + posedAt;
                ClipPose pose{};
                std::memcpy(pose.rows, c.world, sizeof pose.rows);
                pose.pointsA = clip.pointsAt + c.frame_a * clip.pointCount * 3;
                pose.pointsB = clip.pointsAt + c.frame_b * clip.pointCount * 3;
                pose.blend = c.blend;
                pose.firstVertex = clip.verticesAt + c.first_vertex;
                pose.outBase = posedAt;
                pose.lit = (c.flags & DK2M_DRAW_MESH_LIT) != 0 ? 1u : 0u;
                if (pose.lit && m.modelDraw(c.texture_id, c.flags)) pose.lit = 2u;  // lit per pixel: its colour is its occlusion, kept
                if (c.caster != 0) m.casterDraws.push_back({c.caster, std::uint32_t(m.draws.size()), (c.flags & DK2M_DRAW_MESH_ALPHA_TEST) != 0});
                if (clip.joints != 0 && c.header.size > sizeof c && lights != nullptr) probeLight(m.frame, c, lightsHeader, lights, lightCount);
                if (clip.joints != 0) {  // skinned by its matrices
                    if (c.header.size > sizeof c) {  // it brings the creature's matrices; its other surfaces take these
                        bonesOf = boneAt + 1;
                        std::memcpy(base + boneOffset + std::size_t(boneAt) * sizeof(float), p + sizeof c, std::size_t(c.bone_count) * 48);
                        boneAt += c.bone_count * 12;
                    }
                    pose.bones = bonesOf;
                    pose.skin = clip.pointsAt + clip.pointCount * 3;
                    if (clip.tangentsAt != 0) pose.tangents = clip.tangentsAt + c.first_vertex;
                } else if (const auto from = m.clips.find(c.from_clip_id); c.from_weight > 0.0f && from != m.clips.end() &&
                    from->second.pointCount == clip.pointCount && from->second.joints == 0 && c.from_frame < from->second.frameCount) {
                    pose.pointsFrom = from->second.pointsAt + c.from_frame * clip.pointCount * 3;
                    pose.fromWeight = std::min(c.from_weight, 1.0f);
                }
                std::memcpy(base + poseOffset + std::size_t(poseAt) * sizeof pose, &pose, sizeof pose);
                std::fill_n(reinterpret_cast<std::uint32_t*>(base + ownerOffset) + posedAt, c.vertex_count, poseAt);
                posedAt += c.vertex_count;
                ++poseAt;
            } else {
                d = load<DK2MDrawMeshInlineCommand>(p);
                payload = p + sizeof d;
                const std::size_t vertices = std::size_t(d.vertex_count) * sizeof(DK2MMeshVertex);
                indexSource = payload + vertices;
                if (kept != nullptr) {  // in its place: written when this slot's buffer does not hold it as it is
                    firstVertex = kept->vertexAt;
                    drawIndexOffset = keptIndexOffset + std::size_t(kept->indexAt) * 2;
                    if (kept->geometryEra[slot] != era || kept->geometryIn[slot] != kept->geometry) {
                        std::memcpy(base + std::size_t(kept->vertexAt) * sizeof(DK2MMeshVertex), payload, vertices);
                        std::memcpy(base + drawIndexOffset, indexSource, std::size_t(d.index_count) * 2);
                        std::fill_n(reinterpret_cast<std::uint32_t*>(base + ownerBase) + kept->vertexAt, d.vertex_count, kept->slot);
                        kept->geometryEra[slot] = era;
                        kept->geometryIn[slot] = kept->geometry;
                    }
                } else {
                    std::memcpy(base + vertexOffset + std::size_t(vertexCount) * sizeof(DK2MMeshVertex), payload, vertices);
                }
            }
            if (kept == nullptr) std::memcpy(base + indexAt, indexSource, std::size_t(d.index_count) * 2);
            // What it draws with - its MeshDraw, textures and states: made each frame for the frame's own draws, for a
            // kept one when its lighting or the textures have changed.
            MeshDraw uniform{};
            Draw draw{};
            if (kept != nullptr && kept->prepared == kept->lighting && kept->epoch == textureEpoch) {
                uniform = kept->uniform;
                draw = kept->draw;
            } else {
            uniform.ambient[0] = d.ambient_r;
            uniform.ambient[1] = d.ambient_g;
            uniform.ambient[2] = d.ambient_b;
            uniform.tint = d.tint;
            uniform.flags = d.flags;
            // A liquid whose texture repeats is sampled as it is; one that does not, cross-faded
            // over its seams (HostShaders.metal `seamless`). The host's own bit, above the protocol's.
            if ((d.flags & (DK2M_DRAW_MESH_LIQUID_WATER | DK2M_DRAW_MESH_LIQUID_LAVA)) != 0 && m.textures->repeats(d.texture_id))
                uniform.flags |= kLiquidTextureRepeats;
            // Relief on lit, opaque surfaces only: not liquids, glows, cut-outs or particles.
            const Textures::Relief* found = (d.flags & DK2M_DRAW_MESH_LIT) &&
                                                    !(d.flags & (DK2M_DRAW_MESH_LIQUID_WATER | DK2M_DRAW_MESH_LIQUID_LAVA | DK2M_DRAW_MESH_ADDITIVE |
                                                                 DK2M_DRAW_MESH_ALPHA_TEST | DK2M_DRAW_MESH_SOFT_PARTICLE | DK2M_DRAW_MESH_ALPHA_BLEND))
                                                ? m.textures->findRelief(d.texture_id) : nullptr;
            id<MTLTexture> relief = found != nullptr ? found->texture : nil;
            if (relief != nil) {
                uniform.flags |= kRelief | (found->params.metal ? kReliefMetal : 0u);
                const dk2::render::ReliefParams& p = found->params;
                uniform.relief[0] = p.strength, uniform.relief[1] = p.cavity, uniform.relief[2] = p.gloss, uniform.relief[3] = p.shininess;
            }
            // A model with its own surface maps (DK2M_COMMAND_TEXTURE_MAPS): lit per pixel (modelFragment), solid or cut out.
            id<MTLTexture> normalMap = nil, surfaceMap = nil;
            if (const auto maps = m.textureMaps.find(d.texture_id); maps != m.textureMaps.end() && relief == nil && m.modelDraw(d.texture_id, d.flags)) {
                const DK2MTextureMapsCommand& t = maps->second;
                const bool light = m.modelLevel() == 1;  // no normal map, no highlight, no metal (modelFragment)
                normalMap = t.normal_texture_id != 0 && !light ? m.textures->find(t.normal_texture_id) : nil;
                surfaceMap = t.surface_texture_id != 0 ? m.textures->find(t.surface_texture_id) : nil;
                uniform.flags |= kModel | (normalMap != nil && !modelOff("normal") ? kModelMapped : 0u);
                uniform.relief[0] = t.normal_scale, uniform.relief[1] = surfaceMap != nil && !modelOff("ao") ? t.occlusion : 0.0f;
                uniform.relief[2] = t.roughness, uniform.relief[3] = modelOff("metal") || light ? 0.0f : t.metallic;
                uniform.flags |= (modelOff("spec") || light ? kModelNoSpec : 0u) | (modelOff("form") ? kModelNoForm : 0u) | (modelOff("contact") ? kModelNoContact : 0u);
                if ((t.flags & DK2M_TEXTURE_MAPS_TWO_SIDED) && !modelOff("twosided")) uniform.flags |= kModelTwoSided;
            }
            uniform.lightCount = std::min<std::uint32_t>(d.light_count & 0xFFFFu, DK2M_MAX_LIGHTS_PER_DRAW);
            std::memcpy(uniform.lightIndices, d.light_indices, uniform.lightCount * sizeof(std::uint16_t));
            if (uniform.flags & kModel) {
                modelLights(uniform, lights, lightCount, modelOff("pixellights") ? 0u : m.modelLevel() == 1 ? kModelLightLights : DK2M_MAX_LIGHTS_PER_DRAW);
                if ((d.light_count & DK2M_LIGHT_COUNT_GLOW) && (d.light_count & 0xFFFFu) < DK2M_MAX_LIGHTS_PER_DRAW && !modelOff("rim")) {  // its own glow, after them
                    uniform.lightIndices[d.light_count & 0xFFFFu] = d.light_indices[d.light_count & 0xFFFFu];
                    uniform.lightCount |= DK2M_LIGHT_COUNT_GLOW;
                }
            } else if (relief == nil && (d.light_count & DK2M_LIGHT_COUNT_GLOW) && (d.light_count & 0xFFFFu) < DK2M_MAX_LIGHTS_PER_DRAW) {
                // A game's own model's glow (config [glow]: meshVertex ownGlow).
                uniform.lightIndices[d.light_count & 0xFFFFu] = d.light_indices[d.light_count & 0xFFFFu];
                uniform.lightCount |= DK2M_LIGHT_COUNT_GLOW;
            }
            draw.texture = m.texture(d.texture_id);
            draw.relief = relief;
            if (uniform.flags & kModel) {
                draw.relief = normalMap != nil ? normalMap : m.white;
                draw.surface = surfaceMap != nil ? surfaceMap : m.white;
            }
            draw.indexCount = d.index_count;
            draw.blend = d.flags & DK2M_DRAW_MESH_ADDITIVE ? 2 : d.flags & DK2M_DRAW_MESH_ALPHA_BLEND ? 1 : 0;
            if (uniform.flags & kModel) draw.blend += 4;  // the model pipelines: 4 solid, 5 blended
            draw.depth = !(d.flags & DK2M_DRAW_MESH_Z_ENABLE) ? 0 : d.flags & DK2M_DRAW_MESH_Z_WRITE ? 2 : 1;
            draw.sorted = (d.flags & DK2M_DRAW_MESH_DEPTH_SORT) != 0;
            if (kept != nullptr) {
                kept->uniform = uniform;
                kept->draw = draw;
                kept->prepared = uniform.flags & kModel ? 0u : kept->lighting;  // (a model's depends on the frame's lights and the setting: made each frame)
                kept->epoch = textureEpoch;
                ++kept->uniformVersion;
            }
            }
            draw.indexOffset = drawIndexOffset;
            draw.baseVertex = firstVertex;
            draw.instance = kept != nullptr ? kept->slot : m.keptSlotRoom + frameAt;
            if (kept == nullptr) {
                std::memcpy(base + drawsOffset + std::size_t(draw.instance) * sizeof uniform, &uniform, sizeof uniform);
            } else if (kept->uniformEra[slot] != era || kept->uniformIn[slot] != kept->uniformVersion) {
                std::memcpy(base + drawsOffset + std::size_t(draw.instance) * sizeof uniform, &uniform, sizeof uniform);
                kept->uniformEra[slot] = era;
                kept->uniformIn[slot] = kept->uniformVersion;
            }
            const auto position = [&](std::uint32_t v) { return load<std::array<float, 3>>(payload + std::size_t(v) * sizeof(DK2MMeshVertex)); };
            if (draw.sorted) {
                // The original sorts translucent triangles by view depth; here
                // a draw goes by its centre (row 3 of the matrix is view z).
                double sum[3] = {0, 0, 0};
                for (int k = 0; k < 3 && kept != nullptr; ++k) sum[k] = double(kept->centre[k]) * d.vertex_count;  // found when it came
                for (std::uint32_t v = 0; v < d.vertex_count && !posed && kept == nullptr; ++v)
                    for (int k = 0; k < 3; ++k) sum[k] += position(v)[k];
                for (int k = 0; k < 3 && posed; ++k) sum[k] = double(boxLow[k] + boxHigh[k]) * 0.5 * d.vertex_count;  // its box's middle
                const float* vp = cameraSet.view_proj;
                const double inverse = 1.0 / d.vertex_count;
                draw.viewZ = vp[3] * float(sum[0] * inverse) + vp[7] * float(sum[1] * inverse) + vp[11] * float(sum[2] * inverse) + vp[15];
                m.sorted.push_back(std::uint32_t(m.draws.size()));
            }
            // A material with cut-outs that writes depth (wings, bars, cobwebs, coins) is in the
            // shadows as the solid ones are, by its texture: where that is clear it neither
            // takes a shadow nor casts one.
            const bool cutout = (d.flags & DK2M_DRAW_MESH_ALPHA_TEST) != 0 && draw.depth == 2 && draw.blend != 2;
            const bool model = (uniform.flags & kModel) != 0;
            // A kept draw that is solid goes with its texture's batch (Impl::Batch): the order among such draws is
            // the depth test's to settle.
            const bool batch = kept != nullptr && !kUnbatched && draw.blend == 0 && draw.depth == 2 && !draw.sorted;
            if (kept != nullptr) {
                kept->solid = draw.blend == 0 && draw.depth == 2 && !draw.sorted;
                kept->cutout = (d.flags & DK2M_DRAW_MESH_ALPHA_TEST) != 0;
            }
            if (batch) {
                toBatch(kept, draw.texture, draw.relief, (d.flags & DK2M_DRAW_MESH_ALPHA_TEST) != 0, d.index_count);
                draw.batched = true;
            }
            if (tracing && (draw.blend == 0 || draw.blend == 4 || cutout) && !(model && modelOff("rtget") && modelOff("rtcast"))) {
                // What wrote depth receives shadows (the position pass draws
                // it) and casts them - but not a solid draw that lies flat
                // (floors, block tops: under 0.1 of a tile high): it cannot
                // shadow anything from a light above it, yet every ray starts
                // on it. A non-finite position would poison the structure.
                if (draw.depth == 2 && !(model && modelOff("rtget")) && !batch) m.shadowDraws.push_back({gpu + drawIndexOffset, d.index_count, firstVertex, cutout ? draw.texture : nil});
                float low = std::numeric_limits<float>::max(), high = -low;
                const std::uint32_t whole = d.index_count - d.index_count % 3;
                bool casts = casterIndices + cutTotal + whole <= casterCapacity && !(model && modelOff("rtcast")) && (d.flags & DK2M_DRAW_MESH_NO_CAST) == 0;
                for (std::uint32_t v = 0; v < d.vertex_count && casts && !posed; ++v) {
                    const std::array<float, 3> at = position(v);
                    casts = std::isfinite(at[0]) && std::isfinite(at[1]) && std::isfinite(at[2]);
                    low = std::min(low, at[2]);
                    high = std::max(high, at[2]);
                }
                if (posed) {  // by its box: the vertices are not here to look at
                    for (int k = 0; k < 3; ++k) casts = casts && std::isfinite(boxLow[k]) && std::isfinite(boxHigh[k]);
                    low = boxLow[2];
                    high = boxHigh[2];
                }
                casts = casts && (cutout || high - low >= 0.1f);
                m.casterScratch.resize(whole);
                for (std::uint32_t i = 0; i < whole && casts; ++i) {
                    const std::uint16_t index = load<std::uint16_t>(indexSource + std::size_t(i) * 2);
                    casts = index < d.vertex_count;  // one bad index would make a triangle across the map
                    m.casterScratch[i] = firstVertex + index;
                }
                if (casts && cutout) {
                    std::uint32_t run = 0;
                    while (run < m.cutCount && m.cutTextures[run] != draw.texture) ++run;
                    if (run == m.cutCount && run < ShadowFrame::kCutTextures) m.cutTextures[m.cutCount++] = draw.texture;
                    if (run < m.cutCount) {  // past the frame's textures it casts nothing
                        m.cutIndices[run].insert(m.cutIndices[run].end(), m.casterScratch.begin(), m.casterScratch.end());
                        cutTotal += whole;
                    }
                } else if (casts) {
                    std::memcpy(reinterpret_cast<std::uint32_t*>(base + casterOffset) + casterIndices, m.casterScratch.data(), whole * sizeof(std::uint32_t));
                    casterIndices += whole;
                }
            }
            // DK2_LIGHT_ONLY=1 (measuring): the posed models alone, their pictures white - the light they take.
            static const bool lightOnly = std::getenv("DK2_LIGHT_ONLY") != nullptr;
            if (lightOnly) {
                draw.skip = !posed;
                draw.texture = m.white;
            }
            m.draws.push_back(draw);
            if (kept != nullptr) continue;  // nothing of it in the frame's own parts
            ++frameAt;
            if (!posed) vertexCount += d.vertex_count;
            indexAt += align(std::size_t(d.index_count) * 2, 4);
        }
        // The batches' indices: each batch's draws' triangles end to end, counted among the buffer's vertices.
        {
            // In an order of their own that the view does not change (by their textures): where two solid draws lie in
            // one plane the later one shows, and it stays the same one as the camera moves.
            m.batchOrder.resize(m.batches.size());
            for (std::uint32_t i = 0; i < m.batchOrder.size(); ++i) m.batchOrder[i] = i;
            std::sort(m.batchOrder.begin(), m.batchOrder.end(), [&](std::uint32_t x, std::uint32_t y) {
                const Impl::Batch &a = m.batches[x], &b = m.batches[y];
                if (a.texture != b.texture) return (__bridge void*)a.texture < (__bridge void*)b.texture;
                if (a.relief != b.relief) return (__bridge void*)a.relief < (__bridge void*)b.relief;
                return a.cutout < b.cutout;
            });
            std::uint32_t at = 0;
            for (const std::uint32_t i : m.batchOrder) { m.batches[i].first = at; at += m.batches[i].count; }
            // The same draws in the same batches as the last frame's, none of them changed: this slot's buffer may hold
            // those very indices already (a still camera: nothing is written).
            bool same = m.batchItems.size() == m.lastBatchItems.size() && m.batches.size() == m.lastBatches.size() && m.keptGeometryChanges == m.lastGeometryChanges;
            for (std::size_t i = 0; i < m.batchItems.size() && same; ++i)
                same = m.batchItems[i].kept == m.lastBatchItems[i].kept && m.batchItems[i].batch == m.lastBatchItems[i].batch;
            for (std::size_t i = 0; i < m.batches.size() && same; ++i)
                same = m.batches[i].first == m.lastBatches[i].first && m.batches[i].count == m.lastBatches[i].count;
            if (!same) {
                ++m.batchSequence;
                m.lastBatchItems = m.batchItems;
                m.lastBatches.assign(m.batches.begin(), m.batches.end());
                m.lastGeometryChanges = m.keptGeometryChanges;
            }
            const bool held = m.slotBatchSequence[slot] == m.batchSequence && m.slotBatchEra[slot] == era;
            m.slotBatchSequence[slot] = m.batchSequence;
            m.slotBatchEra[slot] = era;
            auto* const out = reinterpret_cast<std::uint32_t*>(base + batchOffset);
            for (const Impl::BatchItem& item : m.batchItems) {
                if (held) break;
                Impl::Batch& b = m.batches[item.batch];
                Impl::KeptDraw& k = *item.kept;
                if (k.wideFor != k.geometry) {
                    const auto d = load<DK2MDrawMeshInlineCommand>(k.bytes.data());
                    const std::uint8_t* indices = k.bytes.data() + sizeof d + std::size_t(d.vertex_count) * sizeof(DK2MMeshVertex);
                    k.wide.resize(d.index_count);
                    for (std::uint32_t i = 0; i < d.index_count; ++i) k.wide[i] = k.vertexAt + load<std::uint16_t>(indices + std::size_t(i) * 2);
                    k.wideFor = k.geometry;
                }
                std::memcpy(out + b.first + b.filled, k.wide.data(), k.wide.size() * sizeof(std::uint32_t));
                b.filled += std::uint32_t(k.wide.size());
            }
            if (tracing)  // they wrote depth: in the traced shadows' position pass, a batch a draw
                for (const std::uint32_t i : m.batchOrder)
                    if (const Impl::Batch& b = m.batches[i]; true) m.shadowDraws.push_back({gpu + batchOffset + std::size_t(b.first) * 4, b.count, 0, b.cutout ? b.texture : nil, true});
        }
        // Far first; equal depths in reverse order, as the original's buckets.
        std::sort(m.sorted.begin(), m.sorted.end(), [&](std::uint32_t a, std::uint32_t b) {
            return m.draws[a].viewZ != m.draws[b].viewZ ? m.draws[a].viewZ > m.draws[b].viewZ : a > b;
        });

        [m.allocators[slot] reset];
        id<MTL4CommandBuffer> commandBuffer = m.commandBuffer;
        [commandBuffer beginCommandBufferWithAllocator:m.allocators[slot]];
        // Textures new since the last frame drawn are resident from now on;
        // the ones they replaced leave with this slot.
        for (id<MTLTexture> texture : m.textures->fresh) [m.resources addAllocation:texture];
        // New textures are filled by the CPU (Shared): laid out for the GPU once, so Apple GPUs keep them
        // losslessly compressed - less memory traffic for every frame after (MTL4ComputeCommandEncoder).
        const bool optimized = !m.textures->fresh.empty();
        if (optimized) {
            id<MTL4ComputeCommandEncoder> optimize = [commandBuffer computeCommandEncoder];
            for (id<MTLTexture> texture : m.textures->fresh) [optimize optimizeContentsForGPUAccess:texture];
            [optimize endEncoding];
        }
        m.textures->fresh.clear();
        m.retired[slot].swap(m.textures->retired);
        if (posedAt != 0) {  // the posed models' vertices, before anything reads the frame's
            ClipFrame clipFrame{};
            clipFrame.vertices = posedAt;
            std::memcpy(base + clipFrameOffset, &clipFrame, sizeof clipFrame);
            [m.poseTable setAddress:m.clipPoints.gpuAddress atIndex:0];
            [m.poseTable setAddress:m.clipVertices.gpuAddress atIndex:1];
            [m.poseTable setAddress:gpu + poseOffset atIndex:2];
            [m.poseTable setAddress:gpu + ownerOffset atIndex:3];
            [m.poseTable setAddress:gpu + vertexOffset + std::size_t(inlineVertices) * sizeof(DK2MMeshVertex) atIndex:4];
            [m.poseTable setAddress:gpu + clipFrameOffset atIndex:5];
            [m.poseTable setAddress:gpu + boneOffset atIndex:6];
            [m.poseTable setAddress:(m.clipTangents != nil ? m.clipTangents.gpuAddress : gpu + tangentOffset) atIndex:7];
            [m.poseTable setAddress:gpu + tangentOffset atIndex:8];
            id<MTL4ComputeCommandEncoder> pose = [commandBuffer computeCommandEncoder];
            [pose setComputePipelineState:m.posePipeline];
            [pose setArgumentTable:m.poseTable];
            [pose dispatchThreadgroups:MTLSizeMake((posedAt + 63) / 64, 1, 1) threadsPerThreadgroup:MTLSizeMake(64, 1, 1)];
            [pose endEncoding];
        }
        const bool masked = !m.maskCommands.empty();
        if (masked) {  // the game's shadows' masks, from the models posed above; the world's decals sample them
            std::stable_sort(m.casterDraws.begin(), m.casterDraws.end(), [](const auto& a, const auto& b) { return a.caster < b.caster; });
            MTL4RenderPassDescriptor* pass = [[MTL4RenderPassDescriptor alloc] init];
            pass.colorAttachments[0].texture = m.maskSamples;
            pass.colorAttachments[0].resolveTexture = m.maskAtlas;
            pass.colorAttachments[0].loadAction = MTLLoadActionClear;
            pass.colorAttachments[0].storeAction = MTLStoreActionMultisampleResolve;
            pass.colorAttachments[0].clearColor = MTLClearColorMake(0, 0, 0, 0);
            id<MTL4RenderCommandEncoder> encoder = [commandBuffer renderCommandEncoderWithDescriptor:pass];
            if (optimized) waitFor(encoder, MTLStageBlit, MTLStageFragment);
            if (posedAt != 0) waitFor(encoder, MTLStageDispatch, MTLStageVertex);
            [m.maskTable setAddress:gpu atIndex:0];  // (the buffer's vertices: a draw's base vertex counts from its start)
            [m.maskTable setAddress:gpu + maskOffset atIndex:1];
            [encoder setArgumentTable:m.maskTable atStages:MTLRenderStageVertex | MTLRenderStageFragment];
            [encoder setRenderPipelineState:m.maskPipeline];
            [encoder setCullMode:MTLCullModeNone];
            id<MTLTexture> bound = nil;
            for (std::size_t i = 0; i < m.maskCommands.size(); ++i) {
                const auto s = load<DK2MShadowMaskCommand>(m.maskCommands[i]);
                MaskView view{{s.centre[0], s.centre[1], s.centre[2], s.radius}, {s.across[0], s.across[1], s.along[0], s.along[1]}, s.sa, s.ca, {0, 0}};
                std::memcpy(base + maskOffset + i * sizeof view, &view, sizeof view);
                const double x = double(s.mask % DK2M_SHADOW_MASK_CELLS) * kMaskCell, y = double(s.mask / DK2M_SHADOW_MASK_CELLS) * kMaskCell;
                [encoder setViewport:MTLViewport{x, y, double(kMaskCell), double(kMaskCell), 0, 1}];
                [encoder setScissorRect:MTLScissorRect{NSUInteger(x), NSUInteger(y), kMaskCell, kMaskCell}];
                const decltype(m.casterDraws)::value_type key{s.caster, 0, false};
                const auto run = std::equal_range(m.casterDraws.begin(), m.casterDraws.end(), key,
                                                  [](const auto& a, const auto& b) { return a.caster < b.caster; });
                for (auto it = run.first; it != run.second; ++it) {
                    const Draw& draw = m.draws[it->draw];
                    id<MTLTexture> texture = it->cutout ? draw.texture : m.white;
                    if (texture != bound) [m.maskTable setTexture:(bound = texture).gpuResourceID atIndex:0];
                    [encoder drawIndexedPrimitives:MTLPrimitiveTypeTriangle
                                        indexCount:draw.indexCount
                                         indexType:MTLIndexTypeUInt16
                                       indexBuffer:gpu + draw.indexOffset
                                 indexBufferLength:draw.indexCount * 2
                                     instanceCount:1
                                        baseVertex:draw.baseVertex
                                      baseInstance:i];  // the shader's index of the mask
                }
            }
            [encoder endEncoding];
        }
        {  // the world
            MTL4RenderPassDescriptor* pass = [[MTL4RenderPassDescriptor alloc] init];
            pass.colorAttachments[0].texture = samples > 1 ? m.multisample : resolved;
            pass.colorAttachments[0].resolveTexture = samples > 1 ? resolved : nil;
            pass.colorAttachments[0].loadAction = MTLLoadActionClear;
            pass.colorAttachments[0].storeAction = samples > 1 ? MTLStoreActionMultisampleResolve : MTLStoreActionStore;
            pass.colorAttachments[0].clearColor = MTLClearColorMake(clear.red, clear.green, clear.blue, clear.alpha);
            pass.depthAttachment.texture = m.depth;
            pass.depthAttachment.loadAction = MTLLoadActionClear;
            pass.depthAttachment.storeAction = MTLStoreActionDontCare;
            pass.depthAttachment.clearDepth = 1.0;
            id<MTL4RenderCommandEncoder> encoder = [commandBuffer renderCommandEncoderWithDescriptor:pass];
            if (optimized) waitFor(encoder, MTLStageBlit, MTLStageVertex | MTLStageFragment);
            if (posedAt != 0) waitFor(encoder, MTLStageDispatch, MTLStageVertex);  // the vertices posed above
            if (masked) waitFor(encoder, MTLStageFragment, MTLStageFragment);       // the masks drawn above
            [m.worldTable setAddress:gpu atIndex:0];
            [m.worldTable setAddress:gpu + cameraOffset atIndex:1];
            [m.worldTable setAddress:gpu + headerOffset atIndex:2];
            [m.worldTable setAddress:gpu + lightsOffset atIndex:3];
            [m.worldTable setAddress:gpu + drawsOffset atIndex:4];
            [m.worldTable setAddress:gpu + tangentOffset atIndex:5];
            [m.worldTable setAddress:gpu + ownerBase atIndex:6];
            [m.worldTable setTexture:(shoreMap != nil ? shoreMap : m.white).gpuResourceID atIndex:1];
            [m.worldTable setTexture:m.white.gpuResourceID atIndex:2];
            [m.worldTable setTexture:m.white.gpuResourceID atIndex:3];
            [m.worldTable setTexture:(wallTexture != nil ? wallTexture : m.white).gpuResourceID atIndex:4];
            [encoder setArgumentTable:m.worldTable atStages:MTLRenderStageVertex | MTLRenderStageFragment];
            [encoder setFrontFacingWinding:MTLWindingClockwise];
            int blend = -1, depth = -1;
            id<MTLTexture> bound = nil, boundRelief = m.white, boundSurface = m.white;
            const auto encode = [&](std::size_t index) {
                const Draw& draw = m.draws[index];
                if (draw.skip) return;
                if (draw.batched) return;  // drawn with its batch
                if (const int state = draw.blend < 4 && draw.relief != nil ? 3 : draw.blend; state != blend) {
                    blend = state;
                    [encoder setRenderPipelineState:m.meshPipelines[blend]];
                    [encoder setCullMode:blend == 0 || blend == 3 || blend == 4 ? MTLCullModeBack : MTLCullModeNone];  // blended surfaces show both sides
                }
                if (draw.depth != depth) [encoder setDepthStencilState:m.depthStates[depth = draw.depth]];
                if (draw.texture != bound) [m.worldTable setTexture:(bound = draw.texture).gpuResourceID atIndex:0];
                if (draw.relief != nil && draw.relief != boundRelief) [m.worldTable setTexture:(boundRelief = draw.relief).gpuResourceID atIndex:2];
                if (draw.surface != nil && draw.surface != boundSurface) [m.worldTable setTexture:(boundSurface = draw.surface).gpuResourceID atIndex:3];
                [encoder drawIndexedPrimitives:MTLPrimitiveTypeTriangle
                                    indexCount:draw.indexCount
                                     indexType:MTLIndexTypeUInt16
                                   indexBuffer:gpu + draw.indexOffset
                             indexBufferLength:draw.indexCount * 2
                                 instanceCount:1
                                    baseVertex:draw.baseVertex
                                  baseInstance:draw.instance];  // the shader's index of the draw
            };
            for (const std::uint32_t i : m.batchOrder) {  // the kept draws that are solid, a texture at a time
                const Impl::Batch& b = m.batches[i];
                if (const int state = b.relief != nil ? 3 : 0; state != blend) {
                    blend = state;
                    [encoder setRenderPipelineState:m.meshPipelines[blend]];
                    [encoder setCullMode:MTLCullModeBack];
                }
                if (depth != 2) [encoder setDepthStencilState:m.depthStates[depth = 2]];
                if (b.texture != bound) [m.worldTable setTexture:(bound = b.texture).gpuResourceID atIndex:0];
                if (b.relief != nil && b.relief != boundRelief) [m.worldTable setTexture:(boundRelief = b.relief).gpuResourceID atIndex:2];
                [encoder drawIndexedPrimitives:MTLPrimitiveTypeTriangle
                                    indexCount:b.count
                                     indexType:MTLIndexTypeUInt32
                                   indexBuffer:gpu + batchOffset + std::size_t(b.first) * 4
                             indexBufferLength:std::size_t(b.count) * 4
                                 instanceCount:1
                                    baseVertex:0
                                  baseInstance:kBatchInstance];
            }
            for (std::size_t i = 0; i < m.draws.size(); ++i)
                if (!m.draws[i].sorted) encode(i);
            for (const std::uint32_t i : m.sorted) encode(i);
            [encoder endEncoding];
        }
        if (tracing) {
            ShadowFrame shadow;
            shadow.slot = slot;
            shadow.vertices = gpu;  // the buffer's: the kept draws' first, the frame's own from vertexOffset
            shadow.vertexBytes = vertexOffset + vertexBytes + posedVertices * sizeof(DK2MMeshVertex);
            shadow.casterIndices = gpu + casterOffset;
            shadow.solidTriangles = casterIndices / 3;
            shadow.cutCount = m.cutCount;
            std::size_t casterEnd = casterIndices;  // each cut-out texture's run after the solid triangles
            for (std::uint32_t c = 0; c < m.cutCount; ++c) {
                std::memcpy(base + casterOffset + casterEnd * sizeof(std::uint32_t), m.cutIndices[c].data(), m.cutIndices[c].size() * sizeof(std::uint32_t));
                casterEnd += m.cutIndices[c].size();
                shadow.cutTextures[c] = m.cutTextures[c];
                shadow.cutTriangles[c] = std::uint32_t(m.cutIndices[c].size() / 3);
            }
            shadow.casterTriangles = casterEnd / 3;
            shadow.camera = gpu + cameraOffset;
            shadow.lightsHeader = gpu + headerOffset;
            shadow.lights = gpu + lightsOffset;
            shadow.lightRecords = lights;
            shadow.lightCount = lightCount;
            shadow.target = resolved;
            shadow.draws = &m.shadowDraws;
            shadow.maxLights = std::uint32_t(m.options.rtLights);
            shadow.strength = m.options.rtStrength;
            m.shadows->encode(commandBuffer, shadow);
        }
        if (m.options.bloom) m.encodeBloom(target);
        if (!m.uiCommands.empty()) m.encodeUi(target, buffer, uiOffset, float(width), float(height));
        const NSUInteger pitch = target.width * 4;
        if (pixels != nil) {
            [m.resources addAllocation:pixels];
            id<MTL4ComputeCommandEncoder> copy = [commandBuffer computeCommandEncoder];
            waitFor(copy, MTLStageFragment, MTLStageBlit);
            [copy copyFromTexture:target
                      sourceSlice:0
                      sourceLevel:0
                     sourceOrigin:MTLOriginMake(0, 0, 0)
                       sourceSize:MTLSizeMake(target.width, target.height, 1)
                         toBuffer:pixels
                destinationOffset:0
           destinationBytesPerRow:pitch
         destinationBytesPerImage:pitch * target.height];
            [copy endEncoding];
        }
        [commandBuffer endCommandBuffer];

        [m.resources commit];
        if (drawable != nil) [m.queue waitForDrawable:drawable];
        MTL4CommitOptions* commitOptions = [[MTL4CommitOptions alloc] init];
        const std::shared_ptr<Impl::GpuTimes> times = m.gpuTimes;
        [commitOptions addFeedbackHandler:^(id<MTL4CommitFeedback> feedback) {  // on Metal's own queue
            if (feedback.error == nil) {
                const auto us = std::uint64_t(std::max(0.0, (feedback.GPUEndTime - feedback.GPUStartTime) * 1e6));
                times->sumUs += us;
                for (std::uint64_t seen = times->maxUs; us > seen && !times->maxUs.compare_exchange_weak(seen, us);) {}
                ++times->frames;
                return;
            }
            std::fprintf(stderr, "NATIVE_HOST the GPU rejected a frame: %s\n", feedback.error.localizedDescription.UTF8String);
        }];
        const id<MTL4CommandBuffer> committed[] = {commandBuffer};
        [m.queue commit:committed count:1 options:commitOptions];
        [m.queue signalEvent:m.completed value:++m.frame];
        if (drawable != nil) {
            [m.queue signalDrawable:drawable];
            [drawable present];
        }

        if (m.gpuTimes->frames >= 300) {
            const std::uint32_t n = m.gpuTimes->frames.exchange(0);
            const double avg = double(m.gpuTimes->sumUs.exchange(0)) / 1000.0 / std::max<std::uint32_t>(n, 1);
            std::fprintf(stderr, "NATIVE_GPU {\"frames\":%u,\"avg_ms\":%.2f,\"max_ms\":%.2f,\"relief\":%s,\"rt\":%s}\n", n, avg,
                         double(m.gpuTimes->maxUs.exchange(0)) / 1000.0, m.options.relief.on() ? "true" : "false", tracing ? "true" : "false");
        }

        // The traced shadows stay while frames keep their pace.
        const Clock::time_point now = Clock::now();
        const double periodMs = std::chrono::duration<double, std::milli>(now - m.lastFrame).count();
        m.lastFrame = now;
        if (m.shadows && m.rtOn && m.governor.sample(std::min(periodMs, 100.0)) != tracing)  // a stall (a hidden window) is not a frame
            std::fprintf(stderr, "NATIVE_HOST ray-traced shadows %s\n", tracing ? "suspended: the game draws its own" : "back");

        if (pixels == nil) return true;
        const bool drawn = m.finished(m.frame);
        [m.resources removeAllocation:pixels];
        return drawn && writePNG(capturePath, static_cast<const std::uint8_t*>(pixels.contents), target.width, target.height, pitch);
    }
}

}  // namespace native_host
