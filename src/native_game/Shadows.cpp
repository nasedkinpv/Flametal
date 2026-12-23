#include "Shadows.h"

#include "dk2_jobs/JobPool.h"
#include "dk2_render/FrameProtocol.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <cstdlib>
#include <string>

namespace native_game {
namespace {

constexpr float kPi = 3.14159265f;
constexpr float kReach = 2.5f;      // 0x780958
constexpr int kMaxLights = 3;       // 0x59C880
constexpr float kMaxOpacity = 0.7f, kFadeSlope = 1.5f;  // 0x66FED0, 0x66FEC8

// DK2_SHADOW_OFF=whole,vertex,decal (measuring): the darkening of a posed model whole, of a model's vertices, the
// decals on the floor - each left out.
bool shadowOff(const char* term) {
    static const std::string off = [] { const char* v = std::getenv("DK2_SHADOW_OFF"); return v != nullptr ? "," + std::string(v) + "," : std::string(); }();
    return !off.empty() && off.find("," + std::string(term) + ",") != std::string::npos;
}

template <class T> void put(std::vector<std::uint8_t>& out, const T& v) {
    const auto* b = reinterpret_cast<const std::uint8_t*>(&v);
    out.insert(out.end(), b, b + sizeof v);
}

// One triangle into the 32x32 mask: every 256x256 subpixel whose centre is
// inside adds 4 to its texel (cap 255), as shadows_process_58E080. Row by
// row: each subpixel row's covered span is cut by the edges, then added
// texel by texel.
void rasterise(std::uint8_t* mask, const float* a, const float* b, const float* c) {
    const float* v[3] = {a, b, c};
    std::sort(v, v + 3, [](const float* p, const float* q) { return p[1] < q[1]; });
    if (v[2][1] - v[0][1] < 1e-6f) return;
    const int y0 = std::max(0, int(std::ceil(v[0][1] - 0.5f))), y1 = std::min(255, int(std::floor(v[2][1] - 0.5f)));
    const auto at = [](const float* p, const float* q, float y) {
        return std::abs(q[1] - p[1]) < 1e-6f ? p[0] : p[0] + (q[0] - p[0]) * (y - p[1]) / (q[1] - p[1]);
    };
    for (int y = y0; y <= y1; ++y) {
        const float py = y + 0.5f;
        float xa = at(v[0], v[2], py);
        float xb = py < v[1][1] ? at(v[0], v[1], py) : at(v[1], v[2], py);
        if (xa > xb) std::swap(xa, xb);
        const int x0 = std::max(0, int(std::ceil(xa - 0.5f))), x1 = std::min(255, int(std::floor(xb - 0.5f)));
        std::uint8_t* row = mask + (y >> 3) * 32;
        for (int x = x0; x <= x1;) {
            const int texel = x >> 3, end = std::min(x1, texel * 8 + 7);
            row[texel] = static_cast<std::uint8_t>(std::min(255, row[texel] + 4 * (end - x + 1)));
            x = end + 1;
        }
    }
}

// A triangle of a material with cut-outs: only where its texture is solid
// (NATIVE POLICY: the original leaves blended materials out of the silhouette
// altogether; here wings, coins and bars cast their own shapes). Vertices are
// {x, y, u, v}. A texture look-up for each of the 64 subpixels of a texel cost
// milliseconds a frame; 4 samples a texel, each standing for 16 subpixels.
template <class Solid> void rasteriseCut(std::uint8_t* mask, const float* a, const float* b, const float* c, const Solid& solid) {
    const float area = (b[0] - a[0]) * (c[1] - a[1]) - (c[0] - a[0]) * (b[1] - a[1]);
    if (std::abs(area) < 1e-6f) return;
    const auto first = [](float lo) { return std::max(0, int(std::ceil((lo - 2.0f) / 4.0f))) * 4 + 2; };  // samples at 2, 6, 10 ...
    const float xMax = std::min(255.0f, std::max({a[0], b[0], c[0]})), yMax = std::min(255.0f, std::max({a[1], b[1], c[1]}));
    for (int y = first(std::min({a[1], b[1], c[1]})); y <= yMax; y += 4)
        for (int x = first(std::min({a[0], b[0], c[0]})); x <= xMax; x += 4) {
            const float wb = ((x - a[0]) * (c[1] - a[1]) - (c[0] - a[0]) * (y - a[1])) / area;
            const float wc = ((b[0] - a[0]) * (y - a[1]) - (x - a[0]) * (b[1] - a[1])) / area;
            if (wb < 0.0f || wc < 0.0f || wb + wc > 1.0f) continue;
            if (!solid(a[2] + wb * (b[2] - a[2]) + wc * (c[2] - a[2]), a[3] + wb * (b[3] - a[3]) + wc * (c[3] - a[3]))) continue;
            std::uint8_t& texel = mask[(y >> 3) * 32 + (x >> 3)];
            texel = static_cast<std::uint8_t>(std::min(255, texel + 64));
        }
}

}  // namespace

void OriginalShadows::render(const std::vector<Silhouette>& casters, const std::vector<dk2::render::PointLight>& lights,
                             int level, const std::function<bool(float, float)>& visible,
                             const std::function<double(std::uint32_t, double, double)>& alpha, std::uint8_t* models,
                             std::vector<std::uint8_t>& out, std::uint32_t& commands, bool hostMasks, const Outline& outlineOf) {
    lastCasters_ = lastDecals_ = 0;
    if (level <= 0) return;
    // A shadow: a caster and a light. Decided first, in the casters' order; their masks are then drawn on
    // the engine's workers, each into its own, and the rest follows in that same order.
    struct Job { std::size_t self; float P[3], r, dir[2], perp[2], opacity, sa, ca, ta, nearEnd, farEnd; bool host; };
    std::vector<Job> jobs;
    struct Near { float d2; const dk2::render::PointLight* light; };
    std::vector<Near> near;
    struct Box { float lo[3], hi[3]; };  // every caster's bounds: they take each other's shadows
    std::vector<Box> boxes(casters.size(), Box{{1e9f, 1e9f, 1e9f}, {-1e9f, -1e9f, -1e9f}});
    for (std::size_t c = 0; c < casters.size(); ++c) {
        if (casters[c].xyz.empty()) {  // a posed model's, as it was emitted
            std::memcpy(boxes[c].lo, casters[c].lo, sizeof boxes[c].lo);
            std::memcpy(boxes[c].hi, casters[c].hi, sizeof boxes[c].hi);
        }
        for (std::size_t i = 0; i + 2 < casters[c].xyz.size(); i += 3)
            for (int k = 0; k < 3; ++k) {
                boxes[c].lo[k] = std::min(boxes[c].lo[k], casters[c].xyz[i + k]);
                boxes[c].hi[k] = std::max(boxes[c].hi[k], casters[c].xyz[i + k]);
            }
    }
    std::vector<bool> hosted(casters.size(), false);  // the host draws a mask of it: its draws are to say whose they are
    std::vector<float> keepsWhole(casters.size(), 1.0f);  // a model the host poses: the light it keeps, as a whole
    for (std::size_t self = 0; self < casters.size(); ++self) {
        const Silhouette& s = casters[self];
        // A model the host poses, its outline left out: its mask is the host's to draw, from the vertices it posed.
        const bool host = hostMasks && models != nullptr && s.spans.empty() && !s.clips.empty() && s.xyz.empty();
        if (!host && (s.xyz.size() < 9 || s.triangles.size() < 3)) continue;
        const float* const lo = boxes[self].lo;
        const float* const hi = boxes[self].hi;
        const float P[3] = {(lo[0] + hi[0]) / 2, (lo[1] + hi[1]) / 2, (lo[2] + hi[2]) / 2};
        const float r = 0.5f * std::max({hi[0] - lo[0], hi[1] - lo[1], hi[2] - lo[2]});
        if (r <= 1e-3f || (visible && !visible(P[0], P[1]))) continue;
        near.clear();
        for (const dk2::render::PointLight& l : lights) {
            if (!l.shadow) continue;
            const float dx = P[0] - l.x, dy = P[1] - l.y, dz = P[2] - l.z;
            const float d2 = dx * dx + dy * dy + dz * dz;
            if (d2 < kReach * kReach) near.push_back({d2, &l});
        }
        ++lastCasters_;
        if (near.empty()) continue;
        std::sort(near.begin(), near.end(), [](const Near& a, const Near& b) { return a.d2 < b.d2; });
        const float fade = near.size() > kMaxLights ? std::sqrt(near[kMaxLights].d2) : kReach;
        const float h = s.floorZ - P[2];  // centre above the floor (up is -z)
        for (std::size_t li = 0; li < near.size() && li < kMaxLights && jobs.size() < kMasks; ++li) {
            const dk2::render::PointLight& l = *near[li].light;
            const float opacity = std::min(kMaxOpacity, kFadeSlope * (fade - std::sqrt(near[li].d2)) / fade);
            if (opacity <= 0.0f) continue;
            float dir[2] = {P[0] - l.x, P[1] - l.y};
            const float d = std::sqrt(dir[0] * dir[0] + dir[1] * dir[1]);
            if (d > 1e-4f) { dir[0] /= d; dir[1] /= d; } else { dir[0] = 1; dir[1] = 0; }
            const float perp[2] = {-dir[1], dir[0]};
            const float a = d * kPi * 0.25f * 1.5f / kReach;
            const float sa = std::sin(a), ca = std::cos(a), ta = std::tan(a);
            const float nearEnd = (h - sa * r) * ta - ca * r, farEnd = (h + sa * r) * ta + ca * r;

            jobs.push_back({self, {P[0], P[1], P[2]}, r, {dir[0], dir[1]}, {perp[0], perp[1]}, opacity, sa, ca, ta, nearEnd, farEnd, host});
        }
    }

    // The silhouette seen from the light's side: across = perp, along = dir tilted up by a; 125
    // subpixels per r, centred at 128. Solid materials whole; the ones with cut-outs by their
    // textures (runs in triangle order), on this thread: the textures' alpha is read as it is asked for.
    const auto project = [&](const Job& j, std::vector<float>& projected) {
        const Silhouette& s = casters[j.self];
        const float scale = 125.0f / j.r;
        projected.resize(s.xyz.size() / 3 * 2);
        for (std::size_t i = 0, k = 0; i < s.xyz.size(); i += 3, k += 2) {
            const float rx = s.xyz[i] - j.P[0], ry = s.xyz[i + 1] - j.P[1], up = j.P[2] - s.xyz[i + 2];
            const float across = rx * j.perp[0] + ry * j.perp[1], along = rx * j.dir[0] + ry * j.dir[1];
            projected[k] = across * scale + 128.0f;
            projected[k + 1] = (along * j.ca + up * j.sa) * scale + 128.0f;
        }
    };
    const auto outline = [&](const Job& j, std::uint8_t* mask, bool cuts) {
        const Silhouette& s = casters[j.self];
        const bool textured = alpha && s.uv.size() / 2 == s.xyz.size() / 3 && !s.cuts.empty();
        if (cuts && !textured) return;
        std::vector<float> projected;
        project(j, projected);
        std::size_t cut = 0;
        for (std::size_t t = 0; t + 2 < s.triangles.size(); t += 3) {
            while (cut < s.cuts.size() && t >= s.cuts[cut].first + s.cuts[cut].count) ++cut;
            const std::uint32_t* i = &s.triangles[t];
            const bool solid = !textured || cut == s.cuts.size() || t < s.cuts[cut].first;
            if (solid != !cuts) continue;
            if (solid) {
                rasterise(mask, &projected[2 * i[0]], &projected[2 * i[1]], &projected[2 * i[2]]);
                continue;
            }
            float v[3][4];
            for (int k = 0; k < 3; ++k) {
                v[k][0] = projected[2 * i[k]];
                v[k][1] = projected[2 * i[k] + 1];
                v[k][2] = s.uv[2 * i[k]];
                v[k][3] = s.uv[2 * i[k] + 1];
            }
            const std::uint32_t texture = s.cuts[cut].texture;
            rasteriseCut(mask, v[0], v[1], v[2], [&](float tu, float tv) { return alpha(texture, tu, tv) >= 0.5; });
        }
    };
    masks_.assign(jobs.size() * 32 * 32, 0);
    posed_.resize(casters.size());
    for (Posed& p : posed_) p.asked = false;
    // The skinned models the host poses that something may stand in the shadow of (as the loop below asks):
    // their outlines posed now, on the engine's workers, each into its own place. (A game's model is posed
    // when it is asked for, below: decoding its frames is one thread's.)
    if (models != nullptr && outlineOf) {
        std::vector<std::size_t> wanted;
        for (const Job& job : jobs) {
            if (!job.host || !casters[job.self].skinned || posed_[job.self].asked) continue;
            const float reach = std::max(std::abs(job.nearEnd), std::abs(job.farEnd)) + job.r;
            for (std::size_t other = 0; other < casters.size(); ++other) {
                const Silhouette& o = casters[other];
                const Box& b = boxes[other];
                if (other == job.self || (o.spans.empty() && o.clips.empty()) || b.lo[0] > b.hi[0]) continue;
                const float tall = (o.floorZ - b.lo[2]) * std::abs(job.ta);
                if (b.lo[0] > job.P[0] + reach + tall || b.hi[0] < job.P[0] - reach - tall || b.lo[1] > job.P[1] + reach + tall ||
                    b.hi[1] < job.P[1] - reach - tall)
                    continue;
                posed_[job.self].asked = true;
                wanted.push_back(job.self);
                break;
            }
        }
        dk2::jobs::pool().forEach(wanted.size(), 1, [&](std::size_t from, std::size_t to) {
            for (std::size_t w = from; w < to; ++w) {
                Posed& p = posed_[wanted[w]];
                p.xyz.clear();
                p.dots.clear();
                p.triangles.clear();
                for (const std::size_t at : casters[wanted[w]].clips) outlineOf(models + at, p.xyz, p.triangles, p.dots);
            }
        });
    }
    dk2::jobs::pool().forEach(jobs.size(), 4, [&](std::size_t from, std::size_t to) {
        for (std::size_t j = from; j < to; ++j)
            if (!jobs[j].host) outline(jobs[j], masks_.data() + j * 32 * 32, false);
    });

    for (std::size_t used = 0; used < jobs.size(); ++used) {
        const Job& job = jobs[used];
        const std::size_t self = job.self;
        const Silhouette& s = casters[self];
        const float* const P = job.P;
        const float* const dir = job.dir;
        const float* const perp = job.perp;
        const float r = job.r, opacity = job.opacity, ta = job.ta, nearEnd = job.nearEnd, farEnd = job.farEnd;
        std::uint8_t* const mask = masks_.data() + used * 32 * 32;
        if (!job.host) outline(job, mask, true);
        // A host's mask is the host's to draw, not here to look at. When something stands in the shadow: a
        // skinned model's outline points (posed above) are put into this one's place, then looked up as a
        // model posed here is (asked of each of its thousands of triangles point by point, 50 models' shadows
        // took 50 ms a frame); a game's model is its triangles seen from the light, whether one covers the
        // point all or nothing, as before.
        bool drawn = !job.host;
        std::vector<float> seen;  // a game's model: its outline's triangles (6 floats each), their bounds
        float seenLo[2] = {0, 0}, seenHi[2] = {0, 0};
        {
            // The shadow on what stands in it (NATIVE POLICY: the original's falls on the floor
            // alone). A decal cannot lie on a model, so the model's own vertices are darkened: one
            // at height k over the floor is in the shadow that reaches the floor k tan a further
            // from the light, unless it stands before the caster. Written into the vertex alpha
            // (DK2M_DRAW_MESH_VERTEX_SHADE); a model does not take its own.
            if (models != nullptr) {
                const float reach = std::max(std::abs(nearEnd), std::abs(farEnd)) + r;
                const float scale = 125.0f / r;
                const auto view = [&](const float* q, float* xy) {  // a world point in the mask's subpixels
                    const float rx = q[0] - P[0], ry = q[1] - P[1], up = P[2] - q[2];
                    xy[0] = (rx * perp[0] + ry * perp[1]) * scale + 128.0f;
                    xy[1] = ((rx * dir[0] + ry * dir[1]) * job.ca + up * job.sa) * scale + 128.0f;
                };
                const auto coverage = [&](float u, float v) {  // the mask there, 0..1, between its texels
                    if (job.host && !s.skinned) {  // a game's model: whether a triangle of its outline covers the point
                        if (seen.empty()) {
                            Posed& mine = posed_[self];
                            if (!mine.asked) {  // posed once a frame whatever the lights
                                mine.asked = true;
                                mine.xyz.clear();
                                mine.dots.clear();
                                mine.triangles.clear();
                                for (const std::size_t at : s.clips)
                                    if (outlineOf) outlineOf(models + at, mine.xyz, mine.triangles, mine.dots);
                            }
                            seenLo[0] = seenLo[1] = 1e30f;
                            seenHi[0] = seenHi[1] = -1e30f;
                            for (const std::uint32_t i : mine.triangles) {
                                if (std::size_t(i) * 3 + 2 >= mine.xyz.size()) continue;
                                float xy[2];
                                view(&mine.xyz[std::size_t(i) * 3], xy);
                                seen.insert(seen.end(), xy, xy + 2);
                                for (int k = 0; k < 2; ++k) seenLo[k] = std::min(seenLo[k], xy[k]), seenHi[k] = std::max(seenHi[k], xy[k]);
                            }
                            seen.resize(seen.size() - seen.size() % 6);
                            if (seen.empty()) { seen.assign(6, 0.0f); seenLo[0] = seenLo[1] = seenHi[0] = seenHi[1] = 0.0f; }  // none: asked once
                        }
                        // Four points half a texel round it, each covered or not: a creature crossing the outline's
                        // edge darkens in steps, not all at once.
                        float covered = 0.0f;
                        for (int k = 0; k < 4; ++k) {
                            const float x = u * 256.0f + (k & 1 ? 2.0f : -2.0f), y = v * 256.0f + (k & 2 ? 2.0f : -2.0f);
                            if (x < seenLo[0] || x > seenHi[0] || y < seenLo[1] || y > seenHi[1]) continue;
                            for (std::size_t t = 0; t + 5 < seen.size(); t += 6) {
                                const float* a = &seen[t];
                                const float* b = a + 2;
                                const float* c = a + 4;
                                const float ab = (b[0] - a[0]) * (y - a[1]) - (b[1] - a[1]) * (x - a[0]);
                                const float bc = (c[0] - b[0]) * (y - b[1]) - (c[1] - b[1]) * (x - b[0]);
                                const float ca = (a[0] - c[0]) * (y - c[1]) - (a[1] - c[1]) * (x - c[0]);
                                if ((ab > 0 && bc > 0 && ca > 0) || (ab < 0 && bc < 0 && ca < 0)) { covered += 0.25f; break; }
                            }
                        }
                        return covered;
                    }
                    if (!drawn) {  // a skinned model's points, closer than a texel: each fills its texel and the next
                        drawn = true;  // right and down (no gap opens between two), whole
                        const Posed& mine = posed_[self];
                        for (std::size_t i = 0; i + 2 < mine.dots.size(); i += 3) {
                            float xy[2];
                            view(&mine.dots[i], xy);
                            const int tx = int(std::floor(xy[0] / 8.0f)), ty = int(std::floor(xy[1] / 8.0f));
                            for (int y = ty; y <= ty + 1; ++y)
                                for (int x = tx; x <= tx + 1; ++x)
                                    if (x >= 0 && y >= 0 && x < 32 && y < 32) mask[y * 32 + x] = 255;
                        }
                    }
                    const float x = std::clamp(u * 32.0f - 0.5f, 0.0f, 31.0f), y = std::clamp(v * 32.0f - 0.5f, 0.0f, 31.0f);
                    const int x0 = int(x), y0 = int(y), x1 = std::min(x0 + 1, 31), y1 = std::min(y0 + 1, 31);
                    const float fx = x - x0, fy = y - y0;
                    return ((mask[y0 * 32 + x0] * (1 - fx) + mask[y0 * 32 + x1] * fx) * (1 - fy) +
                            (mask[y1 * 32 + x0] * (1 - fx) + mask[y1 * 32 + x1] * fx) * fy) / 255.0f;
                };
                for (std::size_t other = 0; other < casters.size(); ++other) {
                    const Silhouette& o = casters[other];
                    const Box& b = boxes[other];
                    if (other == self || (o.spans.empty() && o.clips.empty()) || b.lo[0] > b.hi[0]) continue;
                    const float tall = (o.floorZ - b.lo[2]) * std::abs(ta);  // how far its top's shadow point can lie
                    if (b.lo[0] > P[0] + reach + tall || b.hi[0] < P[0] - reach - tall || b.lo[1] > P[1] + reach + tall ||
                        b.hi[1] < P[1] - reach - tall)
                        continue;
                    if (!o.clips.empty() && !shadowOff("whole")) {
                        // Posed by the host: it has no vertices here to darken one by one, so it is
                        // darkened whole: by how much of it the shadow covers - the mask at 3 x 3 points over
                        // its footprint at half its height, averaged (the same rule as a vertex's at each). By
                        // the one point at its middle (as before 2026-11-30) a creature walking along a
                        // shadow's edge went dark and light again from frame to frame; this way it darkens
                        // over its own width as it walks in.
                        // NATIVE POLICY: not by a caster it stands inside of. Two creatures walking into
                        // each other were each in the other's shadow by turns, frame to frame - a dark
                        // flicker; the darkening fades in as their middles part (none at under a third of
                        // their two sizes, all from three quarters).
                        const float q[3] = {(b.lo[0] + b.hi[0]) / 2, (b.lo[1] + b.hi[1]) / 2, (b.lo[2] + b.hi[2]) / 2};
                        const float rx = q[0] - P[0], ry = q[1] - P[1];
                        const float size = r + 0.5f * std::max({b.hi[0] - b.lo[0], b.hi[1] - b.lo[1], b.hi[2] - b.lo[2]});
                        const float t = std::clamp((std::sqrt(rx * rx + ry * ry) / std::max(size, 1e-3f) - 0.33f) / (0.75f - 0.33f), 0.0f, 1.0f);
                        const float apart = t * t * (3.0f - 2.0f * t);
                        // Its middle first: when that is outside the shadow's mask, so is all that matters of it (the
                        // outline lies within the mask's margins) - and the mask is not drawn for nothing (0.4 ms of
                        // the game's frame, 50 models in view).
                        float dark = 0.0f;
                        for (int k = 0; k < 9 && apart > 0.0f; ++k) {
                            const int at = (k + 4) % 9;
                            const float px = b.lo[0] + (b.hi[0] - b.lo[0]) * (0.2f + 0.3f * float(at % 3));
                            const float py = b.lo[1] + (b.hi[1] - b.lo[1]) * (0.2f + 0.3f * float(at / 3));
                            const float sx = px - P[0], sy = py - P[1];
                            const float before = sx * dir[0] + sy * dir[1];
                            const float behind = std::clamp((before + 0.25f * r) / r, 0.0f, 1.0f);
                            const float along = before + std::max(o.floorZ - q[2], 0.0f) * ta, across = sx * perp[0] + sy * perp[1];
                            const float u = (across + r) / (2 * r), v = (along - nearEnd) / (farEnd - nearEnd);
                            const bool in = behind > 0.0f && u >= 0.0f && u <= 1.0f && v >= 0.0f && v <= 1.0f;
                            if (k == 0 && !in) break;
                            if (in) dark += behind * coverage(u, v) / 9.0f;
                        }
                        if ((dark *= opacity * apart) > 0.0f) keepsWhole[other] = std::max(keepsWhole[other] * (1.0f - dark), 1.0f - kMaxOpacity);
                    }
                    for (const Silhouette::Span& span : o.spans)
                        for (std::uint32_t i = 0; i < span.count && !shadowOff("vertex"); ++i) {
                            const float* q = &o.xyz[std::size_t(span.first + i) * 3];
                            const float rx = q[0] - P[0], ry = q[1] - P[1];
                            // Before the caster (towards the light) it is lit; the shadow comes on
                            // over the caster's own depth, so two that stand together stay readable.
                            const float before = rx * dir[0] + ry * dir[1];
                            const float behind = std::clamp((before + 0.25f * r) / r, 0.0f, 1.0f);
                            if (behind <= 0.0f) continue;
                            const float along = before + std::max(o.floorZ - q[2], 0.0f) * ta, across = rx * perp[0] + ry * perp[1];
                            const float u = (across + r) / (2 * r), v = (along - nearEnd) / (farEnd - nearEnd);
                            if (u < 0.0f || u > 1.0f || v < 0.0f || v > 1.0f) continue;
                            const float dark = opacity * behind * coverage(u, v);
                            if (dark <= 0.0f) continue;
                            std::uint8_t& keeps = models[span.at + std::size_t(i) * sizeof(DK2MMeshVertex) + offsetof(DK2MMeshVertex, base_color) + 3];
                            // Several shadows together leave it what one at its darkest would.
                            keeps = static_cast<std::uint8_t>(std::max(std::lround(keeps * (1.0f - dark)), std::lround(255.0f * (1.0f - kMaxOpacity))));
                        }
                }
            }

            const std::uint32_t id = job.host ? DK2M_SHADOW_MASK_TEXTURE : textureId(std::uint32_t(used));
            // Where the decal reads its mask: a texture of its own, or its cell of the host's.
            const float cells = job.host ? float(DK2M_SHADOW_MASK_CELLS) : 1.0f;
            const float cellU = job.host ? float(used % DK2M_SHADOW_MASK_CELLS) : 0.0f, cellV = job.host ? float(used / DK2M_SHADOW_MASK_CELLS) : 0.0f;
            if (job.host) {
                DK2MShadowMaskCommand cast{};
                cast.header.type = DK2M_COMMAND_SHADOW_MASK;
                cast.header.size = sizeof cast;
                cast.mask = std::uint32_t(used);
                cast.caster = std::uint32_t(self) + 1;
                std::memcpy(cast.centre, P, sizeof cast.centre);
                cast.radius = r;
                cast.across[0] = perp[0], cast.across[1] = perp[1];
                cast.along[0] = dir[0], cast.along[1] = dir[1];
                cast.sa = job.sa, cast.ca = job.ca;
                put(out, cast);
                ++commands;
                hosted[self] = true;
            } else {
                bgra_.assign(32 * 32 * 4, 0);
                for (int i = 0; i < 32 * 32; ++i) bgra_[i * 4 + 3] = mask[i];  // alpha = coverage, colour black
                DK2MTextureUpdateCommand up{};
                up.header.type = DK2M_COMMAND_TEXTURE_UPDATE;
                up.header.size = static_cast<std::uint32_t>(sizeof up + bgra_.size());
                up.texture_id = id;
                up.width = 32;
                up.height = 32;
                up.row_pitch = 32 * 4;
                up.data_size = static_cast<std::uint32_t>(bgra_.size());
                put(out, up);
                out.insert(out.end(), bgra_.begin(), bgra_.end());
                ++commands;
            }

            // Mask rows run from the near end (v = 0) to the far end (v = 1).
            // The original lifts the decal 0.01 off its flat floor; the mesh
            // floor pieces have bevels above that (presentation policy: 0.05).
            if (shadowOff("decal")) continue;
            const float z = s.floorZ - 0.05f;
            const float corners[4][4] = {
                {nearEnd, -r, 0, 0}, {nearEnd, r, 1, 0}, {farEnd, r, 1, 1}, {farEnd, -r, 0, 1}};
            DK2MDrawMeshInlineCommand draw{};
            draw.header.type = DK2M_COMMAND_DRAW_MESH_INLINE;
            draw.texture_id = id;
            draw.flags = DK2M_DRAW_MESH_ALPHA_BLEND | DK2M_DRAW_MESH_Z_ENABLE;
            draw.tint = 0xFFFFFFFFu;
            draw.vertex_count = 4;
            draw.index_count = 6;
            draw.header.size = static_cast<std::uint32_t>(sizeof draw + 4 * sizeof(DK2MMeshVertex) + 12);
            put(out, draw);
            ++lastDecals_;
            const std::uint32_t alpha = static_cast<std::uint32_t>(std::lround(opacity * 255.0f));
            for (const auto& c : corners) {
                DK2MMeshVertex v{};
                v.px = P[0] + dir[0] * c[0] + perp[0] * c[1];
                v.py = P[1] + dir[1] * c[0] + perp[1] * c[1];
                v.pz = z;
                v.nz = -1.0f;
                v.u = (cellU + c[2]) / cells;
                v.v = (cellV + c[3]) / cells;
                v.base_color = (alpha << 24) | 0x00FFFFFFu;
                put(out, v);
            }
            for (const std::uint16_t i : {0, 1, 2, 0, 2, 3}) put(out, i);
            ++commands;
        }
    }
    if (models != nullptr)
        for (std::size_t c = 0; c < casters.size(); ++c) {
            if (keepsWhole[c] >= 1.0f && !hosted[c]) continue;
            for (const std::size_t at : casters[c].clips) {
                DK2MDrawClipCommand draw;
                std::memcpy(&draw, models + at, sizeof draw);
                if (hosted[c]) draw.caster = std::uint32_t(c) + 1;
                std::uint32_t tint = draw.tint & 0xFF000000u;
                for (int k = 0; k < 3; ++k) tint |= std::uint32_t(std::lround(float((draw.tint >> (8 * k)) & 0xFFu) * keepsWhole[c])) << (8 * k);
                draw.tint = tint;
                std::memcpy(models + at, &draw, sizeof draw);
            }
        }
}

}  // namespace native_game
