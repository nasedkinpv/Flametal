#include "Checks.h"

namespace core_check {

// A keeper's Dwarves (converted, or the level's) set to the same work as Imps: Small's keeper 3 with
// four of one kind and nothing else, a block of tagged rock with a gold seam east of its heart (x 15..22,
// y 10..14). Over ten minutes: tiles dug (and how soon all of them), floor claimed, gold mined - Imps
// beside Dwarves.
int checkDwarfWork(Context& ctx) {
    auto& maps = ctx.maps;
    auto& defs = ctx.defs;
    auto& error = ctx.error;
    struct Result { int dug = 0, claimed = 0; std::int64_t mined = 0; double allDugAt = -1; };
    const auto run = [&](const char* kind) {
        Result r;
        data::LevelData level;
        data::GameDefinitions levelDefs;
        game::World w;
        if (!level.load(maps, "Small", error) || !level.definitions(maps, defs, levelDefs, error) || !game::World::fromLevel(levelDefs, level, w, error))
            return r;
        w.fogOfWar = false;
        for (game::Player& p : w.players) p.computer.on = false;
        game::Simulation sim(levelDefs, w, 22);
        const std::uint8_t rock = levelDefs.terrain().findByName("Rock")->id, gold = levelDefs.terrain().findByName("Gold")->id;
        for (int y = 10; y <= 14; ++y)
            for (int x = 15; x <= 22; ++x) {
                game::Tile& t = w.tile(x, y);
                t.terrain = (x == 19 || x == 20) && y == 12 ? gold : rock;
                t.owner = 0;
                t.health = sim.rules()[t.terrain].startingHealth;
                t.tagged = std::uint8_t(1u << 3);
            }
        w.creatures.clear();
        w.rebuildRooms(levelDefs);
        const std::uint16_t def = defs.creatures().findByName(kind)->id;
        for (int k = 0; k < 4; ++k) w.spawnCreature(def, 3, 1, 12, 15);
        const std::int64_t gold0 = w.player(3)->goldMined;
        const auto dugNow = [&] {
            int n = 0;
            for (int y = 10; y <= 14; ++y)
                for (int x = 15; x <= 22; ++x) n += !sim.rules()[w.tile(x, y).terrain].solid;
            return n;
        };
        for (int i = 0; i < 600 * game::kTicksPerSecond; ++i) {
            sim.tick();
            if (r.allDugAt < 0 && i % game::kTicksPerSecond == 0 && dugNow() == 40) r.allDugAt = double(i) / game::kTicksPerSecond;
        }
        for (int y = 10; y <= 14; ++y)
            for (int x = 15; x <= 22; ++x) {
                const game::Tile& t = w.tile(x, y);
                r.dug += !sim.rules()[t.terrain].solid;
                r.claimed += !sim.rules()[t.terrain].solid && t.owner == 3;
            }
        r.mined = w.player(3)->goldMined - gold0;
        return r;
    };
    const Result imps = run("Imp"), dwarves = run("Dwarf");
    std::printf("dwarf work: 40 tagged tiles in 10 min - Imps dug %d (all by %.0f s), claimed %d, mined %lld; "
                "Dwarves dug %d (all by %.0f s), claimed %d, mined %lld\n",
                imps.dug, imps.allDugAt, imps.claimed, (long long)imps.mined, dwarves.dug, dwarves.allDugAt, dwarves.claimed,
                (long long)dwarves.mined);
    // A keeper's Dwarf works as an Imp (the worker flag, 0x4773D0 -> 0x463DF0). Its blow is DIG_OWN_WALL x 6
    // (195 against an Imp's 1250 on rock), but Small's rock has 165 health: one blow each.
    CHECK(imps.dug == 40 && dwarves.dug == 40 && dwarves.claimed > 0 && dwarves.mined > 0 && dwarves.allDugAt > 0);
    return 0;
}

int checkWorkerReservations(Context& ctx) {
    using namespace game;
    const auto terrain = [&](const char* name) { return ctx.defs.terrain().findByName(name)->id; };
    const auto floor = [&](World& w, int x, int y, const char* type, PlayerId owner) {
        auto& t = w.tile(x, y);
        t.terrain = terrain(type);
        t.owner = owner;
    };
    const auto arena = [&] {
        World w;
        w.width = 28;
        w.height = 12;
        w.tiles.resize(w.width * w.height);
        for (auto& t : w.tiles) {
            t.terrain = terrain("Impenetrable Rock");
            t.owner = kNeutralPlayer;
        }
        w.players.emplace_back().id = 3;
        for (int x = 2; x <= 18; ++x)
            floor(w, x, 5, "Claimed Path", 3);
        return w;
    };
    { // Full tick: the nearer imp opens the slab before its partner can get there.
        auto w = arena();
        w.fogOfWar = false;
        Simulation sim(ctx.defs, w, 22);
        const int near = 4 * w.width + 12, far = 4 * w.width + 17;
        for (const int t : {near, far}) {
            floor(w, t % w.width, 4, "Rock", kNeutralPlayer);
            w.tiles[t].health = sim.rules()[w.tiles[t].terrain].startingHealth;
            sim.submit({Command::Kind::TagDig, 3, t % w.width, 4});
        }
        auto& walker = w.spawnCreature(sim.balance().workerCreature, 3, 1, 3, 5);
        walker.motion.fidget = CreatureMotion::Hop; // arrived from an idle walk before dispatch
        w.spawnCreature(sim.balance().workerCreature, 3, 1, 12, 5);
        sim.tick();
        for (const auto& c : w.creatures) CHECK(c.job.kind == JobKind::Dig && c.job.tile == near);
        CHECK(w.creatures.front().motion.fidget == CreatureMotion::Still);
        while (w.tiles[near].tagged && w.tick < 2*kTicksPerSecond) sim.tick();
        CHECK(!w.tiles[near].tagged && w.creatures.front().position.x / kTile < 12);
        sim.tick(); // at most one worker pass after the other imp dug it
        for (const auto& c : w.creatures) CHECK(c.job.kind == JobKind::Dig && c.job.tile == far);
        sim.submit({Command::Kind::UntagDig, 3, 17, 4});
        sim.tick();
        for (const auto& c : w.creatures) CHECK(c.job.kind != JobKind::Dig);
    }
    // The same imp, a removable dig tag, a corpse and (optionally) a downed Goblin.
    // A hand drop and an ordinary idle search can give deliberately different orders.
    using T = WorkerTask;
    const WorkerPriorities split{{T::Rescue, T::Dig, T::Corpse}, {T::Corpse, T::Dig}};
    struct Choice { bool rescueFirst; int dropX; WorkerPriorities prefs; bool wounded, dig; JobKind want; int corpseX = 8; };
    for (const Choice& test : std::initializer_list<Choice>{
        {false, 3, {}, false, true, JobKind::Dig}, {true, 3, {}, false, true, JobKind::FetchBody},
        {true, 0, split, true, true, JobKind::FetchCaptive}, {true, 0, split, false, true, JobKind::Dig},
        {true, 0, split, false, false, JobKind::FetchBody},
        {true, 3, split, true, true, JobKind::Dig},        // corpse too far; prefer nearby dig
        {true, 8, split, true, true, JobKind::FetchBody},  // corpse by the hand
        {true, 3, split, false, true, JobKind::FetchBody, 5}, // a higher priority two tiles away beats the adjacent dig
        {true, 0, {{T::Corpse, T::Dig}, {}}, false, true, JobKind::Dig, 24}, // no route to corpse
        {true, 18, split, true, true, JobKind::FetchCaptive}, // nothing local: global rescue
        {true, 3, {{T::Dig}, {}}, false, true, JobKind::FetchBody}, // only idle customized
        {true, 3, {{}, {T::Repair}}, false, true, JobKind::Dig}, // no repairs: ordinary nearby search
    }) {
        auto w = arena();
        w.fogOfWar = false;
        for (int y = 4; y <= 6; ++y)
            for (int x = 10; x <= 12; ++x) floor(w, x, y, "Graveyard", 3);
        floor(w, 7, 5, "Lair", 3);
        floor(w, test.corpseX, 5, "Claimed Path", 3); // x=24 is isolated from the corridor
        w.rebuildRooms(ctx.defs);
        GameOverrides config;
        config.workerPriorities = test.prefs;
        config.policy = {{"workers_rescue_first", test.rescueFirst}};
        Simulation sim(ctx.defs, w, 22, config);
        floor(w, 3, 4, "Rock", kNeutralPlayer);
        auto& body = w.bodies.emplace_back();
        body.id = w.newId();
        body.position = World::tileCenter(test.corpseX, 5);
        body.rotsAt = 60 * kTicksPerSecond;
        auto sc = sim.context();
        auto& worker = w.spawnCreature(sim.balance().workerCreature, 3, 1, 6, 5);
        initHealth(sc, worker);
        worker.lastJob = JobKind::Dig;
        if (test.dig) sim.submit({Command::Kind::TagDig, 3, 3, 4});
        if (test.dropX) {
            sim.submit({Command::Kind::MapPickCreature, 3, int(worker.id)});
            sim.submit({Command::Kind::Drop, 3, test.dropX, 5});
        }
        if (test.wounded) {
            auto& victim = w.spawnCreature(ctx.defs.creatures().findByName("Goblin")->id, 3, 1, 9, 5);
            victim.life.healthSet = true;
            victim.life.health = 0;
            victim.life.unconsciousUntil = 60 * kTicksPerSecond;
            victim.life.lairTile = 5*w.width + 7;
        }
        sim.tick();
        const auto& imp = test.dropX ? w.creatures.back() : w.creatures.front();
        CHECK(imp.definition == sim.balance().workerCreature && imp.job.kind == test.want);
        if (test.dropX) CHECK(imp.previous.x == World::tileCenter(test.dropX, 5).x);
        CHECK(imp.job.tile == (test.want == JobKind::Dig ? 4*w.width + 3 :
                               test.want == JobKind::FetchBody ? 5*w.width + test.corpseX : 5*w.width + 9));
    }
    {
        auto w = arena();
        const int tile = 5 * w.width + 7;
        floor(w, 7, 5, "Rock", kNeutralPlayer);
        w.tiles[tile].health = 32000;
        w.tiles[tile].tagged = 1 << 3;
        Simulation sim(ctx.defs, w, 2);
        auto sc = sim.context();
        for (int n = 0; n < 4; ++n)
            initHealth(sc, w.spawnCreature(sc.balance.workerCreature, 3, 1, 3, 5));
        runWorkers(sc);
        std::set<std::pair<int, int>> spots;
        for (const auto& c : w.creatures)
            if (c.job.kind == JobKind::Dig) {
                CHECK(c.job.tile == tile && c.job.standTile == tile - 1 && c.job.atSpot);
                spots.emplace(c.job.spot.x, c.job.spot.y);
            }
        CHECK(spots.size() == 3 && w.creatures.back().job.kind == JobKind::None);
        const auto released = w.creatures.front().job.spot;
        CHECK(takeIntoHand(sc, *w.player(3), w.creatures.front()));
        w.tick = turnsToTicks(turnAtOrAfter(w.creatures.back().job.nextWork, sc.balance.workPeriodTicks), sc.balance.workPeriodTicks);
        runWorkers(sc);
        CHECK(w.creatures.back().job.kind == JobKind::Dig && w.creatures.back().job.spot.x == released.x &&
              w.creatures.back().job.spot.y == released.y);
        const auto atWork = [](const Creature& c) {
            return c.job.kind == JobKind::Dig && c.motion.activity != Activity::Walking &&
                   c.position.x == c.job.spot.x && c.position.y == c.job.spot.y;
        };
        const auto step = [&] { runMovement(sc); ++w.tick; runWorkers(sc); };
        for (int i = 0; i < 15*kTicksPerSecond && !std::all_of(w.creatures.begin(), w.creatures.end(), atWork); ++i) step();
        CHECK(std::all_of(w.creatures.begin(), w.creatures.end(), atWork));
        const int hp = w.tiles[tile].health;
        const int oneBlow = digRate(sc, w.tiles[tile], sc.rules[w.tiles[tile].terrain], 3, true);
        for (unsigned i = 0; i < sc.balance.workPeriodTicks; ++i) step();
        CHECK(oneBlow > 0 && hp - w.tiles[tile].health == 3 * oneBlow);
    }
    // Keep the east face disconnected. Global search prefers any free slot;
    // local search may replace the first holder even with a free slot next to it.
    const auto contest = [&](bool local, const char* wall, int holders, int fromX, int fromY, int oldX, int oldY) {
        auto w = arena();
        floor(w, 7, 5, wall, kNeutralPlayer);
        w.tile(7, 5).tagged = 1 << 3;
        Simulation sim(ctx.defs, w, 2);
        auto sc = sim.context();
        for (int n = 0; n < holders; ++n)
            initHealth(sc, w.spawnCreature(sc.balance.workerCreature, 3, 1, 3, 5));
        runWorkers(sc);
        for (auto& h : w.creatures) h.position = {oldX, oldY, 0}; // still en route
        auto& c = w.spawnCreature(sc.balance.workerCreature, 3, 1, 6, 5);
        initHealth(sc, c);
        c.position = {fromX, fromY, 0};
        c.justWorked = local;
        runWorkers(sc);
        if (c.job.kind != JobKind::Dig) return -1;
        for (int n = 0; n < holders; ++n)
            if (w.creatures[n].job.kind == JobKind::None) return n;
        return holders; // took a free slot
    };
    {
        auto w = arena();
        floor(w, 5, 5, "Gold", kNeutralPlayer);
        floor(w, 7, 5, "Rock", kNeutralPlayer);
        w.tile(5, 5).tagged = w.tile(7, 5).tagged = 1 << 3;
        Simulation sim(ctx.defs, w, 2);
        auto sc = sim.context();
        auto& c = w.spawnCreature(sc.balance.workerCreature, 3, 1, 6, 5);
        initHealth(sc, c);
        runWorkers(sc);
        CHECK(c.job.tile == 5*w.width+7); // exactly tied: rock list precedes gold
    }
    const auto approach = World::tileCenter(6, 5);
    const int ax = approach.x, ay = approach.y, sx = 6*kTile + 3412, sy = 5*kTile + 682;
    CHECK(contest(false, "Rock", 1, ax, ay, ax-2*kTile, ay) == 1);
    CHECK(contest(false, "Rock", 3, ax, ay, ax-2*kTile, ay) == 2);
    CHECK(contest(false, "Rock", 3, ax, ay, ax-kTile, ay) == -1); // strict equality
    CHECK(contest(false, "Gold", 3, ax, ay, ax-kTile, ay) == -1); // equal about approach origin
    CHECK(contest(false, "Gold", 3, ax, ay, ax-kTile-1, ay) == 2);
    CHECK(contest(true, "Rock", 1, sx+452, sy, sx, sy) == 0); // 452² >> 12 = 49
    CHECK(contest(true, "Rock", 1, sx+453, sy, sx, sy) == 1); // 453² >> 12 = 50
    for (bool local : {false, true}) {
        auto w = arena();
        floor(w, 7, 5, "Gold", kNeutralPlayer);
        auto& seam = w.tile(7, 5);
        seam.tagged = 1 << 3;
        seam.health = 32000;
        Simulation sim(ctx.defs, w, 2);
        auto sc = sim.context();
        const int limit = sc.balance.variables.misc(data::Misc::MAX_GOLD_PILE_OUTSIDE_TREASURY, 2000);
        dropGoldPile(sc, {sx, sy, 0}, limit, 3);
        dropGoldPile(sc, {sx+63, sy+63, 0}, 1, 3); // same pile
        dropGoldPile(sc, {sx+64, sy, 0}, 1, 3); // different pile, same cell
        dropGoldPile(sc, {sx-682, sy+1365, 0}, limit+1, 3); // on next cell's open boundary
        CHECK(w.objects.size() == 3 && w.objects.front().gold == limit+1);
        auto& c = w.spawnCreature(sc.balance.workerCreature, 3, 1, 6, 5);
        initHealth(sc, c);
        c.justWorked = local;
        runWorkers(sc);
        CHECK(c.job.atSpot && c.job.spot.x == sx && c.job.spot.y == sy+1365);
        c.position = c.job.spot;
        c.motion.activity = Activity::Idle;
        dropGoldPile(sc, c.position, limit+1, 3);
        runWorkers(sc);
        CHECK(c.job.kind == JobKind::None && seam.health == 32000);
        --w.objects.front().gold; // equal to the limit: first slot available again
        runWorkers(sc);
        CHECK(c.job.atSpot && c.job.spot.y == sy);
    }
    {
        auto w = arena();
        const int seam = 5*w.width+7;
        floor(w, 7, 5, "Gold", kNeutralPlayer);
        w.tiles[seam].health = 1;
        w.tiles[seam].tagged = 1 << 3;
        Simulation sim(ctx.defs, w, 2);
        auto sc = sim.context();
        auto& imp = w.spawnCreature(sc.balance.workerCreature, 3, 1, 6, 5);
        initHealth(sc, imp);
        runWorkers(sc);
        CHECK(imp.job.tile == seam && imp.lastMineTile == seam);
        imp.position = imp.job.spot;
        imp.motion.activity = Activity::Idle;
        runWorkers(sc);
        CHECK(imp.job.kind == JobKind::None && imp.lastJob == JobKind::Dig);
        for (int x : {5, 8}) {
            floor(w, x, 5, "Gold", kNeutralPlayer);
            w.tile(x, 5).tagged = 1 << 3;
        }
        const auto saved = sim.snapshot();
        imp.lastMineTile = -1;
        CHECK(sim.restoreSnapshot(saved, w.tick));
        runWorkers(sc);
        CHECK(w.creatures.front().job.tile == seam+1); // closest to prior seam, not to the worker at x=6
    }
    {
        auto w = arena();
        floor(w, 7, 5, "Rock", kNeutralPlayer);
        w.tile(7, 5).tagged = 1 << 3;
        Simulation sim(ctx.defs, w, 2);
        auto sc = sim.context();
        w.fogOfWar = w.fogSeeded = true;
        w.explored.assign(w.tiles.size(), 0);
        for (int i = 0; i < 2; ++i)
            initHealth(sc, w.spawnCreature(sc.balance.workerCreature, 3, 1, 3+i, 5));
        runWorkers(sc);
        CHECK(w.creatures.front().job.kind == JobKind::None && w.creatures.back().job.atSpot);
        CHECK(w.creatures.back().job.spot.y == sy+1365); // list 11 has just the middle slot
    }
    for (const char* worker : {"Imp", "Dwarf"}) {
        auto w = arena();
        floor(w, 5, 5, "Dirt Path", kNeutralPlayer);
        floor(w, 13, 5, "Rock", kNeutralPlayer);
        w.tile(13, 5).tagged = 1 << 3;
        Simulation sim(ctx.defs, w, 3);
        auto sc = sim.context();
        auto& g = w.spawnCreature(ctx.defs.creatures().findByName("Goblin")->id, 3, 1, 3, 5);
        CHECK(walkTo(sc, g, JobKind::Explore, 5 * w.width + 5)); // not a worker reservation
        auto& c = w.spawnCreature(ctx.defs.creatures().findByName(worker)->id, 3, 1, 2, 5);
        initHealth(sc, c);
        c.lastJob = JobKind::Dig;
        CHECK(takeIntoHand(sc, *w.player(3), c) && dropFromHand(sc, 3, 4, 5));
        runWorkers(sc);
        CHECK(w.creatures.back().job.kind == JobKind::Claim && w.creatures.back().job.tile == 5 * w.width + 5);
    }
    { // A non-worker dropped into a room takes its own activity, not an imp job.
        auto w = arena();
        for (int mid : {7, 13})
            for (int y = 4; y <= 6; ++y)
                for (int x = mid - 1; x <= mid + 1; ++x)
                    floor(w, x, y, "Training Room", 3);
        w.rebuildRooms(ctx.defs);
        Simulation sim(ctx.defs, w, 2);
        auto sc = sim.context();
        w.player(3)->gold = 5000;
        for (int mid : {7, 13}) {
            auto& g = w.spawnCreature(ctx.defs.creatures().findByName("Goblin")->id, 3, 1, 3, 5);
            initHealth(sc, g);
            CHECK(takeIntoHand(sc, *w.player(3), g) && dropFromHand(sc, 3, 6, 5));
            CHECK(w.creatures.back().job.kind == JobKind::Train && w.creatures.back().job.tile == 5 * w.width + mid);
        }
    }
    for (bool books : {false, true}) {
        auto w = arena();
        for (int y = 4; y <= 6; ++y)
            for (int x = 10; x <= 12; ++x)
                floor(w, x, y, books ? "Library" : "Graveyard", 3);
        w.rebuildRooms(ctx.defs);
        Simulation sim(ctx.defs, w, 2);
        auto sc = sim.context();
        for (int x : {3, 5})
            initHealth(sc, w.spawnCreature(sc.balance.workerCreature, 3, 1, x, 5));
        for (int x : {11, 3, 5}) {
            if (books) {
                auto& o = w.objects.emplace_back();
                o.id = w.newId();
                o.definition = 4;
                o.book = {4, 1};
                o.owner = x == 11 ? 3 : kNeutralPlayer;
                o.position = World::tileCenter(x, 5);
            } else if (x != 11) {
                auto& b = w.bodies.emplace_back();
                b.id = w.newId();
                b.position = World::tileCenter(x, 5);
            }
        }
        runWorkers(sc);
        ++w.tick;
        runWorkers(sc);
        const auto deliver = books ? JobKind::DeliverObject : JobKind::DeliverBody;
        CHECK(std::count_if(w.creatures.begin(), w.creatures.end(), [&](const Creature& c) { return c.job.kind == deliver; }) == 1);
        for (int i = 0; i < 600; ++i) {
            runMovement(sc);
            ++w.tick;
            runWorkers(sc);
        }
        const auto stored = [](const auto& o) { return !o.carriedBy && o.position.x / kTile == 11 && o.position.y / kTile == 5; };
        CHECK(books ? std::count_if(w.objects.begin(), w.objects.end(), stored) == 2 : std::count_if(w.bodies.begin(), w.bodies.end(), stored) == 1);
    }
    for (bool books : {false, true}) {
        // Mean in the hole, then inside furniture: scan east first. A
        // graveyard's type 0x4B admits its own interior slab (0x454110).
        auto w = arena();
        for (int y = 4; y <= 6; ++y)
            for (int x = 9; x <= 11; ++x)
                if (x != 10 || y != 5) floor(w, x, y, books ? "Library" : "Graveyard", 3);
        w.rebuildRooms(ctx.defs);
        Simulation sim(ctx.defs, w, 2);
        auto sc = sim.context();
        const int mid = 5*w.width+10;
        CHECK(deliveryRoomAnchor(sc, w.rooms.front()) == mid+1);
        floor(w, 10, 5, books ? "Library" : "Graveyard", 3);
        w.rebuildRooms(ctx.defs);
        CHECK(deliveryRoomAnchor(sc, w.rooms.front()) == mid+1);
        auto& o = w.objects.emplace_back();
        o.definition = 0x4B;
        o.position = World::tileCenter(10, 5);
        CHECK(deliveryRoomAnchor(sc, w.rooms.front()) == mid+int(books));
    }
    for (bool books : {false, true}) {
        // Three rooms: first in map order is far; geometrically closest is
        // sealed in rock; the last in map order is the nearest reachable.
        auto w = arena();
        for (auto& t : w.tiles) {
            t.terrain = terrain("Impenetrable Rock");
            t.owner = kNeutralPlayer;
        }
        for (int x = 4; x <= 24; ++x)
            floor(w, x, 6, "Claimed Path", 3);
        floor(w, 4, 5, "Claimed Path", 3);
        floor(w, 4, 4, "Claimed Path", 3);
        floor(w, 24, 7, "Claimed Path", 3);
        for (auto [cx, cy] : {std::pair{4, 2}, {20, 3}, {24, 9}})
            for (int y = cy - 1; y <= cy + 1; ++y)
                for (int x = cx - 1; x <= cx + 1; ++x)
                    floor(w, x, y, books ? "Library" : "Graveyard", 3);
        w.rebuildRooms(ctx.defs);
        Simulation sim(ctx.defs, w, 2);
        auto sc = sim.context();
        auto& imp = w.spawnCreature(sc.balance.workerCreature, 3, 1, 20, 6);
        initHealth(sc, imp);
        if (books) {
            auto expected = w.rng;
            CHECK(canFetchLibraryObject(sc, imp) && w.rng.state() == expected.state());
            expected.below(9);
            CHECK(libraryShelf(sc, 3, &imp) == 9*w.width+24 && w.rng.state() == expected.state());
            auto& o = w.objects.emplace_back();
            o.id = w.newId();
            o.definition = 4;
            o.book = {4, 1};
            o.owner = kNeutralPlayer;
            o.position = imp.position;
        } else {
            auto& b = w.bodies.emplace_back();
            b.id = w.newId();
            b.position = imp.position;
        }
        runWorkers(sc);
        ++w.tick;
        runWorkers(sc);
        CHECK(imp.job.kind == (books ? JobKind::DeliverObject : JobKind::DeliverBody) && imp.job.tile == 9 * w.width + 24);
    }
    std::puts(
        "worker reservations: local/global displacement, blocked mining cells, dropped Imp/Dwarf; delivery anchors, shelf RNG and capacity");
    return 0;
}

} // namespace core_check
