#include "Checks.h"
#include "dk2_game/NeedTrace.h"

namespace core_check {

int checkUniqueArrivals(Context& ctx) {
    [[maybe_unused]] auto& maps = ctx.maps;
    [[maybe_unused]] auto& defs = ctx.defs;
    [[maybe_unused]] auto& error = ctx.error;
    // Unique creatures (0x4DCF50): in a skirmish, Hatchery corners round a
    // Lair cross bring Grubb, the unique Goblin (33), once, to the portal.
    {
        data::LevelData level;
        game::World w;
        CHECK(level.load(maps, "Level1", error) && game::World::fromLevel(defs, level, w, error));
        w.heroParties.clear();
        w.scriptData = data::TriggerScript{};
        w.skirmish = true;
        game::Simulation sim(defs, w, 2);
        const auto paint = [&](int x, int y, const char* terrain) {
            w.tile(x, y).terrain = defs.terrain().findByName(terrain)->id;
            w.tile(x, y).owner = 3;
        };
        const int ox = 3, oy = 3;  // a corner of the map, rock: painted over
        for (int y = 0; y < 3; ++y)
            for (int x = 0; x < 3; ++x) paint(ox + x, oy + y, (x == 1 || y == 1) ? "Lair" : "Hatchery");
        for (int y = 0; y < 3; ++y)
            for (int x = 0; x < 3; ++x) paint(ox + 5 + x, oy + y, "Portal");
        w.rebuildRooms(defs);
        int grubb = 0;
        for (int i = 0; i < 240 * game::kTicksPerSecond && grubb == 0; ++i) {
            sim.tick();
            for (const game::Creature& c : w.creatures) grubb += c.owner == 3 && c.definition == 33;
        }
        for (int i = 0; i < 240 * game::kTicksPerSecond; ++i) sim.tick();  // and only once
        int after = 0;
        for (const game::Creature& c : w.creatures) after += c.owner == 3 && c.definition == 33;
        CHECK(grubb == 1 && after <= 1 && w.player(3)->uniquesCome.size() == 1);
        std::printf("uniques: Grubb came by his Hatchery corners and Lair cross\n");
    }
    return 0;
}

int checkPortalTiming(Context& ctx) {
    [[maybe_unused]] auto& maps = ctx.maps;
    [[maybe_unused]] auto& defs = ctx.defs;
    [[maybe_unused]] auto& error = ctx.error;
    // Portals (systems/Portals.cpp): a portal of keeper 3 on Small tries
    // every (n^2 + ENTRANCE_GENERATION_SPEED_SECONDS) s, n = its arrivals so
    // far: 25, 26, 29, 34 s apart with the default 25; arrivals count against
    // CREATURES_SUPPORTED_BY_FIRST_PORTAL.
    {
        data::LevelData level;
        data::GameDefinitions levelDefs;
        game::World w;
        CHECK(level.load(maps, "Small", error) && level.definitions(maps, defs, levelDefs, error) &&
              game::World::fromLevel(levelDefs, level, w, error));
        game::Simulation sim(levelDefs, w, 3);
        sim.balance().everythingAvailable = true;
        const std::uint16_t portalRoom = sim.balance().portalRoom;
        int best = 1 << 30;
        const game::Room* near = nullptr;
        for (const game::Room& r : w.rooms)
            if (r.definition == portalRoom && r.owner == game::kNeutralPlayer) {
                const int d = r.tiles.front() % w.width + r.tiles.front() / w.width;
                if (d < best) { best = d; near = &r; }
            }
        CHECK(near != nullptr);
        for (const std::int32_t t : std::vector<std::int32_t>(near->tiles)) w.tiles[t].owner = 3;
        // A Lair east of the heart for the creatures that love it (Goblins).
        for (int y = 10; y <= 12; ++y)
            for (int x = 16; x <= 18; ++x) {
                w.tile(x, y).terrain = levelDefs.terrain().findByName("Lair")->id;
                w.tile(x, y).owner = 3;
            }
        w.rebuildRooms(levelDefs);
        std::vector<std::uint64_t> at;
        std::uint32_t seen = 0;
        for (int i = 0; i < 200 * game::kTicksPerSecond && at.size() < 4; ++i) {
            sim.tick();
            for (const game::Room& r : w.rooms)
                if (r.owner == 3 && r.definition == portalRoom && r.portalArrivals != seen) { seen = r.portalArrivals; at.push_back(w.tick); }
        }
        const std::uint64_t s = game::kTicksPerSecond;
        CHECK(at.size() == 4 && sim.balance().entranceSeconds == 25);
        CHECK(at[1] - at[0] == 26 * s && at[2] - at[1] == 29 * s && at[3] - at[2] == 34 * s);
        int came = 0;
        for (const game::Creature& c : w.creatures) came += c.owner == 3 && c.fromPortal;
        CHECK(came == 4);
        std::printf("portals: arrivals at ticks %llu, %llu, %llu, %llu\n", (unsigned long long)at[0], (unsigned long long)at[1],
                    (unsigned long long)at[2], (unsigned long long)at[3]);
    }
    return 0;
}

int checkCreatureStats(Context& ctx) {
    [[maybe_unused]] auto& maps = ctx.maps;
    [[maybe_unused]] auto& defs = ctx.defs;
    [[maybe_unused]] auto& error = ctx.error;
    // Creature numbers per level (CreatureStatLevels: health and melee 600% at
    // level 10) and overrides by name, as mods use them.
    {
        data::LevelData level;
        game::World w;
        CHECK(level.load(maps, "Level1", error) && game::World::fromLevel(defs, level, w, error));
        game::GameOverrides o;
        o.variables = {{"PAY_DAY_FREQUENCY_SECONDS", 300}, {"NOT_A_VARIABLE", 1}};
        o.creatures = {{"Goblin", "melee_damage", 200}, {"*", "slap_damage", 7}, {"Goblin", "bogus", 1}};
        o.policy = {{"meal_seconds", 5}, {"no_such_policy", 1}, {"tunnel_rock_cost", 5}};
        o.rules = {{"shots", "Fireball", "speed_x4096", 8192}, {"creature_spells", "Raise Dead", "data1", 2},
                   {"shots", "Fireball", "not_a_field", 1}};
        game::Simulation plain(defs, w, 1);
        CHECK(plain.stats(7, 1).hp == 1500 && plain.stats(7, 10).hp == 9000 && plain.stats(7, 10).meleeDamage == 1020);
        CHECK(plain.stats(7, 2).hp == 1500 * 125 / 100 && plain.stats(7, 10).meleeRange == plain.stats(7, 1).meleeRange);
        game::World w2;
        CHECK(game::World::fromLevel(defs, level, w2, error));
        game::Simulation modded(defs, w2, 1, o);
        CHECK(modded.balance().payDaySeconds == 300 && modded.stats(7).meleeDamage == 200 && modded.stats(7, 10).meleeDamage == 1200);
        CHECK(modded.stats(1).slapDamage == 7 && modded.stats(14).meleeDamage == plain.stats(14).meleeDamage);
        CHECK(modded.unknownOverrides().size() == 4);  // + shots.Fireball.not_a_field
        CHECK(modded.balance().shots.at(1).speedX4096 == 8192 && plain.balance().shots.at(1).speedX4096 != 8192);
        CHECK(modded.balance().creatureSpells.at(20).data1 == 2 && modded.balance().policy.tunnelRockCost == 5);
        CHECK(modded.balance().policy.mealSeconds == 5 && plain.balance().policy.mealSeconds == 2);
        CHECK(game::findStatField("hp") != nullptr && game::findStatField("nope") == nullptr);
        // A mod's new creature: Goblin's record under a new name and id, its own numbers, in every keeper's pool.
        data::GameDefinitions extended = defs;
        game::GameOverrides more;
        more.newCreatures = {{"Fire Goblin", "Goblin", 3, "Gob", "FireGob", 0xF000, {}, "gui\\creatures\\fire-goblin-bg", "CREATURE_SALAMANDER"}};
        more.creatures = {{"Fire Goblin", "melee_damage", 300}, {"Fire Goblin", "spell1", 0, "Ice Blast"},
                          {"Fire Goblin", "spell1_level", 1}};
        // A new shot and the creature spell firing it, by name.
        const std::string fireballSpell = defs.bank(data::DefinitionKind::CreatureSpells).find(1)->name;
        more.newRecords = {{"shots", "Ice Bolt", "Fireball"}, {"creature_spells", "Ice Blast", fireballSpell}};
        more.rules = {{"shots", "Ice Bolt", "data1", 99}, {"creature_spells", "Ice Blast", "shot", 0, "Ice Bolt"}};
        CHECK(game::addNewDefinitions(extended, more, error));
        {  // A new record's id is its name's: the same whatever comes with it and in whatever order.
            const auto idOf = [&](const game::GameOverrides& with, const char* name) {
                data::GameDefinitions made = defs;
                std::string why;
                const bool ok = game::addNewDefinitions(made, with, why);
                const data::Definition* d = made.creatures().findByName(name);
                return ok && d != nullptr ? int(d->id) : -1;
            };
            game::GameOverrides one, two, swapped, legacy;
            one.newCreatures = {{"Fire Goblin", "Goblin", 3, "Gob", "FireGob", 0xF000, {}, {}, {}}};
            two.newCreatures = {{"Ash Troll", "Troll", 3, "Tro", "AshTro", 0xF001, {}, {}, {}}, one.newCreatures[0], {"Bog Imp", "Imp", 3, "Imp", "BogImp", 0xF002, {}, {}, {}}};
            swapped.newCreatures = {two.newCreatures[2], two.newCreatures[1], two.newCreatures[0]};
            legacy = two;
            legacy.idsByName = false;
            const int alone = idOf(one, "Fire Goblin");
            CHECK(alone > 0 && defs.creatures().find(std::uint16_t(alone)) == nullptr);
            CHECK(idOf(two, "Fire Goblin") == alone && idOf(swapped, "Fire Goblin") == alone);
            CHECK(idOf(two, "Ash Troll") == idOf(swapped, "Ash Troll") && idOf(two, "Bog Imp") == idOf(swapped, "Bog Imp"));
            CHECK(idOf(two, "Ash Troll") != alone && idOf(two, "Bog Imp") != alone && idOf(two, "Ash Troll") != idOf(two, "Bog Imp"));
            // As saves from before were made: the first free ids, in the order given.
            CHECK(idOf(legacy, "Ash Troll") + 1 == idOf(legacy, "Fire Goblin") && idOf(legacy, "Fire Goblin") + 1 == idOf(legacy, "Bog Imp"));
        }
        const data::Definition* fire = extended.creatures().findByName("Fire Goblin");
        CHECK(fire != nullptr && fire->id != 7 && extended.creatures().find(fire->id) == fire && fire->raw.size() == defs.creatures().find(7)->raw.size());
        int renamed = 0;  // its art names now start FireGob where the Goblin's start Gob
        for (std::size_t k = 0; k < 39; ++k) renamed += data::fixedString(fire->raw.data() + 0x20 + 84 * k, 64).rfind("FireGob", 0) == 0;
        CHECK(renamed > 0 && data::le16(fire->raw.data() + 3876) == 0xF000);  // its own name's text id
        CHECK(data::fixedString(fire->raw.data() + 0xD40, 64) == "gui\\creatures\\fire-goblin-bg" &&   // its own portrait,
              data::fixedString(fire->raw.data() + 0xC44, 64) == data::fixedString(defs.creatures().find(7)->raw.data() + 0xC44, 64));  // the base's icon
        CHECK(data::soundCategory(*fire, data::DefinitionKind::Creatures) == "CREATURE_SALAMANDER" &&  // its own voice
              data::soundCategory(*defs.creatures().find(7), data::DefinitionKind::Creatures) == "CREATURE_GOBLIN");
        game::World w3;
        CHECK(game::World::fromLevel(extended, level, w3, error));
        game::Simulation withNew(extended, w3, 1, more);
        CHECK(withNew.stats(fire->id).meleeDamage == 300 && withNew.stats(fire->id).hp == withNew.stats(7).hp);
        const data::Definition* bolt = extended.bank(data::DefinitionKind::Shots).findByName("Ice Bolt");
        const data::Definition* blast = extended.bank(data::DefinitionKind::CreatureSpells).findByName("Ice Blast");
        CHECK(bolt != nullptr && blast != nullptr && withNew.unknownOverrides().empty());
        CHECK(withNew.balance().shots.at(std::uint8_t(bolt->id)).data1 == 99 &&
              withNew.balance().creatureSpells.at(std::uint8_t(blast->id)).shot == bolt->id);
        CHECK(withNew.stats(fire->id).spells[0].spell == blast->id && withNew.stats(fire->id).spells[0].minLevel == 1);
        int pools = 0;
        for (const data::CreaturePoolEntry& e : w3.creaturePool) pools += e.creature == fire->id && e.count == 3;
        CHECK(pools > 0);
        game::GameOverrides bad;
        bad.newCreatures = {{"Ghost", "No Such Creature", 0, {}, {}, 0, {}, {}, {}}};
        data::GameDefinitions again = defs;
        CHECK(!game::addNewDefinitions(again, bad, error));
    }
    return 0;
}

int checkLairBeds(Context& ctx) {
    [[maybe_unused]] auto& maps = ctx.maps;
    [[maybe_unused]] auto& defs = ctx.defs;
    [[maybe_unused]] auto& error = ctx.error;
    // Lair beds: one a tile whoever's (0x4E0370), turned at random; a bed goes
    // with its creature's death (0x487C70) and with its place no longer a lair.
    {
        data::LevelData level;
        game::World w;
        CHECK(level.load(maps, "Level3", error) && game::World::fromLevel(defs, level, w, error));
        w.heroParties.clear();
        w.scriptData = data::TriggerScript{};
        game::Simulation sim(defs, w, 9);
        const std::uint8_t lair = std::uint8_t(game::RoomRule::from(*defs.rooms().findByName("Lair")).terrain);
        for (int y = 3; y < 5; ++y)
            for (int x = 3; x < 5; ++x) { w.tile(x, y).terrain = lair; w.tile(x, y).owner = 3; }
        for (int x = 5; x < 8; ++x) { w.tile(x, 4).terrain = defs.terrain().findByName("Claimed Path")->id; w.tile(x, 4).owner = 3; }
        w.rebuildRooms(defs);
        std::vector<game::EntityId> ids;
        for (int k = 0; k < 6; ++k) ids.push_back(w.spawnCreature(defs.creatures().findByName("Goblin")->id, 3, 1, 6, 4).id);
        const auto beds = [&] {
            std::map<std::int32_t, int> on;
            int n = 0;
            for (const game::Object& o : w.objects)
                if (o.belongsTo != 0) { ++n; ++on[(o.position.y / game::kTile) * w.width + o.position.x / game::kTile]; }
            int shared = 0;
            for (const auto& [t, c] : on) shared += c > 1;
            return std::pair<int, int>{n, shared};
        };
        for (int i = 0; i < 40 * game::kTicksPerSecond; ++i) sim.tick();
        const auto [made, sharedMade] = beds();
        // One with a bed dies: its bed goes with it (one of the two without may take the place at once).
        game::EntityId dead = 0;
        for (game::Creature& c : w.creatures)
            if (dead == 0 && c.owner == 3 && c.life.lairTile >= 0 && std::find(ids.begin(), ids.end(), c.id) != ids.end()) {
                dead = c.id;
                c.life.health = -1;
                c.life.unconsciousUntil = 0;
            }
        for (int i = 0; i < 3 * game::kTicksPerSecond; ++i) sim.tick();
        const auto [afterDeath, sharedAfter] = beds();
        const bool bedGone = std::none_of(w.objects.begin(), w.objects.end(), [&](const game::Object& o) { return o.belongsTo == dead; });
        std::printf("lair beds: %d made on 4 tiles for 6 goblins (%d tiles shared), %d after one with a bed died\n", made, sharedMade, afterDeath);
        CHECK(made == 4 && sharedMade == 0 && sharedAfter == 0 && dead != 0 && bedGone && (afterDeath == 3 || afterDeath == 4));
    }
    return 0;
}

int checkPatrol(Context& ctx) {
    [[maybe_unused]] auto& maps = ctx.maps;
    [[maybe_unused]] auto& defs = ctx.defs;
    [[maybe_unused]] auto& error = ctx.error;
    // A guard patrols (0x462D00 / 0x463190 / 0x4632A0): from its Guard Room, now and then, to a post
    // whose nearest Guard Room is its own, and straight back.
    {
        data::LevelData level;
        game::World w;
        CHECK(level.load(maps, "Level1", error) && game::World::fromLevel(defs, level, w, error));
        w.heroParties.clear();
        w.scriptData = data::TriggerScript{};
        w.creatures.erase(std::remove_if(w.creatures.begin(), w.creatures.end(), [](const game::Creature& c) { return c.owner == 1; }), w.creatures.end());
        game::Simulation sim(defs, w, 18);
        sim.balance().everythingAvailable = true;
        sim.addGold(3, 5000);
        sim.submit({game::Command::Kind::PlaceRoom, 3, 17, 28, sim.balance().guardRoom});
        sim.tick();
        game::Trap post;
        post.id = w.newId();
        post.definition = 11;
        post.owner = 3;
        post.x = 12;
        post.y = 28;
        post.health = 2000;
        w.traps.push_back(post);
        game::Creature& g = w.spawnCreature(defs.creatures().findByName("Goblin")->id, 3, 1, 17, 28);
        const game::EntityId gid = g.id;
        { auto ctx = sim.context(); CHECK(game::startJobOfType(ctx, g, 6)); }
        bool atPost = false, back = false;
        for (int i = 0; i < 120 * game::kTicksPerSecond && !back; ++i) {
            sim.tick();
            for (const game::Creature& c : w.creatures) {
                if (c.id != gid) continue;
                const int x = c.position.x / game::kTile, y = c.position.y / game::kTile;
                atPost |= x == 12 && y == 28;
                back |= atPost && w.tile(x, y).roomIndex >= 0 && w.rooms[std::size_t(w.tile(x, y).roomIndex)].definition == sim.balance().guardRoom;
            }
        }
        std::printf("patrol: the guard reached its post %d and came back %d\n", int(atPost), int(back));
        CHECK(atPost && back);
    }
    return 0;
}

int checkHeroPortal(Context& ctx) {
    [[maybe_unused]] auto& maps = ctx.maps;
    [[maybe_unused]] auto& defs = ctx.defs;
    [[maybe_unused]] auto& error = ctx.error;
    // A Hero Portal (room 25) is a Portal for heroes (0x4DBBE0 with the hero-portal bit): a keeper
    // owning one, a Combat Pit (a Knight's favourite) and Knights in its pool gets a Knight.
    {
        data::LevelData level;
        game::World w;
        CHECK(level.load(maps, "Level3", error) && game::World::fromLevel(defs, level, w, error));
        w.heroParties.clear();
        w.scriptData = data::TriggerScript{};
        game::Simulation sim(defs, w, 17);
        const auto lay = [&](const char* name, int x0, int y0, int n) {
            const std::uint8_t t = std::uint8_t(game::RoomRule::from(*defs.rooms().findByName(name)).terrain);
            for (int y = y0; y < y0 + n; ++y)
                for (int x = x0; x < x0 + n; ++x) { w.tile(x, y).terrain = t; w.tile(x, y).owner = 3; }
        };
        lay("Hero Portal", 3, 3, 3);
        lay("Combat Pit", 8, 3, 5);
        w.rebuildRooms(defs);
        w.creaturePool.clear();
        const std::uint16_t knight = defs.creatures().findByName("Knight")->id;
        w.creaturePool.push_back({knight, 2, 3});
        bool came = false;
        for (int i = 0; i < 120 * game::kTicksPerSecond && !came; ++i) {
            sim.tick();
            for (const game::Creature& c : w.creatures) came |= c.owner == 3 && c.definition == knight && c.fromPortal;
        }
        std::printf("hero portal: a knight came to its keeper %d\n", int(came));
        CHECK(came);
    }
    return 0;
}

int checkCreatureLife(Context& ctx) {
    {   // A due room visit cannot steal the current job/path until it really starts.
        using namespace game;
        World w;
        w.width = 7; w.height = 3; w.tiles.resize(21);
        w.players.emplace_back().id = 3;
        const auto terrain = [&](const char* name) { return ctx.defs.terrain().findByName(name)->id; };
        for (Tile& t : w.tiles) t.terrain = terrain("Rock");
        const auto paint = [&](int x, const char* name) { w.tile(x, 1).terrain = terrain(name); w.tile(x, 1).owner = 3; };
        for (int x : {1, 2, 4}) paint(x, "Claimed Path");
        paint(5, "Lair"); // isolated at first
        w.rebuildRooms(ctx.defs);
        Simulation sim(ctx.defs, w, 22);
        NeedRule visit;
        visit.everySeconds = 1; visit.room = sim.balance().lairRoom;
        sim.balance().needs = {visit, visit};
        sim.balance().needs[1].interrupts = NeedRule::bit(JobKind::Guard);
        auto& guard = w.spawnCreature(ctx.defs.creatures().findByName("Goblin")->id, 3, 1, 1, 1);
        guard.job = {JobKind::Guard, 9, 9, 110};
        guard.motion.activity = Activity::Walking; guard.motion.path = {9}; guard.life.workUntil = 250;
        w.tick = 100; guard.life.needMet = {1, 1};
        const auto before = sim.snapshot();
        const auto exercise = [&](NeedTrace* trace) {
            auto sc = sim.context();
            auto& c = w.creatures.front();
            CHECK(!runNeeds(sc, c, trace)); // first rule protected, second cannot route
            CHECK(c.job.kind == JobKind::Guard && c.job.tile == 9 && c.job.nextWork == 110 &&
                  c.motion.activity == Activity::Walking && c.motion.path == std::vector<std::int32_t>{9} &&
                  c.life.workUntil == 250 && c.life.needTry[0] == 0 && c.life.needTry[1] == 100);
            paint(3, "Claimed Path");
            ++w.tick;
            CHECK(!runNeeds(sc, c, trace)); // route now exists, but the retry clock is real
            w.tick = 100 + turnsToTicks(visit.retryTurns, sc.balance.workPeriodTicks);
            CHECK(runNeeds(sc, c, trace) && c.job.kind == JobKind::Need && c.job.tile == 12 && c.life.workUntil == 0);
            return 0;
        };
        NeedTrace trace;
        CHECK(exercise(&trace) == 0);
        CHECK(trace.entries.size() == 6 && trace.entries[0].outcome == NeedOutcome::CannotInterrupt &&
              trace.entries[1].outcome == NeedOutcome::NoRoute && trace.entries[3].outcome == NeedOutcome::RetryLater &&
              trace.entries[5].outcome == NeedOutcome::Started && trace.entries[5].from == JobKind::Guard &&
              trace.entries[5].to == JobKind::Need && trace.entries[5].rule == 1);
        const auto observed = sim.snapshot();
        CHECK(sim.restoreSnapshot(before, 100) && exercise(nullptr) == 0 && sim.snapshot() == observed);
        std::puts("needs: failed interrupt preserves the guard's route; retry starts the visit; tracing leaves the same snapshot");
    }
    {   // Eight closer chickens behind rock must not hide a reachable ninth.
        game::World w;
        w.width = 16; w.height = 5;
        w.tiles.resize(w.width * w.height);
        w.players.emplace_back().id = 3;
        const auto terrain = [&](const char* name) { return ctx.defs.terrain().findByName(name)->id; };
        for (auto& tile : w.tiles) tile.terrain = terrain("Rock");
        for (int x = 2; x <= 13; ++x) {
            w.tile(x, 3).terrain = terrain("Hatchery");
            w.tile(x, 3).owner = 3;
            if (x <= 9) {
                w.tile(x, 1).terrain = terrain("Hatchery");
                w.tile(x, 1).owner = 3;
            }
        }
        w.rebuildRooms(ctx.defs);
        game::Simulation sim(ctx.defs, w, 1);
        auto sc = sim.context();
        auto& goblin = w.spawnCreature(ctx.defs.creatures().findByName("Goblin")->id, 3, 1, 2, 3);
        const auto chicken = [&](int x, int y) {
            auto& o = w.objects.emplace_back();
            o.id = w.newId();
            o.definition = sc.balance.chickenObject;
            o.owner = goblin.owner;
            o.position = game::World::tileCenter(x, y);
            return o.id;
        };
        for (int x = 2; x <= 9; ++x) chicken(x, 1);
        const auto reachable = chicken(13, 3);
        bool stun = false;
        CHECK(game::droppedInRoom(sc, goblin, 3 * w.width + 2, stun));
        CHECK(goblin.job.kind == game::JobKind::Eat && goblin.job.target == reachable && w.objects.back().reserved);
        CHECK(std::none_of(w.objects.begin(), w.objects.end() - 1, [](const auto& o) { return o.reserved; }));
        std::printf("hatchery: passed eight unreachable chickens, reserved the ninth\n");
    }
    {  // Original wildlife caps use room area, not number of rooms.
        game::World w;
        w.width = 9; w.height = 9;
        w.tiles.resize(81);
        w.players.emplace_back().id = 3;
        const auto terrain = [&](const char* n) { return ctx.defs.terrain().findByName(n)->id; };
        for (game::Tile& t : w.tiles) t.terrain = terrain("Rock");
        game::Simulation sim(ctx.defs, w, 1);
        const auto house = [&](std::uint16_t room, std::uint8_t type, int x) {
            auto& r = w.rooms.emplace_back();
            r.definition = room;
            r.owner = 3;
            for (int dy = 1; dy <= 3; ++dy)
                for (int dx = x; dx < x + 3; ++dx) {
                    w.tile(dx, dy).terrain = type;
                    r.tiles.push_back(dy * w.width + dx);
                }
        };
        const auto& balance = sim.balance();
        house(balance.prisonRoom, terrain("Prison"), 1);
        house(balance.graveyardRoom, terrain("Graveyard"), 5);
        w.tile(2, 6).terrain = w.tile(3, 6).terrain = terrain("Water");
        w.tile(4, 6).terrain = terrain("Claimed Path");
        auto& fish = w.objects.emplace_back();
        fish.id = w.newId();
        fish.definition = balance.ids.piranha;
        fish.position = game::World::tileCenter(2, 6);
        const auto start = fish.position;
        auto sys = sim.context();
        bool fishMoved = false;
        for (int i = 0; i < 90 * game::kTicksPerSecond; ++i, ++w.tick) {
            game::runWildlife(sys);
            const auto& at = w.objects.front().position;
            CHECK(w.tile(at.x / game::kTile, at.y / game::kTile).terrain == terrain("Water"));
            fishMoved |= at.x != start.x;
        }
        int bats = 0, rats = 0;
        for (const auto& o : w.objects) {
            bats += o.definition == balance.ids.bat && o.position.z > 0;
            rats += o.definition == balance.ids.rat && o.position.z == 0;
        }
        CHECK(bats == 1 && rats == 1 && fishMoved);
        std::printf("wildlife: room-capped bat and rat, placed piranha stays in water\n");
    }
    [[maybe_unused]] auto& maps = ctx.maps;
    [[maybe_unused]] auto& defs = ctx.defs;
    [[maybe_unused]] auto& error = ctx.error;
    {  // The neutral's own sight, strict square bounds, and the first five original turns.
        game::World w;
        w.width = 12; w.height = 5;
        w.tiles.assign(60, game::Tile{3});
        w.players.resize(3);
        w.players[0].id = game::kGoodPlayer;
        w.players[1].id = game::kFirstKeeper;
        w.players[2].id = game::kFirstKeeper + 1;
        const auto goblin = defs.creatures().findByName("Goblin")->id;
        w.spawnCreature(goblin, game::kNeutralPlayer, 1, 4, 2).triggerId = 777;
        w.spawnCreature(goblin, game::kGoodPlayer, 1, 5, 2);
        w.spawnCreature(goblin, game::kFirstKeeper, 1, 1, 2);
        w.spawnCreature(goblin, game::kFirstKeeper + 1, 1, 8, 2);  // exactly at sight boundary
        w.tile(4, 2).owner = game::kFirstKeeper + 1;  // owning the neutral's tile does not recruit it
        game::GameOverrides mod;
        mod.creatures.push_back({"Goblin", "sight_tiles", 4, {}});
        game::Simulation simulation(defs, w, 42, mod);
        auto systems = simulation.context();
        for (auto& creature : w.creatures) game::initHealth(systems, creature);
        w.tick = game::turnsToTicks(4);
        game::runCreatures(systems);
        CHECK(w.creatures.front().owner == game::kNeutralPlayer);
        w.tile(2, 2).terrain = 2;
        w.tick = game::turnsToTicks(5);
        game::runCreatures(systems);
        CHECK(w.creatures.front().owner == game::kNeutralPlayer);
        w.tile(2, 2).terrain = 3;
        w.tick = game::turnsToTicks(6);
        game::runCreatures(systems);
        CHECK(w.creatures.front().owner == game::kFirstKeeper);
        CHECK(w.script.creatureEvents.size() == 1 && w.script.creatureEvents[0].root == 777 &&
              w.script.creatureEvents[0].owner == game::kFirstKeeper &&
              w.script.creatureEvents[0].type == std::uint8_t(data::TriggerCondition::CreatureClaimed));
        std::printf("neutrals: claimed land, heroes, blocked line and the sight boundary did not recruit; a visible keeper did\n");
    }
    // Creature life on Level1: the player digs from the heart room east to the
    // neutral portal (wall at 18,28, rock at 19-20,28); imps open and claim the
    // way, convert the portal, and the pool sends creatures through it.
    {
        data::LevelData level;
        game::World w;
        CHECK(level.load(maps, "Level1", error) && game::World::fromLevel(defs, level, w, error));
        game::Simulation sim(defs, w, 5);
        const std::uint16_t portal = defs.rooms().findByName("Portal")->id;
        const std::uint16_t imp = sim.balance().workerCreature;
        CHECK(!w.creaturePool.empty());
        for (int x = 18; x <= 20; ++x) sim.submit({game::Command::Kind::TagDig, 3, x, 28});
        // Arrivals need their attraction rooms (Goblin: a Lair): a 2x2 Lair
        // on the claimed path north of the heart room (13-14, 24-25 region).
        const std::uint8_t lairTerrain = defs.terrain().findByName("Lair")->id;
        int lairTiles = 0;
        for (int y = 0; y < w.height && lairTiles < 4; ++y)
            for (int x = 0; x < w.width && lairTiles < 4; ++x) {
                game::Tile& t = w.tile(x, y);
                if (t.owner == 3 && t.terrain == defs.terrain().findByName("Claimed Path")->id && t.roomIndex < 0 &&
                    !(y == 28 && x >= 17)) { t.terrain = lairTerrain; ++lairTiles; }
            }
        w.rebuildRooms(defs);
        CHECK(lairTiles > 0);
        std::uint64_t convertedAt = 0, arrivedAt = 0;
        for (int i = 0; i < 300 * game::kTicksPerSecond && !arrivedAt; ++i) {
            sim.tick();
            if (!convertedAt)
                for (const game::Room& r : w.rooms) if (r.definition == portal && r.owner == 3) convertedAt = w.tick;
            for (const game::Creature& c : w.creatures) if (c.owner == 3 && c.definition != imp) arrivedAt = w.tick;
        }
        CHECK(convertedAt && arrivedAt > convertedAt);
        // The newcomer takes a lair tile.
        bool lairTaken = false;
        for (int i = 0; i < 60 * game::kTicksPerSecond && !lairTaken; ++i) {
            sim.tick();
            for (const game::Creature& c : w.creatures) lairTaken |= c.owner == 3 && c.life.lairTile >= 0;
        }
        CHECK(lairTaken);

        // Hatchery: a 3-tile Hatchery (claimed path south of the heart room)
        // breeds after CHICKEN_GENERATION_TIME_PER_HATCHERY, then every 15 s;
        // Goblins get hungry after 180 s and eat one chicken.
        CHECK(game::chickenCooldownSeconds(3) == 15 && game::chickenCooldownSeconds(9) == 12 &&
              game::chickenCooldownSeconds(12) == 9 && game::chickenCooldownSeconds(25) == 3);
        const std::uint8_t hatcheryTerrain = defs.terrain().findByName("Hatchery")->id;
        int hatchery = 0;
        for (int y = w.height - 1; y >= 0 && hatchery < 3; --y)
            for (int x = 0; x < w.width && hatchery < 3; ++x) {
                game::Tile& t = w.tile(x, y);
                if (t.owner == 3 && t.terrain == defs.terrain().findByName("Claimed Path")->id && t.roomIndex < 0) {
                    t.terrain = hatcheryTerrain;
                    ++hatchery;
                }
            }
        w.rebuildRooms(defs);
        CHECK(hatchery == 3);
        const std::uint16_t chicken = sim.balance().chickenObject;
        const auto chickens = [&] {
            return std::count_if(w.objects.begin(), w.objects.end(), [&](const game::Object& o) { return o.definition == chicken; });
        };
        std::uint64_t firstChicken = 0, ateAt = 0;
        const std::uint64_t built = w.tick;
        bool hungry = false, chickenMoved = false, chickenOutside = false;
        std::map<game::EntityId, game::Fixed3> lastChickenPos;
        std::int32_t chickenFastest = 0;
        for (int i = 0; i < 400 * game::kTicksPerSecond && !ateAt; ++i) {
            sim.tick();
            if (!firstChicken && chickens() > 0) firstChicken = w.tick;
            for (const game::Object& o : w.objects)  // chickens wander, inside their hatchery, at 1024 units/s
                if (o.definition == chicken) {
                    if (const auto it = lastChickenPos.find(o.id); it != lastChickenPos.end())
                        chickenFastest = std::max(chickenFastest, std::abs(o.position.x - it->second.x) + std::abs(o.position.y - it->second.y));
                    lastChickenPos[o.id] = o.position;
                    chickenMoved |= o.position.x != game::World::tileCenter(o.position.x / game::kTile, 0).x ||
                                    o.position.y != game::World::tileCenter(0, o.position.y / game::kTile).y;
                    chickenOutside |= w.tile(o.position.x / game::kTile, o.position.y / game::kTile).terrain != hatcheryTerrain;
                }
            for (const game::Creature& c : w.creatures) {
                hungry |= c.life.mealsNeeded > 0;
                if (hungry && c.owner == 3 && c.definition != imp && c.life.mealsNeeded == 0 && c.life.lastMealTick > built) ateAt = w.tick;
            }
        }
        // The egg is laid during the tick that starts at built + delay and
        // hatches kHatchSeconds (2, Hatchery.cpp) later; seen after that tick.
        CHECK(firstChicken - built == std::uint64_t(sim.balance().firstChickenSeconds + 2) * game::kTicksPerSecond + 1);
        CHECK(chickens() <= 3 && ateAt > 0);
        CHECK(chickenMoved && !chickenOutside && chickenFastest > 0 && chickenFastest <= 1024 / game::kTicksPerSecond * 2);
        std::printf("hatchery: first chicken %llu ticks after building, a goblin fed at tick %llu\n",
                    static_cast<unsigned long long>(firstChicken - built), static_cast<unsigned long long>(ateAt));

        // Possession on its own chicken (NATIVE POLICY): the keeper steers it, then lets go.
        {
            game::Object hen;
            hen.id = w.newId();
            hen.definition = chicken;
            hen.owner = 3;
            const game::Room* coop = nullptr;
            for (const game::Room& r : w.rooms) if (r.owner == 3 && r.definition == sim.balance().hatcheryRoom) coop = &r;
            CHECK(coop != nullptr);
            std::int32_t at = -1;  // a hatchery tile no creature stands on (a creature there would be possessed first)
            for (int wait = 0; wait < 60 * game::kTicksPerSecond && at < 0; ++wait) {  // eaters may stand on all of it for a while
                for (const game::Room& r : w.rooms) if (r.owner == 3 && r.definition == sim.balance().hatcheryRoom) coop = &r;
                for (const std::int32_t t : coop->tiles)
                    if (at < 0 && std::none_of(w.creatures.begin(), w.creatures.end(), [&](const game::Creature& c) {
                            return (c.position.y / game::kTile) * w.width + c.position.x / game::kTile == t;
                        }))
                        at = t;
                if (at < 0) sim.tick();
            }
            CHECK(at >= 0);
            hen.position = game::World::tileCenter(at % w.width, at / w.width);
            hen.state = game::Object::State::Wander;
            w.objects.push_back(hen);
            sim.balance().everythingAvailable = true;
            w.player(3)->mana = 100000;
            sim.submit({game::Command::Kind::CastSpell, 3, at % w.width, at / w.width, game::spell::kPossession});
            sim.tick();
            // The first of its chickens on that tile (the new one, or one that wandered there).
            const game::EntityId taken = w.player(3)->possessing;
            const auto henNow = [&]() -> const game::Object* {
                for (const game::Object& o : w.objects) if (o.id == taken) return &o;
                return nullptr;
            };
            CHECK(henNow() != nullptr && henNow()->definition == chicken && henNow()->possessed);
            const game::Fixed3 from = henNow()->position;
            std::int32_t farthest = 0;
            for (int i = 0; i < 2 * game::kTicksPerSecond; ++i) {
                sim.submit({game::Command::Kind::SteerPossessed, 3, 1000, 0, std::uint16_t(16384 * (i / 10 % 4))});  // tries each way
                sim.tick();
                if (const game::Object* o = henNow())
                    farthest = std::max(farthest, std::abs(o->position.x - from.x) + std::abs(o->position.y - from.y));
            }
            CHECK(henNow() != nullptr && henNow()->possessed && farthest > game::kTile / 8);
            sim.submit({game::Command::Kind::EndPossession, 3});
            sim.tick();
            CHECK(w.player(3)->possessing == 0 && henNow() != nullptr && !henNow()->possessed);
        }

        // Wages and anger (0x472320, 0x478D00): with no gold to go to the debt stays and it looks again
        // every 4 turns - only a take that finds a pile empty counts as one of its 2 attempts - and
        // no-pay anger grows by angerNoPay/4 per turn; with gold the debt is taken and half is kept;
        // an angry creature leaves by the portal.
        game::Creature* goblin = nullptr;
        for (game::Creature& c : w.creatures) if (c.owner == 3 && c.definition != imp) goblin = &c;
        CHECK(goblin != nullptr);
        const game::CreatureStats& gs = sim.stats(goblin->definition);
        const game::EntityId goblinId = goblin->id;
        const auto find = [&]() -> game::Creature* {
            for (game::Creature& c : w.creatures) if (c.id == goblinId) return &c;
            return nullptr;
        };
        // No fights to pause its mood: the level's heroes go (a Dwarf in the rock it would keep trying for).
        w.creatures.erase(std::remove_if(w.creatures.begin(), w.creatures.end(), [](const game::Creature& c) { return c.owner == 1; }), w.creatures.end());
        // Nor the gold the dead heroes spilled (0x48F930), nor what the imps carried home of it: no gold
        // anywhere to go to.
        w.objects.erase(std::remove_if(w.objects.begin(), w.objects.end(), [](const game::Object& o) { return o.gold > 0; }), w.objects.end());
        for (game::Tile& t : w.tiles) if (t.owner == 3) t.gold = 0;
        w.player(3)->gold = 0;
        for (game::Creature& c : w.creatures) if (c.owner == 3 && c.definition == imp) c.goldCarried = 0;
        goblin = find();
        goblin->life.owedPay = gs.pay;
        goblin->life.nextPayTry = w.tick;
        for (int i = 0; i < 10 * game::kTicksPerSecond; ++i) sim.tick();
        goblin = find();
        const std::int32_t noPay = goblin->life.anger[static_cast<std::size_t>(game::Anger::NoPay)];
        CHECK(goblin->life.owedPay == gs.pay && goblin->life.payAttempts == 0);
        CHECK(noPay == 10 * 4 * (gs.angerNoPay / 4));  // 4 turns per second
        const std::uint8_t treasuryTerrain = defs.terrain().findByName("Treasury")->id;
        for (game::Tile& t : w.tiles)
            if (t.owner == 3 && t.terrain == defs.terrain().findByName("Claimed Path")->id && t.roomIndex < 0) {
                t.terrain = treasuryTerrain;
                t.gold = 1000;
                break;
            }
        w.rebuildRooms(defs);
        w.player(3)->gold += 1000;
        const std::int64_t goldBefore = w.player(3)->gold;
        const std::uint16_t carriedBefore = goblin->goldCarried;
        goblin->life.payAttempts = 0;
        goblin->life.nextPayTry = w.tick;
        bool walked = false;  // it walks to the pile for it (state 187), then takes it (189)
        for (int i = 0; i < 60 * game::kTicksPerSecond && find()->life.owedPay > 0; ++i) {
            sim.tick();
            walked |= find()->job.kind == game::JobKind::CollectPay && find()->motion.activity == game::Activity::Walking;
        }
        goblin = find();
        CHECK(walked && goblin->life.owedPay == 0 && w.player(3)->gold == goldBefore - gs.pay);
        CHECK(goblin->goldCarried == std::min<int>(carriedBefore + gs.pay / 2, gs.maxGoldHeld));
        for (int i = 0; i < 2 * game::kTicksPerSecond; ++i) sim.tick();
        CHECK(find()->life.anger[static_cast<std::size_t>(game::Anger::NoPay)] == 0);
        CHECK(find()->life.mood(gs.unhappyPercent) == 0);
        find()->life.addAnger(game::Anger::General, 40000);
        CHECK(find()->life.mood(gs.unhappyPercent) == 2);
        bool gone = false;
        for (int i = 0; i < 120 * game::kTicksPerSecond && !gone; ++i) {
            sim.tick();
            gone = find() == nullptr;
        }
        CHECK(gone);
        std::printf("creatures: portal converted by tick %llu, first arrival at tick %llu\n",
                    static_cast<unsigned long long>(convertedAt), static_cast<unsigned long long>(arrivedAt));
    }
    {
        // Nothing to do (0x4776C0, 0x480A00): hops of at most 7 tiles on its own ground, an idle animation
        // after three hops in four, and no rest between. Four minutes: the draw is one in four a hop, so
        // a short watch may see an idle after every hop.
        data::LevelData level;
        game::World w;
        CHECK(level.load(maps, "Small", error) && game::World::fromLevel(defs, level, w, error));
        w.scriptData = data::TriggerScript{};
        game::Simulation sim(defs, w, 4);
        sim.tick();
        int hx = 0, hy = 0;
        for (std::size_t t = 0; t < w.tiles.size(); ++t)
            if (w.tiles[t].owner == 3 && !w.tiles[t].heartCore && !sim.rules()[w.tiles[t].terrain].solid) { hx = int(t) % w.width; hy = int(t) / w.width; break; }
        const game::EntityId id = w.spawnCreature(defs.creatures().findByName("Goblin")->id, 3, 1, hx, hy).id;
        int hops = 0, idle1 = 0, idle2 = 0, farthest = 0, startX = hx, startY = hy;
        std::uint8_t last = game::CreatureMotion::Still;
        bool ownGround = true, wasWalking = false;
        for (int i = 0; i < 240 * game::kTicksPerSecond; ++i) {
            sim.tick();
            const game::Creature* c = nullptr;
            for (const game::Creature& o : w.creatures) if (o.id == id) c = &o;
            CHECK(c != nullptr);
            const int x = c->position.x / game::kTile, y = c->position.y / game::kTile;
            const std::uint8_t now = c->motion.fidget;
            // A hop is a walk set off (one straight after another leaves the fidget at Hop throughout).
            const bool walking = c->motion.activity == game::Activity::Walking;
            if (walking && !wasWalking && now == game::CreatureMotion::Hop) { ++hops; startX = x; startY = y; }
            if (!walking && wasWalking) farthest = std::max({farthest, std::abs(x - startX), std::abs(y - startY)});
            wasWalking = walking;
            if (now != last) {
                idle1 += now == game::CreatureMotion::Idle1;
                idle2 += now == game::CreatureMotion::Idle2;
                last = now;
            }
            ownGround = ownGround && w.tile(x, y).owner == 3;
        }
        std::printf("idle: a goblin made %d hops in 240 s, the longest %d tiles, idle 1 %d times, idle 2 %d\n", hops, farthest, idle1, idle2);
        CHECK(hops >= 8 && farthest >= 1 && farthest <= 7 && idle1 > 0 && idle2 > 0 && idle1 + idle2 < hops && ownGround);
    }
    {
        // Within 5 s of a pick from its happy list there is no roll (0x47818E): no job of the list, no
        // anger at having none - straight to the fallback; after that a failed roll angers it.
        data::LevelData level;
        game::World w;
        CHECK(level.load(maps, "Small", error) && game::World::fromLevel(defs, level, w, error));
        w.scriptData = data::TriggerScript{};
        game::Simulation sim(defs, w, 4);
        sim.tick();
        game::Creature& g = w.spawnCreature(defs.creatures().findByName("Goblin")->id, 3, 1, 15, 6);
        game::SystemContext ctx = sim.context();
        g.life.lastHappyPick = w.tick;
        game::startWork(ctx, g);
        const std::int32_t held = g.life.anger[std::size_t(game::Anger::NoWork)];
        g.life.lastHappyPick = w.tick - 5 * game::kTicksPerSecond;
        g.job = game::Job{};
        const bool started = game::startWork(ctx, g);
        const std::int32_t after = g.life.anger[std::size_t(game::Anger::NoWork)];
        std::printf("happy list: no-work anger %d within 5 s of a pick, %d after (a job %d)\n", held, after, int(started));
        CHECK(held == 0 && !g.life.idleNoWork == (after == 0) && (started || after > 0));
    }
    {
        // An explorer arrived (state 0xE1) hops about within 2 tiles, ten times, then is done.
        data::LevelData level;
        game::World w;
        CHECK(level.load(maps, "Small", error) && game::World::fromLevel(defs, level, w, error));
        w.scriptData = data::TriggerScript{};
        game::Simulation sim(defs, w, 4);
        sim.tick();
        int hx = 0, hy = 0;
        for (std::size_t t = 0; t < w.tiles.size(); ++t)
            if (w.tiles[t].owner == 3 && !w.tiles[t].heartCore && !sim.rules()[w.tiles[t].terrain].solid) { hx = int(t) % w.width; hy = int(t) / w.width; break; }
        game::Creature& e = w.spawnCreature(defs.creatures().findByName("Goblin")->id, 3, 1, hx, hy);
        const game::EntityId id = e.id;
        e.job = game::Job{game::JobKind::Explore, hy * w.width + hx, hy * w.width + hx, w.tick};
        e.job.object = 10;
        int most = 0;
        bool done = false;
        for (int i = 0; i < 120 * game::kTicksPerSecond && !done; ++i) {
            sim.tick();
            for (const game::Creature& c : w.creatures)
                if (c.id == id) {
                    most = std::max({most, std::abs(c.position.x / game::kTile - hx), std::abs(c.position.y / game::kTile - hy)});
                    done = c.job.kind != game::JobKind::Explore;
                }
        }
        std::printf("explore: on arrival hops up to %d tiles off, then done %d\n", most, int(done));
        CHECK(done && most >= 1 && most <= 20);
    }
    {
        // The needs table (Needs.h): a mod's rule of its own - every 20 s a Goblin goes to its keeper's
        // heart for 5 s and is healed a fifth of its health - and the original's hunger switched off.
        data::LevelData level;
        game::World w;
        CHECK(level.load(maps, "Small", error) && game::World::fromLevel(defs, level, w, error));
        w.scriptData = data::TriggerScript{};
        game::GameOverrides mod;
        game::GameOverrides::Need bath;
        bath.key = "warmth";
        bath.room = "Dungeon Heart";
        bath.numbers = {{"every_seconds", 20}, {"stay_seconds", 5}, {"heal_percent", 20}, {"animation", 23}, {"drunk_percent", 100}, {"no_such_number", 1}};
        bath.creatures = {"Goblin"};
        bath.hasCreatures = true;
        game::GameOverrides::Need hunger;
        hunger.key = "hunger";
        hunger.numbers = {{"enabled", 0}};
        // ... and one that cannot be met: a Warlock's, at a Casino its keeper has not got. It sours the
        // Warlock only once the keeper may build one (as the original's own no-lair and no-food anger).
        game::GameOverrides::Need tables;
        tables.key = "tables";
        tables.room = "Casino";
        tables.numbers = {{"every_seconds", 1}, {"anger_per_turn", 5}};
        tables.creatures = {"Warlock"};
        tables.hasCreatures = true;
        mod.needs = {bath, hunger, tables};
        game::Simulation sim(defs, w, 4, mod);
        CHECK(sim.unknownOverrides().size() == 1 && sim.unknownOverrides()[0] == "needs.warmth.no_such_number");
        CHECK(sim.balance().needs.size() == 6 && sim.balance().needs[4].key == "warmth" && !sim.balance().needs.front().enabled);
        const std::uint16_t casino = defs.rooms().findByName("Casino")->id;
        data::setAvailability(w.availability, data::AvailabilityKind::Room, 3, casino, data::AvailabilityValue::Unavailable);
        sim.tick();
        int hx = 0, hy = 0;
        for (std::size_t t = 0; t < w.tiles.size(); ++t)
            if (w.tiles[t].owner == 3 && !w.tiles[t].heartCore && !sim.rules()[w.tiles[t].terrain].solid) { hx = int(t) % w.width; hy = int(t) / w.width; break; }
        const std::uint16_t goblin = defs.creatures().findByName("Goblin")->id, warlock = defs.creatures().findByName("Warlock")->id;
        const game::EntityId gid = w.spawnCreature(goblin, 3, 1, hx, hy).id, wid = w.spawnCreature(warlock, 3, 1, hx, hy).id;
        sim.tick();
        const auto get = [&](game::EntityId id) { for (game::Creature& c : w.creatures) if (c.id == id) return &c; return static_cast<game::Creature*>(nullptr); };
        const std::int32_t hp = sim.stats(goblin, 1).hp;
        get(gid)->life.health = hp / 2;
        get(gid)->life.mealsNeeded = std::uint8_t(sim.stats(goblin, 1).hungerFill);  // owed a meal: hunger is off
        int visits = 0, warlockVisits = 0, meals = 0, stood = 0, shortest = 1 << 30;
        game::JobKind last = game::JobKind::None;
        for (int i = 0; i < 70 * game::kTicksPerSecond; ++i) {
            sim.tick();
            const game::JobKind now = get(gid)->job.kind;
            visits += now == game::JobKind::Need && last != game::JobKind::Need;
            // A stay lasts its stay_seconds: the ticks it stands there at its need, each visit that ended.
            if (now == game::JobKind::Need && get(gid)->motion.activity != game::Activity::Walking) ++stood;
            else if (stood > 0) { shortest = std::min(shortest, stood); stood = 0; }
            meals += now == game::JobKind::Eat;
            warlockVisits += get(wid)->job.kind == game::JobKind::Need;
            last = now;
        }
        std::printf("needs: a mod's need took a goblin to the heart %d times in 70 s (its shortest stay %d ticks), health %d -> %d; a warlock %d, meals %d\n",
                    visits, shortest, hp / 2, get(gid)->life.health, warlockVisits, meals);
        CHECK(visits >= 2 && visits <= 3 && get(gid)->life.health >= hp / 2 + 2 * (hp / 5) - 4 && warlockVisits == 0 && meals == 0);
        CHECK(shortest >= 5 * int(game::kTicksPerSecond) - 1 && shortest <= 5 * int(game::kTicksPerSecond) + 4);  // stay_seconds = 5, nothing cutting it short
        CHECK(get(gid)->life.drunkUntil != 0);  // drunk_percent 100: tipsy after its visit (a goblin has the drunk walk)
        const std::int32_t before = get(wid)->life.anger[std::size_t(game::Anger::Other)];
        data::setAvailability(w.availability, data::AvailabilityKind::Room, 3, casino, data::AvailabilityValue::Available);
        for (int i = 0; i < 10 * game::kTicksPerSecond; ++i) sim.tick();
        std::printf("needs: no Casino: the warlock's anger %d while it cannot be built, %d ten seconds after it can\n", before,
                    get(wid)->life.anger[std::size_t(game::Anger::Other)]);
        CHECK(before == 0 && get(wid)->life.anger[std::size_t(game::Anger::Other)] >= 150);
    }
    {
        // Auras (systems/Auras.cpp, for mods): a Troll given one heals and sours its keeper's
        // creatures within reach and makes them work faster; not itself, not another keeper's.
        data::LevelData level;
        game::World w;
        CHECK(level.load(maps, "Small", error) && game::World::fromLevel(defs, level, w, error));
        w.scriptData = data::TriggerScript{};
        game::GameOverrides mod;
        mod.creatures = {{"Troll", "aura_tiles", 8, {}}, {"Troll", "aura_heal", 50, {}}, {"Troll", "aura_anger", 40, {}},
                         {"Troll", "aura_work_percent", 60, {}}, {"Troll", "tint", 0xC06060, {}}, {"Troll", "scale_percent", 112, {}}};
        game::Simulation sim(defs, w, 6, mod);
        CHECK(sim.unknownOverrides().empty());
        sim.tick();
        int hx = 0, hy = 0;
        for (std::size_t t = 0; t < w.tiles.size(); ++t)
            if (w.tiles[t].owner == 3 && !w.tiles[t].heartCore && !sim.rules()[w.tiles[t].terrain].solid) { hx = int(t) % w.width; hy = int(t) / w.width; break; }
        const std::uint16_t goblin = defs.creatures().findByName("Goblin")->id, troll = defs.creatures().findByName("Troll")->id;
        const game::EntityId tid = w.spawnCreature(troll, 3, 1, hx, hy).id, gid = w.spawnCreature(goblin, 3, 1, hx, hy).id,
                             other = w.spawnCreature(goblin, 4, 1, hx, hy).id;
        sim.tick();
        const auto get = [&](game::EntityId id) { for (game::Creature& c : w.creatures) if (c.id == id) return &c; return static_cast<game::Creature*>(nullptr); };
        const std::int32_t hp = sim.stats(goblin, 1).hp, trollHp = sim.stats(troll, 1).hp;
        get(gid)->life.health = hp / 2;
        get(other)->life.health = hp / 2;
        get(tid)->life.health = trollHp / 2;
        for (int i = 0; i < 2 * game::kTicksPerSecond; ++i) sim.tick();
        const game::SystemContext ctx = sim.context();
        std::printf("aura: a goblin by the troll %d -> %d health, anger %d, works %d%% faster; another keeper's %d, %d%%; the troll itself %d -> %d\n",
                    hp / 2, get(gid)->life.health, get(gid)->life.anger[std::size_t(game::Anger::Other)], game::auraWorkPercent(ctx, *get(gid)),
                    get(other)->life.health, game::auraWorkPercent(ctx, *get(other)), trollHp / 2, get(tid)->life.health);
        CHECK(get(gid)->life.health >= hp / 2 + 100 && get(gid)->life.anger[std::size_t(game::Anger::Other)] >= 80 &&
              game::auraWorkPercent(ctx, *get(gid)) == 60);
        CHECK(get(other)->life.health <= hp / 2 && game::auraWorkPercent(ctx, *get(other)) == 0 && game::auraWorkPercent(ctx, *get(tid)) == 0 &&
              get(tid)->life.health < trollHp / 2 + 100);
        CHECK(sim.stats(troll, 1).lookTint == 0xC06060 && sim.stats(troll, 1).lookScalePercent == 112 && sim.stats(goblin, 1).lookScalePercent == 100);
    }
    {
        // A lair in another room kind (lair_room, for mods: mods/dragon's bed on the gold of a Treasury), a hoard
        // that sours or calms (hoard_gold, hoard_anger) and gold among the attractions: a Bile Demon given all three
        // makes its bed in its keeper's Treasury, not the Lair beside it, as a Goblin does; it angers with no gold and
        // calms with twice its hoard.
        data::LevelData level;
        game::World w;
        CHECK(level.load(maps, "Small", error) && game::World::fromLevel(defs, level, w, error));
        w.scriptData = data::TriggerScript{};
        game::GameOverrides mod;
        mod.creatures = {{"Bile Demon", "lair_room", 0, "Treasury"}, {"Bile Demon", "hoard_gold", 10000, {}}, {"Bile Demon", "hoard_anger", 100, {}},
                         {"Bile Demon", "attraction1_room", 0, "Treasury"}, {"Bile Demon", "attraction1_tiles", 9, {}},
                         {"Bile Demon", "attraction2_room", 0, "gold"}, {"Bile Demon", "attraction2_tiles", 5000, {}}};
        game::Simulation sim(defs, w, 7, mod);
        CHECK(sim.unknownOverrides().empty());
        const std::uint16_t bile = defs.creatures().findByName("Bile Demon")->id, goblin = defs.creatures().findByName("Goblin")->id;
        const game::CreatureStats& bs = sim.stats(bile, 1);
        CHECK(bs.lairRoom == defs.rooms().findByName("Treasury")->id && sim.stats(goblin, 1).lairRoom == 0 &&
              bs.attraction[0].type == game::CreatureStats::AttractionType::Room && bs.attraction[0].minTiles == 9 &&
              bs.attraction[1].type == game::CreatureStats::AttractionType::Gold && bs.attraction[1].amount == 5000);
        // Two Treasury tiles and two Lair tiles in a row along the heart room's top edge, outside it.
        const std::uint8_t treasury = defs.terrain().findByName("Treasury")->id, lair = defs.terrain().findByName("Lair")->id;
        int hx = w.width, hy = w.height;
        for (std::size_t t = 0; t < w.tiles.size(); ++t)
            if (w.tiles[t].owner == 3 && w.tiles[t].roomIndex >= 0) { hx = std::min(hx, int(t) % w.width); hy = std::min(hy, int(t) / w.width); }
        for (int k = 0; k < 4; ++k) { w.tile(hx + k, hy - 1).terrain = k < 2 ? treasury : lair; w.tile(hx + k, hy - 1).owner = 3; }
        w.rebuildRooms(defs);
        sim.tick();
        const game::EntityId bid = w.spawnCreature(bile, 3, 1, hx, hy).id, gid = w.spawnCreature(goblin, 3, 1, hx, hy).id;
        const auto get = [&](game::EntityId id) { for (game::Creature& c : w.creatures) if (c.id == id) return &c; return static_cast<game::Creature*>(nullptr); };
        const auto roomAt = [&](std::int32_t t) { return t < 0 ? 0 : w.tiles[std::size_t(t)].terrain; };
        for (int i = 0; i < 40 * game::kTicksPerSecond && (get(bid)->life.lairTile < 0 || get(gid)->life.lairTile < 0); ++i) sim.tick();
        for (int i = 0; i < 5 * game::kTicksPerSecond; ++i) sim.tick();  // beds kept (runBeds) a while
        const std::int32_t bt = get(bid)->life.lairTile;
        const bool bed = std::any_of(w.objects.begin(), w.objects.end(), [&](const game::Object& o) {
            return o.belongsTo == bid && (o.position.y / game::kTile) * w.width + o.position.x / game::kTile == bt; });
        std::printf("lair_room: the bile demon's bed on a %s tile (bed object %d), the goblin's on a %s tile\n",
                    roomAt(bt) == treasury ? "Treasury" : "other", int(bed), roomAt(get(gid)->life.lairTile) == lair ? "Lair" : "other");
        CHECK(roomAt(bt) == treasury && bed && roomAt(get(gid)->life.lairTile) == lair);
        // Its hoard: no gold, angrier a second by all of hoard_anger; twice its hoard, as much off.
        get(bid)->life.anger = {};
        w.player(3)->gold = 0;
        for (int i = 0; i < 5 * game::kTicksPerSecond; ++i) sim.tick();
        const std::int32_t poor = get(bid)->life.anger[std::size_t(game::Anger::General)];
        w.player(3)->gold = 20000;
        for (int i = 0; i < 3 * game::kTicksPerSecond; ++i) sim.tick();
        const std::int32_t rich = get(bid)->life.anger[std::size_t(game::Anger::General)];
        std::printf("hoard: no gold for 5 s, anger %d; then twice its hoard for 3 s, %d; the goblin's %d\n", poor, rich,
                    get(gid)->life.anger[std::size_t(game::Anger::General)]);
        CHECK(poor >= 400 && poor <= 600 && rich <= poor - 200 && get(gid)->life.anger[std::size_t(game::Anger::General)] == 0);
    }
    {
        // A mod's terrain ([new_terrain.*], ModDefinitions.h): water's record under a new name and
        // the id the mod's map uses, healing who stands in it, its own light and colour; and a key
        // on an original terrain ([terrain.Lava]).
        data::GameDefinitions extended = defs;
        game::GameOverrides mod;
        mod.newTerrains = {{"Hot Spring", "Water", 200}};
        using K = game::GameOverrides::TerrainKey;
        mod.terrainKeys = {K{"Hot Spring", "damage", {-40}, {}}, K{"Hot Spring", "light", {255, 150, 90}, {}}, K{"Hot Spring", "tint", {0xFFC090}, {}},
                           K{"Hot Spring", "no_such_key", {1}, {}}, K{"Lava", "damage", {250}, {}}};
        std::vector<std::string> unknown;
        CHECK(game::addNewDefinitions(extended, mod, error, &unknown));
        CHECK(unknown.size() == 1 && unknown[0] == "terrain.Hot Spring.no_such_key");
        const data::Definition* spring = extended.terrain().findByName("Hot Spring");
        const data::Definition* water = extended.terrain().findByName("Water");
        CHECK(spring != nullptr && spring->id == 200 && water != nullptr);
        const game::TerrainRules rules(extended);
        CHECK(rules[200].water() && std::int16_t(rules[200].damage) == -40 && rules[std::uint8_t(extended.terrain().findByName("Lava")->id)].damage == 250 &&
              rules[std::uint8_t(water->id)].damage == game::TerrainRules(defs)[std::uint8_t(water->id)].damage);
        CHECK(spring->raw[0x1db] == 255 && spring->raw[0x1dc] == 150 && (data::le32(spring->raw.data() + 0x190) & (1u << 28)) != 0);
        const auto derived = game::derivedTerrains(extended, mod);
        CHECK(derived.size() == 1 && derived[0].first == 200 && derived[0].second == water->id);
        data::LevelData level;
        game::World w;
        CHECK(level.load(maps, "Small", error) && game::World::fromLevel(extended, level, w, error));
        w.scriptData = data::TriggerScript{};
        game::Simulation sim(extended, w, 12, mod);
        CHECK(sim.balance().terrainTint.at(200) == 0xFFC090);
        sim.tick();
        int hx = 0, hy = 0;
        for (std::size_t t = 0; t < w.tiles.size(); ++t)
            if (w.tiles[t].owner == 3 && !w.tiles[t].heartCore && !sim.rules()[w.tiles[t].terrain].solid) { hx = int(t) % w.width; hy = int(t) / w.width; break; }
        w.tile(hx, hy).terrain = 200;
        const std::uint16_t goblin = extended.creatures().findByName("Goblin")->id;
        const game::EntityId gid = w.spawnCreature(goblin, 3, 1, hx, hy).id;
        sim.tick();
        game::Creature* g = nullptr;
        for (game::Creature& c : w.creatures) if (c.id == gid) g = &c;
        const std::int32_t hp = sim.stats(goblin, 1).hp;
        g->life.health = hp / 2;
        g->motion.path.clear();
        for (int i = 0; i < game::kTicksPerSecond; ++i) sim.tick();  // four turns
        for (game::Creature& c : w.creatures) if (c.id == gid) g = &c;
        std::printf("terrain: Hot Spring id %d (water's), a goblin in it %d -> %d health in a second\n", spring->id, hp / 2, g->life.health);
        CHECK(g->life.health >= hp / 2 + 120);
        game::GameOverrides bad;
        bad.newTerrains = {{"Mire", "No Such Terrain", 0}};
        data::GameDefinitions again = defs;
        CHECK(!game::addNewDefinitions(again, bad, error));
        game::GameOverrides taken;
        taken.newTerrains = {{"Mire", "Water", std::int32_t(water->id)}};
        data::GameDefinitions third = defs;
        CHECK(!game::addNewDefinitions(third, taken, error));
    }
    return 0;
}

// Pay day at one pile holding a single wage, sought by two (0x4F4510, 0x47B230): the first takes it;
// the second, finding it empty while its keeper has gold in another pile, spends no attempt, the keeper
// hears nothing, and it goes on to the other pile at once.
int checkPayPiles(Context& ctx) {
    auto& maps = ctx.maps;
    auto& defs = ctx.defs;
    auto& error = ctx.error;
    data::LevelData level;
    game::World w;
    CHECK(level.load(maps, "Level1", error) && game::World::fromLevel(defs, level, w, error));
    w.heroParties.clear();
    w.scriptData = data::TriggerScript{};
    game::Simulation sim(defs, w, 5);
    sim.tick();
    w.creatures.clear();
    w.objects.erase(std::remove_if(w.objects.begin(), w.objects.end(), [](const game::Object& o) { return o.gold > 0; }), w.objects.end());
    for (game::Tile& t : w.tiles) if (t.owner == 3) t.gold = 0;
    const std::uint8_t treasury = defs.terrain().findByName("Treasury")->id;
    std::int32_t a = -1, b = -1;
    for (std::int32_t t = 0; t < std::int32_t(w.tiles.size()) && b < 0; ++t) {
        if (w.tiles[std::size_t(t)].owner != 3 || sim.rules()[w.tiles[std::size_t(t)].terrain].solid || w.tiles[std::size_t(t)].roomIndex >= 0) continue;
        if (a < 0) a = t;
        else if (std::abs(t % w.width - a % w.width) + std::abs(t / w.width - a / w.width) >= 4) b = t;
    }
    CHECK(a >= 0 && b >= 0);
    const std::uint16_t goblin = defs.creatures().findByName("Goblin")->id;
    const std::int32_t wage = sim.stats(goblin).pay;
    w.tiles[std::size_t(a)].terrain = w.tiles[std::size_t(b)].terrain = treasury;
    w.rebuildRooms(defs);
    w.tiles[std::size_t(a)].gold = wage;
    w.tiles[std::size_t(b)].gold = 3 * wage;
    w.player(3)->gold = 4 * wage;
    std::vector<game::EntityId> ids;
    for (int k = 0; k < 2; ++k) {
        game::Creature& g = w.spawnCreature(goblin, 3, 1, a % w.width, a / w.width);
        g.life.owedPay = wage;
        g.life.nextPayTry = w.tick;
        ids.push_back(g.id);
    }
    const auto owed = [&]() {
        std::int32_t n = 0;
        for (const game::Creature& c : w.creatures) if (std::find(ids.begin(), ids.end(), c.id) != ids.end()) n += c.life.owedPay;
        return n;
    };
    bool told = false;
    int attempts = 0;
    for (int i = 0; i < 60 * game::kTicksPerSecond && owed() > 0; ++i) {
        sim.tick();
        for (const auto& n : w.notices) told |= n.to == 3 && n.message == game::PlayerMessage::kCannotPayWages;
        w.notices.clear();
        for (const game::Creature& c : w.creatures) attempts += c.life.payAttempts;
    }
    std::printf("pay piles: two goblins at a pile of one wage, the other pile %d -> %d; owed %d, told %d, attempts %d\n",
                3 * wage, w.tiles[std::size_t(b)].gold, owed(), int(told), attempts);
    CHECK(owed() == 0 && !told && attempts == 0 && w.tiles[std::size_t(a)].gold == 0 && w.tiles[std::size_t(b)].gold == 2 * wage);
    return 0;
}

}  // namespace core_check
