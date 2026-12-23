#include "dk2_data/Definitions.h"

namespace dk2::data {
namespace {

// Record sizes match libs/kwd packed blocks. The id is the field that ascends
// in file order (1, 2, 3, ... with occasional gaps, e.g. keeper spell 12);
// a second permutation field exists in several banks and is not the id.
// tests/game_core pins names to ids.
const DefinitionFormat kFormats[] = {
    {DefinitionKind::Terrain, "Terrain.kwd", 110, 552, 0x1d6, 1},
    {DefinitionKind::Objects, "Objects.kwd", 240, 894, 0x35a, 1},
    {DefinitionKind::Rooms, "Rooms.kwd", 120, 1055, 0x392, 1},
    {DefinitionKind::Traps, "Traps.kwd", 130, 579, 0x20c, 1},
    {DefinitionKind::Doors, "Doors.kwd", 140, 616, 0x244, 1},
    {DefinitionKind::KeeperSpells, "KeeperSpells.kwd", 150, 406, 0xee, 1},
    {DefinitionKind::CreatureSpells, "CreatureSpells.kwd", 160, 266, 0xe6, 1},
    {DefinitionKind::Shots, "Shots.kwd", 260, 239, 0xbe, 1},
    {DefinitionKind::Effects, "Effects.kwd", 270, 246, 0xb8, 2},
    {DefinitionKind::EffectElements, "EffectElements.kwd", 250, 182, 0xa0, 2},
    // 145 of the 154 shipped/community <Level>Globals.kld write 5537-byte
    // creature records: the 5449-byte layout plus 88 appended bytes.
    {DefinitionKind::Creatures, "Creatures.kwd", 170, 5449, 0xf4b, 1, 5537},
};

}  // namespace

const DefinitionFormat& definitionFormat(DefinitionKind kind) {
    return kFormats[static_cast<std::size_t>(kind)];
}

bool DefinitionBank::load(const KwdFile& file, const DefinitionFormat& format, std::string& error) {
    records_.clear();
    byId_.clear();
    byName_.clear();
    std::vector<const std::uint8_t*> raw;
    std::uint32_t size = format.recordSize;
    if (!file.records(format.tag, size, raw)) {
        size = format.extendedRecordSize;
        if (size == 0 || !file.records(format.tag, size, raw)) {
            error = std::string(format.file) + ": expected " + std::to_string(format.recordSize) + "-byte records";
            return false;
        }
    }
    for (std::size_t i = 0; i < raw.size(); ++i) {
        Definition d;
        d.raw.assign(raw[i], raw[i] + size);
        d.name = fixedString(raw[i], 32);
        d.id = format.idOffset < 0 ? static_cast<std::uint16_t>(i + 1)
             : format.idBytes == 2 ? le16(raw[i] + format.idOffset)
                                   : raw[i][format.idOffset];
        if (byId_.count(d.id)) { error = std::string(format.file) + ": duplicate id " + std::to_string(d.id); return false; }
        byId_[d.id] = records_.size();
        byName_.emplace(d.name, records_.size());  // first wins on (rare) duplicate names
        records_.push_back(std::move(d));
    }
    return true;
}

bool DefinitionBank::add(Definition d) {
    if (byId_.count(d.id) || byName_.count(d.name)) return false;
    byId_[d.id] = records_.size();
    byName_.emplace(d.name, records_.size());
    records_.push_back(std::move(d));
    return true;
}

std::uint32_t GameDefinitions::idLimit(DefinitionKind kind) { return kFormats[static_cast<std::size_t>(kind)].idBytes == 2 ? 0xFFFF : 0xFF; }

std::uint16_t GameDefinitions::derive(DefinitionKind kind, const std::string& base, const std::string& name, std::string& error,
                                      std::uint16_t wantedId) {
    DefinitionBank& bank = banks_[static_cast<std::size_t>(kind)];
    const DefinitionFormat& format = kFormats[static_cast<std::size_t>(kind)];
    const Definition* from = bank.findByName(base);
    if (from == nullptr) { error = "no " + std::string(format.file) + " record named " + base; return 0; }
    if (bank.findByName(name) != nullptr) { error = name + " is taken in " + format.file; return 0; }
    if (name.empty() || name.size() >= 32) { error = "a name of 1..31 characters: " + name; return 0; }
    const std::uint32_t limit = format.idBytes == 2 ? 0xFFFF : 0xFF;
    std::uint16_t id = 0;
    if (wantedId != 0) {
        if (wantedId > limit || bank.find(wantedId) != nullptr) { error = "id " + std::to_string(wantedId) + " is taken in " + format.file; return 0; }
        id = wantedId;
    }
    for (std::uint32_t k = 1; k <= limit && id == 0; ++k)
        if (bank.find(std::uint16_t(k)) == nullptr) id = std::uint16_t(k);
    if (id == 0) { error = std::string("no free id in ") + format.file; return 0; }
    Definition d = *from;
    d.id = id;
    d.origin = from->originalName();
    d.name = name;
    std::fill(d.raw.begin(), d.raw.begin() + 32, 0);  // the record's own name field
    std::copy(name.begin(), name.end(), d.raw.begin());
    if (format.idOffset >= 0) {
        d.raw[std::size_t(format.idOffset)] = std::uint8_t(id & 0xFF);
        if (format.idBytes == 2) d.raw[std::size_t(format.idOffset) + 1] = std::uint8_t(id >> 8);
    }
    if (!bank.add(std::move(d))) { error = "cannot add " + name; return 0; }
    return id;
}

bool GameDefinitions::overlay(const KwdFile& file, std::string& error) {
    for (std::size_t k = 0; k < static_cast<std::size_t>(DefinitionKind::Count); ++k) {
        if (file.section(kFormats[k].tag) == nullptr) continue;
        DefinitionBank next;
        if (!next.load(file, kFormats[k], error)) return false;
        banks_[k] = std::move(next);
    }
    return true;
}

bool GameDefinitions::load(const std::string& editorDir, std::string& error) {
    return loadFrom([&](const std::string& file) { return editorDir + "/" + file; }, error);
}

bool GameDefinitions::load(const DataFiles& files, std::string& error) {
    return loadFrom([&](const std::string& file) { return files.path("Data/editor/" + file); }, error);
}

bool GameDefinitions::loadFrom(const std::function<std::string(const std::string&)>& pathOf, std::string& error) {
    for (std::size_t k = 0; k < static_cast<std::size_t>(DefinitionKind::Count); ++k) {
        const DefinitionFormat& f = kFormats[k];
        KwdFile file;
        if (!file.load(pathOf(f.file), error)) return false;
        if (!banks_[k].load(file, f, error)) return false;
    }
    KwdFile globals;
    if (!globals.load(pathOf("GlobalVariables.kwd"), error)) return false;
    std::vector<const std::uint8_t*> raw;
    if (!globals.records(230, 16, raw)) { error = "GlobalVariables.kwd: bad variable section"; return false; }
    globalVariables_.clear();
    for (const std::uint8_t* r : raw) {
        VariableRecord v;
        for (int i = 0; i < 4; ++i) v.w[i] = le32(r + 4 * i);
        globalVariables_.push_back(v);
    }
    return true;
}

}  // namespace dk2::data
