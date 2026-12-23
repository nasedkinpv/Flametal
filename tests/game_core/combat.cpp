#include "Checks.h"

namespace core_check {

int checkHeroTunnel(Context& ctx) {
    [[maybe_unused]] auto& maps = ctx.maps;
    [[maybe_unused]] auto& defs = ctx.defs;
    [[maybe_unused]] auto& error = ctx.error;
    // Hero tunnelling (0x485B80): a Dwarf walled in by rock, sent to kill
    // keeper 3, digs its way out towards the heart.
    {
        data::LevelData level;
        game::World w;
        CHECK(level.load(maps, "Level1", error) && game::World::fromLevel(defs, level, w, error));
        w.heroParties.clear();
        w.scriptData = data::TriggerScript{};
        w.creatures.clear();
        game::Simulation sim(defs, w, 6);
        const std::uint8_t rock = defs.terrain().findByName("Rock")->id, dirt = defs.terrain().findByName("Dirt Path")->id;
        int px = -1, py = -1;  // a rock tile with rock all round, a few tiles off keeper 3's ground
        for (int y = 2; y + 2 < w.height && px < 0; ++y)
            for (int x = 2; x + 2 < w.width && px < 0; ++x) {
                bool walled = true;
                for (int dy = -1; dy <= 1; ++dy)
                    for (int dx = -1; dx <= 1; ++dx) walled = walled && w.tile(x + dx, y + dy).terrain == rock;
                bool near = false;
                for (int dy = -4; dy <= 4; ++dy)
                    for (int dx = -4; dx <= 4; ++dx) near = near || (w.inside(x + dx, y + dy) && w.tile(x + dx, y + dy).owner == 3);
                if (walled && near) px = x, py = y;
            }
        CHECK(px >= 0);
        w.tile(px, py).terrain = dirt;
        w.tile(px, py).owner = game::kNeutralPlayer;
        game::Creature& d = w.spawnCreature(14, game::kGoodPlayer, 1, px, py);
        d.objective = 19;
        d.objectivePlayer = 3;
        const game::EntityId id = d.id;
        int dug = 0;
        for (int i = 0; i < 90 * game::kTicksPerSecond; ++i) sim.tick();
        for (int dy = -4; dy <= 4; ++dy)
            for (int dx = -4; dx <= 4; ++dx)
                if (w.inside(px + dx, py + dy) && (dx || dy) && w.tile(px + dx, py + dy).terrain == dirt) ++dug;
        const game::Creature* moved = nullptr;
        for (const game::Creature& c : w.creatures) if (c.id == id) moved = &c;
        CHECK(dug > 0 && (moved == nullptr || moved->position.x / game::kTile != px || moved->position.y / game::kTile != py));
        std::printf("tunnel: a walled-in Dwarf dug %d tiles towards keeper 3\n", dug);
    }
    return 0;
}

int checkMelee(Context& ctx) {
    [[maybe_unused]] auto& maps = ctx.maps;
    [[maybe_unused]] auto& defs = ctx.defs;
    [[maybe_unused]] auto& error = ctx.error;
    // Melee (DKII-DX.exe, see systems/Combat.cpp): a Goblin and a Dwarf meet
    // on Level1's claimed floor; swings land every recharge, the loser is
    // knocked out (Dwarf/Goblin records leave a body), dies after the dying
    // time and leaves a body (Defeated.cpp).
    {
        data::LevelData level;
        game::World w;
        CHECK(level.load(maps, "Level1", error) && game::World::fromLevel(defs, level, w, error));
        w.heroParties.clear();
        w.scriptData = data::TriggerScript{};  // no script: just the two of them
        w.creatures.clear();                   // (the keeper's imps would join in: an Imp fights too)
        game::Simulation sim(defs, w, 4);
        const auto spawn = [&](std::uint16_t def, game::PlayerId owner, int x, int y) {
            game::Creature c;
            c.id = w.newId();
            c.definition = def;
            c.owner = owner;
            c.hero = owner == 1;
            c.position = game::World::tileCenter(x, y);
            c.previous = c.position;
            w.creatures.push_back(c);
            return c.id;
        };
        const game::EntityId goblin = spawn(7, 3, 12, 28), dwarf = spawn(14, 1, 16, 28);  // the heart ring's two sides
        const game::CreatureStats& gs = sim.stats(7);
        const game::CreatureStats& ds = sim.stats(14);
        CHECK(gs.meleeDamage == 170 && gs.meleeRechargeTurns == 5 && gs.sightTiles == 4 && ds.fightStyle == 3);
        const auto health = [&](game::EntityId id) -> std::int32_t {
            for (const game::Creature& c : w.creatures) if (c.id == id) return c.life.health;
            return INT32_MIN;
        };
        std::int32_t dwarfStart = 0;
        std::uint64_t firstHit = 0, downAt = 0;
        for (int i = 0; i < 120 * game::kTicksPerSecond && !downAt; ++i) {
            sim.tick();
            if (!dwarfStart) dwarfStart = health(dwarf);
            if (!firstHit && health(dwarf) < dwarfStart) {
                firstHit = w.tick;
                CHECK(dwarfStart - health(dwarf) == gs.meleeDamage);
            }
            if (health(dwarf) < 1 || health(goblin) < 1) downAt = w.tick;
        }
        CHECK(firstHit > 0 && downAt > firstHit);
        bool bodyLies = false;
        for (const game::Creature& c : w.creatures) bodyLies |= c.life.health < 1 && c.life.unconsciousUntil > w.tick;
        CHECK(bodyLies);
        // It stays down for CREATURE_DYING_STATE_DURATION_SECONDS (nobody here
        // has a lair or prison to carry it to), then dies and leaves a body.
        const game::EntityId downed = health(dwarf) < 1 ? dwarf : goblin;
        bool stoodUp = false;
        for (int i = 0; i < (sim.balance().dyingSeconds + 1) * game::kTicksPerSecond; ++i) {
            sim.tick();
            stoodUp |= health(downed) != INT32_MIN && health(downed) >= 1;
        }
        CHECK(!stoodUp && sim.balance().dyingSeconds == 60);
        CHECK((health(dwarf) == INT32_MIN || health(goblin) == INT32_MIN) && w.bodies.size() == 1);
        std::printf("combat: first hit at tick %llu, %s down at tick %llu\n", static_cast<unsigned long long>(firstHit),
                    health(dwarf) == INT32_MIN ? "dwarf" : "goblin", static_cast<unsigned long long>(downAt));
        // A Knight set on an imp that does not fight it, with a Black Knight beating it from behind: it turns
        // on the one fighting it rather than keep after the imp.
        w.creatures.clear();
        w.bodies.clear();
        const game::EntityId imp = spawn(1, 3, 16, 26), knight = spawn(defs.creatures().findByName("Knight")->id, 1, 13, 26),
                             attacker = spawn(defs.creatures().findByName("Black Knight")->id, 3, 12, 29);  // round the heart's ring
        const auto find = [&](game::EntityId id) -> game::Creature* {
            for (game::Creature& c : w.creatures) if (c.id == id) return &c;
            return nullptr;
        };
        find(imp)->willFight = false;
        sim.tick();
        find(knight)->job = game::Job{game::JobKind::Fight, -1, -1, w.tick};
        find(knight)->job.target = imp;
        bool turned = false;
        for (int i = 0; i < 20 * game::kTicksPerSecond && !turned && find(knight) != nullptr; ++i) {
            if (find(imp) != nullptr) { find(imp)->life.health = sim.stats(1).hp; find(imp)->willFight = false; }  // it lives, and keeps out of it
            sim.tick();
            turned = find(knight) != nullptr && find(knight)->job.kind == game::JobKind::Fight && find(knight)->job.target == attacker;
        }
        CHECK(turned);
        std::printf("combat: a fighter chasing one that is not fighting it turns on the one that is\n");
        // Alone with an imp that only runs, a hero lets it go after GOOD_CREATURES_CHASE_ENEMY_DURATION_SECONDS
        // of chasing (0x471134); a flanker, it then passes over those running for a while (0x45BBB4) -
        // the imp, though, stops once out of its sight, and standing still is fair game again.
        w.creatures.clear();
        const game::EntityId runner = spawn(1, 3, 16, 26), dwarf2 = spawn(14, 1, 12, 26);
        find(runner)->willFight = false;
        sim.tick();
        find(dwarf2)->job = game::Job{game::JobKind::Fight, -1, -1, w.tick};
        find(dwarf2)->job.target = runner;
        std::uint64_t letGo = 0;
        const std::uint64_t chaseFrom = w.tick;
        for (int i = 0; i < 20 * game::kTicksPerSecond && !letGo && find(dwarf2) != nullptr && find(runner) != nullptr; ++i) {
            find(runner)->life.health = sim.stats(1).hp;
            find(runner)->willFight = false;
            sim.tick();
            if (find(dwarf2)->fight.avoidRunnersUntil > w.tick) letGo = w.tick;
        }
        CHECK(letGo > chaseFrom + 3 * game::kTicksPerSecond);
        CHECK(find(dwarf2) != nullptr && !(find(dwarf2)->job.kind == game::JobKind::Fight && find(dwarf2)->job.target == runner));
        std::printf("combat: a hero lets a running imp go %.1f s into the chase\n",
                    double(letGo - chaseFrom) / game::kTicksPerSecond);
        // Attacked by another (0x45AA20): alone on its target a fighter keeps it; with a comrade on the
        // same target it turns on the attacker.
        w.creatures.clear();
        const std::uint16_t blackKnight = defs.creatures().findByName("Black Knight")->id;
        const game::EntityId king = spawn(defs.creatures().findByName("King Reginald")->id, 1, 13, 26), held = spawn(blackKnight, 3, 14, 26),
                             striker = spawn(blackKnight, 3, 12, 29);
        sim.tick();
        const auto setFight = [&](game::EntityId who, game::EntityId on) {
            game::Creature* c = find(who);
            if (c == nullptr || (c->job.kind == game::JobKind::Fight && c->job.target == on)) return;
            c->job = game::Job{game::JobKind::Fight, -1, -1, w.tick};
            c->job.target = on;
        };
        setFight(king, held);
        const auto heal = [&] {
            for (game::Creature& c : w.creatures) { c.life.health = sim.stats(c.definition).hp; c.fight.fear = c.fight.tempFear = 0; c.fight.overThreat = 0; }
        };
        bool kept = true, hit = false;
        for (int i = 0; i < 15 * game::kTicksPerSecond; ++i) {
            heal();
            setFight(held, king);
            setFight(striker, king);
            sim.tick();
            hit |= find(king)->fight.struckBy == striker;
            if (hit) kept &= find(king)->job.kind == game::JobKind::Fight && find(king)->job.target == held;
        }
        CHECK(hit && kept);
        const game::EntityId comrade = spawn(14, 1, 15, 26);
        bool switched = false;
        for (int i = 0; i < 15 * game::kTicksPerSecond && !switched; ++i) {
            heal();
            setFight(held, king);
            setFight(striker, king);
            setFight(comrade, held);
            sim.tick();
            switched = find(king)->job.kind == game::JobKind::Fight && find(king)->job.target == striker;
        }
        CHECK(switched);
        std::printf("combat: attacked by another, a fighter alone on its target keeps it, with a comrade on it turns\n");
    }
    return 0;
}

int checkFights(Context& ctx) {
    [[maybe_unused]] auto& maps = ctx.maps;
    [[maybe_unused]] auto& defs = ctx.defs;
    [[maybe_unused]] auto& error = ctx.error;
    // Fights (systems/Combat.cpp, Shots.cpp): a Warlock casts its fireball
    // (CreatureSpells.kwd 1: data1 300, range 4 tiles) from afar; armour
    // halves a blow (0x4b2ce0); a Goblin (fear 50) facing a Knight (threat
    // 213) far from its heart flees.
    {
        const auto fightOn = [&](std::uint16_t a, std::uint16_t b, int gap, auto&& setup, auto&& until) -> std::uint64_t {
            data::LevelData level;
            game::World w;
            if (!level.load(maps, "Level1", error) || !game::World::fromLevel(defs, level, w, error)) return 0;
            w.heroParties.clear();
            w.scriptData = data::TriggerScript{};
            w.creatures.clear();  // just the two of them
            for (game::Player& p : w.players) p.nextFreeImp = UINT64_MAX;  // no free imps from the heart either
            game::Simulation sim(defs, w, 4);
            for (game::PlayerId owner : {game::PlayerId(3), game::PlayerId(1)}) {
                game::Creature c;
                c.id = w.newId();
                c.definition = owner == 3 ? a : b;
                c.owner = owner;
                c.hero = owner == 1;
                c.position = game::World::tileCenter(owner == 3 ? 12 : 12 + gap, 26);  // along the heart's north ring
                c.previous = c.position;
                w.creatures.push_back(c);
            }
            setup(sim, w);
            std::int32_t start[2] = {sim.stats(a).hp, sim.stats(b).hp};
            for (int i = 0; i < 60 * game::kTicksPerSecond; ++i) {
                sim.tick();
                if (w.creatures.size() < 2) break;
                if (until(w, start)) return w.tick;
            }
            return std::uint64_t(0);
        };
        const std::uint16_t warlock = defs.creatures().findByName("Warlock")->id;
        const std::uint16_t goblin = defs.creatures().findByName("Goblin")->id;
        const std::uint16_t knight = defs.creatures().findByName("Knight")->id;
        const std::uint16_t dwarf = 14;
        bool farHit = false;
        const std::uint64_t fireball = fightOn(warlock, dwarf, 3, [](game::Simulation&, game::World&) {},
            [&](game::World& w, std::int32_t* start) {
                if (w.creatures[1].life.health >= start[1]) return false;
                // Its first harm is the fireball's 300, not a blow; it goes the Warlock's cast delay (11
                // turns, 0x498870) after the decision, the Dwarf closing in meanwhile.
                farHit = start[1] - w.creatures[1].life.health == 300 &&
                         std::abs(w.creatures[0].position.x - w.creatures[1].position.x) > game::kTile / 2 && w.tick >= 11 * 5;
                return true;
            });
        CHECK(fireball > 0 && farHit);
        // Stunned (0xED0: a Bile Demon 20 turns), it takes double damage (0x4B2EA9); an Imp's stun is
        // nothing but the job it drops (0x4A4870).
        {
            data::LevelData level;
            game::World w;
            CHECK(level.load(maps, "Level1", error) && game::World::fromLevel(defs, level, w, error));
            game::Simulation sim(defs, w, 4);
            sim.tick();
            w.creatures.clear();  // the slap takes whoever is on its tile: only the Bile Demon (no imp walking by)
            game::Creature& bile = w.spawnCreature(defs.creatures().findByName("Bile Demon")->id, 3, 1, 12, 26);
            const game::EntityId bid = bile.id;
            sim.tick();
            game::Creature* b = nullptr;
            for (game::Creature& c : w.creatures) if (c.id == bid) b = &c;
            game::SystemContext sctx = sim.context();
            const std::int32_t h0 = b->life.health;
            game::hurtCreature(sctx, *b, 100);
            const std::int32_t plain = h0 - b->life.health;
            game::stun(sctx, *b);
            const bool stunned = b->stunned(w.tick);
            const std::int32_t h1 = b->life.health;
            game::hurtCreature(sctx, *b, 100);
            const std::int32_t doubled = h1 - b->life.health;
            // Slapped, it gets up at once (0x48B8A0).
            sim.submit({game::Command::Kind::Slap, 3, b->position.x / game::kTile, b->position.y / game::kTile});
            sim.tick();
            const bool up = !b->stunned(w.tick);
            std::printf("stun: a Bile Demon stunned %d, 100 takes %d, stunned %d; slapped, up %d\n", int(stunned), plain, doubled, int(up));
            CHECK(stunned && plain == 100 && doubled == 200 && up);
        }
        // A Grenade (Shots.kwd 18, mass 8192, bouncing) falls (0x4B2030): thrown at a Knight 4 tiles off,
        // it bounces lower and lower and comes to lie on the floor.
        {
            data::LevelData level;
            game::World w;
            CHECK(level.load(maps, "Level1", error) && game::World::fromLevel(defs, level, w, error));
            w.creatures.clear();
            game::Simulation sim(defs, w, 4);
            sim.tick();
            game::Creature& knight = w.spawnCreature(defs.creatures().findByName("Knight")->id, 1, 1, 16, 26);
            game::SystemContext gctx = sim.context();
            const game::ShotRule& grenade = sim.balance().shots.at(18);
            game::launchShotFrom(gctx, grenade, 100, 0, 3, 0, game::World::tileCenter(12, 26), knight, 0);
            const std::int32_t z0 = w.shots.empty() ? -1 : w.shots.front().at.z;
            // Each rebound lower (2/3, 0x4B5020) until it lies on the floor, before its life (16 turns) ends.
            std::int32_t peaks[2] = {0, 0}, bounces = 0, top = 0;
            bool resting = false;
            for (int i = 0; i < 75 && !w.shots.empty(); ++i) {
                sim.tick();
                const game::World::Shot& g = w.shots.front();
                top = std::max(top, g.at.z);
                if (g.at.z == 0 && top > 0) { if (bounces < 2) peaks[bounces] = top; ++bounces; top = 0; }
                resting = g.at.z == 0 && g.dz == 0;
            }
            std::printf("grenade: thrown from z %d, bounces %d (peaks %d, %d), resting %d\n", z0, bounces, peaks[0], peaks[1], int(resting));
            CHECK(z0 > 0 && bounces >= 2 && peaks[1] < peaks[0] && resting);
        }
        // A shot meets an enemy's shut door as a wall and the door takes its data1 (0x4529A0): a sentry
        // bolt up Level4's corridor at the heroes' door (24, 14).
        {
            data::LevelData level;
            game::World w;
            CHECK(level.load(maps, "Level4", error) && game::World::fromLevel(defs, level, w, error));
            w.creatures.clear();
            game::Simulation sim(defs, w, 4);
            sim.tick();
            game::Door* door = nullptr;
            for (game::Door& d : w.doors) if (d.x == 24 && d.y == 14) door = &d;
            CHECK(door != nullptr);
            const std::int32_t full = door->health;
            game::World::Shot shot;
            shot.shot = 44;
            shot.data1 = 300;
            shot.owner = 3;
            shot.at = game::World::tileCenter(24, 17);
            shot.at.z = game::kTile / 2;
            shot.dy = -400;
            shot.ticksLeft = 1 << 30;
            shot.turnsLeft = 1 << 30;
            w.shots.push_back(shot);
            for (int i = 0; i < 40; ++i) sim.tick();
            std::printf("shots and doors: the heroes' door %d -> %d, the bolt %s\n", full, door->health, w.shots.empty() ? "spent" : "on");
            CHECK(door->health <= full - 300 + 50);
        }
        // Raise Dead (0x4ae880): a level-10 Vampire raises a body beside it as its Skeleton.
        {
            data::LevelData lv;
            game::World w;
            CHECK(lv.load(maps, "Level1", error) && game::World::fromLevel(defs, lv, w, error));
            w.heroParties.clear();
            w.scriptData = data::TriggerScript{};
            w.creatures.clear();
            game::Simulation sim(defs, w, 4);
            w.spawnCreature(defs.creatures().findByName("Vampire")->id, 3, 10, 12, 28);
            game::Body body;
            body.id = w.newId();
            body.creature = dwarf;
            body.position = game::World::tileCenter(13, 28);
            body.rotsAt = UINT64_MAX;
            w.bodies.push_back(body);
            for (int i = 0; i < 4 * game::kTicksPerSecond && !w.bodies.empty(); ++i) sim.tick();
            int skeletons = 0;
            for (const game::Creature& c : w.creatures) skeletons += c.owner == 3 && c.definition == defs.creatures().findByName("Skeleton")->id;
            CHECK(w.bodies.empty() && skeletons == 1);
        }
        // Dropped off its rooms a creature is stunned for its stun length (Goblin 1 s, 0x46f194).
        {
            data::LevelData lv;
            game::World w;
            CHECK(lv.load(maps, "Level1", error) && game::World::fromLevel(defs, lv, w, error));
            w.heroParties.clear();
            w.scriptData = data::TriggerScript{};
            w.creatures.clear();
            game::Simulation sim(defs, w, 4);
            int fx = -1, fy = -1;  // a corridor tile of its own (claimed, no room)
            for (int y = 0; y < w.height && fx < 0; ++y)
                for (int x = 0; x < w.width && fx < 0; ++x)
                    if (w.tile(x, y).owner == 3 && w.tile(x, y).roomIndex < 0 && !sim.rules()[w.tile(x, y).terrain].solid) fx = x, fy = y;
            CHECK(fx >= 0);
            const game::EntityId id = w.spawnCreature(goblin, 3, 1, fx, fy).id;
            sim.tick();
            sim.submit({game::Command::Kind::PickUp, 3, fx, fy});
            sim.tick();
            sim.submit({game::Command::Kind::Drop, 3, fx, fy});
            sim.tick();
            const game::Creature* g = nullptr;
            for (const game::Creature& c : w.creatures) if (c.id == id) g = &c;
            CHECK(g != nullptr && g->stunned(w.tick) && g->life.stunnedUntil - g->life.stunnedSince == std::uint64_t(game::kTicksPerSecond));
        }
        // Shots fly (0x4ab180): a fireball at a Dwarf that steps aside misses.
        {
            data::LevelData lv;
            game::World w;
            CHECK(lv.load(maps, "Level1", error) && game::World::fromLevel(defs, lv, w, error));
            w.heroParties.clear();
            w.scriptData = data::TriggerScript{};
            w.creatures.clear();
            game::Simulation sim(defs, w, 4);
            const game::EntityId casterId = w.spawnCreature(warlock, 3, 3, 12, 28).id;
            const game::EntityId dwarfId = w.spawnCreature(dwarf, game::kGoodPlayer, 1, 15, 28).id;
            sim.tick();
            const auto shot = sim.balance().shots.find(1);  // Fireball
            CHECK(shot != sim.balance().shots.end());
            {
                game::SystemContext ctx = sim.context();
                game::Creature* cc = nullptr;
                game::Creature* dd = nullptr;
                for (game::Creature& c : w.creatures) { if (c.id == casterId) cc = &c; if (c.id == dwarfId) dd = &c; }
                CHECK(cc != nullptr && dd != nullptr);
                w.shots.clear();
                cc->effects.frozenUntil = UINT64_MAX;  // it casts no more meanwhile
                game::launchShot(ctx, shot->second, 300, 0, *cc, *dd, 4 * game::kTile);
                dd->position.y += 2 * game::kTile;  // out of the line
                dd->previous = dd->position;
                dd->effects.frozenUntil = UINT64_MAX;  // and stays there
            }
            const std::int32_t before = [&] { for (const game::Creature& c : w.creatures) if (c.id == dwarfId) return c.life.health; return 0; }();
            CHECK(w.shots.size() == 1);
            for (int i = 0; i < 40 && !w.shots.empty(); ++i) sim.tick();
            std::int32_t after = 0;
            for (const game::Creature& c : w.creatures) if (c.id == dwarfId) after = c.life.health;
            CHECK(w.shots.empty() && after == before);
        }
        std::int32_t blow = 0;
        CHECK(fightOn(goblin, dwarf, 2, [](game::Simulation&, game::World& w) { w.creatures[1].effects.armourUntil = UINT64_MAX; },
            [&](game::World& w, std::int32_t* start) {
                blow = start[1] - w.creatures[1].life.health;
                return blow > 0;
            }) > 0);
        CHECK(blow == 170 * 64 / 128);
        // From behind (processDealDamage, Flame's backstab fix): a frozen Dwarf
        // facing away takes up to half again (frozen alone: 170 x 160/128 = 212).
        std::int32_t backstab = 0;
        CHECK(fightOn(goblin, dwarf, 2, [](game::Simulation&, game::World& w) {
                  w.creatures[1].effects.frozenUntil = UINT64_MAX;
                  w.creatures[1].motion.heading = 0.0f;  // facing +x, away from the Goblin
              },
              [&](game::World& w, std::int32_t* start) {
                  backstab = start[1] - w.creatures[1].life.health;
                  return backstab > 0;
              }) > 0);
        CHECK(backstab > 170 * 160 / 128);
        const std::uint64_t fled = fightOn(goblin, knight, 2,
            [](game::Simulation& sim, game::World& w) {
                for (game::Room& r : w.rooms) if (r.definition == sim.balance().heartRoom) r.definition = 0;  // far from any heart
            },
            [](game::World& w, std::int32_t*) { return w.creatures[0].job.kind == game::JobKind::Flee; });
        CHECK(fled > 0);
        // A Dwarf under a sixth of its health with no heart near drops the
        // fight with a Goblin and walks off (0x45eda0 / 0x4611d0).
        const std::uint64_t retreated = fightOn(dwarf, goblin, 2,
            [](game::Simulation& sim, game::World& w) {
                for (game::Room& r : w.rooms) if (r.definition == sim.balance().heartRoom) r.definition = 0;
            },
            [](game::World& w, std::int32_t* start) {
                const game::Creature& d = w.creatures[0];
                return d.life.health * 6 < start[0] && d.life.health > 0 && d.job.kind != game::JobKind::Fight &&
                       d.motion.activity == game::Activity::Walking;
            });
        CHECK(retreated > 0);
        // A Warlock (support style) with a Dwarf at its side backs off
        // between its fireballs instead of trading blows.
        const std::uint64_t backedOff = fightOn(warlock, dwarf, 1, [](game::Simulation&, game::World&) {},
            [](game::World& w, std::int32_t*) {
                return w.creatures[0].motion.activity == game::Activity::Walking && w.creatures[0].life.lastMeleeTurn == 0;
            });
        CHECK(backedOff > 0);
        std::printf("fights: backstab %d, fireball from afar at tick %llu, armoured blow %d, goblin fled at tick %llu, weak dwarf backed off at tick %llu\n",
                    backstab, static_cast<unsigned long long>(fireball), blow, static_cast<unsigned long long>(fled),
                    static_cast<unsigned long long>(retreated));
    }
    return 0;
}

int checkHeroTheft(Context& ctx) {
    [[maybe_unused]] auto& maps = ctx.maps;
    [[maybe_unused]] auto& defs = ctx.defs;
    [[maybe_unused]] auto& error = ctx.error;
    // A hero Thief with objective 13 (steal gold) walks to keeper 3's gold on
    // Small, takes what it can carry and walks off the map with it.
    {
        data::LevelData level;
        data::GameDefinitions levelDefs;
        game::World w;
        CHECK(level.load(maps, "Small", error) && level.definitions(maps, defs, levelDefs, error) &&
              game::World::fromLevel(levelDefs, level, w, error));
        w.fogOfWar = false;
        w.creatures.clear();  // nobody to fight it: the theft itself
        game::Simulation sim(levelDefs, w, 9);
        sim.tick();
        const std::int64_t goldBefore = w.player(3)->gold;
        const std::uint8_t path = levelDefs.terrain().findByName("Claimed Path")->id;
        for (int x = 15; x <= 30; ++x) { w.tile(x, 13).terrain = path; w.tile(x, 13).owner = 3; }
        w.rebuildRooms(levelDefs);
        game::Creature& thief = w.spawnCreature(levelDefs.creatures().findByName("Thief")->id, 1, 1, 24, 13);
        thief.objective = 13;
        const game::EntityId id = thief.id;
        bool gone = false;
        for (int i = 0; i < 240 * game::kTicksPerSecond && !gone; ++i) {
            sim.tick();
            gone = std::none_of(w.creatures.begin(), w.creatures.end(), [&](const game::Creature& c) { return c.id == id; });
        }
        CHECK(goldBefore > 0 && w.player(3)->gold < goldBefore && gone);
    }
    return 0;
}

int checkEntombedEnemy(Context& ctx) {
    [[maybe_unused]] auto& maps = ctx.maps;
    [[maybe_unused]] auto& defs = ctx.defs;
    [[maybe_unused]] auto& error = ctx.error;
    // An enemy in the rock (at Level1's entombed Dwarf's 15,24) is passed over
    // after one try, not fought every turn (Combat.cpp closeIn).
    {
        data::LevelData level;
        game::World w;
        CHECK(level.load(maps, "Level1", error) && game::World::fromLevel(defs, level, w, error));
        w.heroParties.clear();
        w.scriptData = data::TriggerScript{};
        w.creatures.erase(std::remove_if(w.creatures.begin(), w.creatures.end(), [](const game::Creature& c) { return c.owner == 1; }),
                          w.creatures.end());
        game::Simulation sim(defs, w, 4);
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
        // A Knight walled in (a Dwarf would tunnel out, slowly: DIG_OWN_WALL x 6, and be found again).
        const game::EntityId goblin = add(7, 3, 14, 26), dwarf = add(defs.creatures().findByName("Knight")->id, 1, 15, 24);
        int fighting = 0;
        for (int i = 0; i < 8 * game::kTicksPerSecond; ++i) {
            sim.tick();
            for (const game::Creature& c : w.creatures) fighting += c.id == goblin && c.job.kind == game::JobKind::Fight;
        }
        const game::Creature* g = nullptr;
        for (const game::Creature& c : w.creatures) if (c.id == goblin) g = &c;
        std::printf("entombed: goblin fought %d ticks of 160, passes over %u (dwarf %u)\n", fighting, g ? g->fight.unreachable : 0, dwarf);
        CHECK(g != nullptr && g->fight.unreachable == dwarf && fighting < 3 * game::kTicksPerSecond);  // unpatched: half the time
        // A hero on keeper 3's ground breaches its dungeon (PLAYER_DUNGEON_BREACHED); the one in the rock did not.
        CHECK(!w.player(3)->breached);
        add(14, 1, 16, 28);
        for (int i = 0; i < 10; ++i) sim.tick();
        CHECK(w.player(3)->breached);
    }
    return 0;
}

int checkAlcatrazPrison(Context& ctx) {
    [[maybe_unused]] auto& maps = ctx.maps;
    [[maybe_unused]] auto& defs = ctx.defs;
    [[maybe_unused]] auto& error = ctx.error;
    // Alcatraz: each keeper's army starts in a heroes' Prison (placed
    // ACT_AS_DROPPED, flag 0x40): the heroes' captives; a prison that
    // becomes their keeper's lets them out.
    {
        data::LevelData level;
        game::World w;
        CHECK(level.load(maps, "Alcatraz", error) && game::World::fromLevel(defs, level, w, error));
        game::Simulation sim(defs, w, 3);
        sim.tick();
        int jailed = 0;
        std::int32_t prison = -1;
        for (const game::Creature& c : w.creatures)
            if (c.captive.place == game::Creature::Captivity::Place::Prison && c.captive.jailer == 1 && c.owner >= game::kFirstKeeper) {
                ++jailed;
                if (c.owner == 3) prison = w.tile(c.position.x / game::kTile, c.position.y / game::kTile).roomIndex;
            }
        CHECK(prison >= 0);
        if (prison >= 0) {
            for (game::Creature& c : w.creatures)  // one of another keeper's prisoners in it too
                if (c.captive.place == game::Creature::Captivity::Place::Prison && c.captive.jailer == 1 && c.owner >= game::kFirstKeeper && c.owner != 3) {
                    const std::int32_t t = w.rooms[std::size_t(prison)].tiles.back();
                    c.position = c.previous = game::World::tileCenter(t % w.width, t / w.width);
                    break;
                }
            w.rooms[std::size_t(prison)].owner = 3;  // as if Keeper 1 had taken it
            for (std::int32_t t : w.rooms[std::size_t(prison)].tiles) w.tiles[std::size_t(t)].owner = 3;
        }
        sim.tick();
        int free3 = 0, still3 = 0;
        for (const game::Creature& c : w.creatures)
            if (c.owner == 3 && c.definition != sim.balance().workerCreature)
                (c.captive.place == game::Creature::Captivity::Place::None ? free3 : still3)++;
        // Others jailed there stay, the new keeper's prisoners now (0x4E2C30 -> 0x7E -> 0x72).
        int kept = 0;
        for (const game::Creature& c : w.creatures)
            if (c.owner >= game::kFirstKeeper && c.owner != 3 && c.captive.place == game::Creature::Captivity::Place::Prison && c.captive.jailer == 3 &&
                w.tile(c.position.x / game::kTile, c.position.y / game::kTile).roomIndex == prison)
                ++kept;
        std::printf("alcatraz: %d keepers' creatures jailed by the heroes at the start; Keeper 1's prison taken: %d free, %d still in, %d others kept\n",
                    jailed, free3, still3, kept);
        CHECK(jailed == 18 && free3 == 9 && still3 == 0 && kept == 1);
    }
    return 0;
}

int checkHearing(Context& ctx) {
    [[maybe_unused]] auto& maps = ctx.maps;
    [[maybe_unused]] auto& defs = ctx.defs;
    [[maybe_unused]] auto& error = ctx.error;
    // Hearing (0x45AFF0): an enemy out of sight behind a wall is heard when the
    // way round is short (round a corner, 2 tiles; hearing 4), not when it is long.
    for (const bool shortWay : {true, false}) {
        data::LevelData level;
        game::World w;
        CHECK(level.load(maps, "Level1", error) && game::World::fromLevel(defs, level, w, error));
        w.heroParties.clear();
        w.scriptData = data::TriggerScript{};
        w.creatures.clear();
        game::Simulation sim(defs, w, 5);
        const std::uint8_t path = defs.terrain().findByName("Claimed Path")->id, rock = defs.terrain().findByName("Rock")->id;
        for (int y = 26; y <= 34; ++y)
            for (int x = 8; x <= 16; ++x) { w.tile(x, y).terrain = path; w.tile(x, y).owner = 3; }
        for (int y = 25; y <= 35; ++y) { w.tile(7, y).terrain = rock; w.tile(17, y).terrain = rock; }
        for (int x = 7; x <= 17; ++x) { w.tile(x, 25).terrain = rock; w.tile(x, 35).terrain = rock; }
        // Short: round a corner (wall at 12,27; the knight at 12,28, two steps); long: a wall 12,26..33.
        for (int y = shortWay ? 27 : 26; y <= (shortWay ? 27 : 33); ++y) w.tile(12, y).terrain = rock;
        w.rebuildRooms(defs);
        game::Creature& g = w.spawnCreature(defs.creatures().findByName("Goblin")->id, 3, 1, 11, 27);
        game::Creature& k = w.spawnCreature(defs.creatures().findByName("Knight")->id, 1, 1, shortWay ? 12 : 13, shortWay ? 28 : 27);
        k.hero = true;
        const game::EntityId gid = g.id;
        bool fought = false;
        for (int i = 0; i < 3 * game::kTicksPerSecond && !fought; ++i) {
            sim.tick();
            for (const game::Creature& c : w.creatures) fought |= c.id == gid && c.job.kind == game::JobKind::Fight;
        }
        std::printf("hearing: an enemy behind a wall, the way round %s: %s\n", shortWay ? "2 tiles" : "11 tiles", fought ? "heard" : "not heard");
        CHECK(fought == shortWay);
    }
    return 0;
}

int checkRescue(Context& ctx) {
    [[maybe_unused]] auto& maps = ctx.maps;
    [[maybe_unused]] auto& defs = ctx.defs;
    [[maybe_unused]] auto& error = ctx.error;
    // A hero in a keeper's torture chamber walks to its side's captive there and,
    // half a second on, frees it (0x4E8660, 0x484950).
    {
        data::LevelData level;
        game::World w;
        CHECK(level.load(maps, "Level3", error) && game::World::fromLevel(defs, level, w, error));
        w.heroParties.clear();
        w.scriptData = data::TriggerScript{};
        game::Simulation sim(defs, w, 6);
        const std::uint8_t torture = std::uint8_t(game::RoomRule::from(*defs.rooms().findByName("Torture Chamber")).terrain);
        for (int y = 3; y < 9; ++y)
            for (int x = 3; x < 9; ++x) { w.tile(x, y).terrain = torture; w.tile(x, y).owner = 3; }
        w.rebuildRooms(defs);
        const game::Room& room = w.rooms[std::size_t(w.tile(5, 5).roomIndex)];
        game::RoomObject device{};
        for (const game::RoomObject& o : game::roomObjects(w, sim.rules(), *defs.rooms().findByName("Torture Chamber"), room))
            if (o.object == 8 && !o.wall) { device = o; break; }
        game::Creature& captive = w.spawnCreature(defs.creatures().findByName("Knight")->id, 1, 1, 5, 5);
        captive.hero = true;
        captive.captive.place = game::Creature::Captivity::Place::Torture;
        captive.captive.jailer = 3;
        const game::EntityId captiveId = captive.id;
        {
            game::SystemContext ctx = sim.context();
            game::mountDevice(ctx, captive, device);
        }
        game::Creature& rescuer = w.spawnCreature(defs.creatures().findByName("Knight")->id, 1, 1, 7, 7);
        rescuer.hero = true;
        bool freed = false;
        for (int i = 0; i < 15 * game::kTicksPerSecond && !freed; ++i) {
            sim.tick();
            for (const game::Creature& c : w.creatures) freed |= c.id == captiveId && c.captive.place == game::Creature::Captivity::Place::None;
        }
        std::printf("torture rescue: the knight's comrade %s\n", freed ? "freed it" : "did not free it");
        CHECK(freed);
        // A keeper's creature does the same for its own in another's chamber.
        for (int y = 3; y < 9; ++y)
            for (int x = 3; x < 9; ++x) w.tile(x, y).owner = 4;
        w.rebuildRooms(defs);
        w.creatures.clear();
        game::Creature& held = w.spawnCreature(defs.creatures().findByName("Goblin")->id, 3, 1, 5, 5);
        held.captive.place = game::Creature::Captivity::Place::Torture;
        held.captive.jailer = 4;
        const game::EntityId heldId = held.id;
        {
            game::SystemContext ctx = sim.context();
            game::mountDevice(ctx, held, device);
        }
        game::Creature& friendly = w.spawnCreature(defs.creatures().findByName("Goblin")->id, 3, 1, 7, 7);
        friendly.life.health = sim.stats(friendly.definition, 1).hp;
        bool keeperFreed = false;
        for (int i = 0; i < 15 * game::kTicksPerSecond && !keeperFreed; ++i) {
            sim.tick();
            for (const game::Creature& c : w.creatures) keeperFreed |= c.id == heldId && c.captive.place == game::Creature::Captivity::Place::None;
        }
        std::printf("torture rescue: a goblin %s its own\n", keeperFreed ? "freed" : "did not free");
        CHECK(keeperFreed);
    }
    return 0;
}

int checkInterrogation(Context& ctx) {
    [[maybe_unused]] auto& maps = ctx.maps;
    [[maybe_unused]] auto& defs = ctx.defs;
    [[maybe_unused]] auto& error = ctx.error;
    // Under torture a keeper's creature tells one piece its torturer does not know yet
    // (0x4F2370): a Troll (class 0) its dungeon value or traps, happiness, or the map;
    // asked again and again, it never tells a piece twice.
    {
        data::LevelData level;
        game::World w;
        CHECK(level.load(maps, "Level3", error) && game::World::fromLevel(defs, level, w, error));
        game::Simulation sim(defs, w, 12);
        game::Creature troll = w.spawnCreature(defs.creatures().findByName("Troll")->id, 4, 1, 5, 5);
        w.creatures.pop_back();
        game::SystemContext ctx = sim.context();
        int infos = 0, maps = 0;
        for (int k = 0; k < 6; ++k) {
            const std::uint16_t before = w.knows[3][4];
            game::interrogate(ctx, troll, 3);
            infos += w.knows[3][4] != before;
            maps += w.knows[3][4] == before;
        }
        const std::uint16_t troll3 = (1u << 3) | (1u << 7) | (1u << 10);
        std::printf("interrogation: a troll told %d pieces of its keeper (%#x) and the map %d times\n", infos, w.knows[3][4], maps);
        CHECK((w.knows[3][4] & ~troll3) == 0 && infos <= 3 && infos + maps == 6);
        game::Creature knight = w.spawnCreature(defs.creatures().findByName("Knight")->id, 1, 1, 5, 5);
        w.creatures.pop_back();
        knight.hero = true;
        game::interrogate(ctx, knight, 3);
        CHECK(w.knows[3][1] == 0);  // a hero tells the map only
        // Every room of its keeper seen already: its first creature on unseen ground shows the tiles round
        // it for its next 16 looks.
        sim.tick();
        w.fogOfWar = true;
        if (w.explored.size() != w.tiles.size()) w.explored.assign(w.tiles.size(), 0);
        for (const game::Room& r : w.rooms) if (r.owner == 4) for (const std::int32_t t : r.tiles) w.explored[std::size_t(t)] |= 1u << 3;
        w.knows[3][4] = 0xFFFF;  // nothing else left to tell
        int fx = -1, fy = -1;
        for (int y = 1; y + 1 < w.height && fx < 0; ++y)
            for (int x = 1; x + 1 < w.width && fx < 0; ++x)
                if (!sim.rules()[w.tile(x, y).terrain].solid && !w.exploredBy(y * w.width + x, 3) && !w.exploredBy(y * w.width + x + 1, 3)) { fx = x; fy = y; }
        CHECK(fx >= 0);
        w.creatures.erase(std::remove_if(w.creatures.begin(), w.creatures.end(), [](const game::Creature& c) { return c.owner == 4; }), w.creatures.end());
        const game::EntityId shown = w.spawnCreature(defs.creatures().findByName("Troll")->id, 4, 1, fx, fy).id;
        game::interrogate(ctx, troll, 3);
        const game::Creature* s = nullptr;
        for (const game::Creature& c : w.creatures) if (c.id == shown) s = &c;
        CHECK(s != nullptr && s->life.shownTo == 3 && s->life.shownLooks == 16);
        for (int i = 0; i < 2 * game::kTicksPerSecond; ++i) sim.tick();
        std::printf("interrogation: no room left unseen - a troll on unseen ground shows its tiles (%d looks left)\n", s->life.shownLooks);
        CHECK(w.exploredBy(fy * w.width + fx, 3) && s->life.shownLooks < 16);
    }
    return 0;
}

int checkDefeat(Context& ctx) {
    [[maybe_unused]] auto& maps = ctx.maps;
    [[maybe_unused]] auto& defs = ctx.defs;
    [[maybe_unused]] auto& error = ctx.error;
    // Defeat (Defeated.cpp, from DKII-DX.exe): a hero downed by Thunderbolt is
    // carried to the keeper's prison, moved by hand into the torture chamber,
    // converts or dies there; a body is carried to the graveyard and rots
    // into its vampire count.
    {
        data::LevelData level;
        game::World w;
        CHECK(level.load(maps, "Level1", error) && game::World::fromLevel(defs, level, w, error));
        w.heroParties.clear();
        w.scriptData = data::TriggerScript{};
        game::Simulation sim(defs, w, 11);
        sim.balance().everythingAvailable = true;
        const auto room = [&](const char* name, int x0, int y0, int x1, int y1) {
            const std::uint8_t terrain = defs.terrain().findByName(name)->id;
            for (int y = y0; y <= y1; ++y)
                for (int x = x0; x <= x1; ++x) {
                    w.tile(x, y).terrain = terrain;
                    w.tile(x, y).owner = 3;
                }
        };
        room("Prison", 11, 29, 13, 31);
        room("Torture Chamber", 14, 29, 16, 31);  // 3x3: one wheel or chair on its inner tile (a 2x2 has none)
        room("Graveyard", 8, 29, 10, 31);  // 3x3: one grave (its interior tile, 0x4e3ef9)
        w.rebuildRooms(defs);
        CHECK(w.tile(12, 28).owner == 3 && !sim.rules()[w.tile(12, 28).terrain].solid);
        game::Creature& dwarf = w.spawnCreature(defs.creatures().findByName("Dwarf")->id, game::kGoodPlayer, 1, 12, 28);
        const game::EntityId dwarfId = dwarf.id;
        const game::EntityId secondId = w.spawnCreature(defs.creatures().findByName("Dwarf")->id, game::kGoodPlayer, 1, 12, 28).id;
        const auto byId = [&](game::EntityId id) -> game::Creature* {
            for (game::Creature& c : w.creatures) if (c.id == id) return &c;
            return nullptr;
        };
        sim.tick();
        byId(dwarfId)->life.health = 1;
        byId(secondId)->life.health = 1;
        w.player(3)->mana = 100000;
        sim.submit({game::Command::Kind::CastSpell, 3, 12, 28, game::spell::kThunderbolt});
        sim.tick();
        {
            game::SystemContext ctx = sim.context();  // the bolt took the one nearer the tile's centre (they make room for each other)
            const bool boltFirst = byId(dwarfId)->down(w.tick);
            CHECK(boltFirst != byId(secondId)->down(w.tick));
            game::hurtCreature(ctx, *byId(boltFirst ? secondId : dwarfId), 10, 3);
        }
        CHECK(byId(dwarfId) && byId(dwarfId)->down(w.tick) && byId(secondId) && byId(secondId)->down(w.tick));
        using Place = game::Creature::Captivity::Place;
        // The hand never takes a downed creature (0x48E6A0 / 0x4BC500): only workers carry those.
        if (game::Creature* s2 = byId(secondId); s2 != nullptr && s2->carriedBy == 0) {
            byId(dwarfId)->carriedBy = 0xFFFFFFFF;  // keep the hand off the first for a tick
            sim.submit({game::Command::Kind::PickUp, 3, 12, 28});
            sim.tick();
            byId(dwarfId)->carriedBy = 0;
        }
        CHECK(w.player(3)->hand.empty());
        w.creatures.erase(std::remove_if(w.creatures.begin(), w.creatures.end(), [&](const game::Creature& c) { return c.id == secondId; }), w.creatures.end());  // the rest follows the first
        std::uint64_t jailedAt = 0;
        for (int i = 0; i < 120 * game::kTicksPerSecond && !jailedAt; ++i) {
            sim.tick();
            const game::Creature* d = byId(dwarfId);
            if (d && d->captive.place == Place::Prison) jailedAt = w.tick;
        }
        CHECK(jailedAt > 0 && byId(dwarfId)->captive.jailer == 3 && byId(dwarfId)->life.health >= 1);
        // By hand into the torture chamber (once the imp that brought it left).
        for (int i = 0; i < 5 * game::kTicksPerSecond; ++i) sim.tick();
        const game::Creature* d = byId(dwarfId);
        sim.submit({game::Command::Kind::PickUp, 3, d->position.x / game::kTile, d->position.y / game::kTile});
        sim.tick();
        CHECK(w.player(3)->hand.size() == 1);
        sim.submit({game::Command::Kind::Drop, 3, 14, 29});
        sim.tick();
        CHECK(byId(dwarfId) && byId(dwarfId)->captive.place == Place::Torture);
        // Dropped by the wall, it is set on the chamber's one device, at its inner tile (0x484CE0).
        CHECK(byId(dwarfId)->captive.device != 0 && byId(dwarfId)->position.x == game::World::tileCenter(15, 30).x &&
              byId(dwarfId)->position.y == game::World::tileCenter(15, 30).y);
        if (byId(dwarfId)->captive.device == 8)  // a flat wheel lays it back (0x600), an eighth of a tile up
            CHECK(byId(dwarfId)->captive.tilt != 0 && byId(dwarfId)->position.z == game::kTile / 8);
        bool converted = false, died = false;
        for (int i = 0; i < 400 * game::kTicksPerSecond && !converted && !died; ++i) {
            sim.tick();
            const game::Creature* t = byId(dwarfId);
            converted = t && t->owner == 3 && t->captive.place == Place::None;
            died = t == nullptr;
        }
        CHECK(converted || died);
        {  // one of its own set right on the free wheel is tortured and grows angrier (0x46EAB0, 0x47B590)
            if (game::Creature* d = byId(dwarfId)) d->captive = {};  // off the wheel, whatever came of it
            game::Creature gob = w.spawnCreature(defs.creatures().findByName("Goblin")->id, 3, 1, 12, 28);
            w.creatures.pop_back();
            const game::EntityId gobId = gob.id;
            gob.life.health = sim.stats(gob.definition, 1).hp;
            w.player(3)->hand.push_back(gob);
            const std::int32_t before = gob.life.anger[std::size_t(game::Anger::Other)];
            sim.submit({game::Command::Kind::Drop, 3, 15, 30});
            for (int i = 0; i < 3 * game::kTicksPerSecond; ++i) sim.tick();
            game::Creature* own = byId(gobId);
            std::printf("own goblin on the device: %s, Other anger %d -> %d\n", own && own->captive.place == Place::Torture ? "tortured" : "not",
                        before, own ? own->life.anger[std::size_t(game::Anger::Other)] : -1);
            CHECK(own != nullptr && own->captive.place == Place::Torture && own->captive.jailer == own->owner &&
                  own->life.anger[std::size_t(game::Anger::Other)] > before);
        }
        std::int32_t decomposed = 0;
        if (died) {  // its body goes to the graveyard and rots there
            CHECK(w.bodies.size() == 1);
            for (int i = 0; i < 120 * game::kTicksPerSecond && w.bodies.size() == 1; ++i) sim.tick();
            for (const game::Room& r : w.rooms)
                if (r.definition == sim.balance().graveyardRoom) decomposed += r.decomposed;
            CHECK(w.bodies.empty() && decomposed == sim.stats(defs.creatures().findByName("Dwarf")->id, 1).decomposeValue);
        }
        // A prison over its cells (3x3: its interior tile + 1 = 2) breaks by
        // chance (count - cells) x OVERCROWDING_JAIL_BREAK_PERCENTAGE when one
        // more is put in (0x4e5c4a); at 100% all that stand walk free.
        {
            sim.balance().jailBreakPercent = 100;
            std::vector<game::EntityId> held;
            for (int i = 0; i < 3; ++i) {
                game::Creature& p = w.spawnCreature(defs.creatures().findByName("Dwarf")->id, game::kGoodPlayer, 1, 12, 30);
                p.captive.place = Place::Prison;
                p.captive.jailer = 3;
                held.push_back(p.id);
            }
            w.notices.clear();
            game::SystemContext ctx = sim.context();
            game::imprisoned(ctx, 30 * w.width + 12);
            int free = 0;
            for (const game::EntityId id : held) free += byId(id) && byId(id)->captive.place == Place::None;
            bool told = false;
            for (const game::World::Notice& n : w.notices) told |= n.to == 3 && n.message == game::PlayerMessage::kJailBreak;
            CHECK(free == 3 && told);
            // ... and walk out through its door (state 0x79), not set free where they stood.
            int leaving = 0;
            for (const game::EntityId id : held) leaving += byId(id) && byId(id)->motion.activity == game::Activity::Walking;
            std::printf("jail break: %d of 3 walk out of the door\n", leaving);
            CHECK(leaving > 0);
            // A possessed creature's jail break key (NUM 0, action 0x88): any prison it faces or stands in.
            for (const game::EntityId id : held)
                if (game::Creature* c = byId(id)) { c->captive.place = Place::Prison; c->captive.jailer = 3; c->job = game::Job{}; c->motion.path.clear(); c->motion.activity = game::Activity::Idle; c->position = c->previous = game::World::tileCenter(12, 30); }
            game::Creature& thief = w.spawnCreature(defs.creatures().findByName("Goblin")->id, 3, 1, 12, 30);  // even its own keeper's prison
            thief.possessed = true;
            CHECK(w.player(3) != nullptr);
            w.player(3)->possessing = thief.id;
            sim.submit({game::Command::Kind::JailBreakPossessed, 3});
            sim.tick();
            int out = 0;
            for (const game::EntityId id : held) out += byId(id) && byId(id)->captive.place == Place::None;
            std::printf("jail break: a possessed goblin's key let %d out\n", out);
            CHECK(out == 3);
            w.player(3)->possessing = 0;
            const game::EntityId thiefId = thief.id;
            w.creatures.erase(std::remove_if(w.creatures.begin(), w.creatures.end(), [&](const game::Creature& c) { return c.id == thiefId; }), w.creatures.end());
            // A rescuer (Things flag 0x20) standing in the prison goes to its door and lets its own side out (0x4E86C9).
            for (const game::EntityId id : held)
                if (game::Creature* c = byId(id)) { c->captive.place = Place::Prison; c->captive.jailer = 3; c->job = game::Job{}; c->motion.path.clear(); c->motion.activity = game::Activity::Idle; c->position = c->previous = game::World::tileCenter(12, 30); }
            game::Creature& knight = w.spawnCreature(defs.creatures().findByName("Knight")->id, game::kGoodPlayer, 3, 12, 30);
            knight.hero = true;
            knight.heroFlags = 0x20;
            const game::EntityId knightId = knight.id;
            int freed = 0;
            for (int i = 0; i < 20 * game::kTicksPerSecond && freed < 3; ++i) {
                sim.tick();
                freed = 0;
                for (const game::EntityId id : held) freed += byId(id) && byId(id)->captive.place == Place::None;
            }
            std::printf("jail break: a rescuer knight let %d of its side out\n", freed);
            CHECK(freed == 3);
            w.creatures.erase(std::remove_if(w.creatures.begin(), w.creatures.end(), [&](const game::Creature& c) { return c.id == knightId; }), w.creatures.end());
            {  // a prisoner starved: its skeleton, the jailer's, walks out through the door (0x4E30F0, states 0x7B-0x7D)
                game::Creature& p = w.spawnCreature(defs.creatures().findByName("Dwarf")->id, game::kGoodPlayer, 1, 12, 30);
                p.captive.place = Place::Prison;
                p.captive.jailer = 3;
                p.life.health = 1;
                p.life.healthSet = true;
                const std::uint16_t skeleton = sim.balance().prisonCreature;
                bool walking = false;
                for (int i = 0; i < 10 * game::kTicksPerSecond && !walking; ++i) {
                    sim.tick();
                    for (const game::Creature& c : w.creatures)
                        walking |= c.owner == 3 && c.definition == skeleton && c.job.kind == game::JobKind::Explore;
                }
                std::printf("prison: a starved prisoner's skeleton walks out %d\n", int(walking));
                CHECK(skeleton == 0 || walking);
            }
            w.creatures.erase(std::remove_if(w.creatures.begin(), w.creatures.end(), [&](const game::Creature& c) {
                                  return std::find(held.begin(), held.end(), c.id) != held.end();
                              }),
                              w.creatures.end());
        }
        std::printf("defeat: jailed at tick %llu, %s under torture, graveyard worth %d\n",
                    static_cast<unsigned long long>(jailedAt), converted ? "converted" : "died", decomposed);
    }
    // With digging ordered, the keeper's four imps and a downed hero on their land: by the original's
    // order (list 0x698658: digging and claiming before the unconscious) it waits for a free imp;
    // with workers_rescue_first (ours, the default) it is carried off first.
    {
        const auto jailedAfter = [&](int rescueFirst) -> int {
            data::LevelData level;
            game::World w;
            if (!level.load(maps, "Level1", error) || !game::World::fromLevel(defs, level, w, error)) return -1;
            w.heroParties.clear();
            w.scriptData = data::TriggerScript{};
            game::Simulation sim(defs, w, 11);
            sim.balance().everythingAvailable = true;
            sim.balance().policy.workersRescueFirst = rescueFirst;
            const std::uint8_t prison = defs.terrain().findByName("Prison")->id;
            for (int y = 29; y <= 31; ++y)
                for (int x = 11; x <= 13; ++x) { w.tile(x, y).terrain = prison; w.tile(x, y).owner = 3; }
            w.rebuildRooms(defs);
            int orders = 0;
            for (int y = 20; y <= 36 && orders < 40; ++y)
                for (int x = 18; x <= 30 && orders < 40; ++x)
                    if (sim.rules()[w.tile(x, y).terrain].canDig()) { sim.submit({game::Command::Kind::TagDig, 3, x, y}); ++orders; }
            const game::EntityId id = w.spawnCreature(defs.creatures().findByName("Dwarf")->id, game::kGoodPlayer, 1, 12, 28).id;
            sim.tick();
            {
                game::SystemContext ctx = sim.context();
                for (game::Creature& c : w.creatures) if (c.id == id) game::hurtCreature(ctx, c, 100000, 3);
            }
            for (int i = 0; i < 59 * game::kTicksPerSecond; ++i) {
                sim.tick();
                for (const game::Creature& c : w.creatures)
                    if (c.id == id && c.captive.place == game::Creature::Captivity::Place::Prison) return i / game::kTicksPerSecond;
            }
            return 1000;  // it lay its minute out
        };
        const int first = jailedAfter(1), original = jailedAfter(0);
        std::printf("workers: a downed hero is jailed after %d s rescued first, %d s by the original's order (40 dig orders, 4 imps)\n", first, original);
        CHECK(first >= 0 && first < 20 && original > first);
    }
    return 0;
}

}  // namespace core_check
