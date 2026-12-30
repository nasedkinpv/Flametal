#include "dk2_data/Movie.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <fstream>
#include <iterator>

namespace dk2::data {
namespace {

std::uint32_t u32(const std::uint8_t* p) { return p[0] | std::uint32_t(p[1]) << 8 | std::uint32_t(p[2]) << 16 | std::uint32_t(p[3]) << 24; }
int s16(const std::uint8_t* p) { return std::int16_t(p[0] | p[1] << 8); }

// The bits of a picture: 32-bit little-endian words, the highest bit first. Past the end: noughts.
class Bits {
public:
    Bits(const std::uint8_t* data, std::size_t size) : data_(data), words_(size / 4) {}
    std::uint32_t peek(int n) {
        while (held_ < n) {
            store_ = store_ << 32 | (at_ < words_ ? u32(data_ + 4 * at_) : 0);
            ++at_;
            held_ += 32;
        }
        return std::uint32_t(store_ >> (held_ - n)) & ((1u << n) - 1);
    }
    void skip(int n) { held_ -= n; }
    std::uint32_t take(int n) { const std::uint32_t v = peek(n); skip(n); return v; }
    bool over() const { return at_ > words_ + 2; }

private:
    const std::uint8_t* data_;
    std::size_t words_, at_ = 0;
    std::uint64_t store_ = 0;
    int held_ = 0;
};

// The coefficients' codes (table B.5c), without the sign that follows each: run, level, code.
struct Code { int run, level; const char* bits; };
constexpr int kEnd = -1, kEscape = -2;
constexpr Code kCodes[] = {
    {kEnd, 0, "10"}, {kEscape, 0, "000001"},
    {0, 1, "11"}, {1, 1, "011"}, {0, 2, "0100"}, {2, 1, "0101"}, {0, 3, "00101"}, {3, 1, "00111"}, {4, 1, "00110"},
    {1, 2, "000110"}, {5, 1, "000111"}, {6, 1, "000101"}, {7, 1, "000100"}, {0, 4, "0000110"}, {2, 2, "0000100"},
    {8, 1, "0000111"}, {9, 1, "0000101"}, {0, 5, "00100110"}, {0, 6, "00100001"}, {1, 3, "00100101"}, {3, 2, "00100100"},
    {10, 1, "00100111"}, {11, 1, "00100011"}, {12, 1, "00100010"}, {13, 1, "00100000"}, {0, 7, "0000001010"},
    {1, 4, "0000001100"}, {2, 3, "0000001011"}, {4, 2, "0000001111"}, {5, 2, "0000001001"}, {14, 1, "0000001110"},
    {15, 1, "0000001101"}, {16, 1, "0000001000"}, {0, 8, "000000011101"}, {0, 9, "000000011000"}, {0, 10, "000000010011"},
    {0, 11, "000000010000"}, {1, 5, "000000011011"}, {2, 4, "000000010100"}, {3, 3, "000000011100"}, {4, 3, "000000010010"},
    {6, 2, "000000011110"}, {7, 2, "000000010101"}, {8, 2, "000000010001"}, {17, 1, "000000011111"}, {18, 1, "000000011010"},
    {19, 1, "000000011001"}, {20, 1, "000000010111"}, {21, 1, "000000010110"}, {0, 12, "0000000011010"}, {0, 13, "0000000011001"},
    {0, 14, "0000000011000"}, {0, 15, "0000000010111"}, {1, 6, "0000000010110"}, {1, 7, "0000000010101"}, {2, 5, "0000000010100"},
    {3, 4, "0000000010011"}, {5, 3, "0000000010010"}, {9, 2, "0000000010001"}, {10, 2, "0000000010000"}, {22, 1, "0000000011111"},
    {23, 1, "0000000011110"}, {24, 1, "0000000011101"}, {25, 1, "0000000011100"}, {26, 1, "0000000011011"},
    {0, 16, "00000000011111"}, {0, 17, "00000000011110"}, {0, 18, "00000000011101"}, {0, 19, "00000000011100"},
    {0, 20, "00000000011011"}, {0, 21, "00000000011010"}, {0, 22, "00000000011001"}, {0, 23, "00000000011000"},
    {0, 24, "00000000010111"}, {0, 25, "00000000010110"}, {0, 26, "00000000010101"}, {0, 27, "00000000010100"},
    {0, 28, "00000000010011"}, {0, 29, "00000000010010"}, {0, 30, "00000000010001"}, {0, 31, "00000000010000"},
    {0, 32, "000000000011000"}, {0, 33, "000000000010111"}, {0, 34, "000000000010110"}, {0, 35, "000000000010101"},
    {0, 36, "000000000010100"}, {0, 37, "000000000010011"}, {0, 38, "000000000010010"}, {0, 39, "000000000010001"},
    {0, 40, "000000000010000"}, {1, 8, "000000000011111"}, {1, 9, "000000000011110"}, {1, 10, "000000000011101"},
    {1, 11, "000000000011100"}, {1, 12, "000000000011011"}, {1, 13, "000000000011010"}, {1, 14, "000000000011001"},
    {1, 15, "0000000000010011"}, {1, 16, "0000000000010010"}, {1, 17, "0000000000010001"}, {1, 18, "0000000000010000"},
    {6, 3, "0000000000010100"}, {11, 2, "0000000000011010"}, {12, 2, "0000000000011001"}, {13, 2, "0000000000011000"},
    {14, 2, "0000000000010111"}, {15, 2, "0000000000010110"}, {16, 2, "0000000000010101"}, {27, 1, "0000000000011111"},
    {28, 1, "0000000000011110"}, {29, 1, "0000000000011101"}, {30, 1, "0000000000011100"}, {31, 1, "0000000000011011"},
};
constexpr const char* kLumaSizes[] = {"100", "00", "01", "101", "110", "1110", "11110", "111110", "1111110"};  // B.5a
constexpr const char* kColourSizes[] = {"00", "01", "10", "110", "1110", "11110", "111110", "1111110", "11111110"};  // B.5b

struct Entry { std::int8_t run = 0; std::uint8_t level = 0, length = 0; };  // length 0: no such code
struct Tables {
    std::vector<Entry> coefficients = std::vector<Entry>(1u << 16);
    std::array<Entry, 256> sizes[2]{};
    float cosine[8][8];  // [point][frequency], with the transform's own scale
    Tables() {
        const auto put = [](auto& table, int width, const char* bits, Entry e) {
            e.length = std::uint8_t(std::strlen(bits));
            std::size_t at = 0;
            for (const char* b = bits; *b; ++b) at = at << 1 | std::size_t(*b - '0');
            const int rest = width - e.length;
            for (std::size_t i = 0; i < std::size_t(1) << rest; ++i) table[(at << rest) + i] = e;
        };
        for (const Code& c : kCodes) put(coefficients, 16, c.bits, {std::int8_t(c.run), std::uint8_t(c.level), 0});
        for (int i = 0; i < 9; ++i) {
            put(sizes[0], 8, kLumaSizes[i], {0, std::uint8_t(i), 0});
            put(sizes[1], 8, kColourSizes[i], {0, std::uint8_t(i), 0});
        }
        for (int x = 0; x < 8; ++x)
            for (int u = 0; u < 8; ++u) cosine[x][u] = float((u == 0 ? std::sqrt(0.125) : 0.5) * std::cos((2 * x + 1) * u * 3.14159265358979323846 / 16));
    }
};
const Tables& tables() { static const Tables t; return t; }

constexpr std::uint8_t kZigzag[64] = {0,  1,  8,  16, 9,  2,  3,  10, 17, 24, 32, 25, 18, 11, 4,  5,  12, 19, 26, 33, 40, 48,
                                      41, 34, 27, 20, 13, 6,  7,  14, 21, 28, 35, 42, 49, 56, 57, 50, 43, 36, 29, 22, 15, 23,
                                      30, 37, 44, 51, 58, 59, 52, 45, 38, 31, 39, 46, 53, 60, 61, 54, 47, 55, 62, 63};
constexpr std::uint8_t kWeights[64] = {8,  16, 19, 22, 26, 27, 29, 34, 16, 16, 22, 24, 27, 29, 34, 37, 19, 22, 26, 27, 29, 34,
                                       34, 38, 22, 22, 26, 27, 29, 34, 37, 40, 22, 26, 27, 29, 32, 35, 40, 48, 26, 27, 29, 32,
                                       35, 40, 48, 58, 26, 27, 29, 34, 38, 46, 56, 69, 27, 29, 35, 38, 46, 56, 69, 83};

std::uint8_t byte(float v) { return std::uint8_t(std::clamp(v, 0.0f, 255.0f) + 0.5f); }

// One 8 x 8 block into `out`; false: codes that are none.
bool block(Bits& bits, const Tables& t, float step, bool colour, int& dc, std::uint8_t* out, std::size_t stride) {
    float f[64] = {};
    const Entry size = t.sizes[colour][bits.peek(8)];
    if (size.length == 0) return false;
    bits.skip(size.length);
    if (size.level != 0) {
        const int v = int(bits.take(size.level));
        dc += v >> (size.level - 1) ? v : v - (1 << size.level) + 1;
    }
    f[0] = float(dc) * 8;
    std::uint32_t columns = 1;
    for (int at = 0;;) {
        const Entry e = t.coefficients[bits.peek(16)];
        if (e.length == 0) return false;
        bits.skip(e.length);
        if (e.run == kEnd) break;
        int run = e.run, level = e.level;
        if (run == kEscape) {
            run = int(bits.take(6));
            level = std::int8_t(bits.take(8));
            if (level == 0) level = int(bits.take(8));
            else if (level == -128) level = int(bits.take(8)) - 256;
        } else if (bits.take(1)) level = -level;
        at += run + 1;
        if (at > 63) return false;
        const int to = kZigzag[at];
        f[to] = float(level) * float(kWeights[to]) * step;
        columns |= 1u << (to & 7);
    }
    float half[64] = {};  // [point down][frequency across]
    for (int u = 0; u < 8; ++u) {
        if (!(columns >> u & 1)) continue;
        for (int y = 0; y < 8; ++y) {
            float s = 0;
            for (int v = 0; v < 8; ++v) s += f[v * 8 + u] * t.cosine[y][v];
            half[y * 8 + u] = s;
        }
    }
    for (int y = 0; y < 8; ++y)
        for (int x = 0; x < 8; ++x) {
            float s = 0;
            for (int u = 0; u < 8; ++u) s += half[y * 8 + u] * t.cosine[x][u];
            out[std::size_t(y) * stride + std::size_t(x)] = byte(s);
        }
    return true;
}

}  // namespace

bool Movie::load(const std::string& path, std::string& error) {
    *this = {};
    std::ifstream in(path, std::ios::binary);
    if (!in) { error = "cannot read " + path; return false; }
    file_.assign(std::istreambuf_iterator<char>(in), {});
    for (std::size_t at = 0; at + 8 <= file_.size();) {
        const std::size_t size = u32(file_.data() + at + 4);
        if (size < 8 || size > file_.size() - at) break;  // cut short: what is whole plays
        const Chunk c{at + 8, size - 8};
        if (std::memcmp(file_.data() + at, "pIQT", 4) == 0 && c.size > 8) pictures_.push_back(c);
        else if (std::memcmp(file_.data() + at, "SCDl", 4) == 0 && c.size > 12) sounds_.push_back(c);
        at += size;
    }
    if (pictures_.empty()) { error = path + " holds no pictures"; return false; }
    width_ = s16(file_.data() + pictures_[0].at);
    height_ = s16(file_.data() + pictures_[0].at + 2);
    if (width_ < 16 || height_ < 16 || width_ > 2048 || height_ > 2048 || width_ % 16 != 0 || height_ % 16 != 0) {
        error = path + " has pictures of no known size";
        return false;
    }
    return true;
}

bool Movie::planes(std::size_t index, std::vector<std::uint8_t>& yuv) const {
    const std::size_t w = std::size_t(width_), h = std::size_t(height_);
    yuv.assign(w * h * 3 / 2, 0);
    std::fill(yuv.begin() + std::ptrdiff_t(w * h), yuv.end(), std::uint8_t(128));
    if (index >= pictures_.size()) return false;
    const Chunk& c = pictures_[index];
    const std::uint8_t* p = file_.data() + c.at;
    if (s16(p) != width_ || s16(p + 2) != height_) return false;
    const float step = float(215 - 2 * int(p[4])) * 5 / 128;
    Bits bits(p + 8, c.size - 8);
    int dc[3] = {};
    std::uint8_t* const y = yuv.data();
    std::uint8_t* const planes[2] = {y + w * h, y + w * h * 5 / 4};
    for (std::size_t my = 0; my < h; my += 16)
        for (std::size_t mx = 0; mx < w; mx += 16) {
            for (std::size_t b = 0; b < 4; ++b)
                if (!block(bits, tables(), step, false, dc[0], y + (my + b / 2 * 8) * w + mx + b % 2 * 8, w)) return false;
            for (int b = 0; b < 2; ++b)
                if (!block(bits, tables(), step, true, dc[1 + b], planes[b] + my / 2 * (w / 2) + mx / 2, w / 2)) return false;
            if (bits.over()) return false;
        }
    return true;
}

bool Movie::picture(std::size_t index, std::vector<std::uint8_t>& bgra) const {
    std::vector<std::uint8_t> yuv;
    const bool whole = planes(index, yuv);
    const std::size_t w = std::size_t(width_), h = std::size_t(height_);
    const std::uint8_t *u = yuv.data() + w * h, *v = u + w * h / 4;
    bgra.resize(w * h * 4);
    for (std::size_t y = 0; y < h; ++y)
        for (std::size_t x = 0; x < w; ++x) {  // ITU-R BT.601, luminance 16 to 235
            const std::size_t c = y / 2 * (w / 2) + x / 2;
            const float l = 1.164f * (float(yuv[y * w + x]) - 16), cb = float(u[c]) - 128, cr = float(v[c]) - 128;
            std::uint8_t* out = bgra.data() + (y * w + x) * 4;
            out[0] = byte(l + 2.017f * cb);
            out[1] = byte(l - 0.392f * cb - 0.813f * cr);
            out[2] = byte(l + 1.596f * cr);
            out[3] = 255;
        }
    return whole;
}

std::vector<std::int16_t> Movie::sound() const {
    static constexpr int kNow[] = {0, 240, 460, 392}, kBefore[] = {0, 0, -208, -220};
    std::vector<std::int16_t> out;
    for (const Chunk& c : sounds_) {  // the count, each side's last two samples, then 30 bytes for every 28 samples
        const std::uint8_t* p = file_.data() + c.at;
        const std::uint8_t* const end = p + c.size;
        std::size_t left = u32(p);
        int now[2] = {s16(p + 4), s16(p + 8)}, before[2] = {s16(p + 6), s16(p + 10)};
        for (p += 12; left > 0 && end - p >= 30; p += 30) {
            for (int i = 0; i < 28 && left > 0; ++i, --left)
                for (int side = 0; side < 2; ++side) {
                    const int high = side == 0 ? 4 : 0, way = p[0] >> high & 3, shift = 20 - (p[1] >> high & 15);
                    const int code = (p[2 + i] >> high & 15) - ((p[2 + i] >> high & 8) << 1);
                    const int s = std::clamp((code * (1 << shift) + now[side] * kNow[way] + before[side] * kBefore[way] + 0x80) >> 8, -32768, 32767);
                    before[side] = now[side];
                    now[side] = s;
                    out.push_back(std::int16_t(s));
                }
        }
    }
    return out;
}

}  // namespace dk2::data
