#include "Checks.h"

namespace core_check {

int checkKeeperMessages(Context& ctx) {
    [[maybe_unused]] auto& maps = ctx.maps;
    [[maybe_unused]] auto& defs = ctx.defs;
    [[maybe_unused]] auto& error = ctx.error;
    {
        data::LevelData level;
        game::World w;
        CHECK(level.load(maps, "Level1", error) && game::World::fromLevel(defs, level, w, error));
        w.localKeeper = 3;
        game::Simulation sim(defs, w, 8);
        const auto terrain = [&](const char* room) { return defs.terrain().findByName(room)->id; };
        w.tile(1, 1).terrain = terrain("Lair");
        w.tile(1, 1).owner = 3;  // a disconnected lot, exercises the restart rule
        w.tile(1, 2).terrain = terrain("Portal");
        w.tile(1, 2).owner = 3;
        w.rebuildRooms(defs);
        auto sys = sim.context();
        game::runHearts(sys);
        game::damageHeart(sys, 3, sim.balance().heartHealth, game::kGoodPlayer);
        game::runHearts(sys);
        CHECK(w.localHeartLost(3) && game::heartCollapseRunning(w));
        CHECK(w.tile(1, 1).owner == 3 && w.tile(1, 1).terrain == terrain("Lair"));
        CHECK(w.tile(1, 2).owner == game::kNeutralPlayer && w.tile(1, 2).terrain == terrain("Portal"));
        CHECK(std::any_of(w.objects.begin(), w.objects.end(), [&](const auto& o) { return o.definition == sim.balance().ids.heartObstacle; }));
        w.tick = 15 * game::kTicksPerSecond - 1;
        game::runHearts(sys);
        CHECK(w.tile(1, 1).terrain == terrain("Lair"));
        ++w.tick;
        game::runHearts(sys);
        CHECK(w.tile(1, 1).owner == 3 && w.tile(1, 1).terrain == terrain("Claimed Path"));
        for (int elapsed = 0; elapsed < 200 * game::kTicksPerSecond && game::heartCollapseRunning(w); ++elapsed) {
            ++w.tick;
            game::runHearts(sys);
        }
        CHECK(!game::heartCollapseRunning(w) && w.tile(1, 1).owner == game::kNeutralPlayer);
        CHECK(w.tile(1, 1).terrain == terrain("Dirt Path") && w.tile(1, 2).terrain == terrain("Portal"));
        CHECK(std::any_of(w.shots.begin(), w.shots.end(), [](const auto& shot) { return shot.shot == 63; }));
        std::printf("heart: local T0 obstacle and neutral portal, T+15 conversion, Destructor chain and restart\n");
    }
    {
        data::LevelData level;
        game::World w;
        CHECK(level.load(maps, "Level1", error) && game::World::fromLevel(defs, level, w, error));
        w.heroParties.clear();
        w.creatures.clear();
        w.objects.clear();
        w.scriptData = {};
        w.localKeeper = 3;
        for (int x = 12; x <= 14; ++x) {
            w.tile(x, 28).terrain = defs.terrain().findByName("Claimed Path")->id;
            w.tile(x, 28).owner = 3;
        }
        w.rebuildRooms(defs);
        game::Simulation sim(defs, w, 11);
        auto sys = sim.context();
        game::Creature& reaper = w.spawnCreature(27, 3, 10, 12, 28);
        game::initHealth(sys, reaper);
        reaper.job.kind = game::JobKind::Explore;
        auto& chicken = w.objects.emplace_back();
        chicken.id = w.newId();
        chicken.definition = sim.balance().chickenObject;
        chicken.position = reaper.position;
        bool stomping = false;
        for (int i = 0; !w.objects.empty() && i < 30 * game::kTicksPerSecond; ++i, ++w.tick) {
            game::runReaperStomps(sys);
            stomping |= reaper.job.kind == game::JobKind::StompChicken && reaper.job.nextWork != 0;
        }
        CHECK(stomping && w.objects.empty());
        CHECK(std::any_of(w.sounds.begin(), w.sounds.end(), [](const auto& cue) { return cue.event == 0x323; }));
        w.script.outcome = game::ScriptState::Outcome::Won;
        CHECK(!game::runReaperVictory(sys));  // normal win with no gem
        for (int x : {14, 13}) {
            auto& gem = w.objects.emplace_back();
            gem.id = w.newId();
            gem.definition = sim.balance().ids.portalGem;
            gem.position = game::World::tileCenter(x, 28);
        }
        const auto actor = reaper.id;
        bool walked = false, picked = false;
        for (int i = 0; i < 20 * game::kTicksPerSecond && !w.script.reaperVictoryDone; ++i) {
            sim.tick();
            if (const auto* r = w.reaperVictory()) {
                CHECK(r->id == actor);
                walked |= r->job.object == std::uint16_t(game::ReaperVictoryPhase::Walk);
                picked |= r->job.object == std::uint16_t(game::ReaperVictoryPhase::TakeGem);
            }
        }
        CHECK(walked && picked && w.script.reaperVictoryDone && !game::runReaperVictory(sys));
        CHECK(w.objects.size() == 1 && w.objects.front().position.x / game::kTile == 13);
        std::printf("horny: stomps a chicken, then an original-asset victory actor walks to its gem and the scene completes once\n");
    }
    // The keeper is told (0x4C4600's messages): its heart under attack (0x01) and critical
    // below a quarter (0x28), pay day (0x2E).
    {
        data::LevelData level;
        game::World w;
        CHECK(level.load(maps, "Level3", error) && game::World::fromLevel(defs, level, w, error));
        game::Simulation sim(defs, w, 15);
        for (int i = 0; i < 2; ++i) sim.tick();  // the heart's health set
        game::SystemContext ctx = sim.context();
        w.notices.clear();
        game::damageHeart(ctx, 3, sim.balance().heartHealth * 4 / 5, 4);
        const auto told = [&](std::uint8_t m) {
            return std::any_of(w.notices.begin(), w.notices.end(), [&](const game::World::Notice& n) { return n.to == 3 && n.message == m; });
        };
        const bool attacked = told(game::PlayerMessage::kHeartAttacked), critical = told(game::PlayerMessage::kHeartCritical);
        w.nextPayDay = w.tick + 1;
        for (int i = 0; i < 3; ++i) sim.tick();
        std::printf("messages: heart attacked %d, critical %d, pay day %d\n", int(attacked), int(critical), int(told(game::PlayerMessage::kPayDay)));
        CHECK(attacked && critical && told(game::PlayerMessage::kPayDay));
    }
    return 0;
}

}  // namespace core_check
