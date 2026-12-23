// Bank lookup and round-trip for dk2map.py. The writer never parses original game files.
#include "GameConfig.h"
#include "dk2_data/Level.h"
#include "dk2_game/ModDefinitions.h"
#include "dk2_game/ComputerKeeperPresets.h"
#include "dk2_game/NeedTrace.h"
#include "dk2_game/Rules.h"

#include <filesystem>
#include <algorithm>
#include <iostream>
#include <map>
#include <set>
#include <stdexcept>

int main(int argc, char** argv) try {
    const bool dump = argc >= 2 && std::string(argv[1]) == "dump";  // a level's tiles and things, to study a map
    const bool verify = (argc >= 2 && std::string(argv[1]) == "verify") || dump;
    const int first = dump ? 5 : verify ? 6 : 3;
    if (argc < first || (!verify && std::string(argv[1]) != "banks"))
        throw std::runtime_error("banks GAME [MOD_DIR...] | verify GAME MAP_DIR LEVEL TICKS [MOD_DIR...] | dump GAME MAP_DIR LEVEL");
    dk2::data::DataFiles files(argv[2]);
    dk2::game::GameOverrides overrides;
    std::string error;
    const bool routes = verify && std::string(argv[argc-1]) == "--routes";
    for (int i = first; i < argc - int(routes); ++i) {
        if (!std::filesystem::is_directory(argv[i])) throw std::runtime_error(std::string("missing mod: ") + argv[i]);
        files.addMod(argv[i]);
        const auto config = std::filesystem::path(argv[i]) / "game.toml";
        if (std::filesystem::exists(config) && !native_game::loadGameConfig(config.string(), overrides, error))
            throw std::runtime_error(error);
    }
    dk2::data::GameDefinitions defs;
    dk2::data::LevelData level;
    if (!defs.load(files, error)) throw std::runtime_error(error);
    if (verify) {
        if (!level.load(argv[3], argv[4], error)) throw std::runtime_error(error);
        dk2::data::GameDefinitions merged;
        if (!level.definitions(argv[3], defs, merged, error)) throw std::runtime_error(error);
        defs = std::move(merged);
    }
    if (!dk2::game::addNewDefinitions(defs, overrides, error)) throw std::runtime_error(error);
    if (!verify) {
        dk2::game::TerrainRules rules(defs);
        for (const auto& d : defs.terrain().all())
            std::cout << "tile\t" << d.id << '\t' << !d.origin.empty() << '\t' << rules[d.id].flags << '\t' << d.name << '\n';
        for (const auto& d : defs.creatures().all())
            if (d.origin.empty()) std::cout << "creature\t" << d.id << "\t0\t0\t" << d.name << '\n';
        for (const auto& d : defs.rooms().all())
            if (d.origin.empty()) std::cout << "room\t" << d.id << "\t0\t0\t" << d.name << '\n';
        return 0;
    }
    dk2::game::World world;
    if (!dk2::game::World::fromLevel(defs, level, world, error)) throw std::runtime_error(error);
    if (dump) {  // "W H", then a row a line of terrain:owner, then "c NAME OWNER X Y LEVEL" a creature
        std::cout << world.width << ' ' << world.height << '\n';
        for (int y = 0; y < world.height; ++y) {
            for (int x = 0; x < world.width; ++x) std::cout << (x ? " " : "") << int(world.tile(x, y).terrain) << ':' << int(world.tile(x, y).owner);
            std::cout << '\n';
        }
        for (const auto& c : world.creatures)
            std::cout << "c\t" << defs.creatures().find(c.definition)->name << '\t' << int(c.owner) << '\t' << c.position.x / dk2::game::kTile << '\t'
                      << c.position.y / dk2::game::kTile << '\t' << int(c.level) << '\n';
        for (const auto& d : defs.terrain().all()) std::cout << "t\t" << d.id << '\t' << d.name << '\n';
        return 0;
    }
    const int ticks = std::stoi(argv[5]);
    if (ticks < 0) throw std::runtime_error("negative ticks");
    std::cout << level.name << ": " << world.width << "x" << world.height << ", " << world.rooms.size()
              << " rooms, " << world.creatures.size() << " starting creatures\n";
    for (const auto& room : world.rooms) {
        const auto* d = defs.rooms().find(room.definition);
        if (!d->origin.empty() || d->name == "Dungeon Heart")
            std::cout << "keeper " << int(room.owner) << ": " << d->name << " (" << room.tiles.size()
                      << " tiles) at " << room.tiles.front() % world.width << "," << room.tiles.front() / world.width << '\n';
    }
    dk2::game::Simulation sim(defs, world, 1, overrides);
    sim.balance().everythingAvailable = world.skirmish = true;
    if (routes) {
        auto ctx = sim.context();
        for (const auto& c : level.creatures)
            if (!ctx.paths.walkable(world, c.x, c.y, c.player))
                throw std::runtime_error("blocked spawn at " + std::to_string(c.x) + "," + std::to_string(c.y));
        std::vector<std::int32_t> path;
        unsigned checked = 0;
        for (int x, y, u, v; std::cin >> x;) {
            if (!(std::cin >> y >> u >> v)) throw std::runtime_error("incomplete route");
            if (!ctx.paths.walkable(world, x, y, 3) ||
                !ctx.paths.find(world, x, y, u, v, 3, path, world.width * world.height, 0))
                throw std::runtime_error("no dry route: " + std::to_string(x) + "," + std::to_string(y) + " -> "
                                         + std::to_string(u) + "," + std::to_string(v));
            ++checked;
        }
        std::cout << "dry route segments: " << checked << '\n';
    }
    for (auto& p : world.players)
        if (p.computer.on)
            p.computer.settings = dk2::game::moddedPreset(dk2::game::AiLevel::Conqueror, p.computer.settings,
                                                          world.width, world.height, overrides.ai);
    std::map<std::string, std::set<dk2::game::EntityId>> visitors;
    dk2::game::NeedTrace trace;
    std::map<std::string, unsigned> starts, noRoute;
    for (int i = 0; i < ticks; ++i) {
        sim.tick(&trace);
        for (const auto& e : trace.entries) {
            const auto& rule = sim.balance().needs.at(e.rule);
            if (rule.act != dk2::game::NeedRule::Act::VisitRoom) continue;
            const auto c = std::find_if(world.creatures.begin(), world.creatures.end(), [&](const auto& v) { return v.id == e.creature; });
            if (c == world.creatures.end() || c->owner != dk2::game::kFirstKeeper) continue;
            if (e.outcome == dk2::game::NeedOutcome::Started) ++starts[rule.key];
            if (e.outcome == dk2::game::NeedOutcome::NoRoute) ++noRoute[rule.key];
        }
        for (const auto& c : world.creatures)
            if (c.owner == dk2::game::kFirstKeeper && c.job.kind == dk2::game::JobKind::Need && c.life.actionTicksLeft)
                visitors[sim.balance().needs.at(c.job.object).key].insert(c.id);
    }
    for (const auto& rule : sim.balance().needs)
        if (rule.act == dk2::game::NeedRule::Act::VisitRoom)
            std::cout << rule.key << " (keeper 3): visitors=" << visitors[rule.key].size()
                      << ", trips started=" << starts[rule.key] << ", no route=" << noRoute[rule.key] << '\n';
    std::cout << "simulation: " << world.tick << " ticks\n";
    return 0;
} catch (const std::exception& e) {
    std::cerr << "dk2map: " << e.what() << '\n';
    return 1;
}
