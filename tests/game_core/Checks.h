#pragma once

#include "dk2_data/Sound.h"
#include "dk2_data/DataFiles.h"
#include "dk2_data/Definitions.h"
#include "dk2_data/Level.h"
#include "dk2_game/ComputerKeeperPresets.h"
#include "dk2_game/RoomFurniture.h"
#include "dk2_game/Simulation.h"
#include "dk2_game/World.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstdio>
#include <filesystem>
#include <map>
#include <set>
#include <string>

#define CHECK_W(c) do { if (!(c)) { std::fprintf(stderr, "FAIL %s:%d %s\n", __FILE__, __LINE__, #c); std::exit(1); } } while (0)
#define CHECK(c) do { if (!(c)) { std::fprintf(stderr, "FAIL %s:%d %s\n", __FILE__, __LINE__, #c); return 1; } } while (0)

namespace core_check {
using namespace dk2;

struct Context {
    std::string game, maps;
    data::GameDefinitions defs;
    std::string error;
    std::chrono::steady_clock::time_point t0, t1;
};

int checkDefinitions(Context&);
int checkPathfinding(Context&);
int checkMusicData(Context&);
int checkDeterminism(Context&);
int checkWorkerMining(Context&);
int checkLevelOneScript(Context&);
int checkUniqueArrivals(Context&);
int checkHandGold(Context&);
int checkHeroTunnel(Context&);
int checkMelee(Context&);
int checkMoveSpells(Context&);
int checkFights(Context&);
int checkComputerKeeper(Context&);
int checkAiProfile(Context&);
int checkFactions(Context&);
int checkPortalTiming(Context&);
int checkTempleCasinoPit(Context&);
int checkAreaSpells(Context&);
int checkSpecials(Context&);
int checkGemSeam(Context&);
int checkHeroTheft(Context&);
int checkCommandReplay(Context&);
int checkRuleOverrides(Context&);
int checkModLookups(Context&);
int checkPossession(Context&);
int checkSecretDoor(Context&);
int checkSpecialTraps(Context&);
int checkComputerDuel(Context&);
int checkFogVisibility(Context&);
int checkKeeperHand(Context&);
int checkCampaignEarly(Context&);
int checkCampaignTutorial(Context&);
int checkIdleWorkers(Context&);
int checkRoomData(Context&);
int checkCampaignLords(Context&);
int checkGuardPost(Context&);
int checkPossessedCast(Context&);
int checkCampaignWinChains(Context&);
int checkPrinces(Context&);
int checkTimeLimit(Context&);
int checkEntombedEnemy(Context&);
int checkCreatureStats(Context&);
int checkReinforcement(Context&);
int checkWallWork(Context&);
int checkTortureWork(Context&);
int checkFurniturePath(Context&);
int checkPetDungeon(Context&);
int checkHeroToolbox(Context&);
int checkAlcatrazPrison(Context&);
int checkSentry(Context&);
int checkHearing(Context&);
int checkLairBeds(Context&);
int checkDoorMotion(Context&);
int checkRescue(Context&);
int checkInterrogation(Context&);
int checkGoldSpill(Context&);
int checkCreaturePickup(Context&);
int checkHornedReaper(Context&);
int checkPatrol(Context&);
int checkImpWar(Context&);
int checkDwarfWork(Context&);
int checkWorkerReservations(Context&);
int checkHeroPortal(Context&);
int checkLava(Context&);
int checkKeeperMessages(Context&);
int checkShotAreas(Context&);
int checkCrowd(Context&);
int checkAttackTrap(Context&);
int checkRoomPieces(Context&);
int checkRoomSpark(Context&);
int checkLevelBooks(Context&);
int checkRoomFurniturePath(Context&);
int checkCreatureSeparation(Context&);
int checkRoomCapture(Context&);
int checkManaSpells(Context&);
int checkDefeat(Context&);
int checkWorkshop(Context&);
int checkCreatureWork(Context&);
int checkBridge(Context&);
int checkTreasury(Context&);
int checkStateNotices(Context&);
int checkWorkerTrace(Context&);
int checkCreatureLife(Context&);
int checkPayPiles(Context&);
int checkShippedLevels(Context&);

}  // namespace core_check
