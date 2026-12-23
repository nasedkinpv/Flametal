#include "Checks.h"

namespace core_check {

int checkDefinitions(Context& ctx) {
    [[maybe_unused]] auto& defs = ctx.defs;
    {  // the simulation's own trigonometry (DetMath.h): close to the system's, and the same bits on every
       // platform - these sums are pinned (a Mac and a Linux run must print the same line).
        double worst = 0, sum = 0;
        for (int i = -2000; i <= 2000; ++i) {
            const double x = i * 0.0137, y = (i % 97) * 0.731 - 30;
            worst = std::max({worst, std::abs(game::det::sin(x) - std::sin(x)), std::abs(game::det::cos(x) - std::cos(x)),
                              std::abs(game::det::atan2(y, x) - std::atan2(y, x)), std::abs(game::det::hypot(x, y) - std::hypot(x, y)) / std::max(1.0, std::hypot(x, y))});
            sum += game::det::sin(x) + game::det::cos(x) + game::det::atan2(y, x);
        }
        std::printf("det math: worst difference from the system's %.3g, checksum %.17g\n", worst, sum);
        CHECK(worst < 1e-14);
    }
    // Ids and names pinned from the shipped banks.
    CHECK(defs.creatures().size() == 46 && defs.creatures().find(1)->name == "Imp");
    CHECK(defs.creatures().findByName("Bile Demon") != nullptr);
    CHECK(defs.terrain().size() == 41 && defs.terrain().find(8)->name == "Claimed Path");
    CHECK(defs.rooms().size() == 26 && defs.rooms().find(1)->name == "Treasury");
    CHECK(defs.rooms().find(1)->raw[0x394] == defs.terrain().findByName("Treasury")->id);
    CHECK(defs.objects().size() == 145 && defs.objects().find(1)->name == "Gold");
    CHECK(defs.bank(data::DefinitionKind::Traps).find(1)->name == "Gas Trap");
    CHECK(defs.bank(data::DefinitionKind::Doors).find(1)->name == "Wooden Door");
    CHECK(defs.bank(data::DefinitionKind::KeeperSpells).find(4)->name == "Create Imp");
    CHECK(defs.bank(data::DefinitionKind::KeeperSpells).find(12) == nullptr);  // the one gap
    CHECK(defs.bank(data::DefinitionKind::Effects).find(1)->name == "Explosion");
    CHECK(defs.bank(data::DefinitionKind::Shots).size() == 65);
    CHECK(defs.globalVariables().size() == 621);
    const auto semantic = game::resolveBalance(defs, data::Variables{}).ids;
    CHECK(semantic.gold == 1 && semantic.egg == 47 && semantic.heroLevelSelector == 130 &&
          semantic.heartObject == 13 && semantic.graveyardCrypt == 75 && semantic.stoneKnight == 28 &&
          semantic.darkAngel == 23 && semantic.woodenBridge == 8);
    CHECK(semantic.guardPostTrap == 11 && semantic.spareDoorTrap == 13 && semantic.jackInTheBoxTrap == 16);

    // Typed creature stats pinned to known values.
    {
        const game::CreatureStats imp = game::CreatureStats::from(*defs.creatures().find(1));
        CHECK(imp.hp == 500 && imp.maxGoldHeld == 1400 && imp.speed == 7536 && imp.height == 2048);
        const game::CreatureStats warlock = game::CreatureStats::from(*defs.creatures().findByName("Warlock"));
        const game::CreatureStats goblin = game::CreatureStats::from(*defs.creatures().findByName("Goblin"));
        CHECK(warlock.hates(5) && !warlock.hates(3) && goblin.hates(3) && goblin.hates(5) && !goblin.hates(4) && !imp.hates(3));
        const game::CreatureStats bile = game::CreatureStats::from(*defs.creatures().findByName("Bile Demon"));
        CHECK(bile.hp == 6000 && bile.pay == 600 && bile.speed == 1638);
        const game::TerrainRules rules(defs);
        CHECK(rules[2].solid && !rules[8].solid && rules[defs.terrain().findByName("Lava")->id].damage > 0);
        CHECK(rules[2].canDig() && rules[2].startingHealth == 165 && rules[2].destroyedType == 3);
        CHECK(rules[3].maxHealth == 660 && rules[3].maxHealthType == 8 && rules[8].owned);
    }
    return 0;
}

int checkRuleOverrides(Context& ctx) {
    [[maybe_unused]] auto& maps = ctx.maps;
    [[maybe_unused]] auto& defs = ctx.defs;
    [[maybe_unused]] auto& error = ctx.error;
    // Mod overrides: a creature's job tables by key, a skirmish preset field,
    // and an unknown key reported.
    {
        data::LevelData level;
        data::GameDefinitions levelDefs;
        game::World w;
        CHECK(level.load(maps, "Small", error) && level.definitions(maps, defs, levelDefs, error) &&
              game::World::fromLevel(levelDefs, level, w, error));
        game::GameOverrides o;
        o.creatures.push_back({"Goblin", "happy_job1_type", 9});
        o.creatures.push_back({"Goblin", "happy_job1_chance", 70});
        o.creatures.push_back({"Goblin", "angry_job3_type", 11});
        o.creatures.push_back({"Goblin", "angry_job9_type", 11});  // no such slot
        o.ai.push_back({"Master", "attack_skill_level", 3});
        game::Simulation sim(levelDefs, w, 1, o);
        const game::CreatureStats& goblin = sim.stats(levelDefs.creatures().findByName("Goblin")->id);
        CHECK(goblin.happyJobs[0].type == 9 && goblin.happyJobs[0].chance == 70 && goblin.angryJobs[2].type == 11);
        CHECK(std::count(sim.unknownOverrides().begin(), sim.unknownOverrides().end(), "angry_job9_type") == 1);
        const game::ComputerKeeperSettings master = game::moddedPreset(game::AiLevel::Master, {}, 64, 64, o.ai);
        const game::ComputerKeeperSettings conqueror = game::moddedPreset(game::AiLevel::Conqueror, {}, 64, 64, o.ai);
        CHECK(master.attackSkillLevel == 3 && conqueror.attackSkillLevel == 5 && master.buildArea[2] == 63);
    }
    return 0;
}

int checkModLookups(Context& ctx) {
    [[maybe_unused]] auto& game = ctx.game;
    [[maybe_unused]] auto& maps = ctx.maps;
    [[maybe_unused]] auto& defs = ctx.defs;
    [[maybe_unused]] auto& error = ctx.error;
    // Mods over the game's files (DataFiles): a level copied into a mod under
    // a new name loads through it, a mod's file wins over the game's, and
    // listing the maps folder joins both.
    {
        namespace fs = std::filesystem;
        const fs::path mod = fs::temp_directory_path() / "dk2_check_mod";
        std::error_code ec;
        fs::remove_all(mod, ec);
        fs::create_directories(mod / "Data/editor/maps", ec);
        for (const char* part : {"Map.kld", "Players.kld", "Variables.kld", "Things.kld", "Triggers.kld", ".kwd"})
            fs::copy_file(fs::path(maps) / (std::string("Small") + part), mod / "Data/editor/maps" / (std::string("ModSmall") + part), ec);
        data::DataFiles files(game);
        files.addMod(mod.string());
        data::LevelData level;
        CHECK(level.load(files, "ModSmall", error) && level.width > 0);
        CHECK(files.modded("Data/editor/maps/ModSmall.kwd") && !files.modded("Data/editor/Creatures.kwd"));
        const std::vector<std::string> names = files.list("Data/editor/maps");
        CHECK(std::count(names.begin(), names.end(), "ModSmall.kwd") == 1 && std::count(names.begin(), names.end(), "Small.kwd") == 1);
        data::GameDefinitions viaFiles;
        CHECK(viaFiles.load(files, error) && viaFiles.creatures().all().size() == defs.creatures().all().size());
        fs::remove_all(mod, ec);
    }
    return 0;
}

int checkShippedLevels(Context& ctx) {
    [[maybe_unused]] auto& maps = ctx.maps;
    [[maybe_unused]] auto& defs = ctx.defs;
    [[maybe_unused]] auto& error = ctx.error;
    [[maybe_unused]] auto& t0 = ctx.t0;
    [[maybe_unused]] auto& t1 = ctx.t1;
    const auto names = data::listLevels(maps);
    CHECK(names.size() == 220);
    std::size_t creatures = 0, objects = 0, rooms = 0, triggers = 0, withGlobals = 0, scripted = 0;
    for (const std::string& name : names) {
        data::LevelData level;
        data::GameDefinitions levelDefs;
        game::World world;
        if (!level.load(maps, name, error) || !level.definitions(maps, defs, levelDefs, error) ||
            !game::World::fromLevel(levelDefs, level, world, error)) {
            std::fprintf(stderr, "FAIL %s\n", error.c_str());
            return 1;
        }
        for (const game::Creature& c : world.creatures) {
            // Keeper creatures belong to a level player; heroes to player 1 (good).
            CHECK(c.owner == 0 || world.player(c.owner) != nullptr);
            CHECK(c.level >= 1 && c.level <= 10);
        }
        for (const game::Room& r : world.rooms) CHECK(!r.tiles.empty() && r.definition != 0);
        creatures += world.creatures.size();
        objects += world.objects.size();
        rooms += world.rooms.size();
        triggers += level.triggers.size();
        withGlobals += level.hasGlobals;
        // Every level's scripts run 30 s without breaking invariants.
        game::Simulation sim(levelDefs, world, 2);
        std::size_t events = 0;
        for (int i = 0; i < 30 * game::kTicksPerSecond; ++i) {
            sim.tick();
            events += world.script.events.size();
            world.script.events.clear();
        }
        for (const game::Room& r : world.rooms) CHECK(!r.tiles.empty() && r.definition != 0);
        scripted += world.script.started && (events > 0 || !world.script.off.empty());
    }
    const auto t2 = std::chrono::steady_clock::now();
    {
        data::LevelData level;
        data::GameDefinitions levelDefs;
        game::World w;
        const std::string big = "Whynots GrandPrix (BadRace)";
        if (level.load(maps, big, error) && level.definitions(maps, defs, levelDefs, error) &&
            game::World::fromLevel(levelDefs, level, w, error)) {
            game::Simulation sim(levelDefs, w, 1);
            const auto s0 = std::chrono::steady_clock::now();
            for (int i = 0; i < 1000; ++i) sim.tick();
            const double us = std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - s0).count();
            std::printf("simulation: %s %dx%d, %zu creatures, %.1f us/tick\n", big.c_str(), w.width, w.height,
                        w.creatures.size(), us / 1000);
        }
    }
    const auto ms = [](auto a, auto b) { return std::chrono::duration_cast<std::chrono::milliseconds>(b - a).count(); };
    std::printf("definitions: %zu creatures, %zu objects, %zu rooms (%lld ms)\n", defs.creatures().size(),
                defs.objects().size(), defs.rooms().size(), static_cast<long long>(ms(t0, t1)));
    std::printf("levels: %zu loaded into worlds (%zu with their own definitions); %zu creatures, %zu objects, "
                "%zu rooms, %zu trigger records, scripts running in %zu after 30 s (%lld ms)\n",
                names.size(), withGlobals, creatures, objects, rooms, triggers, scripted, static_cast<long long>(ms(t1, t2)));
    return 0;
}

}  // namespace core_check
