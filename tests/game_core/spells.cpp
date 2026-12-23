#include "Checks.h"

#include <set>

namespace core_check {

int checkMoveSpells(Context& ctx) {
    [[maybe_unused]] auto& maps = ctx.maps;
    [[maybe_unused]] auto& defs = ctx.defs;
    [[maybe_unused]] auto& error = ctx.error;
    // Move spells (0x4651a0): a creature with a ready teleport lands at once
    // on a walk over 2 tiles; one with a cast-while-moving spell sets off hasted.
    {
        data::LevelData level;
        game::World w;
        CHECK(level.load(maps, "Level1", error) && game::World::fromLevel(defs, level, w, error));
        w.scriptData = data::TriggerScript{};
        w.heroParties.clear();
        w.creatures.clear();
        game::Simulation sim(defs, w, 5);
        game::SystemContext ctx = sim.context();
        std::uint16_t teleporter = 0, hasty = 0;
        for (const data::Definition& d : defs.creatures().all())
            for (const auto& slot : sim.stats(d.id).spells) {
                const auto it = sim.balance().creatureSpells.find(std::uint8_t(slot.spell));
                if (slot.spell == 0 || it == sim.balance().creatureSpells.end()) continue;
                if ((it->second.flags & game::CreatureSpellRule::kTeleport) && !teleporter) teleporter = d.id;
                if ((it->second.flags & game::CreatureSpellRule::kSelfWhileMoving) && !hasty) hasty = d.id;
            }
        CHECK(teleporter != 0 && hasty != 0);
        const auto walkFar = [&](std::uint16_t def) -> game::Creature& {
            game::Creature c;
            c.id = w.newId();
            c.definition = def;
            c.owner = 3;
            c.level = 10;
            c.position = game::World::tileCenter(12, 28);
            c.previous = c.position;
            w.creatures.push_back(c);
            game::Creature& made = w.creatures.back();
            game::walkTo(ctx, made, game::JobKind::Explore, 28 * w.width + 16);
            return made;
        };
        const game::Creature& t = walkFar(teleporter);
        CHECK(t.position.x / game::kTile == 16 && t.position.y / game::kTile == 28);
        const game::Creature& h = walkFar(hasty);
        CHECK(h.speedPercent(w.tick) != 100);
        std::printf("move spells: %s teleported, %s hasted to %d%%\n", defs.creatures().find(teleporter)->name.c_str(),
                    defs.creatures().find(hasty)->name.c_str(), h.speedPercent(w.tick));
    }
    return 0;
}

int checkAreaSpells(Context& ctx) {
    [[maybe_unused]] auto& maps = ctx.maps;
    [[maybe_unused]] auto& defs = ctx.defs;
    [[maybe_unused]] auto& error = ctx.error;
    // More keeper spells (systems/Spells.cpp, Mana.cpp): Tremor wears down
    // keepers' walls around it; Inferno burns every creature in reach a turn
    // at a time; Summon Horny brings a level-10 Reaper, refused while one is
    // there; with mana short and too many imps they pop.
    {
        data::LevelData level;
        data::GameDefinitions levelDefs;
        game::World w;
        CHECK(level.load(maps, "Small", error) && level.definitions(maps, defs, levelDefs, error) &&
              game::World::fromLevel(levelDefs, level, w, error));
        w.fogOfWar = false;
        game::Simulation sim(levelDefs, w, 9);
        sim.balance().everythingAvailable = true;
        game::Player& p3 = *w.player(3);
        p3.mana = 200000;
        const auto wallHealth = [&] {
            std::int64_t h = 0;
            for (const game::Tile& t : w.tiles)
                if (t.owner == 3 && sim.rules()[t.terrain].solid && sim.rules()[t.terrain].owned) h += t.health;
            return h;
        };
        // Heal on a keeper's prisoner (one on its torture wheel): healed, as its own (0x48E6A0's list).
        {
            game::Creature& victim = w.spawnCreature(defs.creatures().findByName("Knight")->id, 1, 1, 10, 10);
            victim.captive.place = game::Creature::Captivity::Place::Torture;
            victim.captive.jailer = 3;
            const game::EntityId vid = victim.id;
            sim.tick();
            game::Creature* v = nullptr;
            for (game::Creature& c : w.creatures) if (c.id == vid) v = &c;
            v->life.health = sim.stats(v->definition, 1).hp / 4;
            v->captive.place = game::Creature::Captivity::Place::Torture;  // held (set again: off a wheel, the chamber lets it go)
            v->captive.jailer = 3;
            const std::int32_t before = v->life.health;
            sim.submit({game::Command::Kind::CastSpell, 3, v->position.x / game::kTile, v->position.y / game::kTile, game::spell::kHeal});
            sim.tick();
            for (game::Creature& c : w.creatures) if (c.id == vid) v = &c;
            std::printf("heal: a prisoner on the wheel %d -> %d\n", before, v->life.health);
            CHECK(v->life.health > before);
            w.creatures.erase(std::remove_if(w.creatures.begin(), w.creatures.end(), [&](const game::Creature& c) { return c.id == vid; }), w.creatures.end());
        }
        {
            // Cast on the creature under the hand (MapCastSpell): that one is healed, not the most hurt beside it.
            const std::uint16_t goblin = defs.creatures().findByName("Goblin")->id;
            int gx = 0, gy = 0;  // a tile of the keeper's own floor
            for (std::size_t t = 0; t < w.tiles.size(); ++t)
                if (w.tiles[t].owner == 3 && !w.tiles[t].heartCore && !sim.rules()[w.tiles[t].terrain].solid) { gx = int(t) % w.width; gy = int(t) / w.width; break; }
            const game::EntityId a = w.spawnCreature(goblin, 3, 1, gx, gy).id, b = w.spawnCreature(goblin, 3, 1, gx, gy).id;
            const auto get = [&](game::EntityId id) { for (game::Creature& c : w.creatures) if (c.id == id) return &c; return static_cast<game::Creature*>(nullptr); };
            const std::int32_t hp = sim.stats(goblin, 1).hp;
            sim.tick();  // their health is set on their first tick
            get(a)->life.health = hp / 2;
            get(b)->life.health = hp / 4;
            get(a)->position = get(b)->position;
            w.player(3)->spells[game::spell::kHeal].lastCast = 0;  // recharged
            sim.submit({game::Command::Kind::MapCastSpell, 3, std::int32_t(a), 0, game::spell::kHeal});
            sim.tick();
            std::printf("heal: the goblin under the hand %d -> %d, the more hurt one beside it %d -> %d\n", hp / 2, get(a)->life.health, hp / 4, get(b)->life.health);
            CHECK(get(a)->life.health > hp / 2 && get(b)->life.health <= hp / 4 + 2);
            w.creatures.erase(std::remove_if(w.creatures.begin(), w.creatures.end(), [&](const game::Creature& c) { return c.id == a || c.id == b; }), w.creatures.end());
        }
        const std::int64_t walls = wallHealth();
        sim.submit({game::Command::Kind::CastSpell, 3, 12, 12, game::spell::kTremor});
        for (int i = 0; i < 6 * game::kTicksPerSecond; ++i) sim.tick();
        CHECK(w.tremors.empty() && wallHealth() < walls);
        // Inferno on a Knight standing on keeper 3's land.
        int fx = -1, fy = -1;
        for (int y = 1; y < w.height && fx < 0; ++y)
            for (int x = 1; x < w.width && fx < 0; ++x)
                if (w.tile(x, y).owner == 3 && !sim.rules()[w.tile(x, y).terrain].solid) { fx = x; fy = y; }
        game::Creature& knight = w.spawnCreature(levelDefs.creatures().findByName("Knight")->id, 1, 1, fx, fy);
        const game::EntityId knightId = knight.id;
        sim.tick();
        std::int32_t before = 0, after = 0;
        for (const game::Creature& c : w.creatures) if (c.id == knightId) before = c.life.health;
        sim.submit({game::Command::Kind::CastSpell, 3, fx, fy, game::spell::kInferno});
        for (int i = 0; i < 2 * game::kTicksPerSecond; ++i) sim.tick();
        for (const game::Creature& c : w.creatures) if (c.id == knightId) after = c.life.health;
        CHECK(after < before);
        // Summon Horny, twice.
        p3.mana = 200000;
        sim.submit({game::Command::Kind::CastSpell, 3, fx, fy, game::spell::kSummonHorny});
        sim.tick();
        int reapers = 0, reaperLevel = 0;
        for (const game::Creature& c : w.creatures)
            if (c.owner == 3 && (sim.stats(c.definition).flags & 0x4000u)) { ++reapers; reaperLevel = c.level; }
        p3.spells[game::spell::kSummonHorny].lastCast = 0;
        sim.submit({game::Command::Kind::CastSpell, 3, fx, fy, game::spell::kSummonHorny});
        sim.tick();
        int reapers2 = 0;
        for (const game::Creature& c : w.creatures) reapers2 += c.owner == 3 && (sim.stats(c.definition).flags & 0x4000u);
        CHECK(reapers == 1 && reaperLevel == 10 && reapers2 == 1);
        // Low mana: 20 imps eat more than the heart gives; after five warnings one pops.
        for (game::Creature& c : w.creatures)  // the Reaper and the Knight go; the Inferno burns out
            if (c.id == knightId || (c.owner == 3 && (sim.stats(c.definition).flags & 0x4000u))) { c.life.health = 0; c.life.unconsciousUntil = 0; }
        for (int i = 0; i < 10 * game::kTicksPerSecond; ++i) sim.tick();
        CHECK(w.infernos.empty());
        for (int k = 0; k < 20; ++k) w.spawnCreature(sim.balance().workerCreature, 3, 1 + k % 3, fx, fy);
        p3.mana = 0;
        const auto imps = [&] { int n = 0; for (const game::Creature& c : w.creatures) n += c.owner == 3 && c.definition == sim.balance().workerCreature && c.life.health > 0; return n; };
        sim.tick();  // their health is set on their first tick
        const int impsBefore = imps();
        std::uint64_t popped = 0;
        for (int i = 0; i < 120 * game::kTicksPerSecond && !popped; ++i) {
            sim.tick();
            if (imps() < impsBefore) popped = w.tick;
        }
        CHECK(popped > 0 && p3.lowMana.popping);
        std::printf("spells: tremor walls %lld -> %lld, inferno %d -> %d, horny level %d, an imp popped at tick %llu\n",
                    static_cast<long long>(walls), static_cast<long long>(wallHealth()), before, after, reaperLevel,
                    static_cast<unsigned long long>(popped));
    }
    return 0;
}

int checkPossession(Context& ctx) {
    [[maybe_unused]] auto& maps = ctx.maps;
    [[maybe_unused]] auto& defs = ctx.defs;
    [[maybe_unused]] auto& error = ctx.error;
    // Possession: a Bile Demon of keeper 3 steered forward walks along its
    // heading on open ground, and strikes; leaving the body frees it.
    {
        data::LevelData level;
        data::GameDefinitions levelDefs;
        game::World w;
        CHECK(level.load(maps, "Small", error) && level.definitions(maps, defs, levelDefs, error) &&
              game::World::fromLevel(levelDefs, level, w, error));
        w.fogOfWar = false;
        game::Simulation sim(levelDefs, w, 3);
        sim.balance().everythingAvailable = true;
        const std::uint8_t path = levelDefs.terrain().findByName("Claimed Path")->id;
        for (int x = 15; x <= 30; ++x) { w.tile(x, 13).terrain = path; w.tile(x, 13).owner = 3; }
        w.rebuildRooms(levelDefs);
        w.player(3)->mana = 100000;
        const game::EntityId demon = w.spawnCreature(levelDefs.creatures().findByName("Bile Demon")->id, 3, 1, 18, 13).id;
        for (int i = 0; i < 2 * game::kTicksPerSecond; ++i) sim.tick();
        const auto body = [&]() -> game::Creature* {
            for (game::Creature& c : w.creatures) if (c.id == demon) return &c;
            return nullptr;
        };
        CHECK(body() != nullptr);
        if (game::Creature* c = body()) {
            sim.submit({game::Command::Kind::CastSpell, 3, c->position.x / game::kTile, c->position.y / game::kTile, game::spell::kPossession});
            sim.tick();
            CHECK(w.player(3)->possessing == demon && body()->possessed);
            const std::int32_t x0 = body()->position.x;
            for (int i = 0; i < game::kTicksPerSecond; ++i) {
                sim.submit({game::Command::Kind::SteerPossessed, 3, 1000, 0, 0});  // heading 0: +x
                sim.tick();
            }
            CHECK(body()->position.x > x0 + game::kTile / 4);  // a Bile Demon is slow: 0.4 tiles a second
            sim.submit({game::Command::Kind::EndPossession, 3});
            sim.tick();
            CHECK(w.player(3)->possessing == 0 && !body()->possessed);
        }
    }
    return 0;
}

int checkPossessedCast(Context& ctx) {
    [[maybe_unused]] auto& maps = ctx.maps;
    [[maybe_unused]] auto& defs = ctx.defs;
    [[maybe_unused]] auto& error = ctx.error;
    // A possessed creature casts its own spells at what is in front of it
    // (CastPossessed): a level 10 Warlock at a Dwarf two tiles east; the
    // spell then recharges.
    {
        data::LevelData level;
        game::World w;
        CHECK(level.load(maps, "Level1", error) && game::World::fromLevel(defs, level, w, error));
        w.heroParties.clear();
        w.scriptData = data::TriggerScript{};
        w.creatures.erase(std::remove_if(w.creatures.begin(), w.creatures.end(), [](const game::Creature& c) { return c.owner == 1; }),
                          w.creatures.end());
        game::Simulation sim(defs, w, 4);
        game::Creature& warlock = w.spawnCreature(5, 3, 10, 12, 26);
        const game::EntityId wid = warlock.id;
        warlock.motion.heading = 0.0f;  // east
        warlock.willFight = false;  // the keeper's hand alone casts (its own fight would take the fireball's slot first)
        game::Creature dwarf;
        dwarf.id = w.newId();
        dwarf.definition = 14;
        dwarf.owner = 1;
        dwarf.hero = true;
        dwarf.willFight = false;
        dwarf.position = dwarf.previous = game::World::tileCenter(14, 26);
        w.creatures.push_back(dwarf);
        const game::EntityId did = dwarf.id;
        sim.tick();
        const auto find = [&](game::EntityId id) -> game::Creature* {
            for (game::Creature& c : w.creatures) if (c.id == id) return &c;
            return nullptr;
        };
        const std::int32_t before = find(did)->life.health;
        int cast = -1;
        { auto ctx = sim.context(); for (int slot = 0; slot < 3 && cast < 0; ++slot) if (game::possessedCast(ctx, *find(wid), slot)) cast = slot; }
        CHECK(cast >= 0);
        { auto ctx = sim.context(); CHECK(!game::possessedCast(ctx, *find(wid), cast)); }  // recharging
        bool hurt = false;
        for (int i = 0; i < 3 * game::kTicksPerSecond && !hurt; ++i) { sim.tick(); hurt = find(did) == nullptr || find(did)->life.health < before; }
        CHECK(hurt);
        // With nobody in front, a flying spell goes the way the creature faces (NATIVE POLICY).
        if (game::Creature* d = find(did)) { d->life.health = 0; d->life.unconsciousUntil = 0; }
        for (int i = 0; i < 30 * game::kTicksPerSecond; ++i) sim.tick();  // the dwarf gone, the spell recharged, its shot spent
        CHECK(find(did) == nullptr || find(did)->life.health <= 0);
        find(wid)->motion.heading = 3.14159265f;  // west
        const std::size_t shots = w.shots.size();
        { auto ctx = sim.context(); CHECK(game::possessedCast(ctx, *find(wid), cast)); }
        CHECK(w.shots.size() == shots + 1 && w.shots.back().dx < 0 && std::abs(w.shots.back().dy) <= 1 && w.shots.back().target == 0);
    }
    return 0;
}

int checkHornedReaper(Context& ctx) {
    [[maybe_unused]] auto& maps = ctx.maps;
    [[maybe_unused]] auto& defs = ctx.defs;
    [[maybe_unused]] auto& error = ctx.error;
    // The Horned Reaper (ReaperState.cpp): takes no harm; a slap sends it away (0x48B8A0); with nobody
    // to fight it leaves (0x4748E0); leaving, it is gone after 8 s without a body.
    {
        data::LevelData level;
        game::World w;
        CHECK(level.load(maps, "Level3", error) && game::World::fromLevel(defs, level, w, error));
        w.heroParties.clear();
        w.scriptData = data::TriggerScript{};
        w.creatures.erase(std::remove_if(w.creatures.begin(), w.creatures.end(), [](const game::Creature& c) { return c.owner == 1; }), w.creatures.end());
        game::Simulation sim(defs, w, 19);
        std::uint16_t reaper = 0;
        for (const data::Definition& d : defs.creatures().all())
            if (sim.stats(d.id, 1).flags & 0x4000u) reaper = d.id;
        game::Creature& h = w.spawnCreature(reaper, 3, 10, 22, 12);
        const game::EntityId hid = h.id;
        sim.tick();
        game::Creature* horny = nullptr;
        for (game::Creature& c : w.creatures) if (c.id == hid) horny = &c;
        const std::int32_t before = horny->life.health;
        { game::SystemContext ctx = sim.context(); game::hurtCreature(ctx, *horny, 5000, 4); }
        const bool unharmed = horny->life.health == before;
        sim.submit({game::Command::Kind::Slap, 3, horny->position.x / game::kTile, horny->position.y / game::kTile});
        sim.tick();
        bool leaving = false;
        for (const game::Creature& c : w.creatures) if (c.id == hid) leaving = c.departingSince != 0;
        for (int i = 0; i < 9 * game::kTicksPerSecond; ++i) sim.tick();
        const bool gone = std::none_of(w.creatures.begin(), w.creatures.end(), [&](const game::Creature& c) { return c.id == hid; });
        // Summoned where there is nobody to fight, it soon leaves of itself.
        game::Creature& h2 = w.spawnCreature(reaper, 3, 10, 22, 12);
        const game::EntityId h2id = h2.id;
        bool leftAlone = false;
        for (int i = 0; i < 20 * game::kTicksPerSecond && !leftAlone; ++i) {
            sim.tick();
            for (const game::Creature& c : w.creatures) leftAlone |= c.id == h2id && c.departingSince != 0;
        }
        std::printf("horny: unharmed %d, slapped away %d, gone %d, left with nobody to fight %d\n", int(unharmed), int(leaving), int(gone), int(leftAlone));
        CHECK(unharmed && leaving && gone && leftAlone);
    }
    return 0;
}

int checkShotAreas(Context& ctx) {
    [[maybe_unused]] auto& maps = ctx.maps;
    [[maybe_unused]] auto& defs = ctx.defs;
    [[maybe_unused]] auto& error = ctx.error;
    // Shots (0x4AB180): an area strikes every turn it lives - a gas trap's cloud (58, 5
    // turns) - an instant hail (37) becomes a Hail Storm (17) on its target, a Firebomb
    // (16) striking a creature leaves its explosion (34) there.
    {
        data::LevelData level;
        game::World w;
        CHECK(level.load(maps, "Level3", error) && game::World::fromLevel(defs, level, w, error));
        w.heroParties.clear();
        w.scriptData = data::TriggerScript{};
        game::Simulation sim(defs, w, 14);
        const std::uint8_t path = defs.terrain().findByName("Claimed Path")->id;
        for (int y = 3; y < 9; ++y)
            for (int x = 3; x < 12; ++x) { w.tile(x, y).terrain = path; w.tile(x, y).owner = 3; }
        game::Creature& g = w.spawnCreature(defs.creatures().findByName("Goblin")->id, 3, 1, 5, 5);
        const game::EntityId gid = g.id;
        const auto health = [&] { for (const game::Creature& c : w.creatures) if (c.id == gid) return c.life.health; return -1; };
        sim.tick();  // its health set
        const auto& shots = sim.balance().shots;
        {
            game::SystemContext ctx = sim.context();
            game::spawnShot(ctx, shots.at(58), 50, 2, 4, 0, game::World::tileCenter(5, 5));
        }
        const std::int32_t before = health();
        for (int i = 0; i < 40; ++i) sim.tick();
        const std::int32_t gas = before - health();
        // An instant hail on the goblin: a storm that stands on it.
        game::Creature& caster = w.spawnCreature(defs.creatures().findByName("Warlock")->id, 4, 1, 9, 5);
        const game::EntityId casterId = caster.id;
        {
            game::SystemContext ctx = sim.context();
            game::Creature* tgt = nullptr;
            for (game::Creature& c : w.creatures) if (c.id == gid) tgt = &c;
            game::Creature* cst = nullptr;
            for (game::Creature& c : w.creatures) if (c.id == casterId) cst = &c;
            game::launchShot(ctx, shots.at(37), 25, 3, *cst, *tgt, 6 * game::kTile);
        }
        bool storm = false;
        for (const game::World::Shot& sh : w.shots)
            for (const game::Creature& c : w.creatures)
                storm |= sh.shot == 17 && c.id == gid && sh.at.x == c.position.x && sh.at.y == c.position.y;
        // A Firebomb flying at the goblin: on striking it, its explosion.
        w.shots.clear();
        {
            game::SystemContext ctx = sim.context();
            game::Creature* tgt = nullptr;
            for (game::Creature& c : w.creatures) if (c.id == gid) tgt = &c;
            game::launchShotFrom(ctx, shots.at(16), 250, 3, 4, 0, game::World::tileCenter(10, 5), *tgt, 6 * game::kTile);
        }
        bool exploded = false;
        for (int i = 0; i < 4 * game::kTicksPerSecond && !exploded; ++i) {
            sim.tick();
            for (const game::World::Shot& sh : w.shots) exploded |= sh.shot == 34;
        }
        // A cyclone (41) holds and spins those about it each turn (0x4AE990).
        w.shots.clear();
        game::Creature& spun = w.spawnCreature(defs.creatures().findByName("Goblin")->id, 3, 1, 7, 7);
        spun.life.health = 500;
        const game::EntityId spunId = spun.id;
        const float headingBefore = spun.motion.heading;
        const game::Fixed3 gat = spun.position;
        {
            game::SystemContext ctx = sim.context();
            game::spawnShot(ctx, shots.at(41), 2, 0, 4, 0, gat);
        }
        sim.tick();
        bool caught = false;
        for (const game::Creature& c : w.creatures) if (c.id == spunId) caught = c.stunned(w.tick) && c.motion.heading != headingBefore;
        std::printf("shots: a gas cloud took %d over 5 turns, an instant hail left a storm %d, a firebomb exploded %d, a cyclone caught %d\n",
                    gas, int(storm), int(exploded), int(caught));
        CHECK(caught);
        CHECK(gas > 50 && storm && exploded);  // more than one strike's 50 at most
    }
    return 0;
}

int checkManaSpells(Context& ctx) {
    [[maybe_unused]] auto& maps = ctx.maps;
    [[maybe_unused]] auto& defs = ctx.defs;
    [[maybe_unused]] auto& error = ctx.error;
    // Mana and keeper spells (Mana.cpp, Spells.cpp, from DKII-DX.exe): income
    // is the heart's 30 + owned tiles' manaGain - 7 per imp a second; casts
    // check mana, ground and target, and take the cost.
    {
        data::LevelData level;
        game::World w;
        CHECK(level.load(maps, "Level1", error) && game::World::fromLevel(defs, level, w, error));
        game::Simulation sim(defs, w, 9);
        sim.balance().everythingAvailable = true;
        const game::Balance& bal = sim.balance();
        const auto count = [&](std::uint16_t def, game::PlayerId owner) {
            return std::count_if(w.creatures.begin(), w.creatures.end(),
                                 [&](const game::Creature& c) { return c.definition == def && c.owner == owner; });
        };
        std::int64_t tileMana = 0;
        for (const game::Tile& t : w.tiles) if (t.owner == 3) tileMana += sim.rules()[t.terrain].manaGain;
        const std::int64_t imps = count(bal.workerCreature, 3);
        for (int i = 0; i < 10 * game::kTicksPerSecond; ++i) sim.tick();
        CHECK(w.player(3)->mana == 10 * (bal.heartManaPerSecond + tileMana - 7 * imps));

        w.player(3)->mana = 100000;
        // An own walkable tile next to the heart for land spells.
        int ox = -1, oy = -1;
        for (int y = 0; y < w.height && ox < 0; ++y)
            for (int x = 0; x < w.width && ox < 0; ++x)
                if (w.tile(x, y).owner == 3 && w.tile(x, y).roomIndex < 0 && !sim.rules()[w.tile(x, y).terrain].solid) { ox = x; oy = y; }
        CHECK(ox >= 0);
        const auto cast = [&](std::uint8_t spellId, int x, int y) {
            sim.submit({game::Command::Kind::CastSpell, 3, x, y, spellId});
            sim.tick();
        };
        cast(game::spell::kCreateImp, ox, oy);
        // 1500 taken; the cast's tick may also bring a second's income.
        CHECK(count(bal.workerCreature, 3) == imps + 1 && w.player(3)->mana >= 100000 - 1500 &&
              w.player(3)->mana <= 100000 - 1500 + 100);

        game::Creature& goblin = w.spawnCreature(7, 3, 1, ox, oy);
        const game::EntityId goblinId = goblin.id;
        const auto byId = [&](game::EntityId id) -> game::Creature* {
            for (game::Creature& c : w.creatures) if (c.id == id) return &c;
            return nullptr;
        };
        sim.tick();
        byId(goblinId)->life.health = 100;
        cast(game::spell::kHeal, ox, oy);
        CHECK(byId(goblinId)->life.health == sim.stats(7).hp);  // 16000 heals it fully

        cast(game::spell::kChicken, ox, oy);  // any creature: the goblin or an imp here
        bool chickened = false;
        for (const game::Creature& c : w.creatures) chickened |= c.chickened(w.tick);
        CHECK(chickened);

        // Call To Arms two tiles away: the goblin (a chicken for 60 s first) gathers.
        int bx = -1, by = -1;
        for (int y = 0; y < w.height && bx < 0; ++y)
            for (int x = 0; x < w.width && bx < 0; ++x)
                if ((std::abs(x - ox) + std::abs(y - oy)) >= 3 && w.tile(x, y).owner == 3 && !sim.rules()[w.tile(x, y).terrain].solid) { bx = x; by = y; }
        cast(game::spell::kCallToArms, bx, by);
        CHECK(w.player(3)->callToArmsTile == by * w.width + bx);
        bool gathered = false;
        for (int i = 0; i < 120 * game::kTicksPerSecond && !gathered; ++i) {
            sim.tick();
            const game::Creature* g = byId(goblinId);
            gathered = g && std::abs(g->position.x / game::kTile - bx) + std::abs(g->position.y / game::kTile - by) <= 1;
        }
        CHECK(gathered);
        // There it mills about (state 0xC0, 0x455F30): open tiles beside it within 2 of the banner, one of
        // nine points in each; and, held by the banner (0x45A6D0), it takes up no fight farther than
        // CALL_TO_ARMS_FIGHT_DISTANCE_TILES from it - none at all with that 0 - until the banner is down.
        std::set<std::int32_t> visited;
        bool near = true;
        for (int i = 0; i < 20 * game::kTicksPerSecond || byId(goblinId)->chickened(w.tick); ++i) {
            sim.tick();
            const game::Creature* g = byId(goblinId);
            const int gx = g->position.x / game::kTile, gy = g->position.y / game::kTile;
            if (g->motion.activity != game::Activity::Walking) visited.insert(gy * w.width + gx);
            near = near && std::max(std::abs(gx - bx), std::abs(gy - by)) <= 2;
        }
        sim.balance().callToArmsFightTiles = 0;
        game::Creature& foe = w.spawnCreature(defs.creatures().findByName("Knight")->id, game::kGoodPlayer, 1,
                                              byId(goblinId)->position.x / game::kTile, byId(goblinId)->position.y / game::kTile);
        foe.willFight = false;
        const game::EntityId foeId = foe.id;
        bool foughtHeld = false;
        for (int i = 0; i < 3 * game::kTicksPerSecond; ++i) {
            sim.tick();
            foughtHeld |= byId(goblinId)->job.kind == game::JobKind::Fight;
        }
        sim.submit({game::Command::Kind::CancelCallToArms, 3, 0, 0});
        sim.tick();
        CHECK(w.player(3)->callToArmsTile < 0 && byId(goblinId)->job.kind != game::JobKind::CallToArms);
        bool foughtFree = false;
        for (int i = 0; i < 3 * game::kTicksPerSecond && !foughtFree; ++i) {
            sim.tick();
            foughtFree = byId(goblinId)->job.kind == game::JobKind::Fight;
        }
        std::printf("call to arms: gathered, milled over %zu tiles within 2 of the banner (%s); fights held %d, after it %d\n",
                    visited.size(), near ? "all" : "not all", int(foughtHeld), int(foughtFree));
        CHECK(near && visited.size() >= 2 && !foughtHeld && foughtFree);
        w.creatures.erase(std::remove_if(w.creatures.begin(), w.creatures.end(), [&](const game::Creature& c) { return c.id == foeId; }), w.creatures.end());
        sim.balance().callToArmsFightTiles = 5;

        // Thunderbolt on a hero standing on the keeper's land.
        game::Creature& knight = w.spawnCreature(defs.creatures().findByName("Knight")->id, game::kGoodPlayer, 1, ox, oy);
        const game::EntityId knightId = knight.id;
        sim.tick();
        const std::int32_t before = byId(knightId)->life.health;
        cast(game::spell::kThunderbolt, ox, oy);
        CHECK(byId(knightId) == nullptr || byId(knightId)->life.health <= before - 150);
        // The knight goes: left there, the gold waits on its fight with the imps, won or lost by a step.
        w.creatures.erase(std::remove_if(w.creatures.begin(), w.creatures.end(), [&](const game::Creature& c) { return c.id == knightId; }),
                          w.creatures.end());

        // Create Gold: the imps bank the pile.
        const std::int64_t goldBefore = w.player(3)->gold;
        cast(game::spell::kCreateGold, ox, oy);
        for (int i = 0; i < 90 * game::kTicksPerSecond && w.player(3)->gold < goldBefore + 1000; ++i) sim.tick();
        CHECK(w.player(3)->gold >= goldBefore + 1000);
        std::printf("spells: mana %lld after the casts, gold pile banked by tick %llu\n",
                    static_cast<long long>(w.player(3)->mana), static_cast<unsigned long long>(w.tick));
    }
    return 0;
}

}  // namespace core_check
