// Balance for one level, from named variables (global, then the level's own,
// then mod overrides). Names: dk2_data/VariableTypes.h. Rates applied per
// original turn are the file value / 4, like the original importer (signed
// division at 0x51CB80): the original logic runs 4 turns per second.
//
// The dig/claim/treasury sources were established by the old native scene
// against the 1.70 assets and executable (research notes 2603, 2695,
// 2703, 2757, 2788) and agree with the variable names.
#include "dk2_game/Simulation.h"

#include <cstdlib>

namespace dk2::game {

const std::vector<PolicyField>& policyFields() {
    static const std::vector<PolicyField> fields = {
        {"meal_seconds", &Policy::mealSeconds},
        {"answer_struck_seconds", &Policy::answerStruckSeconds},
        {"pay_attempts", &Policy::payAttempts},
        {"transition_seconds", &Policy::transitionSeconds},
        {"shot_hit_radius_x4096", &Policy::shotHitRadiusX4096},
        {"shot_range_extra_tiles", &Policy::shotRangeExtraTiles},
        {"tunnel_rock_cost", &Policy::tunnelRockCost},
        {"hero_replan_ticks", &Policy::heroReplanTicks},
        {"job_session_seconds", &Policy::jobSessionSeconds},
        {"job_mood_scale", &Policy::jobMoodScale},
        {"wake_workers_on_order", &Policy::wakeWorkersOnOrder},
        {"workers_rescue_first", &Policy::workersRescueFirst},
        {"possess_chickens", &Policy::possessChickens},
        {"fix_web_speed", &Policy::fixWebSpeed},
        {"fix_area_damage", &Policy::fixAreaDamage},
        {"fix_backstab_angle", &Policy::fixBackstabAngle},
        {"fix_manufacture_slot", &Policy::fixManufactureSlot},
        {"fix_vampire_crypt", &Policy::fixVampireCrypt},
        {"allies_share_sight", &Policy::alliesShareSight},
        {"walk_brake_percent", &Policy::walkBrakePercent},
    };
    return fields;
}

// Values in the records' own units (x4096 fixed point where the field is).
bool setShotField(ShotRule& r, const std::string& key, std::int32_t v) {
    const auto u8 = [&](std::uint8_t& f) { f = std::uint8_t(std::clamp(v, 0, 255)); return true; };
    const auto u16 = [&](std::uint16_t& f) { f = std::uint16_t(std::clamp(v, 0, 65535)); return true; };
    if (key == "data1") { r.data1 = v; return true; }
    if (key == "data2") { r.data2 = v; return true; }
    if (key == "speed_x4096") { r.speedX4096 = v; return true; }
    if (key == "flags") { r.flags = std::uint32_t(v); return true; }
    if (key == "target") return u8(r.target);
    if (key == "area") return u8(r.area);
    if (key == "process") return u8(r.process);
    if (key == "death_shot") return u8(r.deathShot);
    if (key == "fly_effect") return u16(r.flyEffect);
    if (key == "create_effect") return u16(r.createEffect);
    if (key == "hit_effect") return u16(r.hitEffect);
    return false;
}

bool setCreatureSpellField(CreatureSpellRule& r, const std::string& key, std::int32_t v) {
    if (key == "data1") { r.data1 = v; return true; }
    if (key == "data2") { r.data2 = v; return true; }
    if (key == "range_x4096") { r.rangeX4096 = v; return true; }
    if (key == "recharge_x4096") { r.rechargeX4096 = v; return true; }
    if (key == "flags") { r.flags = std::uint32_t(v); return true; }
    if (key == "shot") { r.shot = std::uint8_t(std::clamp(v, 0, 255)); return true; }
    return false;
}

Balance resolveBalance(const data::GameDefinitions& defs, const data::Variables& variables) {
    using data::Misc;
    Balance b;
    b.variables = variables;
    const data::Variables& v = b.variables;
    if (const data::Definition* imp = defs.creatures().findByName("Imp")) b.workerCreature = imp->id;
    b.workPeriodTicks = kTicksPerTurn;
    b.claimPerWork = v.misc(Misc::CLAIM_TILE_HEALTH, 0) / 4;            // 825 -> 206
    b.reinforcePerWork = v.misc(Misc::REINFORCE_WALL_HEALTH, 0) / 4;    // 50 -> 12
    b.repairWallPerWork = v.misc(Misc::REPAIR_WALL_HEALTH, 0) / 4;      // 22 -> 5
    b.attackFloorPerWork = v.misc(Misc::ATTACK_TILE_HEALTH, 0) / 4;     // -140 -> -35
    b.digGoldPerWork = -v.misc(Misc::MINE_GOLD_HEALTH, 0) / 4;          // -300 -> 75
    b.digRockPerWork = -v.misc(Misc::DIG_ROCK_HEALTH, 0) / 4;           // -5000 -> 1250
    b.digOwnedWallPerWork = -v.misc(Misc::DIG_OWN_WALL_HEALTH, 0) / 4;  // -130 -> 32
    b.convertRoomPerWork = -v.misc(Misc::CONVERT_ROOM_HEALTH, 0) / 4;                 // -4000 -> 1000
    b.digEnemyWallPerWork = std::max(-v.misc(Misc::DIG_ENEMY_WALL_HEALTH, 0) / 4, 1);  // -8 -> 2
    b.convertNeutralRoomPerWork = -v.misc(Misc::CONVERT_NEUTRAL_ROOM_HEALTH, 0) / 4;  // -20000 -> 5000
    b.treasuryPerTile = v.misc(Misc::MAX_GOLD_PER_TREASURY_TILE, 0);    // 3000

    b.entranceSeconds = v.misc(Misc::ENTRANCE_GENERATION_SPEED_SECONDS, 25);
    b.creaturesPerFirstPortal = v.misc(Misc::CREATURES_SUPPORTED_BY_FIRST_PORTAL, 15);
    b.creaturesPerExtraPortal = v.misc(Misc::CREATURES_SUPPORTED_PER_ADDITIONAL_PORTAL, 5);
    b.firstPayDaySeconds = v.misc(Misc::TIME_BEFORE_FIRST_PAY_DAY_SECONDS, 600);
    b.payDaySeconds = v.misc(Misc::PAY_DAY_FREQUENCY_SECONDS, 600);
    b.lairHealPerSecond = v.misc(Misc::MODIFY_HEALTH_OF_CREATURE_IN_LAIR_PER_SECOND, 100);
    b.sleepBelowHealthPercent = v.misc(Misc::CREATURE_SLEEPS_WHEN_BELOW_PERCENT_HEALTH, 50);
    b.payRetrySeconds = v.misc(Misc::DELAY_BEFORE_PAY_REEVALUATION_SECONDS, 4);
    b.lairAngerPerSecond = v.misc(Misc::MODIFY_ANGER_OF_CREATURE_IN_LAIR_PER_SECOND, -550);
    b.handCapacity = v.misc(Misc::MAX_NUMBER_OF_THINGS_IN_HAND, 64);
    b.slapWorkPercent = v.misc(Misc::INCREASED_WORK_RATE_PECENTAGE_FROM_SLAPPING, 50);
    b.slapWorkSeconds = v.misc(Misc::INCREASED_WORK_RATE_DURATION_FROM_SLAPPING_SECONDS, 60);
    b.firstChickenSeconds = v.misc(Misc::CHICKEN_GENERATION_TIME_PER_HATCHERY, 16);
    b.heartGoldPerTile = v.misc(Misc::MAX_GOLD_PER_DUNGEON_HEART_TILE, 1000);
    b.roomSellPercent = v.misc(Misc::ROOM_SELL_VALUE_PERCENTAGE_OF_COST, 50);
    const auto room = [&](const char* name) -> std::uint16_t {
        const data::Definition* d = defs.rooms().findByName(name);
        return d ? d->id : 0;
    };
    for (const data::Definition& d : defs.rooms().all()) b.roomBehaviour[d.id] = originalRoomBehaviour(d.id);
    b.treasuryRoom = room("Treasury");
    b.heartRoom = room("Dungeon Heart");
    b.lairRoom = room("Lair");
    if (const data::Definition* d = defs.terrain().findByName("Hero Lair")) b.heroLairTerrain = std::uint8_t(d->id);
    b.hatcheryRoom = room("Hatchery");
    b.portalRoom = room("Portal");
    b.heroPortalRoom = room("Hero Portal");
    b.trainingRoom = room("Training Room");
    b.libraryRoom = room("Library");
    b.prisonRoom = room("Prison");
    b.tortureRoom = room("Torture Chamber");
    b.graveyardRoom = room("Graveyard");
    const auto roomCreature = [&](std::uint16_t id) -> std::uint16_t {  // Rooms.kwd 0x396
        const data::Definition* d = defs.rooms().find(id);
        return d && d->raw.size() > 0x396 ? d->raw[0x396] : 0;
    };
    b.prisonCreature = roomCreature(b.prisonRoom);
    b.graveyardCreature = roomCreature(b.graveyardRoom);
    b.trainingMaxLevel = v.misc(Misc::TRAINING_ROOM_MAX_EXPERIENCE_LEVEL, 4);
    b.trainingGoldPerSecond = v.misc(Misc::MODIFY_PLAYER_GOLD_WHILE_TRAINING_PER_SECOND, -5);
    b.workerExpPerSecond = v.misc(Misc::IMP_EXPERIENCE_GAIN_PER_SECOND, 20);
    b.workerIdleSeconds = v.misc(Misc::IMP_IDLE_DELAY_BEFORE_REEVALUATION_SECONDS, 5);
    b.minimumJobSeconds = v.misc(Misc::MINIMUM_JOB_DURATION_SECONDS, 15);
    b.dyingSeconds = v.misc(Misc::CREATURE_DYING_STATE_DURATION_SECONDS, 60);
    b.heartHealth = v.misc(Misc::DUNGEON_HEART_OBJECT_HEALTH, 100000);
    b.templeRoom = room("Temple");
    b.casinoRoom = room("Casino");
    b.guardRoom = room("Guard Room");
    b.combatPitRoom = room("Combat Pit");
    b.prayerAngerPerSecond = v.misc(Misc::MODIFY_CREATURE_ANGER_WHILE_PRAYING_PER_SECOND, -275);
    b.prayerHealthPerSecond = v.misc(Misc::MODIFY_CREATURE_HEALTH_WHILE_PRAYING_PER_SECOND, 33);
    b.gambleGoldPerSecond = v.misc(Misc::GAMBLING_MODIFY_CREATURE_MONEY_SMILES_PER_SECOND, 1);
    b.gambleCostPerSecond = std::abs(v.misc(Misc::GAMBLING_MODIFY_CREATURE_MONEY_MONEY_PER_SECOND, -8));
    b.gambleAngerPerSecond = v.misc(Misc::GAMBLING_MODIFY_CREATURE_ANGER_SMILES_PER_SECOND, -2000);
    b.jackpotChance = v.misc(Misc::GAMBLING_CREATURE_JACKPOT_CHANCE_SMILES_PER_SECOND, 5000);
    b.jackpotBasic = v.misc(Misc::GAMBLING_JACKPOT_BASIC_AMOUNT, 1000);
    b.jackpotPaySeconds = v.misc(Misc::GAMBLING_JACKPOT_PAY_TIME_LIMIT, 240);
    b.jackpotMissedAngerPercent = v.misc(Misc::GAMBLING_JACKPOT_PAY_TIME_LIMIT_MISSED_ANGER_PERCENTAGE_MODIFIER, 100);
    b.riggedAngerPerSecond = v.misc(Misc::GAMBLING_MODIFY_CREATURE_ANGER_MONEY_PER_SECOND, 100);
    b.riggedJackpotChance = v.misc(Misc::GAMBLING_CREATURE_JACKPOT_CHANCE_MONEY_PER_SECOND, 20000);
    b.guardReportTiles = v.misc(Misc::GUARD_ROOM_REPORTING_DISTANCE_TILES, 7);
    b.pitMaxLevel = v.misc(Misc::COMBAT_PIT_MAX_EXPERIENCE_LEVEL, 8);
    b.pitDamagePercent = v.misc(Misc::PIT_PERCENTAGE_DAMAGE_TAKEN_OF_NORMAL_COMBAT, 20);
    b.pitVictorAnger = v.misc(Misc::MODIFY_ANGER_OF_COMBAT_PIT_VICTOR, -16400);
    b.heartRegenPerSecond = v.misc(Misc::DUNGEON_HEART_HEALTH_REGENERATION_PER_SECOND, 25);
    b.heartAlarmTiles = v.misc(Misc::DUNGEON_HEART_REPORTING_DISTANCE_TILES, 4);
    b.heartGatherTiles = v.misc(Misc::DUNGEON_HEART_CREATURE_GATHERING_DISTANCE_TILES, 7);
    b.bodySeconds = v.misc(Misc::DEAD_BODY_DIES_AFTER_SECONDS, 60);
    b.vampireDecompose = v.misc(Misc::DECOMPOSE_VALUE_NEEDED_FOR_VAMPIRE, 1000);
    b.prisonHealthPerSecond = v.misc(Misc::PRISON_MODIFY_CREATURE_HEALTH_PER_SECOND, -3);
    b.jailBreakPercent = v.misc(Misc::OVERCROWDING_JAIL_BREAK_PERCENTAGE_PER_EXTRA_CREATURE, 50);
    b.tortureDeathPercent = v.misc(Misc::TORTURE_CHANCE_OF_DYING_WHEN_CONVERTED, 0);
    b.maxMana = v.misc(Misc::MAXIMUM_MANA_THRESHOLD, 200000);
    b.maxManaGainPerSecond = v.misc(Misc::MAXIMUM_MANA_GAIN_PER_SECOND, 500);
    b.heartManaPerSecond = v.misc(Misc::DUNGEON_HEART_MANA_GENERATION_INCREASE_PER_SECOND, 30);
    b.minimumImps = v.misc(Misc::MINIMUM_IMP_THRESHOLD, 4);
    b.freeImpSeconds = v.misc(Misc::TIME_BEFORE_FREE_IMP_GENERATED_SECONDS, 5);
    b.callToArmsFightTiles = v.misc(Misc::CALL_TO_ARMS_FIGHT_DISTANCE_TILES, 5);
    b.upgradedCallToArmsPercent = v.misc(Misc::UPGRADED_CALL_TO_ARMS_COST_PERCENTAGE, 70);
    b.workshopRoom = room("Work Shop");
    const auto id = [](const data::DefinitionBank& bank, const char* name) {
        const auto* definition = bank.findByName(name);
        return definition ? definition->id : kNoDefinition;
    };
    const auto& objects = defs.objects();
    b.ids.gold = id(objects, "Gold");
    b.ids.egg = id(objects, "Egg");
    b.ids.heroLevelSelector = id(objects, "MPD Level Indicator");
    b.ids.heartObject = id(objects, "Dungeon Heart");
    b.ids.graveyardCrypt = id(objects, "Graveyard Crypt");
    b.ids.rat = id(objects, "Rat");
    b.ids.cryptRoom = room("Crypt");
    b.ids.cryptDancer = id(objects, "Crypt Dancer");
    b.ids.bat = id(objects, "Bat");
    b.ids.piranha = id(objects, "Piranha");
    b.ids.destructor = id(objects, "Destructor");
    b.ids.heartObstacle = id(objects, "Dungeon Heart Obstacle");
    b.ids.portalGem = id(objects, "Portal Gem");
    b.ids.stoneKnight = id(defs.creatures(), "Stone Knight");
    b.ids.darkAngel = id(defs.creatures(), "Dark Angel ");  // original name has a trailing space
    if (b.ids.darkAngel == kNoDefinition) b.ids.darkAngel = id(defs.creatures(), "Dark Angel");
    b.ids.woodenBridge = room("Wooden Bridge");
    const auto& traps = defs.bank(data::DefinitionKind::Traps);
    b.ids.guardPostTrap = id(traps, "Guard Post");
    b.ids.spareDoorTrap = id(traps, "Spare Door 1");
    b.ids.jackInTheBoxTrap = id(traps, "Jack In The Box");
    if (const data::Definition* d = defs.bank(data::DefinitionKind::Doors).findByName("Magic Door")) b.magicDoor = d->id;
    if (const data::Definition* d = defs.bank(data::DefinitionKind::Traps).findByName("Magic Door")) b.magicDoorTrap = d->id;
    b.manufactureLossPerSecond = v.misc(Misc::MANUFACTURE_POINT_LOSS_WHILE_NO_WORKERS_PER_SECOND, 1);
    for (const data::Definition& d : defs.bank(data::DefinitionKind::Doors).all())
        if (const DoorRule r = DoorRule::from(d); r.id != 0) b.doors[r.id] = r;
    for (const data::Definition& d : defs.bank(data::DefinitionKind::Traps).all())
        if (const TrapRule r = TrapRule::from(d); r.id != 0) b.traps[r.id] = r;
    for (const data::Definition& d : defs.bank(data::DefinitionKind::Shots).all())
        if (const ShotRule r = ShotRule::from(d); r.id != 0) b.shots[r.id] = r;
    for (const data::Definition& d : defs.bank(data::DefinitionKind::CreatureSpells).all())
        if (const CreatureSpellRule r = CreatureSpellRule::from(d); r.id != 0) b.creatureSpells[r.id] = r;
    for (const data::Definition& d : defs.bank(data::DefinitionKind::KeeperSpells).all()) {
        const KeeperSpellRule r = KeeperSpellRule::from(d);
        if (r.id != 0) b.spells[r.id] = r;
    }
    if (const data::Definition* chicken = defs.objects().findByName("Chicken")) b.chickenObject = chicken->id;
    return b;
}

}  // namespace dk2::game
