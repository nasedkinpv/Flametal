#include "dk2_data/Variables.h"

namespace dk2::data {

void Variables::load(const std::vector<VariableRecord>& global, const std::vector<VariableRecord>& level) {
    *this = Variables{};
    apply(global, false);
    apply(level, true);
}

void Variables::apply(const std::vector<VariableRecord>& records, bool) {
    // Level records override global ones with the same key; others add.
    for (const VariableRecord& r : records) {
        switch (static_cast<VariableKind>(r.w[0])) {
        case VariableKind::CreaturePool: {
            const CreaturePoolEntry e{r.w[1], r.w[2], r.w[3]};
            bool replaced = false;
            for (CreaturePoolEntry& p : pool_)
                if (p.creature == e.creature && p.player == e.player) { p = e; replaced = true; }
            if (!replaced) pool_.push_back(e);
            break;
        }
        case VariableKind::Availability: {
            const AvailabilityEntry e{static_cast<AvailabilityKind>(r.w[1] & 0xFFFFu),
                                      static_cast<std::uint16_t>(r.w[1] >> 16), r.w[2],
                                      static_cast<AvailabilityValue>(r.w[3])};
            bool replaced = false;
            for (AvailabilityEntry& a : availability_)
                if (a.kind == e.kind && a.player == e.player && a.id == e.id) { a = e; replaced = true; }
            if (!replaced) availability_.push_back(e);
            break;
        }
        case VariableKind::PlayerAlliance:
            alliances_.push_back({r.w[1], r.w[2]});
            break;
        case VariableKind::ModifyCreatureStats:
            statOverrides_.push_back({r.w[1], static_cast<CreatureStat>(r.w[2]), static_cast<std::int32_t>(r.w[3])});
            break;
        case VariableKind::CreatureStatLevels:  // {stat, percent, level}
            statLevels_[(r.w[1] << 8) | (r.w[3] & 0xffu)] = static_cast<std::int32_t>(r.w[2]);
            break;
        case VariableKind::ResearchOrder: {  // same entry again: new cost, keeps its place
            const ResearchEntry e{r.w[1], r.w[2], r.w[3]};
            bool replaced = false;
            for (ResearchEntry& x : research_)
                if (x.type == e.type && x.id == e.id) { x = e; replaced = true; }
            if (!replaced) research_.push_back(e);
            break;
        }
        case VariableKind::Sacrifice: {  // w1 = k1,id1,k2,id2; w2 = k3,id3,reward,speech; w3 = value
            SacrificeRecipe x;
            const std::uint8_t a[8] = {std::uint8_t(r.w[1]), std::uint8_t(r.w[1] >> 8), std::uint8_t(r.w[1] >> 16), std::uint8_t(r.w[1] >> 24),
                                       std::uint8_t(r.w[2]), std::uint8_t(r.w[2] >> 8), std::uint8_t(r.w[2] >> 16), std::uint8_t(r.w[2] >> 24)};
            for (int i = 0; i < 3; ++i)
                if (a[2 * i] != 0) { x.kinds[x.count] = a[2 * i]; x.ids[x.count] = a[2 * i + 1]; ++x.count; }
            x.reward = a[6];
            x.speech = a[7];
            x.value = static_cast<std::int32_t>(r.w[3]);
            if (x.count > 0) sacrifices_.push_back(x);
            break;
        }
        case VariableKind::CreatureFirstPerson:
            break;  // parsed when the systems that use them are ported
        default:
            misc_[r.w[0]] = static_cast<std::int32_t>(r.w[1]);
            break;
        }
    }
}

std::optional<std::int32_t> Variables::misc(Misc id) const {
    const auto it = misc_.find(static_cast<std::uint32_t>(id));
    if (it == misc_.end()) return std::nullopt;
    return it->second;
}

bool Variables::setMisc(const std::string& name, std::int32_t value) {
    for (const MiscName& m : kMiscNames) {
        if (name == m.name) {
            misc_[m.id] = value;
            return true;
        }
    }
    return false;
}

}  // namespace dk2::data
