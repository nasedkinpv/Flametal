#include "dk2_render/NativeLighting.h"

#include "dk2_render/FrameProtocol.h"
#include "dk2_jobs/JobPool.h"

#include <atomic>
#include <utility>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <unordered_map>

namespace dk2::render {
namespace {

constexpr float kK08 = 0.0625f;  // 0x66FF08
constexpr float kK0C = -1.0f;    // 0x66FF0C
constexpr float kK10 = 0.25f;    // 0x66FF10
constexpr float kMaxRadius = 3.99f;  // 16 * r^2 must stay below the 256-entry table
constexpr std::size_t kMaxLights = 8192u;  // a frame's lights (the Metal host has no cap; indices are 16-bit)

template <class T>
T load(const std::uint8_t* p) noexcept {
    T v;
    std::memcpy(&v, p, sizeof v);
    return v;
}

// Lights bucketed per world cell (1 unit) over their XY bounds.
struct LightGrid {
    explicit LightGrid(const std::vector<DK2MLight>& lights) {
        float lo[2] = {1e30f, 1e30f}, hi[2] = {-1e30f, -1e30f};
        for (const DK2MLight& l : lights) {
            if (l.dist_sq_limit <= 0.0f) continue;  // a slot nobody has (RelightCache)
            lo[0] = std::min(lo[0], l.px); hi[0] = std::max(hi[0], l.px);
            lo[1] = std::min(lo[1], l.py); hi[1] = std::max(hi[1], l.py);
            reach = std::max(reach, std::sqrt(l.dist_sq_limit));
        }
        if (lo[0] > hi[0]) return;
        x0 = static_cast<int>(std::floor(lo[0])); y0 = static_cast<int>(std::floor(lo[1]));
        w = static_cast<int>(std::floor(hi[0])) - x0 + 1; h = static_cast<int>(std::floor(hi[1])) - y0 + 1;
        cells.resize(static_cast<std::size_t>(w) * h);
        for (std::size_t i = 0; i < lights.size(); ++i)
            if (lights[i].dist_sq_limit > 0.0f)
            cells[static_cast<std::size_t>(static_cast<int>(std::floor(lights[i].py)) - y0) * w +
                  (static_cast<int>(std::floor(lights[i].px)) - x0)].push_back(static_cast<std::uint16_t>(i));
    }
    int cell(float v) const { return static_cast<int>(std::floor(v)); }
    const std::vector<std::uint16_t>& at(int gx, int gy) const {
        static const std::vector<std::uint16_t> none;
        const int cx = gx - x0, cy = gy - y0;
        if (cells.empty() || cx < 0 || cy < 0 || cx >= w || cy >= h) return none;
        return cells[static_cast<std::size_t>(cy) * w + cx];
    }
    std::vector<std::vector<std::uint16_t>> cells;
    int x0 = 0, y0 = 0, w = 0, h = 0;
    float reach = 0.0f;
};

DK2MLight toWire(const PointLight& l) noexcept {
    const float radius = std::clamp(l.radius, 1.05f, kMaxRadius);
    const float r2 = radius * radius;
    // Normalise so a surface one unit away, facing the light, receives
    // `intensity`: factor = (r2 - d2) * lut[16 d2] * atten * (n . (L - P)).
    const float lutAtOne = kK10 - kK0C / (16.0f * kK08);
    DK2MLight w{};
    w.px = l.x;
    w.py = l.y;
    w.pz = l.z;
    w.r = std::clamp(l.r, 0.0f, 4.0f);
    w.g = std::clamp(l.g, 0.0f, 4.0f);
    w.b = std::clamp(l.b, 0.0f, 4.0f);
    w.dist_sq_limit = r2;
    w.atten_scale = std::max(l.intensity, 0.0f) / ((r2 - 1.0f) * lutAtOne);
    w.facing_scale = 1.0f;
    w.no_shadow = l.shadow ? 0.0f : 1.0f;
    w.fill = l.fill ? 1.0f : 0.0f;
    w.glow = DK2M_LIGHT_GLOW(l.glowReach, std::clamp(l.glowEmissive, 0.0f, 8.0f));
    return w;
}

// Where a light's bearer stands (PointLight::bearerX, Y), or the light itself.
std::array<float, 2> bearerOf(const PointLight& l) noexcept {
    return {std::isnan(l.bearerX) ? l.x : l.bearerX, std::isnan(l.bearerY) ? l.y : l.bearerY};
}

// A colour over 1 scaled down whole (LightingParams::keepHue): what the host does with
// DK2M_DRAW_MESH_KEEP_HUE, for the light this pass adds into a vertex's 8-bit base colour.
void keepHue(float rgb[3]) noexcept {
    const float peak = std::max({rgb[0], rgb[1], rgb[2]});
    if (peak > 1.0f)
        for (int k = 0; k < 3; ++k) rgb[k] /= peak;
}

// A water vertex's position (its float bits), for the frame's table of lit corners.
struct WaterCorner {
    std::uint32_t bits[3];
    bool operator==(const WaterCorner& o) const noexcept { return std::memcmp(bits, o.bits, sizeof bits) == 0; }
};
struct WaterCornerHash {
    std::size_t operator()(const WaterCorner& c) const noexcept {
        std::uint64_t h = (std::uint64_t(c.bits[0]) << 32 | c.bits[1]) * 0x9E3779B97F4A7C15ull;
        return static_cast<std::size_t>((h ^ h >> 29 ^ c.bits[2]) * 0xFF51AFD7ED558CCDull >> 16);
    }
};

// One light's term at a vertex, as the host's vertex shader adds it
// (HostShaders.metal accumulateLights): for lights this pass adds itself.
void addLight(const DK2MLight& w, const float p[3], const float n[3], float rgb[3]) noexcept {
    const float d[3] = {p[0] - w.px, p[1] - w.py, p[2] - w.pz};
    const float d2 = d[0] * d[0] + d[1] * d[1] + d[2] * d[2];
    if (!(d2 < w.dist_sq_limit)) return;
    if (d2 >= 16.0f) return;
    float factor = 1.0f;
    if (d2 >= 1e-6f) {  // the table's curve, as the shaders (HostShaderTypes.metal lightFactor)
        const float facing = -(n[0] * d[0] + n[1] * d[1] + n[2] * d[2]) * w.facing_scale;
        if (facing < 0.0f) return;
        factor = std::min((w.dist_sq_limit - d2) * (kK10 - kK0C / (16.0f * d2 * kK08)) * w.atten_scale * facing, 1.0f);
    }
    rgb[0] += w.r * factor;
    rgb[1] += w.g * factor;
    rgb[2] += w.b * factor;
}

// What a draw's lights are chosen by: the light at its steady intensity (PointLight::steady).
float rankOf(const PointLight& l) noexcept {
    PointLight rest = l;
    if (l.steady > 0.0f) rest.intensity = l.steady;
    const DK2MLight w = toWire(rest);
    return std::max({w.r, w.g, w.b}) * w.atten_scale;
}

// A draw's bytes in 128 bits (four lanes of multiply and shift, folded to two words).
void sum128(const std::uint8_t* p, std::size_t n, std::uint64_t& a, std::uint64_t& b) noexcept {
    static constexpr std::uint64_t k[4] = {0x9E3779B97F4A7C15ull, 0xC2B2AE3D27D4EB4Full, 0x165667B19E3779F9ull, 0xFF51AFD7ED558CCDull};
    std::uint64_t h[4] = {n, ~std::uint64_t(n), 0x27D4EB2F165667C5ull, 0x85EBCA77C2B2AE63ull};
    const auto step = [&](const std::uint8_t* q) {
        for (int i = 0; i < 4; ++i) {
            std::uint64_t w;
            std::memcpy(&w, q + 8 * i, sizeof w);
            h[i] = (h[i] ^ w) * k[i];
            h[i] ^= h[i] >> 31;
        }
    };
    for (; n >= 32; p += 32, n -= 32) step(p);
    std::uint8_t tail[32] = {};
    std::memcpy(tail, p, n);
    step(tail);
    a = (h[0] ^ (h[1] << 23 | h[1] >> 41)) * k[2] ^ h[2];
    b = (h[2] ^ (h[3] << 29 | h[3] >> 35)) * k[0] ^ h[1] ^ h[3];
}

struct LightKey {  // a light but for how bright it is just now
    float v[8];
    std::uint32_t kind;
    bool operator==(const LightKey& o) const noexcept { return std::memcmp(v, o.v, sizeof v) == 0 && kind == o.kind; }
};
struct LightKeyHash {
    std::size_t operator()(const LightKey& key) const noexcept {
        std::uint64_t h = key.kind + 0x9E3779B97F4A7C15ull;
        for (const float f : key.v) {
            std::uint32_t bits;
            std::memcpy(&bits, &f, sizeof bits);
            h = (h ^ bits) * 0xFF51AFD7ED558CCDull;
            h ^= h >> 29;
        }
        return static_cast<std::size_t>(h);
    }
};

}  // namespace

struct RelightCache::Impl {
    // When something last changed in each cell (the frame's number), spread as far as it reaches - a
    // light by its own radius, a touched cell by the longest (under 4) - so a draw looks only at the
    // cells its own box lies on: a light came, went or moved there, a cell was touched. A light whose
    // brightness alone changed (a torch's flicker) is noted by its slot: it matters only to the draws
    // that hold it in their vertices. What was lit in an earlier frame than a change is lit again.
    static constexpr int kSide = 512, kOrigin = 128, kReach = 4;
    std::uint32_t frame = 1;  // this frame's number
    std::vector<std::uint32_t> stamp = std::vector<std::uint32_t>(std::size_t(kSide) * kSide, 0);
    std::uint32_t lastChange = 0, lastBrighter = 0, allChanged = 0;
    static int cell(int v) noexcept { return std::clamp(v + kOrigin, 0, kSide - 1); }
    void mark(float x, float y, int spread) {
        const int cx = static_cast<int>(std::floor(x)), cy = static_cast<int>(std::floor(y));
        for (int gy = cell(cy - spread); gy <= cell(cy + spread); ++gy)
            for (int gx = cell(cx - spread); gx <= cell(cx + spread); ++gx) stamp[std::size_t(gy) * kSide + gx] = frame;
        lastChange = frame;
    }
    // Whether what was lit in frame `lit`, its box on these cells, these lights in its vertices, is to be lit again.
    bool changedSince(std::uint32_t lit, const int box[4], const std::vector<std::uint16_t>* baked) const noexcept {
        if (allChanged > lit) return true;
        if (baked != nullptr && lastBrighter > lit)
            for (const std::uint16_t slot : *baked)
                if (brighter[slot] > lit) return true;
        if (lastChange <= lit) return false;
        const int gx0 = cell(box[0]), gy0 = cell(box[1]), gx1 = cell(box[2]), gy1 = cell(box[3]);
        if (std::int64_t(gx1 - gx0 + 1) * (gy1 - gy0 + 1) > 4096) return true;  // a draw over much of the map: not worth the look
        for (int gy = gy0; gy <= gy1; ++gy)
            for (int gx = gx0; gx <= gx1; ++gx)
                if (stamp[std::size_t(gy) * kSide + gx] > lit) return true;
        return false;
    }

    // A light reaches a draw when it is nearer its box than its radius: no cell further than this.
    static int reachOf(const DK2MLight& w) noexcept { return static_cast<int>(std::ceil(std::sqrt(w.dist_sq_limit))); }
    // The lights, each in its slot while it lives.
    std::vector<DK2MLight> wire;
    std::vector<float> rank;
    std::vector<std::array<float, 2>> bearer;  // where its bearer's model stands (PointLight::bearerX, Y; else the light's own x, y)
    std::vector<LightKey> keys;
    std::vector<std::uint8_t> live, seen;
    std::vector<std::uint32_t> brighter;  // the frame its brightness last changed
    std::vector<std::uint16_t> spare;
    std::unordered_multimap<LightKey, std::uint16_t, LightKeyHash> slotOf;
    std::uint32_t liveCount = 0;
    // This frame's lights that came, went or moved (a light that moved keeps its slot): a draw
    // judged true last frame is asked about these alone - a light out of its reach before and after
    // changes nothing for it, nor does one in its list before and after (the list is slots, in the
    // slots' order while nothing is cut) - instead of every draw near a carried lantern being lit again.
    struct Event { bool hadOld, hasNew; float old[3], now[3], reach2; bool casts; };  // casts: the light casts shadows (the host's, per pixel: `blocked` leaves it be)
    std::vector<Event> events;
    std::vector<std::uint32_t> lightStamp = std::vector<std::uint32_t>(std::size_t(kSide) * kSide, 0);
    std::uint32_t lastLight = 0;
    void markLight(float x, float y, int spread) {
        const int cx = static_cast<int>(std::floor(x)), cy = static_cast<int>(std::floor(y));
        for (int gy = cell(cy - spread); gy <= cell(cy + spread); ++gy)
            for (int gx = cell(cx - spread); gx <= cell(cx + spread); ++gx) lightStamp[std::size_t(gy) * kSide + gx] = frame;
        lastLight = frame;
    }
    bool lightsChangedSince(std::uint32_t since, const int box[4]) const noexcept {
        if (lastLight <= since) return false;
        const int gx0 = cell(box[0]), gy0 = cell(box[1]), gx1 = cell(box[2]), gy1 = cell(box[3]);
        if (std::int64_t(gx1 - gx0 + 1) * (gy1 - gy0 + 1) > 4096) return true;
        for (int gy = gy0; gy <= gy1; ++gy)
            for (int gx = gx0; gx <= gx1; ++gx)
                if (lightStamp[std::size_t(gy) * kSide + gx] > since) return true;
        return false;
    }
    bool lights(const std::vector<PointLight>& given) {
        events.clear();
        seen.assign(wire.size(), 0);
        const auto keyOf = [](const PointLight& l) {
            return LightKey{{l.x, l.y, l.z, l.r, l.g, l.b, l.radius, l.steady > 0.0f ? l.steady : l.intensity}, (l.shadow ? 1u : 0u) | (l.fill ? 2u : 0u)};
        };
        std::vector<std::uint32_t> strangers;  // the lights no slot has as they are
        for (std::uint32_t i = 0; i < given.size(); ++i) {
            const PointLight& l = given[i];
            const LightKey key = keyOf(l);
            int slot = -1;
            for (auto [it, end] = slotOf.equal_range(key); it != end && slot < 0; ++it)
                if (!seen[it->second]) slot = it->second;  // two alike take a slot each
            if (slot < 0) {
                strangers.push_back(i);
                continue;
            }
            const DK2MLight w = toWire(l);
            if (std::memcmp(&wire[slot], &w, sizeof w) != 0) {
                wire[slot] = w;
                brighter[slot] = lastBrighter = frame;
            }
            bearer[slot] = bearerOf(l);
            seen[slot] = 1;
        }
        std::vector<std::uint16_t> left;  // the slots whose lights did not come as they were
        for (std::size_t slot = 0; slot < wire.size(); ++slot)
            if (live[slot] && !seen[slot]) left.push_back(std::uint16_t(slot));
        for (const std::uint32_t i : strangers) {
            const PointLight& l = given[i];
            const LightKey key = keyOf(l);
            const DK2MLight w = toWire(l);
            // One of the left, the same but for where it is, and near: it moved. Its slot stays its own.
            int slot = -1;
            float nearest = 1.5f * 1.5f;
            for (const std::uint16_t candidate : left) {
                if (seen[candidate]) continue;
                const LightKey& k = keys[candidate];
                if (k.kind != key.kind || std::memcmp(k.v + 3, key.v + 3, 5 * sizeof(float)) != 0) continue;
                const float dx = k.v[0] - key.v[0], dy = k.v[1] - key.v[1], dz = k.v[2] - key.v[2];
                if (const float d2 = dx * dx + dy * dy + dz * dz; d2 < nearest) {
                    nearest = d2;
                    slot = candidate;
                }
            }
            Event e{};
            e.hasNew = true;
            e.now[0] = w.px, e.now[1] = w.py, e.now[2] = w.pz;
            e.reach2 = w.dist_sq_limit;
            e.casts = w.no_shadow == 0.0f;
            if (slot >= 0) {
                e.hadOld = true;
                e.old[0] = wire[slot].px, e.old[1] = wire[slot].py, e.old[2] = wire[slot].pz;
                markLight(wire[slot].px, wire[slot].py, reachOf(wire[slot]));
                for (auto [it, end] = slotOf.equal_range(keys[slot]); it != end; ++it)
                    if (it->second == slot) { slotOf.erase(it); break; }
                if (wire[slot].atten_scale != w.atten_scale) brighter[slot] = lastBrighter = frame;
            } else {
                if (!spare.empty()) {
                    slot = spare.back();
                    spare.pop_back();
                } else {
                    if (wire.size() >= kMaxLights) return false;
                    slot = int(wire.size());
                    wire.emplace_back();
                    rank.push_back(0);
                    bearer.push_back({0, 0});
                    keys.emplace_back();
                    live.push_back(0);
                    seen.push_back(0);
                    brighter.push_back(0);
                }
                live[slot] = 1;
                ++liveCount;
            }
            slotOf.emplace(key, std::uint16_t(slot));
            keys[slot] = key;
            wire[slot] = w;
            rank[slot] = rankOf(l);
            bearer[slot] = bearerOf(l);
            seen[slot] = 1;
            markLight(l.x, l.y, reachOf(w));
            events.push_back(e);
        }
        for (const std::uint16_t slot : left) {
            if (seen[slot]) continue;
            Event e{};
            e.hadOld = true;
            e.old[0] = wire[slot].px, e.old[1] = wire[slot].py, e.old[2] = wire[slot].pz;
            e.reach2 = wire[slot].dist_sq_limit;
            e.casts = wire[slot].no_shadow == 0.0f;
            events.push_back(e);
            markLight(wire[slot].px, wire[slot].py, reachOf(wire[slot]));
            for (auto [it, end] = slotOf.equal_range(keys[slot]); it != end; ++it)
                if (it->second == slot) { slotOf.erase(it); break; }
            wire[slot] = DK2MLight{};
            wire[slot].no_shadow = 1.0f;  // dark, out of reach of everything, casting nothing
            rank[slot] = 0;
            live[slot] = 0;
            spare.push_back(slot);
            --liveCount;
        }
        return true;
    }

    // The last frame's lit stream and its draws.
    struct Entry {
        std::uint64_t h1, h2;      // its bytes as they came
        std::size_t at;            // where it lies, lit
        std::size_t from;          // and where it came in this frame's stream
        std::uint32_t size;
        int box[4];                // the cells its box lies on
        std::uint8_t needs;        // 0: nothing makes it lit again; else a change in its cells does
        std::uint8_t lit, overflow, keep;  // what it adds to the frame's counts
        std::shared_ptr<const std::vector<std::uint16_t>> baked;  // the lights (slots) added into its vertices: their brightness too
    };
    std::vector<Entry> entries;
    std::vector<std::uint8_t> last;
    std::size_t lastSize = 0;
    std::uint64_t signature = 0;
    bool changedFor(const Entry& e) const noexcept {
        return e.needs != 0 && (changedSince(frame - 1, e.box, e.baked.get()) || lightsChangedSince(frame - 1, e.box));
    }

    // The kept draws (DK2M_COMMAND_KEEP): as the app gave them, and how each was last lit.
    struct Kept {
        std::vector<std::uint8_t> bytes;   // the inline draw as it came
        std::vector<std::uint8_t> shown;   // DK2_RELIGHT_VERIFY: as the host has it, lit
        float lo[2], hi[2];                // its box, world XY
        int box[4];                        // the cells of it
        float low[3], high[3];             // its box as the lighting measures it (its vertices' own)
        std::uint32_t lit = 0;             // the frame it was last lit in; 0: never
        std::uint32_t checked = 0;         // the last frame it was found still truly lit
        bool held = false;                 // the host has it
        bool heldBaked = false;            // with lights in its vertices: the next lighting sends them whole again
        std::uint8_t needs = 1, isLit = 0, overflow = 0, keep = 0;
        std::vector<std::uint16_t> baked;
    };
    std::vector<std::unique_ptr<Kept>> kept[2];  // by id: the app's from 0, the layer's own from 0x80000000
    static constexpr std::uint32_t kMaxKept = 1u << 22;
    bool forgetAll = true;  // the host is told to forget every kept draw, the next frame
    Kept* find(std::uint32_t id) const noexcept {
        const auto& table = kept[id >> 31];
        const std::uint32_t i = id & 0x7FFFFFFFu;
        return i < table.size() ? table[i].get() : nullptr;
    }
};

RelightCache::RelightCache() : impl(std::make_unique<Impl>()) {}
RelightCache::~RelightCache() = default;
void RelightCache::touch(int cellX, int cellY) { impl->mark(float(cellX), float(cellY), Impl::kReach); }
void RelightCache::clear() {
    impl->entries.clear();
    impl->lastSize = 0;
    impl->allChanged = impl->frame;
}
void RelightCache::newHost() { impl->forgetAll = true; }
bool RelightCache::keptBounds(std::uint32_t id, float lo[2], float hi[2]) const {
    const Impl::Kept* k = impl->find(id);
    if (k == nullptr) return false;
    for (int i = 0; i < 2; ++i) { lo[i] = std::min(lo[i], k->lo[i]); hi[i] = std::max(hi[i], k->hi[i]); }
    return true;
}

void contentSum(const std::uint8_t* p, std::size_t n, std::uint64_t& a, std::uint64_t& b) noexcept { sum128(p, n, a, b); }

void buildOriginalFalloffLut(float lut[256]) noexcept {
    lut[0] = -std::numeric_limits<float>::infinity();
    for (int i = 1; i < 256; ++i)
        lut[i] = kK10 - kK0C / (static_cast<float>(i) * kK08);
}

bool inlineDrawBoundsXY(const std::uint8_t* in, std::size_t bytes, std::uint32_t commands,
                        float lo[2], float hi[2], const RelightCache* cache) noexcept {
    if (in == nullptr) return false;
    const auto take = [&](const std::uint8_t* p, std::size_t size) {  // one inline draw's vertices
        const auto draw = load<DK2MDrawMeshInlineCommand>(p);
        if (std::size_t(draw.vertex_count) * sizeof(DK2MMeshVertex) > size - sizeof draw) return false;
        for (std::uint32_t v = 0; v < draw.vertex_count; ++v) {
            const auto vertex = load<DK2MMeshVertex>(p + sizeof draw + std::size_t(v) * sizeof(DK2MMeshVertex));
            lo[0] = std::min(lo[0], vertex.px); hi[0] = std::max(hi[0], vertex.px);
            lo[1] = std::min(lo[1], vertex.py); hi[1] = std::max(hi[1], vertex.py);
        }
        return true;
    };
    std::size_t off = 0;
    for (std::uint32_t c = 0; c < commands; ++c) {
        if (bytes - off < sizeof(DK2MCommandHeader)) return false;
        const auto header = load<DK2MCommandHeader>(in + off);
        if (header.size < sizeof(DK2MCommandHeader) || header.size > bytes - off) return false;
        if (header.type == DK2M_COMMAND_DRAW_MESH_INLINE && header.size >= sizeof(DK2MDrawMeshInlineCommand)) {
            if (!take(in + off, header.size)) return false;
        } else if (header.type == DK2M_COMMAND_KEEP && header.size >= sizeof(DK2MKeptCommand)) {
            const auto range = load<DK2MKeptCommand>(in + off);
            std::size_t at = off + sizeof range;
            for (std::uint32_t i = 0; i < range.count; ++i) {
                if (off + header.size - at < sizeof(DK2MDrawMeshInlineCommand)) return false;
                const auto draw = load<DK2MCommandHeader>(in + at);
                if (draw.size < sizeof(DK2MDrawMeshInlineCommand) || draw.size > off + header.size - at || !take(in + at, draw.size)) return false;
                at += draw.size;
            }
        } else if (header.type == DK2M_COMMAND_DRAW_KEPT && header.size >= sizeof(DK2MKeptCommand) && cache != nullptr) {
            const auto range = load<DK2MKeptCommand>(in + off);
            for (std::uint32_t i = 0; i < range.count; ++i) cache->keptBounds(range.first_id + i, lo, hi);
        }
        off += header.size;
    }
    return off == bytes;
}

bool relightCommands(const std::uint8_t* in, std::size_t bytes, std::uint32_t commands,
                     const std::vector<PointLight>& lights, const LightingParams& params,
                     CellAmbientFn ambientAt, void* ambientCtx,
                     std::vector<std::uint8_t>& out, std::uint32_t& outCommands,
                     RelightStats* stats, BlockedFn blocked, void* blockedCtx, RelightCache* cache) {
    RelightCache::Impl* const kept = cache != nullptr ? cache->impl.get() : nullptr;
    if (kept != nullptr) {
        if (cache->lightAll) cache->clear();
        // The last frame's lit stream is `out` as the last call left it: kept, and the other buffer filled.
        if (kept->lastSize != 0 && out.size() == kept->lastSize) out.swap(kept->last);
        else kept->entries.clear();
        kept->lastSize = 0;
    }
    out.clear();
    outCommands = 0;
    const auto fail = [&] {
        out.clear();
        if (kept != nullptr) { kept->entries.clear(); ++kept->frame; }
        return false;
    };
    if (in == nullptr || lights.size() > kMaxLights) return fail();
    RelightStats local{};

    // LIGHTS_SET: header, 256-float falloff table, DK2MLight records. With a cache the lights are
    // in its slots (a slot nobody has is a dark light); without, as they came.
    std::vector<DK2MLight> ownWire;
    std::vector<float> ownRank;
    std::vector<std::array<float, 2>> ownBearer;
    if (kept != nullptr) {
        if (!kept->lights(lights)) return fail();
    } else {
        ownWire.reserve(lights.size());
        for (const PointLight& l : lights) {
            ownWire.push_back(toWire(l));
            ownRank.push_back(rankOf(l));
            ownBearer.push_back(bearerOf(l));
        }
    }
    const std::vector<DK2MLight>& wire = kept != nullptr ? kept->wire : ownWire;
    const std::vector<float>& rank = kept != nullptr ? kept->rank : ownRank;
    const std::vector<std::array<float, 2>>& bearer = kept != nullptr ? kept->bearer : ownBearer;
    float lut[256];
    buildOriginalFalloffLut(lut);
    DK2MLightsSetCommand set{};
    set.header.type = DK2M_COMMAND_LIGHTS_SET;
    set.header.size = static_cast<std::uint32_t>(sizeof set + sizeof lut + wire.size() * sizeof(DK2MLight));
    set.light_count = static_cast<std::uint32_t>(wire.size());
    out.reserve(bytes + set.header.size);
    const auto append = [&out](const void* p, std::size_t n) {
        const auto* b = static_cast<const std::uint8_t*>(p);
        out.insert(out.end(), b, b + n);
    };
    append(&set, sizeof set);
    append(lut, sizeof lut);
    if (!wire.empty()) append(wire.data(), wire.size() * sizeof(DK2MLight));

    struct Candidate { bool caster; float strength; std::uint16_t index; };
    LightGrid grid(wire);
    const std::uint32_t litFlags = DK2M_DRAW_MESH_LIT | (params.keepHue ? std::uint32_t(DK2M_DRAW_MESH_KEEP_HUE) : 0u);
    // A worker's own: its candidates, its water corners (a corner's light is a function of the
    // position alone, so each worker lighting it again gives the same bytes), its counts.
    struct Scratch {
        std::vector<Candidate> candidates;
        // A corner: its colour, and the lights in it - every draw that has the corner holds those lights
        // in its vertices, the one that found the corner lit already too.
        struct Corner { std::uint32_t colour = 0; std::vector<std::uint16_t> lights; };
        std::unordered_map<WaterCorner, Corner, WaterCornerHash> water;
        RelightStats stats{};
        // The last posed draw's box and what it was given: a model's surfaces share one box and come
        // one after another, so its second surface on take the first's answer (the same bytes either way).
        float clipBox[6] = {0, 0, 0, 0, 0, 0};
        float clipAmbient[3] = {0, 0, 0};
        std::uint32_t clipKeep = ~0u;  // none yet
        std::uint16_t clipLights[DK2M_MAX_LIGHTS_PER_DRAW] = {};
        // The inline draw just lit, for the cache: the cells of its box, what makes it lit again, its counts.
        int box[4] = {0, 0, 0, 0};
        std::uint8_t needs = 0, lit = 0, overflow = 0, keep = 0;
        std::vector<std::uint16_t> baked;  // the lights added into its vertices
    };
    // One inline draw, lit in place (`at` is its command in `out`): reads only the frame's lights,
    // the parameters and the callbacks' grids, writes only its own bytes.
    // A model the host poses (DK2M_COMMAND_DRAW_CLIP): lit as an inline draw is, by the box its
    // command gives - the lights in reach of the box, the strongest the list has room for, the cell's
    // ambient under its middle. It brings no vertices: lights past the list are left out (a model is
    // a tile wide), and it has no block tops to take the cap's ambient.
    // NATIVE POLICY: a skinned model (a mod's, bone_count != 0) is not lit by the glow it carries (WorldStream
    // carryLight: the dragon's embers, the plague doctor's censer), a light inside its own box over its feet. The
    // original's falloff grows without bound near a light, so a glow riding half a tile up within the
    // body lit every face of it at its whole colour, flat (measured: the dragon's own light gave 0.62-0.78
    // of its 0.96 in a torchlit hall). It still lights the floor and whoever stands near; the strongest such
    // rides after the model's lights (DK2M_LIGHT_COUNT_GLOW) for a host to tint the model's rim with.
    const auto relightClip = [&](std::uint8_t* at, Scratch& s) -> bool {
        auto draw = load<DK2MDrawClipCommand>(at);
        ++s.stats.inlineDraws;
        if (draw.flags & DK2M_DRAW_MESH_ADDITIVE) return true;
        if (std::find(params.unlitTextures.begin(), params.unlitTextures.end(), draw.texture_id) != params.unlitTextures.end()) return true;
        const float* lo = draw.lo;
        const float* hi = draw.hi;
        const auto give = [&] {
            draw.flags |= litFlags;
            draw.ambient_r = s.clipAmbient[0];
            draw.ambient_g = s.clipAmbient[1];
            draw.ambient_b = s.clipAmbient[2];
            draw.light_count = s.clipKeep;
            std::memcpy(draw.light_indices, s.clipLights, sizeof draw.light_indices);
            std::memcpy(at, &draw, sizeof draw);
            ++s.stats.litDraws;
            s.stats.maxLightsOnDraw = std::max<std::uint32_t>(s.stats.maxLightsOnDraw, s.clipKeep & 0xFFFFu);
            return true;
        };
        if (s.clipKeep != ~0u && std::memcmp(s.clipBox, lo, 3 * sizeof(float)) == 0 && std::memcmp(s.clipBox + 3, hi, 3 * sizeof(float)) == 0) return give();
        s.candidates.clear();
        std::int32_t glow = -1;
        float glowStrength = 0.0f;
        const int gx0 = grid.cell(lo[0] - grid.reach), gx1 = grid.cell(hi[0] + grid.reach);
        const int gy0 = grid.cell(lo[1] - grid.reach), gy1 = grid.cell(hi[1] + grid.reach);
        for (int gy = gy0; gy <= gy1; ++gy)
        for (int gx = gx0; gx <= gx1; ++gx)
        for (const std::uint16_t i : grid.at(gx, gy)) {
            const DK2MLight& w = wire[i];
            const float p[3] = {w.px, w.py, w.pz};
            float d2 = 0.0f;
            for (int k = 0; k < 3; ++k) {
                const float q = std::clamp(p[k], lo[k], hi[k]);
                d2 += (p[k] - q) * (p[k] - q);
            }
            if (d2 >= w.dist_sq_limit) continue;
            // Its own glow (above): a light of its own (not a terrain fill light, no shadows: WorldStream carryLight)
            // riding at its feet's x, y, the place its model stands (world's translation). Taken by its box alone (as
            // 69a42208 did), the fill light of the tile it stood on and a neighbour's glow went out on it and came
            // back as it walked, frame to frame - the dark patches that flashed (measured: 0.4-0.6 of its light).
            // A light shown as its bearer's glow (DK2MLight.glow, config [glow]) is that for any posed model of its
            // bearer's, a game's clip too, wherever on the body it rides (its bearer's place is told: PointLight::bearerX).
            if (w.fill == 0.0f && std::abs(bearer[i][0] - draw.world[3]) < 1e-3f && std::abs(bearer[i][1] - draw.world[7]) < 1e-3f &&
                (w.glow != 0.0f || (draw.bone_count != 0 && d2 == 0.0f && w.no_shadow != 0.0f))) {
                if (rank[i] * w.dist_sq_limit > glowStrength) glow = i, glowStrength = rank[i] * w.dist_sq_limit;
                continue;
            }
            if (blocked != nullptr && !(params.hostShadowsCasters && w.no_shadow == 0.0f) &&  // (the host shadows a casting light per pixel)
                blocked(blockedCtx, w.px, w.py, w.pz, (lo[0] + hi[0]) * 0.5f, (lo[1] + hi[1]) * 0.5f, (lo[2] + hi[2]) * 0.5f)) continue;
            const float strength = rank[i] * (w.dist_sq_limit - d2);
            s.candidates.push_back({w.no_shadow == 0.0f, strength, i});
        }
        const std::size_t keep = std::min<std::size_t>(s.candidates.size(), DK2M_MAX_LIGHTS_PER_DRAW);
        std::partial_sort(s.candidates.begin(), s.candidates.begin() + keep, s.candidates.end(),
                          [](const Candidate& a, const Candidate& b) {
                              if (a.caster != b.caster) return a.caster;
                              return a.strength != b.strength ? a.strength > b.strength : a.index < b.index;
                          });
        float ambient[3] = {params.ambient[0], params.ambient[1], params.ambient[2]};
        if (ambientAt != nullptr) {
            float cell[3] = {0, 0, 0};
            ambientAt(ambientCtx, static_cast<int>(std::floor((lo[0] + hi[0]) * 0.5f)), static_cast<int>(std::floor((lo[1] + hi[1]) * 0.5f)), cell);
            for (int k = 0; k < 3; ++k) ambient[k] += cell[k];
        }
        std::memcpy(s.clipBox, lo, 3 * sizeof(float));
        std::memcpy(s.clipBox + 3, hi, 3 * sizeof(float));
        std::memcpy(s.clipAmbient, ambient, sizeof ambient);
        s.clipKeep = static_cast<std::uint32_t>(keep);
        std::memset(s.clipLights, 0, sizeof s.clipLights);
        for (std::size_t i = 0; i < keep; ++i) s.clipLights[i] = s.candidates[i].index;
        if (glow >= 0 && keep < DK2M_MAX_LIGHTS_PER_DRAW) {
            s.clipLights[keep] = static_cast<std::uint16_t>(glow);
            s.clipKeep |= DK2M_LIGHT_COUNT_GLOW;
        }
        return give();
    };
    const auto relightDraw = [&](std::uint8_t* at, std::uint32_t size, Scratch& s) -> bool {
            if (load<DK2MCommandHeader>(at).type == DK2M_COMMAND_DRAW_CLIP) return relightClip(at, s);
            auto draw = load<DK2MDrawMeshInlineCommand>(at);
            const std::size_t vertexBytes = std::size_t(draw.vertex_count) * sizeof(DK2MMeshVertex);
            if (vertexBytes > size - sizeof draw) return false;
            ++s.stats.inlineDraws;
            s.needs = s.lit = s.overflow = s.keep = 0;
            s.baked.clear();
            // An additive draw is a glow (a flame, sparkles, a spell's light):
            // it shines by itself, in its own colours, not lit by others.
            if (draw.flags & DK2M_DRAW_MESH_ADDITIVE) return true;
            std::uint8_t* vertices = at + sizeof draw;

            float lo[3] = {std::numeric_limits<float>::max(), std::numeric_limits<float>::max(),
                           std::numeric_limits<float>::max()};
            float hi[3] = {-lo[0], -lo[1], -lo[2]};
            for (std::uint32_t v = 0; v < draw.vertex_count; ++v) {
                std::uint8_t* vp = vertices + std::size_t(v) * sizeof(DK2MMeshVertex);
                auto vertex = load<DK2MMeshVertex>(vp);
                const float p[3] = {vertex.px, vertex.py, vertex.pz};
                for (int k = 0; k < 3; ++k) { lo[k] = std::min(lo[k], p[k]); hi[k] = std::max(hi[k], p[k]); }
                vertex.base_color &= 0xFF000000u;  // lights and ambient supply the colour
                // A block top (at the cap plane z = -2, facing up - up is -z): the cap
                // ambient, so the map reads from above whatever draw the top is part
                // of (a pillar's walls and top are one mesh); it adds as the base colour.
                if (vertex.pz <= -1.99f && vertex.pz >= -2.01f && vertex.nz < -0.7f) {
                    std::uint32_t rgb = 0;
                    for (int k = 0; k < 3; ++k)
                        rgb |= std::uint32_t(std::clamp(params.capAmbient[k], 0.0f, 1.0f) * 255.0f + 0.5f) << (16 - 8 * k);
                    vertex.base_color |= rgb;
                }
                std::memcpy(vp, &vertex, sizeof vertex);
            }
            if (draw.vertex_count == 0) return true;
            s.box[0] = grid.cell(lo[0]), s.box[1] = grid.cell(lo[1]), s.box[2] = grid.cell(hi[0]), s.box[3] = grid.cell(hi[1]);
            if (std::find(params.unlitTextures.begin(), params.unlitTextures.end(), draw.texture_id) !=
                params.unlitTextures.end()) {
                for (std::uint32_t v = 0; v < draw.vertex_count; ++v) {
                    std::uint8_t* vp = vertices + std::size_t(v) * sizeof(DK2MMeshVertex);
                    auto vertex = load<DK2MMeshVertex>(vp);
                    vertex.base_color |= 0x00FFFFFFu;
                    std::memcpy(vp, &vertex, sizeof vertex);
                }
                return true;
            }

            // Water is one surface drawn a chunk at a time, and a lake's own
            // cell lights are far more than a draw's list holds: cut to the
            // list a chunk at a time, neighbouring chunks kept different lights
            // and the lake showed its chunks as squares. Its vertices are lit
            // here instead, by every light in reach, the cell ambient as the
            // mean of the four cells at the corner, walls tried a vertex at a
            // time: a function of the position alone, so chunks meet exactly.
            if (draw.flags & DK2M_DRAW_MESH_LIQUID_WATER) {
                for (std::uint32_t v = 0; v < draw.vertex_count; ++v) {
                    std::uint8_t* vp = vertices + std::size_t(v) * sizeof(DK2MMeshVertex);
                    auto vertex = load<DK2MMeshVertex>(vp);
                    const float p[3] = {vertex.px, vertex.py, vertex.pz}, n[3] = {vertex.nx, vertex.ny, vertex.nz};
                    // A corner is shared by up to four tiles (and their chunks): lit once a frame.
                    WaterCorner key{};
                    std::memcpy(key.bits, p, sizeof key.bits);
                    const auto [corner, fresh] = s.water.try_emplace(key);
                    if (fresh) {
                        float rgb[3] = {0, 0, 0};
                        if (ambientAt != nullptr) {
                            const int cx = static_cast<int>(std::floor(p[0] + 0.5f)), cy = static_cast<int>(std::floor(p[1] + 0.5f));
                            for (int k = 0; k < 4; ++k) {
                                float cell[3] = {0, 0, 0};
                                ambientAt(ambientCtx, cx - (k & 1), cy - (k >> 1), cell);
                                for (int c3 = 0; c3 < 3; ++c3) rgb[c3] += cell[c3] * 0.25f;
                            }
                        }
                        for (int gy = grid.cell(p[1] - grid.reach); gy <= grid.cell(p[1] + grid.reach); ++gy) {
                            // The row's cells within reach: the circle's chord, not the square's side.
                            const float off = std::max({float(gy) - p[1], p[1] - float(gy + 1), 0.0f});
                            const float half = std::sqrt(std::max(grid.reach * grid.reach - off * off, 0.0f));
                            for (int gx = grid.cell(p[0] - half); gx <= grid.cell(p[0] + half); ++gx)
                            for (const std::uint16_t i : grid.at(gx, gy)) {
                                const DK2MLight& w = wire[i];
                                const float dx = p[0] - w.px, dy = p[1] - w.py;
                                if (dx * dx + dy * dy >= w.dist_sq_limit) continue;
                                if (blocked != nullptr && blocked(blockedCtx, w.px, w.py, w.pz, p[0], p[1], p[2])) continue;
                                addLight(w, p, n, rgb);
                                corner->second.lights.push_back(i);
                            }
                        }
                        if (params.keepHue) keepHue(rgb);
                        for (int k = 0; k < 3; ++k)
                            corner->second.colour |= std::uint32_t(std::clamp(rgb[k], 0.0f, 1.0f) * 255.0f + 0.5f) << (16 - 8 * k);
                    }
                    vertex.base_color |= corner->second.colour;
                    s.baked.insert(s.baked.end(), corner->second.lights.begin(), corner->second.lights.end());
                    std::memcpy(vp, &vertex, sizeof vertex);
                }
                draw.flags |= litFlags;  // the frame's and the global ambient still add; no lights of its own
                draw.ambient_r = params.ambient[0];
                draw.ambient_g = params.ambient[1];
                draw.ambient_b = params.ambient[2];
                draw.light_count = 0;
                std::memset(draw.light_indices, 0, sizeof draw.light_indices);
                std::memcpy(at, &draw, sizeof draw);
                ++s.stats.litDraws;
                s.needs = 1;  // every light in reach is in its vertices (s.baked)
                s.lit = 1;
                return true;
            }

            s.candidates.clear();
            // Only lights bucketed in grid cells overlapping the draw's
            // bounds grown by the largest radius can reach it.
            const int gx0 = grid.cell(lo[0] - grid.reach), gx1 = grid.cell(hi[0] + grid.reach);
            const int gy0 = grid.cell(lo[1] - grid.reach), gy1 = grid.cell(hi[1] + grid.reach);
            for (int gy = gy0; gy <= gy1; ++gy)
            for (int gx = gx0; gx <= gx1; ++gx)
            for (const std::uint16_t i : grid.at(gx, gy)) {
                const DK2MLight& w = wire[i];
                const float p[3] = {w.px, w.py, w.pz};
                float d2 = 0.0f;
                for (int k = 0; k < 3; ++k) {
                    const float q = std::clamp(p[k], lo[k], hi[k]);
                    d2 += (p[k] - q) * (p[k] - q);
                }
                if (d2 >= w.dist_sq_limit) continue;
                if (blocked != nullptr && !(params.hostShadowsCasters && w.no_shadow == 0.0f) &&  // (the host shadows a casting light per pixel)
                blocked(blockedCtx, w.px, w.py, w.pz, (lo[0] + hi[0]) * 0.5f, (lo[1] + hi[1]) * 0.5f, (lo[2] + hi[2]) * 0.5f)) continue;
                // Rank by what the light can add at the draw's nearest point
                // (brightest channel x attenuation x remaining range), shadow
                // casters first: by distance alone every light inside a large
                // draw ties at 0 and the cut drops arbitrary ones (seams).
                const float strength = rank[i] * (w.dist_sq_limit - d2);
                s.candidates.push_back({w.no_shadow == 0.0f, strength, i});
            }
            const std::size_t keep = std::min<std::size_t>(s.candidates.size(), DK2M_MAX_LIGHTS_PER_DRAW);
            // All of them fit: listed in their slots' order (casters first), so a list says who is in it
            // and no more - a light moving inside the draw's reach leaves the list as it is. Else the
            // strongest are kept, in their order.
            if (s.candidates.size() <= keep)
                std::sort(s.candidates.begin(), s.candidates.end(),
                          [](const Candidate& a, const Candidate& b) { return a.caster != b.caster ? a.caster : a.index < b.index; });
            else
            std::partial_sort(s.candidates.begin(), s.candidates.begin() + keep, s.candidates.end(),
                              [](const Candidate& a, const Candidate& b) {
                                  if (a.caster != b.caster) return a.caster;
                                  return a.strength != b.strength ? a.strength > b.strength : a.index < b.index;
                              });
            // No light is dropped: those the list has no room for (the weakest
            // here) are added to the vertices' base colour instead, by the same
            // term. Cut off, they left a step along every edge where two draws'
            // lists differed - ground beside a lake or lava, where each cell is
            // a light, lit a tile at a time.
            if (s.candidates.size() > keep) {
                for (std::uint32_t v = 0; v < draw.vertex_count; ++v) {
                    std::uint8_t* vp = vertices + std::size_t(v) * sizeof(DK2MMeshVertex);
                    auto vertex = load<DK2MMeshVertex>(vp);
                    const float p[3] = {vertex.px, vertex.py, vertex.pz}, n[3] = {vertex.nx, vertex.ny, vertex.nz};
                    float rgb[3] = {0, 0, 0};
                    for (std::size_t i = keep; i < s.candidates.size(); ++i) addLight(wire[s.candidates[i].index], p, n, rgb);
                    std::uint32_t color = vertex.base_color & 0xFF000000u;
                    for (int k = 0; k < 3; ++k) rgb[k] += float((vertex.base_color >> (16 - 8 * k)) & 0xFFu) / 255.0f;  // the cap ambient
                    if (params.keepHue) keepHue(rgb);
                    for (int k = 0; k < 3; ++k) color |= std::uint32_t(std::clamp(rgb[k], 0.0f, 1.0f) * 255.0f + 0.5f) << (16 - 8 * k);
                    vertex.base_color = color;
                    std::memcpy(vp, &vertex, sizeof vertex);
                }
                ++s.stats.overflowDraws;
                s.overflow = 1;
                for (std::size_t i = keep; i < s.candidates.size(); ++i) s.baked.push_back(s.candidates[i].index);
            }

            float ambient[3] = {params.ambient[0], params.ambient[1], params.ambient[2]};
            if (ambientAt != nullptr) {
                float cell[3] = {0, 0, 0};
                ambientAt(ambientCtx, static_cast<int>(std::floor((lo[0] + hi[0]) * 0.5f)),
                          static_cast<int>(std::floor((lo[1] + hi[1]) * 0.5f)), cell);
                for (int k = 0; k < 3; ++k) ambient[k] += cell[k];
            }
            draw.flags |= litFlags;
            draw.ambient_r = ambient[0];
            draw.ambient_g = ambient[1];
            draw.ambient_b = ambient[2];
            draw.light_count = static_cast<std::uint32_t>(keep);
            std::memset(draw.light_indices, 0, sizeof draw.light_indices);
            for (std::size_t i = 0; i < keep; ++i) draw.light_indices[i] = s.candidates[i].index;
            std::memcpy(at, &draw, sizeof draw);
            ++s.stats.litDraws;
            s.stats.maxLightsOnDraw = std::max<std::uint32_t>(s.stats.maxLightsOnDraw, static_cast<std::uint32_t>(keep));
            s.needs = 1;  // its lights are a list of slots; past the list, in its vertices (s.baked)
            s.lit = 1;
            s.keep = static_cast<std::uint8_t>(keep);
            return true;
    };

    // A cache's first frame, or a host that holds nothing: whatever the host kept is another level's (or nothing).
    std::uint32_t added = 0, taken = 0;  // commands this pass adds to the stream, and takes out of it
    if (kept != nullptr && kept->forgetAll) {
        DK2MKeptCommand all{};
        all.header.type = DK2M_COMMAND_DROP_KEPT;
        all.header.size = sizeof all;
        all.count = DK2M_KEPT_ALL;
        append(&all, sizeof all);
        ++added;
        kept->forgetAll = false;
        for (auto& table : kept->kept)
            for (auto& k : table)
                if (k) k->held = false;
    }
    // What the callbacks and the parameters answer by, as far as a cached draw goes: changed, all are lit again.
    if (kept != nullptr) {
        std::uint64_t sig = (ambientAt != nullptr ? 1u : 0u) | (blocked != nullptr ? 2u : 0u) | (params.keepHue ? 4u : 0u) | (params.hostShadowsCasters ? 8u : 0u), unused = 0;
        const float values[6] = {params.ambient[0], params.ambient[1], params.ambient[2], params.capAmbient[0], params.capAmbient[1], params.capAmbient[2]};
        std::uint64_t a = 0;
        sum128(reinterpret_cast<const std::uint8_t*>(values), sizeof values, a, unused);
        sig ^= a;
        if (!params.unlitTextures.empty()) {
            sum128(reinterpret_cast<const std::uint8_t*>(params.unlitTextures.data()), params.unlitTextures.size() * sizeof(std::uint32_t), a, unused);
            sig ^= a * 3u;
        }
        if (sig != kept->signature) {
            kept->entries.clear();
            kept->allChanged = kept->frame;  // the kept draws too
        }
        kept->signature = sig;
    }

    // Every command is passed on as it came - or, an inline draw the cache has and nothing changed
    // for, as it was lit last frame; the other draws are then lit where they lie. The kept draws
    // (KEEP) are taken in here and not passed on as they came: each goes to the host lit, when it is
    // first drawn (DRAW_KEPT), and again - whole, or its lighting alone - when what it was lit by changed.
    using Entry = RelightCache::Impl::Entry;
    using Kept = RelightCache::Impl::Kept;
    static const bool kVerify = std::getenv("DK2_RELIGHT_VERIFY") != nullptr;
    const std::size_t lead = out.size();
    out.reserve(lead + bytes);
    struct Draw { std::size_t at; std::uint32_t size, entry; };  // entry: its place in `entries`, ~0: not kept (a posed model)
    std::vector<Draw> draws;
    std::vector<Entry> entries;
    std::vector<std::uint32_t> reused;
    std::unordered_map<std::uint64_t, std::uint32_t> byBytes;  // the last frame's draws, looked up once the order breaks
    bool indexed = false;
    std::size_t off = 0, copied = 0, next = 0, unseen = 0;  // unseen: inline draws whose bytes the last frame did not have
    std::size_t keptShown = 0, keptLit = 0, keptDiffer = 0;
    Scratch mine;  // the kept draws are lit here, as they come
    std::vector<std::uint8_t> work;
    const auto flush = [&](std::size_t to) {  // the stream up to here, as it came
        out.insert(out.end(), in + copied, in + to);
        copied = to;
    };
    // A kept draw about to be drawn: lit if it never was, or no longer truly; the host given what changed.
    const auto show = [&](std::uint32_t id) {
        Kept* k = kept->find(id);
        if (k == nullptr) return;
        bool stale = k->lit == 0;
        if (!stale && k->needs != 0) {
            if (kept->changedSince(k->checked, k->box, k->baked.empty() ? nullptr : &k->baked)) {
                stale = true;
            } else if (kept->lightsChangedSince(k->checked, k->box)) {
                // Lights changed near it. Found true last frame, it is asked about this frame's alone; else lit again.
                stale = k->checked + 1 != kept->frame;
                const bool listed = !k->overflow && k->baked.empty();  // every light in reach is in its list, none in its vertices
                const auto reaches = [&](const float at[3], float reach2, bool casts) {
                    float d2 = 0.0f;
                    for (int a = 0; a < (listed ? 3 : 2); ++a) {  // as relightDraw measures; water by the ground's two (a vertex at a time there: no nearer than this)
                        const float q = std::clamp(at[a], k->low[a], k->high[a]);
                        d2 += (at[a] - q) * (at[a] - q);
                    }
                    if (d2 >= reach2) return false;
                    return !(listed && blocked != nullptr && !(params.hostShadowsCasters && casts) &&  // (as relightDraw asks)
                             blocked(blockedCtx, at[0], at[1], at[2], (k->low[0] + k->high[0]) * 0.5f, (k->low[1] + k->high[1]) * 0.5f, (k->low[2] + k->high[2]) * 0.5f));
                };
                for (std::size_t i = 0; i < kept->events.size() && !stale; ++i) {
                    const RelightCache::Impl::Event& e = kept->events[i];
                    const bool before = e.hadOld && reaches(e.old, e.reach2, e.casts), after = e.hasNew && reaches(e.now, e.reach2, e.casts);
                    stale = (before || after) && !(before && after && listed);
                }
            }
        }
        if (!stale) k->checked = kept->frame;
        if (!stale && k->held) {
            ++keptShown;
            ++local.inlineDraws;
            local.litDraws += k->isLit;
            local.overflowDraws += k->overflow;
            local.maxLightsOnDraw = std::max<std::uint32_t>(local.maxLightsOnDraw, k->keep);
            if (kVerify) {
                work = k->bytes;
                Scratch again;
                relightDraw(work.data(), std::uint32_t(work.size()), again);
                if (work != k->shown) ++keptDiffer;
            }
            return;
        }
        ++keptLit;
        work = k->bytes;
        if (!relightDraw(work.data(), std::uint32_t(work.size()), mine)) return;
        k->needs = mine.needs, k->isLit = mine.lit, k->overflow = mine.overflow, k->keep = mine.keep;
        std::memcpy(k->box, mine.box, sizeof k->box);
        std::sort(mine.baked.begin(), mine.baked.end());
        mine.baked.erase(std::unique(mine.baked.begin(), mine.baked.end()), mine.baked.end());
        k->baked = mine.baked;
        k->lit = k->checked = kept->frame;
        if (kVerify) k->shown = work;
        // Its vertices change only with lights in them: else the host has them, and takes the lighting alone.
        if (!k->held || !k->baked.empty() || k->heldBaked) {
            DK2MKeptCommand keep{};
            keep.header.type = DK2M_COMMAND_KEEP;
            keep.header.size = std::uint32_t(sizeof keep + work.size());
            keep.first_id = id;
            keep.count = 1;
            append(&keep, sizeof keep);
            append(work.data(), work.size());
        } else {
            const auto lit = load<DK2MDrawMeshInlineCommand>(work.data());
            DK2MKeptLightsCommand lights{};
            lights.header.type = DK2M_COMMAND_KEPT_LIGHTS;
            lights.header.size = sizeof lights;
            lights.id = id;
            lights.flags = lit.flags;
            lights.ambient_r = lit.ambient_r, lights.ambient_g = lit.ambient_g, lights.ambient_b = lit.ambient_b;
            lights.light_count = lit.light_count;
            std::memcpy(lights.light_indices, lit.light_indices, sizeof lights.light_indices);
            append(&lights, sizeof lights);
        }
        ++added;
        k->held = true;
        k->heldBaked = !k->baked.empty();
    };
    for (std::uint32_t c = 0; c < commands; ++c) {
        if (bytes - off < sizeof(DK2MCommandHeader)) return fail();
        const auto header = load<DK2MCommandHeader>(in + off);
        if (header.size < sizeof(DK2MCommandHeader) || header.size > bytes - off) return fail();
        const bool inlineDraw = header.type == DK2M_COMMAND_DRAW_MESH_INLINE && header.size >= sizeof(DK2MDrawMeshInlineCommand);
        const bool keptCommand = kept != nullptr && header.size >= sizeof(DK2MKeptCommand) &&
                                 (header.type == DK2M_COMMAND_KEEP || header.type == DK2M_COMMAND_DRAW_KEPT || header.type == DK2M_COMMAND_DROP_KEPT);
        if (keptCommand) {
            const auto range = load<DK2MKeptCommand>(in + off);
            auto& table = kept->kept[range.first_id >> 31];
            const std::uint32_t first = range.first_id & 0x7FFFFFFFu;
            if (range.count > RelightCache::Impl::kMaxKept || first > RelightCache::Impl::kMaxKept - range.count) return fail();
            if (header.type == DK2M_COMMAND_KEEP) {
                // Taken in: its draws, each with its box. One the cache has with the same bytes stays as it is.
                flush(off);
                copied = off + header.size;
                ++taken;
                if (table.size() < first + range.count) table.resize(first + range.count);
                std::size_t at = off + sizeof range;
                for (std::uint32_t i = 0; i < range.count; ++i) {
                    if (off + header.size - at < sizeof(DK2MDrawMeshInlineCommand)) return fail();
                    const auto draw = load<DK2MDrawMeshInlineCommand>(in + at);
                    if (draw.header.type != DK2M_COMMAND_DRAW_MESH_INLINE || draw.header.size < sizeof draw || draw.header.size > off + header.size - at ||
                        std::size_t(draw.vertex_count) * sizeof(DK2MMeshVertex) > draw.header.size - sizeof draw)
                        return fail();
                    std::unique_ptr<Kept>& slot = table[first + i];
                    if (slot == nullptr || slot->bytes.size() != draw.header.size || std::memcmp(slot->bytes.data(), in + at, draw.header.size) != 0) {
                        const bool held = slot != nullptr && slot->held;
                        slot = std::make_unique<Kept>();
                        slot->bytes.assign(in + at, in + at + draw.header.size);
                        slot->heldBaked = held;  // what the host has under this id is another draw's: sent whole when next drawn
                        for (int a = 0; a < 3; ++a) slot->low[a] = std::numeric_limits<float>::max(), slot->high[a] = -std::numeric_limits<float>::max();
                        for (std::uint32_t v = 0; v < draw.vertex_count; ++v) {
                            const auto vertex = load<DK2MMeshVertex>(in + at + sizeof draw + std::size_t(v) * sizeof(DK2MMeshVertex));
                            const float xyz[3] = {vertex.px, vertex.py, vertex.pz};
                            for (int a = 0; a < 3; ++a) slot->low[a] = std::min(slot->low[a], xyz[a]), slot->high[a] = std::max(slot->high[a], xyz[a]);
                        }
                        for (int a = 0; a < 2; ++a) slot->lo[a] = slot->low[a], slot->hi[a] = slot->high[a];
                    }
                    at += draw.header.size;
                }
            } else if (header.type == DK2M_COMMAND_DROP_KEPT) {
                for (std::uint32_t i = first; i < first + range.count && i < table.size(); ++i) table[i].reset();
            } else {
                flush(off);
                for (std::uint32_t i = 0; i < range.count; ++i) show(range.first_id + i);
            }
        } else if (inlineDraw && kept != nullptr) {
            Entry e{};
            sum128(in + off, header.size, e.h1, e.h2);
            e.size = header.size;
            e.from = off;
            const Entry* was = nullptr;
            const auto same = [&](const Entry& o) { return o.h1 == e.h1 && o.h2 == e.h2 && o.size == e.size; };
            if (next < kept->entries.size() && same(kept->entries[next])) {
                was = &kept->entries[next++];
            } else if (!kept->entries.empty()) {
                if (!indexed) {
                    for (std::size_t i = 0; i < kept->entries.size(); ++i) byBytes.emplace(kept->entries[i].h1, std::uint32_t(i));
                    indexed = true;
                }
                if (const auto it = byBytes.find(e.h1); it != byBytes.end() && same(kept->entries[it->second])) {
                    was = &kept->entries[it->second];
                    next = it->second + 1;
                }
            }
            if (was != nullptr && !kept->changedFor(*was)) {
                flush(off);
                e = *was;
                e.at = out.size();
                e.from = off;
                append(kept->last.data() + was->at, header.size);
                copied = off + header.size;
                ++local.inlineDraws;
                local.litDraws += e.lit;
                local.overflowDraws += e.overflow;
                local.maxLightsOnDraw = std::max<std::uint32_t>(local.maxLightsOnDraw, e.keep);
                reused.push_back(std::uint32_t(entries.size()));
            } else {
                if (was == nullptr) ++unseen;
                e.at = out.size() + (off - copied);  // where it will lie: the run before it goes out first
                draws.push_back({e.at, header.size, std::uint32_t(entries.size())});
            }
            entries.push_back(e);
        } else if (inlineDraw || (header.type == DK2M_COMMAND_DRAW_CLIP && header.size >= sizeof(DK2MDrawClipCommand))) {
            draws.push_back({out.size() + (off - copied), header.size, ~0u});
        }
        off += header.size;
    }
    if (off != bytes) return fail();
    flush(bytes);
    // On the engine's pool, a chunk of draws at a time; each chunk's counts summed after, in order.
    // A draw's entry is written by the worker that lit it, no one else's.
    constexpr std::size_t kGrain = 24;
    std::vector<RelightStats> chunks((draws.size() + kGrain - 1) / kGrain);
    std::atomic<bool> failed{false};
    dk2::jobs::pool().forEach(draws.size(), kGrain, [&](std::size_t begin, std::size_t end) {
        Scratch s;
        s.candidates.reserve(lights.size());
        for (std::size_t i = begin; i < end && !failed.load(std::memory_order_relaxed); ++i) {
            if (!relightDraw(out.data() + draws[i].at, draws[i].size, s)) failed.store(true);
            if (draws[i].entry == ~0u) continue;
            Entry& e = entries[draws[i].entry];
            std::memcpy(e.box, s.box, sizeof e.box);
            e.needs = s.needs, e.lit = s.lit, e.overflow = s.overflow, e.keep = s.keep;
            if (!s.baked.empty()) {
                std::sort(s.baked.begin(), s.baked.end());
                s.baked.erase(std::unique(s.baked.begin(), s.baked.end()), s.baked.end());
                e.baked = std::make_shared<const std::vector<std::uint16_t>>(s.baked);
            }
        }
        chunks[begin / kGrain] = s.stats;
    });
    if (failed.load()) return fail();
    chunks.push_back(mine.stats);
    for (const RelightStats& c : chunks) {
        local.inlineDraws += c.inlineDraws;
        local.litDraws += c.litDraws;
        local.overflowDraws += c.overflowDraws;
        local.maxLightsOnDraw = std::max(local.maxLightsOnDraw, c.maxLightsOnDraw);
    }
    if (kept != nullptr) {
        // DK2_RELIGHT_VERIFY=1: every draw taken from the cache - the last frame's, and the kept ones not
        // lit again - lit afresh from its bytes as they came, and compared.
        if (kVerify) {
            Scratch s;
            std::vector<std::uint8_t> again;
            std::size_t differ = keptDiffer;
            for (const std::uint32_t i : reused) {
                const Entry& e = entries[i];
                again.assign(in + e.from, in + e.from + e.size);
                relightDraw(again.data(), e.size, s);
                if (std::memcmp(again.data(), out.data() + e.at, e.size) != 0) ++differ;
            }
            // lit: the draws lit this time - new (their bytes not in the last frame), posed (models: never kept), the rest for a change in their reach.
            static std::uint64_t frames = 0, took = 0, lit = 0, fresh = 0, posed = 0, wrong = 0, keptTook = 0, keptAgain = 0;
            took += reused.size(), lit += draws.size(), fresh += unseen, wrong += differ, keptTook += keptShown, keptAgain += keptLit;
            for (const Draw& d : draws) posed += d.entry == ~0u ? 1 : 0;
            if (differ != 0 || ++frames % 300 == 0)
                std::fprintf(stderr, "RELIGHT_VERIFY {\"frames\":%llu,\"reused\":%llu,\"lit\":%llu,\"new\":%llu,\"posed\":%llu,\"kept_reused\":%llu,\"kept_lit\":%llu,\"differ\":%llu}\n",
                             static_cast<unsigned long long>(frames), static_cast<unsigned long long>(took), static_cast<unsigned long long>(lit),
                             static_cast<unsigned long long>(fresh), static_cast<unsigned long long>(posed), static_cast<unsigned long long>(keptTook),
                             static_cast<unsigned long long>(keptAgain), static_cast<unsigned long long>(wrong));
        }
        cache->reused = std::uint32_t(reused.size() + keptShown);
        cache->relit = std::uint32_t(draws.size() + keptLit);
        kept->entries = std::move(entries);
        kept->lastSize = out.size();
        ++kept->frame;
    }
    outCommands = commands + 1u + added - taken;
    local.lights = kept != nullptr ? kept->liveCount : static_cast<std::uint32_t>(wire.size());
    if (stats != nullptr) *stats = local;
    return true;
}

bool filterRepeatedUploads(const std::uint8_t* in, std::size_t bytes, std::uint32_t commands,
                           std::unordered_map<std::uint32_t, std::uint64_t>& sent,
                           std::vector<std::uint8_t>& out, std::uint32_t& outCommands, std::uint8_t* strike) {
    out.clear();
    outCommands = 0;
    if (in == nullptr) return false;
    std::vector<std::pair<std::size_t, std::size_t>> dropped;  // (place, size), in order
    std::size_t off = 0;
    for (std::uint32_t c = 0; c < commands; ++c) {
        if (bytes - off < sizeof(DK2MCommandHeader)) return false;
        const auto header = load<DK2MCommandHeader>(in + off);
        if (header.size < sizeof(DK2MCommandHeader) || header.size > bytes - off) return false;
        if (header.type == DK2M_COMMAND_TEXTURE_UPDATE && header.size >= sizeof(DK2MTextureUpdateCommand)) {
            const auto update = load<DK2MTextureUpdateCommand>(in + off);
            // 64-bit multiply-xorshift over 8-byte words (tail bytes folded in);
            // a fingerprint of header fields and pixels, ~8x cheaper than bytewise.
            std::uint64_t h = 0x9E3779B97F4A7C15ull ^ header.size;
            std::size_t i = 8;
            for (; i + 8 <= header.size; i += 8) {
                std::uint64_t word;
                std::memcpy(&word, in + off + i, 8);
                h = (h ^ word) * 0xFF51AFD7ED558CCDull;
                h ^= h >> 32;
            }
            for (; i < header.size; ++i) h = (h ^ in[off + i]) * 0x100000001B3ull;
            const auto it = sent.find(update.texture_id);
            if (it != sent.end() && it->second == h) dropped.emplace_back(off, header.size);
            else sent[update.texture_id] = h;
        }
        off += header.size;
    }
    if (off != bytes) return false;
    outCommands = commands - static_cast<std::uint32_t>(dropped.size());
    if (dropped.empty()) return true;  // the stream is `in` itself: nothing to copy
    if (strike != nullptr) {
        for (const auto& [at, size] : dropped) {
            auto header = load<DK2MCommandHeader>(strike + at);
            header.type = DK2M_COMMAND_NONE;
            std::memcpy(strike + at, &header, sizeof header);
        }
        outCommands = commands;
        return true;
    }
    out.reserve(bytes);
    std::size_t from = 0;
    for (const auto& [at, size] : dropped) {  // what lies between the dropped ones, a run at a time
        out.insert(out.end(), in + from, in + at);
        from = at + size;
    }
    out.insert(out.end(), in + from, in + bytes);
    return true;
}

}  // namespace dk2::render
