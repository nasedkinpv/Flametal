#pragma once
// Creature numbers the systems use, from a Creatures.kwd record, scaled to a
// creature's level and adjusted by the level and by mods.
//
// One registry row per field (kStatFields) ties together the record offset
// it is read from, the CreatureStatLevels stat that scales it per level and
// the key mods use to change it, so a new field is one member plus one row.
//
// Sources: record layout as OpenKeeper's KwdFile reads it; level scaling:
// CreatureStatLevels variables {stat, percent, level} (the original's level
// tables, used as base * percent / 100 at 0x494d00); ModifyCreatureStats
// {creature, stat, value} replaces a base value (e.g. Level16 zeroes heroes'
// hearing distance).
#include "dk2_data/Definitions.h"
#include "dk2_data/Variables.h"

#include <array>
#include <cstdint>
#include <string>
#include <algorithm>
#include <unordered_map>
#include <vector>

namespace dk2::game {

struct CreatureStats {
    // Every scalar is an int32 so the registry can address them uniformly.
    std::int32_t height = 0;          // world units (4096 = one tile)
    std::int32_t speed = 0;           // world units per second, walking
    std::int32_t runSpeed = 0;
    std::int32_t hp = 0;
    std::int32_t fear = 0, threat = 0;
    std::int32_t pay = 0;
    std::int32_t maxGoldHeld = 0;
    std::int32_t meleeDamage = 0;
    std::int32_t slapDamage = 0;
    std::int32_t timeAwake = 0;       // seconds awake before sleeping (32767 = never sleeps)
    std::int32_t timeSleep = 0;       // seconds of sleep
    std::int32_t hungerSeconds = 0;   // between meals (32767 = never hungry)
    std::int32_t hungerFill = 0;      // chickens per meal
    std::int32_t strength = 0;        // what a creature adds to its keeper's strength (raw 0xF4C -> def +0x787, 0x4BCB20)
    std::int32_t hpFromChicken = 0;   // health per chicken eaten
    // Anger per second while the complaint lasts (one original turn adds /4);
    // slap and in-hand are one-off amounts; unhappy above this percentage.
    std::int32_t angerNoLair = 0, angerNoFood = 0, angerNoPay = 0, angerNoWork = 0, angerSlap = 0, angerInHand = 0;
    std::int32_t unhappyPercent = 50;
    std::int32_t lairObject = 0;      // Objects.kwd id of its bed, 0: needs no lair
    // Effects.kwd ids (0xf36, 0xf3e, 0xf40; checked against the bank's names):
    // coming through a portal, slapped, dying.
    std::uint16_t entranceEffect = 0, slapEffect = 0, deathEffect = 0;
    // Stun length, seconds x 4096 (0xed0 [inf: by its values, 0 Imp .. 4
    // Knight; the loader's +0x74c, 0x493b5d]).
    std::int32_t stunX4096 = 0;
    // Melee (DKII-DX.exe loader 0x492320: recharge kept in turns = seconds x 4;
    // sight rounded to whole tiles); range in 1/4096 tile units.
    std::int32_t meleeRange = 0;
    std::int32_t width = 0;           // its body's width, world units (+0xEA0): half is its steering radius
    std::int32_t sizeClass = 1;       // 1 Imp .. 5 Bile Demon (+0xEA8): the lighter yields more when two meet
    std::int32_t meleeRechargeTurns = 0;
    std::int32_t sightTiles = 0;
    std::int32_t hearTiles = 0;    // how far it hears along walkable ground (0xECC, rounded as sight; stat 30)
    std::int32_t fightStyle = 0;      // 0 non-fighter, 1 blitzer, 2 blocker, 3 flanker, 4 support
    std::uint32_t flags = 0;          // 0x1 casts no spells, 0x8000 leaves a body, 0x40000 never afraid
    std::int32_t turnRate = 2048;     // 0xF20: 2048ths of a turn a second it can turn (Imp 4096 .. Bile Demon 682)
    std::uint8_t jobClass = 0;
    bool heroPortal = false;          // raw 0x1545 bit 0x8 (stats +0x68A): comes through a Hero Portal (0x4DC064)        // 0xF02: 0 Troll-like, 1 casters, 2 fighters, 3 workers (what it tells under torture)
    std::int32_t ownLandRegen = 0;    // 0xeea: health per second on its keeper's land (0x488930)
    // NATIVE, for mods (no record holds these). Its aura: what it does to its keeper's other
    // creatures within `auraTiles` of it, while it is up and free (systems/Auras.cpp).
    std::int32_t auraTiles = 0;        // reach, tiles (0: none)
    std::int32_t auraHeal = 0;         // health a second
    std::int32_t auraAnger = 0;        // a second: above 0 onto the anger a night in the lair clears, below 0 off every anger
    std::int32_t auraWorkPercent = 0;  // their work in rooms and the workers' goes this much faster
    // NATIVE, for mods. Its lair: the Rooms.kwd id of the room kind it makes its home in (0: the Lair, as every
    // creature of the original) - a dragon's bed on the gold of a Treasury (systems/Creatures.cpp lairRoomOf).
    std::int32_t lairRoom = 0;
    // Its hoard: the gold it wants its keeper to hold (0: none). Short of it, angrier by up to hoardAnger a
    // second (all of it with none); past it calmer, as much off every anger at twice the hoard (updateMood).
    std::int32_t hoardGold = 0, hoardAnger = 0;
    // How it is drawn (native_game): its colour multiplied by 0xRRGGBB, its size in percent.
    std::int32_t lookTint = 0xFFFFFF, lookScalePercent = 100;
    // The light it carries (0xD94, a Light: x, y, z offset, radius, flags, RGB), made with it (0x4873F6): the
    // Imp's and Dwarf's lanterns, the Firefly's glow. Units of 4096 a tile.
    std::int32_t lightColor = 0;   // 0xRRGGBB (0: none)
    std::int32_t lightRadius = 0;  // its reach
    std::int32_t lightHeight = 0;  // above it
    std::int32_t lightStrengthPercent = 100;  // NATIVE, for mods: its strength (the original's 0x80)
    std::int32_t lightFlags = 0;   // 0x2 flicker, 0x4 pulse, 0x80 the keeper's colour, 0x800 / 0x1000 / 0x2000 a full red / green / blue added
    // Experience and work, per second (one original turn adds /4).
    std::int32_t expForNextLevel = 0;      // 0xf00
    std::int32_t expPerSecond = 0;         // 0xf04
    std::int32_t trainingExpPerSecond = 0; // 0xf06
    std::int32_t researchPerSecond = 0;    // 0xf08
    std::int32_t manufacturePerSecond = 0; // 0xf0a
    std::int32_t manaFromPrayer = 0;       // 0xf18, per second in a temple
    // Defeat (systems/Defeated.cpp): a body's worth to a graveyard, torture.
    std::int32_t decomposeValue = 0;       // 0xf22
    std::int32_t tortureSecondsToConvert = 0;  // 0xef4 (1/4096 s)
    std::int32_t tortureHealthPerSecond = 0;   // 0x107f, signed
    std::int32_t tortureMoodPerSecond = 0;     // 0x1081, signed
    // Jobs it likes (0xe14: 3 x {u32 job, u16 mood, u16 mana, u8 chance, 3 bytes}),
    // job values as OpenKeeper's Creature.JobType: 3 research, 4 train, 5 manufacture, ...
    // `mood` (the entry's second field; Mistress and Salamander 10 for training, Monk 20 for prayer) is
    // loaded by the original and never read (runtime entries at data+0x628: only +4 chance and +5 job
    // have readers). NATIVE POLICY: Policy::jobMoodScale gives it a use, for mods.
    struct Job { std::int32_t type = 0, chance = 0, mood = 0; };
    Job happyJobs[3];
    // What it does when unhappy (0xe38, 2 entries) and when angry (0xe50, 3),
    // same layout; picked by chance every 5 s while its mood lasts (0x4782c0, 0x4784c0).
    Job unhappyJobs[2], angryJobs[3];
    // Jobs it will not take when set down in their room (0xe74: 2 x u32; the
    // type's refusal list, 0x494056 / 0x494480): a Warlock no manufacturing,
    // a Goblin no research. Mod keys hate_job1 / hate_job2.
    std::int32_t hateJobs[2] = {0, 0};
    bool hates(std::int32_t job) const { return job != 0 && (hateJobs[0] == job || hateJobs[1] == job); }
    // Its spells (0xDC4: 3 x 0x18 bytes; spell +0x16, level +0x17, cast delay
    // +0x10 in 1/4096 s), each usable from its level on (0x45CB00).
    struct Spell { std::int32_t spell = 0, minLevel = 0, delayX4096 = 0; };
    Spell spells[3];

    // Portal attraction: two requirements, type then two u16 of which the
    // original uses the low bytes: Room = room id + least tiles of all such
    // rooms (0: any), Gold/Mana = amount (second << 8 | first); Creature never
    // stops an arrival.
    enum class AttractionType : std::uint32_t { None = 0, Room = 1, Gold = 2, Mana = 3, Creature = 4 };
    struct Attraction {
        AttractionType type = AttractionType::None;
        std::uint16_t room = 0, minTiles = 0;
        std::uint32_t amount = 0;
    };
    Attraction attraction[2];

    static CreatureStats from(const data::Definition& d);  // level 1, as stored
};

// A field anyone can address by key.
struct StatField {
    const char* key;                     // mod/config name
    std::int32_t CreatureStats::*member;
    int levelStat;                       // data::CreatureStat scaling it per level, -1 none
};
const std::vector<StatField>& statFields();
const StatField* findStatField(const std::string& key);
// "Gold" or "Mana" (any case) in a mod's attraction list: that kind, wanting an amount; else None.
CreatureStats::AttractionType attractionAmount(const std::string& name);

// A change made by a mod or config file: creature name ("*" every creature),
// field key, new base value.
// A job table entry by key ("happy_job1_type", "angry_job2_chance", ...); false for other keys.
bool setJobField(CreatureStats& s, const std::string& key, std::int32_t value);
// Spell slot keys: "spell<N>" (a CreatureSpells.kwd id), "spell<N>_level" (the level it comes at), N from 1.
bool setSpellField(CreatureStats& s, const std::string& key, std::int32_t value);

struct StatOverride {
    std::string creature;
    std::string key;
    std::int32_t value = 0;
    std::string ref;  // a name instead of a number (spell1 = "Ice Blast": a CreatureSpells.kwd name)
    StatOverride(std::string c, std::string k, std::int32_t v, std::string r = {})
        : creature(std::move(c)), key(std::move(k)), value(v), ref(std::move(r)) {}
};

// Stats of every creature at every level (1..10), built once per level.
class CreatureStatsTable {
public:
    static constexpr int kMaxLevel = 10;
    void build(const data::GameDefinitions& defs, const data::Variables& variables,
               const std::vector<StatOverride>& overrides, std::vector<std::string>* unknownKeys = nullptr);
    bool has(std::uint16_t definition) const { return definition < byDefinition_.size() && byDefinition_[definition].present; }
    const CreatureStats& of(std::uint16_t definition, int level) const {  // asked thousands of times a tick: inline
        static const CreatureStats none;
        if (definition >= byDefinition_.size() || !byDefinition_[definition].present) return none;
        return byDefinition_[definition].at[std::size_t(std::clamp(level, 1, kMaxLevel) - 1)];
    }

private:
    // By definition id (small: a few dozen), straight indexing - asked thousands of times a tick.
    struct Levels { bool present = false; std::array<CreatureStats, kMaxLevel> at; };
    std::vector<Levels> byDefinition_;
};

}  // namespace dk2::game
