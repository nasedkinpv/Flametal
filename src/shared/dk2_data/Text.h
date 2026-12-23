#pragma once
// The original's text: bitmap fonts (Text/Default/FONT_*.bf4) and string
// tables (Text/Default/*.str through MBToUni.dat).
//
// BF4: "F4FB", u8 1, u8 lineHeight, u16 count, count x u32 glyph offsets.
// A glyph: u16 UTF-16 code, u16 0, i32 stored size, u32 unpacked size,
// u8 packing (0 raw, 1 RLE, 2 one bit), 3 x u8, u16 w, u16 h, i8 x offset,
// i8 y offset from the line top, i16 advance, then 4-bit coverage, high
// nibble first, no row padding. RLE: a nibble v != 0 is a pixel; 0 n v
// repeats v n times; 0 0 ends. No kerning. The shipped fonts cover Latin-1.
//
// STR: "BFST", u32 file id, u32 count, count x u32 offsets from byte 12;
// an entry is chunks of u32 (type | length << 8): 1 text (length bytes,
// padded to 4), 2 a parameter shown as %(length + 1), 0 end. Text bytes are
// MBToUni.dat indices ("BFMU", u8 single, u8, u8, u8, u16 table): b - 1, or
// two bytes past the single-byte threshold (localised installs).
// Kwd name/description fields are indices into Text.str.
#include <cstddef>
#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

namespace dk2::data {

struct Glyph {
    std::uint16_t width = 0, height = 0;
    std::int8_t x = 0, y = 0;     // offset from the pen and from the line top
    std::int16_t advance = 0;
    std::vector<std::uint8_t> alpha;  // width x height, 0..255
};

class Font {
public:
    bool parse(const std::uint8_t* bytes, std::size_t size);
    int lineHeight() const { return lineHeight_; }
    const Glyph* glyph(char32_t code) const;
    const std::unordered_map<char32_t, Glyph>& glyphs() const { return glyphs_; }

private:
    int lineHeight_ = 0;
    std::unordered_map<char32_t, Glyph> glyphs_;
};

class StringTable {
public:
    // mbToUni: MBToUni.dat; str: a .str file. Strings come out as UTF-8.
    bool parse(const std::uint8_t* mbToUni, std::size_t mbSize, const std::uint8_t* str, std::size_t strSize);
    const std::string& operator[](std::size_t id) const;
    void set(std::size_t id, std::string text);  // a mod's string (grows the table)
    std::size_t size() const { return strings_.size(); }

private:
    std::vector<std::string> strings_;
};

// Decodes one UTF-8 code point at `i`, advancing it.
char32_t nextCodePoint(const std::string& s, std::size_t& i);

}  // namespace dk2::data
