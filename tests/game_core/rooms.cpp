#include "Checks.h"

namespace core_check {

int checkTempleCasinoPit(Context& ctx) {
    [[maybe_unused]] auto& maps = ctx.maps;
    [[maybe_unused]] auto& defs = ctx.defs;
    [[maybe_unused]] auto& error = ctx.error;
    // Temple, Casino, Combat Pit (systems/Work.cpp, systems/Temple.cpp): the 44
    // GlobalVariables recipes (Vampire x2 -> Bile Demon first); a Monk prays
    // for its mana per second; two Trolls in the pool make a Warlock; two
    // creatures dropped into a pit fight each other at 20% damage; a gambler
    // wins a coin a second.
    {
        data::LevelData level;
        data::GameDefinitions levelDefs;
        game::World w;
        CHECK(level.load(maps, "Small", error) && level.definitions(maps, defs, levelDefs, error) &&
              game::World::fromLevel(levelDefs, level, w, error));
        // Custom recipe: Chicken, Chicken -> Make Happy. The shipped
        // data's 44 recipes don't exercise physical-object ingredients.
        w.variables.push_back({{43, 0x09020902, 0x00020000, 125}});
        w.fogOfWar = false;
        game::Simulation sim(levelDefs, w, 5);
        sim.balance().everythingAvailable = true;
        const auto id = [&](const char* n) { return levelDefs.creatures().findByName(n)->id; };
        const auto& recipes = sim.balance().variables.sacrifices();
        CHECK(recipes.size() == 45 && recipes[0].count == 2 && recipes[0].kinds[0] == 1 && recipes[0].ids[0] == id("Vampire") &&
              recipes[0].ids[1] == id("Vampire") && recipes[0].reward == 1 && recipes[0].value == id("Bile Demon"));
        // 5x5 rooms east of keeper 3's heart: Temple, then Combat Pit, then Casino.
        const auto build = [&](const char* room, int x0, int y0) {
            for (int y = y0; y < y0 + 5; ++y)
                for (int x = x0; x < x0 + 5; ++x) {
                    w.tile(x, y).terrain = levelDefs.terrain().findByName(room)->id;
                    w.tile(x, y).owner = 3;
                }
        };
        build("Temple", 16, 8);
        build("Combat Pit", 22, 8);
        build("Casino", 16, 14);
        for (int y = 7; y <= 19; ++y)  // a claimed corridor joining them to the heart
            for (int x = 15; x <= 27; ++x)
                if (w.tile(x, y).roomIndex < 0 && (y == 13 || x == 15)) { w.tile(x, y).terrain = levelDefs.terrain().findByName("Claimed Path")->id; w.tile(x, y).owner = 3; }
        w.rebuildRooms(levelDefs);
        game::Player& p3 = *w.player(3);
        p3.mana = 0;
        sim.addGold(3, 5000);
        // Prayer: a Monk on a Temple tile praying.
        game::Creature& monk = w.spawnCreature(id("Monk"), 3, 1, 17, 9);
        monk.job = game::Job{game::JobKind::Pray, 9 * w.width + 17, 9 * w.width + 17, w.tick};
        monk.life.anger[0] = 10000;
        const game::EntityId monkId = monk.id;
        for (int i = 0; i < 3 * game::kTicksPerSecond; ++i) sim.tick();
        const game::Creature* m = nullptr;
        for (const game::Creature& c : w.creatures) if (c.id == monkId) m = &c;
        const std::int32_t prayerMana = sim.stats(id("Monk")).manaFromPrayer;
        CHECK(m != nullptr && prayerMana > 0 && p3.mana >= 2 * prayerMana && m->life.anger[0] <= 10000 - 2 * 275);
        {  // sent to pray by its own choice: a rim tile, a quarter tile out from the pool, facing it (0x472AC0)
            game::Creature& nun = w.spawnCreature(id("Monk"), 3, 1, 15, 13);
            const game::EntityId nunId = nun.id;
            game::SystemContext ctx = sim.context();
            CHECK(game::startJobOfType(ctx, nun, 8));
            const game::Creature* n = nullptr;
            for (int i = 0; i < 10 * game::kTicksPerSecond; ++i) {
                sim.tick();
                for (const game::Creature& c : w.creatures) if (c.id == nunId) n = &c;
                if (n && n->job.kind == game::JobKind::Pray && n->motion.activity == game::Activity::Idle) break;
            }
            CHECK(n != nullptr && n->job.kind == game::JobKind::Pray && n->position.x == n->job.spot.x && n->position.y == n->job.spot.y);
            const int tx = n->position.x / game::kTile, ty = n->position.y / game::kTile;
            CHECK(tx == 16 || tx == 20 || ty == 8 || ty == 12);  // the rim of the 5x5 temple at 16..20, 8..12
            const double toCentre = std::atan2(double(game::World::tileCenter(18, 10).y - n->position.y), double(game::World::tileCenter(18, 10).x - n->position.x));
            CHECK(std::abs(std::remainder(toCentre - n->motion.heading, 6.283185307179586)) < 0.01);
            w.creatures.erase(std::remove_if(w.creatures.begin(), w.creatures.end(), [&](const game::Creature& c) { return c.id == nunId; }), w.creatures.end());
        }
        // Sacrifice: two Trolls dropped into the pool (the Temple's middle).
        const std::size_t before = w.creatures.size();
        int warlocks = 0;
        for (int k = 0; k < 2; ++k) {
            game::Creature troll = w.spawnCreature(id("Troll"), 3, 3, 15, 13);
            p3.hand.push_back(troll);
            w.creatures.pop_back();
            sim.submit({game::Command::Kind::Drop, 3, 18, 10});
            sim.tick();
        }
        for (const game::Creature& c : w.creatures) warlocks += c.definition == id("Warlock") && c.owner == 3 && c.level == 3;
        CHECK(warlocks == 1 && w.creatures.size() <= before + 1);
        const auto findReward = [&] {
            return std::find_if(w.objects.begin(), w.objects.end(), [](const game::Object& o) { return o.definition == 125; });
        };
        int pickupTile = -1;
        for (int x = 16; x <= 20 && pickupTile < 0; ++x)
            if (std::none_of(w.creatures.begin(), w.creatures.end(), [&](const game::Creature& c) {
                    return c.position.x / game::kTile == x && c.position.y / game::kTile == 8;
                }))
                pickupTile = x;
        CHECK(pickupTile >= 0);
        for (int i = 0; i < 2; ++i) {
            game::Object o;
            o.id = w.newId();
            o.definition = sim.balance().chickenObject;
            o.owner = 3;
            o.position = game::World::tileCenter(pickupTile, 8);
            w.objects.push_back(o);
            auto templeCtx = sim.context();
            CHECK(game::pickUp(templeCtx, 3, pickupTile, 8));
            CHECK(!p3.heldObjects.empty() && p3.heldObjects.back().id == o.id);
            CHECK(game::dropFromHand(templeCtx, 3, 17, 10) && p3.heldObjects.empty());
            CHECK(std::none_of(w.objects.begin(), w.objects.end(), [&](const game::Object& item) { return item.id == o.id; }));
            if (i == 0) CHECK(findReward() == w.objects.end());
        }
        CHECK(findReward() != w.objects.end() && findReward()->owner == game::kNeutralPlayer &&
              findReward()->position.x == game::World::tileCenter(18, 10).x);
        const auto monkNow = [&]() -> game::Creature& {
            return *std::find_if(w.creatures.begin(), w.creatures.end(), [&](const game::Creature& c) { return c.id == monkId; });
        };
        monkNow().life.addAnger(game::Anger::Other, 10000);
        auto templeCtx = sim.context();
        CHECK(game::activateSpecial(templeCtx, 3, 18, 10));
        CHECK(monkNow().life.maxAnger() == 0 && p3.specialsFound == 1 && findReward() == w.objects.end());
        std::printf("offerings: two chickens consumed, neutral Make Happy reward activated\n");
        // Combat Pit: two of keeper 3's Goblins dropped onto the arena fight each other.
        for (int k = 0; k < 2; ++k) {
            game::Creature gob = w.spawnCreature(id("Goblin"), 3, 1, 15, 13);
            p3.hand.push_back(gob);
            w.creatures.pop_back();
            sim.submit({game::Command::Kind::Drop, 3, 23 + k, 10});
            sim.tick();
        }
        std::int32_t lowest = INT32_MAX;
        game::Creature spectator = w.spawnCreature(id("Goblin"), 3, 1, 15, 13);
        const auto spectatorId = spectator.id;
        spectator.life.health = sim.stats(id("Goblin")).hp;
        spectator.life.healthSet = true;
        spectator.life.addAnger(game::Anger::Other, 10000);
        p3.hand.push_back(spectator);
        w.creatures.pop_back();
        sim.submit({game::Command::Kind::Drop, 3, 22, 10});
        sim.tick();
        const auto watcher = [&]() -> const game::Creature& {
            return *std::find_if(w.creatures.begin(), w.creatures.end(), [&](const game::Creature& c) { return c.id == spectatorId; });
        };
        CHECK(watcher().job.kind == game::JobKind::Cheer && watcher().pitTile < 0);
        const std::int32_t hp = sim.stats(id("Goblin")).hp, blow = sim.stats(id("Goblin")).meleeDamage * (sim.balance().pitDamagePercent * 128 / 100) >> 7;
        // Each face-to-face blow is the pit's share of a plain one. (A fighter dropped facing away may
        // take a first blow from the side, with its bonus, while it turns to its foe - 0x4B2AE0.)
        std::map<game::EntityId, std::int32_t> healthBefore;
        bool plain = false;
        for (int i = 0; i < 10 * game::kTicksPerSecond; ++i) {
            sim.tick();
            for (const game::Creature& c : w.creatures)
                if (c.pitTile >= 0) {
                    lowest = std::min(lowest, c.life.health);
                    const auto it = healthBefore.find(c.id);
                    plain |= it != healthBefore.end() && it->second - c.life.health == blow;
                    healthBefore[c.id] = c.life.health;
                }
        }
        CHECK(lowest < hp && plain);
        CHECK(watcher().job.kind == game::JobKind::Cheer && watcher().life.anger[std::size_t(game::Anger::Other)] < 10000);
        for (game::Creature& c : w.creatures) c.pitTile = -1;
        for (int i = 0; i < 5 * game::kTicksPerSecond; ++i) sim.tick();
        CHECK(watcher().job.kind != game::JobKind::Cheer);
        std::printf("ambient: a pit spectator cheers, calms down and stops after the bout\n");
        {  // Alone in the pit: it wanders the arena angry at no work and stays (0x457B40).
            game::Creature gob = w.spawnCreature(id("Goblin"), 3, 1, 15, 13);
            const game::EntityId lone = gob.id;
            p3.hand.push_back(gob);
            w.creatures.pop_back();
            sim.submit({game::Command::Kind::Drop, 3, 23, 10});
            sim.tick();
            const auto fighter = [&]() -> const game::Creature& {
                return *std::find_if(w.creatures.begin(), w.creatures.end(), [&](const game::Creature& c) { return c.id == lone; });
            };
            std::set<std::int32_t> spots;
            for (int i = 0; i < 40 * game::kTicksPerSecond; ++i) {
                sim.tick();
                spots.insert(fighter().position.y / game::kTile * w.width + fighter().position.x / game::kTile);
            }
            std::printf("pit: a lone fighter stood on %zu tiles, no-work anger %d\n", spots.size(),
                        fighter().life.anger[std::size_t(game::Anger::NoWork)]);
            CHECK(fighter().pitTile >= 0 && fighter().life.anger[std::size_t(game::Anger::NoWork)] > 0 && spots.size() > 1);
            w.creatures.erase(std::find_if(w.creatures.begin(), w.creatures.end(), [&](const game::Creature& c) { return c.id == lone; }));
        }
        // Casino: a Goblin with gold gambles and wins a coin a second.
        game::Creature& gambler = w.spawnCreature(id("Goblin"), 3, 1, 17, 15);
        gambler.goldCarried = 100;
        gambler.job = game::Job{game::JobKind::Gamble, 15 * w.width + 17, 15 * w.width + 17, w.tick};
        const game::EntityId gamblerId = gambler.id;
        for (int i = 0; i < 3 * game::kTicksPerSecond; ++i) sim.tick();
        std::int32_t purse = 0;
        for (const game::Creature& c : w.creatures) if (c.id == gamblerId) purse = c.goldCarried;
        CHECK(purse >= 102);
        {  // a drink at the barrels (0x456B70), once a visit: 75% x 25% the drunk walk for 45 s, if it has one (slot 34)
            const data::Definition* gd = defs.creatures().find(id("Goblin"));
            const bool canBeDrunk = gd->raw.size() > 0x20 + 34 * 84 && gd->raw[0x20 + 34 * 84] != 0;
            bool drunk = false;
            for (int visit = 0; visit < 100 && !drunk; ++visit) {
                for (game::Creature& c : w.creatures)
                    if (c.id == gamblerId) {
                        c.goldCarried = 1000;
                        c.job = game::Job{game::JobKind::Gamble, 15 * w.width + 17, 15 * w.width + 17, w.tick + 1 + visit};
                        c.job.object = 68;
                        c.job.atSpot = true;
                        c.job.spot = c.position;
                        c.motion.activity = game::Activity::Idle;
                    }
                for (int i = 0; i < game::kTicksPerSecond; ++i) sim.tick();
                for (const game::Creature& c : w.creatures) drunk |= c.id == gamblerId && c.life.drunkUntil > w.tick;
            }
            std::printf("casino: a goblin %s\n", drunk ? "got drunk at the barrels" : "stayed sober");
            CHECK(drunk == canBeDrunk);
            for (game::Creature& c : w.creatures) if (c.id == gamblerId) { c.life.drunkUntil = 0; c.goldCarried = std::uint16_t(purse); c.job = game::Job{game::JobKind::Gamble, 15 * w.width + 17, 15 * w.width + 17, w.tick}; }
        }
        {  // rigged by its lever (0x4D69D0): it loses 8 a second, piled by the lever every 4 s
            game::Room& casino = w.rooms[std::size_t(w.tile(17, 15).roomIndex)];
            casino.rigged = true;
            // (No imps meanwhile: an idle one would carry the pile off within the five seconds.)
            w.creatures.erase(std::remove_if(w.creatures.begin(), w.creatures.end(),
                                             [&](const game::Creature& c) { return c.definition == sim.balance().workerCreature; }),
                              w.creatures.end());
            std::int32_t piled = 0;
            for (int i = 0; i < 5 * game::kTicksPerSecond; ++i) sim.tick();
            std::int32_t rigged = 0;
            for (const game::Creature& c : w.creatures) if (c.id == gamblerId) rigged = c.goldCarried;
            for (const game::Object& o : w.objects)
                if (o.gold > 0 && w.tiles[std::size_t((o.position.y / game::kTile) * w.width + o.position.x / game::kTile)].roomIndex == w.tile(17, 15).roomIndex) piled += o.gold;
            std::printf("rigged casino: purse %d -> %d, %d piled by the lever\n", purse, rigged, piled + casino.takings);
            CHECK(rigged < purse && piled > 0 && piled + casino.takings == purse - rigged);
            casino.rigged = false;
        }
        {  // a jackpot is owed, not paid (0x4D6AA0): its winner takes it from a treasury pile (0x457560);
           // left unpaid past its time, the keeper's creatures grow angrier (0x4D6A40)
            game::Creature* winner = nullptr;
            for (game::Creature& c : w.creatures) if (c.id == gamblerId) winner = &c;
            std::int32_t piles = 0;
            for (const game::Tile& t : w.tiles) if (t.owner == 3) piles += t.gold;
            const std::int32_t purse0 = winner->goldCarried;
            winner->life.jackpotOwed = 300;
            winner->life.jackpotUntil = w.tick + 60 * game::kTicksPerSecond;
            for (int i = 0; i < 60 * game::kTicksPerSecond && winner->life.jackpotOwed > 0; ++i) {
                sim.tick();
                winner = nullptr;
                for (game::Creature& c : w.creatures) if (c.id == gamblerId) winner = &c;
                if (winner == nullptr) break;
            }
            std::printf("jackpot: treasury %d, owed 300 -> %d, purse %d -> %d\n", piles, winner ? winner->life.jackpotOwed : -1, purse0,
                        winner ? int(winner->goldCarried) : -1);
            CHECK(piles >= 300 && winner != nullptr && winner->life.jackpotOwed == 0 && winner->goldCarried == purse0 + 300);
            // Unpaid in time: Other anger doubles for its keeper's creatures.
            winner->life.jackpotOwed = 100;
            winner->life.jackpotUntil = w.tick + 1;
            winner->life.addAnger(game::Anger::Other, 1000 - winner->life.anger[std::size_t(game::Anger::Other)]);
            const std::int32_t before = winner->life.anger[std::size_t(game::Anger::Other)];
            for (int i = 0; i < 2 * game::kTicksPerSecond; ++i) sim.tick();  // looked at once a second: two to be sure of one past its time
            for (game::Creature& c : w.creatures) if (c.id == gamblerId) winner = &c;
            CHECK(winner->life.jackpotOwed == 0 && winner->life.anger[std::size_t(game::Anger::Other)] >= before * 2 - 50);
        }
        std::printf("rooms: %zu recipes, prayer %d mana/s, two Trolls -> a level 3 Warlock, pit blow %d of %d, gambler purse %d\n",
                    recipes.size(), prayerMana, blow, sim.stats(id("Goblin")).meleeDamage, purse);
        {  // A full Hatchery lays at a coop, and that egg hatches loose, while fewer than 12 run loose (0x4DE620).
            build("Hatchery", 22, 14);
            w.rebuildRooms(levelDefs);
            const auto hatchery = [&]() -> game::Room& {
                return *std::find_if(w.rooms.begin(), w.rooms.end(), [&](const game::Room& r) { return r.owner == 3 && r.definition == sim.balance().hatcheryRoom; });
            };
            const auto hen = [&](std::int32_t t, game::Object::State s) {
                game::Object o;
                o.id = w.newId(); o.definition = sim.balance().chickenObject; o.owner = 3; o.state = s;
                o.position = game::World::tileCenter(t % w.width, t / w.width);
                w.objects.push_back(o);
            };
            for (const std::int32_t t : hatchery().tiles) hen(t, game::Object::State::Wander);
            const auto layOne = [&] {
                hatchery().nextSpawn = 1;
                sim.tick();
                return std::count_if(w.objects.begin(), w.objects.end(), [&](const game::Object& o) {
                    return o.definition == sim.balance().ids.egg && o.owner == 3 && o.state == game::Object::State::Loose;
                });
            };
            CHECK(layOne() == 1);
            for (int k = 0; k < 12; ++k) hen(13 * w.width + 15, game::Object::State::Loose);
            CHECK(layOne() == 1);  // at the cap: none more
        }
    }
    return 0;
}

int checkRoomData(Context& ctx) {
    [[maybe_unused]] auto& maps = ctx.maps;
    [[maybe_unused]] auto& defs = ctx.defs;
    [[maybe_unused]] auto& error = ctx.error;
    // Rooms' behaviour is data: the original's table by room id, and mods'
    // [rooms."<name>"] keys over it (RoomBehaviour, systems/Creatures.cpp drops).
    {
        data::LevelData level;
        game::World w;
        CHECK(level.load(maps, "Level1", error) && game::World::fromLevel(defs, level, w, error));
        game::GameOverrides o;
        o.rules = {{"rooms", "Library", "drop", 1, {}}, {"rooms", "Library", "capacity", 0, {}}};
        game::Simulation sim(defs, w, 3, o);
        const game::Balance& b = sim.balance();
        CHECK(b.behaviourOf(b.trainingRoom).drop == game::RoomBehaviour::Drop::Job && b.behaviourOf(b.trainingRoom).dropJob == 4);
        CHECK(b.behaviourOf(b.lairRoom).drop == game::RoomBehaviour::Drop::Lair);
        CHECK(b.behaviourOf(b.libraryRoom).drop == game::RoomBehaviour::Drop::Daze &&
              b.behaviourOf(b.libraryRoom).capacity == game::RoomBehaviour::Capacity::Tiles && sim.unknownOverrides().empty());
    }
    return 0;
}

int checkTortureWork(Context& ctx) {
    [[maybe_unused]] auto& maps = ctx.maps;
    [[maybe_unused]] auto& defs = ctx.defs;
    [[maybe_unused]] auto& error = ctx.error;
    // The torturer (states 127-131): with a prisoner on the wheel a Mistress
    // stands 0.6 tile from it, facing it, and whips; with none she lies on a
    // wheel herself.
    {
        data::LevelData level;
        game::World w;
        CHECK(level.load(maps, "Level1", error) && game::World::fromLevel(defs, level, w, error));
        w.heroParties.clear();
        w.scriptData = data::TriggerScript{};
        w.creatures.erase(std::remove_if(w.creatures.begin(), w.creatures.end(), [](const game::Creature& c) { return c.owner == 1; }),
                          w.creatures.end());  // the level's heroes would call her to fight
        game::Simulation sim(defs, w, 9);
        const std::uint8_t terrain = defs.terrain().findByName("Torture Chamber")->id;
        for (int y = 29; y <= 31; ++y)
            for (int x = 11; x <= 13; ++x) {
                w.tile(x, y).terrain = terrain;
                w.tile(x, y).owner = 3;
            }
        w.rebuildRooms(defs);
        const std::uint16_t mistressId = defs.creatures().findByName("Mistress")->id;
        game::Creature& m = w.spawnCreature(mistressId, 3, 1, 12, 28);
        const game::EntityId mid = m.id;
        const auto byId = [&](game::EntityId id) -> game::Creature* {
            for (game::Creature& c : w.creatures) if (c.id == id) return &c;
            return nullptr;
        };
        {
            game::SystemContext ctx = sim.context();
            CHECK(game::startJobOfType(ctx, *byId(mid), 7) && byId(mid)->job.kind == game::JobKind::Torture && !byId(mid)->job.atSpot);
            // ... on a wheel's tile (since 2026-11-29; before, any free tile of the chamber), where she is drawn lying
            const std::int32_t t = byId(mid)->job.tile;
            const game::Room& room = w.rooms[std::size_t(w.tiles[std::size_t(t)].roomIndex)];
            bool wheel = false;
            for (const game::RoomObject& o : game::roomObjects(w, sim.rules(), *defs.rooms().find(room.definition), room))
                wheel = wheel || (o.object == 8 && o.tile == t);
            std::printf("torturer: her own pleasure on tile %d,%d, a wheel %s\n", t % w.width, t / w.width, wheel ? "yes" : "no");
            CHECK(wheel);
        }
        byId(mid)->job = game::Job{};
        game::Creature& v = w.spawnCreature(defs.creatures().findByName("Dwarf")->id, game::kGoodPlayer, 1, 12, 30);
        v.captive.place = game::Creature::Captivity::Place::Torture;
        v.captive.jailer = 3;
        {
            game::SystemContext ctx = sim.context();
            CHECK(game::startJobOfType(ctx, *byId(mid), 7) && byId(mid)->job.atSpot && byId(mid)->job.tile == 30 * w.width + 12);
        }
        const game::Fixed3 centre = game::World::tileCenter(12, 30);
        bool whipping = false;
        for (int i = 0; i < 10 * game::kTicksPerSecond && !whipping; ++i) {
            sim.tick();
            const game::Creature* mm = byId(mid);
            whipping = mm && mm->job.kind == game::JobKind::Torture && mm->position.x == mm->job.spot.x && mm->position.y == mm->job.spot.y &&
                       mm->motion.activity == game::Activity::Idle;
        }
        const game::Creature* mm = byId(mid);
        const double dx = centre.x - mm->position.x, dy = centre.y - mm->position.y;
        const double off = std::sqrt(dx * dx + dy * dy) / game::kTile, turn = std::remainder(std::atan2(dy, dx) - mm->motion.heading, 6.283185307179586);
        std::printf("torturer: whipping from %.2f tiles, facing within %.2f rad\n", off, std::abs(turn));
        CHECK(whipping && std::abs(off - 0.6) < 0.01 && std::abs(turn) < 0.01);
    }
    return 0;
}

int checkRoomPieces(Context& ctx) {
    [[maybe_unused]] auto& maps = ctx.maps;
    [[maybe_unused]] auto& defs = ctx.defs;
    [[maybe_unused]] auto& error = ctx.error;
    {
        data::LevelData level;
        game::World w;
        CHECK(level.load(maps, "Level3", error) && game::World::fromLevel(defs, level, w, error));
        w.creatures.clear();
        w.scriptData = {};
        w.fogOfWar = false;
        game::Simulation sim(defs, w, 2);
        auto sc = sim.context();
        const auto terrain = defs.terrain().findByName("Crypt")->id;
        for (int y = 3; y < 8; ++y)
            for (int x = 3; x < 8; ++x) {
                w.tile(x, y).terrain = terrain;
                w.tile(x, y).owner = 3;
            }
        w.rebuildRooms(defs);
        const auto hand = [&](int kind) {
            auto& c = w.spawnCreature(kind, 3, 1, 3, 5);
            game::initHealth(sc, c);
            const auto id = c.id;
            w.player(3)->hand.push_back(c);
            w.creatures.pop_back();
            return id;
        };
        const auto byId = [&](game::EntityId id) -> game::Creature& {
            return *std::find_if(w.creatures.begin(), w.creatures.end(), [&](const auto& c) { return c.id == id; });
        };
        game::Object placed;
        placed.id = w.newId();
        placed.definition = sc.balance.ids.cryptDancer;
        placed.position = game::World::tileCenter(3, 3);
        w.objects.push_back(placed);
        const auto linked = [&](game::EntityId id) {
            return std::count_if(w.objects.begin(), w.objects.end(),
                                 [&](const auto& o) { return o.definition == placed.definition && o.belongsTo == id; });
        };
        const auto first = hand(2);
        CHECK(game::dropFromHand(sc, 3, 3, 5) && byId(first).job.kind == game::JobKind::TollBell && !linked(first));
        const auto other = hand(19); // Monk, armour power
        CHECK(game::dropFromHand(sc, 3, 3, 6) && byId(other).job.kind != game::JobKind::TollBell);
        for (int i = 0; i < 15 * game::kTicksPerSecond && !linked(first); ++i)
            sim.tick();
        CHECK(linked(first) == 20 && byId(first).job.atSpot);
        CHECK(game::takeIntoHand(sc, *w.player(3), byId(other)) && game::dropFromHand(sc, 3, 4, 5));
        CHECK(byId(other).job.kind == game::JobKind::CryptDance);
        const auto saved = sim.snapshot();
        CHECK(sim.restoreSnapshot(saved, w.tick));
        for (int i = 0; i < 2 * game::kTicksPerSecond; ++i)
            sim.tick();
        CHECK(linked(first) == 20 && linked(0) == 1 && byId(other).job.kind == game::JobKind::CryptDance);
        CHECK(game::takeIntoHand(sc, *w.player(3), byId(first)) && game::dropFromHand(sc, 3, 6, 5));
        sim.tick();
        CHECK(linked(first) == 20 && linked(0) == 1);
        CHECK(game::takeIntoHand(sc, *w.player(3), byId(first)));
        sim.tick();
        CHECK(!linked(first) && linked(0) == 1 && byId(other).job.kind != game::JobKind::CryptDance);
        CHECK(game::takeIntoHand(sc, *w.player(3), byId(other)) && game::dropFromHand(sc, 3, 3, 5));
        CHECK(byId(other).job.kind == game::JobKind::TollBell && game::cryptPower(sc, 3, game::CryptPower::Armour) == 1);
        auto& target = w.spawnCreature(2, 3, 1, 3, 4);
        game::initHealth(sc, target);
        target.life.health = 1000;
        game::hurtCreature(sc, target, 128);
        CHECK(target.life.health == 880);
        w.tile(5, 5).owner = 4;
        w.rebuildRooms(defs);
        game::runCrypts(sc);
        CHECK(byId(other).job.kind != game::JobKind::TollBell && !game::cryptPower(sc, 3, game::CryptPower::Armour));
        game::hurtCreature(sc, target, 128);
        CHECK(target.life.health == 752);
        std::printf("crypt: exclusive toller, 20 dancers and guest released, map decoration retained; armour 120/128 then 128/128\n");
    }
    { // Different rooms can contribute to the same blow or fear share.
        const auto duel = [&](bool ring, int& blow, int& fear, int& rawThreat) -> int {
            game::World w;
            w.width = 40;
            w.height = 12;
            w.tiles.resize(w.width * w.height);
            for (auto& tile : w.tiles)
                tile.terrain = defs.terrain().findByName("Dirt Path")->id;
            w.players.emplace_back().id = 3;
            w.players.emplace_back().id = 4;
            const int kinds[] = {23, 44, 8, 42, 45, 16}; // strikes, threat, gate, target's courage, work
            for (int i = 0; i < int(std::size(kinds)); ++i)
                for (int y = 1; y <= 5; ++y)
                    for (int x = 1; x <= 5; ++x) {
                        auto& t = w.tile(6 * i + x, y);
                        t.terrain = defs.terrain().findByName("Crypt")->id;
                        t.owner = i == 4 ? 4 : 3;
                    }
            w.rebuildRooms(defs);
            game::Simulation sim(defs, w, 2);
            auto sc = sim.context();
            if (ring)
                for (int i = 0; i < int(std::size(kinds)); ++i) {
                    auto& c = w.spawnCreature(kinds[i], i == 4 ? 4 : 3, 1, 6 * i + 4, 3);
                    game::initHealth(sc, c);
                    CHECK(game::startCryptJob(sc, c, 3 * w.width + 6 * i + 4));
                }
            auto& imp = w.spawnCreature(sc.balance.workerCreature, 3, 1, 15, 9);
            game::initHealth(sc, imp);
            const int workTile = 9 * w.width + 15;
            w.tiles[workTile].health = 1;
            imp.job = game::Job{game::JobKind::Claim, workTile, workTile, 0};
            game::runWorkers(sc);
            CHECK(w.tiles[workTile].health - 1 == sc.balance.claimPerWork * (ring ? 4301 : 4096) / 4096);
            const auto attacker = w.creatures.size();
            const auto goblin = defs.creatures().findByName("Goblin")->id;
            w.spawnCreature(goblin, 3, 1, 8, 9);
            auto& b = w.spawnCreature(goblin, 4, 1, 8, 9);
            auto& a = w.creatures[attacker];
            game::initHealth(sc, a);
            game::initHealth(sc, b);
            ++b.position.x;
            a.motion.heading = 0;
            b.motion.heading = 3.14159265f;
            b.life.health = 1000;
            game::possessedStrike(sc, a);
            blow = 1000 - b.life.health;
            a.job.kind = game::JobKind::Fight;
            a.job.target = b.id;
            rawThreat = sc.statsOf(a).threat;
            game::runCombat(sc);
            fear = w.creatures.at(attacker + 1).fight.tempFear;
            return 0;
        };
        int plain = 0, enhanced = 0, baseFear = 0, fear = 0, threat = 0;
        CHECK(duel(false, plain, baseFear, threat) == 0 && duel(true, enhanced, fear, threat) == 0);
        CHECK(plain > 0 && enhanced == (plain * 110 / 100) * 115 / 100 && enhanced > plain);
        CHECK(threat > 0 && baseFear == threat && fear == ((threat * 13 / 10) * 14 / 10) * 9 / 10);
        std::printf("crypt duel: melee %d -> %d, fear %d -> %d\n", plain, enhanced, baseFear, fear);
    }
    // Room pieces as the original places them (0x4EDFC0): a 6x6 Torture Chamber
    // against rock gets on its 16 inner tiles only flat, turning wheels and
    // electric chairs; by its walls wheels, coals and water, one a tile, each
    // trough with a wheel above it. A 6x6 Prison's door and bolt stand in its
    // ring of bars, above its first top inner tile (0x4E32C0).
    {
        data::LevelData level;
        game::World w;
        CHECK(level.load(maps, "Level3", error) && game::World::fromLevel(defs, level, w, error));
        game::Simulation sim(defs, w, 2);
        const auto lay = [&](const char* name, int x0, int y0, int size = 6) {
            const std::uint8_t terrain = std::uint8_t(game::RoomRule::from(*defs.rooms().findByName(name)).terrain);
            for (int y = y0; y < y0 + size; ++y)
                for (int x = x0; x < x0 + size; ++x) { w.tile(x, y).terrain = terrain; w.tile(x, y).owner = 3; }
            w.rebuildRooms(defs);
            for (const game::Room& r : w.rooms)
                if (r.tiles.front() == y0 * w.width + x0) return game::roomObjects(w, sim.rules(), *defs.rooms().findByName(name), r);
            return std::vector<game::RoomObject>{};
        };
        // The bell needs a ring of eight *interior* tiles, not just eight Crypt tiles.
        for (int size : {3, 4, 5, 6}) {
            const auto pieces = lay("Crypt", 3, 3, size);
            int bells = 0;
            for (const auto& o : pieces) if (o.object == 142) {
                ++bells;
                CHECK(o.tile == 5 * w.width + 5);
            }
            CHECK(bells == (size >= 5 ? 1 : 0));
        }
        // Losing one shared interior slab invalidates all four possible bell sites
        // in this 6x6; restoring ownership must not leave a stale or duplicate bell.
        for (int owner : {4, 3}) {
            w.tile(5, 5).owner = owner;
            w.rebuildRooms(defs);
            const auto& crypt = w.rooms.at(std::size_t(w.tile(3, 3).roomIndex));
            const auto pieces = game::roomObjects(w, sim.rules(), *defs.rooms().findByName("Crypt"), crypt);
            CHECK(std::count_if(pieces.begin(), pieces.end(), [](const auto& o) { return o.object == 142; }) == (owner == 3));
        }
        const auto torture = lay("Torture Chamber", 3, 3);
        int centre = 0, flat = 0, chairs = 0, wall = 0, troughs = 0, wheelsAbove = 0;
        bool onlyCentreKinds = true;
        std::map<std::int32_t, int> wallTiles;
        for (const game::RoomObject& o : torture) {
            if (!o.wall) {
                ++centre;
                onlyCentreKinds = onlyCentreKinds && (o.object == 8 || o.object == 61);
                flat += o.object == 8 && o.tilt[0] != 0 && o.spin != 0;
                chairs += o.object == 61;
            } else {
                ++wall;
                troughs += o.object == 62 || o.object == 63;
                wheelsAbove += o.object == 8 && o.offset[2] < 0;
                if (o.object != 8 || o.offset[2] == 0) ++wallTiles[o.tile];
            }
        }
        bool onePerTile = true;
        for (const auto& [t, n] : wallTiles) onePerTile = onePerTile && n == 1;
        const auto prison = lay("Prison", 12, 3);
        std::int32_t door = -1;
        for (const game::RoomObject& o : prison) if (o.object == 109) door = o.tile;
        std::printf("room pieces: torture %d centre (%d flat wheels, %d chairs), %d by the walls (%d troughs); prison door at %d,%d\n",
                    centre, flat, chairs, wall, troughs, door % w.width, door / w.width);
        CHECK(centre == 16 && onlyCentreKinds && flat + chairs == 16 && chairs > 0 && wall > 0 && wheelsAbove >= troughs && onePerTile);
        CHECK(door == 3 * w.width + 13);  // the ring tile above (13,4), the first inner tile of the top row
        // Its bolt opens and shuts it (0x4E3680): a new prison is open; a click on the bolt shuts it.
        const auto prisonRoom = [&]() -> const game::Room& { return w.rooms[std::size_t(w.tile(13, 4).roomIndex)]; };
        const bool wasOpen = prisonRoom().open;
        sim.submit({game::Command::Kind::ToggleRoomSwitch, 3, 13, 3});
        sim.tick();
        const bool shut = !prisonRoom().open;
        sim.submit({game::Command::Kind::ToggleRoomSwitch, 3, 13, 4});  // not the bolt's tile
        sim.tick();
        std::printf("prison bolt: new %s, clicked %s\n", wasOpen ? "open" : "closed", shut ? "closed" : "open");
        CHECK(wasOpen && shut && !prisonRoom().open);
        // Its door (0x4E2940 / 0x4E29E0 / 0x4E2AC0): an imp just inside draws the bolt and opens the door;
        // with no imp there it shuts 2 s later.
        game::Creature& imp = w.spawnCreature(sim.balance().workerCreature, 3, 1, 13, 4);
        const game::EntityId impId = imp.id;
        for (int i = 0; i < 5; ++i) sim.tick();
        const bool opened = prisonRoom().open && prisonRoom().doorOpen();
        w.creatures.erase(std::remove_if(w.creatures.begin(), w.creatures.end(), [&](const game::Creature& c) { return c.id == impId; }), w.creatures.end());
        for (int i = 0; i < 3 * game::kTicksPerSecond; ++i) sim.tick();
        std::printf("prison door: %s for an imp, %s after\n", opened ? "opened" : "shut", prisonRoom().doorOpen() ? "open" : "shut");
        CHECK(opened && !prisonRoom().doorOpen() && prisonRoom().doorClosedAt > prisonRoom().doorOpenedAt);
        // A Graveyard's crypts (0x4DD5C0): tiles / 10 of them on interior tiles, no two touching, no tomb
        // stone under one; a body rotting there to the vampire's worth raises it at a crypt (0x4DD820).
        {
            const auto graveyard = lay("Graveyard", 3, 12);
            std::vector<std::int32_t> crypts, stones;
            for (const game::RoomObject& o : graveyard) (o.object == 75 ? crypts : stones).push_back(o.tile);
            bool apart = true, bare = true;
            for (std::size_t i = 0; i < crypts.size(); ++i) {
                for (std::size_t j = i + 1; j < crypts.size(); ++j)
                    apart = apart && std::max(std::abs(crypts[i] % w.width - crypts[j] % w.width), std::abs(crypts[i] / w.width - crypts[j] / w.width)) >= 2;
                bare = bare && std::find(stones.begin(), stones.end(), crypts[i]) == stones.end() &&
                       crypts[i] % w.width >= 4 && crypts[i] % w.width <= 7 && crypts[i] / w.width >= 13 && crypts[i] / w.width <= 16;
            }
            CHECK(crypts.size() >= 2 && crypts.size() <= 3 && apart && bare && !stones.empty());
            CHECK(game::roomObjects(w, sim.rules(), *defs.rooms().findByName("Graveyard"), w.rooms[std::size_t(w.tile(3, 12).roomIndex)]).size() == graveyard.size());
            sim.balance().vampireDecompose = 1;
            game::Body body;
            body.id = w.newId();
            body.creature = defs.creatures().findByName("Dwarf")->id;
            body.position = game::World::tileCenter(4, 13);
            body.rotsAt = w.tick + 1;
            w.bodies.push_back(body);
            const std::uint16_t vampire = sim.balance().graveyardCreature;
            const auto vampires = [&]() { return std::count_if(w.creatures.begin(), w.creatures.end(), [&](const game::Creature& c) { return c.definition == vampire && c.owner == 3; }); };
            const auto before = vampires();
            for (int i = 0; i < 4 && vampires() == before; ++i) sim.tick();
            std::int32_t risen = -1;
            for (const game::Creature& c : w.creatures) if (c.definition == vampire && c.owner == 3) risen = (c.position.y / game::kTile) * w.width + c.position.x / game::kTile;
            std::printf("graveyard: %zu crypts, %zu tomb stones on a 6x6; a vampire rose at %d,%d\n", crypts.size(), stones.size(), risen % w.width, risen / w.width);
            CHECK(vampires() == before + 1 && std::find(crypts.begin(), crypts.end(), risen) != crypts.end());
        }
        // Its prisoners walk about it, to its skulls, bones and lavatory (0x473350), and stay in.
        game::Creature& prisoner = w.spawnCreature(defs.creatures().findByName("Dwarf")->id, game::kGoodPlayer, 1, 14, 6);
        prisoner.captive.place = game::Creature::Captivity::Place::Prison;
        prisoner.captive.jailer = 3;
        prisoner.life.health = 100;
        const game::EntityId prisonerId = prisoner.id;
        const game::Fixed3 start = prisoner.position;
        bool moved = false, stayed = true;
        for (int i = 0; i < 20 * game::kTicksPerSecond; ++i) {
            sim.tick();
            for (const game::Creature& c : w.creatures)
                if (c.id == prisonerId) {
                    moved |= c.position.x != start.x || c.position.y != start.y;
                    stayed &= w.tile(c.position.x / game::kTile, c.position.y / game::kTile).roomIndex == w.tile(13, 4).roomIndex;
                }
        }
        std::printf("prisoner: %s, %s\n", moved ? "walked about" : "stood still", stayed ? "stayed in" : "left");
        CHECK(moved && stayed);
    }
    return 0;
}

int checkRoomSpark(Context& ctx) {
    [[maybe_unused]] auto& maps = ctx.maps;
    [[maybe_unused]] auto& defs = ctx.defs;
    [[maybe_unused]] auto& error = ctx.error;
    // A room's spark (0x4E7CD0) runs clockwise round its outline: in a 3x3
    // Library it passes every border tile, never the middle or outside, and
    // leaves a flame (effect 20) every other tick.
    {
        data::LevelData level;
        game::World w;
        CHECK(level.load(maps, "Level1", error) && game::World::fromLevel(defs, level, w, error));
        game::Simulation sim(defs, w, 4);
        const std::uint8_t library = defs.terrain().findByName("Library")->id;
        for (int y = 28; y <= 30; ++y)
            for (int x = 10; x <= 12; ++x) { w.tile(x, y).terrain = library; w.tile(x, y).owner = 3; }
        w.rebuildRooms(defs);
        const std::int32_t index = w.tile(10, 28).roomIndex;
        std::set<std::int32_t> visited;
        bool inside = true;
        int flames = 0;
        for (int i = 0; i < 200; ++i) {
            sim.tick();
            const game::Room& r = w.rooms[std::size_t(index)];
            visited.insert(r.spark.tile);
            inside = inside && w.tiles[std::size_t(r.spark.tile)].roomIndex == index;
            for (const auto& e : w.effects)
                if (e.effect == 20 && e.at.x / game::kTile >= 10 && e.at.x / game::kTile <= 12 && e.at.y / game::kTile >= 28 && e.at.y / game::kTile <= 30) ++flames;
            w.effects.clear();
        }
        std::printf("room spark: %zu tiles of a 3x3 library's outline, inside %d, %d flames in 200 ticks\n", visited.size(), int(inside), flames);
        CHECK(visited.size() == 8 && !visited.count(29 * w.width + 11) && inside && flames == 100);
    }
    return 0;
}

int checkLevelBooks(Context& ctx) {
    [[maybe_unused]] auto& maps = ctx.maps;
    [[maybe_unused]] auto& defs = ctx.defs;
    [[maybe_unused]] auto& error = ctx.error;
    // Spell books and crates laid on a level hold what the loader gives them
    // (0x520CE5: flag 0x8 its keeper spell, 0x10 a door or trap): Hopping's 8
    // books, Level6b's 37 crates. An imp takes a book lying on its keeper's
    // land to a Library shelf, where its spell becomes available (0x4E12A0).
    {
        data::LevelData level;
        game::World w;
        CHECK(level.load(maps, "Hopping", error) && game::World::fromLevel(defs, level, w, error));
        int books = 0;
        for (const game::Object& o : w.objects) books += o.book.kind == 4 && o.book.id != 0;
        data::LevelData crates;
        game::World wc;
        CHECK(crates.load(maps, "Level6b", error) && game::World::fromLevel(defs, crates, wc, error));
        int armed = 0;
        for (const game::Object& o : wc.objects) armed += o.crate.is;
        std::printf("level books and crates: Hopping %d books, Level6b %d crates\n", books, armed);
        CHECK(books == 8 && armed == 37);
    }
    {
        data::LevelData level;
        game::World w;
        CHECK(level.load(maps, "Level1", error) && game::World::fromLevel(defs, level, w, error));
        w.heroParties.clear();
        w.scriptData = data::TriggerScript{};
        game::Simulation sim(defs, w, 12);
        const std::uint8_t library = defs.terrain().findByName("Library")->id, path = defs.terrain().findByName("Claimed Path")->id;
        for (int y = 28; y <= 30; ++y)
            for (int x = 10; x <= 12; ++x) { w.tile(x, y).terrain = library; w.tile(x, y).owner = 3; }
        w.tile(14, 29).terrain = path;
        w.tile(14, 29).owner = 3;
        w.tile(13, 29).terrain = path;
        w.tile(13, 29).owner = 3;
        w.rebuildRooms(defs);
        const data::ResearchEntry spell = sim.balance().variables.researchOrder().front();
        data::setAvailability(w.availability, data::AvailabilityKind::Spell, 3, spell.id, data::AvailabilityValue::Researchable);
        game::Object book;
        book.id = w.newId();
        book.definition = 4;  // Spell Book
        book.owner = game::kNeutralPlayer;
        book.position = game::World::tileCenter(14, 29);
        book.book = {4, std::uint8_t(spell.id)};
        w.objects.push_back(book);
        int imps = 0;
        for (const game::Creature& c : w.creatures) imps += c.owner == 3 && c.definition == sim.balance().workerCreature;
        if (imps == 0) w.spawnCreature(sim.balance().workerCreature, 3, 1, 13, 29);
        bool got = false;
        for (int i = 0; i < 90 * game::kTicksPerSecond && !got; ++i) {
            sim.tick();
            got = data::availabilityOf(w.availability, data::AvailabilityKind::Spell, 3, spell.id) == data::AvailabilityValue::Available;
        }
        std::printf("level books: an imp shelved a book, its spell available %d\n", int(got));
        CHECK(got);
        // A special box (Mana Boost, object 122) on its land goes to a shelf as well (0x466F30), the keeper's there.
        game::Object box;
        box.id = w.newId();
        box.definition = 122;
        box.owner = game::kNeutralPlayer;
        box.position = game::World::tileCenter(14, 29);
        w.objects.push_back(box);
        bool shelvedBox = false;
        for (int i = 0; i < 90 * game::kTicksPerSecond && !shelvedBox; ++i) {
            sim.tick();
            for (const game::Object& o : w.objects)
                shelvedBox |= o.id == box.id && o.owner == 3 && o.carriedBy == 0 && w.tile(o.position.x / game::kTile, o.position.y / game::kTile).terrain == library;
        }
        std::printf("level specials: an imp shelved a special box %d\n", int(shelvedBox));
        CHECK(shelvedBox);
    }
    return 0;
}

int checkCreatureWork(Context& ctx) {
    [[maybe_unused]] auto& maps = ctx.maps;
    [[maybe_unused]] auto& defs = ctx.defs;
    [[maybe_unused]] auto& error = ctx.error;
    // Work (Work.cpp): a Goblin (happy job: train) trains to level 2 in a
    // Training Room for gold, its experience restarting at 0; a Warlock (happy
    // job: research) researches the first Researchable order entry in a 3x3
    // Library: its book lands on the middle shelf and makes it Available;
    // selling that tile loses the book and the spell (0x4e0870 / 0x4e1590).
    {
        data::LevelData level;
        game::World w;
        CHECK(level.load(maps, "Level1", error) && game::World::fromLevel(defs, level, w, error));
        w.scriptData = data::TriggerScript{};
        w.heroParties.clear();
        w.script.portalsOpen = false; // the two test creatures share one dummy; no third trainee
        game::GameOverrides o;
        o.creatures = {{"Warlock", "research_per_second", 400},  // 1000 points in 2.5 s
                       {"Goblin", "happy_job1_mood", 10}, {"Warlock", "happy_job2_mood", 10}};  // their training entries (below)
        game::Simulation sim(defs, w, 8, o);
        sim.balance().everythingAvailable = true;
        sim.addGold(3, 10000);
        const std::uint8_t claimedPath = defs.terrain().findByName("Claimed Path")->id;
        std::vector<std::pair<int, int>> floor;
        for (int y = 0; y < w.height; ++y)
            for (int x = 0; x < w.width; ++x)
                if (w.tile(x, y).owner == 3 && w.tile(x, y).terrain == claimedPath && w.tile(x, y).roomIndex < 0) floor.push_back({x, y});
        CHECK(floor.size() >= 4);
        const auto isFloor = [&](int x, int y) { return std::find(floor.begin(), floor.end(), std::make_pair(x, y)) != floor.end(); };
        int lx = -1, ly = -1;  // a 3x3 block of free floor for the library
        for (const auto& [x, y] : floor) {
            bool all = true;
            for (int dy = 0; dy < 3; ++dy) for (int dx = 0; dx < 3; ++dx) all = all && isFloor(x + dx, y + dy);
            if (all) { lx = x; ly = y; break; }
        }
        if (lx < 0) {  // none: open one up from the first floor tile, clear of the heart and other rooms
            for (const auto& [x, y] : floor) {
                bool free = true;
                for (int dy = 0; dy < 3; ++dy)
                    for (int dx = 0; dx < 3; ++dx)
                        free = free && w.inside(x + dx, y + dy) && w.tile(x + dx, y + dy).roomIndex < 0;
                if (free) { lx = x; ly = y; break; }
            }
            for (int dy = 0; dy < 3 && lx >= 0; ++dy)
                for (int dx = 0; dx < 3; ++dx) {
                    w.tile(lx + dx, ly + dy).terrain = claimedPath;
                    w.tile(lx + dx, ly + dy).owner = 3;
                    floor.push_back({lx + dx, ly + dy});
                }
        }
        CHECK(lx >= 0);
        // A 3x3 Training Room beside it (its middle tile holds the dummy the goblin stands at, state 108).
        int tx = -1, ty = -1;
        for (const auto& [x, y] : floor) {
            bool free = true;
            for (int dy = 0; dy < 3; ++dy)
                for (int dx = 0; dx < 3; ++dx)
                    free = free && isFloor(x + dx, y + dy) && (x + dx < lx || x + dx > lx + 2 || y + dy < ly || y + dy > ly + 2) &&
                           (x + dx < lx - 1 || x + dx > lx + 3 || y + dy < ly - 1 || y + dy > ly + 3);
            if (free) { tx = x; ty = y; break; }
        }
        if (tx < 0) {  // none: lay one beside the library
            tx = lx + 4;
            ty = ly;
            for (int dy = 0; dy < 3; ++dy)
                for (int dx = -1; dx < 3; ++dx) {
                    w.tile(tx + dx, ty + dy).terrain = claimedPath;
                    w.tile(tx + dx, ty + dy).owner = 3;
                }
        }
        const std::uint8_t trainingTerrain = std::uint8_t(game::RoomRule::from(*defs.rooms().find(sim.balance().trainingRoom)).terrain);
        for (int dy = 0; dy < 3; ++dy)  // laid as it stands (the stores hold only so much gold)
            for (int dx = 0; dx < 3; ++dx) {
                w.tile(tx + dx, ty + dy).terrain = trainingTerrain;
                w.tile(tx + dx, ty + dy).owner = 3;
            }
        w.rebuildRooms(defs);
        for (int dy = 0; dy < 3; ++dy)
            for (int dx = 0; dx < 3; ++dx) sim.submit({game::Command::Kind::PlaceRoom, 3, lx + dx, ly + dy, sim.balance().libraryRoom});
        const auto spawn = [&](std::uint16_t def) {
            game::Creature c;
            c.id = w.newId();
            c.definition = def;
            c.owner = 3;
            c.position = game::World::tileCenter(16, 28);
            c.previous = c.position;
            w.creatures.push_back(c);
            return c.id;
        };
        const game::EntityId goblin = spawn(7), warlock = spawn(5);
        const data::ResearchEntry first = sim.balance().variables.researchOrder().front();
        data::setAvailability(w.availability, data::AvailabilityKind::Spell, 3, first.id, data::AvailabilityValue::Researchable);
        const auto find = [&](game::EntityId id) -> const game::Creature* {
            for (const game::Creature& c : w.creatures) if (c.id == id) return &c;
            return nullptr;
        };
        const std::int64_t goldBefore = w.player(3)->gold;
        bool trained = false, researched = false, sawTraining = false, sawResearch = false, atDummy = false;
        std::uint64_t levelAt = 0;
        for (int i = 0; i < 420 * game::kTicksPerSecond && !(trained && researched); ++i) {  // a goblin may wander between sessions
            sim.tick();
            sawTraining |= find(goblin)->job.kind == game::JobKind::Train;
            if (const game::Creature* g = find(goblin); g->job.kind == game::JobKind::Train && g->motion.activity == game::Activity::Idle) {
                // at the dummy: off its tile's centre, in that tile, facing it
                const game::Fixed3 dummy = game::World::tileCenter(tx + 1, ty + 1);
                CHECK(g->job.tile == (ty + 1) * w.width + tx + 1 && g->job.atSpot);
                if (g->position.x == g->job.spot.x && g->position.y == g->job.spot.y) {
                    atDummy = true;
                    CHECK(g->position.x / game::kTile == tx + 1 && g->position.y / game::kTile == ty + 1 &&
                          (g->position.x != dummy.x || g->position.y != dummy.y));
                }
            }
            sawResearch |= find(warlock)->job.kind == game::JobKind::Research;
            // Training raises a level. The warlock trains too (its list's 10%, and with nothing left to
            // research the list's next job that starts, 0x4780E0), and the room has one dummy.
            for (const game::EntityId id : {goblin, warlock})
                if (!trained && find(id)->level == 2) { trained = true; levelAt = w.tick; CHECK(find(id)->life.experience < 100); }
            researched = data::availabilityOf(w.availability, data::AvailabilityKind::Spell, 3, first.id) == data::AvailabilityValue::Available;
        }
        CHECK(sawTraining && atDummy && sawResearch && trained && researched && w.player(3)->researchDone >= 1);
        CHECK(std::any_of(w.notices.begin(), w.notices.end(), [](const game::World::Notice& n) {
            return n.to == 3 && n.message == game::PlayerMessage::kResearched;  // "research complete" (0x16)
        }));
        const bool paidForTraining = w.player(3)->gold < goldBefore;  // before the gold the next check adds
        {
            // Work has no clock (MINIMUM_JOB_DURATION_SECONDS is never read in the original): the one at the
            // dummy stays there well past it, until a need takes it - tired, it leaves to make its home in
            // the Lair (0x46F390), sleeps what it owes itself there and gets up.
            sim.addGold(3, 20000);
            const auto fresh = [&] {  // level 1 again: under the training cap
                for (const game::EntityId id : {goblin, warlock})
                    for (game::Creature& c : w.creatures) if (c.id == id) { c.level = 1; c.life.experience = 0; }
            };
            fresh();
            game::EntityId trainer = 0;
            int streak = 0;
            for (int i = 0; i < 90 * game::kTicksPerSecond; ++i) {
                sim.tick();
                for (const game::EntityId id : {goblin, warlock})
                    if (find(id)->job.kind == game::JobKind::Train && find(id)->motion.activity == game::Activity::Idle) {
                        if (trainer != id) { trainer = id; streak = 0; }
                        ++streak;
                    }
            }
            CHECK(trainer != 0 && streak > 3 * sim.balance().minimumJobSeconds * game::kTicksPerSecond);
            game::Creature* t = nullptr;
            for (game::Creature& c : w.creatures) if (c.id == trainer) t = &c;
            {  // A happy job's own mood value (10 here, a mod's): unread as in the original, until
               // [policy] job_mood_scale gives it a use - that much x the scale off every anger a second.
                t->life.anger[std::size_t(game::Anger::Other)] = 6000;
                for (int i = 0; i < 3 * game::kTicksPerSecond; ++i) sim.tick();
                const std::int32_t unread = find(trainer)->life.anger[std::size_t(game::Anger::Other)];
                sim.balance().policy.jobMoodScale = 100;
                for (int i = 0; i < 3 * game::kTicksPerSecond; ++i) sim.tick();
                const std::int32_t eased = find(trainer)->life.anger[std::size_t(game::Anger::Other)];
                sim.balance().policy.jobMoodScale = 0;
                std::printf("work: a job's mood value: anger 6000 -> %d unread, -> %d at scale 100 (3 s each)\n", unread, eased);
                CHECK(find(trainer)->job.kind == game::JobKind::Train && unread == 6000 && eased == 3000);
                for (game::Creature& c : w.creatures) if (c.id == trainer) { c.life.anger[std::size_t(game::Anger::Other)] = 0; t = &c; }
            }
            int bedAt = -1;  // a Lair of one tile on the keeper's path: it has no bed yet
            for (std::size_t k = 0; k < w.tiles.size() && bedAt < 0; ++k)
                if (w.tiles[k].owner == 3 && w.tiles[k].roomIndex < 0 && !w.tiles[k].heartCore && !sim.rules()[w.tiles[k].terrain].solid) bedAt = int(k);
            CHECK(bedAt >= 0);
            sim.submit({game::Command::Kind::PlaceRoom, 3, bedAt % w.width, bedAt / w.width, sim.balance().lairRoom});
            sim.tick();
            for (game::Creature& c : w.creatures) if (c.id == trainer) t = &c;
            t->life.sleepNeeded = 4 * game::kTicksPerSecond;
            t->life.health = sim.stats(t->definition, t->level).hp;
            int toBed = -1, slept = 0, back = -1;
            for (int i = 0; i < 60 * game::kTicksPerSecond && back < 0; ++i) {
                sim.tick();
                const game::Creature* c = find(trainer);
                if (toBed < 0 && c->job.kind == game::JobKind::Sleep) toBed = i;
                slept += c->job.kind == game::JobKind::Sleep && c->motion.activity == game::Activity::Idle;
                if (toBed >= 0 && slept > 0 && c->job.kind != game::JobKind::Sleep) back = i;  // up again (the dummy may be taken by now)
            }
            std::printf("work: at the dummy %d s on end; tired, it was in its new bed after %d ticks, slept %d and was up at %d\n",
                        streak / game::kTicksPerSecond, toBed, slept, back);
            CHECK(toBed >= 0 && slept >= 4 * game::kTicksPerSecond - 1 && slept <= 4 * game::kTicksPerSecond + 1 && back > toBed &&
                  find(trainer)->life.sleepNeeded == 0 && find(trainer)->life.lairTile == bedAt);
            fresh();
        }
        {  // capacity: its pieces of the room's object kinds - the inner tile's bookcase and the books by
           // its walls - plus 1 (CRoom +0x67, 0x4E3ED0), what PLAYER_ROOM_FURNITURE sums
            const game::Room* lib = nullptr;
            for (const game::Room& r : w.rooms) if (r.owner == 3 && r.definition == sim.balance().libraryRoom) lib = &r;
            const data::Definition* libDef = defs.rooms().find(sim.balance().libraryRoom);
            const auto pieces = lib ? game::roomFurniture(w, sim.rules(), *libDef, *lib) : std::vector<game::Furniture>{};
            const int cases = int(std::count_if(pieces.begin(), pieces.end(), [](const game::Furniture& f) { return !f.wall; }));
            std::printf("library 3x3: %zu pieces (%d bookcases), capacity %d\n", pieces.size(), cases,
                        lib ? game::roomCapacity(w, sim.rules(), *libDef, *lib, sim.balance().behaviourOf(sim.balance().libraryRoom)) : -1);
            CHECK(lib != nullptr && lib->tiles.size() == 9 && cases == 1 &&
                  game::roomCapacity(w, sim.rules(), *libDef, *lib, sim.balance().behaviourOf(sim.balance().libraryRoom)) ==
                      int(pieces.size()) + 1);
        }
        {  // set down in a room: its work there (0x4E8DA0)
            const auto drop = [&](game::EntityId id, int x, int y) -> const game::Creature* {
                const auto it = std::find_if(w.creatures.begin(), w.creatures.end(), [&](const game::Creature& c) { return c.id == id; });
                if (it == w.creatures.end()) return nullptr;
                w.player(3)->hand.push_back(*it);
                w.creatures.erase(it);
                sim.submit({game::Command::Kind::Drop, 3, x, y});
                sim.tick();
                for (const game::Creature& c : w.creatures) if (c.id == id) return &c;
                return nullptr;
            };
            // Research is all done here: the Warlock refuses the Library and is not dazed either.
            const game::Creature* wl = drop(warlock, lx + 1, ly + 1);
            CHECK(wl != nullptr && wl->job.kind != game::JobKind::Research && !wl->frozen(w.tick));
            // (it would take the one dummy itself, its list's next job: out of the way)
            w.creatures.erase(std::remove_if(w.creatures.begin(), w.creatures.end(), [&](const game::Creature& c) { return c.id == warlock; }), w.creatures.end());
            std::int32_t pit = -1;
            for (const game::Room& r : w.rooms) if (r.owner == 3 && r.definition == sim.balance().trainingRoom) pit = r.tiles.front();
            sim.addGold(3, 5000);
            const game::Creature* gb = drop(goblin, pit % w.width, pit / w.width);
            // to the dummy nearest, not the tile it landed on (state 108 from the drop, 0x4F2FF0)
            CHECK(pit >= 0 && gb != nullptr && gb->job.kind == game::JobKind::Train && gb->job.tile == (ty + 1) * w.width + tx + 1 && !gb->frozen(w.tick));
            // The hand's job is remembered (state +0x6E): no need takes it for 5 s, and taken off its
            // work it goes back to training before its own choice.
            CHECK(gb->life.handJob != 0 && gb->life.droppedAt == w.tick - 1);
            for (game::Creature& c : w.creatures)
                if (c.id == goblin) { c.job = game::Job{}; c.job.nextWork = w.tick; c.life.lastMoodPick = w.tick; c.motion.path.clear(); c.motion.activity = game::Activity::Idle; }
            bool back = false;
            for (int i = 0; i < 2 * game::kTicksPerSecond && !back; ++i) {
                sim.tick();
                for (const game::Creature& c : w.creatures) back |= c.id == goblin && c.job.kind == game::JobKind::Train;
            }
            CHECK(back);
            // Set down in a room with no job for it (a Treasury, the heart's ring): it looks about, idle 1 over and over for
            // 50 turns (state 0xFA), not stunned and not choosing work meanwhile.
            std::int32_t vault = -1;
            for (const game::Room& r : w.rooms)  // or its heart's ring, a room with no job either
                if (r.owner == 3 && (r.definition == sim.balance().treasuryRoom || r.definition == sim.balance().heartRoom))
                    for (const std::int32_t t : r.tiles) if (!w.tiles[std::size_t(t)].heartCore) vault = t;
            CHECK(vault >= 0);
            {
                const game::Creature* looks = drop(goblin, vault % w.width, vault / w.width);
                CHECK(looks != nullptr && looks->motion.fidget == game::CreatureMotion::Settle && !looks->stunned(w.tick) &&
                      looks->job.kind == game::JobKind::None && looks->job.nextWork > w.tick + 11 * game::kTicksPerSecond);
            }
        }
        {  // a loose book on the keeper's floor: an imp takes it to a Library shelf, where it joins (job 8, 0x46B9C0)
            std::int32_t at = -1;
            for (const auto& f : floor)
                if (w.tile(f.first, f.second).roomIndex < 0 && w.tile(f.first, f.second).owner == 3) { at = f.second * w.width + f.first; break; }
            CHECK(at >= 0);
            game::Object book;
            book.id = w.newId();
            book.definition = 1;
            book.owner = game::kNeutralPlayer;
            book.position = game::World::tileCenter(at % w.width, at / w.width);
            book.book = {1, std::uint8_t(sim.balance().guardRoom)};
            w.objects.push_back(book);
            const game::EntityId bookId = book.id;
            bool carried = false;
            const game::Object* placed = nullptr;
            for (int i = 0; i < 90 * game::kTicksPerSecond; ++i) {
                sim.tick();
                placed = nullptr;
                for (const game::Object& o : w.objects) if (o.id == bookId) placed = &o;
                carried |= placed != nullptr && placed->carriedBy != 0;
                if (placed != nullptr && placed->owner == 3) break;
            }
            const std::int32_t on = placed ? (placed->position.y / game::kTile) * w.width + placed->position.x / game::kTile : -1;
            CHECK(carried && placed != nullptr && placed->owner == 3 && on >= 0 && w.tiles[on].roomIndex >= 0 &&
                  w.rooms[w.tiles[on].roomIndex].definition == sim.balance().libraryRoom);
        }
        CHECK(paidForTraining);  // training cost
        int books = 0;
        for (const game::Object& ob : w.objects)
            books += ob.book.kind == 4 && ob.book.id == first.id && ob.owner == 3 && ob.position.x / game::kTile == lx + 1 &&
                     ob.position.y / game::kTile == ly + 1;
        CHECK(books == 1);
        sim.submit({game::Command::Kind::SellRoom, 3, lx + 1, ly + 1, 0});
        for (int i = 0; i < 2 * game::kTicksPerSecond; ++i) sim.tick();
        const bool lost = data::availabilityOf(w.availability, data::AvailabilityKind::Spell, 3, first.id) == data::AvailabilityValue::Researchable;
        CHECK(lost);
        std::printf("work: goblin level 2 at tick %llu, spell %u researched onto a shelf and lost with it, gold spent %lld\n",
                    static_cast<unsigned long long>(levelAt), first.id, static_cast<long long>(goldBefore - w.player(3)->gold));
    }
    {
        // A mod's door and trap ([new_doors.*], [new_traps.*]): the base's record with its own name,
        // picture, meshes and numbers; every keeper may make them; a bad shot name stops the load.
        data::GameDefinitions extended = defs;
        game::GameOverrides mod;
        game::GameOverrides::NewDefence frost, iron;
        frost.name = "Frost Trap";
        frost.base = "Freeze Trap";
        frost.titleText = 0xFE00;
        frost.icon = "gui\\traps\\frost";
        frost.artFrom = "Trap_";  // as the record spells it (Trap_Freeze): prefixes match case
        frost.artTo = "Frost_";
        frost.keys = {{"health", "777"}, {"gold_cost", "321"}, {"recharge_x4096", "8192"}, {"shot", "Fireball"}};
        iron.door = true;
        iron.name = "Iron Door";
        iron.base = "Steel Door";
        iron.artFrom = "DOOR_";
        iron.artTo = "IRON_";
        iron.keys = {{"health", "4321"}, {"manufacture_points", "99"}};
        mod.newDefences = {frost, iron};
        std::vector<std::string> unknownKeys;
        CHECK(game::addNewDefinitions(extended, mod, error, &unknownKeys) && unknownKeys.empty());
        const data::Definition *trap = extended.traps().findByName("Frost Trap"), *door = extended.doors().findByName("Iron Door");
        const data::Definition* fireball = extended.bank(data::DefinitionKind::Shots).findByName("Fireball");
        CHECK(trap != nullptr && door != nullptr && fireball != nullptr);
        if (trap != nullptr && door != nullptr && fireball != nullptr) {
            const game::TrapRule tr = game::TrapRule::from(*trap);
            const game::DoorRule dr = game::DoorRule::from(*door);
            const game::TrapRule base = game::TrapRule::from(*extended.traps().findByName("Freeze Trap"));
            CHECK(tr.id == trap->id && tr.health == 777 && tr.goldCost == 321 && tr.rechargeTicksX4096 == 8192 && tr.shot == fireball->id &&
                  tr.crateObject == base.crateObject && data::le16(trap->raw.data() + 510) == 0xFE00 &&
                  data::fixedString(trap->raw.data() + 116, 64) == "gui\\traps\\frost" &&
                  data::fixedString(trap->raw.data() + 0x20, 64) == "Frost_Freeze");
            CHECK(dr.id == door->id && dr.health == 4321 && dr.manufacturePoints == 99 && data::fixedString(door->raw.data() + 0x248, 32).rfind("IRON_", 0) == 0);
            data::LevelData level;
            game::World w;
            CHECK(level.load(maps, "Small", error) && game::World::fromLevel(extended, level, w, error));
            w.scriptData = data::TriggerScript{};
            game::Simulation sim(extended, w, 11, mod);
            CHECK(sim.balance().traps.count(std::uint8_t(trap->id)) && sim.balance().doors.count(std::uint8_t(door->id)));
            CHECK(data::availabilityOf(w.availability, data::AvailabilityKind::Trap, 3, trap->id) == data::AvailabilityValue::Available &&
                  data::availabilityOf(w.availability, data::AvailabilityKind::Door, 4, door->id) == data::AvailabilityValue::Available);
        }
        data::GameDefinitions again = defs;
        game::GameOverrides bad;
        game::GameOverrides::NewDefence wrong = frost;
        wrong.keys = {{"shot", "No Such Shot"}};
        bad.newDefences = {wrong};
        CHECK(!game::addNewDefinitions(again, bad, error));
        std::printf("rooms: a mod's trap and door (Frost Trap, Iron Door): their records, made by every keeper\n");
    }
    {
        // A mod's room ([new_rooms.*]): the base's record with a terrain of its own, its base's
        // behaviour until its own keys say otherwise, every keeper may build it, and a need that
        // names it sends creatures there.
        data::GameDefinitions extended = defs;
        game::GameOverrides mod;
        game::GameOverrides::NewRoom bath;
        bath.name = "Bathhouse";
        bath.base = "Temple";
        bath.titleText = 0xF800;
        bath.cost = 150;
        bath.icon = "gui\\rooms\\bath";
        mod.newRooms = {bath};
        mod.rules = {{"rooms", "Bathhouse", "tint", 0xFFB070, {}}, {"rooms", "Bathhouse", "drop", 0, {}}};
        game::GameOverrides::Need soak;
        soak.key = "bath";
        soak.room = "Bathhouse";
        soak.numbers = {{"every_seconds", 10}, {"stay_seconds", 3}, {"heal_percent", 20}};
        mod.needs = {soak};
        CHECK(game::addNewDefinitions(extended, mod, error));
        const data::Definition* room = extended.rooms().findByName("Bathhouse");
        const data::Definition* temple = extended.rooms().findByName("Temple");
        CHECK(room != nullptr && temple != nullptr && room->id != temple->id && room->raw[0x394] != temple->raw[0x394]);
        const data::Definition* ground = room ? extended.terrain().find(room->raw[0x394]) : nullptr;
        CHECK(ground != nullptr && ground->name == "Bathhouse" && game::RoomRule::from(*room).cost == 150 &&
              data::le16(room->raw.data() + 886) == 0xF800 && data::fixedString(room->raw.data() + 0x20, 64) == "gui\\rooms\\bath");
        data::LevelData level;
        game::World w;
        CHECK(level.load(maps, "Small", error) && game::World::fromLevel(extended, level, w, error));
        w.scriptData = data::TriggerScript{};
        game::Simulation sim(extended, w, 11, mod);
        CHECK(sim.unknownOverrides().empty());
        const game::RoomBehaviour& behaviour = sim.balance().behaviourOf(room->id);
        CHECK(behaviour.tint == 0xFFB070 && behaviour.drop == game::RoomBehaviour::Drop::None &&
              behaviour.capacity == sim.balance().behaviourOf(temple->id).capacity && sim.balance().behaviourOf(temple->id).tint == 0xFFFFFF);
        CHECK(data::availabilityOf(w.availability, data::AvailabilityKind::Room, 3, room->id) == data::AvailabilityValue::Available &&
              data::availabilityOf(w.availability, data::AvailabilityKind::Room, 4, room->id) == data::AvailabilityValue::Available);
        sim.tick();
        sim.addGold(3, 5000);
        std::vector<std::int32_t> site;  // three tiles of the wall under the keeper's heart, opened and claimed
        const std::uint8_t claimed = extended.terrain().findByName("Claimed Path")->id;
        for (std::size_t t = std::size_t(w.width); t + 3 < w.tiles.size() && site.empty(); ++t)
            if (w.tiles[t].owner == 3 && w.tiles[t].roomIndex < 0 && w.tiles[t - std::size_t(w.width)].roomIndex >= 0 &&
                w.tiles[t + 2].owner == 3 && w.tiles[t + 2 - std::size_t(w.width)].roomIndex >= 0)
                site = {std::int32_t(t), std::int32_t(t) + 1, std::int32_t(t) + 2};
        for (const std::int32_t t : site) w.tiles[std::size_t(t)].terrain = claimed;
        w.rebuildRooms(extended);
        CHECK(site.size() == 3);
        const std::int64_t before = w.player(3)->gold;
        for (const std::int32_t t : site) sim.submit({game::Command::Kind::PlaceRoom, 3, t % w.width, t / w.width, room->id});
        sim.tick();
        int built = 0;
        for (const game::Room& r : w.rooms) built += r.owner == 3 && r.definition == room->id ? int(r.tiles.size()) : 0;
        CHECK(built == 3 && w.tiles[std::size_t(site[0])].terrain == room->raw[0x394] && before - w.player(3)->gold == 450);
        const std::uint16_t goblin = extended.creatures().findByName("Goblin")->id;
        const game::EntityId gid = w.spawnCreature(goblin, 3, 1, site[0] % w.width, site[0] / w.width).id;
        sim.tick();
        const auto get = [&](game::EntityId id) { for (game::Creature& c : w.creatures) if (c.id == id) return &c; return static_cast<game::Creature*>(nullptr); };
        const std::int32_t hp = sim.stats(goblin, 1).hp;
        get(gid)->life.health = hp / 2;
        int visits = 0;
        bool there = false;
        game::JobKind last = game::JobKind::None;
        for (int i = 0; i < 30 * game::kTicksPerSecond; ++i) {
            sim.tick();
            const game::Creature* g = get(gid);
            visits += g->job.kind == game::JobKind::Need && last != game::JobKind::Need;
            if (g->job.kind == game::JobKind::Need && g->motion.activity != game::Activity::Walking) {
                const std::int32_t at = (g->position.y / game::kTile) * w.width + g->position.x / game::kTile;
                there |= w.tiles[std::size_t(at)].terrain == room->raw[0x394];
            }
            last = g->job.kind;
        }
        std::printf("new room: Bathhouse id %d on terrain %d, 3 tiles for %lld gold; a goblin bathed %d times in 30 s, health %d -> %d\n", room->id,
                    room->raw[0x394], static_cast<long long>(before - w.player(3)->gold), visits, hp / 2, get(gid)->life.health);
        CHECK(visits >= 1 && there && get(gid)->life.health >= hp / 2 + hp / 5);
        {
            // ... and one that does its base's work (`works`): an Archive made from the Library is
            // researched in, and counts as a library for what asks (Balance::kindOf); the
            // Bathhouse, made without, is no Temple.
            data::GameDefinitions more = defs;
            game::GameOverrides lib;
            game::GameOverrides::NewRoom archive;
            archive.name = "Archive";
            archive.base = "Library";
            archive.works = true;
            lib.newRooms = {archive, bath};
            CHECK(game::addNewDefinitions(more, lib, error));
            const data::Definition* a = more.rooms().findByName("Archive");
            data::LevelData level2;
            game::World w2;
            CHECK(a != nullptr && level2.load(maps, "Small", error) && game::World::fromLevel(more, level2, w2, error));
            w2.scriptData = data::TriggerScript{};
            game::Simulation sim2(more, w2, 13, lib);
            CHECK(sim2.balance().kindOf(a->id) == sim2.balance().libraryRoom &&
                  sim2.balance().kindOf(more.rooms().findByName("Bathhouse")->id) != sim2.balance().templeRoom);
            sim2.tick();
            std::vector<std::int32_t> row;  // a 3x3 Archive on the ground under the heart's wall (a Library needs an inner tile for its bookcase)
            int bottom = 0, left = w2.width;
            for (std::size_t t = 0; t < w2.tiles.size(); ++t)
                if (w2.tiles[t].owner == 3) { bottom = std::max(bottom, int(t) / w2.width); left = std::min(left, int(t) % w2.width); }
            for (int y = bottom + 1; y <= bottom + 3; ++y)
                for (int x = left + 1; x <= left + 3; ++x) row.push_back(y * w2.width + x);
            for (const std::int32_t t : row) {
                w2.tiles[std::size_t(t)].terrain = std::uint8_t(game::RoomRule::from(*a).terrain);
                w2.tiles[std::size_t(t)].owner = 3;
            }
            w2.rebuildRooms(more);
            CHECK(row.size() == 9 && w2.tiles[std::size_t(row[4])].roomIndex >= 0);
            const data::ResearchEntry first = sim2.balance().variables.researchOrder().front();
            data::setAvailability(w2.availability, data::AvailabilityKind::Spell, 3, first.id, data::AvailabilityValue::Researchable);
            const std::uint16_t warlock = more.creatures().findByName("Warlock")->id;
            w2.spawnCreature(warlock, 3, 1, row[4] % w2.width, row[4] / w2.width);
            const std::int64_t before = w2.player(3)->researchPoints;
            int researching = 0;
            for (int i = 0; i < 40 * game::kTicksPerSecond; ++i) {
                sim2.tick();
                for (const game::Creature& c : w2.creatures) researching += c.definition == warlock && c.job.kind == game::JobKind::Research;
            }
            std::printf("new room: an Archive (the Library's work): a warlock researched there %d ticks of 40 s, points %lld -> %lld\n", researching,
                        static_cast<long long>(before), static_cast<long long>(w2.player(3)->researchPoints));
            CHECK(researching > 10 * game::kTicksPerSecond && (w2.player(3)->researchPoints > before || w2.player(3)->researchDone > 0));
        }
        game::GameOverrides bad;
        game::GameOverrides::NewRoom none;
        none.name = "Nowhere";
        none.base = "No Such Room";
        bad.newRooms = {none};
        data::GameDefinitions again = defs;
        CHECK(!game::addNewDefinitions(again, bad, error));
    }
    return 0;
}

}  // namespace core_check
