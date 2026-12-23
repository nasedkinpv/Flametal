// Game-core regression runner. The registry preserves the historical check order.
//   game_core_check <game dir> [Level | --group <name>]
#include "Checks.h"

#include <string_view>

using namespace core_check;

namespace {

void summary(const data::GameDefinitions& defs, const data::LevelData& level, const game::World& w) {
    std::printf("%s: %dx%d, %zu players, %zu creatures, %zu objects, %zu traps, %zu doors, %zu rooms, "
                "%zu action points, %zu trigger records\n",
                level.name.c_str(), w.width, w.height, w.players.size(), w.creatures.size(), w.objects.size(),
                w.traps.size(), w.doors.size(), w.rooms.size(), w.actionPoints.size(), level.triggers.size());
    std::map<std::string, int> kinds;
    for (const game::Creature& c : w.creatures)
        ++kinds[defs.creatures().find(c.definition)->name + (c.hero ? " (hero)" : "")];
    for (const auto& [name, n] : kinds) std::printf("  %3d %s\n", n, name.c_str());
    for (const game::Room& r : w.rooms)
        std::printf("  room %-16s owner %u, %zu tiles\n", defs.rooms().find(r.definition)->name.c_str(), r.owner,
                    r.tiles.size());
    for (const game::Player& p : w.players)
        std::printf("  player %u %-12s gold %lld\n", p.id, p.name.c_str(), static_cast<long long>(p.gold));
}

}  // namespace

namespace {

struct Check { std::string_view group; int (*run)(Context&); };
constexpr Check kChecks[] = {
    {"data", checkDefinitions},
    {"movement", checkPathfinding},
    {"audio", checkMusicData},
    {"movement", checkDeterminism},
    {"economy", checkWorkerMining},
    {"scripts", checkLevelOneScript},
    {"creatures", checkUniqueArrivals},
    {"hand", checkHandGold},
    {"combat", checkHeroTunnel},
    {"combat", checkMelee},
    {"spells", checkMoveSpells},
    {"combat", checkFights},
    {"ai", checkComputerKeeper},
    {"ai", checkAiProfile},
    {"ai", checkFactions},
    {"creatures", checkPortalTiming},
    {"rooms", checkTempleCasinoPit},
    {"spells", checkAreaSpells},
    {"hand", checkSpecials},
    {"economy", checkGemSeam},
    {"combat", checkHeroTheft},
    {"movement", checkCommandReplay},
    {"data", checkRuleOverrides},
    {"data", checkModLookups},
    {"spells", checkPossession},
    {"defences", checkSecretDoor},
    {"defences", checkSpecialTraps},
    {"ai", checkComputerDuel},
    {"movement", checkFogVisibility},
    {"hand", checkKeeperHand},
    {"scripts", checkCampaignEarly},
    {"scripts", checkCampaignTutorial},
    {"economy", checkIdleWorkers},
    {"rooms", checkRoomData},
    {"scripts", checkCampaignLords},
    {"defences", checkGuardPost},
    {"spells", checkPossessedCast},
    {"scripts", checkCampaignWinChains},
    {"scripts", checkPrinces},
    {"scripts", checkTimeLimit},
    {"combat", checkEntombedEnemy},
    {"creatures", checkCreatureStats},
    {"economy", checkReinforcement},
    {"economy", checkWallWork},
    {"rooms", checkTortureWork},
    {"movement", checkFurniturePath},
    {"scripts", checkPetDungeon},
    {"hand", checkHeroToolbox},
    {"combat", checkAlcatrazPrison},
    {"defences", checkSentry},
    {"combat", checkHearing},
    {"creatures", checkLairBeds},
    {"defences", checkDoorMotion},
    {"combat", checkRescue},
    {"combat", checkInterrogation},
    {"economy", checkGoldSpill},
    {"hand", checkCreaturePickup},
    {"spells", checkHornedReaper},
    {"creatures", checkPatrol},
    {"imps", checkImpWar},
    {"imps", checkDwarfWork},
    {"imps", checkWorkerReservations},
    {"creatures", checkHeroPortal},
    {"movement", checkLava},
    {"heart", checkKeeperMessages},
    {"spells", checkShotAreas},
    {"movement", checkCrowd},
    {"defences", checkAttackTrap},
    {"rooms", checkRoomPieces},
    {"rooms", checkRoomSpark},
    {"rooms", checkLevelBooks},
    {"movement", checkRoomFurniturePath},
    {"movement", checkCreatureSeparation},
    {"economy", checkRoomCapture},
    {"spells", checkManaSpells},
    {"combat", checkDefeat},
    {"defences", checkWorkshop},
    {"rooms", checkCreatureWork},
    {"economy", checkBridge},
    {"economy", checkTreasury},
    {"economy", checkStateNotices},
    {"economy", checkWorkerTrace},
    {"creatures", checkCreatureLife},
    {"creatures", checkPayPiles},
    {"data", checkShippedLevels},
};

int usage(const char* exe) {
    std::fprintf(stderr, "usage: %s <game dir> [Level | --group <name>]\n", exe);
    std::fprintf(stderr, "groups: data, movement, audio, economy, scripts, creatures, hand, combat, spells, ai, rooms, defences, heart\n");
    return 2;
}

}  // namespace

int main(int argc, char** argv) {
    if (argc < 2 || argc > 4 || (argc == 4 && std::string_view(argv[2]) != "--group") ||
        (argc == 3 && std::string_view(argv[2]) == "--group")) return usage(argv[0]);
    const std::string_view group = argc == 4 ? std::string_view(argv[3]) : std::string_view();
    if (argc == 4 && std::none_of(std::begin(kChecks), std::end(kChecks), [&](const Check& c) { return c.group == group; }))
        return usage(argv[0]);

    Context ctx;
    ctx.game = argv[1];
    ctx.maps = ctx.game + "/Data/editor/maps";
    ctx.t0 = std::chrono::steady_clock::now();
    if (!ctx.defs.load(ctx.game + "/Data/editor", ctx.error)) { std::fprintf(stderr, "%s\n", ctx.error.c_str()); return 1; }
    ctx.t1 = std::chrono::steady_clock::now();

    if (argc == 3) {
        if (checkDefinitions(ctx) || checkPathfinding(ctx) || checkMusicData(ctx)) return 1;
        data::LevelData level;
        data::GameDefinitions levelDefs;
        game::World world;
        if (!level.load(ctx.maps, argv[2], ctx.error) || !level.definitions(ctx.maps, ctx.defs, levelDefs, ctx.error) ||
            !game::World::fromLevel(levelDefs, level, world, ctx.error)) {
            std::fprintf(stderr, "%s\n", ctx.error.c_str());
            return 1;
        }
        summary(levelDefs, level, world);
        return 0;
    }

    for (const Check& c : kChecks)
        if ((group.empty() || c.group == group) && c.run(ctx)) return 1;
    std::printf("game core check: ok\n");
    return 0;
}
