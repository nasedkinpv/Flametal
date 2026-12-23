#pragma once
// Every original definition bank (Data/editor/*.kwd) as raw records with
// name and id, indexed both ways. Typed views of individual fields live next
// to the systems that need them (e.g. CreatureStats), each with explicit,
// tested offsets. Records stay mutable so mod data patches can overlay them
// after loading.
#include "dk2_data/DataFiles.h"
#include "dk2_data/Kwd.h"

#include <cstdint>
#include <functional>
#include <string>
#include <unordered_map>
#include <vector>

namespace dk2::data {

enum class DefinitionKind : std::uint8_t {
    Terrain, Objects, Rooms, Traps, Doors, KeeperSpells, CreatureSpells,
    Shots, Effects, EffectElements, Creatures, Count
};

// File name, section tag, record size and id byte offset (verified: ids run
// 1..N in file order in the GOG 1.7 banks; see tests/game_core).
struct DefinitionFormat {
    DefinitionKind kind;
    const char* file;
    std::uint32_t tag;
    std::uint32_t recordSize;
    int idOffset;        // -1: no id field known, records are numbered 1..N
    int idBytes;         // 1 or 2
    std::uint32_t extendedRecordSize = 0;  // newer editors append fields (creatures: 5537); 0 = none
};
const DefinitionFormat& definitionFormat(DefinitionKind kind);

struct Definition {
    std::uint16_t id = 0;
    std::string name;
    std::vector<std::uint8_t> raw;  // the original record, exactly (base layout is a prefix of extended ones)
    // A mod's record (GameDefinitions::derive): the original it was made from, by name (empty: it
    // is an original). Code that knows records by name (a room's furniture) goes by this.
    std::string origin;
    const std::string& originalName() const { return origin.empty() ? name : origin; }
};

class DefinitionBank {
public:
    bool load(const KwdFile& file, const DefinitionFormat& format, std::string& error);

    const Definition* find(std::uint16_t id) const {
        const auto it = byId_.find(id);
        return it == byId_.end() ? nullptr : &records_[it->second];
    }
    // By its name as written; else ignoring spaces at either end (the game's own names have some:
    // "Dark Angel " - a mod writes "Dark Angel").
    const Definition* findByName(const std::string& name) const {
        if (const auto it = byName_.find(name); it != byName_.end()) return &records_[it->second];
        const auto trim = [](const std::string& s) {
            const auto a = s.find_first_not_of(' '), b = s.find_last_not_of(' ');
            return a == std::string::npos ? std::string() : s.substr(a, b - a + 1);
        };
        const std::string want = trim(name);
        for (const Definition& d : records_)
            if (trim(d.name) == want) return &d;
        return nullptr;
    }
    const std::vector<Definition>& all() const { return records_; }
    std::size_t size() const { return records_.size(); }
    // A record added after loading (a mod's derived definition); false on a
    // taken id or name.
    bool add(Definition d);
    void editRaw(std::uint16_t id, const std::function<void(std::vector<std::uint8_t>&)>& edit) {
        if (const auto it = byId_.find(id); it != byId_.end()) edit(records_[it->second].raw);
    }

private:
    std::vector<Definition> records_;
    std::unordered_map<std::uint16_t, std::size_t> byId_;
    std::unordered_map<std::string, std::size_t> byName_;
};

// One global or level variable record (16 bytes, four u32 words; meaning by
// word 0 = variable type, see tests/game_core for observed types).
struct VariableRecord {
    std::uint32_t w[4] = {};
};

class GameDefinitions {
public:
    // editorDir = <game>/Data/editor
    bool load(const std::string& editorDir, std::string& error);
    // The same through mods laid over the game (Data/editor/<file>).
    bool load(const DataFiles& files, std::string& error);
    // Replaces every bank present in `file` (a level's <Name>Globals.kld holds
    // all eleven; mods may ship any subset in the same format). Banks absent
    // from the file keep their records.
    bool overlay(const KwdFile& file, std::string& error);

    const DefinitionBank& bank(DefinitionKind kind) const { return banks_[static_cast<std::size_t>(kind)]; }
    const DefinitionBank& terrain() const { return bank(DefinitionKind::Terrain); }
    const DefinitionBank& creatures() const { return bank(DefinitionKind::Creatures); }
    const DefinitionBank& objects() const { return bank(DefinitionKind::Objects); }
    const DefinitionBank& rooms() const { return bank(DefinitionKind::Rooms); }
    const DefinitionBank& traps() const { return bank(DefinitionKind::Traps); }
    const DefinitionBank& doors() const { return bank(DefinitionKind::Doors); }
    const std::vector<VariableRecord>& globalVariables() const { return globalVariables_; }
    // A new definition copied from `base` (a mod's new creature, ...): the
    // record exactly, under `name` and the lowest free id the record's id
    // field can hold; 0 (and `error`) when `base` is unknown, the name taken
    // or no id is free.
    // `wantedId` != 0: that id (a map refers to a mod's terrain by it), refused when taken.
    std::uint16_t derive(DefinitionKind kind, const std::string& base, const std::string& name, std::string& error,
                         std::uint16_t wantedId = 0);
    // The largest id a record of the kind can have (its id field's width).
    static std::uint32_t idLimit(DefinitionKind kind);
    // Changes a record's raw bytes in place (a derived record's art names).
    void editRaw(DefinitionKind kind, std::uint16_t id, const std::function<void(std::vector<std::uint8_t>&)>& edit) {
        banks_[static_cast<std::size_t>(kind)].editRaw(id, edit);
    }

private:
    bool loadFrom(const std::function<std::string(const std::string&)>& pathOf, std::string& error);
    DefinitionBank banks_[static_cast<std::size_t>(DefinitionKind::Count)];
    std::vector<VariableRecord> globalVariables_;
};

}  // namespace dk2::data
