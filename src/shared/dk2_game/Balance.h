#pragma once

#include "dk2_game/Clock.h"
#include "dk2_game/ComputerKeeper.h"
#include "dk2_game/CreatureSpells.h"
#include "dk2_game/Defences.h"
#include "dk2_game/GameIds.h"
#include "dk2_game/RoomFurniture.h"
#include "dk2_game/Spells.h"
#include "dk2_game/Needs.h"
#include "dk2_game/UniqueCreatures.h"
#include "dk2_game/WorkerPriorities.h"
#include "dk2_data/Variables.h"

#include <cstdint>
#include <array>
#include <map>
#include <vector>

namespace dk2::game {

// Balance values the systems use, resolved once per level from definitions
// and level variables (see Balance.cpp for each source).
// Numbers the original data files do not hold: native policy, or values
// read from the executable/OpenKeeper. Mods change them by name in
// game.toml [policy] (keys: policyFields()).
struct Policy {
    std::int32_t mealSeconds = 2;           // eating one chicken
    std::int32_t payAttempts = 2;           // takes that find no gold before wages stay owed till the next pay day (0x472320)
    std::int32_t jobMoodScale = 0;          // 0: a happy job's own mood value is not used (the original never reads it); else that value x this comes off every anger each second at the job
    std::int32_t jobSessionSeconds = 0;     // 0: work goes on until a need, a mood or the work ends it (the original); else a session's length
    std::int32_t transitionSeconds = 5;     // GUI transitions scripts wait for
    // Native choices where the original is untraced or extended (each is
    // marked NATIVE POLICY where it is used):
    std::int32_t shotHitRadiusX4096 = 1024; // a flying shot hits within a quarter tile (0x4b5590 untraced)
    std::int32_t shotRangeExtraTiles = 1;   // a shot flies its spell's range plus this
    std::int32_t tunnelRockCost = 3;        // a hero digger's route: rock costs this, open ground 1
    std::int32_t heroReplanTicks = 12;      // a hero's plan failed: again after (state 4, 0x477850)
    std::int32_t possessChickens = 1;       // Possession takes the keeper's own chickens too (1 on, 0 off)
    std::int32_t answerStruckSeconds = 0;   // a fighter that sees and hears no enemy turns on one that hit it within this (0: the original, never)
    std::int32_t wakeWorkersOnOrder = 1;    // a dig tag or a blueprint wakes the keeper's idle workers (the original waits out their timers)
    std::int32_t workersRescueFirst = 1;    // workers take the unconscious and bodies before any other job (0: the original, after digging and claiming)
    std::int32_t fixWebSpeed = 1;           // 0: original unsigned speed calculation (0x48CAD0)
    std::int32_t fixAreaDamage = 1;         // 0: a type-2 area's damage carries on from victim to victim (0x4AC8B3)
    std::int32_t fixBackstabAngle = 1;      // 0: use the original's world angle instead of the target's facing
    std::int32_t fixManufactureSlot = 1;   // 0: read the threshold from physical slot zero (0x506B50)
    std::int32_t fixVampireCrypt = 1;      // 0: a vampire always rises from the graveyard's first crypt (0x4DD820's loop)
    std::int32_t alliesShareSight = 1;     // allies see what the other has explored (0: the original, nothing shared)
    // Of its velocity a walking creature sheds a turn when it must stop or turn on the spot (the original's
    // follow_path weight, 35: it glides on); above the original's, its walk's velocity also goes when it ends.
    std::int32_t walkBrakePercent = 75;
};
struct PolicyField { const char* key; std::int32_t Policy::*member; };
const std::vector<PolicyField>& policyFields();
// game.toml [shots.<Shots.kwd name>] / [creature_spells.<CreatureSpells.kwd
// name>] keys (Balance.cpp); false for an unknown key.
bool setShotField(ShotRule& r, const std::string& key, std::int32_t value);
bool setCreatureSpellField(CreatureSpellRule& r, const std::string& key, std::int32_t value);

struct Balance {
    GameplayIds ids;
    WorkerPriorities workerPriorities;
    AiProfile ai = AiProfile::original();  // what computer keepers do (ComputerKeeper.h)
    std::map<PlayerId, AiProfile> aiByPlayer;  // one keeper's own (a mod for one side: tuning, personalities)
    const AiProfile& aiOf(PlayerId p) const {
        const auto it = aiByPlayer.find(p);
        return it == aiByPlayer.end() ? ai : it->second;
    }
    std::vector<UniquePattern> uniques = originalUniquePatterns();  // + mods' [unique_creatures.*]
    std::vector<NeedRule> needs = originalNeeds();                  // in the pass's order; mods' [needs.*] change and add
    std::map<std::uint8_t, std::int32_t> terrainTint;  // by Terrain.kwd id: a mod's colour for it (0xRRGGBB); missing: as its art is
    std::map<std::uint16_t, RoomBehaviour> roomBehaviour;
    // The original room whose work a room does (a mod's room made with `works = true`: its base's -
    // a second Library is researched in); every other room its own. What recognises a room by its
    // kind (treasuryRoom, libraryRoom ...) asks this, not the room's id.
    std::array<std::uint16_t, 256> roomKind{};
    std::uint16_t kindOf(std::uint16_t room) const { return room < roomKind.size() && roomKind[room] != 0 ? roomKind[room] : room; }
    bool isRoom(std::uint16_t room, std::uint16_t kind) const { return room == kind || kindOf(room) == kind; }  // it, or one doing its work  // by Rooms.kwd id (RoomFurniture.h); missing: RoomBehaviour{}
    const RoomBehaviour& behaviourOf(std::uint16_t room) const {
        static const RoomBehaviour none;
        const auto it = roomBehaviour.find(room);
        return it == roomBehaviour.end() ? none : it->second;
    }
    std::uint32_t workPeriodTicks = kTicksPerTurn;
    std::int32_t claimPerWork = 0;         // tile health added per claim step
    std::int32_t reinforcePerWork = 0;     // REINFORCE_WALL_HEALTH / 4 per turn (0x497960)
    std::int32_t repairWallPerWork = 0;    // REPAIR_WALL_HEALTH / 4 per turn (0x497AC0)
    std::int32_t attackFloorPerWork = 0;   // ATTACK_TILE_HEALTH / 4 per turn (0x4977F0, negative)
    std::int32_t digGoldPerWork = 0;       // health removed per dig step: tiles holding gold
    std::int32_t digRockPerWork = 0;       //   neutral rock
    std::int32_t digOwnedWallPerWork = 0;  //   a player's own (reinforced) wall
    std::int32_t treasuryPerTile = 0;      // gold one Treasury tile stores
    std::int32_t convertRoomPerWork = 0;         // CONVERT_ROOM_HEALTH / 4 per turn off an enemy's room (0x497BF0)
    std::int32_t digEnemyWallPerWork = 0;        // DIG_ENEMY_WALL_HEALTH / 4 per turn (0x496E00)
    std::int32_t convertNeutralRoomPerWork = 0;  // room tile health removed when claiming a neutral room
    std::uint16_t workerCreature = 0;      // Creatures.kwd id that digs and claims (Imp)
    std::int32_t workerIdleSeconds = 5;    // IMP_IDLE_DELAY_BEFORE_REEVALUATION_SECONDS

    // Creature life (seconds are converted to ticks by the systems).
    std::int32_t entranceSeconds = 0;          // between portal arrivals
    std::int32_t creaturesPerFirstPortal = 0;
    std::int32_t creaturesPerExtraPortal = 0;
    std::int32_t portalCreatureLimit(int portals) const {
        return portals <= 0 ? 0 : creaturesPerFirstPortal + (portals - 1) * creaturesPerExtraPortal;
    }
    std::int32_t firstPayDaySeconds = 0;
    std::int32_t payDaySeconds = 0;
    std::int32_t lairHealPerSecond = 0;        // health added per second while sleeping in a lair
    std::int32_t sleepBelowHealthPercent = 0;
    std::int32_t firstChickenSeconds = 0;      // a new hatchery's first chicken
    std::int32_t payRetrySeconds = 0;          // between attempts to take owed wages
    std::int32_t lairAngerPerSecond = 0;       // anger change while sleeping in a lair (negative)
    std::uint16_t chickenObject = 0;           // Objects.kwd id of food

    // Economy: gold lives in storage rooms; the player's total is their sum.
    std::int32_t heartGoldPerTile = 0;         // a Dungeon Heart tile stores this much
    std::int32_t roomSellPercent = 0;          // of the cost, refunded when a room tile is sold
    bool everythingAvailable = false;            // sandbox: ignore the level's availability (rooms, spells)

    // Keeper hand.
    std::int32_t handCapacity = 0;             // MAX_NUMBER_OF_THINGS_IN_HAND
    std::int32_t slapWorkPercent = 0;          // INCREASED_WORK_RATE_PECENTAGE_FROM_SLAPPING
    std::int32_t slapWorkSeconds = 0;          // INCREASED_WORK_RATE_DURATION_FROM_SLAPPING_SECONDS

    // Rooms.kwd ids the systems refer to (0 when the bank lacks one).
    std::uint16_t treasuryRoom = 0, heartRoom = 0, lairRoom = 0, hatcheryRoom = 0, portalRoom = 0;
    std::uint16_t heroPortalRoom = 0;  // Rooms.kwd 25: brings heroes to its owner as a Portal brings creatures
    std::uint16_t trainingRoom = 0, libraryRoom = 0;
    std::uint16_t prisonRoom = 0, tortureRoom = 0, graveyardRoom = 0;
    std::uint16_t templeRoom = 0, casinoRoom = 0, guardRoom = 0, combatPitRoom = 0;
    std::uint8_t heroLairTerrain = 0;  // Terrain.kwd "Hero Lair" (35): My Pet Dungeon's toolbox
    // Temple, Casino, Guard Room, Combat Pit (systems/Work.cpp, systems/Temple.cpp).
    std::int32_t prayerAngerPerSecond = 0;     // MODIFY_CREATURE_ANGER_WHILE_PRAYING_PER_SECOND
    std::int32_t prayerHealthPerSecond = 0;    // MODIFY_CREATURE_HEALTH_WHILE_PRAYING_PER_SECOND
    std::int32_t gambleGoldPerSecond = 0;      // GAMBLING_MODIFY_CREATURE_MONEY_SMILES_PER_SECOND
    std::int32_t gambleCostPerSecond = 0;      // |GAMBLING_MODIFY_CREATURE_MONEY_MONEY_PER_SECOND|: the least a gambler holds
    std::int32_t gambleAngerPerSecond = 0;     // GAMBLING_MODIFY_CREATURE_ANGER_SMILES_PER_SECOND
    std::int32_t jackpotChance = 0;            // GAMBLING_CREATURE_JACKPOT_CHANCE_SMILES_PER_SECOND (1 in it)
    std::int32_t jackpotBasic = 0;             // GAMBLING_JACKPOT_BASIC_AMOUNT
    std::int32_t jackpotPaySeconds = 0;        // GAMBLING_JACKPOT_PAY_TIME_LIMIT
    std::int32_t jackpotMissedAngerPercent = 0;  // GAMBLING_JACKPOT_PAY_TIME_LIMIT_MISSED_ANGER_PERCENTAGE_MODIFIER
    // A rigged casino (its lever, CRoom +0x4A): the MONEY variants of the above.
    std::int32_t riggedAngerPerSecond = 0;     // GAMBLING_MODIFY_CREATURE_ANGER_MONEY_PER_SECOND
    std::int32_t riggedJackpotChance = 0;      // GAMBLING_CREATURE_JACKPOT_CHANCE_MONEY_PER_SECOND
    std::int32_t guardReportTiles = 0;         // GUARD_ROOM_REPORTING_DISTANCE_TILES
    std::int32_t pitMaxLevel = 0;              // COMBAT_PIT_MAX_EXPERIENCE_LEVEL
    std::int32_t pitDamagePercent = 0;         // PIT_PERCENTAGE_DAMAGE_TAKEN_OF_NORMAL_COMBAT
    std::int32_t pitVictorAnger = 0;           // MODIFY_ANGER_OF_COMBAT_PIT_VICTOR
    std::uint16_t prisonCreature = 0, graveyardCreature = 0;  // Rooms.kwd 0x396: skeleton, vampire

    // Defeat (systems/Defeated.cpp, DKII-DX.exe).
    std::int32_t dyingSeconds = 0;             // CREATURE_DYING_STATE_DURATION_SECONDS
    // The Dungeon Heart (systems/Heart.cpp).
    std::int32_t heartHealth = 0;              // DUNGEON_HEART_OBJECT_HEALTH
    std::int32_t heartRegenPerSecond = 0;      // DUNGEON_HEART_HEALTH_REGENERATION_PER_SECOND
    std::int32_t heartAlarmTiles = 0;          // DUNGEON_HEART_REPORTING_DISTANCE_TILES
    std::int32_t heartGatherTiles = 0;         // DUNGEON_HEART_CREATURE_GATHERING_DISTANCE_TILES
    std::int32_t bodySeconds = 0;              // DEAD_BODY_DIES_AFTER_SECONDS
    std::int32_t vampireDecompose = 0;         // DECOMPOSE_VALUE_NEEDED_FOR_VAMPIRE
    std::int32_t prisonHealthPerSecond = 0;    // PRISON_MODIFY_CREATURE_HEALTH_PER_SECOND
    std::int32_t jailBreakPercent = 0;         // OVERCROWDING_JAIL_BREAK_PERCENTAGE_PER_EXTRA_CREATURE
    std::int32_t tortureDeathPercent = 0;      // TORTURE_CHANCE_OF_DYING_WHEN_CONVERTED

    // Creature work.
    std::int32_t trainingMaxLevel = 0;         // TRAINING_ROOM_MAX_EXPERIENCE_LEVEL
    std::int32_t trainingGoldPerSecond = 0;    // MODIFY_PLAYER_GOLD_WHILE_TRAINING_PER_SECOND (negative)
    std::int32_t workerExpPerSecond = 0;       // IMP_EXPERIENCE_GAIN_PER_SECOND
    std::int32_t minimumJobSeconds = 0;        // MINIMUM_JOB_DURATION_SECONDS

    // Mana (systems/Mana.cpp, DKII-DX.exe 0x4c10e0) and keeper spells.
    std::int32_t maxMana = 0;                  // MAXIMUM_MANA_THRESHOLD
    std::int32_t maxManaGainPerSecond = 0;     // MAXIMUM_MANA_GAIN_PER_SECOND (+ tiles' maxManaGain)
    std::int32_t heartManaPerSecond = 0;       // DUNGEON_HEART_MANA_GENERATION_INCREASE_PER_SECOND
    std::int32_t minimumImps = 0;              // MINIMUM_IMP_THRESHOLD: Create Imp cost multiplier base; fewer, a free one
    std::int32_t freeImpSeconds = 5;           // TIME_BEFORE_FREE_IMP_GENERATED_SECONDS: between free imps
    std::int32_t callToArmsFightTiles = 0;     // CALL_TO_ARMS_FIGHT_DISTANCE_TILES
    std::int32_t upgradedCallToArmsPercent = 0;  // UPGRADED_CALL_TO_ARMS_COST_PERCENTAGE
    std::map<std::uint8_t, KeeperSpellRule> spells;  // by id, from KeeperSpells.kwd

    // Workshop, doors and traps (systems/Workshop.cpp, systems/Defences.cpp).
    std::uint16_t workshopRoom = 0;
    std::uint16_t magicDoor = 0, magicDoorTrap = 0;  // Doors.kwd / Traps.kwd "Magic Door": the door shoots as that trap
    std::int32_t manufactureLossPerSecond = 0;  // MANUFACTURE_POINT_LOSS_WHILE_NO_WORKERS_PER_SECOND
    std::map<std::uint8_t, DoorRule> doors;     // by Doors.kwd id
    std::map<std::uint8_t, TrapRule> traps;     // by Traps.kwd id
    std::map<std::uint8_t, ShotRule> shots;     // by Shots.kwd id
    std::map<std::uint8_t, CreatureSpellRule> creatureSpells;  // by CreatureSpells.kwd id

    Policy policy;
    data::Variables variables;  // global + level, with mod overrides applied
};

// Resolves Balance for a level from its variables (global, level, overrides).
Balance resolveBalance(const data::GameDefinitions& defs, const data::Variables& variables);

}  // namespace dk2::game
