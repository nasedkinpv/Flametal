#pragma once
// Reader for the original KWD/KLD container used by every definition bank
// (Data/editor/*.kwd) and level part (Data/editor/maps/<Level>*.kld).
//
// A file is a sequence of sections:
//   u32 sectionTag, u32 4, u32 sectionBytes            (12-byte file header)
//   u32 headerTag,  u32 headerBytes, headerBytes...      (header block; u32 count first)
//   u32 dataTag,    u32 dataBytes,   dataBytes...        (records)
// Fixed-size banks divide the data block evenly by count. Things (190) and
// triggers (210) hold tagged variable-size records: u32 tag, u32 size, bytes.
// Level info (220) has its own layout and is kept as raw sections.
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace dk2::data {

inline std::uint32_t le32(const std::uint8_t* p) {
    return std::uint32_t(p[0]) | std::uint32_t(p[1]) << 8 | std::uint32_t(p[2]) << 16 | std::uint32_t(p[3]) << 24;
}
inline std::uint16_t le16(const std::uint8_t* p) { return static_cast<std::uint16_t>(p[0] | p[1] << 8); }
inline std::int32_t les32(const std::uint8_t* p) { return static_cast<std::int32_t>(le32(p)); }

struct KwdSection {
    std::uint32_t tag = 0;        // e.g. 170 creatures, 100 map, 190 things
    std::uint32_t headerTag = 0;  // tag + 1
    std::vector<std::uint8_t> header;
    std::uint32_t dataTag = 0;    // tag + 2 (223 for level info)
    std::vector<std::uint8_t> data;
    std::uint32_t count() const { return header.size() >= 4 ? le32(header.data()) : 0; }
};

struct KwdRecord {
    std::uint32_t tag = 0;
    std::vector<std::uint8_t> bytes;
};

class KwdFile {
public:
    bool load(const std::string& path, std::string& error);
    bool parse(const std::uint8_t* bytes, std::size_t size, std::string& error);

    const KwdSection* section(std::uint32_t tag) const;
    const std::vector<KwdSection>& sections() const { return sections_; }

    // Fixed-size records of `tag`; false when the data block is not count * size.
    // countFromData: the header count is not authoritative (level variables
    // written by the editor can disagree), use data bytes / size instead.
    bool records(std::uint32_t tag, std::size_t recordSize, std::vector<const std::uint8_t*>& out,
                 bool countFromData = false) const;
    // Tagged variable-size records (things, triggers); false on a size overrun
    // or when they do not fill the data block exactly. `count` overrides the
    // header count (triggers: header words 0 + 1, triggers then actions).
    bool taggedRecords(std::uint32_t tag, std::vector<KwdRecord>& out, std::int64_t count = -1) const;

private:
    std::vector<KwdSection> sections_;
};

std::string fixedString(const std::uint8_t* p, std::size_t maxBytes);

}  // namespace dk2::data
