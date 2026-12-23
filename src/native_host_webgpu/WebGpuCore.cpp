// The host core over WebGPU (webgpu.h: wgpu-native on the desktop, Emdawnwebgpu in a browser):
// HostCore.h's interface, drawing what the Metal host draws (HostRenderer.mm) - the world pass lit
// per vertex, liquids, sprites, the interface, bloom, HD replacements from packs and mods, captures
// to PNG, relief and gloss, models lit per pixel by their surface maps. Not yet: traced shadows (WebGPU
// has no ray tracing; the original-style shadows serve, and walls' shadows per pixel from the map of solid blocks -
// wallShadow), the relief maps' disk cache.
// plans/portability.md. One thread calls it, as the Metal one.
#include "HostCore.h"

#include "dk2_data/DataFiles.h"
#include "dk2_render/ReliefMaps.h"
#include "lodepng.h"

#include <cstdlib>
#include <webgpu/webgpu.h>
#if !defined(__EMSCRIPTEN__)
#include <webgpu/wgpu.h>
#endif

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstring>
#include <deque>
#include <functional>
#include <dirent.h>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

#include "WebGpuShaders.inc"  // kWgslSource: WebGpuShaders.wgsl, embedded by CMake
#include "WebGpuSurface.h"

namespace native_host {
namespace {

using Clock = std::chrono::steady_clock;
constexpr WGPUTextureFormat kColorFormat = WGPUTextureFormat_BGRA8Unorm;
constexpr WGPUTextureFormat kDepthFormat = WGPUTextureFormat_Depth32Float;
constexpr std::uint32_t kLiquidTextureRepeats = 1u << 31;  // MeshDraw.flags, as the Metal host's
constexpr std::uint32_t kRelief = 1u << 30;                // ... its texture has a relief map (group 2)
constexpr std::uint32_t kReliefMetal = 1u << 29;           // ... whose highlight takes the picture's colour
constexpr std::uint32_t kModel = 1u << 28;                 // ... a model lit per pixel by its surface maps (modelFragment)
constexpr std::uint32_t kModelMapped = 1u << 27;           // ... with a normal map (group 2; its surface map group 3)
constexpr std::uint32_t kModelNoSpec = 1u << 26, kModelNoForm = 1u << 25, kModelNoContact = 1u << 24;  // DK2_MODEL_OFF (measuring)
constexpr std::uint32_t kModelTwoSided = 1u << 23;         // ... a sheet lit on the side the eye is on (DK2M_TEXTURE_MAPS_TWO_SIDED)
// DK2_MODEL_OFF=ao,normal,metal,spec,form,contact,rim (measuring; the Metal host's): a model's terms switched off one by one.
bool modelOff(const char* term) {
    static const std::string off = [] { const char* v = std::getenv("DK2_MODEL_OFF"); return v != nullptr ? "," + std::string(v) + "," : std::string(); }();
    return !off.empty() && off.find("," + std::string(term) + ",") != std::string::npos;
}

struct MeshDraw {  // WebGpuShaders.wgsl reads 22 words a draw
    float ambient[3];
    std::uint32_t tint, flags, lightCount;
    std::uint16_t lightIndices[DK2M_MAX_LIGHTS_PER_DRAW];
    float relief[4];
};
// Models the core poses (FrameProtocol.h DK2M_COMMAND_DRAW_CLIP; WebGpuShaders.wgsl poseClips reads 24 words a pose,
// and a skinned draw's bone matrices behind the poses in the same buffer).
struct ClipPose {
    float rows[12];
    std::uint32_t pointsA, pointsB;
    float blend;
    std::uint32_t firstVertex, outBase, lit;
    std::uint32_t pointsFrom;  // the move it comes from: its frame's points
    float fromWeight;          // and how much of that pose is left
    std::uint32_t bones;       // a skin's: where its matrices begin in the poses' buffer, in words (0: a clip's frames)
    std::uint32_t skin;        // and where its points' joints and weights begin in the clips' points, in floats
    std::uint32_t tangents;    // where its vertices' tangents begin in the clips' tangents, in vec4s, + 1 (0: none)
    std::uint32_t pad;
};
static_assert(sizeof(ClipPose) == 96 && sizeof(DK2MClipVertex) == 28, "WebGpuShaders.wgsl must match");
// The game's shadow masks drawn here (DK2M_COMMAND_SHADOW_MASK; WebGpuShaders.wgsl maskVertex reads 3 vec4 a mask).
struct MaskView { float centreRadius[4], axes[4], sa, ca, pad[2]; };
constexpr std::uint32_t kMaskCell = 32, kMaskSamples = 4;  // a mask's texels a side, as the game's own; its coverage from 4 samples
struct Clip {  // a registered clip: where its points and vertices are in the clips' buffers, its indices here
    std::uint32_t pointsAt = 0, pointCount = 0, frameCount = 0, verticesAt = 0, vertexCount = 0;
    std::uint32_t joints = 0;  // a skin's (its points' joints and weights lie after its one frame)
    std::uint32_t tangentsAt = 0;  // where its vertices' tangents begin in the clips' tangents, + 1 (0: none)
    std::vector<std::uint16_t> indices;
};
struct Camera {
    float viewProj[16];
    float depth[6];
    float time;
    std::uint32_t posedBase;  // the frame's first posed vertex (its tangents are the posed vertices')
    float shoreCells, waterFoam, lavaCrust, pad1;
    float eye[4];
    float walls[4];  // walls' shadows from the map of solid blocks: their strength (0: none), the blocks' tops, the map's width and height
};
struct LightsHeader {
    std::uint32_t count;
    float ambient[3];
};
static_assert(sizeof(MeshDraw) == 88 && sizeof(Camera) == 144 && sizeof(LightsHeader) == 16, "WebGpuShaders.wgsl must match");
static_assert(sizeof(DK2MMeshVertex) == 36 && sizeof(DK2MLight) == 48 && sizeof(DK2MUiVertex) == 20, "WebGpuShaders.wgsl must match");

template <class T> T load(const std::uint8_t* p) {
    T v;
    std::memcpy(&v, p, sizeof v);
    return v;
}
std::size_t align(std::size_t v, std::size_t a) { return (v + a - 1) / a * a; }
WGPUStringView text(const char* s) { return WGPUStringView{s, WGPU_STRLEN}; }

// The pack names its files as the game's texture dump does (HostTextures.mm fileName).
std::string fileName(const std::string& name) {
    std::string out = name.empty() ? "unnamed" : name;
    for (char& c : out)
        if (static_cast<unsigned char>(c) < 0x20 || std::strchr("\\/:*?\"<>|", c) != nullptr) c = '_';
    return out + ".png";
}

using dk2::render::edgesMeet;  // dk2_render/ReliefMaps.h

// A PNG as straight-alpha BGRA, drawn down to at most 2048 a side (the Metal host's cap).
bool decode(const std::string& path, std::vector<std::uint8_t>& bgra, std::size_t& width, std::size_t& height) {
    std::vector<unsigned char> rgba;
    unsigned w = 0, h = 0;
    if (path.empty() || lodepng::decode(rgba, w, h, path) != 0 || w == 0 || h == 0) return false;
    while (w > 2048 || h > 2048) {  // halve (a box) until it fits
        const unsigned nw = std::max(1u, w / 2), nh = std::max(1u, h / 2);
        std::vector<unsigned char> half(std::size_t(nw) * nh * 4);
        for (unsigned y = 0; y < nh; ++y)
            for (unsigned x = 0; x < nw; ++x)
                for (int c = 0; c < 4; ++c) {
                    unsigned sum = 0;
                    for (int k = 0; k < 4; ++k) sum += rgba[(std::size_t(std::min(y * 2 + k / 2, h - 1)) * w + std::min(x * 2 + k % 2, w - 1)) * 4 + c];
                    half[(std::size_t(y) * nw + x) * 4 + c] = static_cast<unsigned char>((sum + 2) / 4);
                }
        rgba.swap(half);
        w = nw;
        h = nh;
    }
    bgra.resize(rgba.size());
    for (std::size_t i = 0; i < rgba.size(); i += 4) {
        bgra[i] = rgba[i + 2];
        bgra[i + 1] = rgba[i + 1];
        bgra[i + 2] = rgba[i];
        bgra[i + 3] = rgba[i + 3];
    }
    width = w;
    height = h;
    return true;
}

#if defined(__EMSCRIPTEN__)
// The page has no threads (it asks for no cross-origin isolation): the frame decodes the queue
// itself, a few milliseconds' worth each time it takes (an HD pack streams in, as on the desktop).
class Decoder {
public:
    struct Done { std::string name; std::vector<std::uint8_t> bgra; std::size_t width = 0, height = 0; bool ok = false, relief = false; };
    using Work = std::function<bool(Done&)>;
    void request(std::string name, Work work, bool relief = false) { todo_.push_back({std::move(name), std::move(work), relief}); }
    std::vector<Done> take(double budgetMs = 6.0) {
        std::vector<Done> out;
        const auto start = std::chrono::steady_clock::now();
        while (!todo_.empty() && std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count() < budgetMs) {
            Done d;
            d.name = std::move(todo_.front().name);
            d.relief = todo_.front().relief;
            d.ok = todo_.front().work(d);
            todo_.pop_front();
            out.push_back(std::move(d));
        }
        return out;
    }
    void waitIdle() {}  // a capture (not made in the page) would take all: take(1e9)

private:
    struct Job { std::string name; Work work; bool relief; };
    std::deque<Job> todo_;
};
#else
// Decoding off the frame's thread: a few workers (an HD pack is thousands of PNGs), results taken
// by the frame in whatever order they finish - each is named, the frame uploads it by name
// (HostTextures' way, which uses the system's queue).
class Decoder {
public:
    struct Done { std::string name; std::vector<std::uint8_t> bgra; std::size_t width = 0, height = 0; bool ok = false, relief = false; };
    using Work = std::function<bool(Done&)>;
    Decoder() {
        const unsigned cores = std::thread::hardware_concurrency();
        for (unsigned i = 0, n = std::clamp(cores / 2u, 1u, 4u); i < n; ++i) workers_.emplace_back([this] { run(); });
    }
    ~Decoder() {
        {
            const std::lock_guard<std::mutex> lock(mutex_);
            stop_ = true;
        }
        wake_.notify_all();
        for (std::thread& w : workers_) w.join();
    }
    void request(std::string name, Work work, bool relief = false) {
        {
            const std::lock_guard<std::mutex> lock(mutex_);
            todo_.push_back({std::move(name), std::move(work), relief});
            ++pending_;
        }
        wake_.notify_one();
    }
    std::vector<Done> take() {
        const std::lock_guard<std::mutex> lock(mutex_);
        std::vector<Done> out;
        out.swap(done_);
        return out;
    }
    void waitIdle() {
        std::unique_lock<std::mutex> lock(mutex_);
        idle_.wait(lock, [&] { return pending_ == 0; });
    }

private:
    void run() {
        for (;;) {
            Job job;
            {
                std::unique_lock<std::mutex> lock(mutex_);
                wake_.wait(lock, [&] { return stop_ || !todo_.empty(); });
                if (stop_) return;
                job = std::move(todo_.front());
                todo_.pop_front();
            }
            Done d;
            d.name = job.name;
            d.relief = job.relief;
            d.ok = job.work(d);
            const std::lock_guard<std::mutex> lock(mutex_);
            done_.push_back(std::move(d));
            if (--pending_ == 0) idle_.notify_all();
        }
    }
    std::mutex mutex_;
    std::condition_variable wake_, idle_;
    struct Job { std::string name; Work work; bool relief = false; };
    std::deque<Job> todo_;
    std::vector<Done> done_;
    std::size_t pending_ = 0;
    bool stop_ = false;
    std::vector<std::thread> workers_;
};
#endif

struct GpuTexture {
    WGPUTexture texture = nullptr;
    WGPUTextureView view = nullptr;
    WGPUBindGroup group = nullptr;  // the draw's texture binding (group 1)
    bool repeats = false;
    void release() {
        if (group) wgpuBindGroupRelease(group);
        if (view) wgpuTextureViewRelease(view);
        if (texture) wgpuTextureRelease(texture);
        *this = GpuTexture{};
    }
};

}  // namespace

struct HostCore::Impl {
    HostOptions options;
    WGPUInstance instance = nullptr;
    WGPUAdapter adapter = nullptr;
    WGPUDevice device = nullptr;
    WGPUQueue queue = nullptr;
    WGPUSurface surface = nullptr;
    WGPUTextureFormat surfaceFormat = kColorFormat;
    WGPUPresentMode uncapped = WGPUPresentMode_Fifo;  // vsync off: mailbox, else immediate, where the surface offers it
    std::uint32_t pixelsW = 0, pixelsH = 0;       // the window's, as resize() gives them
    std::uint32_t configuredW = 0, configuredH = 0;
    Clock::time_point start = Clock::now();

    WGPUBindGroupLayout worldLayout = nullptr, textureLayout = nullptr, uiLayout = nullptr, bloomLayout = nullptr;
    WGPURenderPipeline mesh[3][3] = {};  // [blend: opaque, alpha, additive][depth: none, test, test and write]
    WGPURenderPipeline uiPipeline = nullptr, bloomPipelines[4] = {};
    WGPUSampler sampler = nullptr, clampSampler = nullptr;
    GpuTexture white;

    // `made` counts the buffers this has been: what tells a new one from the last (not the handle - a buffer made
    // as the last is let go is often given its very address).
    struct Buffer { WGPUBuffer buffer = nullptr; std::size_t size = 0; std::uint32_t made = 0; };
    Buffer camera, header, lights, draws, vertices, indices, uiVertices, uiIndices, frameSize;
    // The clips: every registered clip's points and vertices end to end, kept here and in two buffers
    // (a buffer that had to grow is written whole again); a frame's poses, who poses each vertex, how many.
    Buffer clipPointBuffer, clipVertexBuffer, poses, owners, clipFrame;
    std::vector<float> clipPoints;
    std::vector<DK2MClipVertex> clipVertices;
    std::size_t clipPointsSent = 0, clipVerticesSent = 0;  // how much of each the GPU holds
    // The clips' tangents (FrameProtocol.h v25), 4 floats a vertex where a clip has them; the posed vertices' each frame.
    Buffer clipTangentBuffer, posedTangents;
    std::vector<float> clipTangents;
    std::size_t clipTangentsSent = 0;
    std::unordered_map<std::uint32_t, DK2MTextureMapsCommand> textureMaps;  // DK2M_COMMAND_TEXTURE_MAPS, by the texture drawn
    WGPURenderPipeline modelMesh[2][3] = {};  // [opaque, alpha blended][depth]: modelVertex / modelFragment
    std::unordered_map<std::uint32_t, Clip> clips;
    WGPUBindGroupLayout poseLayout = nullptr;
    WGPUComputePipeline posePipeline = nullptr;
    // The shadow masks: a cell each of one atlas, drawn from the posed models before the world samples it.
    WGPUBindGroupLayout maskLayout = nullptr;
    WGPURenderPipeline maskPipeline = nullptr;
    GpuTexture maskAtlas;
    WGPUTexture maskSamples = nullptr;
    WGPUTextureView maskSamplesView = nullptr;
    Buffer maskViews;
    std::vector<const std::uint8_t*> maskCommands;
    // The kept draws (DK2M_COMMAND_KEEP), by id: each has its vertices and indices in the front part of
    // the frame's vertex and index buffers and its uniforms in the front part of the draws' (the
    // frame's own follow), written when it comes or changes - a frame that draws it copies nothing.
    struct KeptDraw {
        std::vector<std::uint8_t> bytes;  // the inline draw, as it came (and what the buffers are filled again from)
        std::uint32_t slot = 0;           // its uniforms' place
        std::uint32_t vertexAt = 0, vertexRoom = 0, indexAt = 0, indexRoom = 0;  // its place and room: vertices, 16-bit indices
        bool placed = false, geometry = true, uniform = true;  // the last two: to be written
        std::uint32_t epoch = ~0u;        // the textures' state its uniforms were made in
        float centre[3] = {0, 0, 0};
        const GpuTexture* texture = nullptr;
        const GpuTexture* relief = nullptr;
        MeshDraw u{};
    };
    std::unordered_map<std::uint32_t, KeptDraw> kept;
    std::vector<KeptDraw*> meshKept;      // beside meshCommands: the kept draw each is, or null
    std::vector<std::uint32_t> keptSpareSlots;
    std::uint32_t keptSlots = 0, keptSlotRoom = 0;                 // uniforms: used, and the part's size
    std::uint32_t keptVertices = 0, keptVertexRoom = 0;            // vertices placed, and the part's size
    std::uint32_t keptIndices = 0, keptIndexRoom = 0;              // 16-bit indices likewise (even)
    std::uint32_t keptWaste = 0;                                   // vertices of places given up (a draw replaced by a bigger one, dropped)
    std::uint32_t textureEpoch = 0;                                // counts the changes of what a texture id draws with
    bool registerClip(const DK2MClipRegisterCommand& r, const std::uint8_t* payload) {
        const std::size_t floats = std::size_t(r.frame_count) * r.point_count * 3 + (r.joint_count != 0 ? std::size_t(r.point_count) * 8 : 0);
        Clip clip;
        clip.joints = r.joint_count;
        clip.pointsAt = std::uint32_t(clipPoints.size());
        clip.pointCount = r.point_count;
        clip.frameCount = r.frame_count;
        clip.verticesAt = std::uint32_t(clipVertices.size());
        clip.vertexCount = r.vertex_count;
        clipPoints.resize(clipPoints.size() + floats);
        std::memcpy(clipPoints.data() + clip.pointsAt, payload, floats * sizeof(float));
        for (std::size_t i = 0; r.joint_count != 0 && i < std::size_t(r.point_count) * 8; ++i) {  // a joint the skin has; a weight that is a number
            float& f = clipPoints[clip.pointsAt + std::size_t(r.point_count) * 3 + i];
            f = i % 8 < 4 ? (f >= 0.0f && f < float(r.joint_count) ? std::floor(f) : 0.0f) : (f >= 0.0f && f <= 1.0f ? f : 0.0f);
        }
        payload += floats * sizeof(float);
        clipVertices.resize(clipVertices.size() + r.vertex_count);
        std::memcpy(clipVertices.data() + clip.verticesAt, payload, std::size_t(r.vertex_count) * sizeof(DK2MClipVertex));
        for (std::uint32_t v = 0; v < r.vertex_count; ++v)  // a vertex names its point: one out of the clip's would read another clip's
            if (clipVertices[clip.verticesAt + v].point >= r.point_count) clipVertices[clip.verticesAt + v].point = 0;
        payload += std::size_t(r.vertex_count) * sizeof(DK2MClipVertex);
        clip.indices.resize(r.index_count);
        std::memcpy(clip.indices.data(), payload, std::size_t(r.index_count) * 2);
        payload += align(std::size_t(r.index_count) * 2, 4);
        if (r.tangent_count == r.vertex_count && r.vertex_count != 0) {  // after the indices (FrameProtocol.h v25)
            clip.tangentsAt = std::uint32_t(clipTangents.size() / 4) + 1;
            clipTangents.resize(clipTangents.size() + std::size_t(r.vertex_count) * 4);
            std::memcpy(clipTangents.data() + clipTangents.size() - std::size_t(r.vertex_count) * 4, payload, std::size_t(r.vertex_count) * 16);
        }
        clips[r.clip_id] = std::move(clip);
        return true;
    }
    // The models' lighting (HostOptions::modelLighting): the player's, else full (desktops and the browser: no
    // difference measured on a Radeon 680M, Chrome on the Mac held 60 fps).
    int modelLevel() const { return options.modelLighting >= 0 ? std::min(options.modelLighting, 2) : 2; }
    // Whether a draw of this texture and these flags is a model lit per pixel (modelFragment).
    bool modelDraw(std::uint32_t texture, std::uint32_t flags) const {
        return modelLevel() > 0 && (flags & DK2M_DRAW_MESH_LIT) && textureMaps.count(texture) != 0 &&
               !(flags & (DK2M_DRAW_MESH_LIQUID_WATER | DK2M_DRAW_MESH_LIQUID_LAVA | DK2M_DRAW_MESH_ADDITIVE | DK2M_DRAW_MESH_SOFT_PARTICLE));
    }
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

    // Targets for the world pass (and bloom), for one size.
    std::uint32_t targetW = 0, targetH = 0;
    bool targetBloom = false;
    WGPUTexture depth = nullptr, multisample = nullptr, scene = nullptr, bloom[2] = {}, capture = nullptr;
    WGPUTextureView depthView = nullptr, multisampleView = nullptr, sceneView = nullptr, bloomView[2] = {}, captureView = nullptr;
    std::uint32_t captureW = 0, captureH = 0;

    // Textures: the game's by wire id, their names, the packs' replacements by name.
    struct Named {
        GpuTexture plain;
        std::string name;
        std::vector<std::uint8_t> pixels;  // the game's picture, kept while relief is on (a map is made from it)
        std::size_t width = 0, height = 0;
    };
    // Relief maps by texture name (HostTextures.mm's way: dk2_render/ReliefMaps.h), made off the frame.
    struct Relief { GpuTexture map; dk2::render::ReliefParams params; };
    std::unordered_map<std::string, Relief> reliefs;
    WGPURenderPipeline reliefMesh[3] = {};  // opaque, by depth mode: meshReliefVertex/meshReliefFragment
    std::unordered_map<std::uint32_t, Named> textures;
    struct Replacement { GpuTexture texture; bool loading = false; };
    std::unordered_map<std::string, Replacement> replacements;
    std::vector<std::unordered_map<std::string, std::string>> files;  // each pack's files by lower-case name
    bool announced = false;
    Decoder decoder;

    std::vector<const std::uint8_t*> meshCommands, uiCommands;

    ~Impl() {
        for (auto& [id, t] : textures) t.plain.release();
        for (auto& [name, r] : replacements) r.texture.release();
        for (auto& [name, r] : reliefs) r.map.release();
        white.release();
        maskAtlas.release();
        if (maskSamplesView) wgpuTextureViewRelease(maskSamplesView);
        if (maskSamples) wgpuTextureRelease(maskSamples);
        if (maskPipeline) wgpuRenderPipelineRelease(maskPipeline);
        releaseTargets();
        if (captureView) wgpuTextureViewRelease(captureView);
        if (capture) wgpuTextureRelease(capture);
        for (Buffer* b : {&camera, &header, &lights, &draws, &vertices, &indices, &uiVertices, &uiIndices, &frameSize, &clipTangentBuffer, &posedTangents})
            if (b->buffer) wgpuBufferRelease(b->buffer);
        for (auto& row : mesh)
            for (WGPURenderPipeline p : row)
                if (p) wgpuRenderPipelineRelease(p);
        for (WGPURenderPipeline p : reliefMesh)
            if (p) wgpuRenderPipelineRelease(p);
        for (auto& row : modelMesh)
            for (WGPURenderPipeline p : row)
                if (p) wgpuRenderPipelineRelease(p);
        if (uiPipeline) wgpuRenderPipelineRelease(uiPipeline);
        for (WGPURenderPipeline p : bloomPipelines)
            if (p) wgpuRenderPipelineRelease(p);
        for (WGPUBindGroupLayout l : {worldLayout, textureLayout, uiLayout, bloomLayout})
            if (l) wgpuBindGroupLayoutRelease(l);
        if (sampler) wgpuSamplerRelease(sampler);
        if (clampSampler) wgpuSamplerRelease(clampSampler);
        if (surface) wgpuSurfaceRelease(surface);
        if (queue) wgpuQueueRelease(queue);
        if (device) wgpuDeviceRelease(device);
        if (adapter) wgpuAdapterRelease(adapter);
        if (instance) wgpuInstanceRelease(instance);
    }

    void releaseTargets() {
        for (WGPUTextureView* v : {&depthView, &multisampleView, &sceneView, &bloomView[0], &bloomView[1]})
            if (*v) { wgpuTextureViewRelease(*v); *v = nullptr; }
        for (WGPUTexture* t : {&depth, &multisample, &scene, &bloom[0], &bloom[1]})
            if (*t) { wgpuTextureDestroy(*t); wgpuTextureRelease(*t); *t = nullptr; }
    }

    WGPUTexture newTarget(WGPUTextureFormat format, std::uint32_t w, std::uint32_t h, WGPUTextureUsage usage, std::uint32_t samples = 1) {
        WGPUTextureDescriptor d = WGPU_TEXTURE_DESCRIPTOR_INIT;
        d.usage = usage;
        d.size = {w, h, 1};
        d.format = format;
        d.sampleCount = samples;
        return wgpuDeviceCreateTexture(device, &d);
    }
    WGPUTextureView viewOf(WGPUTexture t) { return t ? wgpuTextureCreateView(t, nullptr) : nullptr; }

    bool targets(std::uint32_t w, std::uint32_t h) {
        if (depth && targetW == w && targetH == h && targetBloom == options.bloom) return true;
        releaseTargets();
        targetW = w;
        targetH = h;
        targetBloom = options.bloom;
        const std::uint32_t samples = std::uint32_t(options.sampleCount);
        depth = newTarget(kDepthFormat, w, h, WGPUTextureUsage_RenderAttachment, samples);
        depthView = viewOf(depth);
        if (samples > 1) {
            multisample = newTarget(kColorFormat, w, h, WGPUTextureUsage_RenderAttachment, samples);
            multisampleView = viewOf(multisample);
        }
        if (options.bloom) {
            const WGPUTextureUsage drawnAndRead = WGPUTextureUsage_RenderAttachment | WGPUTextureUsage_TextureBinding;
            scene = newTarget(kColorFormat, w, h, drawnAndRead);
            sceneView = viewOf(scene);
            for (int i = 0; i < 2; ++i) {
                bloom[i] = newTarget(kColorFormat, std::max(1u, w / 2), std::max(1u, h / 2), drawnAndRead);
                bloomView[i] = viewOf(bloom[i]);
            }
        }
        return depth != nullptr && (samples == 1 || multisample) && (!options.bloom || (scene && bloom[0] && bloom[1]));
    }

    // A buffer of at least `size` bytes (grown by half again), `usage` plus CopyDst.
    // `churn` (DK2_BUFFER_CHURN=1, for the kept draws' three): made anew every time, to try what a grown buffer needs.
    WGPUBuffer ensure(Buffer& b, std::size_t size, WGPUBufferUsage usage, bool churn = false) {
        size = std::max<std::size_t>(align(size, 16), 16);
        if (b.buffer && b.size >= size && !churn) return b.buffer;
        if (b.buffer) wgpuBufferRelease(b.buffer);
        ++b.made;
        WGPUBufferDescriptor d = WGPU_BUFFER_DESCRIPTOR_INIT;
        d.size = b.size = align(size + size / 2, 256);
        d.usage = usage | WGPUBufferUsage_CopyDst;
        b.buffer = wgpuDeviceCreateBuffer(device, &d);
        return b.buffer;
    }
    void write(Buffer& b, std::size_t offset, const void* data, std::size_t size) {
        if (size > 0) wgpuQueueWriteBuffer(queue, b.buffer, offset, data, size);  // callers pass whole words
    }

    // A texture with its box mip chain (the Metal host's newTexture), BGRA8.
    GpuTexture newTexture(std::size_t width, std::size_t height, const std::uint8_t* bgra, std::size_t pitch) {
        GpuTexture t;
        std::uint32_t levels = 1;
        for (std::size_t s = std::max(width, height); s > 1; s /= 2) ++levels;
        WGPUTextureDescriptor d = WGPU_TEXTURE_DESCRIPTOR_INIT;
        d.usage = WGPUTextureUsage_TextureBinding | WGPUTextureUsage_CopyDst;
        d.size = {std::uint32_t(width), std::uint32_t(height), 1};
        d.format = kColorFormat;
        d.mipLevelCount = levels;
        t.texture = wgpuDeviceCreateTexture(device, &d);
        if (!t.texture) return t;
        std::vector<std::uint8_t> level(bgra, bgra + pitch * height), next;
        std::size_t w = width, h = height, rowPitch = pitch;
        for (std::uint32_t mip = 0; mip < levels; ++mip) {
            WGPUTexelCopyTextureInfo dst = WGPU_TEXEL_COPY_TEXTURE_INFO_INIT;
            dst.texture = t.texture;
            dst.mipLevel = mip;
            WGPUTexelCopyBufferLayout layout = WGPU_TEXEL_COPY_BUFFER_LAYOUT_INIT;
            layout.bytesPerRow = std::uint32_t(rowPitch);
            layout.rowsPerImage = std::uint32_t(h);
            const WGPUExtent3D size{std::uint32_t(w), std::uint32_t(h), 1};
            wgpuQueueWriteTexture(queue, &dst, level.data(), rowPitch * h, &layout, &size);
            if (mip + 1 == levels) break;
            const std::size_t nw = std::max<std::size_t>(w / 2, 1), nh = std::max<std::size_t>(h / 2, 1);
            next.resize(nw * nh * 4);
            for (std::size_t y = 0; y < nh; ++y) {
                const std::uint8_t* r0 = level.data() + std::min(y * 2, h - 1) * rowPitch;
                const std::uint8_t* r1 = level.data() + std::min(y * 2 + 1, h - 1) * rowPitch;
                for (std::size_t x = 0; x < nw; ++x) {
                    const std::size_t x0 = std::min(x * 2, w - 1) * 4, x1 = std::min(x * 2 + 1, w - 1) * 4;
                    for (int c = 0; c < 4; ++c) next[(y * nw + x) * 4 + c] = std::uint8_t((r0[x0 + c] + r0[x1 + c] + r1[x0 + c] + r1[x1 + c] + 2) / 4);
                }
            }
            level.swap(next);
            w = nw;
            h = nh;
            rowPitch = w * 4;
        }
        t.view = wgpuTextureCreateView(t.texture, nullptr);
        WGPUBindGroupEntry e = WGPU_BIND_GROUP_ENTRY_INIT;
        e.binding = 0;
        e.textureView = t.view;
        WGPUBindGroupDescriptor g = WGPU_BIND_GROUP_DESCRIPTOR_INIT;
        g.layout = textureLayout;
        g.entryCount = 1;
        g.entries = &e;
        t.group = wgpuDeviceCreateBindGroup(device, &g);
        return t;
    }

    void setName(Named& t, const std::string& name) {
        t.name = name;
        ++textureEpoch;
        requestRelief(t);
        if (name.empty() || files.empty()) return;
        const auto [it, added] = replacements.try_emplace(name);
        if (!added) return;
        std::string path;
        const std::string file = dk2::data::lower(fileName(name));
        for (const auto& f : files)
            if (const auto found = f.find(file); found != f.end()) { path = found->second; break; }
        if (path.empty()) return;
        it->second.loading = true;
        decoder.request(name, [path](Decoder::Done& d) { return decode(path, d.bgra, d.width, d.height); });
    }

    // A relief map for a named texture its config gives relief: a pack's <name>_n.png, else made from
    // the pack's picture or the game's (dk2_render/ReliefMaps.h); not kept between runs here.
    void requestRelief(const Named& t) {
        if (!options.relief.on() || t.name.empty() || reliefs.count(t.name)) return;
        const std::optional<dk2::render::ReliefParams> params = options.relief.lookup(dk2::data::lower(t.name));
        if (!params) return;
        reliefs[t.name] = {GpuTexture{}, *params};
        dk2::render::ReliefSources s;
        const std::string ownFile = dk2::data::lower(fileName(t.name + "_n")), glossFile = dk2::data::lower(fileName(t.name + "_s")),
                          file = dk2::data::lower(fileName(t.name));
        for (const auto& f : files) {
            if (s.own.empty()) if (const auto it = f.find(ownFile); it != f.end()) s.own = it->second;
            if (s.glossy.empty()) if (const auto it = f.find(glossFile); it != f.end()) s.glossy = it->second;
            if (s.replacement.empty()) if (const auto it = f.find(file); it != f.end()) s.replacement = it->second;
        }
        s.pixels = t.pixels;
        s.width = t.width;
        s.height = t.height;
        decoder.request(t.name, [s = std::move(s)](Decoder::Done& d) {
            d.bgra = dk2::render::buildReliefMap(s, decode, nullptr, d.width, d.height);
            return !d.bgra.empty();
        }, true);
    }
    // A kept draw let go: its uniforms' place is free; its place in the buffers is waste until they are packed again.
    void dropKept(std::unordered_map<std::uint32_t, KeptDraw>::iterator it) {
        for (KeptDraw*& drawn : meshKept)  // named earlier in this very frame: not drawn after all
            if (drawn == &it->second) drawn = &gone;
        keptSpareSlots.push_back(it->second.slot);
        if (it->second.placed) keptWaste += it->second.vertexRoom;
        kept.erase(it);
    }
    KeptDraw gone;  // what a draw dropped within the frame that named it points at (no bytes: passed over)

    const Relief* findRelief(std::uint32_t wireId) const {
        const auto it = textures.find(wireId);
        if (it == textures.end() || it->second.name.empty()) return nullptr;
        const auto r = reliefs.find(it->second.name);
        return r != reliefs.end() && r->second.map.group ? &r->second : nullptr;
    }

    // Decoded replacements and relief maps take over.
    // Decoded replacements and relief maps take over, `budget` bytes of them a frame (the rest the next):
    // each upload holds its staging copy until the frame is submitted, and a pack's first frame would
    // otherwise ask for hundreds of megabytes at once (a laptop already short of memory loses the device).
    std::deque<Decoder::Done> arrived;
    std::atomic<bool> lost{false};  // the device: out of memory, a driver reset (deviceLostCallbackInfo)
    std::string lostWhy;
    void land(std::size_t budget = 48u << 20) {
        for (Decoder::Done& d : decoder.take()) arrived.push_back(std::move(d));
        for (std::size_t spent = 0; !arrived.empty() && spent < budget; arrived.pop_front()) {
            Decoder::Done& d = arrived.front();
            ++textureEpoch;  // what an id draws with changes: the kept draws' uniforms are made again
            spent += d.bgra.size() * 4 / 3;
            if (d.relief) {
                const auto it = reliefs.find(d.name);
                if (it == reliefs.end()) continue;  // dropped meanwhile (setRelief)
                it->second.map.release();
                if (d.ok) it->second.map = newTexture(d.width, d.height, d.bgra.data(), d.width * 4);
                continue;
            }
            Replacement& r = replacements[d.name];
            r.loading = false;
            if (!d.ok) continue;
            r.texture.release();
            r.texture = newTexture(d.width, d.height, d.bgra.data(), d.width * 4);
            r.texture.repeats = edgesMeet(d.bgra.data(), d.width, d.height, d.width * 4);
        }
    }

    const GpuTexture& texture(std::uint32_t wireId) const {
        if (wireId == DK2M_SHADOW_MASK_TEXTURE && maskAtlas.group) return maskAtlas;
        const auto it = textures.find(wireId);
        if (wireId == 0 || it == textures.end()) return white;
        if (!it->second.name.empty())
            if (const auto r = replacements.find(it->second.name); r != replacements.end() && r->second.texture.group) return r->second.texture;
        return it->second.plain.group ? it->second.plain : white;
    }
};

namespace {

WGPUShaderModule shaderModule(WGPUDevice device, const std::string& source) {
    WGPUShaderSourceWGSL wgsl = WGPU_SHADER_SOURCE_WGSL_INIT;
    wgsl.code = WGPUStringView{source.data(), source.size()};
    WGPUShaderModuleDescriptor d = WGPU_SHADER_MODULE_DESCRIPTOR_INIT;
    d.nextInChain = &wgsl.chain;
    return wgpuDeviceCreateShaderModule(device, &d);
}

WGPUBindGroupLayoutEntry bufferEntry(std::uint32_t binding, WGPUShaderStage stages, WGPUBufferBindingType type) {
    WGPUBindGroupLayoutEntry e = WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT;
    e.binding = binding;
    e.visibility = stages;
    e.buffer.type = type;
    return e;
}
WGPUBindGroupLayoutEntry textureEntry(std::uint32_t binding, WGPUShaderStage stages) {
    WGPUBindGroupLayoutEntry e = WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT;
    e.binding = binding;
    e.visibility = stages;
    e.texture.sampleType = WGPUTextureSampleType_Float;
    e.texture.viewDimension = WGPUTextureViewDimension_2D;
    return e;
}
WGPUBindGroupLayoutEntry samplerEntry(std::uint32_t binding, WGPUShaderStage stages) {
    WGPUBindGroupLayoutEntry e = WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT;
    e.binding = binding;
    e.visibility = stages;
    e.sampler.type = WGPUSamplerBindingType_Filtering;
    return e;
}
WGPUBindGroupLayout layout(WGPUDevice device, const std::vector<WGPUBindGroupLayoutEntry>& entries) {
    WGPUBindGroupLayoutDescriptor d = WGPU_BIND_GROUP_LAYOUT_DESCRIPTOR_INIT;
    d.entryCount = entries.size();
    d.entries = entries.data();
    return wgpuDeviceCreateBindGroupLayout(device, &d);
}

}  // namespace

HostCore::HostCore() : impl_(std::make_unique<Impl>()) {}
HostCore::~HostCore() = default;

std::unique_ptr<HostCore> HostCore::create(void* window, const HostOptions& options, std::string& error) {
    std::unique_ptr<HostCore> core(new HostCore());
    Impl& m = *core->impl_;
    m.options = options;
    m.options.sampleCount = options.sampleCount >= 4 ? 4 : 1;  // WebGPU: 1 or 4
    m.options.rtShadows = false;                                // no ray tracing in WebGPU
#if !defined(__EMSCRIPTEN__)
    if (std::getenv("FLAMETAL_WGPU_LOG") != nullptr) {  // wgpu-native's own log on stderr (a GPU or driver that will not start)
        wgpuSetLogCallback([](WGPULogLevel level, WGPUStringView message, void*) {
            std::fprintf(stderr, "WGPU %d: %.*s\n", int(level), int(message.length == WGPU_STRLEN ? std::strlen(message.data) : message.length), message.data);
        }, nullptr);
        wgpuSetLogLevel(std::string(std::getenv("FLAMETAL_WGPU_LOG")) == "trace" ? WGPULogLevel_Trace : WGPULogLevel_Info);
    }
#endif
    // The instance and the window's surface; on a second try (below) also with the drivers wgpu hides
    // as not yet conformant (Asahi Linux's Vulkan on Apple silicon: wgpu would fall back to GL there,
    // which cannot draw into an SDL window).
    const auto open = [&](bool noncompliantToo) {
        if (m.surface) { wgpuSurfaceRelease(m.surface); m.surface = nullptr; }
        if (m.instance) { wgpuInstanceRelease(m.instance); m.instance = nullptr; }
#if defined(__EMSCRIPTEN__)
        (void)noncompliantToo;
        m.instance = wgpuCreateInstance(nullptr);
#else
        WGPUInstanceExtras extras = {};
        extras.chain.sType = static_cast<WGPUSType>(WGPUSType_InstanceExtras);
        extras.flags = noncompliantToo ? WGPUInstanceFlag_AllowUnderlyingNoncompliantAdapter : WGPUInstanceFlag_Empty;
        WGPUInstanceDescriptor descriptor = WGPU_INSTANCE_DESCRIPTOR_INIT;
        descriptor.nextInChain = &extras.chain;
        m.instance = wgpuCreateInstance(&descriptor);
#endif
        if (!m.instance) { error = "WebGPU: no instance"; return false; }
        if (window != nullptr) {
            m.surface = createSurface(m.instance, window, error);
            if (!m.surface) return false;
        }
        return true;
    };
    if (!open(false)) return nullptr;
#if defined(__EMSCRIPTEN__)
    // In the browser the page asks for the device before the game starts (web/shell.html: requestDevice
    // is a promise, and the game's thread may not wait on one); the surface needs no adapter there.
    m.device = emscripten_webgpu_get_device();
    if (!m.device) { error = "WebGPU: no device"; return nullptr; }
#else
    // The adapter and the device: wgpu-native answers at once.
    WGPURequestAdapterOptions adapterOptions = WGPU_REQUEST_ADAPTER_OPTIONS_INIT;
    adapterOptions.compatibleSurface = m.surface;
    adapterOptions.powerPreference = WGPUPowerPreference_HighPerformance;
    WGPURequestAdapterCallbackInfo adapterCallback = WGPU_REQUEST_ADAPTER_CALLBACK_INFO_INIT;
    adapterCallback.mode = WGPUCallbackMode_AllowSpontaneous;
    std::string why;  // the implementation's own words when there is none
    adapterCallback.callback = [](WGPURequestAdapterStatus status, WGPUAdapter adapter, WGPUStringView message, void* out, void* whyOut) {
        if (status == WGPURequestAdapterStatus_Success) *static_cast<WGPUAdapter*>(out) = adapter;
        else if (message.data) *static_cast<std::string*>(whyOut) = std::string(message.data, message.length == WGPU_STRLEN ? std::strlen(message.data) : message.length);
    };
    adapterCallback.userdata1 = &m.adapter;
    adapterCallback.userdata2 = &why;
    for (const bool noncompliantToo : {false, true}) {
        if (noncompliantToo && !open(true)) return nullptr;
        adapterOptions.compatibleSurface = m.surface;
        wgpuInstanceRequestAdapter(m.instance, &adapterOptions, adapterCallback);
        for (int i = 0; i < 1000 && !m.adapter; ++i) wgpuInstanceProcessEvents(m.instance);
        if (m.adapter) break;
    }
    if (!m.adapter) { error = "WebGPU: no adapter" + (why.empty() ? std::string() : " (" + why + ")"); return nullptr; }
    {  // which GPU and driver, said once: a capture with no window may get another backend than the game in its window
       // does (Asahi Linux: OpenGL for a capture, where the shadow masks' pass leaves magenta squares; Vulkan in a window)
        WGPUAdapterInfo info = WGPU_ADAPTER_INFO_INIT;
        if (wgpuAdapterGetInfo(m.adapter, &info) == WGPUStatus_Success) {
            const auto text = [](WGPUStringView v) { return v.data ? std::string(v.data, v.length == WGPU_STRLEN ? std::strlen(v.data) : v.length) : std::string(); };
            std::fprintf(stderr, "NATIVE_HOST adapter %s | %s | vendor %#x backend %d\n", text(info.device).c_str(), text(info.description).c_str(),
                         unsigned(info.vendorID), int(info.backendType));
            wgpuAdapterInfoFreeMembers(info);
        }
    }
    WGPUDeviceDescriptor deviceDescriptor = WGPU_DEVICE_DESCRIPTOR_INIT;
    deviceDescriptor.deviceLostCallbackInfo.mode = WGPUCallbackMode_AllowSpontaneous;
    deviceDescriptor.deviceLostCallbackInfo.callback = [](WGPUDevice const*, WGPUDeviceLostReason reason, WGPUStringView message, void* impl, void*) {
        if (reason == WGPUDeviceLostReason_Destroyed || reason == WGPUDeviceLostReason_CallbackCancelled) return;  // our own end
        auto& m = *static_cast<HostCore::Impl*>(impl);
        m.lostWhy = message.data ? std::string(message.data, message.length == WGPU_STRLEN ? std::strlen(message.data) : message.length) : "";
        m.lost = true;
    };
    deviceDescriptor.deviceLostCallbackInfo.userdata1 = &m;
    deviceDescriptor.uncapturedErrorCallbackInfo.callback = [](WGPUDevice const*, WGPUErrorType type, WGPUStringView message, void*, void*) {
        std::fprintf(stderr, "NATIVE_WEBGPU error %d: %.*s\n", int(type), int(message.length == WGPU_STRLEN ? std::strlen(message.data) : message.length),
                     message.data);
    };
    WGPURequestDeviceCallbackInfo deviceCallback = WGPU_REQUEST_DEVICE_CALLBACK_INFO_INIT;
    deviceCallback.mode = WGPUCallbackMode_AllowSpontaneous;
    deviceCallback.callback = [](WGPURequestDeviceStatus status, WGPUDevice device, WGPUStringView, void* out, void*) {
        if (status == WGPURequestDeviceStatus_Success) *static_cast<WGPUDevice*>(out) = device;
    };
    deviceCallback.userdata1 = &m.device;
    wgpuAdapterRequestDevice(m.adapter, &deviceDescriptor, deviceCallback);
    for (int i = 0; i < 1000 && !m.device; ++i) wgpuInstanceProcessEvents(m.instance);
    if (!m.device) { error = "WebGPU: no device"; return nullptr; }
#endif
    m.queue = wgpuDeviceGetQueue(m.device);
    if (m.lost) { error = "WebGPU: the device was lost at once (" + m.lostWhy + ")"; return nullptr; }
    if (m.surface) {
        WGPUSurfaceCapabilities caps = WGPU_SURFACE_CAPABILITIES_INIT;
        if (wgpuSurfaceGetCapabilities(m.surface, m.adapter, &caps) == WGPUStatus_Success && caps.formatCount > 0) {
            m.surfaceFormat = caps.formats[0];
            for (std::size_t i = 0; i < caps.formatCount; ++i)  // the Metal host's format when offered: the same arithmetic
                if (caps.formats[i] == kColorFormat) m.surfaceFormat = kColorFormat;
            for (std::size_t i = 0; i < caps.presentModeCount; ++i) {
                if (caps.presentModes[i] == WGPUPresentMode_Mailbox) m.uncapped = WGPUPresentMode_Mailbox;  // no tearing
                else if (caps.presentModes[i] == WGPUPresentMode_Immediate && m.uncapped != WGPUPresentMode_Mailbox) m.uncapped = WGPUPresentMode_Immediate;
            }
            wgpuSurfaceCapabilitiesFreeMembers(caps);
        }
    }

    // Shaders: one file, three modules (their bindings reuse numbers).
    const std::string source = kWgslSource;
    const std::size_t uiAt = source.find("//==== UI"), bloomAt = source.find("//==== BLOOM");
    WGPUShaderModule world = shaderModule(m.device, source.substr(0, uiAt));
    WGPUShaderModule ui = shaderModule(m.device, source.substr(uiAt, bloomAt - uiAt));
    const std::size_t poseAt = source.find("//==== POSE");
    WGPUShaderModule bloomModule = shaderModule(m.device, source.substr(bloomAt, poseAt - bloomAt));
    const std::size_t maskAt = source.find("//==== MASK");
    WGPUShaderModule poseModule = shaderModule(m.device, source.substr(poseAt, maskAt - poseAt));
    WGPUShaderModule maskModule = shaderModule(m.device, source.substr(maskAt));
    if (!world || !ui || !bloomModule || !poseModule || !maskModule) { error = "WebGPU: shaders"; return nullptr; }
    {  // the pass that poses models (poseClips)
        const WGPUShaderStage c = WGPUShaderStage_Compute;
        m.poseLayout = layout(m.device, {bufferEntry(0, c, WGPUBufferBindingType_ReadOnlyStorage), bufferEntry(1, c, WGPUBufferBindingType_ReadOnlyStorage),
                                         bufferEntry(2, c, WGPUBufferBindingType_ReadOnlyStorage), bufferEntry(3, c, WGPUBufferBindingType_ReadOnlyStorage),
                                         bufferEntry(4, c, WGPUBufferBindingType_Storage), bufferEntry(5, c, WGPUBufferBindingType_Uniform),
                                         bufferEntry(6, c, WGPUBufferBindingType_ReadOnlyStorage), bufferEntry(7, c, WGPUBufferBindingType_Storage)});
        WGPUPipelineLayoutDescriptor pl = WGPU_PIPELINE_LAYOUT_DESCRIPTOR_INIT;
        pl.bindGroupLayoutCount = 1;
        pl.bindGroupLayouts = &m.poseLayout;
        WGPUPipelineLayout poseLayout = wgpuDeviceCreatePipelineLayout(m.device, &pl);
        WGPUComputePipelineDescriptor d = WGPU_COMPUTE_PIPELINE_DESCRIPTOR_INIT;
        d.layout = poseLayout;
        d.compute.module = poseModule;
        d.compute.entryPoint = text("poseClips");
        m.posePipeline = wgpuDeviceCreateComputePipeline(m.device, &d);
        wgpuPipelineLayoutRelease(poseLayout);
        if (!m.posePipeline) { error = "WebGPU: the pose pipeline"; return nullptr; }
    }

    const WGPUShaderStage vf = WGPUShaderStage_Vertex | WGPUShaderStage_Fragment;
    m.worldLayout = layout(m.device, {bufferEntry(0, vf, WGPUBufferBindingType_Uniform), bufferEntry(1, vf, WGPUBufferBindingType_ReadOnlyStorage),
                                      bufferEntry(2, vf, WGPUBufferBindingType_ReadOnlyStorage), bufferEntry(3, vf, WGPUBufferBindingType_ReadOnlyStorage),
                                      bufferEntry(4, vf, WGPUBufferBindingType_ReadOnlyStorage), samplerEntry(5, WGPUShaderStage_Fragment),
                                      textureEntry(6, WGPUShaderStage_Fragment), samplerEntry(7, WGPUShaderStage_Fragment),
                                      bufferEntry(8, WGPUShaderStage_Vertex, WGPUBufferBindingType_ReadOnlyStorage),
                                      textureEntry(9, WGPUShaderStage_Fragment)});
    m.textureLayout = layout(m.device, {textureEntry(0, WGPUShaderStage_Fragment)});
    m.uiLayout = layout(m.device, {bufferEntry(0, WGPUShaderStage_Vertex, WGPUBufferBindingType_Uniform), samplerEntry(1, WGPUShaderStage_Fragment)});
    m.bloomLayout = layout(m.device, {textureEntry(0, WGPUShaderStage_Fragment), textureEntry(1, WGPUShaderStage_Fragment),
                                      samplerEntry(2, WGPUShaderStage_Fragment)});

    const auto pipelineLayout = [&](std::vector<WGPUBindGroupLayout> groups) {
        WGPUPipelineLayoutDescriptor d = WGPU_PIPELINE_LAYOUT_DESCRIPTOR_INIT;
        d.bindGroupLayoutCount = groups.size();
        d.bindGroupLayouts = groups.data();
        return wgpuDeviceCreatePipelineLayout(m.device, &d);
    };
    WGPUPipelineLayout worldPipelineLayout = pipelineLayout({m.worldLayout, m.textureLayout});
    WGPUPipelineLayout reliefPipelineLayout = pipelineLayout({m.worldLayout, m.textureLayout, m.textureLayout});  // + the relief map
    WGPUPipelineLayout modelPipelineLayout = pipelineLayout({m.worldLayout, m.textureLayout, m.textureLayout, m.textureLayout});  // + normal, surface maps
    WGPUPipelineLayout uiPipelineLayout = pipelineLayout({m.uiLayout, m.textureLayout});
    WGPUPipelineLayout bloomPipelineLayout = pipelineLayout({m.bloomLayout});
    {  // the pass that draws the game's shadow masks
        m.maskLayout = layout(m.device, {bufferEntry(0, WGPUShaderStage_Vertex, WGPUBufferBindingType_ReadOnlyStorage),
                                         bufferEntry(1, WGPUShaderStage_Vertex, WGPUBufferBindingType_ReadOnlyStorage),
                                         samplerEntry(2, WGPUShaderStage_Fragment)});
        WGPUPipelineLayout maskPipelineLayout = pipelineLayout({m.maskLayout, m.textureLayout});
        WGPUColorTargetState color = WGPU_COLOR_TARGET_STATE_INIT;
        color.format = kColorFormat;
        WGPUFragmentState fragment = WGPU_FRAGMENT_STATE_INIT;
        fragment.module = maskModule;
        fragment.entryPoint = text("maskFragment");
        fragment.targetCount = 1;
        fragment.targets = &color;
        WGPURenderPipelineDescriptor d = WGPU_RENDER_PIPELINE_DESCRIPTOR_INIT;
        d.layout = maskPipelineLayout;
        d.vertex.module = maskModule;
        d.vertex.entryPoint = text("maskVertex");
        d.primitive.topology = WGPUPrimitiveTopology_TriangleList;
        d.multisample.count = kMaskSamples;
        d.fragment = &fragment;
        m.maskPipeline = wgpuDeviceCreateRenderPipeline(m.device, &d);
        wgpuPipelineLayoutRelease(maskPipelineLayout);
        wgpuShaderModuleRelease(maskModule);
        const std::uint32_t atlas = kMaskCell * DK2M_SHADOW_MASK_CELLS;
        m.maskAtlas.texture = m.newTarget(kColorFormat, atlas, atlas, WGPUTextureUsage_RenderAttachment | WGPUTextureUsage_TextureBinding);
        m.maskAtlas.view = m.viewOf(m.maskAtlas.texture);
        m.maskSamples = m.newTarget(kColorFormat, atlas, atlas, WGPUTextureUsage_RenderAttachment, kMaskSamples);
        m.maskSamplesView = m.viewOf(m.maskSamples);
        if (!m.maskPipeline || !m.maskAtlas.view || !m.maskSamplesView) { error = "WebGPU: the shadow masks' pass"; return nullptr; }
        WGPUBindGroupEntry e = WGPU_BIND_GROUP_ENTRY_INIT;
        e.binding = 0;
        e.textureView = m.maskAtlas.view;
        WGPUBindGroupDescriptor g = WGPU_BIND_GROUP_DESCRIPTOR_INIT;
        g.layout = m.textureLayout;
        g.entryCount = 1;
        g.entries = &e;
        m.maskAtlas.group = wgpuDeviceCreateBindGroup(m.device, &g);
    }

    WGPUBlendState alphaBlend = WGPU_BLEND_STATE_INIT, additive = WGPU_BLEND_STATE_INIT;
    alphaBlend.color = {WGPUBlendOperation_Add, WGPUBlendFactor_SrcAlpha, WGPUBlendFactor_OneMinusSrcAlpha};
    alphaBlend.alpha = {WGPUBlendOperation_Add, WGPUBlendFactor_One, WGPUBlendFactor_OneMinusSrcAlpha};
    additive.color = {WGPUBlendOperation_Add, WGPUBlendFactor_One, WGPUBlendFactor_One};
    additive.alpha = {WGPUBlendOperation_Add, WGPUBlendFactor_One, WGPUBlendFactor_One};
    for (int blend = 0; blend < 3; ++blend)
        for (int depthMode = 0; depthMode < 3; ++depthMode) {
            WGPUColorTargetState color = WGPU_COLOR_TARGET_STATE_INIT;
            color.format = kColorFormat;
            color.blend = blend == 1 ? &alphaBlend : blend == 2 ? &additive : nullptr;
            WGPUFragmentState fragment = WGPU_FRAGMENT_STATE_INIT;
            fragment.module = world;
            fragment.entryPoint = text("meshFragment");
            fragment.targetCount = 1;
            fragment.targets = &color;
            WGPUDepthStencilState depthState = WGPU_DEPTH_STENCIL_STATE_INIT;
            depthState.format = kDepthFormat;
            depthState.depthWriteEnabled = depthMode == 2 ? WGPUOptionalBool_True : WGPUOptionalBool_False;
            depthState.depthCompare = depthMode == 0 ? WGPUCompareFunction_Always : WGPUCompareFunction_LessEqual;
            WGPURenderPipelineDescriptor d = WGPU_RENDER_PIPELINE_DESCRIPTOR_INIT;
            d.layout = worldPipelineLayout;
            d.vertex.module = world;
            d.vertex.entryPoint = text("meshVertex");
            d.primitive.topology = WGPUPrimitiveTopology_TriangleList;
            d.primitive.frontFace = WGPUFrontFace_CW;  // the Metal host's winding
            d.primitive.cullMode = blend == 0 ? WGPUCullMode_Back : WGPUCullMode_None;  // blended surfaces show both sides
            d.depthStencil = &depthState;
            d.multisample.count = std::uint32_t(m.options.sampleCount);
            d.fragment = &fragment;
            m.mesh[blend][depthMode] = wgpuDeviceCreateRenderPipeline(m.device, &d);
            if (!m.mesh[blend][depthMode]) { error = "WebGPU: the world's pipelines"; return nullptr; }
            if (blend < 2) {  // a model with surface maps: solid or cut out, its lights per pixel
                WGPUConstantEntry cutout = WGPU_CONSTANT_ENTRY_INIT;
                cutout.key = text("modelCutout");
                cutout.value = blend == 1 ? 1.0 : 0.0;
                fragment.constantCount = 1;
                fragment.constants = &cutout;
                fragment.entryPoint = text("modelFragment");
                d.vertex.entryPoint = text("modelVertex");
                d.layout = modelPipelineLayout;
                m.modelMesh[blend][depthMode] = wgpuDeviceCreateRenderPipeline(m.device, &d);
                fragment.constantCount = 0;
                fragment.constants = nullptr;
                if (!m.modelMesh[blend][depthMode]) { error = "WebGPU: the model pipelines"; return nullptr; }
            }
            if (blend == 0) {  // relief: opaque only, its own lights per pixel
                fragment.entryPoint = text("meshReliefFragment");
                d.vertex.entryPoint = text("meshReliefVertex");
                d.layout = reliefPipelineLayout;
                m.reliefMesh[depthMode] = wgpuDeviceCreateRenderPipeline(m.device, &d);
                if (!m.reliefMesh[depthMode]) { error = "WebGPU: the relief pipelines"; return nullptr; }
            }
        }
    {
        WGPUVertexAttribute attributes[3] = {WGPU_VERTEX_ATTRIBUTE_INIT, WGPU_VERTEX_ATTRIBUTE_INIT, WGPU_VERTEX_ATTRIBUTE_INIT};
        attributes[0] = {nullptr, WGPUVertexFormat_Float32x2, 0, 0};
        attributes[1] = {nullptr, WGPUVertexFormat_Float32x2, 8, 1};
        attributes[2] = {nullptr, WGPUVertexFormat_Unorm8x4, 16, 2};
        WGPUVertexBufferLayout vertexLayout = WGPU_VERTEX_BUFFER_LAYOUT_INIT;
        vertexLayout.arrayStride = sizeof(DK2MUiVertex);
        vertexLayout.attributeCount = 3;
        vertexLayout.attributes = attributes;
        WGPUColorTargetState color = WGPU_COLOR_TARGET_STATE_INIT;
        color.format = kColorFormat;
        color.blend = &alphaBlend;
        WGPUFragmentState fragment = WGPU_FRAGMENT_STATE_INIT;
        fragment.module = ui;
        fragment.entryPoint = text("uiFragment");
        fragment.targetCount = 1;
        fragment.targets = &color;
        WGPURenderPipelineDescriptor d = WGPU_RENDER_PIPELINE_DESCRIPTOR_INIT;
        d.layout = uiPipelineLayout;
        d.vertex.module = ui;
        d.vertex.entryPoint = text("uiVertex");
        d.vertex.bufferCount = 1;
        d.vertex.buffers = &vertexLayout;
        d.primitive.topology = WGPUPrimitiveTopology_TriangleList;
        d.fragment = &fragment;
        m.uiPipeline = wgpuDeviceCreateRenderPipeline(m.device, &d);
    }
    const char* const bloomFragments[4] = {"bloomThreshold", "bloomBlurHorizontal", "bloomBlurVertical", "bloomComposite"};
    for (int i = 0; i < 4; ++i) {
        WGPUColorTargetState color = WGPU_COLOR_TARGET_STATE_INIT;
        color.format = kColorFormat;
        WGPUFragmentState fragment = WGPU_FRAGMENT_STATE_INIT;
        fragment.module = bloomModule;
        fragment.entryPoint = text(bloomFragments[i]);
        fragment.targetCount = 1;
        fragment.targets = &color;
        WGPURenderPipelineDescriptor d = WGPU_RENDER_PIPELINE_DESCRIPTOR_INIT;
        d.layout = bloomPipelineLayout;
        d.vertex.module = bloomModule;
        d.vertex.entryPoint = text("screenVertex");
        d.primitive.topology = WGPUPrimitiveTopology_TriangleList;
        d.fragment = &fragment;
        m.bloomPipelines[i] = wgpuDeviceCreateRenderPipeline(m.device, &d);
    }
    wgpuPipelineLayoutRelease(worldPipelineLayout);
    wgpuPipelineLayoutRelease(reliefPipelineLayout);
    wgpuPipelineLayoutRelease(modelPipelineLayout);
    wgpuPipelineLayoutRelease(uiPipelineLayout);
    wgpuPipelineLayoutRelease(bloomPipelineLayout);
    wgpuShaderModuleRelease(world);
    wgpuShaderModuleRelease(ui);
    wgpuShaderModuleRelease(bloomModule);
    if (!m.uiPipeline || !m.bloomPipelines[0] || !m.bloomPipelines[3]) { error = "WebGPU: pipelines"; return nullptr; }

    WGPUSamplerDescriptor s = WGPU_SAMPLER_DESCRIPTOR_INIT;
    s.minFilter = s.magFilter = WGPUFilterMode_Linear;
    s.addressModeU = s.addressModeV = WGPUAddressMode_ClampToEdge;
    m.clampSampler = wgpuDeviceCreateSampler(m.device, &s);
    s.addressModeU = s.addressModeV = WGPUAddressMode_Repeat;
    s.mipmapFilter = WGPUMipmapFilterMode_Linear;
    s.maxAnisotropy = 8;
    m.sampler = wgpuDeviceCreateSampler(m.device, &s);
    const std::uint8_t whitePixel[4] = {255, 255, 255, 255};
    m.white = m.newTexture(1, 1, whitePixel, 4);
    m.white.repeats = true;

    // The packs: mods' textures/ folders over the player's pack (the last mod's first), as the Metal host.
    std::vector<std::string> packs = options.modTextures;
    std::reverse(packs.begin(), packs.end());
    if (!options.resourcePack.empty()) packs.push_back(options.resourcePack);
    for (const std::string& pack : packs) {
        auto& files = m.files.emplace_back();
        if (DIR* dir = opendir(pack.c_str())) {
            while (const dirent* e = readdir(dir)) files.emplace(dk2::data::lower(e->d_name), pack + "/" + e->d_name);
            closedir(dir);
        }
    }
    return core;
}

void HostCore::resize(std::uint32_t pixelsW, std::uint32_t pixelsH) {
    Impl& m = *impl_;
    m.pixelsW = std::uint32_t(pixelsW * m.options.renderScale + 0.5f);
    m.pixelsH = std::uint32_t(pixelsH * m.options.renderScale + 0.5f);
}

bool HostCore::tracesShadows() const { return false; }
bool HostCore::shadowsWalls() const { return impl_->options.wallShadows; }
bool HostCore::posesClips() const { return true; }
bool HostCore::posesSkins() const { return true; }
bool HostCore::drawsShadowMasks() const { return true; }
void HostCore::setBloom(bool on) { impl_->options.bloom = on; }
bool HostCore::vsync() const { return impl_->options.vsync; }
std::string HostCore::lostReason() const {
    const Impl& m = *impl_;
    if (!m.lost) return {};
    return "The graphics device was lost" + (m.lostWhy.empty() ? std::string() : " (" + m.lostWhy + ")") +
           ". This usually means the GPU ran out of memory: close other programs, or turn HD textures off in Options.";
}
void HostCore::setVsync(bool on) {
    if (impl_->options.vsync == on) return;
    impl_->options.vsync = on;
    impl_->configuredW = impl_->configuredH = 0;  // the surface configured again with its present mode
}
void HostCore::setRtShadows(bool) {}
void HostCore::setRtStrength(float strength) { impl_->options.rtStrength = strength; }  // the walls' shadows'
void HostCore::setWallShadows(bool on) { impl_->options.wallShadows = on; }
void HostCore::setRtLights(int) {}
void HostCore::setRenderScale(float scale) { impl_->options.renderScale = std::clamp(scale, 0.25f, 2.0f); }
void HostCore::setModelLighting(int level) { impl_->options.modelLighting = level; }
void HostCore::setRelief(const dk2::render::ReliefConfig& relief) {
    Impl& m = *impl_;
    if (relief == m.options.relief) return;
    m.options.relief = relief;
    for (auto& [name, r] : m.reliefs) r.map.release();
    m.reliefs.clear();
    ++m.textureEpoch;
    for (auto& [id, t] : m.textures) m.requestRelief(t);  // (a texture uploaded while relief was off has no pixels: the pack's or none)
}

bool HostCore::submit(const DK2MClearCommand& clearIn, const DK2MCameraSetCommand& cameraIn, const std::uint8_t* bytes, std::size_t size,
                      std::uint32_t commands, std::uint32_t width, std::uint32_t height, const char* capturePath) {
    Impl& m = *impl_;
    // The walk (the Metal host's): textures at once, the rest gathered.
    DK2MClearCommand clear = clearIn;
    DK2MCameraSetCommand cameraSet = cameraIn;
    DK2MLiquidShoreCommand shore{};
    DK2MWallMapCommand wallMap{};
    const std::uint8_t* lights = nullptr;
    std::uint32_t lightCount = 0;
    std::size_t vertexBytes = 0, indexBytes = 0, uiVertexBytes = 0, uiIndexBytes = 0;
    // An inline draw into the frame: the stream's own, or a kept one's bytes (they stay put until the frame is built).
    const auto takeInline = [&](const std::uint8_t* p, std::size_t size) {
        const auto d = load<DK2MDrawMeshInlineCommand>(p);
        const std::uint64_t vertices = std::uint64_t(d.vertex_count) * sizeof(DK2MMeshVertex);
        const std::uint64_t indices = align(std::uint64_t(d.index_count) * 2, 4);
        if (d.vertex_count == 0 || d.index_count == 0 || sizeof d + vertices + indices > size) return;
        m.meshCommands.push_back(p);
        m.meshKept.push_back(nullptr);
        vertexBytes += vertices;
        indexBytes += indices;
    };
    std::size_t posedVertices = 0, poseCount = 0, boneFloats = 0;
    std::uint32_t bonesBrought = 0;  // how many matrices the last skinned draw that brought any had
    if (m.lost) return false;  // nothing more draws (lostReason says why)
    m.meshCommands.clear();
    m.meshKept.clear();
    m.maskCommands.clear();
    m.uiCommands.clear();
    m.announced = false;
    m.land();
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
                u.data_size >= std::uint64_t(u.row_pitch) * u.height && sizeof u + std::uint64_t(u.data_size) <= header.size) {
                Impl::Named& t = m.textures[u.texture_id];
                t.plain.release();
                t.plain = m.newTexture(u.width, u.height, p + sizeof u, u.row_pitch);
                ++m.textureEpoch;
                t.plain.repeats = edgesMeet(p + sizeof u, u.width, u.height, u.row_pitch);
                t.pixels.clear();
                if (m.options.relief.on()) {  // a relief map may be made from it (requestRelief)
                    t.width = u.width;
                    t.height = u.height;
                    t.pixels.resize(std::size_t(u.width) * u.height * 4);
                    for (std::uint32_t y = 0; y < u.height; ++y)
                        std::memcpy(t.pixels.data() + std::size_t(y) * u.width * 4, p + sizeof u + std::size_t(y) * u.row_pitch, std::size_t(u.width) * 4);
                }
            }
        } else if (header.type == DK2M_COMMAND_PAGE_ATLAS_MAP && header.size == sizeof header + sizeof(DK2MPageAtlasMapCommand)) {
            const auto map = load<DK2MPageAtlasMapCommand>(p + sizeof header);
            if (!m.announced) {  // the game names all its textures at once
                m.announced = true;
                for (auto& entry : m.textures) entry.second.name.clear();
            }
            m.setName(m.textures[map.textureId], std::string(map.name, strnlen(map.name, sizeof map.name)));
        } else if (header.type == DK2M_COMMAND_LIGHTS_SET && header.size >= sizeof(DK2MLightsSetCommand)) {
            const auto l = load<DK2MLightsSetCommand>(p);
            if (sizeof l + 256 * sizeof(float) + std::uint64_t(l.light_count) * sizeof(DK2MLight) <= header.size) {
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
            // Kept from frame to frame (FrameProtocol.h): the draw as it came; its place in the buffers when it is drawn.
            const auto k = load<DK2MKeptCommand>(p);
            std::size_t at = sizeof k;
            for (std::uint32_t i = 0; i < k.count && header.size - at >= sizeof(DK2MDrawMeshInlineCommand); ++i) {
                const auto d = load<DK2MDrawMeshInlineCommand>(p + at);
                const std::uint64_t vertices = std::uint64_t(d.vertex_count) * sizeof(DK2MMeshVertex);
                if (d.header.type != DK2M_COMMAND_DRAW_MESH_INLINE || d.header.size < sizeof d || d.header.size > header.size - at) break;
                const bool whole = d.vertex_count != 0 && d.index_count != 0 && sizeof d + vertices + align(std::uint64_t(d.index_count) * 2, 4) <= d.header.size;
                const auto found = m.kept.find(k.first_id + i);
                if (!whole) {  // nothing to draw: as if dropped
                    if (found != m.kept.end()) m.dropKept(found);
                } else {
                    Impl::KeptDraw& draw = found != m.kept.end() ? found->second : m.kept[k.first_id + i];
                    if (found == m.kept.end()) {
                        if (!m.keptSpareSlots.empty()) { draw.slot = m.keptSpareSlots.back(); m.keptSpareSlots.pop_back(); }
                        else draw.slot = m.keptSlots++;
                    }
                    draw.bytes.assign(p + at, p + at + d.header.size);
                    if (draw.placed && (d.vertex_count > draw.vertexRoom || align(d.index_count, 2) > draw.indexRoom)) {
                        m.keptWaste += draw.vertexRoom;  // a bigger one: a new place when it is drawn
                        draw.placed = false;
                    }
                    draw.geometry = draw.uniform = true;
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
                it->second.uniform = true;
            }
        } else if (header.type == DK2M_COMMAND_DROP_KEPT && header.size >= sizeof(DK2MKeptCommand)) {
            const auto k = load<DK2MKeptCommand>(p);
            if (k.count == DK2M_KEPT_ALL) {  // every one: their places and slots are free again
                for (Impl::KeptDraw*& drawn : m.meshKept)
                    if (drawn != nullptr) drawn = &m.gone;
                m.kept.clear();
                m.keptSpareSlots.clear();
                m.keptSlots = m.keptVertices = m.keptIndices = m.keptWaste = 0;
                continue;
            }
            for (std::uint32_t i = 0; i < k.count; ++i)
                if (const auto it = m.kept.find(k.first_id + i); it != m.kept.end()) m.dropKept(it);
        } else if (header.type == DK2M_COMMAND_DRAW_KEPT && header.size >= sizeof(DK2MKeptCommand)) {
            const auto k = load<DK2MKeptCommand>(p);
            for (std::uint32_t i = 0; i < k.count; ++i)
                if (const auto it = m.kept.find(k.first_id + i); it != m.kept.end()) {
                    m.meshCommands.push_back(it->second.bytes.data());
                    m.meshKept.push_back(&it->second);
                }
        } else if (header.type == DK2M_COMMAND_SHADOW_MASK && header.size >= sizeof(DK2MShadowMaskCommand)) {
            const auto s = load<DK2MShadowMaskCommand>(p);
            if (s.mask < DK2M_SHADOW_MASK_CELLS * DK2M_SHADOW_MASK_CELLS && s.radius > 0.0f) m.maskCommands.push_back(p);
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
        } else if (header.type == DK2M_COMMAND_DRAW_UI && header.size >= sizeof(DK2MDrawUiCommand)) {
            const auto d = load<DK2MDrawUiCommand>(p);
            const std::uint64_t vertices = std::uint64_t(d.vertex_count) * sizeof(DK2MUiVertex);
            const std::uint64_t indices = std::uint64_t(d.index_count) * 2;
            if (d.index_count == 0 || sizeof d + vertices + indices > header.size) continue;
            m.uiCommands.push_back(p);
            uiVertexBytes += align(vertices, 4);
            uiIndexBytes += align(indices, 4);
        }
    }
    if (offset != size) return false;

    // Where the frame goes: the surface's next texture, or an offscreen one to capture.
    WGPUTexture targetTexture = nullptr;
    WGPUTextureView targetView = nullptr;
    WGPUSurfaceTexture surfaceTexture = WGPU_SURFACE_TEXTURE_INIT;
    std::uint32_t tw = m.pixelsW != 0 ? m.pixelsW : width, th = m.pixelsH != 0 ? m.pixelsH : height;
    if (capturePath != nullptr) {
        m.decoder.waitIdle();  // the image shows every replacement
        m.land(~std::size_t(0));
        if (tw == 0 || th == 0) return false;
        if (!m.capture || m.captureW != tw || m.captureH != th) {
            if (m.captureView) wgpuTextureViewRelease(m.captureView);
            if (m.capture) wgpuTextureRelease(m.capture);
            m.capture = m.newTarget(kColorFormat, tw, th, WGPUTextureUsage_RenderAttachment | WGPUTextureUsage_CopySrc);
            m.captureView = m.viewOf(m.capture);
            m.captureW = tw;
            m.captureH = th;
        }
        targetTexture = m.capture;
        targetView = m.captureView;
    } else {
        if (!m.surface || tw == 0 || th == 0) return true;  // nothing to draw on (a hidden window)
        if (m.configuredW != tw || m.configuredH != th) {
            WGPUSurfaceConfiguration config = WGPU_SURFACE_CONFIGURATION_INIT;
            config.device = m.device;
            config.format = m.surfaceFormat;
            config.usage = WGPUTextureUsage_RenderAttachment;
            config.width = tw;
            config.height = th;
            config.presentMode = m.options.vsync ? WGPUPresentMode_Fifo : m.uncapped;
            config.alphaMode = WGPUCompositeAlphaMode_Auto;
            wgpuSurfaceConfigure(m.surface, &config);
            m.configuredW = tw;
            m.configuredH = th;
        }
        if (m.lost) return false;  // wgpu-native would panic on a lost device's surface
        wgpuSurfaceGetCurrentTexture(m.surface, &surfaceTexture);
        if (surfaceTexture.status != WGPUSurfaceGetCurrentTextureStatus_SuccessOptimal &&
            surfaceTexture.status != WGPUSurfaceGetCurrentTextureStatus_SuccessSuboptimal) {
            if (surfaceTexture.texture) wgpuTextureRelease(surfaceTexture.texture);
            m.configuredW = m.configuredH = 0;  // reconfigured next frame
            return true;
        }
        targetTexture = surfaceTexture.texture;
        targetView = wgpuTextureCreateView(targetTexture, nullptr);
    }
    if (!m.targets(tw, th)) return false;

    // The frame's data: camera, lights, draws, vertices, indices.
    Camera camera{};
    std::memcpy(&camera, cameraSet.view_proj, 22 * sizeof(float));
    camera.time = std::chrono::duration<float>(Clock::now() - m.start).count();
    camera.posedBase = m.keptVertexRoom + std::uint32_t(vertexBytes / sizeof(DK2MMeshVertex));
    {  // the eye: where the clip x, y and w planes meet (rows 0, 1, 3 of the column-major matrix; HostRenderer.mm's).
       // Left at 0 until 2026-11-30: the models' and the relief's highlights, the rim and the sides were seen from the origin.
        const float* v = cameraSet.view_proj;
        const float a[3][4] = {{v[0], v[4], v[8], -v[12]}, {v[1], v[5], v[9], -v[13]}, {v[3], v[7], v[11], -v[15]}};
        const auto det = [](float c0x, float c0y, float c0z, float c1x, float c1y, float c1z, float c2x, float c2y, float c2z) {
            return c0x * (c1y * c2z - c1z * c2y) - c1x * (c0y * c2z - c0z * c2y) + c2x * (c0y * c1z - c0z * c1y);
        };
        const float d = det(a[0][0], a[1][0], a[2][0], a[0][1], a[1][1], a[2][1], a[0][2], a[1][2], a[2][2]);
        if (std::abs(d) > 1e-12f)  // Cramer's rule, a column at a time replaced by the right-hand side
            for (int c = 0; c < 3; ++c) {
                float col[3][3];
                for (int r = 0; r < 3; ++r)
                    for (int k = 0; k < 3; ++k) col[r][k] = k == c ? a[r][3] : a[r][k];
                camera.eye[c] = det(col[0][0], col[1][0], col[2][0], col[0][1], col[1][1], col[2][1], col[0][2], col[1][2], col[2][2]) / d;
            }
    }
    WGPUTextureView shoreView = m.white.view;
    if (shore.texture_id != 0 && m.textures.count(shore.texture_id) && m.textures[shore.texture_id].plain.view) {
        shoreView = m.textures[shore.texture_id].plain.view;
        camera.shoreCells = shore.cells;
        camera.waterFoam = shore.water_foam;
        camera.lavaCrust = shore.lava_crust;
    }
    // Walls' shadows (wallShadow): by the map of solid blocks the game sent with this frame.
    WGPUTextureView wallView = m.white.view;
    if (static const bool off = std::getenv("DK2_WALL_SHADOWS_OFF") != nullptr;  // (measuring: the map is sent, not used)
        m.options.wallShadows && !off && wallMap.texture_id != 0 && wallMap.width != 0 && wallMap.height != 0 && m.textures.count(wallMap.texture_id) &&
        m.textures[wallMap.texture_id].plain.view) {
        wallView = m.textures[wallMap.texture_id].plain.view;
        camera.walls[0] = m.options.rtStrength;
        camera.walls[1] = wallMap.cap_z;
        camera.walls[2] = float(wallMap.width);
        camera.walls[3] = float(wallMap.height);
    }
    LightsHeader lightsHeader{};
    std::vector<std::uint8_t> lightRecords(std::max<std::size_t>(lightCount, 1) * sizeof(DK2MLight), 0);
    if (lights != nullptr) {
        const auto l = load<DK2MLightsSetCommand>(lights);
        lightsHeader.count = lightCount;
        lightsHeader.ambient[0] = l.ambient_r;
        lightsHeader.ambient[1] = l.ambient_g;
        lightsHeader.ambient[2] = l.ambient_b;
        std::memcpy(lightRecords.data(), lights + sizeof l + 256 * sizeof(float), std::size_t(lightCount) * sizeof(DK2MLight));
    }
    // The kept draws' parts of the buffers come first (their places stay theirs), the frame's own after.
    std::uint32_t frameDraws = 0;
    for (const Impl::KeptDraw* k : m.meshKept) frameDraws += k == nullptr ? 1 : 0;
    // DK2_KEPT_REPACK=N: packed again once N vertices' places were given up, to try it (it takes half the part otherwise).
    static const char* const kRepackAt = std::getenv("DK2_KEPT_REPACK");
    if (kRepackAt != nullptr ? m.keptWaste >= std::uint32_t(std::atoi(kRepackAt)) && m.keptWaste != 0
                             : m.keptWaste > 4096 && m.keptWaste > m.keptVertices / 2) {  // half of it given up: packed again, as each is next drawn
        m.keptVertices = m.keptIndices = m.keptWaste = 0;
        for (auto& [id, k] : m.kept) k.placed = false;
    }
    for (Impl::KeptDraw* k : m.meshKept) {
        if (k == nullptr || k->placed || k->bytes.empty()) continue;
        const auto d = load<DK2MDrawMeshInlineCommand>(k->bytes.data());
        k->vertexAt = m.keptVertices;
        k->vertexRoom = d.vertex_count;
        k->indexAt = m.keptIndices;
        k->indexRoom = std::uint32_t(align(d.index_count, 2));
        m.keptVertices += k->vertexRoom;
        m.keptIndices += k->indexRoom;
        k->placed = k->geometry = true;
    }
    if (m.keptVertices > m.keptVertexRoom) m.keptVertexRoom = std::uint32_t(align(std::size_t(m.keptVertices) * 3 / 2 + 4096, 4));
    if (m.keptIndices > m.keptIndexRoom) m.keptIndexRoom = std::uint32_t(align(std::size_t(m.keptIndices) * 3 / 2 + 8192, 4));
    if (m.keptSlots > m.keptSlotRoom) m.keptSlotRoom = m.keptSlots * 3 / 2 + 1024;
    std::vector<MeshDraw> drawData(std::max<std::size_t>(frameDraws, 1));
    std::vector<std::uint8_t> vertexData(std::max<std::size_t>(vertexBytes, 4)), indexData(std::max<std::size_t>(indexBytes, 4));
    const WGPUBufferUsage storage = WGPUBufferUsage_Storage;
    {
        static const bool kChurn = std::getenv("DK2_BUFFER_CHURN") != nullptr;
        const std::uint32_t hadDraws = m.draws.made, hadVertices = m.vertices.made, hadIndices = m.indices.made;
        m.ensure(m.draws, (std::size_t(m.keptSlotRoom) + drawData.size()) * sizeof(MeshDraw), storage, kChurn);
        m.ensure(m.vertices, std::size_t(m.keptVertexRoom) * sizeof(DK2MMeshVertex) + vertexData.size() + posedVertices * sizeof(DK2MMeshVertex),
                 storage, kChurn);  // the posed ones after the inline
        m.ensure(m.indices, std::size_t(m.keptIndexRoom) * 2 + indexData.size(), WGPUBufferUsage_Index, kChurn);
        // A buffer made anew holds nothing: what was in it is written again, each kept draw when next drawn. (Known by
        // the count, not the handle: until 2026-12-02 the handles were compared, and a new buffer at the old one's
        // address - common - left the kept draws out of it: the map went black as a dungeon grew, until each was kept again.)
        if (m.draws.made != hadDraws)
            for (auto& [id, k] : m.kept) k.uniform = true;
        if (m.vertices.made != hadVertices || m.indices.made != hadIndices)
            for (auto& [id, k] : m.kept) k.geometry = true;
    }
    std::vector<Impl::KeptDraw*> keptUniforms, keptGeometry;  // to write this frame
    struct Draw { const GpuTexture* texture; std::uint32_t firstIndex, indexCount, baseVertex; int blend, depth; bool sorted; float viewZ; const GpuTexture* relief; std::uint32_t instance;
                  const GpuTexture* surface; };  // a model's (surface != null): `relief` its normal map, `surface` its surface map
    std::vector<Draw> drawList;
    std::vector<std::uint32_t> sorted;
    struct CasterDraw { std::uint32_t caster, draw; bool cutout; };  // a posed draw a shadow mask is drawn from
    std::vector<CasterDraw> casterDraws;
    std::uint32_t vertexCount = 0, posedAt = 0;
    std::size_t indexAt = 0;
    // The posed vertices after the inline ones, in the same buffer: every draw indexes one run.
    const std::uint32_t inlineVertices = std::uint32_t(vertexBytes / sizeof(DK2MMeshVertex));
    std::vector<ClipPose> poseData;
    std::vector<std::uint32_t> ownerData(posedVertices);
    poseData.reserve(poseCount);
    std::vector<float> boneData;
    boneData.reserve(boneFloats);
    std::uint32_t bonesAt = 0;
    std::uint32_t frameAt = 0;  // the frame's own draws so far
    for (std::size_t command = 0; command < m.meshCommands.size(); ++command) {
        // An inline draw - its vertices and indices behind it - or a posed one: a clip's surface, its
        // vertices posed by the GPU into the frame's (poseClips), its indices the clip's - or a kept one:
        // an inline draw whose vertices, indices and uniforms have their places already. Past that they
        // are one: `d` is the inline command either way.
        const std::uint8_t* p = m.meshCommands[command];
        Impl::KeptDraw* const kept = m.meshKept[command];
        if (kept != nullptr && kept->bytes.empty()) continue;  // dropped after it was named
        const bool posed = load<DK2MCommandHeader>(p).type == DK2M_COMMAND_DRAW_CLIP;
        DK2MDrawMeshInlineCommand d{};
        const std::uint8_t* payload = nullptr;
        std::uint32_t firstVertex = m.keptVertexRoom + vertexCount;
        float boxLow[3] = {0, 0, 0}, boxHigh[3] = {0, 0, 0};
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
            std::memcpy(indexData.data() + indexAt, clip.indices.data() + c.first_index, std::size_t(c.index_count) * 2);
            firstVertex = m.keptVertexRoom + inlineVertices + posedAt;
            ClipPose pose{};
            std::memcpy(pose.rows, c.world, sizeof pose.rows);
            pose.pointsA = clip.pointsAt + c.frame_a * clip.pointCount * 3;
            pose.pointsB = clip.pointsAt + c.frame_b * clip.pointCount * 3;
            pose.blend = c.blend;
            pose.firstVertex = clip.verticesAt + c.first_vertex;
            pose.outBase = posedAt;
            pose.lit = (c.flags & DK2M_DRAW_MESH_LIT) != 0 ? 1u : 0u;
            if (pose.lit && m.modelDraw(c.texture_id, c.flags)) pose.lit = 2u;  // lit per pixel: its colour is its occlusion, kept
            if (c.caster != 0) casterDraws.push_back({c.caster, std::uint32_t(drawList.size()), (c.flags & DK2M_DRAW_MESH_ALPHA_TEST) != 0});
            if (clip.joints != 0) {  // skinned by its matrices
                if (c.header.size > sizeof c) {  // it brings the creature's matrices; its other surfaces take these
                    bonesAt = std::uint32_t(poseCount * (sizeof(ClipPose) / 4) + boneData.size());
                    boneData.resize(boneData.size() + std::size_t(c.bone_count) * 12);
                    std::memcpy(boneData.data() + boneData.size() - std::size_t(c.bone_count) * 12, p + sizeof c, std::size_t(c.bone_count) * 48);
                }
                pose.bones = bonesAt;
                pose.skin = clip.pointsAt + clip.pointCount * 3;
                if (clip.tangentsAt != 0) pose.tangents = clip.tangentsAt + c.first_vertex;
            } else if (const auto from = m.clips.find(c.from_clip_id); c.from_weight > 0.0f && from != m.clips.end() &&
                from->second.pointCount == clip.pointCount && from->second.joints == 0 && c.from_frame < from->second.frameCount) {
                pose.pointsFrom = from->second.pointsAt + c.from_frame * clip.pointCount * 3;
                pose.fromWeight = std::min(c.from_weight, 1.0f);
            }
            std::fill_n(ownerData.data() + posedAt, c.vertex_count, std::uint32_t(poseData.size()));
            poseData.push_back(pose);
            posedAt += c.vertex_count;
        } else {
            d = load<DK2MDrawMeshInlineCommand>(p);
            payload = p + sizeof d;
            if (kept != nullptr) {
                firstVertex = kept->vertexAt;
                if (kept->geometry) keptGeometry.push_back(kept);
                kept->geometry = false;
            } else {
                const std::size_t vertices = std::size_t(d.vertex_count) * sizeof(DK2MMeshVertex);
                std::memcpy(vertexData.data() + std::size_t(vertexCount) * sizeof(DK2MMeshVertex), payload, vertices);
                std::memcpy(indexData.data() + indexAt, payload + vertices, std::size_t(d.index_count) * 2);
            }
        }
        // Its uniforms, and what its texture id draws with now: made each frame for the frame's own
        // draws; for a kept one when its lighting changed or a texture arrived (the pack's, a relief map).
        const GpuTexture* texture = kept != nullptr ? kept->texture : nullptr;
        const GpuTexture* reliefMap = kept != nullptr ? kept->relief : nullptr;
        const GpuTexture* surfaceMap = nullptr;  // a model's: then reliefMap is its normal map
        if (kept == nullptr || kept->uniform || kept->epoch != m.textureEpoch) {
            MeshDraw& u = kept != nullptr ? kept->u : drawData[frameAt];
            u = MeshDraw{};
            u.ambient[0] = d.ambient_r;
            u.ambient[1] = d.ambient_g;
            u.ambient[2] = d.ambient_b;
            u.tint = d.tint;
            u.flags = d.flags;
            const GpuTexture& tex = m.texture(d.texture_id);
            if ((d.flags & (DK2M_DRAW_MESH_LIQUID_WATER | DK2M_DRAW_MESH_LIQUID_LAVA)) != 0 && tex.repeats) u.flags |= kLiquidTextureRepeats;
            u.lightCount = std::min<std::uint32_t>(d.light_count & 0xFFFFu, DK2M_MAX_LIGHTS_PER_DRAW);
            std::memcpy(u.lightIndices, d.light_indices, u.lightCount * sizeof(std::uint16_t));
            // Relief on lit, opaque surfaces only: not liquids, glows, cut-outs or particles (as the Metal host).
            const Impl::Relief* relief = (d.flags & DK2M_DRAW_MESH_LIT) &&
                                                 !(d.flags & (DK2M_DRAW_MESH_LIQUID_WATER | DK2M_DRAW_MESH_LIQUID_LAVA | DK2M_DRAW_MESH_ADDITIVE |
                                                              DK2M_DRAW_MESH_ALPHA_TEST | DK2M_DRAW_MESH_SOFT_PARTICLE | DK2M_DRAW_MESH_ALPHA_BLEND))
                                             ? m.findRelief(d.texture_id) : nullptr;
            if (relief != nullptr) {
                u.flags |= kRelief | (relief->params.metal ? kReliefMetal : 0u);
                u.relief[0] = relief->params.strength, u.relief[1] = relief->params.cavity, u.relief[2] = relief->params.gloss,
                u.relief[3] = relief->params.shininess;
            }
            texture = &tex;
            reliefMap = relief != nullptr ? &relief->map : nullptr;
            // A model with its own surface maps (DK2M_COMMAND_TEXTURE_MAPS): lit per pixel (modelFragment), solid or cut out.
            if (const auto maps = m.textureMaps.find(d.texture_id); maps != m.textureMaps.end() && kept == nullptr && relief == nullptr &&
                m.modelDraw(d.texture_id, d.flags)) {
                const DK2MTextureMapsCommand& t = maps->second;
                const auto found = [&](std::uint32_t id) -> const GpuTexture* {
                    const auto it = m.textures.find(id);
                    return id != 0 && it != m.textures.end() && it->second.plain.group ? &it->second.plain : nullptr;
                };
                const bool light = m.modelLevel() == 1;  // no normal map, no highlight, no metal (modelFragment)
                const GpuTexture* normalMap = light ? nullptr : found(t.normal_texture_id);
                surfaceMap = found(t.surface_texture_id);
                u.flags |= kModel | (normalMap != nullptr && !modelOff("normal") ? kModelMapped : 0u);
                u.flags |= (modelOff("spec") || light ? kModelNoSpec : 0u) | (modelOff("form") ? kModelNoForm : 0u) | (modelOff("contact") ? kModelNoContact : 0u);
                if ((t.flags & DK2M_TEXTURE_MAPS_TWO_SIDED) && !modelOff("twosided")) u.flags |= kModelTwoSided;
                u.relief[0] = t.normal_scale, u.relief[1] = surfaceMap != nullptr && !modelOff("ao") ? t.occlusion : 0.0f, u.relief[2] = t.roughness,
                u.relief[3] = modelOff("metal") || light ? 0.0f : t.metallic;
                reliefMap = normalMap != nullptr ? normalMap : &m.white;
                if (surfaceMap == nullptr) surfaceMap = &m.white;
                // Its own lights - not the terrain's fill - first, and how many in lightCount's upper half: a pixel goes
                // through those alone (the vertex takes the rest), 4 in the light tier. As the Metal host (HostRenderer.mm modelLights).
                std::uint16_t own[DK2M_MAX_LIGHTS_PER_DRAW], fill[DK2M_MAX_LIGHTS_PER_DRAW];
                std::uint32_t owns = 0, fills = 0;
                for (std::uint32_t s = 0; s < u.lightCount; ++s) {
                    const std::uint16_t i = u.lightIndices[s];
                    const bool isFill = i >= lightCount || load<DK2MLight>(lightRecords.data() + std::size_t(i) * sizeof(DK2MLight)).fill != 0.0f;
                    (isFill ? fill[fills++] : own[owns++]) = i;
                }
                std::memcpy(u.lightIndices, own, owns * sizeof(std::uint16_t));
                std::memcpy(u.lightIndices + owns, fill, fills * sizeof(std::uint16_t));
                u.lightCount |= std::min<std::uint32_t>(owns, modelOff("pixellights") ? 0u : light ? 4u : DK2M_MAX_LIGHTS_PER_DRAW) << 16;
                if ((d.light_count & DK2M_LIGHT_COUNT_GLOW) && (d.light_count & 0xFFFFu) < DK2M_MAX_LIGHTS_PER_DRAW && !modelOff("rim")) {  // its own glow, after them
                    u.lightIndices[d.light_count & 0xFFFFu] = d.light_indices[d.light_count & 0xFFFFu];
                    u.lightCount |= DK2M_LIGHT_COUNT_GLOW;
                }
            } else if (relief == nullptr && (d.light_count & DK2M_LIGHT_COUNT_GLOW) && (d.light_count & 0xFFFFu) < DK2M_MAX_LIGHTS_PER_DRAW) {
                // A game's own model's glow (config [glow]: meshVertexAt ownGlow), as the Metal host.
                u.lightIndices[d.light_count & 0xFFFFu] = d.light_indices[d.light_count & 0xFFFFu];
                u.lightCount |= DK2M_LIGHT_COUNT_GLOW;
            }
            if (kept != nullptr) {
                kept->texture = texture;
                kept->relief = reliefMap;
                kept->epoch = m.textureEpoch;
                kept->uniform = false;
                keptUniforms.push_back(kept);
            }
        }
        Draw draw{texture, kept != nullptr ? kept->indexAt : m.keptIndexRoom + std::uint32_t(indexAt / 2), d.index_count, firstVertex,
                  d.flags & DK2M_DRAW_MESH_ADDITIVE ? 2 : d.flags & DK2M_DRAW_MESH_ALPHA_BLEND ? 1 : 0,
                  !(d.flags & DK2M_DRAW_MESH_Z_ENABLE) ? 0 : d.flags & DK2M_DRAW_MESH_Z_WRITE ? 2 : 1, (d.flags & DK2M_DRAW_MESH_DEPTH_SORT) != 0, 0,
                  reliefMap, kept != nullptr ? kept->slot : m.keptSlotRoom + frameAt, surfaceMap};
        if (draw.sorted) {  // by its centre's view depth (row 3 of the matrix), as the Metal host
            double sum[3] = {0, 0, 0};
            for (int k = 0; k < 3 && kept != nullptr; ++k) sum[k] = double(kept->centre[k]) * d.vertex_count;
            for (std::uint32_t v = 0; v < d.vertex_count && !posed && kept == nullptr; ++v) {
                const auto at = load<std::array<float, 3>>(payload + std::size_t(v) * sizeof(DK2MMeshVertex));
                for (int k = 0; k < 3; ++k) sum[k] += at[k];
            }
            for (int k = 0; k < 3 && posed; ++k) sum[k] = double(boxLow[k] + boxHigh[k]) * 0.5 * d.vertex_count;  // its box's middle
            const float* vp = cameraSet.view_proj;
            const double inverse = 1.0 / d.vertex_count;
            draw.viewZ = vp[3] * float(sum[0] * inverse) + vp[7] * float(sum[1] * inverse) + vp[11] * float(sum[2] * inverse) + vp[15];
            sorted.push_back(std::uint32_t(drawList.size()));
        }
        drawList.push_back(draw);
        if (kept != nullptr) continue;  // nothing of it in the frame's own parts
        ++frameAt;
        if (!posed) vertexCount += d.vertex_count;
        indexAt += align(std::size_t(d.index_count) * 2, 4);
    }
    std::sort(sorted.begin(), sorted.end(), [&](std::uint32_t a, std::uint32_t b) {
        return drawList[a].viewZ != drawList[b].viewZ ? drawList[a].viewZ > drawList[b].viewZ : a > b;
    });
    m.ensure(m.camera, sizeof camera, WGPUBufferUsage_Uniform);
    m.ensure(m.header, sizeof lightsHeader, storage);
    m.ensure(m.lights, lightRecords.size(), storage);
    m.write(m.camera, 0, &camera, sizeof camera);
    m.write(m.header, 0, &lightsHeader, sizeof lightsHeader);
    m.write(m.lights, 0, lightRecords.data(), align(lightRecords.size(), 4));
    m.write(m.draws, std::size_t(m.keptSlotRoom) * sizeof(MeshDraw), drawData.data(), drawData.size() * sizeof(MeshDraw));
    m.write(m.vertices, std::size_t(m.keptVertexRoom) * sizeof(DK2MMeshVertex), vertexData.data(), align(vertexData.size(), 4));
    m.write(m.indices, std::size_t(m.keptIndexRoom) * 2, indexData.data(), align(indexData.size(), 4));
    {
        // The kept draws that came or changed: neighbours go out together (a map coming into view is one write, not thousands).
        std::vector<std::uint8_t> run;
        std::size_t runAt = 0;
        const auto send = [&](Impl::Buffer& buffer) {
            m.write(buffer, runAt, run.data(), run.size());
            run.clear();
        };
        std::sort(keptUniforms.begin(), keptUniforms.end(), [](const Impl::KeptDraw* a, const Impl::KeptDraw* b) { return a->slot < b->slot; });
        for (const Impl::KeptDraw* k : keptUniforms) {
            const std::size_t at = std::size_t(k->slot) * sizeof(MeshDraw);
            if (!run.empty() && at != runAt + run.size()) send(m.draws);
            if (run.empty()) runAt = at;
            const auto* b = reinterpret_cast<const std::uint8_t*>(&k->u);
            run.insert(run.end(), b, b + sizeof(MeshDraw));
        }
        if (!run.empty()) send(m.draws);
        std::sort(keptGeometry.begin(), keptGeometry.end(), [](const Impl::KeptDraw* a, const Impl::KeptDraw* b) { return a->vertexAt < b->vertexAt; });
        for (const Impl::KeptDraw* k : keptGeometry) {
            const auto d = load<DK2MDrawMeshInlineCommand>(k->bytes.data());
            const std::size_t at = std::size_t(k->vertexAt) * sizeof(DK2MMeshVertex), size = std::size_t(d.vertex_count) * sizeof(DK2MMeshVertex);
            if (!run.empty() && at != runAt + run.size()) send(m.vertices);
            if (run.empty()) runAt = at;
            run.insert(run.end(), k->bytes.data() + sizeof d, k->bytes.data() + sizeof d + size);
        }
        if (!run.empty()) send(m.vertices);
        std::sort(keptGeometry.begin(), keptGeometry.end(), [](const Impl::KeptDraw* a, const Impl::KeptDraw* b) { return a->indexAt < b->indexAt; });
        for (const Impl::KeptDraw* k : keptGeometry) {
            const auto d = load<DK2MDrawMeshInlineCommand>(k->bytes.data());
            const std::uint8_t* indices = k->bytes.data() + sizeof d + std::size_t(d.vertex_count) * sizeof(DK2MMeshVertex);
            const std::size_t at = std::size_t(k->indexAt) * 2;
            if (!run.empty() && at != runAt + run.size()) send(m.indices);
            if (run.empty()) runAt = at;
            run.insert(run.end(), indices, indices + std::size_t(d.index_count) * 2);
            run.resize(align(run.size(), 4), 0);  // an odd count: its pair's other half
        }
        if (!run.empty()) send(m.indices);
    }

    m.ensure(m.posedTangents, std::max<std::size_t>(posedVertices, 1) * 16, storage);  // the posed vertices' tangents (poseClips writes them)
    WGPUBindGroupEntry entries[10];
    for (auto& e : entries) e = WGPU_BIND_GROUP_ENTRY_INIT;
    WGPUBuffer buffers[5] = {m.camera.buffer, m.header.buffer, m.lights.buffer, m.draws.buffer, m.vertices.buffer};
    for (std::uint32_t i = 0; i < 5; ++i) {
        entries[i].binding = i;
        entries[i].buffer = buffers[i];
        entries[i].size = WGPU_WHOLE_SIZE;
    }
    entries[5].binding = 5;
    entries[5].sampler = m.sampler;
    entries[6].binding = 6;
    entries[6].textureView = shoreView;
    entries[7].binding = 7;
    entries[7].sampler = m.clampSampler;
    entries[8].binding = 8;
    entries[8].buffer = m.posedTangents.buffer;
    entries[8].size = WGPU_WHOLE_SIZE;
    entries[9].binding = 9;
    entries[9].textureView = wallView;
    WGPUBindGroupDescriptor groupDescriptor = WGPU_BIND_GROUP_DESCRIPTOR_INIT;
    groupDescriptor.layout = m.worldLayout;
    groupDescriptor.entryCount = 10;
    groupDescriptor.entries = entries;
    WGPUBindGroup worldGroup = wgpuDeviceCreateBindGroup(m.device, &groupDescriptor);

    WGPUCommandEncoder encoder = wgpuDeviceCreateCommandEncoder(m.device, nullptr);
    WGPUBindGroup poseGroup = nullptr;
    if (posedAt != 0) {  // the posed models' vertices, before the world pass reads the frame's
        // The clips registered since the last frame (all of them again into a buffer that had to grow).
        const std::size_t pointBytes = m.clipPoints.size() * sizeof(float), clipVertexBytes = m.clipVertices.size() * sizeof(DK2MClipVertex);
        if (!m.clipPointBuffer.buffer || m.clipPointBuffer.size < pointBytes) m.clipPointsSent = 0;
        if (!m.clipVertexBuffer.buffer || m.clipVertexBuffer.size < clipVertexBytes) m.clipVerticesSent = 0;
        m.ensure(m.clipPointBuffer, pointBytes, storage);
        m.ensure(m.clipVertexBuffer, clipVertexBytes, storage);
        m.write(m.clipPointBuffer, m.clipPointsSent * sizeof(float), m.clipPoints.data() + m.clipPointsSent, pointBytes - m.clipPointsSent * sizeof(float));
        m.write(m.clipVertexBuffer, m.clipVerticesSent * sizeof(DK2MClipVertex), m.clipVertices.data() + m.clipVerticesSent,
                clipVertexBytes - m.clipVerticesSent * sizeof(DK2MClipVertex));
        m.clipPointsSent = m.clipPoints.size();
        m.clipVerticesSent = m.clipVertices.size();
        const std::size_t tangentBytes = std::max<std::size_t>(m.clipTangents.size() * sizeof(float), 16);
        if (!m.clipTangentBuffer.buffer || m.clipTangentBuffer.size < tangentBytes) m.clipTangentsSent = 0;
        m.ensure(m.clipTangentBuffer, tangentBytes, storage);
        m.write(m.clipTangentBuffer, m.clipTangentsSent * sizeof(float), m.clipTangents.data() + m.clipTangentsSent,
                (m.clipTangents.size() - m.clipTangentsSent) * sizeof(float));
        m.clipTangentsSent = m.clipTangents.size();
        const std::uint32_t clipFrame[4] = {posedAt, m.keptVertexRoom + inlineVertices, 0, 0};
        m.ensure(m.poses, poseData.size() * sizeof(ClipPose) + boneData.size() * sizeof(float), storage);
        m.ensure(m.owners, ownerData.size() * sizeof(std::uint32_t), storage);
        m.ensure(m.clipFrame, sizeof clipFrame, WGPUBufferUsage_Uniform);
        m.write(m.poses, 0, poseData.data(), poseData.size() * sizeof(ClipPose));
        if (!boneData.empty()) m.write(m.poses, poseData.size() * sizeof(ClipPose), boneData.data(), boneData.size() * sizeof(float));
        m.write(m.owners, 0, ownerData.data(), ownerData.size() * sizeof(std::uint32_t));
        m.write(m.clipFrame, 0, clipFrame, sizeof clipFrame);
        WGPUBindGroupEntry e[8];
        WGPUBuffer poseBuffers[8] = {m.clipPointBuffer.buffer, m.clipVertexBuffer.buffer, m.poses.buffer, m.owners.buffer, m.vertices.buffer,
                                     m.clipFrame.buffer, m.clipTangentBuffer.buffer, m.posedTangents.buffer};
        for (std::uint32_t i = 0; i < 8; ++i) {
            e[i] = WGPU_BIND_GROUP_ENTRY_INIT;
            e[i].binding = i;
            e[i].buffer = poseBuffers[i];
            e[i].size = WGPU_WHOLE_SIZE;
        }
        WGPUBindGroupDescriptor gd = WGPU_BIND_GROUP_DESCRIPTOR_INIT;
        gd.layout = m.poseLayout;
        gd.entryCount = 8;
        gd.entries = e;
        poseGroup = wgpuDeviceCreateBindGroup(m.device, &gd);
        WGPUComputePassEncoder cp = wgpuCommandEncoderBeginComputePass(encoder, nullptr);
        wgpuComputePassEncoderSetPipeline(cp, m.posePipeline);
        wgpuComputePassEncoderSetBindGroup(cp, 0, poseGroup, 0, nullptr);
        wgpuComputePassEncoderDispatchWorkgroups(cp, (posedAt + 63) / 64, 1, 1);
        wgpuComputePassEncoderEnd(cp);
        wgpuComputePassEncoderRelease(cp);
    }
    WGPUBindGroup maskGroup = nullptr;
    if (!m.maskCommands.empty() && m.vertices.buffer && m.indices.buffer) {  // the game's shadows' masks, from the models posed above
        std::stable_sort(casterDraws.begin(), casterDraws.end(), [](const CasterDraw& a, const CasterDraw& b) { return a.caster < b.caster; });
        std::vector<MaskView> views;
        for (const std::uint8_t* p : m.maskCommands) {
            const auto s = load<DK2MShadowMaskCommand>(p);
            views.push_back({{s.centre[0], s.centre[1], s.centre[2], s.radius}, {s.across[0], s.across[1], s.along[0], s.along[1]}, s.sa, s.ca, {0, 0}});
        }
        m.ensure(m.maskViews, views.size() * sizeof(MaskView), storage);
        m.write(m.maskViews, 0, views.data(), views.size() * sizeof(MaskView));
        WGPUBindGroupEntry e[3] = {WGPU_BIND_GROUP_ENTRY_INIT, WGPU_BIND_GROUP_ENTRY_INIT, WGPU_BIND_GROUP_ENTRY_INIT};
        e[0].binding = 0;
        e[0].buffer = m.vertices.buffer;
        e[0].size = WGPU_WHOLE_SIZE;
        e[1].binding = 1;
        e[1].buffer = m.maskViews.buffer;
        e[1].size = WGPU_WHOLE_SIZE;
        e[2].binding = 2;
        e[2].sampler = m.sampler;
        WGPUBindGroupDescriptor gd = WGPU_BIND_GROUP_DESCRIPTOR_INIT;
        gd.layout = m.maskLayout;
        gd.entryCount = 3;
        gd.entries = e;
        maskGroup = wgpuDeviceCreateBindGroup(m.device, &gd);
        WGPURenderPassColorAttachment color = WGPU_RENDER_PASS_COLOR_ATTACHMENT_INIT;
        color.view = m.maskSamplesView;
        color.resolveTarget = m.maskAtlas.view;
        color.loadOp = WGPULoadOp_Clear;
        color.storeOp = WGPUStoreOp_Discard;
        color.clearValue = {0, 0, 0, 0};
        WGPURenderPassDescriptor pass = WGPU_RENDER_PASS_DESCRIPTOR_INIT;
        pass.colorAttachmentCount = 1;
        pass.colorAttachments = &color;
        WGPURenderPassEncoder rp = wgpuCommandEncoderBeginRenderPass(encoder, &pass);
        wgpuRenderPassEncoderSetPipeline(rp, m.maskPipeline);
        wgpuRenderPassEncoderSetBindGroup(rp, 0, maskGroup, 0, nullptr);
        wgpuRenderPassEncoderSetIndexBuffer(rp, m.indices.buffer, WGPUIndexFormat_Uint16, 0, WGPU_WHOLE_SIZE);
        const GpuTexture* boundTexture = nullptr;
        for (std::size_t i = 0; i < m.maskCommands.size(); ++i) {
            const auto s = load<DK2MShadowMaskCommand>(m.maskCommands[i]);
            const std::uint32_t x = s.mask % DK2M_SHADOW_MASK_CELLS * kMaskCell, y = s.mask / DK2M_SHADOW_MASK_CELLS * kMaskCell;
            wgpuRenderPassEncoderSetViewport(rp, float(x), float(y), float(kMaskCell), float(kMaskCell), 0, 1);
            wgpuRenderPassEncoderSetScissorRect(rp, x, y, kMaskCell, kMaskCell);
            const auto run = std::equal_range(casterDraws.begin(), casterDraws.end(), CasterDraw{s.caster, 0, false},
                                              [](const CasterDraw& a, const CasterDraw& b) { return a.caster < b.caster; });
            for (auto it = run.first; it != run.second; ++it) {
                const Draw& d = drawList[it->draw];
                const GpuTexture* texture = it->cutout ? d.texture : &m.white;
                if (texture != boundTexture) wgpuRenderPassEncoderSetBindGroup(rp, 1, (boundTexture = texture)->group, 0, nullptr);
                wgpuRenderPassEncoderDrawIndexed(rp, d.indexCount, 1, d.firstIndex, std::int32_t(d.baseVertex), std::uint32_t(i));
            }
        }
        wgpuRenderPassEncoderEnd(rp);
        wgpuRenderPassEncoderRelease(rp);
    }
    WGPUTextureView resolved = m.options.bloom ? m.sceneView : targetView;
    {  // the world
        WGPURenderPassColorAttachment color = WGPU_RENDER_PASS_COLOR_ATTACHMENT_INIT;
        color.view = m.options.sampleCount > 1 ? m.multisampleView : resolved;
        color.resolveTarget = m.options.sampleCount > 1 ? resolved : nullptr;
        color.loadOp = WGPULoadOp_Clear;
        color.storeOp = m.options.sampleCount > 1 ? WGPUStoreOp_Discard : WGPUStoreOp_Store;
        color.clearValue = {clear.red, clear.green, clear.blue, clear.alpha};
        WGPURenderPassDepthStencilAttachment depth = WGPU_RENDER_PASS_DEPTH_STENCIL_ATTACHMENT_INIT;
        depth.view = m.depthView;
        depth.depthLoadOp = WGPULoadOp_Clear;
        depth.depthStoreOp = WGPUStoreOp_Discard;
        depth.depthClearValue = 1.0f;
        WGPURenderPassDescriptor pass = WGPU_RENDER_PASS_DESCRIPTOR_INIT;
        pass.colorAttachmentCount = 1;
        pass.colorAttachments = &color;
        pass.depthStencilAttachment = &depth;
        WGPURenderPassEncoder rp = wgpuCommandEncoderBeginRenderPass(encoder, &pass);
        wgpuRenderPassEncoderSetBindGroup(rp, 0, worldGroup, 0, nullptr);
        wgpuRenderPassEncoderSetIndexBuffer(rp, m.indices.buffer, WGPUIndexFormat_Uint16, 0, WGPU_WHOLE_SIZE);
        WGPURenderPipeline bound = nullptr;
        const GpuTexture *boundTexture = nullptr, *boundRelief = nullptr, *boundSurface = nullptr;
        const auto encode = [&](std::size_t i) {
            const Draw& d = drawList[i];
            WGPURenderPipeline pipeline = d.surface != nullptr ? m.modelMesh[std::min(d.blend, 1)][d.depth]
                                          : d.relief != nullptr ? m.reliefMesh[d.depth] : m.mesh[d.blend][d.depth];
            if (pipeline != bound) wgpuRenderPassEncoderSetPipeline(rp, bound = pipeline);
            if (d.texture != boundTexture) wgpuRenderPassEncoderSetBindGroup(rp, 1, (boundTexture = d.texture)->group, 0, nullptr);
            if (d.relief != nullptr && d.relief != boundRelief) wgpuRenderPassEncoderSetBindGroup(rp, 2, (boundRelief = d.relief)->group, 0, nullptr);
            if (d.surface != nullptr && d.surface != boundSurface) wgpuRenderPassEncoderSetBindGroup(rp, 3, (boundSurface = d.surface)->group, 0, nullptr);
            wgpuRenderPassEncoderDrawIndexed(rp, d.indexCount, 1, d.firstIndex, std::int32_t(d.baseVertex), d.instance);
        };
        for (std::size_t i = 0; i < drawList.size(); ++i)
            if (!drawList[i].sorted) encode(i);
        for (const std::uint32_t i : sorted) encode(i);
        wgpuRenderPassEncoderEnd(rp);
        wgpuRenderPassEncoderRelease(rp);
    }
    std::vector<WGPUBindGroup> transient{worldGroup};
    if (poseGroup) transient.push_back(poseGroup);
    if (maskGroup) transient.push_back(maskGroup);
    if (m.options.bloom) {  // threshold, two blurs at half size, composite onto the target
        const struct { WGPUTextureView source, extra, into; } steps[4] = {{m.sceneView, m.white.view, m.bloomView[0]},
                                                                          {m.bloomView[0], m.white.view, m.bloomView[1]},
                                                                          {m.bloomView[1], m.white.view, m.bloomView[0]},
                                                                          {m.sceneView, m.bloomView[0], targetView}};
        for (int i = 0; i < 4; ++i) {
            WGPUBindGroupEntry e[3] = {WGPU_BIND_GROUP_ENTRY_INIT, WGPU_BIND_GROUP_ENTRY_INIT, WGPU_BIND_GROUP_ENTRY_INIT};
            e[0].binding = 0;
            e[0].textureView = steps[i].source;
            e[1].binding = 1;
            e[1].textureView = steps[i].extra;
            e[2].binding = 2;
            e[2].sampler = m.clampSampler;
            WGPUBindGroupDescriptor g = WGPU_BIND_GROUP_DESCRIPTOR_INIT;
            g.layout = m.bloomLayout;
            g.entryCount = 3;
            g.entries = e;
            WGPUBindGroup group = wgpuDeviceCreateBindGroup(m.device, &g);
            transient.push_back(group);
            WGPURenderPassColorAttachment color = WGPU_RENDER_PASS_COLOR_ATTACHMENT_INIT;
            color.view = steps[i].into;
            color.loadOp = WGPULoadOp_Clear;
            color.storeOp = WGPUStoreOp_Store;
            WGPURenderPassDescriptor pass = WGPU_RENDER_PASS_DESCRIPTOR_INIT;
            pass.colorAttachmentCount = 1;
            pass.colorAttachments = &color;
            WGPURenderPassEncoder rp = wgpuCommandEncoderBeginRenderPass(encoder, &pass);
            wgpuRenderPassEncoderSetPipeline(rp, m.bloomPipelines[i]);
            wgpuRenderPassEncoderSetBindGroup(rp, 0, group, 0, nullptr);
            wgpuRenderPassEncoderDraw(rp, 3, 1, 0, 0);
            wgpuRenderPassEncoderEnd(rp);
            wgpuRenderPassEncoderRelease(rp);
        }
    }
    if (!m.uiCommands.empty()) {  // the interface, in command order, clipped to each batch's rectangle
        std::vector<std::uint8_t> uiVertexData(std::max<std::size_t>(uiVertexBytes, 4)), uiIndexData(std::max<std::size_t>(uiIndexBytes, 4));
        struct UiDraw { const GpuTexture* texture; std::uint64_t vertexAt; std::uint32_t firstIndex, indexCount; std::uint32_t clip[4]; };
        std::vector<UiDraw> uiDraws;
        std::size_t vAt = 0, iAt = 0;
        const float sx = float(tw) / float(width), sy = float(th) / float(height);
        for (const std::uint8_t* p : m.uiCommands) {
            const auto d = load<DK2MDrawUiCommand>(p);
            const std::size_t vertices = std::size_t(d.vertex_count) * sizeof(DK2MUiVertex), indices = std::size_t(d.index_count) * 2;
            std::memcpy(uiVertexData.data() + vAt, p + sizeof d, vertices);
            std::memcpy(uiIndexData.data() + iAt, p + sizeof d + vertices, indices);
            UiDraw u{&m.texture(d.texture_id), vAt, std::uint32_t(iAt / 2), d.index_count, {0, 0, tw, th}};
            if (d.clip_w != 0 && d.clip_h != 0) {
                const std::uint32_t x = std::min<std::uint32_t>(std::uint32_t(d.clip_x * sx), tw), y = std::min<std::uint32_t>(std::uint32_t(d.clip_y * sy), th);
                u.clip[0] = x;
                u.clip[1] = y;
                u.clip[2] = std::min<std::uint32_t>(std::uint32_t(d.clip_w * sx + 0.5f), tw - x);
                u.clip[3] = std::min<std::uint32_t>(std::uint32_t(d.clip_h * sy + 0.5f), th - y);
            }
            if (u.clip[2] != 0 && u.clip[3] != 0) uiDraws.push_back(u);
            vAt += align(vertices, 4);
            iAt += align(indices, 4);
        }
        m.ensure(m.uiVertices, uiVertexData.size(), WGPUBufferUsage_Vertex);
        m.ensure(m.uiIndices, uiIndexData.size(), WGPUBufferUsage_Index);
        m.ensure(m.frameSize, 16, WGPUBufferUsage_Uniform);
        const float frame[4] = {float(width), float(height), 0, 0};
        m.write(m.uiVertices, 0, uiVertexData.data(), align(uiVertexData.size(), 4));
        m.write(m.uiIndices, 0, uiIndexData.data(), align(uiIndexData.size(), 4));
        m.write(m.frameSize, 0, frame, sizeof frame);
        WGPUBindGroupEntry e[2] = {WGPU_BIND_GROUP_ENTRY_INIT, WGPU_BIND_GROUP_ENTRY_INIT};
        e[0].binding = 0;
        e[0].buffer = m.frameSize.buffer;
        e[0].size = 16;
        e[1].binding = 1;
        e[1].sampler = m.clampSampler;
        WGPUBindGroupDescriptor g = WGPU_BIND_GROUP_DESCRIPTOR_INIT;
        g.layout = m.uiLayout;
        g.entryCount = 2;
        g.entries = e;
        WGPUBindGroup uiGroup = wgpuDeviceCreateBindGroup(m.device, &g);
        transient.push_back(uiGroup);
        WGPURenderPassColorAttachment color = WGPU_RENDER_PASS_COLOR_ATTACHMENT_INIT;
        color.view = targetView;
        color.loadOp = WGPULoadOp_Load;
        color.storeOp = WGPUStoreOp_Store;
        WGPURenderPassDescriptor pass = WGPU_RENDER_PASS_DESCRIPTOR_INIT;
        pass.colorAttachmentCount = 1;
        pass.colorAttachments = &color;
        WGPURenderPassEncoder rp = wgpuCommandEncoderBeginRenderPass(encoder, &pass);
        wgpuRenderPassEncoderSetPipeline(rp, m.uiPipeline);
        wgpuRenderPassEncoderSetBindGroup(rp, 0, uiGroup, 0, nullptr);
        wgpuRenderPassEncoderSetIndexBuffer(rp, m.uiIndices.buffer, WGPUIndexFormat_Uint16, 0, WGPU_WHOLE_SIZE);
        for (const UiDraw& u : uiDraws) {
            wgpuRenderPassEncoderSetScissorRect(rp, u.clip[0], u.clip[1], u.clip[2], u.clip[3]);
            wgpuRenderPassEncoderSetBindGroup(rp, 1, u.texture->group, 0, nullptr);
            wgpuRenderPassEncoderSetVertexBuffer(rp, 0, m.uiVertices.buffer, u.vertexAt, WGPU_WHOLE_SIZE);
            wgpuRenderPassEncoderDrawIndexed(rp, u.indexCount, 1, u.firstIndex, 0, 0);
        }
        wgpuRenderPassEncoderEnd(rp);
        wgpuRenderPassEncoderRelease(rp);
    }

    WGPUBuffer readback = nullptr;
    const std::uint32_t rowBytes = std::uint32_t(align(std::size_t(tw) * 4, 256));
    if (capturePath != nullptr) {
        WGPUBufferDescriptor d = WGPU_BUFFER_DESCRIPTOR_INIT;
        d.size = std::uint64_t(rowBytes) * th;
        d.usage = WGPUBufferUsage_MapRead | WGPUBufferUsage_CopyDst;
        readback = wgpuDeviceCreateBuffer(m.device, &d);
        WGPUTexelCopyTextureInfo src = WGPU_TEXEL_COPY_TEXTURE_INFO_INIT;
        src.texture = targetTexture;
        WGPUTexelCopyBufferInfo dst = WGPU_TEXEL_COPY_BUFFER_INFO_INIT;
        dst.buffer = readback;
        dst.layout.bytesPerRow = rowBytes;
        dst.layout.rowsPerImage = th;
        const WGPUExtent3D extent{tw, th, 1};
        wgpuCommandEncoderCopyTextureToBuffer(encoder, &src, &dst, &extent);
    }
    WGPUCommandBuffer commandBuffer = wgpuCommandEncoderFinish(encoder, nullptr);
    wgpuQueueSubmit(m.queue, 1, &commandBuffer);
    wgpuCommandBufferRelease(commandBuffer);
    wgpuCommandEncoderRelease(encoder);
    for (WGPUBindGroup g : transient) wgpuBindGroupRelease(g);

    bool ok = true;
    if (capturePath != nullptr) {
        std::atomic<int> mapped{0};
        WGPUBufferMapCallbackInfo cb = WGPU_BUFFER_MAP_CALLBACK_INFO_INIT;
        cb.mode = WGPUCallbackMode_AllowSpontaneous;
        cb.callback = [](WGPUMapAsyncStatus status, WGPUStringView, void* out, void*) {
            static_cast<std::atomic<int>*>(out)->store(status == WGPUMapAsyncStatus_Success ? 1 : -1);
        };
        cb.userdata1 = &mapped;
        wgpuBufferMapAsync(readback, WGPUMapMode_Read, 0, std::size_t(rowBytes) * th, cb);
#if !defined(__EMSCRIPTEN__)
        for (int i = 0; i < 1000 && mapped.load() == 0; ++i) wgpuDevicePoll(m.device, true, nullptr);
#endif
        ok = mapped.load() == 1;
        if (ok) {
            const auto* src = static_cast<const std::uint8_t*>(wgpuBufferGetConstMappedRange(readback, 0, std::size_t(rowBytes) * th));
            std::vector<unsigned char> rgba(std::size_t(tw) * th * 4);
            for (std::uint32_t y = 0; y < th; ++y)
                for (std::uint32_t x = 0; x < tw; ++x) {
                    const std::uint8_t* s = src + std::size_t(y) * rowBytes + std::size_t(x) * 4;
                    unsigned char* o = rgba.data() + (std::size_t(y) * tw + x) * 4;
                    o[0] = s[2];
                    o[1] = s[1];
                    o[2] = s[0];
                    o[3] = 255;
                }
            wgpuBufferUnmap(readback);
            ok = lodepng::encode(capturePath, rgba, tw, th) == 0;
        }
        wgpuBufferRelease(readback);
    } else {
#if !defined(__EMSCRIPTEN__)  // the browser shows the canvas's texture itself at the end of the animation frame
        wgpuSurfacePresent(m.surface);
#endif
        wgpuTextureViewRelease(targetView);
        wgpuTextureRelease(targetTexture);
    }
    return ok;
}

}  // namespace native_host
