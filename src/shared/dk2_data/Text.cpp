#include "dk2_data/Text.h"

#include "dk2_data/Kwd.h"

#include <cstring>

namespace dk2::data {

bool Font::parse(const std::uint8_t* d, std::size_t size) {
    glyphs_.clear();
    if (size < 8 || std::memcmp(d, "F4FB", 4) != 0) return false;
    lineHeight_ = d[5];
    const std::size_t count = le16(d + 6);
    if (8 + count * 4 > size) return false;
    for (std::size_t i = 0; i < count; ++i) {
        const std::size_t o = le32(d + 8 + i * 4);
        if (o + 24 > size) return false;
        const std::uint8_t* g = d + o;
        Glyph out;
        out.width = le16(g + 16);
        out.height = le16(g + 18);
        out.x = static_cast<std::int8_t>(g[20]);
        out.y = static_cast<std::int8_t>(g[21]);
        out.advance = static_cast<std::int16_t>(le16(g + 22));
        const std::size_t pixels = std::size_t(out.width) * out.height;
        const std::size_t stored = std::min<std::size_t>(std::max(les32(g + 4), 0), size - o - 24);
        out.alpha.assign(pixels, 0);
        std::size_t n = 0, at = 0;
        const auto nibble = [&](std::uint8_t& v) {
            if (n >= stored * 2) return false;
            v = (n & 1) ? (g[24 + n / 2] & 15) : (g[24 + n / 2] >> 4);
            ++n;
            return true;
        };
        std::uint8_t v = 0;
        if (g[12] == 0) {
            while (at < pixels && nibble(v)) out.alpha[at++] = std::uint8_t(v * 17);
        } else if (g[12] == 1) {
            while (at < pixels && nibble(v)) {
                if (v != 0) { out.alpha[at++] = std::uint8_t(v * 17); continue; }
                std::uint8_t run = 0, value = 0;
                if (!nibble(run) || run == 0 || !nibble(value)) break;
                for (; run > 0 && at < pixels; --run) out.alpha[at++] = std::uint8_t(value * 17);
            }
        } else if (g[12] == 2) {
            for (; at < pixels && at / 8 < stored; ++at) out.alpha[at] = (g[24 + at / 8] >> (7 - at % 8)) & 1 ? 255 : 0;
        }
        // Unused slots repeat U+0020 as empty glyphs; the space is the one at its own slot (byte 0x20).
        const char32_t code = le16(g);
        if (glyphs_.count(code) == 0 || i + 1 == code) glyphs_[code] = std::move(out);
    }
    return true;
}

const Glyph* Font::glyph(char32_t code) const {
    const auto it = glyphs_.find(code);
    return it == glyphs_.end() ? nullptr : &it->second;
}

namespace {

void appendUtf8(std::string& s, char32_t c) {
    if (c < 0x80) s += char(c);
    else if (c < 0x800) { s += char(0xC0 | c >> 6); s += char(0x80 | (c & 0x3F)); }
    else { s += char(0xE0 | c >> 12); s += char(0x80 | (c >> 6 & 0x3F)); s += char(0x80 | (c & 0x3F)); }
}

}  // namespace

bool StringTable::parse(const std::uint8_t* mb, std::size_t mbSize, const std::uint8_t* d, std::size_t size) {
    strings_.clear();
    if (mbSize < 8 || std::memcmp(mb, "BFMU", 4) != 0 || size < 12 || std::memcmp(d, "BFST", 4) != 0) return false;
    const std::size_t threshold = 255 - mb[4], tableSize = (mbSize - 8) / 2;
    const std::size_t count = le32(d + 8);
    if (12 + count * 4 > size) return false;
    strings_.resize(count);
    for (std::size_t i = 0; i < count; ++i) {
        std::size_t p = 12 + le32(d + 12 + i * 4);
        std::string& s = strings_[i];
        while (p + 4 <= size) {
            const std::uint32_t h = le32(d + p);
            p += 4;
            const std::uint32_t type = h & 0xFF, length = h >> 8;
            if (type == 2) { s += '%' + std::to_string(length + 1); continue; }
            if (type != 1 || p + length > size) break;
            for (std::size_t k = 0; k < length; ++k) {
                std::size_t index = std::size_t(d[p + k]) - 1;
                if (index >= threshold && k + 1 < length) index = index * 255 - threshold * 254 + d[p + ++k] - 1;
                appendUtf8(s, index < tableSize ? le16(mb + 8 + index * 2) : 0xFFFD);
            }
            p = (p + length + 3) & ~std::size_t(3);
        }
    }
    return true;
}

const std::string& StringTable::operator[](std::size_t id) const {
    static const std::string empty;
    return id < strings_.size() ? strings_[id] : empty;
}

void StringTable::set(std::size_t id, std::string text) {
    if (id >= strings_.size()) strings_.resize(id + 1);
    strings_[id] = std::move(text);
}

char32_t nextCodePoint(const std::string& s, std::size_t& i) {
    const auto b = [&](std::size_t k) { return char32_t(static_cast<unsigned char>(s[k])); };
    const char32_t c = b(i++);
    if (c < 0x80 || i >= s.size()) return c;
    if (c < 0xE0) return (c & 0x1F) << 6 | (b(i++) & 0x3F);
    if (c < 0xF0 && i + 1 < s.size()) { const char32_t r = (c & 0x0F) << 12 | (b(i) & 0x3F) << 6 | (b(i + 1) & 0x3F); i += 2; return r; }
    if (i + 2 < s.size()) { const char32_t r = (c & 0x07) << 18 | (b(i) & 0x3F) << 12 | (b(i + 1) & 0x3F) << 6 | (b(i + 2) & 0x3F); i += 3; return r; }
    return 0xFFFD;
}

}  // namespace dk2::data
