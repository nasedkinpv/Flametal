#include "Checks.h"

namespace core_check {

int checkComputerKeeper(Context& ctx) {
    [[maybe_unused]] auto& maps = ctx.maps;
    [[maybe_unused]] auto& defs = ctx.defs;
    [[maybe_unused]] auto& error = ctx.error;
    // Computer keeper (systems/ComputerKeeper.cpp): level11A's player 4 runs
    // its dungeon: it digs, builds a room of its list it lacks and keeps its
    // imps up (level7's Gormagon may build nothing, level18's has it all).
    {
        data::LevelData level;
        data::GameDefinitions levelDefs;
        game::World w;
        CHECK(level.load(maps, "level11A", error) && level.definitions(maps, defs, levelDefs, error) &&
              game::World::fromLevel(levelDefs, level, w, error));
        const game::Player* cpu = w.player(4);
        CHECK(cpu != nullptr && cpu->computer.on);
        game::Simulation sim(levelDefs, w, 7);
        const auto count = [&](auto pred) { int n = 0; for (const auto& x : w.rooms) n += pred(x); return n; };
        const int roomsBefore = count([](const game::Room& r) { return r.owner == 4; });
        std::size_t tilesBefore = 0;
        for (const game::Room& r : w.rooms) if (r.owner == 4) tilesBefore += r.tiles.size();
        // The most imps and room tiles it had at once (its three neighbours may
        // take them later).
        int dug = 0, imps = 0;
        std::size_t tilesAfter = 0;
        for (int i = 0; i < 600 * game::kTicksPerSecond; ++i) {
            sim.tick();
            int now = 0;
            for (const game::Creature& c : w.creatures) now += c.owner == 4 && c.definition == sim.balance().workerCreature;
            imps = std::max(imps, now);
            std::size_t tiles = 0;
            for (const game::Room& r : w.rooms) if (r.owner == 4) tiles += r.tiles.size();
            tilesAfter = std::max(tilesAfter, tiles);
        }
        for (const game::Tile& t : w.tiles) dug += t.owner == 4;
        std::printf("computer: level11A keeper 4 rooms %d -> %d (%zu -> up to %zu tiles), up to %d imps, %d tiles owned, gold %lld, task %d\n", roomsBefore,
                    count([](const game::Room& r) { return r.owner == 4; }), tilesBefore, tilesAfter, imps, dug,
                    static_cast<long long>(w.player(4)->gold), int(w.player(4)->computer.task));
        CHECK(tilesAfter > tilesBefore && imps > 0);
    }
    return 0;
}

int checkAiProfile(Context& ctx) {
    [[maybe_unused]] auto& maps = ctx.maps;
    [[maybe_unused]] auto& defs = ctx.defs;
    [[maybe_unused]] auto& error = ctx.error;
    // The AI profile (ComputerKeeper.h AiProfile, game.toml [ai_checks] /
    // [ai_processes]): with Create Imps and building off, the same keeper
    // makes no imp and places no room tile in two minutes.
    {
        data::LevelData level;
        data::GameDefinitions levelDefs;
        game::World w;
        CHECK(level.load(maps, "level11A", error) && level.definitions(maps, defs, levelDefs, error) &&
              game::World::fromLevel(levelDefs, level, w, error));
        game::GameOverrides o;
        o.rules.push_back({"ai_checks", "create_imps", "on", 0});
        o.rules.push_back({"ai_processes", "build", "weight", 0});
        o.rules.push_back({"ai_processes", "capture", "weight", 0});
        o.rules.push_back({"ai_processes", "nonsense", "weight", 5});
        game::Simulation sim(levelDefs, w, 7, o);
        CHECK(sim.unknownOverrides().size() == 1 && sim.unknownOverrides()[0] == "ai_processes.nonsense.weight");
        const auto imps = [&] {
            int n = 0;
            for (const game::Creature& c : w.creatures) n += c.owner == 4 && c.definition == sim.balance().workerCreature;
            return n;
        };
        const int impsBefore = imps();
        bool built = false;  // a room of its own choosing (its imps still take neutral rooms they touch)
        for (int i = 0; i < 120 * game::kTicksPerSecond; ++i) {
            sim.tick();
            const game::ComputerKeeper::Task t = w.player(4)->computer.task;
            built |= t == game::ComputerKeeper::Task::FindSite || t == game::ComputerKeeper::Task::DigRoom || t == game::ComputerKeeper::Task::PlaceRoom;
        }
        std::printf("ai profile: imps %d -> %d, a room started %d, with create_imps, build and capture off\n", impsBefore, imps(), int(built));
        CHECK(imps() <= impsBefore && !built);
    }
    return 0;
}

int checkFactions(Context& ctx) {
    [[maybe_unused]] auto& maps = ctx.maps;
    [[maybe_unused]] auto& error = ctx.error;
    // A faction ([factions.<name>], GameOverrides::Faction): on "Small" with everything available,
    // keeper 4 plays the heroes - its portal brings knights and dwarves only, it has none of the
    // rooms its faction does not list; keeper 3 keeps everything.
    data::LevelData level;
    data::GameDefinitions levelDefs;
    game::World w;
    CHECK(level.load(maps, "Small", error) && level.definitions(maps, ctx.defs, levelDefs, error) &&
          game::World::fromLevel(levelDefs, level, w, error));
    game::GameOverrides o;
    o.factions.push_back({"Heroes", "Heroes", {{"Knight", 4}, {"Dwarf", 6}},
                          {{"rooms", {"Treasury", "Lair", "Hatchery", "Portal", "Dungeon Heart", "Training Room"}}}});
    o.playerFactions.push_back({4, "Heroes"});
    for (game::Player& pl : w.players) pl.computer.on = pl.id >= game::kFirstKeeper;
    game::Simulation sim(levelDefs, w, 3, o);
    sim.balance().everythingAvailable = true;
    w.skirmish = true;
    for (const std::string& u : sim.unknownOverrides()) std::printf("factions: unknown %s\n", u.c_str());
    CHECK(sim.unknownOverrides().empty());
    const std::uint16_t library = levelDefs.rooms().findByName("Library")->id, lair = levelDefs.rooms().findByName("Lair")->id;
    CHECK(!w.usable(data::AvailabilityKind::Room, 4, library, true) && w.usable(data::AvailabilityKind::Room, 4, lair, true) &&
          w.usable(data::AvailabilityKind::Room, 3, library, true));
    const std::uint16_t knight = levelDefs.creatures().findByName("Knight")->id, dwarf = levelDefs.creatures().findByName("Dwarf")->id;
    for (const data::CreaturePoolEntry& e : w.creaturePool) CHECK(e.player != 4 || e.creature == knight || e.creature == dwarf);
    std::set<game::EntityId> heroes, others;  // through keeper 4's portal over the run (they die in its war)
    int libraries = 0;
    for (int i = 0; i < 12 * 60 * game::kTicksPerSecond; ++i) {
        sim.tick();
        for (const game::Creature& c : w.creatures)
            if (c.owner == 4 && c.fromPortal) (c.definition == knight || c.definition == dwarf ? heroes : others).insert(c.id);
    }
    for (const game::Room& r : w.rooms) libraries += r.owner == 4 && r.definition == library;
    std::printf("factions: keeper 4 as the heroes - %d heroes through its portal, %d others, %d libraries\n", int(heroes.size()), int(others.size()), libraries);
    CHECK(!heroes.empty() && others.empty() && libraries == 0);
    return 0;
}

int checkComputerDuel(Context& ctx) {
    [[maybe_unused]] auto& maps = ctx.maps;
    [[maybe_unused]] auto& defs = ctx.defs;
    [[maybe_unused]] auto& error = ctx.error;
    // Computer against computer: both keepers of the two-player map "Small"
    // (skirmish: everything available, the last keeper standing wins) build,
    // each captures a portal that brings creatures (systems/Portals.cpp), and
    // one breaks the other's heart within an hour (systems/Heart.cpp).
    {
        data::LevelData level;
        data::GameDefinitions levelDefs;
        game::World w;
        CHECK(level.load(maps, "Small", error) && level.definitions(maps, defs, levelDefs, error) &&
              game::World::fromLevel(levelDefs, level, w, error));
        for (game::Player& pl : w.players) pl.computer.on = pl.id >= game::kFirstKeeper;
        game::Simulation sim(levelDefs, w, 1);
        sim.balance().everythingAvailable = true;
        w.skirmish = true;
        bool attacked = false, cued = false;
        std::size_t breachesReady = 0;
        std::size_t inBattle = 0;
        std::uint32_t arrived[2] = {};
        const auto over = [&] { return !w.player(3)->playing() || !w.player(4)->playing(); };
        for (int i = 0; i < 60 * 60 * game::kTicksPerSecond && !over(); ++i) {
            sim.tick();
            for (const game::Player& pl : w.players) attacked |= pl.computer.enemy != 0 && pl.callToArmsTile >= 0;
            for (const game::World::Battle& b : w.battles) inBattle = std::max(inBattle, b.members.size());
            for (const game::Player& pl : w.players) breachesReady = std::max(breachesReady, pl.computer.breaches.size());
            for (const game::World::Notice& n : w.notices) cued |= n.message == game::PlayerMessage::kBattleJoined;
            w.notices.clear();
            for (const game::Room& r : w.rooms)
                if ((r.owner == 3 || r.owner == 4) && r.definition == sim.balance().portalRoom)
                    arrived[r.owner - 3] = std::max(arrived[r.owner - 3], r.portalArrivals);
        }
        const game::Player& p3 = *w.player(3);
        const game::Player& p4 = *w.player(4);
        const bool decided = (p3.status == game::Player::Status::Won && p4.status == game::Player::Status::BeatenByKeeper) ||
                             (p4.status == game::Player::Status::Won && p3.status == game::Player::Status::BeatenByKeeper);
        const game::Player& loser = p3.status == game::Player::Status::Won ? p4 : p3;
        std::printf("computer vs computer: portal arrivals %u / %u, attack %s, keeper %u beaten at tick %llu (%.1f min)\n",
                    arrived[0], arrived[1], attacked ? "yes" : "no", loser.id, static_cast<unsigned long long>(loser.defeatedAt),
                    double(loser.defeatedAt) / game::kTicksPerSecond / 60.0);
        // Its land outside rooms fell to its destroyed type (0x4DAA10): nothing of it left but the heart.
        std::size_t kept = 0;
        for (const game::Tile& t : w.tiles) kept += t.owner == loser.id && (t.roomIndex < 0 || w.rooms[t.roomIndex].definition != sim.balance().heartRoom);
        std::printf("computer vs computer: the loser keeps %zu tiles outside its heart; battles up to %zu, cued %d; breaches ready up to %zu\n",
                    kept, inBattle, int(cued), breachesReady);
        CHECK(arrived[0] > 0 && arrived[1] > 0 && attacked && decided && loser.killedBy != loser.id && loser.mana == 0 && kept == 0 && inBattle >= 2 && cued && breachesReady >= 1);
        // Play on (the victory panel's button): the winner plays again, its mana comes in, it is not won again.
        game::Player& winner = *w.player(p3.status == game::Player::Status::Won ? 3 : 4);
        winner.mana = 0;
        sim.submit({game::Command::Kind::PlayOn, winner.id});
        bool wonAgain = false;
        for (int i = 0; i < 30 * game::kTicksPerSecond; ++i) {
            sim.tick();
            for (const game::World::Notice& n : w.notices) wonAgain |= n.to == winner.id && n.message == game::PlayerMessage::kConquered;
            w.notices.clear();
        }
        std::printf("computer vs computer: the winner plays on - %s, mana %lld after 30 s\n", winner.playing() ? "playing" : "not playing",
                    static_cast<long long>(winner.mana));
        CHECK(winner.playing() && !wonAgain && winner.mana > 0 && (w.script.playingOn >> winner.id & 1u));
    }
    return 0;
}

}  // namespace core_check
