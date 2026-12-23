#include "dk2_data/Kwd.h"

#include <fstream>
#include <iterator>

namespace dk2::data {

std::string fixedString(const std::uint8_t* p, std::size_t maxBytes) {
    std::size_t n = 0;
    while (n < maxBytes && p[n] != 0) ++n;
    return std::string(reinterpret_cast<const char*>(p), n);
}

bool KwdFile::load(const std::string& path, std::string& error) {
    std::ifstream f(path, std::ios::binary);
    if (!f) { error = "cannot open " + path; return false; }
    const std::vector<std::uint8_t> bytes((std::istreambuf_iterator<char>(f)), {});
    if (!parse(bytes.data(), bytes.size(), error)) { error = path + ": " + error; return false; }
    return true;
}

bool KwdFile::parse(const std::uint8_t* b, std::size_t size, std::string& error) {
    sections_.clear();
    std::size_t off = 0;
    while (off < size) {
        if (size - off < 12) { error = "truncated section header"; return false; }
        KwdSection s;
        s.tag = le32(b + off);
        const std::uint32_t four = le32(b + off + 4);
        const std::size_t total = le32(b + off + 8);
        if (four != 4 || total < 28 || total > size - off) { error = "bad section header (tag " + std::to_string(s.tag) + ")"; return false; }
        const std::size_t end = off + total;
        std::size_t p = off + 12;
        s.headerTag = le32(b + p);
        const std::size_t headerBytes = le32(b + p + 4);
        if (headerBytes > end - p - 8) { error = "header block overruns section " + std::to_string(s.tag); return false; }
        s.header.assign(b + p + 8, b + p + 8 + headerBytes);
        p += 8 + headerBytes;
        if (end - p < 8) { error = "missing data block in section " + std::to_string(s.tag); return false; }
        s.dataTag = le32(b + p);
        const std::size_t dataBytes = le32(b + p + 4);
        if (dataBytes > end - p - 8) { error = "data block overruns section " + std::to_string(s.tag); return false; }
        // Data plus any trailer (level info keeps more blocks after 223).
        s.data.assign(b + p + 8, b + end);
        sections_.push_back(std::move(s));
        off = end;
    }
    return true;
}

const KwdSection* KwdFile::section(std::uint32_t tag) const {
    for (const KwdSection& s : sections_)
        if (s.tag == tag) return &s;
    return nullptr;
}

bool KwdFile::records(std::uint32_t tag, std::size_t recordSize, std::vector<const std::uint8_t*>& out,
                      bool countFromData) const {
    out.clear();
    const KwdSection* s = section(tag);
    if (s == nullptr || recordSize == 0) return false;
    const std::size_t n = countFromData ? s->data.size() / recordSize : s->count();
    if (s->data.size() != n * recordSize) return false;
    for (std::size_t i = 0; i < n; ++i) out.push_back(s->data.data() + i * recordSize);
    return true;
}

bool KwdFile::taggedRecords(std::uint32_t tag, std::vector<KwdRecord>& out, std::int64_t count) const {
    out.clear();
    const KwdSection* s = section(tag);
    if (s == nullptr) return false;
    std::size_t off = 0;
    const std::int64_t n = count >= 0 ? count : s->count();
    for (std::int64_t i = 0; i < n; ++i) {
        if (s->data.size() - off < 8) return false;
        KwdRecord r;
        r.tag = le32(s->data.data() + off);
        const std::size_t n = le32(s->data.data() + off + 4);
        if (n > s->data.size() - off - 8) return false;
        r.bytes.assign(s->data.begin() + static_cast<std::ptrdiff_t>(off + 8),
                       s->data.begin() + static_cast<std::ptrdiff_t>(off + 8 + n));
        out.push_back(std::move(r));
        off += 8 + n;
    }
    return off == s->data.size();
}

}  // namespace dk2::data
