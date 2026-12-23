#include "Checks.h"

namespace core_check {

int checkSecretDoor(Context& ctx) {
    [[maybe_unused]] auto& maps = ctx.maps;
    [[maybe_unused]] auto& defs = ctx.defs;
    [[maybe_unused]] auto& error = ctx.error;
    // A secret door (Doors.kwd flag 0x20) of keeper 3 in a claimed corridor
    // on Small: a wall to keeper 4's pathing until one of keeper 4's
    // creatures stands within 4 tiles with a clear line (door tick 0x4a64a3).
    {
        data::LevelData level;
        data::GameDefinitions levelDefs;
        game::World w;
        CHECK(level.load(maps, "Small", error) && level.definitions(maps, defs, levelDefs, error) &&
              game::World::fromLevel(levelDefs, level, w, error));
        w.fogOfWar = false;
        game::Simulation sim(levelDefs, w, 5);
        const std::uint8_t path = levelDefs.terrain().findByName("Claimed Path")->id;
        for (int x = 15; x <= 30; ++x) { w.tile(x, 13).terrain = path; w.tile(x, 13).owner = 3; }
        w.rebuildRooms(levelDefs);
        const data::Definition* secret = levelDefs.doors().findByName("Secret Door");
        CHECK(secret != nullptr);
        if (secret != nullptr) {
            game::Door d;
            d.id = w.newId();
            d.definition = secret->id;
            d.owner = 3;
            d.x = 22; d.y = 13;
            d.hidden = game::DoorRule::from(*secret).secret();
            w.doors.push_back(d);
            game::Pathfinder pf(sim.rules());
            std::vector<std::int32_t> route;
            CHECK(d.hidden && pf.find(w, 15, 13, 30, 13, 3, route) && !pf.find(w, 15, 13, 30, 13, 4, route));
            const std::uint16_t imp = sim.balance().workerCreature;
            w.spawnCreature(imp, 4, 1, 28, 13);  // 6 tiles off: unseen
            for (int i = 0; i < game::kTicksPerSecond; ++i) sim.tick();
            CHECK(w.doors.back().hidden);
            w.spawnCreature(imp, 4, 1, 25, 13);  // 3 tiles: found
            for (int i = 0; i < game::kTicksPerSecond; ++i) sim.tick();
            CHECK(!w.doors.back().hidden && pf.find(w, 15, 13, 30, 13, 4, route));
        }
    }
    return 0;
}

int checkSpecialTraps(Context& ctx) {
    [[maybe_unused]] auto& maps = ctx.maps;
    [[maybe_unused]] auto& defs = ctx.defs;
    [[maybe_unused]] auto& error = ctx.error;
    // Special traps (systems/Defences.cpp, Shots.cpp) on a straight claimed
    // corridor of keeper 3 on Small: a boulder rolls at a Knight and hurts it;
    // a trigger trap sets off the spike trap next to it; a fear trap leaves
    // fear on those who see it; Jack in the Box goes with its victim; a Troll
    // (flag 0x40) disarms a trap; armed traps cost their upkeep.
    {
        data::LevelData level;
        data::GameDefinitions levelDefs;
        game::World w;
        CHECK(level.load(maps, "Small", error) && level.definitions(maps, defs, levelDefs, error) &&
              game::World::fromLevel(levelDefs, level, w, error));
        w.fogOfWar = false;
        game::Simulation sim(levelDefs, w, 11);
        const std::uint8_t path = levelDefs.terrain().findByName("Claimed Path")->id;
        for (int x = 15; x <= 30; ++x) { w.tile(x, 13).terrain = path; w.tile(x, 13).owner = 3; }
        w.rebuildRooms(levelDefs);
        const auto trapId = [&](const char* n) { return levelDefs.bank(data::DefinitionKind::Traps).findByName(n)->id; };
        const auto arm = [&](const char* n, int x) {
            game::Trap t;
            t.id = w.newId();
            t.definition = trapId(n);
            t.owner = 3;
            t.x = x; t.y = 13;
            t.health = sim.balance().traps.at(std::uint8_t(t.definition)).health;
            w.traps.push_back(t);
            return t.id;
        };
        const auto creature = [&](game::EntityId id) -> game::Creature* {
            for (game::Creature& c : w.creatures) if (c.id == id) return &c;
            return nullptr;
        };
        const std::uint16_t knightDef = levelDefs.creatures().findByName("Knight")->id;
        w.player(3)->mana = 100000;
        // Boulder at x 16 rolling east at a Knight at x 21.
        const game::EntityId boulderTrap = arm("Boulder Trap", 16);
        const game::EntityId k1 = w.spawnCreature(knightDef, 1, 1, 18, 13).id;
        sim.tick();
        const std::int32_t knightHp = sim.stats(knightDef).hp;
        bool rolled = false;
        std::vector<game::EntityId> boulders;
        for (int i = 0; i < 8 * game::kTicksPerSecond; ++i) {
            sim.tick();
            for (const game::Object& o : w.objects)
                if (o.roll.on) {
                    rolled = true;
                    if (std::find(boulders.begin(), boulders.end(), o.id) == boulders.end()) boulders.push_back(o.id);
                }
        }
        CHECK(rolled && (creature(k1) == nullptr || creature(k1)->life.health < knightHp));
        // One boulder, and the trap is spent on it (0x4AEBD0): none rolls after it with the Knight in sight.
        CHECK(boulders.size() == 1 && std::none_of(w.traps.begin(), w.traps.end(), [&](const game::Trap& t) { return t.id == boulderTrap; }));
        {
            // With nobody in its way: at the corridor's dead end it comes back (0x4A0050), a tenth of
            // its health gone at each turn, and rolls on through the dungeon until it breaks.
            w.creatures.erase(std::remove_if(w.creatures.begin(), w.creatures.end(), [](const game::Creature& c) { return c.owner == 1; }), w.creatures.end());
            w.objects.erase(std::remove_if(w.objects.begin(), w.objects.end(), [](const game::Object& o) { return o.roll.on; }), w.objects.end());
            game::Object b;
            b.id = w.newId();
            b.definition = levelDefs.objects().findByName("Boulder")->id;
            b.owner = 3;
            b.position = game::World::tileCenter(20, 13);
            b.roll = {true, 1.0f, 0.0f, 0};
            w.objects.push_back(b);
            game::Trap struck;  // a trap in its way fires at it and loses a quarter of its health (0x4A0930)
            struck.id = w.newId(); struck.definition = 1; struck.owner = 3; struck.x = 23; struck.y = 13; struck.health = 400;
            w.traps.push_back(struck);
            int turns = 0, turnedAt = -1;
            float last = 1.0f;
            bool broke = false;
            for (int i = 0; i < 120 * game::kTicksPerSecond && !broke; ++i) {
                sim.tick();
                broke = true;
                for (const game::Object& o : w.objects)
                    if (o.id == b.id) { broke = false; if (o.roll.dx != last) { ++turns; last = o.roll.dx; } if (turns == 1 && turnedAt < 0) turnedAt = o.position.x / game::kTile; }
            }
            std::printf("traps: a boulder alone in a corridor came back at x %d, turned %d times and broke %d\n", turnedAt, turns, int(broke));
            const auto hit = std::find_if(w.traps.begin(), w.traps.end(), [&](const game::Trap& t) { return t.id == struck.id; });
            CHECK(broke && turns >= 1 && turnedAt == 30 && hit != w.traps.end() && hit->health < 400 && hit->health >= 400 * 3 / 4 * 3 / 4);
        }
        {
            // A slanting start (0x4AEBD0) rolls on slanted till a wall on one axis turns it along the
            // other, to the side it first leaned (+0x15A/+0x15B): from (16,9) down-right onto the
            // corridor, then east.
            for (int y = 9; y <= 12; ++y)
                for (int x = 16; x <= 19; ++x) { w.tile(x, y).terrain = path; w.tile(x, y).owner = 3; }
            w.rebuildRooms(levelDefs);
            w.traps.clear();
            game::Object b;
            b.id = w.newId();
            b.definition = levelDefs.objects().findByName("Boulder")->id;
            b.owner = 3;
            b.position = game::World::tileCenter(16, 9);
            b.roll = {true, 0.7071f, 0.7071f, 0, 1, 1};
            w.objects.push_back(b);
            bool slanted = false, east = false;
            for (int i = 0; i < 6 * game::kTicksPerSecond; ++i) {
                sim.tick();
                for (const game::Object& o : w.objects)
                    if (o.id == b.id) {
                        slanted |= o.roll.dx != 0 && o.roll.dy != 0 && o.position.x / game::kTile == 17 && o.position.y / game::kTile == 10;
                        east |= o.roll.dx == 1.0f && o.roll.dy == 0 && o.position.y / game::kTile == 13 && o.position.x / game::kTile > 20;
                    }
            }
            std::printf("traps: a slanting boulder rolled slanted %d, then east along the corridor %d\n", int(slanted), int(east));
            CHECK(slanted && east);
            w.objects.erase(std::remove_if(w.objects.begin(), w.objects.end(), [](const game::Object& o) { return o.roll.on; }), w.objects.end());
        }
        // Trigger + spike: a Knight on the trigger trap; the spike next to it fires.
        for (game::Creature& c : w.creatures) if (c.owner == 1) { c.life.health = 0; c.life.unconsciousUntil = 0; }
        w.traps.clear();
        arm("Trigger Trap", 24);
        const game::EntityId spike = arm("Spike Trap", 25);
        const game::EntityId k2 = w.spawnCreature(knightDef, 1, 1, 24, 13).id;
        sim.tick();
        bool spikeFired = false;
        for (int i = 0; i < 3 * game::kTicksPerSecond && !spikeFired; ++i) {
            sim.tick();
            for (const game::Trap& t : w.traps) spikeFired |= t.id == spike && t.rechargedAt > 0;
        }
        CHECK(spikeFired);
        // A fear trap's threat lands on the Knight once it has fired.
        if (game::Creature* k = creature(k2)) { k->life.health = 0; k->life.unconsciousUntil = 0; }
        w.traps.clear();
        arm("Fear Trap", 20);
        const game::EntityId k3 = w.spawnCreature(knightDef, 1, 1, 22, 13).id;
        std::int32_t fear = 0;
        for (int i = 0; i < 3 * game::kTicksPerSecond; ++i) {
            sim.tick();
            if (game::Creature* k = creature(k3)) fear = std::max(fear, k->fight.fear);
        }
        CHECK(fear > 0);
        // Jack in the Box: an imp-like victim; the trap goes.
        if (game::Creature* k = creature(k3)) { k->life.health = 0; k->life.unconsciousUntil = 0; }
        w.traps.clear();
        const game::EntityId jack = arm("Jack In The Box", 27);
        w.spawnCreature(knightDef, 1, 1, 27, 13);
        for (int i = 0; i < 2 * game::kTicksPerSecond; ++i) sim.tick();
        bool jackGone = true;
        for (const game::Trap& t : w.traps) jackGone &= t.id != jack;
        CHECK(jackGone);
        {
            // Without the mana a shot takes: no shot, its powerless effect (Traps.kwd 0x1F4) and its keeper
            // told (0x4A8490 -> 0x4C1A30, message 0x35); being disarmed: no shot at all (0x4A84E0).
            const game::TrapRule* rule = nullptr;
            for (const auto& [id, r] : sim.balance().traps)
                if (r.requiresMana() && r.manaPerShot > 0 && r.trigger == game::TrapTrigger::LineOfSight &&
                    game::recordEffect(levelDefs.traps().find(id), 0x1F4) != 0) { rule = &r; break; }
            CHECK(rule != nullptr);
            for (game::Creature& c : w.creatures) if (c.owner == 1) { c.life.health = 0; c.life.unconsciousUntil = 0; }
            sim.tick();
            w.traps.clear();
            game::Trap t;
            t.id = w.newId(); t.definition = rule->id; t.owner = 3; t.x = 20; t.y = 13; t.health = rule->health;
            w.traps.push_back(t);
            const std::uint16_t powerless = game::recordEffect(levelDefs.traps().find(rule->id), 0x1F4);
            w.spawnCreature(knightDef, 1, 1, 21, 13);
            w.effects.clear(); w.notices.clear();
            bool shown = false;
            for (int i = 0; i < 2 * game::kTicksPerSecond; ++i) {
                w.player(3)->mana = 0;
                sim.tick();
                for (const auto& e : w.effects) shown |= e.effect == powerless;
            }
            CHECK(shown && w.traps.front().firedAt == 0 &&
                  std::any_of(w.notices.begin(), w.notices.end(), [](const auto& n) { return n.to == 3 && n.message == game::PlayerMessage::kTrapsPowerless; }));
            for (int i = 0; i < 2 * game::kTicksPerSecond; ++i) {
                game::Creature& k = w.creatures.back();  // the Knight at it, disarming for good
                w.traps.front().disarmer = k.id;
                w.traps.front().disarmedAt = UINT64_MAX;
                k.job = game::Job{game::JobKind::Disarm, 13 * w.width + 20, -1, w.tick};
                w.player(3)->mana = 100000;
                sim.tick();
            }
            CHECK(w.traps.empty() || w.traps.front().firedAt == 0);
            for (game::Creature& c : w.creatures) if (c.owner == 1) { c.life.health = 0; c.life.unconsciousUntil = 0; }
        }
        // A Troll of keeper 4 disarms keeper 3's spike trap.
        for (game::Creature& c : w.creatures) if (c.owner == 1) { c.life.health = 0; c.life.unconsciousUntil = 0; }
        w.traps.clear();
        const game::EntityId target = arm("Spike Trap", 30);  // far from keeper 3's heart
        const std::int64_t manaBefore = w.player(3)->mana;
        for (game::Creature& c : w.creatures) if (c.owner == 3) { c.life.health = 0; c.life.unconsciousUntil = 0; }  // nobody to fight
        w.player(3)->nextFreeImp = UINT64_MAX;  // nor free imps from its heart
        w.spawnCreature(levelDefs.creatures().findByName("Troll")->id, 4, 1, 29, 13);
        bool disarmed = false;
        for (int i = 0; i < 180 * game::kTicksPerSecond && !disarmed; ++i) {
            sim.tick();
            disarmed = std::none_of(w.traps.begin(), w.traps.end(), [&](const game::Trap& t) { return t.id == target; });
        }
        CHECK(disarmed && sim.balance().traps.at(std::uint8_t(trapId("Spike Trap"))).manaUpkeep == 5);
        std::printf("traps: boulder rolled, trigger fired the spike, fear %d, jack in the box gone, troll %s it, mana %lld -> %lld\n",
                    fear, disarmed ? "disarmed" : "did not disarm", static_cast<long long>(manaBefore),
                    static_cast<long long>(w.player(3)->mana));
    }
    return 0;
}

int checkGuardPost(Context& ctx) {
    [[maybe_unused]] auto& maps = ctx.maps;
    [[maybe_unused]] auto& defs = ctx.defs;
    [[maybe_unused]] auto& error = ctx.error;
    // A Guard Post (Traps.kwd 11, flag 0x800) sends its Guard Room's guards
    // at an enemy it sees (CTrap::tick 0x4A85C7).
    {
        data::LevelData level;
        game::World w;
        CHECK(level.load(maps, "Level1", error) && game::World::fromLevel(defs, level, w, error));
        w.heroParties.clear();
        w.scriptData = data::TriggerScript{};
        w.creatures.erase(std::remove_if(w.creatures.begin(), w.creatures.end(), [](const game::Creature& c) { return c.owner == 1; }),
                          w.creatures.end());
        game::GameOverrides o;
        o.creatures = {{"Goblin", "sight_tiles", 1, {}}};  // neither the guard nor its room knows of the Dwarves:
        o.variables = {{"GUARD_ROOM_REPORTING_DISTANCE_TILES", 1}};  // only the post does
        game::Simulation sim(defs, w, 4, o);
        sim.balance().everythingAvailable = true;
        sim.balance().heartAlarmTiles = 0;  // nor does the heart call its defenders
        sim.addGold(3, 5000);
        sim.submit({game::Command::Kind::PlaceRoom, 3, 17, 28, sim.balance().guardRoom});  // the corridor east of the heart
        sim.tick();
        CHECK(w.tile(17, 28).roomIndex >= 0 && w.rooms[w.tile(17, 28).roomIndex].definition == sim.balance().guardRoom);
        const auto add = [&](std::uint16_t def, game::PlayerId owner, int x, int y) {
            game::Creature c;
            c.id = w.newId();
            c.definition = def;
            c.owner = owner;
            c.hero = owner == 1;
            c.position = c.previous = game::World::tileCenter(x, y);
            w.creatures.push_back(c);
            return c.id;
        };
        const game::EntityId guard = add(7, 3, 16, 28);
        const auto guardNow = [&]() -> game::Creature* {
            for (game::Creature& c : w.creatures) if (c.id == guard) return &c;
            return nullptr;
        };
        { auto ctx = sim.context(); CHECK(game::startJobOfType(ctx, *guardNow(), 6)); }
        for (int i = 0; i < 5 * game::kTicksPerSecond && !(guardNow()->job.kind == game::JobKind::Guard && guardNow()->motion.activity != game::Activity::Walking); ++i) sim.tick();
        CHECK(guardNow()->job.kind == game::JobKind::Guard && guardNow()->life.guardDuty);
        {  // taken off it (a need, a fight), it goes back to guarding before its own choice (0x477A5A)
            game::Creature& g = *guardNow();
            g.job = game::Job{};
            g.job.nextWork = w.tick;
            g.life.lastMoodPick = w.tick;
            bool back = false;
            for (int i = 0; i < 2 * game::kTicksPerSecond && !back; ++i) { sim.tick(); back = guardNow()->job.kind == game::JobKind::Guard; }
            CHECK(back);
            for (int i = 0; i < 5 * game::kTicksPerSecond && guardNow()->motion.activity == game::Activity::Walking; ++i) sim.tick();
            // Away from it, its place in the one-tile room is kept: another finds no room there (0x4E53B0).
            const game::Job guarding = guardNow()->job;
            guardNow()->job = game::Job{};
            game::Creature other = w.spawnCreature(7, 3, 1, 16, 28);
            w.creatures.pop_back();
            { auto ctx = sim.context(); CHECK(!game::startJobOfType(ctx, other, 6)); }
            guardNow()->job = guarding;
        }
        game::Trap post;
        post.id = w.newId();
        post.definition = 11;
        post.owner = 3;
        post.x = 12;
        post.y = 28;  // the heart's far side: out of the guard's own sight (4 tiles)
        post.health = 2000;
        w.traps.push_back(post);
        for (int k = 0; k < 4; ++k) add(14, 1, 12, 26);  // Dwarves two tiles from the post: more than the imps about outweigh
        for (game::Creature& c : w.creatures) if (c.owner == 1) c.willFight = false;  // and they start nothing
        bool sent = false;
        for (int i = 0; i < 4 * game::kTicksPerSecond && !sent; ++i) {
            sim.tick();
            // to the dwarves (spread from 12,26 as they push apart)
            sent = guardNow()->job.kind == game::JobKind::Explore && std::abs(guardNow()->job.tile % w.width - 12) <= 1 &&
                   std::abs(guardNow()->job.tile / w.width - 26) <= 1;
        }
        CHECK(sent);
    }
    return 0;
}

int checkSentry(Context& ctx) {
    [[maybe_unused]] auto& maps = ctx.maps;
    [[maybe_unused]] auto& defs = ctx.defs;
    [[maybe_unused]] auto& error = ctx.error;
    // A Sentry Trap's Cannon Ball (Shots.kwd flag 0x20: it aims) flies at its
    // target from the trap (0x4A7FD0) and hurts it on arriving.
    {
        data::LevelData level;
        game::World w;
        CHECK(level.load(maps, "Level1", error) && game::World::fromLevel(defs, level, w, error));
        w.heroParties.clear();
        w.scriptData = data::TriggerScript{};
        w.creatures.clear();
        game::Simulation sim(defs, w, 6);
        const std::uint8_t path = defs.terrain().findByName("Claimed Path")->id;
        for (int x = 8; x <= 16; ++x) { w.tile(x, 22).terrain = path; w.tile(x, 22).owner = 3; }
        w.rebuildRooms(defs);
        game::Trap t;
        t.id = w.newId();
        t.definition = defs.bank(data::DefinitionKind::Traps).findByName("Sentry Trap")->id;
        t.owner = 3;
        t.x = 9;
        t.y = 22;
        t.health = 1000;
        t.heading = 3.14159265f;  // facing west, away from the knight: it turns an eighth of a circle a turn (0x4B2AE0)
        w.traps.push_back(t);
        const game::TrapRule sentry = game::TrapRule::from(*defs.bank(data::DefinitionKind::Traps).findByName("Sentry Trap"));
        CHECK(sentry.muzzle[0] == 0 && sentry.muzzle[1] == -2048 && sentry.muzzle[2] == 2170);
        game::Creature& k = w.spawnCreature(defs.creatures().findByName("Knight")->id, 1, 1, 13, 22);
        k.hero = true;
        k.job.nextWork = ~0ull;
        const game::EntityId kid = k.id;
        sim.tick();  // health is set on the first tick
        std::int32_t before = 0;
        for (const game::Creature& c : w.creatures) if (c.id == kid) before = c.life.health;
        bool flew = false;
        std::int32_t after = before;
        game::World::Shot first{};
        float turnedBy = 0;
        for (int i = 0; i < 6 * game::kTicksPerSecond; ++i) {
            sim.tick();
            if (i == 0) turnedBy = 3.14159265f - std::abs(w.traps.back().heading);
            if (!flew && !w.shots.empty()) first = w.shots.front();
            flew |= !w.shots.empty();
            for (const game::Creature& c : w.creatures) if (c.id == kid) after = c.life.health;
        }
        std::printf("sentry trap: a cannon ball in flight %d, the knight %d -> %d\n", int(flew), before, after);
        CHECK(flew && after < before);
        // from the muzzle: 2048 ahead of the trap's centre the way it faced, at 2170 up
        const game::Fixed3 centre = game::World::tileCenter(9, 22);
        std::printf("sentry trap: turned %.2f rad in its first turn; the ball left %d from the centre at height %d\n", turnedBy,
                    std::abs(first.at.x - centre.x) + std::abs(first.at.y - centre.y), first.at.z);
        CHECK(std::abs(turnedBy - 3.14159265f / 4) < 0.01f && first.at.z >= 2170 - 1000 && std::abs(first.at.x - centre.x) >= 1500);
    }
    {
        // A creature's cast leads a moving target (0x498870: its move a turn x whole tiles off x 3/2); a trap's
        // shot does not. And a radial area (type 2) hurts other owners' doors and traps (0x4AC6D0).
        data::LevelData level;
        game::World w;
        CHECK(level.load(maps, "Level1", error) && game::World::fromLevel(defs, level, w, error));
        w.heroParties.clear();
        w.scriptData = data::TriggerScript{};
        w.creatures.clear();
        game::Simulation sim(defs, w, 6);
        game::Creature& k = w.spawnCreature(defs.creatures().findByName("Knight")->id, 1, 1, 14, 22);
        k.previous = {k.position.x, k.position.y - 200, k.position.z};  // walking south (+y) 200 a tick
        game::SystemContext ctx = sim.context();
        const game::ShotRule* bolt = nullptr;
        for (const auto& [id, r] : sim.balance().shots) if (r.speedX4096 > 0 && r.area == 0 && bolt == nullptr) bolt = &r;
        CHECK(bolt != nullptr);
        const game::Fixed3 from = game::World::tileCenter(9, 22);
        game::launchShotFrom(ctx, *bolt, 1, 0, 3, 0, from, k, 20 * game::kTile, true);
        game::launchShotFrom(ctx, *bolt, 1, 0, 3, 0, from, k, 20 * game::kTile, false);
        CHECK(w.shots.size() == 2);
        std::printf("casts: led shot heads %d sideways a tick, a trap's %d\n", w.shots[0].dy, w.shots[1].dy);
        CHECK(w.shots[0].dy > 0 && w.shots[1].dy == 0);
        w.shots.clear();
        const game::ShotRule* burst = nullptr;
        for (const auto& [id, r] : sim.balance().shots) if (r.area == 2 && r.category != 7 && burst == nullptr) burst = &r;
        CHECK(burst != nullptr);
        game::Trap trap;
        trap.id = w.newId(); trap.definition = 1; trap.owner = 3; trap.x = 10; trap.y = 22; trap.health = 5000;
        w.traps.push_back(trap);
        game::Door door;
        door.id = w.newId(); door.definition = 1; door.owner = 3; door.x = 11; door.y = 22; door.health = 5000;
        w.doors.push_back(door);
        game::spawnShot(ctx, *burst, 1000, 3, 4, 0, game::World::tileCenter(10, 22));  // keeper 4's burst beside them
        for (int i = 0; i < game::kTicksPerSecond; ++i) sim.tick();
        const auto left = [](const auto& list, game::EntityId id) {  // its health, 0 when broken and gone
            for (const auto& e : list) if (e.id == id) return e.health;
            return 0;
        };
        const std::int32_t trapLeft = left(w.traps, trap.id), doorLeft = left(w.doors, door.id);
        std::printf("areas: a burst left keeper 3's trap %d, door %d\n", trapLeft, doorLeft);
        CHECK(trapLeft < 5000 && doorLeft < 5000);
    }
    return 0;
}

int checkDoorMotion(Context& ctx) {
    [[maybe_unused]] auto& maps = ctx.maps;
    [[maybe_unused]] auto& defs = ctx.defs;
    [[maybe_unused]] auto& error = ctx.error;
    // A door opens while one of its keeper's creatures is in it (CDoor::tick 0x4A606A) and
    // shuts after; shut, it blocks a trap's line (0x4511A0).
    for (auto [door, key] : {std::pair{1, 17}, {2, 104}, {3, 105}, {4, 106}, {5, 107}, {8, 137}}) {
        const auto* def = defs.doors().find(door);
        CHECK(def != nullptr && game::DoorRule::from(*def).keyObject == key && defs.objects().find(key) != nullptr);
    }
    std::printf("doors: six original lock display objects resolve through Doors.kwd\n");
    {
        data::LevelData level;
        data::GameDefinitions levelDefs;
        game::World w;
        CHECK(level.load(maps, "Level3", error) && level.definitions(maps, defs, levelDefs, error) &&
              game::World::fromLevel(levelDefs, level, w, error));
        game::Simulation sim(levelDefs, w, 4);
        game::Door* door = nullptr;
        for (game::Door& d : w.doors) if (d.x == 24 && d.y == 8) door = &d;
        CHECK(door != nullptr && !door->open);
        game::Creature& knight = w.spawnCreature(levelDefs.creatures().findByName("Knight")->id, 1, 1, 24, 8);
        knight.hero = true;
        const game::EntityId kid = knight.id;
        sim.tick();
        const bool opened = door->open && door->openChangedAt == w.tick - 1;
        w.creatures.erase(std::remove_if(w.creatures.begin(), w.creatures.end(), [&](const game::Creature& c) { return c.id == kid; }), w.creatures.end());
        sim.tick();
        std::printf("door: %s for its keeper's knight, %s after\n", opened ? "opened" : "shut", door->open ? "open" : "shut");
        CHECK(opened && !door->open);
    }
    return 0;
}

int checkAttackTrap(Context& ctx) {
    [[maybe_unused]] auto& maps = ctx.maps;
    [[maybe_unused]] auto& defs = ctx.defs;
    [[maybe_unused]] auto& error = ctx.error;
    // With no creature or heart to fight, a creature breaks an enemy trap in sight
    // (0x45CB00's fallback, battle state 0xC7): Level3's hero sentry by the
    // keeper's troll.
    {
        data::LevelData level;
        data::GameDefinitions levelDefs;
        game::World w;
        CHECK(level.load(maps, "Level3", error) && level.definitions(maps, defs, levelDefs, error) &&
              game::World::fromLevel(levelDefs, level, w, error));
        w.heroParties.clear();
        w.scriptData = data::TriggerScript{};
        w.creatures.erase(std::remove_if(w.creatures.begin(), w.creatures.end(), [](const game::Creature& c) { return c.owner == 1; }), w.creatures.end());
        game::Simulation sim(levelDefs, w, 8);
        w.traps.erase(std::remove_if(w.traps.begin(), w.traps.end(), [](const game::Trap& t) { return !(t.x == 24 && t.y == 14); }), w.traps.end());
        game::Trap* sentry = nullptr;
        for (game::Trap& t : w.traps) if (t.x == 24 && t.y == 14) sentry = &t;
        CHECK(sentry != nullptr);
        const game::EntityId sentryId = sentry->id;
        game::Creature& troll = w.spawnCreature(levelDefs.creatures().findByName("Troll")->id, 3, 6, 26, 14);
        troll.life.health = sim.stats(troll.definition, 6).hp;
        const game::EntityId trollId = troll.id;
        bool attacked = false, broken = false;
        for (int i = 0; i < 120 * game::kTicksPerSecond && !broken; ++i) {
            sim.tick();
            for (const game::Creature& c : w.creatures) attacked |= c.id == trollId && c.job.kind == game::JobKind::AttackTrap;
            broken = std::none_of(w.traps.begin(), w.traps.end(), [&](const game::Trap& t) { return t.id == sentryId; });
        }
        std::printf("trap fight: the troll %s the sentry, it is %s\n", attacked ? "attacked" : "left", broken ? "broken" : "standing");
        CHECK(attacked && broken);
    }
    return 0;
}

int checkWorkshop(Context& ctx) {
    [[maybe_unused]] auto& maps = ctx.maps;
    [[maybe_unused]] auto& defs = ctx.defs;
    [[maybe_unused]] auto& error = ctx.error;
    // Workshop, doors and traps (Workshop.cpp, Defences.cpp, from DKII-DX.exe):
    // a paid Spike Trap blueprint is queued, a Troll in the Workshop builds its
    // crate, an imp arms it, and it hurts a hero stepping on it; a Wooden Door
    // in a corridor is broken down by a hero that has to pass.
    {
        data::LevelData level;
        game::World w;
        CHECK(level.load(maps, "Level1", error) && game::World::fromLevel(defs, level, w, error));
        w.heroParties.clear();
        w.scriptData = data::TriggerScript{};
        game::Simulation sim(defs, w, 13);
        sim.balance().everythingAvailable = true;
        for (game::Player& p : w.players) p.nextFreeImp = UINT64_MAX;  // the imps it has are the ones it works with
        const std::uint8_t workshopTerrain = defs.terrain().findByName("Work Shop")->id;
        for (int y = 29; y <= 31; ++y)
            for (int x = 11; x <= 13; ++x) {
                w.tile(x, y).terrain = workshopTerrain;
                w.tile(x, y).owner = 3;
            }
        w.rebuildRooms(defs);
        sim.addGold(3, 20000);
        w.spawnCreature(defs.creatures().findByName("Troll")->id, 3, 1, 12, 30);
        const std::uint8_t spike = static_cast<std::uint8_t>(defs.bank(data::DefinitionKind::Traps).findByName("Spike Trap")->id);
        const game::TrapRule& spikeRule = sim.balance().traps.at(spike);
        int tx = -1, ty = -1;  // claimed path outside rooms
        for (int y = 0; y < w.height && tx < 0; ++y)
            for (int x = 0; x < w.width && tx < 0; ++x)
                if (w.tile(x, y).owner == 3 && w.tile(x, y).roomIndex < 0 && !sim.rules()[w.tile(x, y).terrain].solid) { tx = x; ty = y; }
        CHECK(tx >= 0);
        const std::int64_t goldBefore = w.player(3)->gold;
        sim.submit({game::Command::Kind::PlaceTrap, 3, tx, ty, spike});
        sim.tick();
        CHECK(w.traps.size() == 1 && w.traps[0].blueprint && w.player(3)->manufacture.size() == 1);
        CHECK(w.player(3)->gold == goldBefore - spikeRule.goldCost);
        std::uint64_t armedAt = 0;
        for (int i = 0; i < 600 * game::kTicksPerSecond && !armedAt; ++i) {
            sim.tick();
            if (!w.traps.empty() && !w.traps[0].blueprint) armedAt = w.tick;
        }
        CHECK(armedAt > 0 && w.player(3)->manufacture.empty());
        // A crate dropped by its carrier (the worker taken off its job) onto an unarmed blueprint of its
        // type lands there and arms it (object state 1, 0x49EF90).
        {
            int bx = -1, by = -1;
            for (int y = 0; y < w.height && bx < 0; ++y)
                for (int x = 0; x < w.width && bx < 0; ++x)
                    if ((x != tx || y != ty) && w.tile(x, y).owner == 3 && w.tile(x, y).roomIndex < 0 && !sim.rules()[w.tile(x, y).terrain].solid) { bx = x; by = y; }
            sim.submit({game::Command::Kind::PlaceTrap, 3, bx, by, spike});
            sim.tick();
            const auto blueprint = [&]() { return std::count_if(w.traps.begin(), w.traps.end(), [&](const game::Trap& t) { return t.x == bx && t.y == by && t.blueprint; }); };
            CHECK(blueprint() == 1);
            game::Creature& carrier = w.spawnCreature(sim.balance().workerCreature, 3, 1, bx, by);
            game::Object crate;
            crate.id = w.newId();
            crate.definition = spikeRule.crateObject;
            crate.owner = 3;
            crate.position = carrier.position;
            crate.crate = {true, std::uint8_t(game::DefenceKind::Trap), spike};
            crate.carriedBy = carrier.id;
            const game::EntityId crateId = crate.id;
            w.objects.push_back(crate);
            sim.tick();
            const bool used = std::none_of(w.objects.begin(), w.objects.end(), [&](const game::Object& o) { return o.id == crateId; });
            std::printf("workshop: a dropped crate on its blueprint armed it %d\n", int(blueprint() == 0 && used));
            CHECK(blueprint() == 0 && used);
        }
        // A hero on it: a spike's shot damage.
        game::Creature& dwarf = w.spawnCreature(defs.creatures().findByName("Dwarf")->id, game::kGoodPlayer, 1, tx, ty);
        const game::EntityId dwarfId = dwarf.id;
        sim.tick();
        const auto health = [&](game::EntityId id) {
            for (const game::Creature& c : w.creatures) if (c.id == id) return c.life.health;
            return INT32_MIN;
        };
        // The spike fires on the hero's first tick there: compare with full health.
        const std::int32_t before = sim.stats(defs.creatures().findByName("Dwarf")->id).hp;
        for (int i = 0; i < 2 * game::kTicksPerSecond; ++i) sim.tick();
        const std::int32_t hurt = health(dwarfId);
        CHECK(hurt == INT32_MIN || hurt <= before - sim.balance().shots.at(spikeRule.shot).data1);
        // A Wooden Door of the keeper in a corridor cut into rock: a hero
        // walking through stops at it and breaks it down (alone: the keeper's
        // creatures would draw it into fights).
        w.creatures.clear();
        const std::uint8_t claimed = defs.terrain().findByName("Claimed Path")->id;
        for (int x = 3; x <= 9; ++x) { w.tile(x, 35).terrain = claimed; w.tile(x, 35).owner = 3; }
        game::Door door;
        door.id = w.newId();
        door.definition = static_cast<std::uint16_t>(defs.bank(data::DefinitionKind::Doors).findByName("Wooden Door")->id);
        door.owner = 3;
        door.x = 6;
        door.y = 35;
        door.health = sim.balance().doors.at(static_cast<std::uint8_t>(door.definition)).health;
        w.doors.push_back(door);
        game::Creature& knight = w.spawnCreature(defs.creatures().findByName("Knight")->id, game::kGoodPlayer, 1, 3, 35);
        const game::EntityId knightId = knight.id;
        for (int x = 4; x <= 9; ++x) knight.motion.path.push_back(35 * w.width + x);
        knight.motion.activity = game::Activity::Walking;
        bool blocked = false, through = false;
        for (int i = 0; i < 120 * game::kTicksPerSecond && !through; ++i) {
            sim.tick();
            for (const game::Creature& c : w.creatures)
                if (c.id == knightId) {
                    blocked |= c.motion.blockedBy == door.id;
                    through = c.position.x / game::kTile > 6;
                }
        }
        CHECK(blocked && through && std::none_of(w.doors.begin(), w.doors.end(), [&](const game::Door& d) { return d.id == door.id; }));
        std::printf("workshop: spike trap armed at tick %llu, hero hurt %d -> %d, door broken through\n",
                    static_cast<unsigned long long>(armedAt), before, hurt);
        // The keeper locks a door after one of its creatures set out through it: the creature stops
        // at it and does not harm it; unlocked, the same way is open again.
        w.creatures.clear();
        door.id = w.newId();
        door.health = sim.balance().doors.at(static_cast<std::uint8_t>(door.definition)).health;
        door.locked = true;
        w.doors.push_back(door);
        const auto walk = [&](int from, int to) {
            game::Creature& goblin = w.spawnCreature(defs.creatures().findByName("Goblin")->id, 3, 1, from, 35);
            goblin.willFight = false;
            for (int x = from + 1; x <= to; ++x) goblin.motion.path.push_back(35 * w.width + x);
            goblin.motion.activity = game::Activity::Walking;
            return goblin.id;
        };
        const auto tileOf = [&](game::EntityId id) {
            for (const game::Creature& c : w.creatures) if (c.id == id) return c.position.x / game::kTile;
            return -1;
        };
        const game::EntityId stopped = walk(3, 9);
        int furthest = 0;
        for (int i = 0; i < 20 * game::kTicksPerSecond; ++i) { sim.tick(); furthest = std::max(furthest, tileOf(stopped)); }
        CHECK(furthest == 5 && w.doors.back().id == door.id && w.doors.back().health == door.health);
        game::Pathfinder pf(sim.rules());
        std::vector<std::int32_t> route;
        CHECK(!pf.find(w, 3, 35, 9, 35, 3, route) && pf.find(w, 3, 35, 9, 35, 4, route));  // its own may not; an enemy plans through, to break it
        sim.submit({game::Command::Kind::ToggleDoorLock, 3, 6, 35});
        sim.tick();
        CHECK(!w.doors.back().locked);
        w.creatures.clear();
        const game::EntityId passes = walk(3, 9);
        bool passed = false;
        for (int i = 0; i < 20 * game::kTicksPerSecond && !passed; ++i) { sim.tick(); passed = tileOf(passes) > 6; }
        CHECK(passed && w.doors.back().id == door.id);
        std::printf("doors: a locked door stops its keeper's creature on a way planned before, an unlocked one lets it by\n");
    }
    return 0;
}

}  // namespace core_check
