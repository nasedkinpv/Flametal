#include "Checks.h"

namespace core_check {

int checkHandGold(Context& ctx) {
    [[maybe_unused]] auto& maps = ctx.maps;
    [[maybe_unused]] auto& defs = ctx.defs;
    [[maybe_unused]] auto& error = ctx.error;
    // Sacked (0x46EAB0 -> 0x4E8DA0 -> 0x459D50): a creature dropped on the centre of its keeper's own Portal
    // is gone at once; on the Portal's edge it stays; an Imp is never sacked.
    {
        data::LevelData level;
        game::World w;
        CHECK(level.load(maps, "Small", error) && game::World::fromLevel(defs, level, w, error));
        game::Simulation sim(defs, w, 4);
        sim.tick();
        const std::uint8_t portal = defs.terrain().findByName("Portal")->id;
        for (int y = 10; y <= 12; ++y)
            for (int x = 16; x <= 18; ++x) { w.tile(x, y).terrain = portal; w.tile(x, y).owner = 3; }
        w.rebuildRooms(defs);
        const std::uint16_t warlock = defs.creatures().findByName("Warlock")->id;
        const auto dropAt = [&](std::uint16_t def, int x, int y) {
            game::Creature& c = w.spawnCreature(def, 3, 1, 14, 16);
            const game::EntityId id = c.id;
            sim.tick();
            sim.submit({game::Command::Kind::PickUpCreature, 3, std::int32_t(id), 0});
            sim.tick();
            sim.submit({game::Command::Kind::Drop, 3, x, y});
            sim.tick();
            return std::any_of(w.creatures.begin(), w.creatures.end(), [&](const game::Creature& o) { return o.id == id; });
        };
        const bool centreStays = dropAt(warlock, 17, 11), edgeStays = dropAt(warlock, 16, 10),
                   impStays = dropAt(sim.balance().workerCreature, 17, 11);
        std::printf("sacking: on the portal's centre a Warlock stays %d, on its edge %d; an Imp on the centre %d\n", int(centreStays),
                    int(edgeStays), int(impStays));
        CHECK(!centreStays && edgeStays && impStays);
        // Let go 2 tiles up, it falls to the floor in about two turns (0x4C0EE0, state 0x4C).
        const game::Creature* edge = nullptr;
        for (const game::Creature& o : w.creatures) if (o.definition == warlock) edge = &o;
        CHECK(edge != nullptr && edge->position.z > game::kTile);
        int ticks = 0;
        for (; ticks < 2 * game::kTicksPerSecond && edge->position.z > 0; ++ticks) sim.tick();
        std::printf("hand: a creature let go falls to the floor in %d ticks\n", ticks);
        CHECK(edge->position.z == 0 && ticks >= 5 && ticks <= 15);
    }
    // A prisoner picked up (0x48E6A0: its jailer may) and set down outside a prison or torture chamber
    // is free (0x46EAB0 -> 0xFF -> 0x101): stunned, then an enemy at the health it had; set back in a
    // cell it stays a prisoner.
    {
        data::LevelData level;
        game::World w;
        CHECK(level.load(maps, "Small", error) && game::World::fromLevel(defs, level, w, error));
        game::Simulation sim(defs, w, 4);
        sim.tick();
        w.fogOfWar = false;  // the hand acts on explored tiles
        const std::uint8_t prison = defs.terrain().findByName("Prison")->id;
        for (int y = 10; y <= 12; ++y)
            for (int x = 16; x <= 18; ++x) { w.tile(x, y).terrain = prison; w.tile(x, y).owner = 3; }
        w.rebuildRooms(defs);
        const auto hold = [&](int x, int y) {
            game::Creature& k = w.spawnCreature(defs.creatures().findByName("Knight")->id, 1, 1, x, y);
            k.hero = true;
            k.captive.place = game::Creature::Captivity::Place::Prison;
            k.captive.jailer = 3;
            k.life.health = 500;
            return k.id;
        };
        const auto find = [&](game::EntityId id) -> game::Creature* {
            for (game::Creature& c : w.creatures) if (c.id == id) return &c;
            return nullptr;
        };
        const game::EntityId a = hold(17, 11);
        sim.submit({game::Command::Kind::PickUpCreature, 3, std::int32_t(a), 0});
        sim.tick();
        sim.submit({game::Command::Kind::Drop, 3, 10, 10});  // the heart's ring: another room
        sim.tick();
        game::Creature* fa = find(a);
        const bool freed = fa != nullptr && fa->captive.place == game::Creature::Captivity::Place::None && fa->stunned(w.tick);
        const game::EntityId b = hold(17, 11);
        sim.submit({game::Command::Kind::PickUpCreature, 3, std::int32_t(b), 0});
        sim.tick();
        sim.submit({game::Command::Kind::Drop, 3, 16, 10});  // back in the prison
        sim.tick();
        game::Creature* fb = find(b);
        const bool kept = fb != nullptr && fb->captive.place == game::Creature::Captivity::Place::Prison && fb->captive.jailer == 3;
        std::printf("prisoners in hand: dropped on the heart's ring free %d, back in the prison kept %d\n", int(freed), int(kept));
        CHECK(freed && kept);
    }
    // Stored gold in the hand: a heart tile's whole amount comes up as a
    // pile (0x4C0D49) and goes back into the stores when dropped there.
    {
        data::LevelData level;
        game::World w;
        CHECK(level.load(maps, "Level1", error) && game::World::fromLevel(defs, level, w, error));
        w.heroParties.clear();
        w.scriptData = data::TriggerScript{};
        game::Simulation sim(defs, w, 3);
        sim.addGold(3, 5000);
        int gx = -1, gy = -1;
        for (int t = 0; t < int(w.tiles.size()) && gx < 0; ++t) if (w.tiles[std::size_t(t)].gold > 0) gx = t % w.width, gy = t / w.width;
        CHECK(gx >= 0);
        const std::int32_t onTile = w.tile(gx, gy).gold;
        sim.submit({game::Command::Kind::PickUp, 3, gx, gy});
        sim.tick();
        CHECK(w.player(3)->heldObjects.size() == 1 && w.player(3)->heldObjects.back().gold == onTile &&
              w.tile(gx, gy).gold == 0 && w.player(3)->gold == 5000 - onTile);
        sim.submit({game::Command::Kind::Drop, 3, gx, gy});
        sim.tick();
        CHECK(w.player(3)->heldObjects.empty() && w.player(3)->gold == 5000);
    }
    return 0;
}

int checkSpecials(Context& ctx) {
    [[maybe_unused]] auto& maps = ctx.maps;
    [[maybe_unused]] auto& defs = ctx.defs;
    [[maybe_unused]] auto& error = ctx.error;
    // Specials and the hand on Small: Increase Level, Mana Boost and Increase
    // Gold act when clicked on keeper 3's ground; Kill Creatures waits for a
    // creature; a gold pile picked up and dropped on a creature pays it off.
    {
        data::LevelData level;
        data::GameDefinitions levelDefs;
        game::World w;
        CHECK(level.load(maps, "Small", error) && level.definitions(maps, defs, levelDefs, error) &&
              game::World::fromLevel(levelDefs, level, w, error));
        w.fogOfWar = false;
        game::Simulation sim(levelDefs, w, 6);
        const std::uint8_t path = levelDefs.terrain().findByName("Claimed Path")->id;
        for (int x = 15; x <= 30; ++x) { w.tile(x, 13).terrain = path; w.tile(x, 13).owner = 3; }
        w.rebuildRooms(levelDefs);
        const auto place = [&](std::uint16_t def, int x, std::int32_t gold = 0) {
            game::Object o;
            o.id = w.newId();
            o.definition = def;
            o.owner = game::kNeutralPlayer;
            o.position = game::World::tileCenter(x, 13);
            o.gold = gold;
            w.objects.push_back(o);
        };
        const game::EntityId demon = w.spawnCreature(levelDefs.creatures().findByName("Bile Demon")->id, 3, 1, 27, 13).id;
        const game::EntityId knight = w.spawnCreature(levelDefs.creatures().findByName("Knight")->id, 1, 1, 29, 13).id;
        sim.tick();
        const auto find = [&](game::EntityId id) -> game::Creature* {
            for (game::Creature& c : w.creatures) if (c.id == id) return &c;
            return nullptr;
        };
        const std::int64_t mana = w.player(3)->mana, gold = w.player(3)->gold;
        place(117, 16); place(122, 17); place(121, 18); place(127, 19); place(1, 20, 500);
        for (const int x : {16, 17, 18}) sim.submit({game::Command::Kind::PickUp, 3, x, 13});
        sim.tick();
        CHECK(find(demon) && find(demon)->level == 2 && w.player(3)->mana > mana && w.player(3)->gold > gold);
        sim.submit({game::Command::Kind::PickUp, 3, 19, 13});  // Kill Creatures: then the knight
        sim.tick();
        CHECK(w.player(3)->pendingSpecial != 0);
        if (game::Creature* k = find(knight)) {
            sim.submit({game::Command::Kind::PickUp, 3, k->position.x / game::kTile, k->position.y / game::kTile});
            sim.tick();
            sim.tick();
        }
        CHECK(find(knight) == nullptr || find(knight)->life.health < 1);
        if (game::Creature* d = find(demon)) d->life.owedPay = 400;
        sim.submit({game::Command::Kind::PickUp, 3, 20, 13});
        sim.tick();
        CHECK(w.player(3)->heldObjects.size() == 1);
        if (game::Creature* d = find(demon)) {
            sim.submit({game::Command::Kind::Drop, 3, d->position.x / game::kTile, d->position.y / game::kTile});
            sim.tick();
            CHECK(find(demon)->life.owedPay == 0 && find(demon)->goldCarried >= 250 && w.player(3)->heldObjects.empty());
        }
    }
    return 0;
}

int checkKeeperHand(Context& ctx) {
    [[maybe_unused]] auto& maps = ctx.maps;
    [[maybe_unused]] auto& defs = ctx.defs;
    [[maybe_unused]] auto& error = ctx.error;
    // Keeper hand: pick an imp up, drop it on own floor, slap it (slap damage
    // and the level's work-rate bonus); drops on enemy or solid ground fail.
    {
        data::LevelData level;
        game::World w;
        CHECK(level.load(maps, "Level1", error) && game::World::fromLevel(defs, level, w, error));
        w.scriptData = data::TriggerScript{};
        game::Simulation sim(defs, w, 6);
        sim.tick();
        const game::Creature imp = w.creatures.front();
        const int ix = imp.position.x / game::kTile, iy = imp.position.y / game::kTile;
        const std::size_t before = w.creatures.size();
        sim.submit({game::Command::Kind::PickUp, 3, ix, iy});
        sim.tick();
        CHECK(w.player(3)->hand.size() == 1 && w.creatures.size() == before - 1);
        sim.submit({game::Command::Kind::Drop, 3, 0, 0});  // impenetrable rock: refused
        sim.tick();
        CHECK(w.player(3)->hand.size() == 1);
        // The heart's inner 3x3 is neither walked nor dropped on (0x4DA150); its ring is.
        std::vector<std::int32_t> core;
        for (std::size_t t = 0; t < w.tiles.size(); ++t) if (w.tiles[t].heartCore) core.push_back(std::int32_t(t));
        CHECK(core.size() == 9);
        sim.submit({game::Command::Kind::Drop, 3, core[4] % w.width, core[4] / w.width});
        sim.tick();
        CHECK(w.player(3)->hand.size() == 1);
        {
            const game::TerrainRules rules(defs);
            game::Pathfinder pf(rules);
            std::vector<std::int32_t> path;  // across the heart, west ring to east ring: round the core
            const int cx = core[4] % w.width, cy = core[4] / w.width;
            CHECK(pf.find(w, cx - 2, cy, cx + 2, cy, 3, path));
            for (const std::int32_t t : path) CHECK(!w.tiles[t].heartCore);
            CHECK(!pf.find(w, cx - 2, cy, cx, cy, 3, path));
        }
        {
            // A worker goes down on ground nobody owns (0x450910): dry, no room. No other creature does,
            // and no worker on water or lava.
            const game::TerrainRules rules(defs);
            int dry = -1;
            std::uint8_t water = 0;
            for (std::size_t t = 0; t < w.tiles.size() && dry < 0; ++t) {
                const game::Tile& tl = w.tiles[t];
                const game::TerrainRule& r = rules[tl.terrain];
                if (tl.owner == game::kNeutralPlayer && !r.solid && !r.water() && !r.lava() && tl.roomIndex < 0) dry = int(t);
            }
            for (int id = 1; id < 256 && water == 0; ++id) if (rules[std::uint8_t(id)].known && rules[std::uint8_t(id)].water()) water = std::uint8_t(id);
            CHECK(dry >= 0 && water != 0);
            const bool fog = w.fogOfWar;
            w.fogOfWar = false;
            const std::uint8_t was = w.tiles[std::size_t(dry)].terrain;
            w.tiles[std::size_t(dry)].terrain = water;
            sim.submit({game::Command::Kind::Drop, 3, dry % w.width, dry / w.width});
            sim.tick();
            CHECK(w.player(3)->hand.size() == 1);  // not into water
            w.tiles[std::size_t(dry)].terrain = was;
            w.player(3)->hand.back().definition = defs.creatures().findByName("Goblin")->id;
            sim.submit({game::Command::Kind::Drop, 3, dry % w.width, dry / w.width});
            sim.tick();
            CHECK(w.player(3)->hand.size() == 1);  // not a goblin
            w.player(3)->hand.back().definition = imp.definition;
            sim.submit({game::Command::Kind::Drop, 3, dry % w.width, dry / w.width});
            sim.tick();
            CHECK(w.player(3)->hand.empty() && w.creatures.back().id == imp.id);
            std::printf("hand: a worker dropped on unowned ground at (%d,%d); water and a goblin refused\n", dry % w.width, dry / w.width);
            sim.submit({game::Command::Kind::PickUp, 3, dry % w.width, dry / w.width});
            sim.tick();
            // Another keeper's ground: refused, unless that keeper is an ally (0x450910 isAlly).
            w.tiles[std::size_t(dry)].owner = 4;
            sim.submit({game::Command::Kind::Drop, 3, dry % w.width, dry / w.width});
            sim.tick();
            CHECK(w.player(3)->hand.size() == 1);
            w.alliances.push_back({3, 4});
            sim.submit({game::Command::Kind::Drop, 3, dry % w.width, dry / w.width});
            sim.tick();
            CHECK(w.player(3)->hand.empty());
            w.alliances.pop_back();
            w.tiles[std::size_t(dry)].owner = 3;  // to take it back: only from its own ground
            sim.submit({game::Command::Kind::PickUp, 3, dry % w.width, dry / w.width});
            sim.tick();
            w.tiles[std::size_t(dry)].owner = game::kNeutralPlayer;
            w.fogOfWar = fog;
            CHECK(w.player(3)->hand.size() == 1);
        }
        sim.submit({game::Command::Kind::Drop, 3, 16, 28});  // the heart's ring
        sim.tick();
        CHECK(w.player(3)->hand.empty() && w.creatures.size() == before);
        const game::Creature& dropped = w.creatures.back();
        CHECK(dropped.id == imp.id && dropped.position.x / game::kTile == 16 && dropped.position.y / game::kTile == 28);
        const std::int32_t hp = dropped.life.health;
        sim.submit({game::Command::Kind::Slap, 3, 16, 28});
        sim.tick();
        const game::Creature& slapped = w.creatures.back();
        CHECK(slapped.life.health == hp - sim.stats(slapped.definition).slapDamage && slapped.life.workingFaster(w.tick));
        // Not stunned (dropped in a room, it looks about): half as fast again for 100 s (0x48B8A0, its speed
        // timer), and slapped again a second later that is not made longer.
        const game::EntityId slappedId = slapped.id;
        const auto imp2 = [&]() -> game::Creature& { for (game::Creature& c : w.creatures) if (c.id == slappedId) return c; return w.creatures.front(); };
        const std::uint64_t fast = imp2().effects.speedUntil;
        CHECK(imp2().speedPercent(w.tick) == 150 && fast >= w.tick + 99 * game::kTicksPerSecond);
        for (int i = 0; i < game::kTicksPerSecond; ++i) sim.tick();
        sim.submit({game::Command::Kind::Slap, 3, imp2().position.x / game::kTile, imp2().position.y / game::kTile});
        sim.tick();
        CHECK(imp2().effects.speedUntil == fast);
        {  // its own objects (0x49C2A0): a chicken dies, a boulder takes BOULDER_SLAP_DAMAGE
            w.creatures.erase(std::remove_if(w.creatures.begin(), w.creatures.end(), [&](const game::Creature& c) {
                return c.position.x / game::kTile == 15 && c.position.y / game::kTile == 27; }), w.creatures.end());
            game::Object hen;
            hen.id = w.newId(); hen.definition = sim.balance().chickenObject; hen.owner = 3;
            hen.position = game::World::tileCenter(15, 27);
            w.objects.push_back(hen);
            sim.submit({game::Command::Kind::Slap, 3, 15, 27});
            sim.tick();
            CHECK(std::none_of(w.objects.begin(), w.objects.end(), [&](const game::Object& o) { return o.id == hen.id; }));
            game::Object boulder;
            boulder.id = w.newId(); boulder.definition = defs.objects().findByName("Boulder")->id; boulder.owner = 3;
            boulder.position = game::World::tileCenter(15, 27);
            boulder.roll = {true, 0.0f, 0.0f, 0};
            w.objects.push_back(boulder);
            game::SystemContext sc = sim.context();
            CHECK(game::slap(sc, 3, 15, 27, 0));
            const auto b = std::find_if(w.objects.begin(), w.objects.end(), [&](const game::Object& o) { return o.id == boulder.id; });
            CHECK(b != w.objects.end() && b->roll.dealt == 400);
            w.objects.erase(b);
        }
    }
    return 0;
}

int checkHeroToolbox(Context& ctx) {
    [[maybe_unused]] auto& maps = ctx.maps;
    [[maybe_unused]] auto& defs = ctx.defs;
    [[maybe_unused]] auto& error = ctx.error;
    // My Pet Dungeon's Hero Toolbox (a Hero Lair of level-1 heroes with flags2 0x02):
    // the keeper's hand takes one out and back (0x48E6A0, 0x40D8F0); the Hero Level
    // Selector (object 130) clicked takes those in the lair up a level (0x514320); a
    // toolbox hero that dies comes back at its home tile (0x487CFA).
    {
        data::LevelData level;
        data::GameDefinitions levelDefs;
        game::World w;
        CHECK(level.load(maps, "mpd1", error) && level.definitions(maps, defs, levelDefs, error) &&
              game::World::fromLevel(levelDefs, level, w, error));
        w.script.petDungeon = true;
        game::Simulation sim(levelDefs, w, 21);
        sim.tick();  // their health set
        int toolbox = 0;
        game::Creature* knight = nullptr;
        for (game::Creature& c : w.creatures)
            if (c.toolbox) { ++toolbox; if (c.definition == levelDefs.creatures().findByName("Knight")->id) knight = &c; }
        CHECK(toolbox == 9 && knight != nullptr);
        const game::EntityId knightId = knight->id;
        const int kx = knight->position.x / game::kTile, ky = knight->position.y / game::kTile;
        sim.submit({game::Command::Kind::PickUp, 3, kx, ky});
        sim.tick();
        const bool taken = !w.player(3)->hand.empty() && w.player(3)->hand.back().id == knightId;
        sim.submit({game::Command::Kind::Drop, 3, kx, ky});  // back into the lair
        sim.tick();
        const bool back = w.player(3)->hand.empty();
        game::Object* selector = nullptr;
        for (game::Object& o : w.objects) if (o.definition == 130) selector = &o;
        CHECK(selector != nullptr);
        sim.submit({game::Command::Kind::ToggleRoomSwitch, 3, selector->position.x / game::kTile, selector->position.y / game::kTile});
        sim.tick();
        int levelTwo = 0;
        for (const game::Creature& c : w.creatures) levelTwo += c.toolbox && c.level == 2;
        for (game::Creature& c : w.creatures) if (c.id == knightId) { c.life.health = -1; c.life.unconsciousUntil = 0; }
        for (int i = 0; i < 2 * game::kTicksPerSecond; ++i) sim.tick();
        int knights = 0;
        for (const game::Creature& c : w.creatures)
            knights += c.toolbox && c.definition == levelDefs.creatures().findByName("Knight")->id && c.position.x / game::kTile == kx &&
                       c.position.y / game::kTile == ky;
        std::printf("hero toolbox: %d heroes; a knight taken %d and put back %d; the selector made %d level 2; a dead knight back %d\n",
                    toolbox, int(taken), int(back), levelTwo, knights);
        CHECK(taken && back && levelTwo == 9 && knights == 1);
        // Set down in the keeper's dungeon, a toolbox hero goes for it (objective 19).
        game::Creature* thief = nullptr;
        for (game::Creature& c : w.creatures) if (c.toolbox && c.definition == levelDefs.creatures().findByName("Guard")->id) thief = &c;
        CHECK(thief != nullptr);
        const game::EntityId thiefId = thief->id;
        sim.submit({game::Command::Kind::PickUp, 3, thief->position.x / game::kTile, thief->position.y / game::kTile});
        sim.tick();
        double hx = 0, hy = 0;
        for (int t = 0; t < int(w.tiles.size()); ++t) if (w.tiles[std::size_t(t)].heartCore && w.tiles[std::size_t(t)].owner == 3) { hx = t % w.width; hy = t / w.width; }
        int dropX = -1, dropY = -1;
        for (int r = 3; r < 8 && dropX < 0; ++r)
            for (int dy = -r; dy <= r && dropX < 0; ++dy)
                for (int dx = -r; dx <= r && dropX < 0; ++dx) {
                    const int x = int(hx) + dx, y = int(hy) + dy;
                    if (w.inside(x, y) && w.tile(x, y).owner == 3 && !sim.rules()[w.tile(x, y).terrain].solid && !w.tile(x, y).heartCore) { dropX = x; dropY = y; }
                }
        sim.submit({game::Command::Kind::Drop, 3, dropX, dropY});
        sim.tick();
        bool acted = false;
        for (int i = 0; i < 20 * game::kTicksPerSecond && !acted; ++i) {
            sim.tick();
            for (const game::Creature& c : w.creatures)
                acted |= c.id == thiefId && (c.inCombat() || c.motion.activity == game::Activity::Walking);
        }
        std::printf("hero toolbox: a guard set down by the heart %s\n", acted ? "goes for the keeper" : "stands");
        CHECK(acted);
    }
    return 0;
}

int checkCreaturePickup(Context& ctx) {
    [[maybe_unused]] auto& maps = ctx.maps;
    [[maybe_unused]] auto& defs = ctx.defs;
    [[maybe_unused]] auto& error = ctx.error;
    // The creature panel's pick-up (Text 2309): one of the keeper's creatures into its hand from
    // anywhere; an enemy's, or one already held, is refused.
    {
        data::LevelData level;
        game::World w;
        CHECK(level.load(maps, "Level3", error) && game::World::fromLevel(defs, level, w, error));
        game::Simulation sim(defs, w, 7);
        sim.tick();
        game::EntityId mine = 0, theirs = 0;
        for (const game::Creature& c : w.creatures) {
            if (c.owner == 3 && mine == 0) mine = c.id;
            if (c.owner != 3 && theirs == 0) theirs = c.id;
        }
        sim.submit({game::Command::Kind::PickUpCreature, 3, std::int32_t(mine), 0});
        sim.submit({game::Command::Kind::PickUpCreature, 3, std::int32_t(theirs), 0});
        sim.submit({game::Command::Kind::PickUpCreature, 3, std::int32_t(mine), 0});
        sim.tick();
        const game::Player& p = *w.player(3);
        std::printf("creature panel: picked up %zu (its own %d)\n", p.hand.size(), int(!p.hand.empty() && p.hand.front().id == mine));
        CHECK(mine != 0 && p.hand.size() == 1 && p.hand.front().id == mine);
    }
    return 0;
}

}  // namespace core_check
