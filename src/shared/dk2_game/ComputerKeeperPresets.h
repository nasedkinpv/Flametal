#pragma once
// The computer keeper's difficulty levels, as skirmish and multiplayer games
// set them (setAiLevel 0x4F8C60, tables 0x66DF18..0x66E3A2): the chosen
// level's preset replaces the level's Players.kld settings; campaign levels
// keep their own. Some maps swap certain levels for another (0x6A30A0).
// NATIVE POLICY: the preset's room order (the first 15 rooms with a runtime
// flag not yet traced to Rooms.kwd) is not used - the level's own stays; the
// preset fields our computer keeper does not read yet are left out.
#include "dk2_game/ComputerKeeper.h"
#include "dk2_game/Simulation.h"

#include <cstdint>
#include <string>

namespace dk2::game {

enum class AiLevel : std::uint8_t {
    Master, Conqueror, Psychotic, Stalwart, Greyman, Idiot, Guardian, ThickSkinned, Paranoid, Count
};

inline const char* aiLevelName(AiLevel l) {
    static const char* kNames[] = {"Master", "Conqueror", "Psychotic", "Stalwart", "Greyman",
                                   "Idiot", "Guardian", "ThickSkinned", "Paranoid"};
    return l < AiLevel::Count ? kNames[int(l)] : "?";
}

// The level some maps use instead of the chosen one (0x6A30A0).
inline AiLevel aiLevelForMap(const std::string& map, AiLevel chosen) {
    struct Swap { const char* map; AiLevel to; std::uint16_t levels; };  // levels: bit per AiLevel
    static constexpr Swap kSwaps[] = {
        {"Spiral", AiLevel::Conqueror, 0b000011001},      {"Pass", AiLevel::Conqueror, 0b000011001},
        {"Caverns", AiLevel::Psychotic, 0b011011011},     {"Clover", AiLevel::Psychotic, 0b011001011},
        {"Olympia", AiLevel::Master, 0b000000100},        {"OnSlaught", AiLevel::Master, 0b111111100},
        {"Siege", AiLevel::Master, 0b110100000},          {"Frosty's Castle", AiLevel::Master, 0b101010000},
        {"Frosty's Lair", AiLevel::Master, 0b000110000},  {"Frosty's Realm", AiLevel::Master, 0b001000000},
        {"Furnace", AiLevel::Master, 0b001000000},        {"No Mans Land", AiLevel::Master, 0b001010000},
    };
    for (const Swap& s : kSwaps)
        if (map == s.map && (s.levels >> int(chosen) & 1u)) return s.to;
    return chosen;
}

// `base` with the preset of `level` over it; the build area is the whole map.
inline ComputerKeeperSettings presetSettings(AiLevel level, ComputerKeeperSettings base, int width, int height) {
    struct Row {
        std::uint8_t speed, openness, defaultRoomSize, tilesBetweenRooms; bool nextToIdeal;
        std::uint8_t neutralRoomRange, trapDoorPercent; bool needAllRoomsToAttack, onlyAttackAttackers, neverAttack;
        std::uint8_t attackSkillLevel, attackSuperiority, attackTarget, attackStart, defenceSuperiority,
            retreatHealthPercent, maxImps, minCreaturesToAttack;
        std::uint16_t digGoldBelow;
        std::uint8_t attackCooldown, tilesPerImp, sightOfEvil, imprisonedAction;
    };
    static constexpr Row kRows[int(AiLevel::Count)] = {
        {1, 50, 25, 2, 0, 25, 99, 0, 0, 0, 8, 20, 2, 3, 125, 10, 20, 15, 9000, 90, 15, 2, 0},
        {1, 50, 16, 1, 0, 20, 70, 0, 0, 0, 5, 125, 0, 3, 100, 10, 15, 10, 6000, 90, 25, 1, 2},
        {1, 50, 9, 0, 1, 40, 30, 0, 0, 0, 0, 0, 3, 2, 50, 10, 10, 5, 6000, 90, 35, 2, 1},
        {1, 20, 25, 1, 0, 25, 99, 0, 0, 0, 8, 100, 2, 0, 125, 20, 15, 15, 9000, 90, 15, 2, 0},
        {1, 20, 16, 1, 0, 20, 50, 0, 0, 0, 5, 100, 1, 1, 110, 20, 10, 15, 6000, 90, 20, 1, 2},
        {1, 20, 12, 1, 1, 15, 25, 0, 1, 0, 2, 100, 3, 2, 90, 20, 5, 15, 6000, 90, 25, 2, 1},
        {1, 15, 25, 1, 0, 15, 99, 0, 1, 0, 0, 200, 2, 0, 150, 30, 12, 4, 9000, 90, 15, 2, 0},
        {1, 15, 16, 1, 1, 14, 50, 0, 1, 1, 0, 200, 1, 3, 150, 30, 8, 4, 6000, 90, 15, 1, 3},
        {1, 15, 12, 1, 1, 13, 25, 0, 1, 1, 0, 200, 3, 2, 150, 30, 4, 4, 6000, 90, 15, 1, 1},
    };
    if (level >= AiLevel::Count) return base;
    const Row& r = kRows[int(level)];
    ComputerKeeperSettings& s = base;
    s.speed = r.speed;
    s.openness = r.openness;
    s.defaultRoomSize = r.defaultRoomSize;
    s.tilesBetweenRooms = r.tilesBetweenRooms;
    s.nextToIdeal = r.nextToIdeal;
    s.neutralRoomRange = r.neutralRoomRange;
    s.trapDoorPercent = r.trapDoorPercent;
    s.needAllRoomsToAttack = r.needAllRoomsToAttack;
    s.onlyAttackAttackers = r.onlyAttackAttackers;
    s.neverAttack = r.neverAttack;
    s.attackSkillLevel = r.attackSkillLevel;
    s.attackSuperiority = r.attackSuperiority;
    s.attackTarget = r.attackTarget;
    s.attackStart = r.attackStart;
    s.defenceSuperiority = r.defenceSuperiority;
    s.retreatHealthPercent = r.retreatHealthPercent;
    s.maxImps = r.maxImps;
    s.minCreaturesToAttack = r.minCreaturesToAttack;
    s.digGoldBelow = r.digGoldBelow;
    s.attackCooldown = r.attackCooldown;
    s.tilesPerImp = r.tilesPerImp;
    s.sightOfEvil = r.sightOfEvil;
    s.imprisonedAction = r.imprisonedAction;
    static constexpr std::uint8_t kBreaches[int(AiLevel::Count)] = {2, 1, 1, 2, 1, 1, 1, 1, 1};  // BreachAtXPoints (setAiLevel 0x4F8C60)
    s.breachPoints = kBreaches[int(level)];
    s.researchMoveOdds = std::uint8_t(int(level) / 3);  // 0 / 1 / 2 by tier (setAiLevel 0x4F8C60) [the tiers' order inferred]
    s.buildArea = {1, 1, std::uint16_t(std::max(width - 1, 1)), std::uint16_t(std::max(height - 1, 1))};
    return s;
}

// A preset setting by its key (snake_case of the field), for mods; false for an unknown key.
inline bool setAiField(ComputerKeeperSettings& s, const std::string& key, std::int32_t v) {
    const auto u8 = [&](std::uint8_t& f) { f = std::uint8_t(std::clamp(v, 0, 255)); return true; };
    if (key == "speed") return u8(s.speed);
    if (key == "openness") return u8(s.openness);
    if (key == "default_room_size") return u8(s.defaultRoomSize);
    if (key == "tiles_between_rooms") return u8(s.tilesBetweenRooms);
    if (key == "neutral_room_range") return u8(s.neutralRoomRange);
    if (key == "neutral_room_range_from_claimed") return u8(s.neutralRoomRangeFromClaimed);
    if (key == "trap_door_percent") return u8(s.trapDoorPercent);
    if (key == "attack_skill_level") return u8(s.attackSkillLevel);
    if (key == "attack_superiority") return u8(s.attackSuperiority);
    if (key == "attack_target") return u8(s.attackTarget);
    if (key == "attack_start") return u8(s.attackStart);
    if (key == "defence_superiority") return u8(s.defenceSuperiority);
    if (key == "retreat_health_percent") return u8(s.retreatHealthPercent);
    if (key == "max_imps") return u8(s.maxImps);
    if (key == "min_creatures_to_attack") return u8(s.minCreaturesToAttack);
    if (key == "attack_cooldown") return u8(s.attackCooldown);
    if (key == "tiles_per_imp") return u8(s.tilesPerImp);
    if (key == "sight_of_evil") return u8(s.sightOfEvil);
    if (key == "imprisoned_action") return u8(s.imprisonedAction);
    if (key == "breach_points") return u8(s.breachPoints);
    if (key == "dig_gold_below") { s.digGoldBelow = std::uint16_t(std::clamp(v, 0, 65535)); return true; }
    if (key == "next_to_ideal") { s.nextToIdeal = v != 0; return true; }
    if (key == "need_all_rooms_to_attack") { s.needAllRoomsToAttack = v != 0; return true; }
    if (key == "only_attack_attackers") { s.onlyAttackAttackers = v != 0; return true; }
    if (key == "never_attack") { s.neverAttack = v != 0; return true; }
    return false;
}

// The preset of `level` with the mods' [ai.<Level>] / [ai."*"] keys applied
// (those for every keeper; then those for `player`, when given).
inline ComputerKeeperSettings moddedPreset(AiLevel level, const ComputerKeeperSettings& base, int width, int height,
                                           const std::vector<GameOverrides::AiOverride>& mods, PlayerId player = 0) {
    ComputerKeeperSettings s = presetSettings(level, base, width, height);
    for (const GameOverrides::AiOverride& o : mods)
        if ((o.level == "*" || o.level == aiLevelName(level)) && o.player == 0) setAiField(s, o.key, o.value);
    for (const GameOverrides::AiOverride& o : mods)
        if ((o.level == "*" || o.level == aiLevelName(level)) && o.player != 0 && o.player == player) setAiField(s, o.key, o.value);
    return s;
}

}  // namespace dk2::game
