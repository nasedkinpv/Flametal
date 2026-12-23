#include "dk2_game/CreatureStats.h"

#include <algorithm>

namespace dk2::game {

using data::CreatureStat;

CreatureStats CreatureStats::from(const data::Definition& d) {
    const std::uint8_t* r = d.raw.data();
    const auto u16 = [&](std::size_t o) { return static_cast<std::int32_t>(data::le16(r + o)); };
    const auto s16 = [&](std::size_t o) { return static_cast<std::int32_t>(static_cast<std::int16_t>(data::le16(r + o))); };
    const auto s32 = [&](std::size_t o) { return data::les32(r + o); };
    CreatureStats s;
    s.width = s32(0xea0);
    s.height = s32(0xea4);
    s.sizeClass = std::clamp<std::int32_t>(s32(0xea8) >> 12, 1, 5);  // fixed point: Imp 0x1000 .. Bile Demon 0x5000 (0x4923DE)
    s.speed = s32(0xeb4);
    s.runSpeed = s32(0xeb8);
    s.hungerSeconds = std::max(0, s32(0xebc) / 4096);  // fixed 1/4096 seconds
    s.timeAwake = s32(0xec0);
    s.timeSleep = s32(0xec4);
    s.sightTiles = (s32(0xec8) + 0x800) >> 12;
    s.hearTiles = (s32(0xecc) + 0x800) >> 12;
    s.meleeRange = s32(0xeec);
    s.meleeRechargeTurns = static_cast<std::int32_t>((static_cast<std::int64_t>(s32(0xef8)) * 4) >> 12);
    s.flags = data::le32(r + 0xefc);
    s.lightHeight = s32(0xd9c);
    s.lightRadius = s32(0xda0);
    s.lightFlags = s32(0xda4);
    s.lightColor = std::int32_t(r[0xda8]) << 16 | std::int32_t(r[0xda9]) << 8 | r[0xdaa];
    s.fightStyle = r[0xf03];
    s.jobClass = r[0xf02];
    s.heroPortal = d.raw.size() > 0x1545 && (r[0x1545] & 0x8) != 0;
    s.turnRate = std::max<std::int32_t>(u16(0xf20), 1);
    s.hp = u16(0xf0c);
    s.hpFromChicken = u16(0xf0e);
    s.fear = u16(0xf10);
    s.threat = u16(0xf12);
    s.meleeDamage = u16(0xf14);
    s.slapDamage = u16(0xf16);
    s.pay = u16(0xf1c);
    s.maxGoldHeld = u16(0xf1e);
    s.angerNoLair = s16(0xf28);
    s.angerNoFood = s16(0xf2a);
    s.angerNoPay = s16(0xf2c);
    s.angerNoWork = s16(0xf2e);
    s.angerSlap = s16(0xf30);
    s.angerInHand = s16(0xf32);
    s.hungerFill = r[0xf4e];
    s.strength = r[0xf4c];
    s.expForNextLevel = u16(0xf00);
    s.expPerSecond = u16(0xf04);
    s.trainingExpPerSecond = u16(0xf06);
    s.researchPerSecond = u16(0xf08);
    s.manufacturePerSecond = u16(0xf0a);
    s.manaFromPrayer = s16(0xf18);
    s.decomposeValue = u16(0xf22);
    s.tortureSecondsToConvert = s32(0xef4) / 4096;
    s.tortureHealthPerSecond = s16(0x107f);
    s.tortureMoodPerSecond = s16(0x1081);
    for (int j = 0; j < 3; ++j) s.happyJobs[j] = {static_cast<std::int32_t>(data::le32(r + 0xe14 + 12 * j)), r[0xe14 + 12 * j + 8], s16(0xe14 + 12 * j + 4)};
    for (int j = 0; j < 2; ++j) s.unhappyJobs[j] = {static_cast<std::int32_t>(data::le32(r + 0xe38 + 12 * j)), r[0xe38 + 12 * j + 8]};
    for (int j = 0; j < 2; ++j) s.hateJobs[j] = static_cast<std::int32_t>(data::le32(r + 0xe74 + 4 * j));
    for (int j = 0; j < 3; ++j) s.angryJobs[j] = {static_cast<std::int32_t>(data::le32(r + 0xe50 + 12 * j)), r[0xe50 + 12 * j + 8]};
    s.unhappyPercent = r[0xf4f];
    s.lairObject = r[0xf52];
    s.entranceEffect = data::le16(r + 0xf36);
    s.slapEffect = data::le16(r + 0xf3e);
    s.deathEffect = data::le16(r + 0xf40);
    s.stunX4096 = s32(0xed0);
    s.ownLandRegen = u16(0xeea);
    for (int j = 0; j < 3; ++j)
        s.spells[j] = {r[0xdc4 + 0x18 * j + 0x16], r[0xdc4 + 0x18 * j + 0x17], s32(0xdc4 + 0x18 * j + 0x10)};
    for (int i = 0; i < 2; ++i) {  // 0xdac: {u32 type, u16 first, u16 second}
        Attraction& a = s.attraction[i];
        a.type = static_cast<AttractionType>(data::le32(r + 0xdac + 8 * i));
        const std::uint16_t first = r[0xdb0 + 8 * i], second = r[0xdb2 + 8 * i];
        if (a.type == AttractionType::Room) { a.room = first; a.minTiles = second; }
        if (a.type == AttractionType::Gold || a.type == AttractionType::Mana) a.amount = (second << 8) | first;
    }
    return s;
}

const std::vector<StatField>& statFields() {
    static const std::vector<StatField> fields = {
        {"height", &CreatureStats::height, int(CreatureStat::HEIGHT_TILES)},
        {"speed", &CreatureStats::speed, int(CreatureStat::SPEED_TILES_PER_SECOND)},
        {"run_speed", &CreatureStats::runSpeed, int(CreatureStat::RUN_SPEED_TILES_PER_SECOND)},
        {"hp", &CreatureStats::hp, int(CreatureStat::HEALTH)},
        {"fear", &CreatureStats::fear, int(CreatureStat::FEAR)},
        {"threat", &CreatureStats::threat, int(CreatureStat::THREAT)},
        {"pay", &CreatureStats::pay, int(CreatureStat::PAY)},
        {"max_gold_held", &CreatureStats::maxGoldHeld, int(CreatureStat::MAX_GOLD_HELD)},
        {"melee_damage", &CreatureStats::meleeDamage, int(CreatureStat::MELEE_DAMAGE)},
        {"melee_recharge_turns", &CreatureStats::meleeRechargeTurns, int(CreatureStat::MELEE_RECHARGE_TIME_SECONDS)},
        {"melee_range", &CreatureStats::meleeRange, -1},
        {"slap_damage", &CreatureStats::slapDamage, -1},
        {"time_awake", &CreatureStats::timeAwake, -1},
        {"time_sleep", &CreatureStats::timeSleep, -1},
        {"hunger_seconds", &CreatureStats::hungerSeconds, -1},
        {"hunger_fill", &CreatureStats::hungerFill, int(CreatureStat::HUNGER_FILL_CHICKENS)},
        {"hp_from_chicken", &CreatureStats::hpFromChicken, -1},
        {"anger_no_lair", &CreatureStats::angerNoLair, -1},
        {"anger_no_food", &CreatureStats::angerNoFood, -1},
        {"anger_no_pay", &CreatureStats::angerNoPay, -1},
        {"anger_no_work", &CreatureStats::angerNoWork, -1},
        {"anger_slap", &CreatureStats::angerSlap, -1},
        {"anger_in_hand", &CreatureStats::angerInHand, -1},
        {"unhappy_percent", &CreatureStats::unhappyPercent, -1},
        {"lair_object", &CreatureStats::lairObject, -1},  // an Objects.kwd id or name (lair_object = "Dragon Hoard")
        {"exp_for_next_level", &CreatureStats::expForNextLevel, int(CreatureStat::EXPERIENCE_POINTS_FOR_NEXT_LEVEL)},
        {"exp_per_second", &CreatureStats::expPerSecond, int(CreatureStat::EXPERIENCE_POINTS_PER_SECOND)},
        {"training_exp_per_second", &CreatureStats::trainingExpPerSecond, int(CreatureStat::EXPERIENCE_POINTS_FROM_TRAINING_PER_SECOND)},
        {"research_per_second", &CreatureStats::researchPerSecond, int(CreatureStat::RESEARCH_POINTS_PER_SECOND)},
        {"manufacture_per_second", &CreatureStats::manufacturePerSecond, int(CreatureStat::MANUFACTURE_POINTS_PER_SECOND)},
        {"mana_from_prayer", &CreatureStats::manaFromPrayer, int(CreatureStat::MANA_GENERATED_BY_PRAYER_PER_SECOND)},
        {"decompose_value", &CreatureStats::decomposeValue, int(CreatureStat::DECOMPOSE_VALUE)},
        {"torture_seconds_to_convert", &CreatureStats::tortureSecondsToConvert, int(CreatureStat::TORTURE_TIME_TO_CONVERT_SECONDS)},
        {"torture_health_per_second", &CreatureStats::tortureHealthPerSecond, -1},
        {"torture_mood_per_second", &CreatureStats::tortureMoodPerSecond, -1},
        {"sight_tiles", &CreatureStats::sightTiles, -1},
        {"hear_tiles", &CreatureStats::hearTiles, int(CreatureStat::DISTANCE_CAN_HEAR_TILES)},
        {"fight_style", &CreatureStats::fightStyle, -1},
        {"own_land_regen", &CreatureStats::ownLandRegen, int(CreatureStat::OWN_LAND_HEALTH_INCREASE_PER_SECOND)},
        {"aura_tiles", &CreatureStats::auraTiles, -1},
        {"aura_heal", &CreatureStats::auraHeal, -1},
        {"aura_anger", &CreatureStats::auraAnger, -1},
        {"aura_work_percent", &CreatureStats::auraWorkPercent, -1},
        {"lair_room", &CreatureStats::lairRoom, -1},  // a Rooms.kwd name (or id): lair_room = "Treasury"
        {"hoard_gold", &CreatureStats::hoardGold, -1},
        {"hoard_anger", &CreatureStats::hoardAnger, -1},
        {"tint", &CreatureStats::lookTint, -1},
        {"scale_percent", &CreatureStats::lookScalePercent, -1},
        {"light_color", &CreatureStats::lightColor, -1},
        {"light_radius", &CreatureStats::lightRadius, -1},
        {"light_height", &CreatureStats::lightHeight, -1},
        {"light_flags", &CreatureStats::lightFlags, -1},
        {"light_strength_percent", &CreatureStats::lightStrengthPercent, -1},
    };
    return fields;
}

// An attraction that is an amount, not a room: attraction = [["Treasury", 25], ["Gold", 20000]] (the original's
// record types 2 and 3, 0xdac; Portals.cpp attracted()).
CreatureStats::AttractionType attractionAmount(const std::string& name) {
    std::string lower;
    for (const char ch : name) lower += char(ch >= 'A' && ch <= 'Z' ? ch - 'A' + 'a' : ch);
    return lower == "gold" ? CreatureStats::AttractionType::Gold : lower == "mana" ? CreatureStats::AttractionType::Mana : CreatureStats::AttractionType::None;
}

const StatField* findStatField(const std::string& key) {
    for (const StatField& f : statFields())
        if (key == f.key) return &f;
    return nullptr;
}

// Job table keys: "<happy|unhappy|angry>_job<N>_<type|chance|mood>", N from 1.
bool setJobField(CreatureStats& s, const std::string& key, std::int32_t value) {
    if (key == "hate_job1" || key == "hate_job2") { s.hateJobs[key.back() - '1'] = value; return true; }
    struct Table { const char* name; CreatureStats::Job* jobs; int count; };
    const Table tables[] = {{"happy_job", s.happyJobs, 3}, {"unhappy_job", s.unhappyJobs, 2}, {"angry_job", s.angryJobs, 3}};
    for (const Table& t : tables) {
        const std::string prefix = t.name;
        if (key.rfind(prefix, 0) != 0 || key.size() < prefix.size() + 3) continue;
        const int n = key[prefix.size()] - '1';
        if (n < 0 || n >= t.count || key[prefix.size() + 1] != '_') return false;
        const std::string field = key.substr(prefix.size() + 2);
        if (field == "type") t.jobs[n].type = value;
        else if (field == "chance") t.jobs[n].chance = value;
        else if (field == "mood") t.jobs[n].mood = value;
        else return false;
        return true;
    }
    return false;
}

bool setSpellField(CreatureStats& s, const std::string& key, std::int32_t value) {
    if (key.size() < 6 || key.rfind("spell", 0) != 0) return false;
    const int n = key[5] - '1';
    if (n < 0 || n > 2) return false;
    const std::string rest = key.substr(6);
    if (rest.empty()) { s.spells[n].spell = value; return true; }
    if (rest == "_level") { s.spells[n].minLevel = value; return true; }
    return false;
}

void CreatureStatsTable::build(const data::GameDefinitions& defs, const data::Variables& variables,
                               const std::vector<StatOverride>& overrides, std::vector<std::string>* unknownKeys) {
    byDefinition_.clear();
    if (unknownKeys) {
        for (const StatOverride& o : overrides) {
            if (o.key.rfind("attraction", 0) == 0) {
                if (o.key.find("_room") != std::string::npos && !o.ref.empty() && defs.rooms().findByName(o.ref) == nullptr &&
                    attractionAmount(o.ref) == CreatureStats::AttractionType::None)
                    unknownKeys->push_back(o.creature + "." + o.key + "." + o.ref);
            } else if (o.key == "lair_room" && !o.ref.empty() && defs.rooms().findByName(o.ref) == nullptr) {
                unknownKeys->push_back(o.creature + "." + o.key + "." + o.ref);
            } else if (o.key == "lair_object" && !o.ref.empty() && defs.objects().findByName(o.ref) == nullptr) {
                unknownKeys->push_back(o.creature + "." + o.key + "." + o.ref);
            } else if (CreatureStats probe; findStatField(o.key) == nullptr && !setJobField(probe, o.key, 0) && !setSpellField(probe, o.key, 0)) {
                unknownKeys->push_back(o.key);
            }
        }
    }
    for (const data::Definition& d : defs.creatures().all()) {
        CreatureStats base = CreatureStats::from(d);
        for (const data::CreatureStatOverride& m : variables.creatureStatOverrides()) {  // the level's own changes
            if (m.creature != d.id) continue;
            for (const StatField& f : statFields())
                if (f.levelStat == static_cast<int>(m.stat)) base.*f.member = m.value;
        }
        for (const StatOverride& o : overrides) {  // mods and configs
            if (o.creature != "*" && o.creature != d.name) continue;
            if (o.key.rfind("attraction", 0) == 0 && o.key.size() > 11) {  // attraction1_room / _tiles (a mod's attraction = [...])
                CreatureStats::Attraction& a = base.attraction[o.key[10] == '2' ? 1 : 0];
                using T = CreatureStats::AttractionType;
                if (o.key.find("_tiles") != std::string::npos) {  // a room's least tiles, or the gold or mana wanted
                    if (a.type == T::Gold || a.type == T::Mana) a.amount = std::uint32_t(std::max(o.value, 0));
                    else a.minTiles = std::uint16_t(o.value);
                } else if (const data::Definition* room = o.ref.empty() ? nullptr : defs.rooms().findByName(o.ref)) {
                    a.type = CreatureStats::AttractionType::Room;
                    a.room = room->id;
                } else if (o.ref.empty()) {
                    a = {};  // none there
                } else if (const T kind = attractionAmount(o.ref); kind != T::None) {  // ["Gold", 20000]: the original's own kinds (0xdac)
                    a = {};
                    a.type = kind;
                } else {  // a room no mod in play has (its mod is off): a want that cannot be met, so it does not come (reported)
                    a.type = CreatureStats::AttractionType::Room;
                    a.room = 0xFFFF;
                }
            } else if (o.key == "lair_room" && !o.ref.empty()) {  // by name; "Lair" is every creature's own
                const data::Definition* room = defs.rooms().findByName(o.ref);
                base.lairRoom = room != nullptr ? room->id : 0;
            } else if (o.key == "lair_object" && !o.ref.empty()) {  // its bed by name: a mod's [new_objects.*] too
                if (const data::Definition* bed = defs.objects().findByName(o.ref)) base.lairObject = bed->id;
            } else if (const StatField* f = findStatField(o.key)) base.*f->member = o.value;
            else if (!setJobField(base, o.key, o.value)) {
                std::int32_t value = o.value;  // a spell by its name
                if (!o.ref.empty())
                    if (const data::Definition* sp = defs.bank(data::DefinitionKind::CreatureSpells).findByName(o.ref)) value = sp->id;
                setSpellField(base, o.key, value);
            }
        }
        if (byDefinition_.size() <= d.id) byDefinition_.resize(std::size_t(d.id) + 1);
        byDefinition_[d.id].present = true;
        auto& levels = byDefinition_[d.id].at;
        for (int level = 1; level <= kMaxLevel; ++level) {
            CreatureStats s = base;
            for (const StatField& f : statFields()) {
                if (f.levelStat < 0) continue;
                const std::int64_t pct = variables.statLevelPercent(static_cast<CreatureStat>(f.levelStat), level);
                s.*f.member = static_cast<std::int32_t>(static_cast<std::int64_t>(base.*f.member) * pct / 100);
            }
            levels[level - 1] = s;
        }
    }
}


}  // namespace dk2::game
