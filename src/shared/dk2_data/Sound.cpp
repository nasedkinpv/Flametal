#include "dk2_data/Sound.h"

#include <algorithm>
#include <cctype>
#include <fstream>
#include <iterator>

namespace dk2::data {
namespace {

std::uint32_t u32(const std::vector<std::uint8_t>& b, std::size_t at) {
    return std::uint32_t(b[at]) | std::uint32_t(b[at + 1]) << 8 | std::uint32_t(b[at + 2]) << 16 | std::uint32_t(b[at + 3]) << 24;
}

bool sameName(const std::string& a, const std::string& b) {
    return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(), [](char x, char y) {
               return std::tolower(static_cast<unsigned char>(x)) == std::tolower(static_cast<unsigned char>(y));
           });
}

}  // namespace

bool SoundBank::load(const std::string& path, std::string& error) {
    std::ifstream in(path, std::ios::binary);
    if (!in) { error = path + ": cannot open"; return false; }
    data_.assign(std::istreambuf_iterator<char>(in), {});
    entries_.clear();
    if (data_.size() < 4) { error = path + ": too short"; return false; }
    const std::uint32_t count = u32(data_, 0);
    if (count > 65536 || 4 + std::size_t(count) * 4 > data_.size()) { error = path + ": bad count"; return false; }
    for (std::uint32_t i = 0; i < count; ++i) {
        const std::uint32_t at = u32(data_, 4 + std::size_t(i) * 4);
        if (std::size_t(at) + 24 > data_.size()) { error = path + ": bad entry"; return false; }
        const std::uint32_t header = u32(data_, at), size = u32(data_, at + 4);
        if (std::size_t(at) + header + size > data_.size()) { error = path + ": entry past the end"; return false; }
        std::string name(reinterpret_cast<const char*>(&data_[at + 8]), 16);
        name.resize(name.find('\0') == std::string::npos ? 16 : name.find('\0'));
        const std::uint16_t rate = std::uint16_t(data_[at + 24] | data_[at + 25] << 8);
        entries_.push_back({name, at + header, size, rate, data_[at + 26], data_[at + 27]});
    }
    return true;
}

const SoundBank::Entry* SoundBank::find(const std::string& name) const {
    for (const Entry& e : entries_) if (sameName(e.name, name)) return &e;
    return nullptr;
}

std::vector<std::uint8_t> SoundBank::bytes(const Entry& e) const {
    return {data_.begin() + e.offset, data_.begin() + e.offset + e.size};
}

namespace {
bool readFile(const std::string& path, std::vector<std::uint8_t>& out) {
    std::ifstream in(path, std::ios::binary);
    if (!in) return false;
    out.assign(std::istreambuf_iterator<char>(in), {});
    return true;
}
}  // namespace

bool SfxMap::load(const std::string& sfxPath, const std::string& bankPath, std::string& error) {
    std::vector<std::uint8_t> b, k;
    if (!readFile(sfxPath, b) || !readFile(bankPath, k)) { error = sfxPath + ": cannot open its maps"; return false; }
    events.clear();
    archives.clear();
    std::size_t at = 28;
    const auto need = [&](std::size_t n) { return at + n <= b.size(); };
    if (b.size() < 28) { error = sfxPath + ": too short"; return false; }
    const std::uint32_t entries = u32(b, 24);
    std::vector<std::uint32_t> groupCounts;
    for (std::uint32_t i = 0; i < entries && need(24); ++i, at += 24) groupCounts.push_back(u32(b, at));
    struct Group { std::uint32_t event, blocks; };
    std::vector<Group> groups;
    for (const std::uint32_t n : groupCounts)
        for (std::uint32_t g = 0; g < n && need(20); ++g, at += 20) groups.push_back({u32(b, at), u32(b, at + 4)});
    for (const Group& g : groups) {
        std::vector<std::pair<std::uint32_t, std::uint32_t>> heads;  // samples, data
        for (std::uint32_t e = 0; e < g.blocks && need(42); ++e, at += 42) heads.push_back({u32(b, at), u32(b, at + 4)});
        // Each block: its samples (16 bytes), then its ways on (8: next block, 0, lo, hi).
        std::vector<Block>& graph = graphs[std::uint16_t(g.event)];
        for (const auto& [samples, ways] : heads) {
            Block& block = graph.emplace_back();
            for (std::uint32_t s = 0; s < samples && need(16); ++s, at += 16)
                block.samples.push_back({u32(b, at), u32(b, at + 4), u32(b, at + 8), std::uint16_t(b[at + 12] | b[at + 13] << 8)});
            for (std::uint32_t d = 0; d < ways && need(8); ++d, at += 8) block.next.push_back({u32(b, at), b[at + 6], b[at + 7]});
        }
        if (!graph.empty()) events[std::uint16_t(g.event)] = graph.front().samples;
    }
    if (at != b.size()) { error = sfxPath + ": layout not as expected"; return false; }
    // BANK.map: header 28 (u32 count at 24), count x 11, then per entry u32 length + name.
    if (k.size() < 28) { error = bankPath + ": too short"; return false; }
    const std::uint32_t count = u32(k, 24);
    std::size_t p = 28 + std::size_t(count) * 11;
    for (std::uint32_t i = 0; i < count && p + 4 <= k.size(); ++i) {
        const std::uint32_t n = u32(k, p);
        p += 4;
        if (p + n > k.size()) break;
        std::string name(reinterpret_cast<const char*>(&k[p]), n);
        name.resize(name.find('\0') == std::string::npos ? n : name.find('\0'));
        archives.push_back(name);
        p += n;
    }
    return true;
}

std::string soundCategory(const Definition& d, DefinitionKind kind) {
    std::size_t at = 0;
    switch (kind) {
    case DefinitionKind::Creatures: at = 0xF56; break;
    case DefinitionKind::Rooms: at = 0x3A2; break;
    case DefinitionKind::Objects: at = 0x35E; break;
    case DefinitionKind::Doors: at = 0x248; break;
    case DefinitionKind::Traps: at = 0x20F; break;
    case DefinitionKind::KeeperSpells: at = 0xF1; break;
    case DefinitionKind::Shots: at = 0xC9; break;
    case DefinitionKind::Terrain: at = 0x1DF; break;
    case DefinitionKind::Effects: return "EFFECTS";  // the world's own effects bank (0x50A27A), no record names it
    default: return {};
    }
    std::string s;
    for (std::size_t i = at; i < d.raw.size() && i < at + 32 && d.raw[i] != 0; ++i) s += char(d.raw[i]);
    return s;
}

}  // namespace dk2::data
