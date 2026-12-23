#pragma once
// Relief (NATIVE PRESENTATION, the `relief` mod): a normal map made from the
// texture drawn, so the original's and a pack's pictures both get one.
// Height is the picture's brightness with its broad shading taken out (the
// painted light the artists baked in would otherwise read as slopes); the
// normal is its slope. Stored as BGRA: R, G the normal's x, y (towards +u,
// +v: the picture's right and down, as DirectX's maps), B the height, A the
// gloss mask (the picture's brightness, squared; a pack's <name>_s.png instead).
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace dk2::render {

// A texture name against a glob, any case: `*` any run, `?` one character (no fnmatch: Windows has none).
inline bool globMatch(const char* glob, const char* name) {
    const auto low = [](char c) { return c >= 'A' && c <= 'Z' ? char(c - 'A' + 'a') : c; };
    const char *star = nullptr, *retry = nullptr;
    while (*name != '\0') {
        if (*glob == '*') { star = glob++; retry = name; continue; }
        if (*glob != '\0' && (*glob == '?' || low(*glob) == low(*name))) { ++glob; ++name; continue; }
        if (star == nullptr) return false;
        glob = star + 1;
        name = ++retry;
    }
    while (*glob == '*') ++glob;
    return *glob == '\0';
}

// How a texture's relief is drawn (render.toml [relief] and its [[relief.group]]s).
struct ReliefParams {
    float strength = 0.0f;   // how far the map bends the light (0: no relief)
    float cavity = 0.35f;    // how much light a crevice loses, 0..1
    float gloss = 0.0f;      // specular highlight strength (0: none), times the map's gloss mask
    float shininess = 32.0f; // its Blinn-Phong exponent: higher, smaller and sharper
    bool metal = false;      // the highlight takes the picture's colour (gold) instead of the light's
    bool operator==(const ReliefParams& o) const {
        return strength == o.strength && cavity == o.cavity && gloss == o.gloss && shininess == o.shininess && metal == o.metal;
    }
};
struct ReliefGroup {  // textures by name taking other values; later groups win
    std::vector<std::string> textures;
    std::optional<float> strength, cavity, gloss, shininess;
    std::optional<bool> metal;
    bool operator==(const ReliefGroup& o) const {
        return textures == o.textures && strength == o.strength && cavity == o.cavity && gloss == o.gloss && shininess == o.shininess && metal == o.metal;
    }
};
struct ReliefConfig {
    ReliefParams base;
    std::vector<std::string> textures;  // globs, any case: these get relief (and each group's)
    std::vector<ReliefGroup> groups;
    bool operator==(const ReliefConfig& o) const { return base == o.base && textures == o.textures && groups == o.groups; }
    bool on() const { return base.strength > 0 || !groups.empty(); }
    // `lowName` lower case. Nothing: no relief for it.
    std::optional<ReliefParams> lookup(const std::string& lowName) const {
        const auto matches = [&](const std::vector<std::string>& globs) {
            return std::any_of(globs.begin(), globs.end(), [&](const std::string& g) { return globMatch(g.c_str(), lowName.c_str()); });
        };
        bool named = matches(textures);
        ReliefParams p = base;
        for (const ReliefGroup& g : groups) {
            if (!matches(g.textures)) continue;
            named = true;
            if (g.strength) p.strength = *g.strength;
            if (g.cavity) p.cavity = *g.cavity;
            if (g.gloss) p.gloss = *g.gloss;
            if (g.shininess) p.shininess = *g.shininess;
            if (g.metal) p.metal = *g.metal;
        }
        if (!named || (p.strength <= 0 && p.gloss <= 0)) return std::nullopt;
        return p;
    }
};

// Bumped whenever reliefMap() makes other maps (caches made by an older one are then not used).
inline constexpr std::uint32_t kReliefMapVersion = 2;

// `wrap`: the picture repeats (its edges meet), so slopes run across them.
inline std::vector<std::uint8_t> reliefMap(const std::uint8_t* bgra, std::size_t width, std::size_t height, std::size_t pitch, bool wrap) {
    const std::size_t n = width * height;
    std::vector<float> lum(n), blur(n), tmp(n);
    std::vector<std::uint8_t> gloss(n);
    for (std::size_t y = 0; y < height; ++y)
        for (std::size_t x = 0; x < width; ++x) {
            const std::uint8_t* p = bgra + y * pitch + x * 4;
            lum[y * width + x] = (0.0722f * p[0] + 0.7152f * p[1] + 0.2126f * p[2]) / 255.0f;
            gloss[y * width + x] = std::uint8_t(std::lround(lum[y * width + x] * lum[y * width + x] * 255.0f));  // bright spots shine
        }
    const auto at = [&](long i, std::size_t size) {
        const long s = long(size);
        return std::size_t(wrap ? ((i % s) + s) % s : std::clamp(i, 0L, s - 1));
    };
    // A running box sum of radius `r` along a line of `count` texels `stride` apart: O(n) whatever r.
    const auto box = [&](const float* in, float* out, std::size_t count, std::size_t stride, long r) {
        float s = 0;
        for (long k = -r; k <= r; ++k) s += in[at(k, count) * stride];
        for (std::size_t i = 0; i < count; ++i) {
            out[i * stride] = s / float(2 * r + 1);
            s += in[at(long(i) + r + 1, count) * stride] - in[at(long(i) - r, count) * stride];
        }
    };
    const auto smooth = [&](std::vector<float>& v, long r) {  // twice: near a gaussian
        for (int pass = 0; pass < 2; ++pass) {
            for (std::size_t y = 0; y < height; ++y) box(v.data() + y * width, tmp.data() + y * width, width, 1, r);
            for (std::size_t x = 0; x < width; ++x) box(tmp.data() + x, v.data() + x, height, width, r);
        }
    };
    const long side = long(std::max(width, height));
    // The broad shading (the painted light) out: what is left is a stone's, a joint's shape. Wide
    // enough that a block of the wall keeps its own face.
    blur = lum;
    smooth(blur, std::max(1L, side / 8));
    for (std::size_t i = 0; i < n; ++i) lum[i] -= blur[i];
    // The grain a texel or two wide out too (an HD picture's would read as grit over a whole tile).
    smooth(lum, std::max(1L, side / 256));
    // Slopes by Sobel, scaled to the picture's size so a pack's 1024 and the original's 128 bump alike.
    const float gain = 4.0f * float(std::max(width, height)) / 128.0f;
    std::vector<std::uint8_t> out(n * 4);
    for (std::size_t y = 0; y < height; ++y)
        for (std::size_t x = 0; x < width; ++x) {
            const auto h = [&](long dx, long dy) { return lum[at(long(y) + dy, height) * width + at(long(x) + dx, width)]; };
            const float gx = (h(1, -1) + 2 * h(1, 0) + h(1, 1)) - (h(-1, -1) + 2 * h(-1, 0) + h(-1, 1));
            const float gy = (h(-1, 1) + 2 * h(0, 1) + h(1, 1)) - (h(-1, -1) + 2 * h(0, -1) + h(1, -1));
            float nx = -gx * gain / 8.0f, ny = -gy * gain / 8.0f;
            const float len = std::sqrt(nx * nx + ny * ny + 1.0f);
            nx /= len;
            ny /= len;
            std::uint8_t* o = out.data() + (y * width + x) * 4;
            o[2] = std::uint8_t(std::lround((nx * 0.5f + 0.5f) * 255.0f));  // R
            o[1] = std::uint8_t(std::lround((ny * 0.5f + 0.5f) * 255.0f));  // G
            o[0] = std::uint8_t(std::lround(std::clamp(0.5f + lum[y * width + x] * 2.0f, 0.0f, 1.0f) * 255.0f));  // B: height
            o[3] = gloss[y * width + x];  // A: gloss
        }
    return out;
}

}  // namespace dk2::render
