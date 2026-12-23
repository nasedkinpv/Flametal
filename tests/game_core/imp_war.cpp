#include "Checks.h"

namespace core_check {

// Two keepers with only their imps, joined by one straight corridor of unclaimed floor (Small: hearts at
// 10..14 and 33..37 on both axes; the corridor along y = 12 from the first heart east to x = 35, then
// down x = 35 to the second). Nobody gives orders; the computers are off. Where their claims meet the
// imps fight (style 0, one tile of sight) and kill each other, and the winners take the floor back
// (AttackFloor) up to the other's heart - logged every 30 s.
int checkImpWar(Context& ctx) {
    auto& maps = ctx.maps;
    auto& defs = ctx.defs;
    auto& error = ctx.error;
    data::LevelData level;
    data::GameDefinitions levelDefs;
    game::World w;
    CHECK(level.load(maps, "Small", error) && level.definitions(maps, defs, levelDefs, error) &&
          game::World::fromLevel(levelDefs, level, w, error));
    w.fogOfWar = false;
    w.heroParties.clear();
    w.scriptData = data::TriggerScript{};
    for (game::Player& p : w.players) p.computer.on = false;
    game::Simulation sim(levelDefs, w, 21);
    const std::uint16_t imp = sim.balance().workerCreature;
    const std::uint8_t rock = levelDefs.terrain().findByName("Rock")->id, dirt = levelDefs.terrain().findByName("Dirt Path")->id;
    // Everything but the two hearts and the corridor: rock.
    std::vector<std::int32_t> corridor;
    for (int x = 15; x <= 35; ++x) corridor.push_back(12 * w.width + x);
    for (int y = 13; y <= 32; ++y) corridor.push_back(y * w.width + 35);
    for (int y = 0; y < w.height; ++y)
        for (int x = 0; x < w.width; ++x) {
            game::Tile& t = w.tile(x, y);
            const bool heart = t.roomIndex >= 0 && w.rooms[std::size_t(t.roomIndex)].definition == sim.balance().heartRoom;
            if (heart) continue;
            const std::int32_t i = y * w.width + x;
            const bool open = std::find(corridor.begin(), corridor.end(), i) != corridor.end();
            t.terrain = open ? dirt : rock;
            t.owner = open ? game::kNeutralPlayer : 0;
            t.health = sim.rules()[t.terrain].startingHealth;
            t.gold = 0;
        }
    w.objects.clear();
    w.creatures.clear();
    w.rebuildRooms(levelDefs);
    for (int k = 0; k < 4; ++k) {
        w.spawnCreature(imp, 3, 1, 15, 12);
        w.spawnCreature(imp, 4, 1, 35, 32);
    }
    const auto imps = [&](game::PlayerId p) {
        int n = 0;
        for (const game::Creature& c : w.creatures) n += c.owner == p && c.definition == imp && c.life.health > 0;
        return n;
    };
    std::vector<game::PlayerId> last(corridor.size(), game::kNeutralPlayer);  // the keeper it last belonged to
    int flips = 0, fightTicks = 0;
    std::printf("imp war: 4 imps a side, a %zu-tile corridor\n", corridor.size());
    for (int s = 0; s <= 600 * game::kTicksPerSecond; ++s) {
        sim.tick();
        bool fighting = false;
        for (const game::Creature& c : w.creatures) fighting |= c.definition == imp && c.inCombat();
        fightTicks += fighting;
        for (std::size_t i = 0; i < corridor.size(); ++i) {  // taken back: a keeper's tile claimed by the other (through neutral)
            const game::PlayerId now = w.tiles[std::size_t(corridor[i])].owner;
            if (now != 3 && now != 4) continue;
            if (last[i] != game::kNeutralPlayer && now != last[i]) ++flips;
            last[i] = now;
        }
        if (s % (30 * game::kTicksPerSecond) == 0) {
            int owned[2] = {};
            for (const std::int32_t t : corridor) owned[0] += w.tiles[std::size_t(t)].owner == 3, owned[1] += w.tiles[std::size_t(t)].owner == 4;
            std::printf("imp war: %3d s  imps %d / %d  corridor %2d / %2d / %2d neutral  taken back %d  fighting %.0f s\n",
                        s / game::kTicksPerSecond, imps(3), imps(4), owned[0], owned[1], int(corridor.size()) - owned[0] - owned[1], flips,
                        double(fightTicks) / game::kTicksPerSecond);
        }
    }
    int owned = 0;
    for (const std::int32_t t : corridor) owned += w.tiles[std::size_t(t)].owner == 3 || w.tiles[std::size_t(t)].owner == 4;
    CHECK(owned > 0);                                // they claimed the corridor between them
    CHECK(flips > 0 && imps(3) + imps(4) < 8 && fightTicks > 0);  // and met: fights, losses, floor taken back
    return 0;
}

}  // namespace core_check
