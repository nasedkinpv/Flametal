#pragma once
// Sound banks (Data/Sound/Sfx/<group>/<bank>HD.sdt): u32 count, count u32
// entry offsets; each entry a header (u32 header size 40, u32 data size,
// char name[16] like "lvlspe01.mp2", 16 bytes unread) and its data - MPEG
// Layer II or WAV, as named. Speech for level N is speech_levelN, sample
// lvlspeNN.mp2 for the script's speech NN.
// Portable: bytes only; decoding to PCM is the player's (native_game/Audio).
#include "dk2_data/Definitions.h"

#include <cstdint>
#include <map>
#include <string>
#include <vector>

namespace dk2::data {

class SoundBank {
public:
    // type: 2/3 WAV mono/stereo (raw PCM, no RIFF header), 36/37 MP2 mono/stereo.
    struct Entry { std::string name; std::uint32_t offset = 0, size = 0; std::uint16_t rate = 0; std::uint8_t bits = 0, type = 0; };
    bool load(const std::string& path, std::string& error);
    const std::vector<Entry>& entries() const { return entries_; }
    // The entry named `name` (case-insensitive), nullptr if none.
    const Entry* find(const std::string& name) const;
    std::vector<std::uint8_t> bytes(const Entry& e) const;

private:
    std::vector<std::uint8_t> data_;
    std::vector<Entry> entries_;
};

// A sound category's maps (<category>SFX.map and <category>BANK.map, the
// category lower-cased, in Sfx/Global or Sfx/<category>): events by id, each
// a list of samples (an entry, 1-based, of one of the BANK map's archives,
// 1-based, named like "Global\Imp"; weights cumulative to 0xFFFF).
// Layout (checked against all 204 maps: read to their exact ends): header 28
// (16 signature, 8, u32 entry count); entries of 24 (u32 group count, ...,
// floats min/max distance, scale); groups of 20 (u32 event id, u32 block
// count, ...); then per group its blocks' 42-byte headers (u32 sample count,
// u32 data count, ...), their samples (u32 clip, u32 weight, u32 duration,
// u16 archive, 2 pad), and their 8-byte data records.
struct SfxMap {
    struct Sample { std::uint32_t clip = 0, weight = 0, ms = 0; std::uint16_t archive = 0; };
    std::map<std::uint16_t, std::vector<Sample>> events;  // the first block of each event's group
    // Every block of each event's group with its ways on (the interactive music's segment graph,
    // musicSFX.map 343/345): the next block (1-based) for an intensity within [lo, hi].
    struct Block {
        struct Next { std::uint32_t block = 0; std::uint8_t lo = 0, hi = 0; };
        std::vector<Sample> samples;
        std::vector<Next> next;
    };
    std::map<std::uint16_t, std::vector<Block>> graphs;
    std::vector<std::string> archives;                     // BANK.map names
    bool load(const std::string& sfxPath, const std::string& bankPath, std::string& error);
};

// The sound category a record names (Creatures.kwd 0xF56 "CREATURE_IMP",
// Rooms 0x3A2, Objects 0x35E, Doors 0x248, Traps 0x20F, KeeperSpells 0xF1,
// Shots 0xC9, Terrain 0x1DF); empty if none.
std::string soundCategory(const Definition& d, DefinitionKind kind);

}  // namespace dk2::data
