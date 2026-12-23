#pragma once
// The computer keeper (DKII-DX.exe MyComputerPlayer, tick 0x500C20): its
// settings as a level's Players.kld record holds them (205 bytes; unpacked
// by init 0x4F8750; file offsets below) and the state it keeps between
// turns. The behaviour is systems/ComputerKeeper.cpp.
#include "dk2_data/Definitions.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace dk2::game {

struct ComputerKeeperSettings {
    bool enabled = false;                 // +0x04 isAI (keepers only)
    std::uint8_t speed = 1;               // +0x09 actions per turn
    std::uint8_t openness = 20;           // +0x0A most % of open ring around a new room site
    std::uint8_t defaultRoomSize = 9;     // +0x1D tiles (a square of its root)
    std::uint8_t tilesBetweenRooms = 0;   // +0x1E
    bool nextToIdeal = false;             // +0x1F (Bf6: start from a random room, as the original reads it)
    std::array<std::uint8_t, 15> roomList{};  // +0x23 build order, Rooms.kwd ids
    std::uint8_t neutralRoomRange = 10;   // +0x22 NeutralRoomRangeFromHeart: tiles from its heart to claim a neutral room
    std::uint8_t neutralRoomRangeFromClaimed = 0;  // +0x33 NeutralRoomRangeFromClaimedArea: tiles from its land
    std::uint8_t trapDoorPercent = 0;     // +0x41 trap and door use, a chance per turn
    bool needAllRoomsToAttack = false;    // +0x4A
    bool onlyAttackAttackers = false;     // +0x52
    bool neverAttack = false;             // +0x56
    std::uint8_t attackSkillLevel = 1;    // +0x5A level its fighters need
    std::uint8_t attackSuperiority = 100; // +0x5B % : enemy strength x this <= ours
    std::uint8_t attackTarget = 0;        // +0x5C first attack's target: 0 a heart, 1 a random room, 2 the least, 3 the most defended room
    std::uint8_t attackStart = 0;         // +0x5D first attack's start: 0 its room farthest from its heart, 1 random, 2 heart, 3 nearest the target
    std::uint8_t defenceSuperiority = 100;  // +0x6A % of the intruders' threat it answers with
    std::uint8_t retreatHealthPercent = 20; // +0x6D fighters below this go to a lair
    std::uint8_t maxImps = 4;             // +0x81
    std::uint8_t minCreaturesToAttack = 3;  // +0x83
    std::uint16_t digGoldBelow = 1000;    // +0x8E dig for gold while its gold is below
    std::uint8_t attackCooldown = 0;      // +0x90 turns x 4 between attacks
    std::uint8_t tilesPerImp = 30;        // +0x98 dungeon tiles per imp
    std::array<std::uint16_t, 4> buildArea{};  // +0x9A x1, y1, x2, y2
    std::uint8_t sightOfEvil = 0;         // +0x88 (flags2 20-21): 1 now and then anywhere, 2 often on enemy land
    std::uint8_t imprisonedAction = 0;    // +0xA5 (flags2 28-29): what enemy prisoners are for, 0 torture, 1 temple, 2 pit [inf]
    // Its Call To Arms (0x4FEFC0): down after +0x34 turns, or with fewer than +0x0B of its own fighters,
    // or fewer than +0x64 enemies (+1 an enemy heart) within +0x65 tiles of it.
    std::uint8_t breachPoints = 1;        // +0x5E BreachAtXPoints: tunnels made ready at a keeper's edge before it breaks in
    std::uint8_t researchMoveOdds = 0;    // +0xA2 ProbabilityOfMovingCreatureForResearch: 0 always .. 3 never
    std::uint16_t removeCallToArmsAfter = 240;
    std::uint8_t removeCallToArmsOwn = 0, removeCallToArmsEnemies = 0, removeCallToArmsRange = 0;

    static ComputerKeeperSettings from(const std::vector<std::uint8_t>& raw) {
        ComputerKeeperSettings s;
        if (raw.size() < 0xA8) return s;
        const std::uint8_t* p = raw.data();
        s.enabled = data::le32(p + 0x04) != 0;
        s.speed = std::max<std::uint8_t>(p[0x09], 1);
        s.openness = p[0x0A];
        s.defaultRoomSize = std::max<std::uint8_t>(p[0x1D], 1);
        s.tilesBetweenRooms = p[0x1E];
        s.nextToIdeal = p[0x1F] != 0;
        s.neutralRoomRange = p[0x22];
        s.neutralRoomRangeFromClaimed = p[0x33];
        for (int i = 0; i < 15; ++i) s.roomList[i] = p[0x23 + i];
        s.trapDoorPercent = p[0x41];
        s.needAllRoomsToAttack = data::le32(p + 0x4A) != 0;
        s.onlyAttackAttackers = data::le32(p + 0x52) != 0;
        s.neverAttack = data::le32(p + 0x56) != 0;
        s.attackSkillLevel = p[0x5A];
        s.attackSuperiority = p[0x5B];
        s.attackTarget = p[0x5C];
        s.attackStart = p[0x5D];
        s.defenceSuperiority = p[0x6A];
        s.retreatHealthPercent = p[0x6D];
        s.maxImps = p[0x81];
        s.minCreaturesToAttack = p[0x83];
        s.digGoldBelow = data::le16(p + 0x8E);
        s.attackCooldown = p[0x90];
        s.tilesPerImp = std::max<std::uint8_t>(p[0x98], 1);
        for (int i = 0; i < 4; ++i) s.buildArea[i] = data::le16(p + 0x9A + 2 * i);
        s.sightOfEvil = p[0x88];
        s.imprisonedAction = p[0xA5];
        s.removeCallToArmsAfter = data::le16(p + 0x34);
        s.breachPoints = std::uint8_t(std::clamp<int>(p[0x5E], 0, 8));
        s.researchMoveOdds = std::uint8_t(p[0xA2] & 3);
        s.removeCallToArmsOwn = p[0x0B];
        s.removeCallToArmsEnemies = p[0x64];
        s.removeCallToArmsRange = p[0x65];
        return s;
    }
};

// What a computer keeper does, and how much it wants each thing - the same
// for every computer keeper; game.toml changes it (KeeperFX's processes and
// checks as a model, the original's behaviour as the default):
//   [ai_checks.<name>]     on = 0/1, every = N   things it looks after each
//                          turn (or every N turns), in this order;
//   [ai_processes.<name>]  weight = W            what it may start when it
//                          has nothing on: the highest weight that can go
//                          ahead now does (0: never). The defaults keep the
//                          original's order: attack, capture, gold, build;
//   [ai_needs.<name>]      weight = W            what makes a room more urgent
//                          than its place in the build order: beds (a bed
//                          short per creature), treasury (stores 80% full),
//                          food (a Hatchery tile short per two creatures) -
//                          W points per tile short (0: the order alone).
struct AiProfile {
    struct Check { std::string name; bool on = true; std::int32_t every = 1; };
    struct Process { std::string name; std::int32_t weight = 0; };
    std::vector<Check> checks;
    std::vector<Process> processes, needs;
    std::int32_t need(const char* name) const {
        for (const Process& n : needs) if (n.name == name) return n.weight;
        return 0;
    }

    static AiProfile original() {
        AiProfile p;
        for (const char* n : {"untag_gold", "retreat", "defend", "create_imps", "train", "traps_and_doors", "prisoners",
                              "creature_moves", "research_moves", "sight_of_evil", "end_call_to_arms"})
            p.checks.push_back({n});
        p.processes = {{"attack", 400}, {"capture", 300}, {"gold", 200}, {"build", 100}};
        p.needs = {{"beds", 20}, {"treasury", 15}, {"food", 10}};  // NATIVE POLICY: the order is worth 100 - 5 a place
        return p;
    }
    // One game.toml key; false for an unknown table, name or key.
    bool set(const std::string& table, const std::string& name, const std::string& key, std::int32_t v) {
        if (table == "ai_checks")
            for (Check& c : checks)
                if (c.name == name) {
                    if (key == "on") { c.on = v != 0; return true; }
                    if (key == "every") { c.every = std::max(v, 1); return true; }
                    return false;
                }
        if (table == "ai_needs")
            for (Process& n : needs)
                if (n.name == name && key == "weight") { n.weight = std::max(v, 0); return true; }
        if (table == "ai_processes")
            for (Process& p : processes)
                if (p.name == name && key == "weight") { p.weight = std::max(v, 0); return true; }
        return false;
    }
};

struct ComputerKeeper {
    // The task machine (tick 0x500C20, flags bits 22-29).
    enum class Task : std::uint8_t {
        Choose,     // 0: attack, next room or gold
        FindSite,   // 1: 0x4FCE70 / findRoomSite 0x5012A0
        DigRoom,    // 2: 0x4FD030
        PlaceRoom,  // 3: 0x4FD2B0
        GoldDig,    // 6: 0x4FD750
        Tunnel,     // 7: 0x4FDC50
        Attack,     // tunnel open: send the fighters
    };
    ComputerKeeperSettings settings;
    bool on = false;
    Task task = Task::Choose, next = Task::Choose;
    std::uint64_t taskSince = 0;          // tick; a task older than 1680 ticks is dropped
    std::uint16_t room = 0;               // Rooms.kwd id being built
    std::int32_t seed = -1;               // tile of the room a new site grows from
    std::uint8_t direction = 0, triedDirections = 0, reseeds = 0;
    std::uint16_t skipRoom = 0;           // the last room given up (for tools)
    // NATIVE POLICY: each room given up waits its own minute (the original
    // keeps one; three rooms with no site took turns failing all game).
    std::array<std::uint64_t, 64> retryAt{};  // by Rooms.kwd id: tick it may be tried again
    bool waiting(std::uint16_t room, std::uint64_t now) const { return room < retryAt.size() && now < retryAt[room]; }
    void putOff(std::uint16_t room, std::uint64_t until) {
        skipRoom = room;
        if (room < retryAt.size()) retryAt[room] = until;
    }
    std::int32_t x0 = 0, y0 = 0, x1 = -1, y1 = -1;  // the room's rectangle
    std::vector<std::int32_t> corridor;   // tiles linking it to the seed room
    std::int32_t from = -1, to = -1;      // tunnel ends
    std::int32_t goldAt = -1;             // a gold deposit's centre tile
    std::uint8_t enemy = 0;               // the keeper being attacked
    std::uint64_t attackAfter = 0;        // tick: cooldown
    std::uint64_t callToArmsUntil = 0;    // tick its attack's banner comes down
    std::uint64_t untagGoldAt = 0;        // tick its gold tags come off (0: none pending)
    bool allRoomsBuilt = false;
    std::uint8_t attackedBy = 0;          // last keeper whose creatures came in
    std::uint8_t attackedOnce = 0;        // by player id bit: its first attack's rules spent (FirstAttackFlag)
    // Breach points (MyEnemyBreache, CK +0x9F; 0x4FDC50): per enemy the tunnels still to make ready
    // (0xFF: not counted yet) and those made ready, stopped a tile short of its land.
    struct Breach { std::uint8_t enemy = 0; std::int32_t head = -1, to = -1; };
    std::array<std::uint8_t, 8> breachesLeft{0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};
    std::vector<Breach> breaches;
    std::string why;  // what it last set out to do and why (for tools and the interface)
    // Its character, drawn from the game's seed on its first turn (NATIVE
    // POLICY): four computers on one map built the same dungeon. A few
    // neighbouring rooms of its build order swapped, each room kind a tile
    // wider or narrower, deeper or shallower, and which of the rooms people
    // put it next to it favours.
    bool styled = false;
    std::array<std::int8_t, 64> wider{}, deeper{};
    std::array<std::uint8_t, 64> nearPick{};
    // Why its last look at attacking said no (for tools and the interface).
    enum class Hold : std::uint8_t { None, Never, Cooldown, Banner, Rooms, Few, Levels, Stronger, NoWay } hold = Hold::None;
};

}  // namespace dk2::game
