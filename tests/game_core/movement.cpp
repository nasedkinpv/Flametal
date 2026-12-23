#include "Checks.h"
#include "dk2_game/systems/CombatSystems.h"

namespace core_check {

int checkPathfinding(Context& ctx) {
    [[maybe_unused]] auto& defs = ctx.defs;
    // Pathfinding on a synthetic 7x5 map: a rock wall with one gap.
    {
        game::World w;
        w.width = 7; w.height = 5;
        w.tiles.assign(35, game::Tile{8, 3, 0, -1});  // claimed path
        for (int y = 0; y < 5; ++y) if (y != 4) w.tile(3, y).terrain = 2;  // rock column, gap at y=4
        const game::TerrainRules rules(defs);
        game::Pathfinder pf(rules);
        std::vector<std::int32_t> path;
        CHECK(pf.find(w, 0, 0, 6, 0, 3, path));
        CHECK(!path.empty() && path.back() == 6);
        bool usesGap = false;
        for (const std::int32_t t : path) { CHECK(!rules[w.tiles[t].terrain].solid); usesGap |= t == 4 * 7 + 3; }
        CHECK(usesGap);
        w.tile(3, 4).terrain = 2;  // close the gap
        CHECK(!pf.find(w, 0, 0, 6, 0, 3, path) && path.empty());
        w.tile(3, 4).terrain = 8;
        // A locked door of player 4 in the gap keeps player 4 out; enemies
        // path through it and break it down (0x4C8BD0, Defences.cpp).
        game::Door door;
        door.id = 1;
        door.definition = 1;
        door.owner = 4;
        door.x = 3;
        door.y = 4;
        door.locked = true;
        w.doors.push_back(door);
        CHECK(pf.find(w, 0, 0, 6, 0, 3, path) && !pf.find(w, 0, 0, 6, 0, 4, path));
        // An ally of player 4 is kept out as player 4 is; unlocked, the door lets both by and stops
        // only enemies (isAlly 0x4BF3D0 at 0x4A5EAD).
        w.alliances.push_back({3, 4});
        CHECK(!pf.find(w, 0, 0, 6, 0, 3, path) && game::doorBlocks(w, 3, 4, 3));
        w.doors.back().locked = false;
        CHECK(pf.find(w, 0, 0, 6, 0, 3, path) && !game::doorBlocks(w, 3, 4, 3) && game::doorBlocks(w, 3, 4, 5));
        w.alliances.clear();
        CHECK(game::doorBlocks(w, 3, 4, 3));
        // A lava column across: only the fire-proof (0x20) or a flier (0x2000) crosses it.
        w.doors.clear();
        const std::uint8_t lava = defs.terrain().findByName("Lava")->id;
        for (int y = 0; y < 5; ++y) w.tile(3, y).terrain = lava;
        const bool walker = pf.find(w, 0, 0, 6, 0, 3, path, 20000, 0), flier = pf.find(w, 0, 0, 6, 0, 3, path, 20000, 0x2000u),
                   fireproof = pf.find(w, 0, 0, 6, 0, 3, path, 20000, 0x20u);
        std::printf("pathfinding: over lava a walker %d, a flier %d, the fire-proof %d\n", int(walker), int(flier), int(fireproof));
        CHECK(!walker && flier && fireproof);
        // The navigation regions (Navigation.h, 0x4CE570): rectangles of one kind each, every open
        // tile in one; the lava column splits the floor in two, laid over with floor they join.
        const game::Navigation& nav = pf.navigation(w, {});
        const auto regions = [&] {
            std::set<std::int32_t> seen;
            for (std::int32_t t = 0; t < 35; ++t) {
                const std::int32_t r = nav.rectAt(t);
                CHECK((r < 0) == rules[w.tiles[std::size_t(t)].terrain].solid);
                if (r < 0) continue;
                const game::NavRect& a = nav.rect(r);
                CHECK(t % 7 >= a.x0 && t % 7 < a.x1 && t / 7 >= a.y0 && t / 7 < a.y1);
                seen.insert(r);
            }
            return int(seen.size());
        };
        const int split = regions();
        for (int y = 0; y < 5; ++y) w.tile(3, y).terrain = 8;
        const int joined = (pf.navigation(w, {}), regions());
        std::printf("navigation: %d regions with a lava column, %d once it is floor\n", split, joined);
        CHECK(split == 3 && joined == 1);
    }
    return 0;
}

int checkDeterminism(Context& ctx) {
    [[maybe_unused]] auto& maps = ctx.maps;
    [[maybe_unused]] auto& defs = ctx.defs;
    [[maybe_unused]] auto& error = ctx.error;
    // Simulation: Level1 creatures walk on walkable tiles; a seed reproduces a run.
    {
        data::LevelData level;
        game::World a, b, c;
        CHECK(level.load(maps, "Level1", error) && game::World::fromLevel(defs, level, a, error));
        b = a; c = a;
        game::Simulation sa(defs, a, 42), sb(defs, b, 42), sc(defs, c, 7);
        for (int i = 0; i < 2000; ++i) { sa.tick(); sb.tick(); sc.tick(); }
        bool moved = false, differs = false;
        const game::World start = [&] { game::World s; CHECK_W(game::World::fromLevel(defs, level, s, error)); return s; }();
        // Scripts add creatures later (heroes, generated ones): compare the level's own.
        CHECK(a.creatures.size() == b.creatures.size());
        for (std::size_t i = 0; i < start.creatures.size() && i < c.creatures.size(); ++i) {
            const game::Fixed3 p = a.creatures[i].position;
            CHECK(p.x == b.creatures[i].position.x && p.y == b.creatures[i].position.y);
            differs |= p.x != c.creatures[i].position.x || p.y != c.creatures[i].position.y;
            moved |= p.x != start.creatures[i].position.x || p.y != start.creatures[i].position.y;
            CHECK(!sa.rules()[a.tile(p.x / game::kTile, p.y / game::kTile).terrain].solid);
        }
        CHECK(moved && differs && a.tick == 2000);
    }
    return 0;
}

int checkCommandReplay(Context& ctx) {
    [[maybe_unused]] auto& maps = ctx.maps;
    [[maybe_unused]] auto& defs = ctx.defs;
    [[maybe_unused]] auto& error = ctx.error;
    // Saves are replays: a game logged for two minutes (computer keepers 4 and
    // 5, the player tagging digs) and replayed from the level's start reaches
    // the same world, tile for tile and creature for creature.
    {
        const auto play = [&](const std::vector<game::Simulation::LoggedCommand>* replay,
                              std::vector<game::Simulation::LoggedCommand>* log, std::uint64_t& digest) {
            data::LevelData level;
            data::GameDefinitions levelDefs;
            game::World w;
            CHECK_W(level.load(maps, "Small", error) && level.definitions(maps, defs, levelDefs, error) &&
                    game::World::fromLevel(levelDefs, level, w, error));
            for (game::Player& p : w.players) p.computer.on = p.id == 4;
            game::Simulation sim(levelDefs, w, 7);
            sim.setLog(log);
            std::size_t next = 0;
            for (int i = 0; i < 120 * game::kTicksPerSecond; ++i) {
                if (replay != nullptr)
                    while (next < replay->size() && (*replay)[next].tick == w.tick) sim.submit((*replay)[next++].command);
                else if (i % 40 == 0)
                    sim.submit({game::Command::Kind::TagDig, 3, 16 + (i / 40) % 6, 9 + (i / 240) % 4});
                sim.tick();
            }
            std::uint64_t h = 1469598103934665603ull;
            const auto mix = [&](std::int64_t v) { h = (h ^ std::uint64_t(v)) * 1099511628211ull; };
            for (const game::Tile& t : w.tiles) { mix(t.terrain); mix(t.owner); mix(t.health); }
            for (const game::Creature& c : w.creatures) { mix(c.id); mix(c.position.x); mix(c.position.y); mix(c.life.health); }
            for (const game::Player& p : w.players) { mix(p.gold); mix(p.mana); }
            digest = h;
        };
        std::vector<game::Simulation::LoggedCommand> log;
        std::uint64_t first = 0, again = 0;
        play(nullptr, &log, first);
        play(&log, nullptr, again);
        CHECK(!log.empty() && first == again);
    }
    return 0;
}

int checkFogVisibility(Context& ctx) {
    [[maybe_unused]] auto& maps = ctx.maps;
    [[maybe_unused]] auto& defs = ctx.defs;
    [[maybe_unused]] auto& error = ctx.error;
    // Fog of war (systems/Visibility.cpp): on Level1 the keeper starts with
    // its own land explored, not the map border or far rock; the cursor cannot
    // tag unexplored rock; a creature in the fog explores what its sight
    // lines reach.
    {  // the ring round its own land is a skirmish's (0x451FD0, game types 2/3); a campaign level starts with its own tiles
        int counts[2] = {0, 0}, fx = -1, fy = -1;
        {  // a rock tile far in the fog whose neighbours are fog too
            data::LevelData level;
            game::World w;
            CHECK(level.load(maps, "Level1", error) && game::World::fromLevel(defs, level, w, error));
            w.creatures.clear();
            game::Simulation sim(defs, w, 2);
            sim.tick();
            for (int y = 2; y + 2 < w.height && fx < 0; ++y)
                for (int x = 2; x + 2 < w.width && fx < 0; ++x)
                    if (!w.exploredBy(y * w.width + x, 3) && !w.exploredBy(y * w.width + x + 1, 3) && !w.exploredBy((y + 1) * w.width + x, 3) &&
                        sim.rules()[w.tile(x + 1, y).terrain].solid && sim.rules()[w.tile(x, y + 1).terrain].solid) { fx = x; fy = y; }
            CHECK(fx >= 0);
        }
        for (int skirmish = 0; skirmish < 2; ++skirmish) {
            data::LevelData level;
            game::World w;
            CHECK(level.load(maps, "Level1", error) && game::World::fromLevel(defs, level, w, error));
            w.skirmish = skirmish != 0;
            w.creatures.clear();
            // that tile claimed by it: its neighbours
            w.tile(fx, fy).terrain = defs.terrain().findByName("Claimed Path")->id;
            w.tile(fx, fy).owner = 3;
            game::Simulation sim(defs, w, 2);
            sim.tick();
            counts[skirmish] = w.exploredBy(fy * w.width + fx, 3) + w.exploredBy(fy * w.width + fx + 1, 3) + w.exploredBy((fy + 1) * w.width + fx, 3);
        }
        std::printf("fog: a far claimed tile and two neighbours: %d explored at the start of a campaign level, %d of a skirmish\n", counts[0], counts[1]);
        CHECK(counts[0] == 1 && counts[1] == 3);
    }
    {
        data::LevelData level;
        game::World w;
        CHECK(level.load(maps, "Level1", error) && game::World::fromLevel(defs, level, w, error));
        game::Simulation sim(defs, w, 2);
        sim.tick();
        const auto seen = [&](int x, int y) { return w.exploredBy(y * w.width + x, 3); };
        int ownX = -1, ownY = -1, fogX = -1, fogY = -1;
        for (int y = 1; y + 1 < w.height; ++y)
            for (int x = 1; x + 1 < w.width; ++x) {
                const game::Tile& t = w.tile(x, y);
                if (ownX < 0 && t.owner == 3 && !sim.rules()[t.terrain].solid) { ownX = x; ownY = y; }
                if (fogX < 0 && !seen(x, y) && sim.rules()[t.terrain].canDig()) { fogX = x; fogY = y; }
            }
        CHECK(ownX >= 0 && seen(ownX, ownY) && !seen(0, 0) && fogX >= 0);
        // Digging orders go into the fog (list 11, 0x512D20); one on a tile that
        // turns out not to be diggable is dropped once the tile is seen.
        sim.submit({game::Command::Kind::TagDig, 3, fogX, fogY});
        sim.tick();
        CHECK((w.tile(fogX, fogY).tagged >> 3 & 1u) != 0);
        int hardX = -1, hardY = -1;
        for (int y = 1; y + 1 < w.height && hardX < 0; ++y)
            for (int x = 1; x + 1 < w.width && hardX < 0; ++x)
                if (!seen(x, y) && sim.rules()[w.tile(x, y).terrain].solid && !sim.rules()[w.tile(x, y).terrain].canDig() &&
                    !sim.rules()[w.tile(x, y).terrain].mineable()) { hardX = x; hardY = y; }
        CHECK(hardX >= 0);
        sim.submit({game::Command::Kind::TagDig, 3, hardX, hardY});
        sim.tick();
        CHECK((w.tile(hardX, hardY).tagged >> 3 & 1u) != 0);  // unseen: kept
        w.explored[std::size_t(hardY * w.width + hardX)] |= std::uint8_t(1u << 3);
        for (int i = 0; i < game::kTicksPerSecond; ++i) sim.tick();
        CHECK((w.tile(hardX, hardY).tagged >> 3 & 1u) == 0);  // seen, impenetrable: dropped
        // Allies share what they have explored, each turn (NATIVE POLICY allies_share_sight).
        const std::int32_t far = fogY * w.width + fogX;
        CHECK(!w.exploredBy(far, 3) && !w.exploredBy(far, 4));
        w.explored[std::size_t(far)] |= std::uint8_t(1u << 4);
        for (int i = 0; i < game::kTicksPerSecond; ++i) sim.tick();
        CHECK(!w.exploredBy(far, 3));  // not allied yet
        w.alliances.push_back({3, 4});
        for (int i = 0; i < game::kTicksPerSecond; ++i) sim.tick();
        CHECK(w.exploredBy(far, 3));
        w.alliances.clear();
        w.tile(fogX, fogY).tagged = 0;
        int explored = 0;
        for (std::size_t t = 0; t < w.tiles.size(); ++t) explored += w.exploredBy(std::int32_t(t), 3);
        // A goblin set down on open ground in the fog looks around.
        int bx = -1, by = -1;
        for (int y = 1; y + 1 < w.height && bx < 0; ++y)
            for (int x = 1; x + 1 < w.width && bx < 0; ++x)
                if (!seen(x, y) && !sim.rules()[w.tile(x, y).terrain].solid) { bx = x; by = y; }
        CHECK(bx >= 0);
        w.spawnCreature(7, 3, 1, bx, by);
        sim.tick();
        int after = 0;
        for (std::size_t t = 0; t < w.tiles.size(); ++t) after += w.exploredBy(std::int32_t(t), 3);
        std::printf("fog: %d tiles explored at the start, %d after a goblin looked from %d,%d\n", explored, after, bx, by);
        CHECK(after > explored && seen(bx, by));
        // ... and perceives 6 tiles round, through walls (0xD01): display only, past what it explored.
        int perceivedOnly = 0;
        for (int y = by - 5; y <= by + 5; ++y)
            for (int x = bx - 5; x <= bx + 5; ++x)
                if (w.inside(x, y) && (x - bx) * (x - bx) + (y - by) * (y - by) <= 25) {
                    CHECK(w.perceived[std::size_t(y * w.width + x)] >> 3 & 1u);
                    perceivedOnly += !seen(x, y);
                }
        std::printf("fog: the goblin perceives %d tiles it has not seen\n", perceivedOnly);
        CHECK(perceivedOnly > 0);
        // The sight cast (0x44E920) on a cleared field with one pillar east of the looker: the pillar's
        // face is seen, what is behind it is not; nothing beyond its sight of 4 tiles; the table's
        // missing cell (-3,-4) stays dark while its mirror (3,4) shows.
        const std::uint8_t open = w.tile(bx, by).terrain, rock = w.tile(0, 0).terrain;
        const int fx = std::clamp(bx, 8, w.width - 9), fy = std::clamp(by, 8, w.height - 9);
        for (int y = fy - 7; y <= fy + 7; ++y)
            for (int x = fx - 7; x <= fx + 7; ++x) {
                game::Tile& t = w.tile(x, y);
                t.terrain = open; t.roomIndex = -1; t.owner = game::kNeutralPlayer;
                w.explored[std::size_t(y * w.width + x)] = 0;
            }
        w.tile(fx + 1, fy).terrain = rock;
        game::Creature& looker = w.creatures.back();
        looker.position = game::World::tileCenter(fx, fy);
        looker.sightTile = -1;
        sim.tick();
        const auto at = [&](int dx, int dy) { return seen(fx + dx, fy + dy); };
        std::printf("fog: the cast sees the pillar %d, behind it %d, (0,4) %d, (0,5) %d, (3,4) %d, (-3,-4) %d\n", int(at(1, 0)), int(at(2, 0)),
                    int(at(0, 4)), int(at(0, 5)), int(at(3, 4)), int(at(-3, -4)));
        CHECK(at(1, 0) && !at(2, 0) && !at(3, 0) && at(0, 4) && !at(0, 5) && at(3, 4) && !at(-3, -4) && at(-1, 0) && at(2, 2));
    }
    return 0;
}

int checkFurniturePath(Context& ctx) {
    [[maybe_unused]] auto& maps = ctx.maps;
    [[maybe_unused]] auto& defs = ctx.defs;
    [[maybe_unused]] auto& error = ctx.error;
    // Room furniture is in the way (0x4D12B0): a goblin whose path runs
    // through a training dummy's tile passes beside it, never inside its reach,
    // and gets where it was going.
    {
        data::LevelData level;
        game::World w;
        CHECK(level.load(maps, "Level1", error) && game::World::fromLevel(defs, level, w, error));
        w.heroParties.clear();
        w.scriptData = data::TriggerScript{};
        w.creatures.erase(std::remove_if(w.creatures.begin(), w.creatures.end(), [](const game::Creature& c) { return c.owner == 1; }),
                          w.creatures.end());
        game::Simulation sim(defs, w, 10);
        const std::uint8_t terrain = defs.terrain().findByName("Training Room")->id;
        for (int y = 29; y <= 31; ++y)
            for (int x = 11; x <= 13; ++x) {
                w.tile(x, y).terrain = terrain;
                w.tile(x, y).owner = 3;
            }
        w.rebuildRooms(defs);
        game::Creature& g = w.spawnCreature(defs.creatures().findByName("Goblin")->id, 3, 1, 11, 30);
        g.motion.path = {30 * w.width + 12, 30 * w.width + 13};
        g.motion.next = 0;
        g.motion.activity = game::Activity::Walking;
        g.job.nextWork = ~0ull;  // keep it to this walk
        const game::EntityId gid = g.id;
        const game::Fixed3 dummy = game::World::tileCenter(12, 30);
        const data::Definition* d = defs.objects().findByName("Training Dummy");
        const double reach = (data::les32(d->raw.data() + 0x32C) + sim.stats(g.definition).width) / 2.0;
        double closest = 1e9;
        bool arrived = false;
        for (int i = 0; i < 10 * game::kTicksPerSecond && !arrived; ++i) {
            sim.tick();
            for (const game::Creature& c : w.creatures)
                if (c.id == gid) {
                    closest = std::min(closest, std::hypot(double(c.position.x - dummy.x), double(c.position.y - dummy.y)));
                    arrived = c.position.x / game::kTile == 13 && c.position.y / game::kTile == 30;
                }
        }
        std::printf("furniture: a goblin passed the dummy %.0f units off its centre (reach %.0f), arrived %d\n", closest, reach, int(arrived));
        CHECK(arrived && closest >= reach - 2);
    }
    return 0;
}

int checkLava(Context& ctx) {
    [[maybe_unused]] auto& maps = ctx.maps;
    [[maybe_unused]] auto& defs = ctx.defs;
    [[maybe_unused]] auto& error = ctx.error;
    // Lava (0x488930, 0x4C8BD0): 100 a turn to those not fire-proof (Creatures.kwd 0x20), none to a
    // Salamander; nobody without that flag paths onto it from other ground.
    {
        data::LevelData level;
        game::World w;
        CHECK(level.load(maps, "Level3", error) && game::World::fromLevel(defs, level, w, error));
        w.heroParties.clear();
        w.scriptData = data::TriggerScript{};
        game::Simulation sim(defs, w, 16);
        const std::uint8_t path = defs.terrain().findByName("Claimed Path")->id, lava = defs.terrain().findByName("Lava")->id;
        for (int y = 3; y < 6; ++y)
            for (int x = 3; x < 12; ++x) { w.tile(x, y).terrain = path; w.tile(x, y).owner = 3; }
        for (int y = 3; y < 6; ++y) { w.tile(7, y).terrain = lava; w.tile(7, y).owner = 0; }  // a wall of lava across
        game::Creature& gob = w.spawnCreature(defs.creatures().findByName("Goblin")->id, 3, 1, 7, 4);
        game::Creature& sal = w.spawnCreature(defs.creatures().findByName("Salamander")->id, 3, 1, 7, 3);
        const game::EntityId gid = gob.id, sid = sal.id;
        sim.tick();
        std::int32_t g0 = 0, s0 = 0;
        for (const game::Creature& c : w.creatures) { if (c.id == gid) g0 = c.life.health; if (c.id == sid) s0 = c.life.health; }
        for (game::Creature& c : w.creatures) c.motion.path.clear();
        for (int i = 0; i < 10; ++i) sim.tick();
        std::int32_t g1 = 0, s1 = 0;
        for (const game::Creature& c : w.creatures) { if (c.id == gid) g1 = c.life.health; if (c.id == sid) s1 = c.life.health; }
        std::vector<std::int32_t> route;
        game::SystemContext ctx = sim.context();
        const bool goblinCrosses = ctx.paths.find(w, 5, 4, 9, 4, 3, route, 4000, sim.stats(defs.creatures().findByName("Goblin")->id, 1).flags);
        const bool salamanderCrosses = ctx.paths.find(w, 5, 4, 9, 4, 3, route, 4000, sim.stats(defs.creatures().findByName("Salamander")->id, 1).flags);
        std::printf("lava: a goblin %d -> %d, a salamander %d -> %d; across: goblin %d, salamander %d\n", g0, g1, s0, s1,
                    int(goblinCrosses), int(salamanderCrosses));
        CHECK(g1 < g0 && s1 == s0 && !goblinCrosses && salamanderCrosses);
    }
    return 0;
}

int checkCrowd(Context& ctx) {
    [[maybe_unused]] auto& maps = ctx.maps;
    [[maybe_unused]] auto& defs = ctx.defs;
    [[maybe_unused]] auto& error = ctx.error;
    // A crowd on one way (the pilot, 0x4D4760): eight goblins set down on one tile
    // and sent to one far tile all get there - pushed apart while they walk, slowed
    // into crowded waypoints, planning again when stuck.
    {
        data::LevelData level;
        game::World w;
        CHECK(level.load(maps, "Level1", error) && game::World::fromLevel(defs, level, w, error));
        w.heroParties.clear();
        w.scriptData = data::TriggerScript{};
        game::Simulation sim(defs, w, 13);
        const std::uint8_t path = defs.terrain().findByName("Claimed Path")->id;
        for (int y = 20; y <= 22; ++y)
            for (int x = 4; x <= 18; ++x) { w.tile(x, y).terrain = path; w.tile(x, y).owner = 3; }
        w.rebuildRooms(defs);
        std::vector<game::EntityId> crowd;
        for (int k = 0; k < 8; ++k) {
            game::Creature& g = w.spawnCreature(defs.creatures().findByName("Goblin")->id, 3, 1, 5, 21);
            g.life.health = sim.stats(g.definition, 1).hp;
            crowd.push_back(g.id);
        }
        {
            game::SystemContext ctx = sim.context();
            for (game::Creature& c : w.creatures)
                if (std::find(crowd.begin(), crowd.end(), c.id) != crowd.end()) game::walkTo(ctx, c, game::JobKind::Explore, 21 * w.width + 17);
        }
        std::set<game::EntityId> there;
        for (int i = 0; i < 40 * game::kTicksPerSecond; ++i) {
            sim.tick();
            for (const game::Creature& c : w.creatures)
                if (std::find(crowd.begin(), crowd.end(), c.id) != crowd.end() && std::abs(c.position.x / game::kTile - 17) <= 1 &&
                    std::abs(c.position.y / game::kTile - 21) <= 1)
                    there.insert(c.id);
        }
        const int arrived = int(there.size());
        std::printf("crowd: %d of 8 goblins sent down one way arrived\n", arrived);
        CHECK(arrived == 8);
    }
    {
        // A way across open ground at no multiple of 45 degrees (14 tiles east, 5 south) is walked
        // as one straight line (the pilot steers at a waypoint; Movement.cpp looks ahead along the
        // tile path), not as a staircase of tile centres.
        data::LevelData level;
        game::World w;
        CHECK(level.load(maps, "Level1", error) && game::World::fromLevel(defs, level, w, error));
        w.heroParties.clear();
        w.scriptData = data::TriggerScript{};
        game::Simulation sim(defs, w, 13);
        const std::uint8_t path = defs.terrain().findByName("Claimed Path")->id;
        for (int y = 18; y <= 27; ++y)
            for (int x = 3; x <= 19; ++x) { w.tile(x, y).terrain = path; w.tile(x, y).owner = 3; }
        w.rebuildRooms(defs);
        game::Creature& g = w.spawnCreature(defs.creatures().findByName("Goblin")->id, 3, 1, 4, 20);
        g.life.health = sim.stats(g.definition, 1).hp;
        const game::EntityId gid = g.id;
        {
            game::SystemContext ctx = sim.context();
            CHECK(game::walkTo(ctx, g, game::JobKind::Explore, 25 * w.width + 18));
        }
        const game::Fixed3 a = game::World::tileCenter(4, 20), b = game::World::tileCenter(18, 25);
        const double lx = b.x - a.x, ly = b.y - a.y, len = std::sqrt(lx * lx + ly * ly);
        double off = 0;
        bool arrived = false;
        // Its pilot gathers speed (0.35 of the way to the desired velocity a turn, 0x4D4760): the way
        // made in its first second is well short of a second at full speed later.
        std::vector<game::Fixed3> at;
        for (int i = 0; i < 30 * game::kTicksPerSecond && !arrived; ++i) {
            sim.tick();
            for (const game::Creature& c : w.creatures)
                if (c.id == gid) {
                    at.push_back(c.position);
                    off = std::max(off, std::abs((c.position.x - a.x) * ly - (c.position.y - a.y) * lx) / len);
                    arrived = c.position.x / game::kTile == 18 && c.position.y / game::kTile == 25;
                }
        }
        const auto way = [&](std::size_t from, std::size_t to) {
            return to < at.size() ? std::hypot(double(at[to].x - at[from].x), double(at[to].y - at[from].y)) : 0.0;
        };
        const double first = way(0, game::kTicksPerSecond), cruise = way(3 * game::kTicksPerSecond, 4 * game::kTicksPerSecond);
        std::printf("straight: a goblin walked 14 by 5 tiles at most %.0f units (%.2f tile) off the line, arrived %d; "
                    "its first second %.0f units, its fourth %.0f\n", off, off / game::kTile, int(arrived), first, cruise);
        CHECK(arrived && off < game::kTile / 4 && cruise > 0 && first < 0.8 * cruise);
    }
    return 0;
}

int checkRoomFurniturePath(Context& ctx) {
    [[maybe_unused]] auto& maps = ctx.maps;
    [[maybe_unused]] auto& defs = ctx.defs;
    [[maybe_unused]] auto& error = ctx.error;
    // Furniture never holds a creature (the pilot: a waypoint inside a piece
    // moves to its edge, 0x4D1BC0; one ahead is steered round, 0x4D33A0):
    // goblins sent again and again to random tiles of a furnished Library and
    // Training Room, furniture tiles too, keep arriving and never stand
    // against a piece for long.
    for (const char* roomName : {"Library", "Training Room", "Work Shop", "Temple", "Hatchery", "Torture Chamber", "Casino", "Graveyard"}) {
        data::LevelData level;
        game::World w;
        CHECK(level.load(maps, "Level1", error) && game::World::fromLevel(defs, level, w, error));
        w.heroParties.clear();
        w.scriptData = data::TriggerScript{};
        w.creatures.erase(std::remove_if(w.creatures.begin(), w.creatures.end(), [](const game::Creature& c) { return c.owner == 1; }),
                          w.creatures.end());
        game::Simulation sim(defs, w, 11);
        const data::Definition* roomTerrain = defs.terrain().findByName(roomName);
        CHECK(roomTerrain != nullptr);
        if (roomTerrain == nullptr) continue;
        const std::uint8_t terrain = roomTerrain->id;
        std::vector<std::int32_t> room;
        for (int y = 28; y <= 32; ++y)
            for (int x = 9; x <= 14; ++x) {
                w.tile(x, y).terrain = terrain;
                w.tile(x, y).owner = 3;
                room.push_back(y * w.width + x);
            }
        w.rebuildRooms(defs);
        std::vector<game::EntityId> ids;
        for (int k = 0; k < 8; ++k) ids.push_back(w.spawnCreature(defs.creatures().findByName("Goblin")->id, 3, 1, 9 + k % 6, 28 + k % 5).id);
        game::SystemContext ctx = sim.context();
        std::map<game::EntityId, std::pair<game::Fixed3, std::uint64_t>> still;  // where it last moved, and when
        int arrivals = 0, stuck = 0;
        std::uint32_t pick = 7;
        for (int i = 0; i < 90 * game::kTicksPerSecond; ++i) {
            for (game::Creature& c : w.creatures) {
                if (std::find(ids.begin(), ids.end(), c.id) == ids.end()) continue;
                c.job.nextWork = ~0ull;
                if (c.motion.activity == game::Activity::Walking) {
                    auto& [at, since] = still[c.id];
                    if (std::hypot(double(c.position.x - at.x), double(c.position.y - at.y)) > game::kTile / 8.0) at = c.position, since = w.tick;
                    else if (w.tick - since > 3 * game::kTicksPerSecond) { ++stuck; since = w.tick; }
                    continue;
                }
                if (c.job.kind == game::JobKind::Train) ++arrivals;
                pick = pick * 1103515245u + 12345u;
                if (game::walkTo(ctx, c, game::JobKind::Train, room[(pick >> 8) % room.size()])) {
                    still[c.id] = {c.position, w.tick};
                    c.job.nextWork = ~0ull;
                    c.job.tile = c.job.standTile = -1;  // a walk across, not to its own piece's work
                }
            }
            sim.tick();
        }
        std::printf("furniture: in a %s, goblins arrived %d times, stood stuck against furniture %d times\n", roomName, arrivals, stuck);
        // They turn to their way before walking (0x4B2AE0). 120, not the 140 of the tile-centre walk: the
        // pilot eases into each arrival (min(speed, distance / 2) a turn, 0x4D3C40), some 15% fewer walks.
        CHECK(arrivals > 120 && stuck == 0);
    }
    return 0;
}

int checkCreatureSeparation(Context& ctx) {
    [[maybe_unused]] auto& maps = ctx.maps;
    [[maybe_unused]] auto& defs = ctx.defs;
    [[maybe_unused]] auto& error = ctx.error;
    // Separation (the pilot's 0x4D2DF0): creatures dropped on one point make
    // room for each other instead of standing inside one another.
    {
        data::LevelData level;
        game::World w;
        CHECK(level.load(maps, "Level1", error) && game::World::fromLevel(defs, level, w, error));
        w.heroParties.clear();
        w.scriptData = data::TriggerScript{};
        game::Simulation sim(defs, w, 8);
        std::vector<game::EntityId> ids;
        for (int i = 0; i < 4; ++i) ids.push_back(w.spawnCreature(defs.creatures().findByName("Goblin")->id, 3, 1, 17, 28).id);
        for (int i = 0; i < 10; ++i) sim.tick();
        std::int64_t nearest = INT64_MAX;
        for (const game::Creature& a : w.creatures)
            for (const game::Creature& b : w.creatures)
                if (a.id < b.id && std::find(ids.begin(), ids.end(), a.id) != ids.end() && std::find(ids.begin(), ids.end(), b.id) != ids.end())
                    nearest = std::min<std::int64_t>(nearest, std::abs(a.position.x - b.position.x) + std::abs(a.position.y - b.position.y));
        std::printf("separation: four goblins on one point, the nearest two %lld units apart after half a second\n", static_cast<long long>(nearest));
        CHECK(nearest > game::kTile / 50);
    }
    return 0;
}

}  // namespace core_check
