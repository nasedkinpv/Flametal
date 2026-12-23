#include "Checks.h"
#include "dk2_game/WorkerTrace.h"

namespace core_check {

int checkWorkerMining(Context& ctx) {
    [[maybe_unused]] auto& maps = ctx.maps;
    [[maybe_unused]] auto& defs = ctx.defs;
    [[maybe_unused]] auto& error = ctx.error;
    // Workers on Level1 with the original-derived rates.
    {
        data::LevelData level;
        game::World w;
        CHECK(level.load(maps, "Level1", error) && game::World::fromLevel(defs, level, w, error));
        game::Simulation sim(defs, w, 3);
        const game::TerrainRules& rules = sim.rules();
        const game::Balance& bal = sim.balance();
        CHECK(bal.workerCreature == 1 && bal.workPeriodTicks == 5);
        CHECK(bal.claimPerWork == 206 && bal.digGoldPerWork == 75 && bal.digRockPerWork == 1250);
        CHECK(bal.digOwnedWallPerWork == 32 && bal.treasuryPerTile == 3000);
        const game::TerrainRule& goldRule = rules[defs.terrain().findByName("Gold")->id];
        CHECK(goldRule.goldWorth(660) == 3000 && goldRule.goldWorth(585) == 2659 && goldRule.goldWorth(60) == 272);
        CHECK(!rules[defs.terrain().findByName("Gems")->id].canDig());
        CHECK(!rules[defs.terrain().findByName("Impenetrable Rock")->id].canDig());

        const std::uint8_t wall = defs.terrain().findByName("Reinforced Wall")->id;
        const std::uint8_t claimedPath = defs.terrain().findByName("Claimed Path")->id;
        const std::uint8_t goldId = defs.terrain().findByName("Gold")->id;
        // A tile of `terrain` next to a claimed, non-room tile of player 3.
        const auto nextToTerritory = [&](std::uint8_t terrain, int& ox, int& oy, int& sx, int& sy) {
            for (int y = 1; y + 1 < w.height; ++y)
                for (int x = 1; x + 1 < w.width; ++x) {
                    if (w.tile(x, y).terrain != terrain || w.tile(x, y).tagged) continue;
                    const int nx[4] = {x + 1, x - 1, x, x}, ny[4] = {y, y, y + 1, y - 1};
                    for (int k = 0; k < 4; ++k) {
                        const game::Tile& n = w.tile(nx[k], ny[k]);
                        if (n.owner == 3 && n.terrain == claimedPath && n.roomIndex < 0) {
                            ox = x; oy = y; sx = nx[k]; sy = ny[k];
                            return true;
                        }
                    }
                }
            return false;
        };

        // Own wall -> rock -> floor (one order), then claimed for player 3.
        int wx = -1, wy = -1, sx = -1, sy = -1;
        CHECK(nextToTerritory(wall, wx, wy, sx, sy));
        sim.submit({game::Command::Kind::TagDig, 3, wx, wy});
        bool rock = false, floor = false, claimed = false;
        for (int i = 0; i < 120 * game::kTicksPerSecond && !claimed; ++i) {
            sim.tick();
            rock |= w.tile(wx, wy).terrain == rules[wall].destroyedType;
            floor |= !rules[w.tile(wx, wy).terrain].solid;
            claimed = floor && w.tile(wx, wy).owner == 3 && w.tile(wx, wy).terrain == claimedPath;
        }
        CHECK(rock && floor && claimed && w.tile(wx, wy).tagged == 0);
        const std::uint64_t claimedAt = w.tick;

        // The gold seam above the heart, banked in the stores: exactly 3000.
        int gx = -1, gy = -1, tx = -1, ty = -1;
        CHECK(nextToTerritory(goldId, gx, gy, tx, ty));
        const std::uint8_t treasury = defs.terrain().findByName("Treasury")->id;
        game::Room room;
        room.definition = defs.rooms().findByName("Treasury")->id;
        room.terrain = treasury;
        room.owner = 3;
        room.tiles = {ty * w.width + tx};
        w.tile(tx, ty).terrain = treasury;
        w.tile(tx, ty).roomIndex = static_cast<std::int32_t>(w.rooms.size());
        w.rooms.push_back(room);
        const std::int64_t before = w.player(3)->gold;
        sim.submit({game::Command::Kind::TagDig, 3, gx, gy});
        int most = 0;
        for (int i = 0; i < 180 * game::kTicksPerSecond && w.player(3)->gold < before + 3000; ++i) {
            sim.tick();
            for (const game::Creature& c : w.creatures) if (c.definition == sim.balance().workerCreature) most = std::max<int>(most, c.goldCarried);
        }
        // 341 a strike, four at most, then it hauls (fewer when the imps sharing the seam empty it first;
        // the seam's last strike gives what is left, 3000 % 341)
        const bool held = most > 0 && most <= 1364 && (most % 341 == 0 || most % 341 == 3000 % 341);
        // All of it banked; which store takes it depends on where the imps stand.
        CHECK(held && w.player(3)->gold == before + 3000 && w.tile(tx, ty).gold > 0);
        CHECK(!rules[w.tile(gx, gy).terrain].solid);
        std::printf("workers: wall dug and claimed by tick %llu, gold seam (3000) banked by tick %llu\n",
                    static_cast<unsigned long long>(claimedAt), static_cast<unsigned long long>(w.tick));
    }
    return 0;
}

int checkGemSeam(Context& ctx) {
    [[maybe_unused]] auto& maps = ctx.maps;
    [[maybe_unused]] auto& defs = ctx.defs;
    [[maybe_unused]] auto& error = ctx.error;
    // A gem seam (Terrain "Gems", indestructible, gold) next to keeper 3's
    // claimed corridor on Small: tagged, its imps mine GOLD_MINED_FROM_GEMS a
    // step and the seam never wears down (0x4971d0).
    {
        data::LevelData level;
        data::GameDefinitions levelDefs;
        game::World w;
        CHECK(level.load(maps, "Small", error) && level.definitions(maps, defs, levelDefs, error) &&
              game::World::fromLevel(levelDefs, level, w, error));
        w.fogOfWar = false;
        game::Simulation sim(levelDefs, w, 4);
        const std::uint8_t path = levelDefs.terrain().findByName("Claimed Path")->id;
        const std::uint8_t gems = levelDefs.terrain().findByName("Gems")->id;
        for (int x = 15; x <= 20; ++x) { w.tile(x, 13).terrain = path; w.tile(x, 13).owner = 3; }
        w.tile(21, 13).terrain = gems;
        w.tile(21, 13).owner = game::kNeutralPlayer;
        w.rebuildRooms(levelDefs);
        CHECK(sim.rules()[gems].gems());
        sim.submit({game::Command::Kind::TagDig, 3, 21, 13});
        for (int i = 0; i < 90 * game::kTicksPerSecond; ++i) sim.tick();
        CHECK(w.tile(21, 13).terrain == gems && w.player(3)->goldMined > 0 && w.player(3)->goldMined % 25 == 0);
    }
    return 0;
}

int checkIdleWorkers(Context& ctx) {
    [[maybe_unused]] auto& maps = ctx.maps;
    [[maybe_unused]] auto& defs = ctx.defs;
    [[maybe_unused]] auto& error = ctx.error;
    // Idle imps wait out their timers (0x463DF0: 240 + rand(240) original
    // ticks with nothing to do), but a new dig order wakes them (policy
    // wake_workers_on_order).
    {
        data::LevelData level;
        game::World w;
        CHECK(level.load(maps, "Level1", error) && game::World::fromLevel(defs, level, w, error));
        w.scriptData = data::TriggerScript{};
        game::Simulation sim(defs, w, 2);
        for (int i = 0; i < 90 * game::kTicksPerSecond; ++i) sim.tick();  // the start's work done, imps idle
        const game::TerrainRules& rules = sim.rules();
        std::int32_t target = -1;
        for (std::int32_t t = 0; t < std::int32_t(w.tiles.size()) && target < 0; ++t) {
            const int x = t % w.width, y = t / w.width;
            if (!rules[w.tiles[t].terrain].canDig() || w.tiles[t].tagged) continue;
            for (const auto& [dx, dy] : {std::pair{1, 0}, {-1, 0}, {0, 1}, {0, -1}})
                if (w.inside(x + dx, y + dy) && w.tile(x + dx, y + dy).owner == 3 && !rules[w.tile(x + dx, y + dy).terrain].solid) target = t;
        }
        CHECK(target >= 0);
        sim.submit({game::Command::Kind::TagDig, 3, target % w.width, target / w.width});
        bool taken = false;
        for (int i = 0; i < game::kTicksPerSecond && !taken; ++i) {
            sim.tick();
            for (const game::Creature& c : w.creatures) taken |= c.job.kind == game::JobKind::Dig && c.job.tile == target;
        }
        CHECK(taken);
    }
    return 0;
}

int checkReinforcement(Context& ctx) {
    [[maybe_unused]] auto& maps = ctx.maps;
    [[maybe_unused]] auto& defs = ctx.defs;
    [[maybe_unused]] auto& error = ctx.error;
    // Reinforcing (Workers.cpp, 0x453DC0/0x497960): with nothing tagged, Level1's
    // imps turn neutral Rock next to their ground into Reinforced Wall of their
    // keeper, REINFORCE_WALL_HEALTH/4 per turn: 165 -> 660 takes 42 turns (210 ticks).
    {
        data::LevelData level;
        game::World w;
        CHECK(level.load(maps, "Level1", error) && game::World::fromLevel(defs, level, w, error));
        game::Simulation sim(defs, w, 3);
        const std::uint8_t reinforced = sim.rules()[2].maxHealthType;
        const auto walls = [&] {
            return std::count_if(w.tiles.begin(), w.tiles.end(),
                                 [&](const game::Tile& t) { return t.terrain == reinforced && t.owner == 3; });
        };
        // The keeper's ground is walled in already: one wall next to it turns
        // back into neutral Rock (as an enemy's claiming would leave it).
        std::int32_t opened = -1;
        for (std::int32_t t = 0; t < static_cast<std::int32_t>(w.tiles.size()) && opened < 0; ++t) {
            if (w.tiles[t].terrain != reinforced || w.tiles[t].owner != 3) continue;
            const int x = t % w.width, y = t / w.width;
            const int nx[4] = {x + 1, x - 1, x, x}, ny[4] = {y, y, y + 1, y - 1};
            for (int k = 0; k < 4 && opened < 0; ++k)
                if (w.inside(nx[k], ny[k]) && w.tile(nx[k], ny[k]).owner == 3 && !sim.rules()[w.tile(nx[k], ny[k]).terrain].solid)
                    opened = t;
        }
        CHECK(opened >= 0);
        w.tiles[opened].terrain = 2;
        w.tiles[opened].owner = game::kNeutralPlayer;
        w.tiles[opened].health = sim.rules()[2].startingHealth;
        const auto before = walls();
        std::uint64_t firstAt = 0;
        for (int i = 0; i < 120 * game::kTicksPerSecond; ++i) {
            sim.tick();
            if (!firstAt && walls() > before) firstAt = w.tick;
        }
        CHECK(reinforced == 9 && sim.balance().reinforcePerWork == 12 && walls() > before && firstAt > 0);
        CHECK(w.tiles[opened].terrain == reinforced && w.tiles[opened].owner == 3);
        std::printf("reinforce: first wall at tick %llu, %ld -> %ld reinforced walls in 120 s\n",
                    static_cast<unsigned long long>(firstAt), static_cast<long>(before), static_cast<long>(walls()));
    }
    return 0;
}

int checkWallWork(Context& ctx) {
    [[maybe_unused]] auto& maps = ctx.maps;
    [[maybe_unused]] auto& defs = ctx.defs;
    [[maybe_unused]] auto& error = ctx.error;
    // Several imps per wall (one per face) and enemy floor (0x4977F0, 0x455030):
    // an enemy (player 4) wall held up only by enemy floor next to player 3's
    // ground; player 3's imps take the floor and the wall falls back to Rock.
    {
        data::LevelData level;
        game::World w;
        CHECK(level.load(maps, "Level1", error) && game::World::fromLevel(defs, level, w, error));
        game::Simulation sim(defs, w, 5);
        const auto& rules = sim.rules();
        const auto ownGround = [&](int x, int y, game::PlayerId p) {
            return w.inside(x, y) && w.tile(x, y).owner == p && !rules[w.tile(x, y).terrain].solid && rules[w.tile(x, y).terrain].owned;
        };
        // A claimed path tile F of player 3 (not a room) with a reinforced wall W
        // whose only own-ground neighbour is F.
        std::int32_t floorTile = -1, wallTile = -1;
        for (std::int32_t t = 0; t < static_cast<std::int32_t>(w.tiles.size()) && wallTile < 0; ++t) {
            if (w.tiles[t].terrain != 9 || w.tiles[t].owner != 3) continue;
            const int x = t % w.width, y = t / w.width;
            const int nx[4] = {x + 1, x - 1, x, x}, ny[4] = {y, y, y + 1, y - 1};
            int count = 0, only = -1;
            for (int k = 0; k < 4; ++k)
                if (ownGround(nx[k], ny[k], 3)) { ++count; only = ny[k] * w.width + nx[k]; }
            if (count == 1 && w.tiles[only].roomIndex < 0) { wallTile = t; floorTile = only; }
        }
        CHECK(wallTile >= 0);
        w.tiles[wallTile].owner = 4;
        w.tiles[floorTile].owner = 4;
        // The floor is first nobody's bare ground (the wall falls then), and the same imp claims it.
        bool attacked = false, reverted = false, bare = false;
        for (int i = 0; i < 120 * game::kTicksPerSecond && w.tiles[floorTile].owner != 3; ++i) {
            sim.tick();
            for (const game::Creature& c : w.creatures) attacked |= c.job.kind == game::JobKind::AttackFloor;
            reverted |= w.tiles[wallTile].owner != 4;
            bare |= w.tiles[floorTile].owner == game::kNeutralPlayer && !rules[w.tiles[floorTile].terrain].owned;
        }
        CHECK(attacked && reverted && bare && w.tiles[floorTile].owner == 3);
        // Rock with two faces on the keeper's ground: a claimed tile becomes Rock
        // and one of its walls becomes claimed path.
        std::int32_t middle = -1, opened = -1;
        for (std::int32_t t = 0; t < static_cast<std::int32_t>(w.tiles.size()) && middle < 0; ++t) {
            const int x = t % w.width, y = t / w.width;
            if (w.tiles[t].roomIndex >= 0 || !ownGround(x, y, 3) || t == floorTile) continue;
            const int nx[4] = {x + 1, x - 1, x, x}, ny[4] = {y, y, y + 1, y - 1};
            for (int k = 0; k < 4 && middle < 0; ++k)
                if (w.inside(nx[k], ny[k]) && w.tile(nx[k], ny[k]).terrain == 9) { middle = t; opened = ny[k] * w.width + nx[k]; }
        }
        CHECK(middle >= 0);
        const std::uint8_t claimedPathId = w.tiles[middle].terrain;
        w.tiles[opened].terrain = claimedPathId;
        w.tiles[opened].owner = 3;
        w.tiles[opened].health = rules[claimedPathId].startingHealth;
        w.tiles[middle].terrain = 2;
        w.tiles[middle].owner = game::kNeutralPlayer;
        w.tiles[middle].health = rules[2].startingHealth;
        std::size_t most = 0;
        for (int i = 0; i < 60 * game::kTicksPerSecond; ++i) {
            sim.tick();
            std::map<std::int32_t, std::size_t> perWall;
            for (const game::Creature& c : w.creatures)
                if (c.job.kind == game::JobKind::Reinforce) most = std::max(most, ++perWall[c.job.tile]);
        }
        CHECK(most >= 2 && w.tiles[middle].terrain == 9 && w.tiles[middle].owner == 3);
        std::printf("walls: enemy floor taken, wall reverted (now terrain %u owner %u), up to %zu imps on one wall\n",
                    unsigned(w.tiles[wallTile].terrain), unsigned(w.tiles[wallTile].owner), most);
    }
    return 0;
}

int checkGoldSpill(Context& ctx) {
    [[maybe_unused]] auto& maps = ctx.maps;
    [[maybe_unused]] auto& defs = ctx.defs;
    [[maybe_unused]] auto& error = ctx.error;
    // Starting gold past its heart's and treasuries' room (our skirmish option) lies in piles of
    // MAX_GOLD_PILE_OUTSIDE_TREASURY beside the heart, one a tile (round again, alike, once its open
    // floor runs out), none of it lost.
    {
        data::LevelData level;
        game::World w;
        CHECK(level.load(maps, "Level3", error) && game::World::fromLevel(defs, level, w, error));
        game::Simulation sim(defs, w, 5);
        sim.tick();
        std::set<game::EntityId> before;
        for (const game::Object& o : w.objects) before.insert(o.id);
        const std::int32_t left = sim.addGold(3, 100000);
        { game::SystemContext ctx = sim.context(); game::spillGold(ctx, 3, left); }
        std::int64_t piled = 0, piles = 0, biggest = 0;
        for (const game::Object& o : w.objects)
            if (o.definition == 1 && o.gold > 0 && !before.count(o.id)) { piled += o.gold; ++piles; biggest = std::max<std::int64_t>(biggest, o.gold); }
        std::printf("spilt gold: %d past the stores, %lld in %lld piles (biggest %lld)\n", left, (long long)piled, (long long)piles, (long long)biggest);
        CHECK(left > 0 && piled == left && (biggest <= 2000 || biggest <= piled / piles + 2000));  // few tiles: alike
    }
    // The dead spill the gold they held about their tile, nobody's (0x48F930): 2500 in 2 piles of 1250.
    // A keeper short of MINIMUM_IMP_THRESHOLD imps gets one free from its heart, then again every
    // TIME_BEFORE_FREE_IMP_GENERATED_SECONDS (0x4BB2A0).
    {
        data::LevelData level;
        game::World w;
        CHECK(level.load(maps, "Level1", error) && game::World::fromLevel(defs, level, w, error));
        w.heroParties.clear();
        w.scriptData = data::TriggerScript{};
        game::Simulation sim(defs, w, 6);
        sim.tick();
        const std::uint16_t imp = sim.balance().workerCreature;
        const auto imps = [&] { return std::count_if(w.creatures.begin(), w.creatures.end(), [&](const game::Creature& c) { return c.owner == 3 && c.definition == imp; }); };
        game::Creature* rich = nullptr;
        for (game::Creature& c : w.creatures) if (c.owner == 3 && c.definition == imp) rich = &c;
        CHECK(rich != nullptr && imps() == 4);
        rich->goldCarried = 2500;
        rich->life.health = 0;
        rich->life.unconsciousUntil = 0;
        std::set<game::EntityId> before;
        for (const game::Object& o : w.objects) before.insert(o.id);
        sim.tick();
        std::vector<std::int32_t> spilt;
        for (const game::Object& o : w.objects)
            if (o.gold > 0 && !before.count(o.id)) { spilt.push_back(o.gold); CHECK(o.owner == game::kNeutralPlayer); }
        CHECK(spilt.size() == 2 && spilt[0] == 1250 && spilt[1] == 1250 && imps() == 3);
        int second = -1;
        for (int i = 0; i < 2 * game::kTicksPerSecond && imps() < 4; ++i) { sim.tick(); second = i; }
        CHECK(imps() == 4);  // within a second
        for (game::Creature& c : w.creatures) if (c.owner == 3 && c.definition == imp) { c.life.health = 0; c.life.unconsciousUntil = 0; break; }
        sim.tick();
        CHECK(imps() == 3);
        int waited = 0;
        while (imps() < 4 && waited < 8 * game::kTicksPerSecond) { sim.tick(); ++waited; }
        std::printf("free imps: one %d ticks after an imp died, the next %d ticks after another\n", second, waited);
        CHECK(imps() == 4 && waited > 3 * game::kTicksPerSecond);  // the heart's wait, 5 s from the last
    }
    return 0;
}

int checkRoomCapture(Context& ctx) {
    [[maybe_unused]] auto& maps = ctx.maps;
    [[maybe_unused]] auto& defs = ctx.defs;
    [[maybe_unused]] auto& error = ctx.error;
    // Another keeper's room (0x454040, 0x497BF0, CRoom 0x4E5650): imps on its
    // border wear down one health for the whole room, startingHealth x its
    // tiles at CONVERT_ROOM_HEALTH a second each; then all of it changes hands
    // at once, a Treasury's gold with it.
    {
        data::LevelData level;
        game::World w;
        CHECK(level.load(maps, "Level1", error) && game::World::fromLevel(defs, level, w, error));
        w.heroParties.clear();
        w.scriptData = data::TriggerScript{};
        game::Simulation sim(defs, w, 6);
        sim.balance().everythingAvailable = true;
        sim.addGold(3, 3000);
        const auto& rules = sim.rules();
        std::vector<std::int32_t> tiles;
        const auto path = [&](int x, int y) {
            const game::Tile& t = w.tile(x, y);
            return t.owner == 3 && t.roomIndex < 0 && !rules[t.terrain].solid && rules[t.terrain].owned;
        };
        CHECK(path(17, 28));  // the corridor east of the heart; two tiles of claimed path laid on from it for the room
        for (int x = 18; x <= 19; ++x) {
            game::Tile& t = w.tile(x, 28);
            t.terrain = w.tile(17, 28).terrain;
            t.owner = 3;
            t.health = rules[t.terrain].startingHealth;
            tiles.push_back(28 * w.width + x);
        }
        w.rebuildRooms(defs);
        for (const std::int32_t t : tiles) sim.submit({game::Command::Kind::PlaceRoom, 3, t % w.width, t / w.width, sim.balance().treasuryRoom});
        sim.tick();
        CHECK(tiles.size() >= 2 && w.tiles[tiles.front()].roomIndex >= 0);
        const std::int64_t goldBefore = w.player(3)->gold;
        std::int64_t inRoom = 0;
        for (const std::int32_t t : tiles) { w.tiles[t].owner = 4; inRoom += w.tiles[t].gold; }
        w.rebuildRooms(defs);
        w.player(3)->gold -= inRoom;  // it is keeper 4's now
        bool mixed = false, converting = false;
        int seconds = -1;
        for (int i = 0; i < 180 * game::kTicksPerSecond && seconds < 0; ++i) {
            sim.tick();
            int mine = 0;
            for (const std::int32_t t : tiles) mine += w.tiles[t].owner == 3;
            for (const game::Creature& c : w.creatures) converting |= c.job.kind == game::JobKind::ConvertRoom;
            mixed |= mine != 0 && mine != int(tiles.size());
            if (mine == int(tiles.size())) seconds = i / game::kTicksPerSecond;
        }
        std::printf("room capture: %zu Treasury tiles of keeper 4 taken whole after %d s, gold %lld -> %lld\n", tiles.size(), seconds,
                    static_cast<long long>(goldBefore - inRoom), static_cast<long long>(w.player(3)->gold));
        CHECK(converting && !mixed && seconds >= 1);
        CHECK(w.player(3)->gold == goldBefore);  // the room's gold came back with it
        CHECK(w.tiles[tiles.front()].roomIndex >= 0 && w.rooms[w.tiles[tiles.front()].roomIndex].tiles.size() == tiles.size());
    }
    return 0;
}

int checkBridge(Context& ctx) {
    [[maybe_unused]] auto& maps = ctx.maps;
    [[maybe_unused]] auto& defs = ctx.defs;
    [[maybe_unused]] auto& error = ctx.error;
    // Bridges (Rooms.kwd flags 0x370: water 0x1, lava 0x2, land 0x4): a
    // Wooden Bridge goes on water beside the keeper's own ground, not away
    // from it, and a Lair does not; sold, the water is back.
    {
        data::LevelData level;
        game::World w;
        CHECK(level.load(maps, "Level1", error) && game::World::fromLevel(defs, level, w, error));
        w.scriptData = data::TriggerScript{};
        w.heroParties.clear();
        game::Simulation sim(defs, w, 9);
        sim.balance().everythingAvailable = true;
        sim.addGold(3, 10000);
        const std::uint8_t claimedPath = defs.terrain().findByName("Claimed Path")->id;
        const std::uint8_t water = defs.terrain().findByName("Water")->id;
        int bx = -1, by = -1;  // a floor tile of keeper 3 with three tiles east of it that are no room
        for (int y = 1; y + 1 < w.height && bx < 0; ++y)
            for (int x = 1; x + 4 < w.width && bx < 0; ++x)
                if (w.tile(x, y).owner == 3 && w.tile(x, y).terrain == claimedPath) {
                    bool clear = true;
                    for (int dx = 1; dx <= 3; ++dx)
                        for (int dy = -1; dy <= 1; ++dy) clear = clear && w.tile(x + dx, y + dy).roomIndex < 0;
                    if (clear) bx = x + 1, by = y;
                }
        CHECK(bx >= 0);
        for (int dx = 0; dx < 3; ++dx) {  // water east of it, three tiles out, no ground of its own beside
            w.tile(bx + dx, by).terrain = water;
            w.tile(bx + dx, by).owner = game::kNeutralPlayer;
            for (const int dy : {-1, 1})
                if (w.tile(bx + dx, by + dy).owner == 3) w.tile(bx + dx, by + dy).owner = game::kNeutralPlayer;
        }
        const std::uint16_t wooden = defs.rooms().findByName("Wooden Bridge")->id;
        const auto place = [&](int x, std::uint16_t room) {
            sim.submit({game::Command::Kind::PlaceRoom, 3, x, by, room});
            sim.tick();
            return w.tile(x, by).terrain != water;
        };
        CHECK(!place(bx + 1, wooden));                 // not beside its ground
        CHECK(!place(bx, sim.balance().lairRoom));     // not a land room
        CHECK(place(bx, wooden) && w.tile(bx, by).owner == 3);
        CHECK(place(bx + 1, wooden));                  // on from the first
        sim.submit({game::Command::Kind::SellRoom, 3, bx + 1, by, 0});
        sim.tick();
        CHECK(w.tile(bx + 1, by).terrain == water && w.tile(bx + 1, by).owner != 3);
        // Over lava a wooden bridge burns away within ~40 s (tickWoodenBridge), a stone one stays.
        const std::uint8_t lava = defs.terrain().findByName("Lava")->id;
        const std::uint16_t stone = defs.rooms().findByName("Stone Bridge")->id;
        for (int dx = 1; dx < 3; ++dx) w.tile(bx + dx, by).terrain = lava;
        CHECK(place(bx + 1, wooden) && place(bx + 2, stone));
        int burntAt = 0;
        for (int i = 1; i <= 50 * game::kTicksPerSecond && !burntAt; ++i) {
            sim.tick();
            if (w.tile(bx + 1, by).terrain == lava) burntAt = i;
        }
        CHECK(burntAt > 30 * game::kTicksPerSecond && w.tile(bx + 2, by).terrain != lava);
        std::printf("bridges: wooden bridge over water at %d,%d and on, sold back to water; over lava burnt after %.0f s\n", bx, by,
                    double(burntAt) / game::kTicksPerSecond);
    }
    return 0;
}

int checkTreasury(Context& ctx) {
    [[maybe_unused]] auto& maps = ctx.maps;
    [[maybe_unused]] auto& defs = ctx.defs;
    [[maybe_unused]] auto& error = ctx.error;
    // Economy on Level1 (GameWorldController as OpenKeeper reads it): gold
    // lives in stores, the heart keeps 1000 on each of its 16 ring tiles;
    // rooms cost Rooms.kwd cost per tile when available; selling refunds half.
    {
        data::LevelData level;
        game::World w;
        CHECK(level.load(maps, "Level1", error) && game::World::fromLevel(defs, level, w, error));
        game::Simulation sim(defs, w, 9);
        const game::Balance& bal = sim.balance();
        CHECK(w.player(3)->gold == 0);
        CHECK(sim.addGold(3, 20000) == 4000 && w.player(3)->gold == 16000);
        int ring = 0, core = 0;
        for (const game::Room& r : w.rooms)
            if (r.definition == bal.heartRoom)
                for (const std::int32_t t : r.tiles) {
                    ring += w.tiles[t].gold == 1000;
                    core += w.tiles[t].gold == 0;
                }
        CHECK(ring == 16 && core == 9);
        const std::uint8_t claimedPath = defs.terrain().findByName("Claimed Path")->id;
        int px = -1, py = -1;
        for (int i = 0; i < static_cast<int>(w.tiles.size()) && px < 0; ++i)
            if (w.tiles[i].owner == 3 && w.tiles[i].terrain == claimedPath && w.tiles[i].roomIndex < 0) { px = i % w.width; py = i / w.width; }
        sim.submit({game::Command::Kind::PlaceRoom, 3, px, py, bal.lairRoom});
        sim.tick();
        CHECK(w.tile(px, py).roomIndex >= 0 && w.rooms[w.tile(px, py).roomIndex].definition == bal.lairRoom);
        CHECK(w.player(3)->gold == 16000 - 300);
        sim.submit({game::Command::Kind::PlaceRoom, 3, px + 1, py, bal.treasuryRoom});  // not yet available in Level1
        sim.submit({game::Command::Kind::PlaceRoom, 3, px, py, bal.hatcheryRoom});      // already a room
        sim.tick();
        CHECK(w.player(3)->gold == 16000 - 300);
        sim.balance().everythingAvailable = true;
        sim.submit({game::Command::Kind::SellRoom, 3, px, py});
        sim.tick();
        CHECK(w.tile(px, py).roomIndex < 0 && w.tile(px, py).terrain == claimedPath && w.player(3)->gold == 16000 - 300 + 150);
        std::int64_t sum = 0;
        for (const game::Tile& t : w.tiles) if (t.owner == 3) sum += t.gold;
        CHECK(sum == w.player(3)->gold);
    }
    return 0;
}


// The workers' trace (WorkerTrace.h) records their decisions as they are made and changes nothing:
// Level1 run with and without it ends in the same snapshot, and its imps chose work on the way.
int checkWorkerTrace(Context& ctx) {
    const auto run = [&](game::WorkerTrace* trace, std::string& snapshot, std::size_t& chose) {
        data::LevelData level;
        game::World w;
        if (!level.load(ctx.maps, "Level1", ctx.error) || !game::World::fromLevel(ctx.defs, level, w, ctx.error)) return false;
        game::Simulation sim(ctx.defs, w, 3);
        for (int y = 0; y < w.height; ++y)  // work for the imps: every tile it may tag (the rest refused)
            for (int x = 0; x < w.width; ++x) sim.submit({game::Command::Kind::TagDig, 3, x, y});
        chose = 0;
        for (int i = 0; i < 60 * game::kTicksPerSecond; ++i) {
            sim.tick(nullptr, trace);
            if (trace)
                chose += std::size_t(std::count_if(trace->entries.begin(), trace->entries.end(),
                                                   [](const auto& e) { return e.event == game::WorkerEvent::Chose; }));
        }
        snapshot = sim.snapshot();
        return true;
    };
    std::string plain, traced;
    std::size_t none = 0, chose = 0;
    game::WorkerTrace trace;
    CHECK(run(nullptr, plain, none) && run(&trace, traced, chose));
    CHECK(plain == traced && chose > 0);
    std::printf("worker trace: %zu jobs chosen in a minute of Level1, the same snapshot as untraced\n", chose);
    return 0;
}

// A state's message (the portal full, nothing to manufacture) is said once, and again only after
// its state has ended (World::clearNotice); an event's keeps its repeat gap.
int checkStateNotices(Context&) {
    game::World w;
    const auto count = [&](std::uint8_t m) { return std::count_if(w.notices.begin(), w.notices.end(), [&](const auto& n) { return n.message == m; }); };
    for (int i = 0; i < 3; ++i) { w.addNotice(3, game::PlayerMessage::kPortalFull); w.tick += 20 * 60; }
    CHECK(count(game::PlayerMessage::kPortalFull) == 1);
    w.clearNotice(3, game::PlayerMessage::kPortalFull);
    w.addNotice(3, game::PlayerMessage::kPortalFull);
    CHECK(count(game::PlayerMessage::kPortalFull) == 2);
    w.addNotice(4, game::PlayerMessage::kPortalFull);  // another keeper's is its own
    CHECK(count(game::PlayerMessage::kPortalFull) == 3);
    return 0;
}

}  // namespace core_check
