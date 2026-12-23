#pragma once
// The relief map both hosts give a texture (HostTextures.mm, WebGpuCore.cpp): a pack's own
// <name>_n.png, else one made from the pack's picture, else from the game's pixels (Relief.h
// reliefMap); its alpha the gloss mask - a pack's <name>_s.png, else the picture's brightness squared.
#include "Relief.h"

#include <cstdint>
#include <cstdlib>
#include <fstream>
#include <functional>
#include <iterator>
#include <string>
#include <vector>

namespace dk2::render {

inline std::uint64_t fnv(const std::uint8_t* p, std::size_t n, std::uint64_t h = 1469598103934665603ull) {
    for (std::size_t i = 0; i < n; ++i) h = (h ^ p[i]) * 1099511628211ull;
    return h;
}

// Whether a picture repeats: its last column and row run on into its first no more roughly than
// its columns and rows run into their neighbours. The game's own liquid textures do; a pack's
// upscaled ones mostly do not (an upscaler knows nothing of the far edge) - their step across the
// edge measured 1.6 to 2.1 times the step inside, against 1.1 at most for those that repeat.
inline bool edgesMeet(const std::uint8_t* bgra, std::size_t width, std::size_t height, std::size_t pitch) {
    if (width < 4 || height < 4) return true;
    const auto step = [&](std::size_t x0, std::size_t y0, std::size_t x1, std::size_t y1, std::size_t dx, std::size_t dy, std::size_t n) {
        std::uint64_t sum = 0;  // between two lines of n texels, each stepping by (dx, dy)
        for (std::size_t i = 0; i < n; ++i) {
            const std::uint8_t* a = bgra + (y0 + i * dy) * pitch + (x0 + i * dx) * 4;
            const std::uint8_t* b = bgra + (y1 + i * dy) * pitch + (x1 + i * dx) * 4;
            for (int c = 0; c < 3; ++c) sum += std::uint64_t(std::abs(int(a[c]) - int(b[c])));
        }
        return double(sum) / double(n);
    };
    double insideX = 0, insideY = 0;  // eight pairs of neighbours spread over the picture
    for (int k = 1; k <= 8; ++k) {
        const std::size_t x = (width - 2) * k / 9, y = (height - 2) * k / 9;
        insideX += step(x, 0, x + 1, 0, 0, 1, height) / 8;
        insideY += step(0, y, 0, y + 1, 1, 0, width) / 8;
    }
    constexpr double kRoughest = 1.3;
    return step(width - 1, 0, 0, 0, 0, 1, height) <= kRoughest * insideX + 1.0 &&
           step(0, height - 1, 0, 0, 1, 0, width) <= kRoughest * insideY + 1.0;
}

struct ReliefSources {
    std::string own, glossy, replacement;  // a pack's <name>_n, <name>_s and <name> files ("": none)
    std::vector<std::uint8_t> pixels;      // the game's own picture, BGRA, tightly packed
    std::size_t width = 0, height = 0;
};
using DecodeFile = std::function<bool(const std::string& path, std::vector<std::uint8_t>& bgra, std::size_t& w, std::size_t& h)>;
struct ReliefCache {  // made maps kept between runs, by what they are made from (optional)
    std::function<bool(std::uint64_t key, std::vector<std::uint8_t>& map, std::size_t& w, std::size_t& h)> read;
    std::function<void(std::uint64_t key, const std::vector<std::uint8_t>& map, std::size_t w, std::size_t h)> write;
};

// The map (BGRA: x, y of the normal, height, gloss) and its size; empty when nothing to make it from.
inline std::vector<std::uint8_t> buildReliefMap(const ReliefSources& s, const DecodeFile& decode, const ReliefCache* cache, std::size_t& w,
                                                std::size_t& h) {
    std::vector<std::uint8_t> bgra = s.pixels, map;
    w = s.width;
    h = s.height;
    if (!s.own.empty() && decode(s.own, bgra, w, h)) {
        map = std::move(bgra);
    } else {
        // Made from the pack's picture (its file's bytes the key), else the game's (its pixels).
        std::ifstream f(s.replacement, std::ios::binary);
        const std::vector<std::uint8_t> file = s.replacement.empty() ? std::vector<std::uint8_t>{}
                                                                     : std::vector<std::uint8_t>((std::istreambuf_iterator<char>(f)), {});
        std::uint64_t key = fnv(reinterpret_cast<const std::uint8_t*>(&kReliefMapVersion), sizeof kReliefMapVersion);
        key = file.empty() ? fnv(s.pixels.data(), s.pixels.size(), fnv(reinterpret_cast<const std::uint8_t*>(&s.width), sizeof s.width, key))
                           : fnv(file.data(), file.size(), key);
        if (cache == nullptr || !cache->read(key, map, w, h)) {
            if (file.empty() || !decode(s.replacement, bgra, w, h)) { bgra = s.pixels; w = s.width; h = s.height; }
            if (w > 0 && h > 0) {
                map = reliefMap(bgra.data(), w, h, w * 4, edgesMeet(bgra.data(), w, h, w * 4));
                if (cache != nullptr) cache->write(key, map, w, h);
            }
        }
    }
    // A pack's gloss mask: its brightness into the map's alpha, taken at the map's size. A pack's own
    // map without one (its alpha all 255) takes the picture's brightness squared, as a made one.
    std::vector<std::uint8_t> mask;
    std::size_t mw = 0, mh = 0;
    bool opaque = !s.own.empty() && s.glossy.empty() && !map.empty();
    for (std::size_t i = 3; opaque && i < map.size(); i += 4) opaque = map[i] == 255;
    if (opaque) {
        if (s.replacement.empty() || !decode(s.replacement, mask, mw, mh)) mask = s.pixels, mw = s.width, mh = s.height;
    }
    if (opaque && mw > 0 && mh > 0 && !mask.empty())
        for (std::size_t y = 0; y < h; ++y)
            for (std::size_t x = 0; x < w; ++x) {
                const std::uint8_t* p = mask.data() + ((y * mh / h) * mw + x * mw / w) * 4;
                const unsigned l = (p[0] * 29u + p[1] * 150u + p[2] * 77u) >> 8;
                map[(y * w + x) * 4 + 3] = std::uint8_t(l * l / 255u);
            }
    if (!map.empty() && !s.glossy.empty() && decode(s.glossy, mask, mw, mh) && mw > 0 && mh > 0)
        for (std::size_t y = 0; y < h; ++y)
            for (std::size_t x = 0; x < w; ++x) {
                const std::uint8_t* p = mask.data() + ((y * mh / h) * mw + x * mw / w) * 4;
                map[(y * w + x) * 4 + 3] = std::uint8_t((p[0] * 29u + p[1] * 150u + p[2] * 77u) >> 8);
            }
    return map;
}

}  // namespace dk2::render
