#pragma once
// Typed view of the Variables format: global records (GlobalVariables.kwd)
// with a level's records (<Level>Variables.kld) applied on top. Single-value
// variables are looked up by Misc id; structured kinds are parsed into lists.
// Mods can override single values by name before the game starts.
#include "dk2_data/Definitions.h"
#include "dk2_data/VariableTypes.h"

#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace dk2::data {

struct CreaturePoolEntry { std::uint32_t creature = 0, count = 0, player = 0; };
struct AvailabilityEntry {
    AvailabilityKind kind = AvailabilityKind::Room;
    std::uint16_t player = 0;
    std::uint32_t id = 0;
    AvailabilityValue value = AvailabilityValue::Unavailable;
};
// A player's own entry, else the entry for player 0 (every player), else Unavailable.
inline AvailabilityValue availabilityOf(const std::vector<AvailabilityEntry>& list, AvailabilityKind kind,
                                        std::uint16_t player, std::uint32_t id) {
    AvailabilityValue all = AvailabilityValue::Unavailable;
    for (const AvailabilityEntry& a : list) {
        if (a.kind != kind || a.id != id) continue;
        if (a.player == player) return a.value;
        if (a.player == 0) all = a.value;
    }
    return all;
}

// Sets a player's own entry (adding it when missing).
inline void setAvailability(std::vector<AvailabilityEntry>& list, AvailabilityKind kind, std::uint16_t player,
                            std::uint32_t id, AvailabilityValue value) {
    for (AvailabilityEntry& a : list)
        if (a.kind == kind && a.player == player && a.id == id) { a.value = value; return; }
    list.push_back({kind, player, id, value});
}

// ResearchOrder {type 1 room / 2 door / 3 trap / 4 spell, id, points}: what a
// library researches, in this order, and what each costs.
// A Temple recipe (Variable kind 43; loader 0x51DB30 -> 0x50F7E0): up to
// three offerings, newest last, each {kind 1 creature / 2 object / 3 keeper
// spell, id}, and the reward {kind 1 creature / 2 object / 3 gold / 4 mana,
// value} with its speech. Level files append theirs.
struct SacrificeRecipe {
    std::uint8_t kinds[3] = {}, ids[3] = {};
    std::uint8_t count = 0;
    std::uint8_t reward = 0, speech = 0;
    std::int32_t value = 0;
};
struct ResearchEntry { std::uint32_t type = 0, id = 0, points = 0; };

struct AllianceEntry { std::uint32_t a = 0, b = 0; };
struct CreatureStatOverride { std::uint32_t creature = 0; CreatureStat stat{}; std::int32_t value = 0; };

class Variables {
public:
    void load(const std::vector<VariableRecord>& global, const std::vector<VariableRecord>& level);

    std::optional<std::int32_t> misc(Misc id) const;
    std::int32_t misc(Misc id, std::int32_t fallback) const { return misc(id).value_or(fallback); }
    // Override by name (mods); false when the name is not a known Misc variable.
    bool setMisc(const std::string& name, std::int32_t value);

    const std::vector<CreaturePoolEntry>& creaturePool() const { return pool_; }
    const std::vector<AvailabilityEntry>& availability() const { return availability_; }
    AvailabilityValue availabilityOf(AvailabilityKind kind, std::uint16_t player, std::uint32_t id) const {
        return data::availabilityOf(availability_, kind, player, id);
    }
    const std::vector<AllianceEntry>& alliances() const { return alliances_; }
    const std::vector<ResearchEntry>& researchOrder() const { return research_; }
    const std::vector<SacrificeRecipe>& sacrifices() const { return sacrifices_; }
    const std::vector<CreatureStatOverride>& creatureStatOverrides() const { return statOverrides_; }
    // CreatureStatLevels {stat, percent, level}: a stat at `level` is the base
    // times this percentage / 100 (100 when unset, and always at level 1).
    std::int32_t statLevelPercent(CreatureStat stat, int level) const {
        const auto it = statLevels_.find((static_cast<std::uint32_t>(stat) << 8) | static_cast<std::uint32_t>(level & 0xff));
        return level <= 1 || it == statLevels_.end() ? 100 : it->second;
    }

private:
    void apply(const std::vector<VariableRecord>& records, bool level);  // level: informational

    std::map<std::uint32_t, std::int32_t> misc_;
    std::vector<CreaturePoolEntry> pool_;
    std::vector<AvailabilityEntry> availability_;
    std::vector<AllianceEntry> alliances_;
    std::vector<ResearchEntry> research_;
    std::vector<SacrificeRecipe> sacrifices_;
    std::vector<CreatureStatOverride> statOverrides_;
    std::map<std::uint32_t, std::int32_t> statLevels_;  // stat << 8 | level -> percent
};

}  // namespace dk2::data
