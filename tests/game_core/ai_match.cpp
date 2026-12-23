// Computer against computer on any level, with a report of how each keeper's
// dungeon developed: rooms, who came through its portals (and, for the pool
// types that never came, which attraction failed), the levels its creatures
// reached and the time they spent at each kind of work.
//
//   game_ai_match <game dir> [--level Small] [--minutes 45] [--seed 1] [--peace]
//                 [--players 3,4] [--teams 3+4,5+6] [--game-config game.toml]...
//                 [--game-config-for <keeper> game.toml]...  (that keeper's [ai*] keys only)
//                 [--trace-needs <creature id|all>]  (due needs, only when actually evaluated)
//                 [--trace-workers <creature id|all>]  (imps: the job chosen and why, slots taken, orders lost)
//                 [--crowd N]  (N more creatures, split among the keepers, at their imps: the simulation's
//                               cost at scale - "TICKS avg/worst ms" at the end; architecture-todo 1)
//                 [--host PORT | --join HOST:PORT]  (the same match on two machines in lockstep, dk2_net/Lockstep.h:
//                  both are given the same level, seed and options; each also gives orders of its own for one keeper
//                  - tags, rooms, slaps, pick-ups, by dice of its own - and they travel as commands; every tick's state
//                  hash is compared. [--net-delay TICKS] (4), [--net-hash-every TICKS] (1), [--net-realtime]: 20 ticks
//                  a second, else as fast as both go. Ends "NET ... desync none" or at the tick the states differed.)
//                 [--hash-every S]  (every S game seconds "HASH <tick> <fnv-1a 64 of the save snapshot>": the
//                                    same lines on every device, or the simulation is not deterministic there)
// The last line, AI_MATCH {json}, sums it up for tools/native/ai_tournament.py:
// the winner, and per keeper its status, first attack and a sample a minute
// of gold, creatures and owned tiles.
// --peace: nobody attacks (to watch a whole development); otherwise the
// match stops when one keeper is left (skirmish rules).
#include "dk2_data/Level.h"
#include "dk2_game/ComputerKeeperPresets.h"
#include "dk2_net/Lockstep.h"
#include "dk2_game/NeedTrace.h"
#include "dk2_game/WorkerTrace.h"
#include "dk2_game/Simulation.h"
#include "DungeonLog.h"
#include "GameConfig.h"
#include "dk2_game/World.h"

#include <algorithm>
#include <charconv>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <map>
#include <memory>
#include <random>
#include <thread>
#include <set>
#include <sstream>
#include <string>
#include <vector>

using namespace dk2;

namespace {
using native_game::angerName;
using native_game::holdName;
using native_game::jobName;
using native_game::taskName;

const char* workerEvent(game::WorkerEvent e) {
    using E = game::WorkerEvent;
    switch (e) {
    case E::Chose: return "chose";
    case E::NoRoute: return "no route to";
    case E::TookSlot: return "took the spot of";
    case E::LostSlot: return "lost its spot to";
    case E::OrderGone: return "order gone";
    case E::OffStand: return "off its stand, dropped";
    case E::Throttled: return "searches spent this turn";
    case E::NoWork: return "no work";
    }
    return "?";
}

const char* workerJob(game::JobKind k) {
    using K = game::JobKind;
    switch (k) {
    case K::Dig: return "dig"; case K::Claim: return "claim"; case K::Deposit: return "deposit";
    case K::ConvertRoom: return "convert room"; case K::Reinforce: return "reinforce"; case K::RepairWall: return "repair";
    case K::AttackFloor: return "attack floor"; case K::CollectGold: return "gold pile";
    case K::FetchCrate: return "crate"; case K::FetchCaptive: return "captive"; case K::FetchBody: return "body";
    case K::FetchObject: return "loose object";
    default: return jobName(k);
    }
}

const char* needOutcome(game::NeedOutcome outcome) {
    using O = game::NeedOutcome;
    switch (outcome) {
    case O::NotDue: return "not due";
    case O::CannotInterrupt: return "job protected";
    case O::RetryLater: return "retry pending";
    case O::CannotStart: return "could not start";
    case O::NoRoomTile: return "no free room tile";
    case O::NoRoute: return "no route to room tile";
    case O::Started: return "started";
    }
    return "?";
}

std::string name(const data::GameDefinitions& defs, data::DefinitionKind kind, std::uint32_t id) {
    const data::Definition* d = defs.bank(kind).find(static_cast<std::uint16_t>(id));
    return d ? d->name : "#" + std::to_string(id);
}

}  // namespace

int main(int argc, char** argv) {
    if (argc < 2) { std::fprintf(stderr, "usage: %s <game dir> [--level L] [--minutes M] [--seed S] [--peace] [--players 3,4] [--trace-needs ID|all] [--trace-workers ID|all]\n", argv[0]); return 2; }
    std::string levelName = "Small";
    int minutes = 45;
    std::uint64_t seed = 1;
    bool peace = false, site = false, ascii = false;
    std::set<int> players;
    std::vector<std::vector<int>> teams;
    int trace = 0;
    game::NeedTrace needTrace;
    bool traceNeeds = false;
    game::WorkerTrace workerTrace;
    bool traceWorkers = false;
    bool jobs = false;
    int aiLevel = int(game::AiLevel::Conqueror);
    std::vector<std::string> configs, modDirs;
    std::vector<std::pair<game::PlayerId, std::string>> sideConfigs;  // a keeper's own AI keys
    std::uint64_t hashEvery = 0;  // ticks between state hashes (--hash-every)
    int crowd = 0;                // extra creatures (--crowd)
    int imps = 0;                 // extra workers (--imps): the keepers' own, spread over their dungeons as the crowd is
    int hostPort = 0, netDelay = 4, netHashEvery = 1;
    std::string joinAddress;
    bool netRealtime = false;
    long long netFault = -1;      // --net-fault TICK: this side's state is spoilt there, to see the desync caught
    for (int i = 2; i < argc; ++i) {
        const std::string a = argv[i];
        const bool more = i + 1 < argc;
        if (a == "--level" && more) levelName = argv[++i];
        else if (a == "--minutes" && more) minutes = std::atoi(argv[++i]);
        else if (a == "--seed" && more) seed = std::strtoull(argv[++i], nullptr, 10);
        else if (a == "--peace") peace = true;
        else if (a == "--crowd" && more) crowd = std::max(0, std::atoi(argv[++i]));
        else if (a == "--imps" && more) imps = std::max(0, std::atoi(argv[++i]));
        else if (a == "--host" && more) hostPort = std::atoi(argv[++i]);
        else if (a == "--join" && more) joinAddress = argv[++i];
        else if (a == "--net-delay" && more) netDelay = std::atoi(argv[++i]);
        else if (a == "--net-hash-every" && more) netHashEvery = std::max(1, std::atoi(argv[++i]));
        else if (a == "--net-realtime") netRealtime = true;
        else if (a == "--net-fault" && more) netFault = std::atoll(argv[++i]);
        else if (a == "--hash-every" && more) hashEvery = std::uint64_t(std::max(1, std::atoi(argv[++i]))) * game::kTicksPerSecond;
        else if (a == "--trace-needs" && more) {
            const std::string_view value = argv[++i];
            needTrace.watch = 0;
            if (value != "all") {
                const char* end = value.data() + value.size();
                const auto [ptr, ec] = std::from_chars(value.data(), end, needTrace.watch);
                if (ec != std::errc{} || ptr != end || !needTrace.watch) {
                    std::fprintf(stderr, "--trace-needs expects a positive creature id or all\n");
                    return 2;
                }
            }
            traceNeeds = true;
        }
        else if (a == "--trace-workers" && more) {
            const std::string_view value = argv[++i];
            if (value != "all") {
                const char* end = value.data() + value.size();
                const auto [ptr, ec] = std::from_chars(value.data(), end, workerTrace.watch);
                if (ec != std::errc{} || ptr != end || !workerTrace.watch) {
                    std::fprintf(stderr, "--trace-workers expects a positive creature id or all\n");
                    return 2;
                }
            }
            traceWorkers = true;
        }
        else if (a == "--game-config" && more) configs.push_back(argv[++i]);
        else if (a == "--mod" && more) modDirs.push_back(argv[++i]);  // a mod's folder: its files over the game's, its game.toml, its maps
        else if (a == "--game-config-for" && i + 2 < argc) {  // one keeper's AI only: --game-config-for 4 candidate.toml
            sideConfigs.push_back({game::PlayerId(std::atoi(argv[i + 1])), argv[i + 2]});
            i += 2;
        }
        else if (a == "--map") ascii = true;  // the map at the end: # rock, X impenetrable, G gold, ~ liquid, digits owners' floor, letters rooms
        else if (a == "--site") site = true;
        else if (a == "--jobs") jobs = true;
        else if (a == "--ai-level" && more) aiLevel = std::atoi(argv[++i]);  // skirmish difficulty 0 Master .. 8 Paranoid, -1 the level's own  // each pool type's happy jobs and work rates
        else if (a == "--trace" && more) trace = std::atoi(argv[++i]);  // a keeper's AI state every minute  // print each keeper's room site: terrain/owner, * tagged
        else if (a == "--teams" && more) {  // allies: "3+4,5+6"
            std::stringstream ss(argv[++i]);
            std::string team;
            while (std::getline(ss, team, ',')) {
                std::vector<int> ids;
                std::stringstream ts(team);
                std::string id;
                while (std::getline(ts, id, '+')) ids.push_back(std::atoi(id.c_str()));
                teams.push_back(ids);
            }
        }
        else if (a == "--players" && more) {
            std::stringstream ss(argv[++i]);
            for (std::string p; std::getline(ss, p, ',');) players.insert(std::atoi(p.c_str()));
        } else { std::fprintf(stderr, "unknown argument %s\n", a.c_str()); return 2; }
    }
    const std::string editor = std::string(argv[1]) + "/Data/editor";
    std::string maps = editor + "/maps";
    std::string error;
    data::GameDefinitions base, defs;
    data::LevelData level;
    game::World w;
    data::DataFiles files(argv[1]);
    for (const std::string& d : modDirs) {  // a mod's maps are found in it; its game.toml is read below
        files.addMod(d);
        if (std::filesystem::exists(d + "/Data/editor/maps/" + levelName + ".kwd")) maps = d + "/Data/editor/maps";
        if (std::filesystem::exists(d + "/game.toml")) configs.push_back(d + "/game.toml");
    }
    game::GameOverrides overrides;
    for (const std::string& c : configs)
        if (!native_game::loadGameConfig(c, overrides, error)) { std::fprintf(stderr, "%s\n", error.c_str()); return 1; }
    // As native_play does: the banks with the mods over them, the level's own records, the mods'
    // new terrain and rooms, then the world (a mod map's terrain is bound by name: dk2map).
    if (!(modDirs.empty() ? base.load(editor, error) : base.load(files, error)) || !level.load(maps, levelName, error) ||
        !level.definitions(maps, base, defs, error) || !game::addNewDefinitions(defs, overrides, error) ||
        !game::World::fromLevel(defs, level, w, error)) {
        std::fprintf(stderr, "%s\n", error.c_str());
        return 1;
    }
    for (const auto& [side, c] : sideConfigs) {  // only its ai keys count, marked as that keeper's
        game::GameOverrides one;
        if (!native_game::loadGameConfig(c, one, error)) { std::fprintf(stderr, "%s\n", error.c_str()); return 1; }
        for (game::GameOverrides::AiOverride o : one.ai) { o.player = side; overrides.ai.push_back(o); }
        for (game::GameOverrides::RuleOverride o : one.rules)
            if (o.bank.rfind("ai_", 0) == 0) { o.player = side; overrides.rules.push_back(o); }
    }
    for (game::Player& p : w.players) {
        if (p.id < game::kFirstKeeper || (!players.empty() && !players.count(p.id))) continue;
        p.computer.on = true;
        if (aiLevel >= 0)  // skirmish: the chosen level's preset (setAiLevel 0x4F8C60), with the mods' [ai] keys
            p.computer.settings = game::moddedPreset(game::aiLevelForMap(levelName, game::AiLevel(aiLevel)), p.computer.settings, w.width, w.height,
                                                     overrides.ai, p.id);
        if (peace) p.computer.settings.neverAttack = true;
    }
    for (const std::vector<int>& team : teams)
        for (std::size_t i = 0; i < team.size(); ++i)
            for (std::size_t j = i + 1; j < team.size(); ++j)
                w.alliances.push_back({game::PlayerId(team[i]), game::PlayerId(team[j])});
    {  // who stands on the map at the start, by owner
        std::map<int, std::map<std::string, int>> census;
        for (const game::Creature& c : w.creatures) ++census[c.owner][name(defs, data::DefinitionKind::Creatures, c.definition)];
        for (const auto& [owner, kinds] : census) {
            std::printf("start: player %d:", owner);
            for (const auto& [kind, n] : kinds) std::printf(" %s x%d", kind.c_str(), n);
            std::printf("\n");
        }
    }
    game::Simulation sim(defs, w, seed, overrides);
    std::vector<std::int32_t> neutralRoomTiles;  // to see who takes them
    for (std::size_t t = 0; t < w.tiles.size(); ++t)
        if (w.tiles[t].roomIndex >= 0 && w.tiles[t].owner == game::kNeutralPlayer) neutralRoomTiles.push_back(std::int32_t(t));
    if (jobs) {
        std::set<std::uint32_t> types;
        for (const data::CreaturePoolEntry& e : w.creaturePool) types.insert(e.creature);
        for (const std::uint32_t t : types) {
            const game::CreatureStats& st = sim.stats(std::uint16_t(t));
            std::printf("%-20s happy jobs:", name(defs, data::DefinitionKind::Creatures, t).c_str());
            for (const auto& j : st.happyJobs) if (j.chance > 0) std::printf(" %d:%d", j.type, j.chance);
            std::printf("  unhappy:");
            for (const auto& j : st.unhappyJobs) if (j.chance > 0) std::printf(" %d:%d", j.type, j.chance);
            std::printf("  angry:");
            for (const auto& j : st.angryJobs) if (j.chance > 0) std::printf(" %d:%d", j.type, j.chance);
            std::printf("  train %d research %d manufacture %d\n", st.trainingExpPerSecond, st.researchPerSecond, st.manufacturePerSecond);
        }
    }
    sim.balance().everythingAvailable = true;
    w.skirmish = true;
    if (crowd > 0) {  // a fixed mix, each keeper's share spread over its dungeon's open floor
        std::vector<std::uint16_t> kinds;
        for (const char* name : {"Goblin", "Firefly", "Troll", "Dark Elf", "Skeleton", "Bile Demon", "Warlock", "Salamander", "Mistress", "Vampire"})
            if (const auto* d = defs.creatures().findByName(name)) kinds.push_back(d->id);
        std::vector<std::pair<game::PlayerId, std::vector<std::pair<int, int>>>> homes;  // each keeper's open owned tiles
        for (const game::Player& p : w.players)
            if (p.computer.on) {
                std::vector<std::pair<int, int>> floor;
                for (int y = 0; y < w.height; ++y)
                    for (int x = 0; x < w.width; ++x)
                        if (w.tile(x, y).owner == p.id && !sim.rules()[w.tile(x, y).terrain].solid) floor.push_back({x, y});
                if (!floor.empty()) homes.push_back({p.id, floor});
            }
        for (int k = 0; k < crowd && !homes.empty() && !kinds.empty(); ++k) {
            const auto& [owner, floor] = homes[std::size_t(k) % homes.size()];
            const auto [x, y] = floor[std::size_t(k / int(homes.size()) * 7) % floor.size()];
            game::Creature& c = w.spawnCreature(kinds[std::size_t(k) % kinds.size()], owner, 1, x, y);
            c.life.health = sim.stats(c.definition, 1).hp;
        }
    }
    if (imps > 0) {  // many workers: what the workers' searches cost with them (and with a crowd, the creatures they look through)
        std::vector<std::pair<game::PlayerId, std::vector<std::pair<int, int>>>> homes;
        for (const game::Player& p : w.players)
            if (p.computer.on) {
                std::vector<std::pair<int, int>> floor;
                for (int y = 0; y < w.height; ++y)
                    for (int x = 0; x < w.width; ++x)
                        if (w.tile(x, y).owner == p.id && !sim.rules()[w.tile(x, y).terrain].solid) floor.push_back({x, y});
                if (!floor.empty()) homes.push_back({p.id, floor});
            }
        for (int k = 0; k < imps && !homes.empty(); ++k) {
            const auto& [owner, floor] = homes[std::size_t(k) % homes.size()];
            const auto [x, y] = floor[std::size_t(k / int(homes.size()) * 5) % floor.size()];
            game::Creature& c = w.spawnCreature(sim.balance().workerCreature, owner, 1, x, y);
            c.life.health = sim.stats(c.definition, 1).hp;
        }
    }
    game::Simulation::SystemTimes systemTimes;
    if (crowd > 0 || imps > 0) sim.systemTimes = &systemTimes;
    double tickTotalMs = 0, tickWorstMs = 0, startWorstMs = 0;  // worst after the first second; in it (a crowd's first choices)
    std::uint64_t tickCount = 0;

    // Per keeper: arrivals by type, best level by type, ticks per job kind.
    std::map<int, std::map<std::uint16_t, int>> arrived;
    std::map<int, std::map<std::uint16_t, int>> bestLevel;
    std::map<int, std::map<std::string, std::uint64_t>> jobTicks;
    // Per keeper and creature type: seconds by job, idle seconds with no doable happy job.
    struct TypeAudit { std::map<std::string, std::uint64_t> jobs; std::uint64_t noWork = 0, total = 0; };
    std::map<int, std::map<std::uint16_t, TypeAudit>> audit;
    std::map<game::EntityId, int> walkSeconds;
    game::EntityId watchId = 0;
    std::uint64_t watchUntil = 0;
    std::set<game::EntityId> counted;
    struct Seen { int owner; std::int32_t health; game::JobKind job; bool captive; std::string name; int hitBy; };
    std::map<game::EntityId, Seen> alive;
    std::map<int, std::map<std::string, int>> gone;  // per keeper: died, left, taken (captured or converted)
    const auto playing = [&] {  // sides still in it (a side wins: Heart.cpp)
        int n = 0;
        for (const game::Player& p : w.players) {
            if (p.status == game::Player::Status::Won) return 1;
            n += p.computer.on && p.playing();
        }
        return n;
    };
    const std::uint64_t ticks = std::uint64_t(minutes) * 60 * game::kTicksPerSecond;
    struct Curve { std::vector<long long> gold; std::vector<int> creatures, tiles; double firstAttack = -1; };
    std::map<int, Curve> curves;
    for (const game::Player& p : w.players)  // a beaten keeper's computer stops: it stays in the summary
        if (p.computer.on) curves[p.id];
    native_game::DungeonLog dungeons;  // where they went, how they felt, research, the computer's decisions
    dungeons.start(w, defs);
    const auto sample = [&] {
        for (auto& [id, cv] : curves) {
            const game::Player& p = *w.player(game::PlayerId(id));
            int creatures = 0, tiles = 0;
            for (const game::Creature& c : w.creatures) creatures += c.owner == p.id && c.definition != sim.balance().workerCreature && c.life.health > 0;
            for (const game::Tile& t : w.tiles) tiles += t.owner == p.id;
            cv.gold.push_back(p.gold);
            cv.creatures.push_back(creatures);
            cv.tiles.push_back(tiles);
        }
    };
    sample();
    std::set<std::pair<std::uint32_t, std::uint32_t>> allyHits;  // reported once each
    // Two machines in lockstep (--host / --join): the peer is met, the two say what they play, and from
    // then a tick runs when the peer's commands for it are here.
    const auto socketHeld = std::make_shared<dk2::net::Socket>();
    dk2::net::Socket& socket = *socketHeld;
    std::unique_ptr<dk2::net::Lockstep> net;
    game::PlayerId netPlayer = 0;       // the keeper this side gives orders for
    std::mt19937_64 netDice{std::random_device{}()};  // this side's own: the orders differ from run to run, the game must not
    std::vector<std::uint16_t> netRooms;
    double netHashMs = 0, netWaitMs = 0;
    if (hostPort != 0 || !joinAddress.empty()) {
        if (hostPort != 0) {
            if (!socket.listen(std::uint16_t(hostPort), error)) { std::fprintf(stderr, "%s\n", error.c_str()); return 1; }
            std::fprintf(stderr, "NET waiting for the other side on port %d\n", hostPort);
            while (!socket.accept()) std::this_thread::sleep_for(std::chrono::milliseconds(20));
        } else {
            const std::size_t colon = joinAddress.rfind(':');
            if (colon == std::string::npos || !socket.connect(joinAddress.substr(0, colon), std::uint16_t(std::atoi(joinAddress.c_str() + colon + 1)), error)) {
                std::fprintf(stderr, "%s\n", colon == std::string::npos ? "--join HOST:PORT" : error.c_str());
                return 1;
            }
        }
        const std::string playing = "ai_match " + std::to_string(dk2::net::kProtocol) + " " + std::to_string(game::kSimulationVersion) + " " + levelName + " seed " +
                                    std::to_string(seed) + " minutes " + std::to_string(minutes) + " delay " + std::to_string(netDelay) + " hash " + std::to_string(netHashEvery);
        socket.send(dk2::net::kMessageSetup, playing.data(), playing.size());
        std::vector<dk2::net::Socket::Message> got;
        while (got.empty()) {
            if (!socket.receive(got, 1) && got.empty()) { std::fprintf(stderr, "NET the other side is gone\n"); return 1; }  // alone: the other side's first turns may lie right behind it
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        if (got.front().kind != dk2::net::kMessageSetup || std::string(got.front().bytes.begin(), got.front().bytes.end()) != playing) {
            std::fprintf(stderr, "NET the two sides play different games: here \"%s\", there \"%s\"\n", playing.c_str(),
                         std::string(got.front().bytes.begin(), got.front().bytes.end()).c_str());
            return 1;
        }
        std::vector<game::PlayerId> keepers;
        for (const game::Player& p : w.players)
            if (p.computer.on) keepers.push_back(p.id);
        netPlayer = keepers.empty() ? game::PlayerId(0) : keepers[(hostPort != 0 ? 0 : 1) % keepers.size()];
        for (const char* room : {"Lair", "Hatchery", "Treasury", "Training Room", "Library", "Workshop", "Guard Room"})
            if (const auto* d = defs.rooms().findByName(room)) netRooms.push_back(d->id);
        net = std::make_unique<dk2::net::Lockstep>(socketHeld, hostPort != 0, std::uint32_t(netDelay));
        net->begin(w.tick, sim.stateHash());
        std::fprintf(stderr, "NET playing \"%s\", this side orders for keeper %d\n", playing.c_str(), int(netPlayer));
    }
    const auto netStart = std::chrono::steady_clock::now();
    for (std::uint64_t i = 0; i < ticks && (peace || playing() > 1); ++i) {
        const auto tick = w.tick;
        if (net != nullptr) {
            // This side's orders, by its own dice: about two a second, of every common kind. The simulation
            // refuses what cannot be done, the same on both sides.
            if (netDice() % 10 == 0 && netPlayer != 0) {
                game::Command c;
                c.player = netPlayer;
                c.x = std::int32_t(netDice() % std::uint64_t(w.width));
                c.y = std::int32_t(netDice() % std::uint64_t(w.height));
                std::vector<game::EntityId> own;
                for (const game::Creature& creature : w.creatures)
                    if (creature.owner == netPlayer) own.push_back(creature.id);
                switch (netDice() % 8) {
                case 0: case 1: c.kind = game::Command::Kind::TagDig; break;
                case 2: c.kind = game::Command::Kind::UntagDig; break;
                case 3: c.kind = game::Command::Kind::PlaceRoom; c.room = netRooms.empty() ? std::uint16_t(0) : netRooms[netDice() % netRooms.size()]; break;
                case 4: c.kind = game::Command::Kind::SellRoom; break;
                case 5: c.kind = game::Command::Kind::MapSlapCreature; c.x = own.empty() ? 0 : std::int32_t(own[netDice() % own.size()]); c.y = 0; break;
                case 6: c.kind = game::Command::Kind::PickUpCreature; c.x = own.empty() ? 0 : std::int32_t(own[netDice() % own.size()]); c.y = 0; break;
                default: c.kind = game::Command::Kind::Drop; break;
                }
                net->submit(c);
            }
            const auto waitStart = std::chrono::steady_clock::now();
            for (;;) {
                if (!net->pump()) { std::fprintf(stderr, "NET %s at tick %llu\n", net->error().c_str(), static_cast<unsigned long long>(tick)); return 1; }
                if (net->ready() && (!netRealtime || std::chrono::steady_clock::now() - netStart >= std::chrono::milliseconds(50) * i)) break;
                std::this_thread::sleep_for(std::chrono::microseconds(200));
            }
            netWaitMs += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - waitStart).count();
            net->play(sim);
            if (netFault >= 0 && tick == std::uint64_t(netFault) && w.player(netPlayer) != nullptr) w.player(netPlayer)->gold += 1;  // outside the commands: a desync
        }
        const auto tickStart = std::chrono::steady_clock::now();
        sim.tick(traceNeeds ? &needTrace : nullptr, traceWorkers ? &workerTrace : nullptr);
        const double tickMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - tickStart).count();
        tickTotalMs += tickMs;
        (tick < game::kTicksPerSecond ? startWorstMs : tickWorstMs) = std::max(tick < game::kTicksPerSecond ? startWorstMs : tickWorstMs, tickMs);
        ++tickCount;
        if (net != nullptr) {
            const auto hashStart = std::chrono::steady_clock::now();
            const std::uint64_t hash = w.tick % std::uint64_t(netHashEvery) == 0 ? sim.stateHash() : 0;
            netHashMs += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - hashStart).count();
            net->ran(hash);
            if (net->desyncTick() != ~0ull) {
                std::printf("NET desync: the two states differ at tick %llu (seen at %llu)\n", static_cast<unsigned long long>(net->desyncTick()),
                            static_cast<unsigned long long>(w.tick));
                return 3;
            }
            if (w.tick % (5 * 60 * game::kTicksPerSecond) == 0)
                std::fprintf(stderr, "NET tick %llu (%llu game minutes), %llu hashes the same\n", static_cast<unsigned long long>(w.tick),
                             static_cast<unsigned long long>(w.tick / (60 * game::kTicksPerSecond)), static_cast<unsigned long long>(net->hashesCompared()));
        }
        for (const auto& e : workerTrace.entries) {
            std::printf("WORK tick=%llu imp=%u %s%s%s", static_cast<unsigned long long>(tick), e.creature, e.step, *e.step ? ": " : "",
                        workerEvent(e.event));
            if (e.other) std::printf(" imp %u", e.other);
            if (e.kind != game::JobKind::None) std::printf(" %s", workerJob(e.kind));
            if (e.tile >= 0) std::printf(" at %d,%d", e.tile % w.width, e.tile / w.width);
            if (e.stand >= 0) std::printf(" from %d,%d", e.stand % w.width, e.stand / w.width);
            if (e.rank > 0) std::printf(" (%d of %d nearest)", e.rank, e.of);
            std::printf("\n");
        }
        for (const auto& e : needTrace.entries)
            std::printf("NEED tick=%llu creature=%u rule=%s: %s (%s -> %s)\n", static_cast<unsigned long long>(tick),
                        e.creature, sim.balance().needs[e.rule].key.c_str(), needOutcome(e.outcome), jobName(e.from), jobName(e.to));
        if (w.tick % (60 * game::kTicksPerSecond) == 0) sample();
        if (hashEvery != 0 && w.tick % hashEvery == 0) {  // the whole state as a save writes it
            std::uint64_t h = 14695981039346656037ull;
            for (const char b : sim.snapshot()) h = (h ^ std::uint8_t(b)) * 1099511628211ull;
            std::printf("HASH %llu %016llx\n", static_cast<unsigned long long>(w.tick), static_cast<unsigned long long>(h));
        }
        if (!w.alliances.empty()) {  // allies must not hurt each other: hits, fights, floor attacks, the AI's enemy
            std::map<game::EntityId, game::PlayerId> owners;
            for (const game::Creature& c : w.creatures) owners[c.id] = c.owner;
            const auto ally = [&](game::PlayerId a, game::PlayerId b) { return a != b && game::allied(w, a, b); };
            for (const game::Creature& c : w.creatures) {
                if (c.lastHitBy != 0 && ally(c.lastHitBy, c.owner) && allyHits.insert({0x40000u + c.lastHitBy, c.id}).second)
                    std::printf("ALLY tick=%llu hit: keeper %u's creature hurt %u of %u\n", (unsigned long long)w.tick, c.lastHitBy, c.id, c.owner);
                if (c.job.kind == game::JobKind::Fight && owners.count(c.job.target) && ally(c.owner, owners[c.job.target]) && allyHits.insert({c.id, c.job.target}).second)
                    std::printf("ALLY tick=%llu fight %u of %u -> %u of %u\n", (unsigned long long)w.tick, c.id, c.owner, c.job.target, owners[c.job.target]);
                if (c.job.kind == game::JobKind::Fight && c.job.heart != 0 && ally(c.owner, c.job.heart) && allyHits.insert({c.id, 0x10000u + c.job.heart}).second)
                    std::printf("ALLY tick=%llu heart %u of %u -> keeper %u\n", (unsigned long long)w.tick, c.id, c.owner, c.job.heart);
                if (c.job.kind == game::JobKind::AttackFloor && c.job.tile >= 0 && ally(c.owner, w.tiles[std::size_t(c.job.tile)].owner) &&
                    allyHits.insert({c.id, 0x20000u + game::EntityId(c.job.tile)}).second)
                    std::printf("ALLY tick=%llu floor %u of %u -> tile of %u\n", (unsigned long long)w.tick, c.id, c.owner, w.tiles[std::size_t(c.job.tile)].owner);
            }
            for (const game::Player& p : w.players)
                if (p.computer.on && p.computer.enemy != 0 && ally(p.id, p.computer.enemy) && allyHits.insert({0x30000u + p.id, p.computer.enemy}).second)
                    std::printf("ALLY tick=%llu ai %u targets %u\n", (unsigned long long)w.tick, p.id, p.computer.enemy);
        }
        for (auto& [id, cv] : curves)  // its first attack: the banner goes up (launchAttack)
            if (w.player(game::PlayerId(id))->computer.callToArmsUntil != 0 && cv.firstAttack < 0)
                cv.firstAttack = double(w.tick) / game::kTicksPerSecond / 60;
        dungeons.observe(w, sim);
        std::map<game::EntityId, Seen> now;
        for (const game::Creature& c : w.creatures)
            if (c.owner >= game::kFirstKeeper && (c.definition != sim.balance().workerCreature || c.owner == trace))
                now[c.id] = {c.owner, c.life.health, c.job.kind, c.captive.place != game::Creature::Captivity::Place::None,
                             name(defs, data::DefinitionKind::Creatures, c.definition), int(c.lastHitBy)};
        for (const auto& [id, s] : alive) {
            const auto it = now.find(id);
            if (it == now.end()) {
                bool held = false;
                for (const game::Player& pl : w.players)
                    for (const game::Creature& h : pl.hand) held |= h.id == id;
                if (!held) ++gone[s.owner][s.job == game::JobKind::Leave ? "left" : s.captive ? "died captive"
                                         : s.health < 1 || s.job == game::JobKind::Fight ? "died"
                                         : s.hitBy != 0 ? "killed off guard" : "vanished"];
                if (!held && trace == s.owner) std::printf("  t%.1f keeper %d lost %s (health %d, job %s, last hit by player %d)\n",
                                                          double(w.tick) / game::kTicksPerSecond / 60, s.owner, s.name.c_str(), s.health,
                                                          jobName(s.job), s.hitBy);
                if (held) now[id] = s;
            } else if (it->second.owner != s.owner) {
                ++gone[s.owner]["taken"];
            }
        }
        alive = std::move(now);
        if (watchId != 0 && w.tick < watchUntil)
            for (const game::Creature& c : w.creatures)
                if (c.id == watchId)
                    std::printf("    watch t%llu pos %d,%d next %u/%zu job %s act %d nextWork %llu\n", static_cast<unsigned long long>(w.tick),
                                c.position.x, c.position.y, c.motion.next, c.motion.path.size(), jobName(c.job.kind), int(c.motion.activity),
                                static_cast<unsigned long long>(c.job.nextWork));
        if (trace != 0 && w.tick % (60 * game::kTicksPerSecond) == 0)
            if (const game::Player* tp = w.player(game::PlayerId(trace))) {
                const auto& c = tp->computer;
                int placed = 0, creatures = 0, imps = 0, below = 0;
                for (const game::Creature& cr : w.creatures)
                    below += cr.owner == tp->id && cr.definition != sim.balance().workerCreature && cr.level < c.settings.attackSkillLevel;
                for (const game::Room& r : w.rooms) if (r.owner == tp->id && r.definition == c.room) placed += int(r.tiles.size());
                for (const game::Creature& cr : w.creatures)
                    if (cr.owner == tp->id) ++(cr.definition == sim.balance().workerCreature ? imps : creatures);
                static const char* kHold[] = {"-", "never", "cooldown", "banner", "rooms", "few", "levels", "stronger", "no way"};
                if (c.task == game::ComputerKeeper::Task::Tunnel) {
                    int dug = 0;
                    for (const std::int32_t t : c.corridor) dug += !sim.rules()[w.tiles[std::size_t(t)].terrain].solid;
                    std::printf("      tunnel %d,%d -> %d,%d: %d of %zu open, then %s\n", c.from % w.width, c.from / w.width, c.to % w.width, c.to / w.width,
                                dug, c.corridor.size(), native_game::taskName(c.next));
                    for (const std::int32_t t : c.corridor)
                        if (sim.rules()[w.tiles[std::size_t(t)].terrain].solid || sim.rules()[w.tiles[std::size_t(t)].terrain].water() ||
                            sim.rules()[w.tiles[std::size_t(t)].terrain].lava()) {
                            const game::Tile& tl = w.tiles[std::size_t(t)];
                            std::printf("      first in the way: %d,%d %s owner %d tagged %x canDig %d\n", t % w.width, t / w.width,
                                        name(defs, data::DefinitionKind::Terrain, tl.terrain).c_str(), int(tl.owner), unsigned(tl.tagged),
                                        int(sim.rules()[tl.terrain].canDig()));
                            break;
                        }
                }
                std::printf("t%3llu keeper %d: task %d room %s (%d placed) site %d,%d-%d,%d gold %lld mana %lld imps %d creatures %d, attack: %s (skill %d, %d below)\n",
                            static_cast<unsigned long long>(w.tick / (60 * game::kTicksPerSecond)), trace, int(c.task),
                            name(defs, data::DefinitionKind::Rooms, c.room).c_str(), placed, c.x0, c.y0, c.x1, c.y1,
                            static_cast<long long>(tp->gold), static_cast<long long>(tp->mana), imps, creatures, kHold[int(c.hold)], int(c.settings.attackSkillLevel), below);
            }
        for (const game::Creature& c : w.creatures) {
            if (c.owner < game::kFirstKeeper || c.definition == sim.balance().workerCreature) continue;
            if (c.fromPortal && counted.insert(c.id).second) ++arrived[c.owner][c.definition];
            int& best = bestLevel[c.owner][c.definition];
            best = std::max<int>(best, c.level);
            if (w.tick % game::kTicksPerSecond == 0) {
                // The same walk for a minute: report it once (stuck creatures).
                const bool walking = c.job.kind == game::JobKind::ClaimLair || c.job.kind == game::JobKind::Eat ||
                                     c.job.kind == game::JobKind::Sleep || c.job.kind == game::JobKind::Explore;
                int& same = walkSeconds[c.id];
                same = walking ? same + 1 : 0;
                if (same == 60 && watchId == 0 && std::getenv("DK2_WATCH") && c.job.kind == game::JobKind::ClaimLair) { watchId = c.id; watchUntil = w.tick + 60; }
                if (same == 60)
                    std::printf("  t%.1f stuck? keeper %d %s L%d job %s at %d,%d -> %d,%d, %s, path %zu/%zu, captive %d, tile owner %d room %d, speed %d%% x%d carried %u pit %d possessed %d frozen %d health %d\n",
                                double(w.tick) / game::kTicksPerSecond / 60, c.owner,
                                name(defs, data::DefinitionKind::Creatures, c.definition).c_str(), c.level, jobName(c.job.kind),
                                c.position.x / game::kTile, c.position.y / game::kTile, c.job.tile % w.width, c.job.tile / w.width,
                                c.motion.activity == game::Activity::Walking ? "walking" : "standing", std::size_t(c.motion.next),
                                c.motion.path.size(), int(c.captive.place), w.tile(c.position.x / game::kTile, c.position.y / game::kTile).owner,
                                w.tile(c.position.x / game::kTile, c.position.y / game::kTile).roomIndex >= 0
                                    ? int(w.rooms[std::size_t(w.tile(c.position.x / game::kTile, c.position.y / game::kTile).roomIndex)].definition) : -1,
                                c.speedPercent(w.tick), sim.stats(c.definition, c.level).speed, unsigned(c.carriedBy), int(c.pitTile),
                                int(c.possessed), int(c.frozen(w.tick)), c.life.health);
                ++jobTicks[c.owner][jobName(c.job.kind)];
                TypeAudit& a = audit[c.owner][c.definition];
                ++a.jobs[jobName(c.job.kind)];
                ++a.total;
                a.noWork += c.job.kind == game::JobKind::None && c.life.idleNoWork;
            }
        }
    }
    if (net != nullptr) {
        // The last turns' hashes are still on their way: wait a little for them, then say how it went.
        for (int k = 0; k < 200 && net->pump() && net->hashesCompared() < tickCount / std::uint64_t(netHashEvery); ++k) std::this_thread::sleep_for(std::chrono::milliseconds(5));
        std::printf("NET %llu ticks (%.1f game minutes) in %.1f s, %llu state hashes compared (%.3f ms a hash, %.3f ms a tick waiting): desync %s\n",
                    static_cast<unsigned long long>(tickCount), double(tickCount) / (60.0 * game::kTicksPerSecond),
                    std::chrono::duration<double>(std::chrono::steady_clock::now() - netStart).count(), static_cast<unsigned long long>(net->hashesCompared()),
                    netHashMs / double(std::max<std::uint64_t>(tickCount, 1)) * netHashEvery, netWaitMs / double(std::max<std::uint64_t>(tickCount, 1)),
                    net->desyncTick() == ~0ull ? "none" : std::to_string(net->desyncTick()).c_str());
        std::printf("HASH %llu %016llx\n", static_cast<unsigned long long>(w.tick), static_cast<unsigned long long>(sim.stateHash()));
        if (net->desyncTick() != ~0ull) return 3;
    }

    if (ascii) {
        for (int y = 0; y < w.height; ++y) {
            for (int x = 0; x < w.width; ++x) {
                const game::Tile& t = w.tile(x, y);
                const game::TerrainRule& r = sim.rules()[t.terrain];
                char ch = ',';
                if (t.roomIndex >= 0) ch = char('a' + w.rooms[t.roomIndex].definition % 26) - (t.owner >= 3 ? 32 : 0);
                else if (r.goldValue > 0) ch = 'G';
                else if (r.solid && !r.canDig()) ch = 'X';
                else if (r.solid) ch = r.owned && t.owner >= 3 ? char('0' + t.owner) : '#';
                else if (r.damage > 0 || (r.flags & 0x1000)) ch = '~';
                else if (t.owner >= 3) ch = char('0' + t.owner);
                std::putchar(ch);
            }
            std::putchar('\n');
        }
    }
    if (crowd > 0 && tickCount > 0) {
        std::size_t alive = 0;
        for (const game::Creature& c : w.creatures) alive += c.life.health > 0;
        std::printf("TICKS %zu creatures: %.3f ms a tick, worst %.2f ms (in the first second %.2f ms)\n", alive, tickTotalMs / double(tickCount),
                    tickWorstMs, startWorstMs);
        std::vector<std::size_t> order(systemTimes.names.size());
        for (std::size_t i = 0; i < order.size(); ++i) order[i] = i;
        std::sort(order.begin(), order.end(), [&](std::size_t x, std::size_t y) { return systemTimes.worst[x] > systemTimes.worst[y]; });
        for (std::size_t k = 0; k < std::min<std::size_t>(order.size(), 6); ++k)
            std::printf("  %-14s %.3f ms a tick, worst %.2f ms (tick %llu)\n", systemTimes.names[order[k]].c_str(),
                        systemTimes.total[order[k]] / double(tickCount), systemTimes.worst[order[k]],
                        static_cast<unsigned long long>(systemTimes.worstTick[order[k]]));
        // And by their share of the tick: every system over a hundredth of a millisecond, and what no system's timer holds.
        std::sort(order.begin(), order.end(), [&](std::size_t x, std::size_t y) { return systemTimes.total[x] > systemTimes.total[y]; });
        double timedMs = 0;
        std::printf("  a tick's parts:");
        for (const std::size_t i : order) {
            timedMs += systemTimes.total[i];
            if (systemTimes.total[i] / double(tickCount) >= 0.01) std::printf(" %s %.3f", systemTimes.names[i].c_str(), systemTimes.total[i] / double(tickCount));
        }
        std::printf("; outside the systems' timers %.3f\n", (tickTotalMs - timedMs) / double(tickCount));
    }
    std::printf("match %s, %.1f min, seed %llu%s\n", levelName.c_str(), double(w.tick) / game::kTicksPerSecond / 60.0,
                static_cast<unsigned long long>(seed), peace ? ", peace" : "");
    for (const game::Player& p : w.players) {
        if (!p.computer.on && p.status == game::Player::Status::Playing) continue;
        if (p.id < game::kFirstKeeper || (!players.empty() && !players.count(p.id))) continue;
        static const char* kStatus[] = {"playing", "beaten by a keeper", "won", "beaten by heroes"};
        int books = 0;
        for (const game::Object& o : w.objects) books += o.book.kind != 0 && o.owner == p.id;
        int bridges = 0;
        for (const game::Tile& t : w.tiles) bridges += t.owner == p.id && t.under != 0;
        int taken = 0;
        for (const std::int32_t t : neutralRoomTiles) taken += w.tiles[std::size_t(t)].owner == p.id;
        if (p.id == game::kFirstKeeper)  // who did the killing, once
            for (const game::Player& k : w.players) std::printf("killed by player %u: %lld\n", k.id, static_cast<long long>(k.creaturesKilled));
        std::printf("\nkeeper %u: %s, gold %lld, mana %lld, researched %d (%d books on shelves), %d bridge tiles, %d of %zu neutral room tiles\n", p.id,
                    kStatus[int(p.status)], static_cast<long long>(p.gold), static_cast<long long>(p.mana), p.researchDone, books, bridges, taken,
                    neutralRoomTiles.size());
        int goldTags = 0, tags = 0;
        for (const game::Tile& t : w.tiles)
            if (t.tagged & (1u << p.id)) { ++tags; goldTags += sim.rules()[t.terrain].goldValue > 0; }
        int goldLeft = 0;
        for (const game::Tile& t : w.tiles) goldLeft += sim.rules()[t.terrain].goldValue > 0 && sim.rules()[t.terrain].canDig();
        std::printf("  computer: task %d, room %s, put off %s, %d tags (%d gold), %d gold tiles left on the map\n",
                    int(p.computer.task), name(defs, data::DefinitionKind::Rooms, p.computer.room).c_str(),
                    name(defs, data::DefinitionKind::Rooms, p.computer.skipRoom).c_str(), tags, goldTags, goldLeft);
        if (const auto it = dungeons.keepers().find(p.id); it != dungeons.keepers().end()) {
            const native_game::DungeonLog::Keeper& l = it->second;
            const std::uint64_t moods = std::max<std::uint64_t>(l.mood[0] + l.mood[1] + l.mood[2], 1);
            {  // beds: its lair tiles, its creatures, those with no bed now
                int lairTiles = 0, creatures = 0, bedless = 0;
                for (const game::Room& r : w.rooms) lairTiles += r.owner == p.id && r.definition == sim.balance().lairRoom ? int(r.tiles.size()) : 0;
                for (const game::Creature& c : w.creatures)
                    if (c.owner == p.id && c.definition != sim.balance().workerCreature && c.life.health > 0) { ++creatures; bedless += c.life.lairTile < 0; }
                std::printf("  lair: %d tiles, %d creatures, %d without a bed now:", lairTiles, creatures, bedless);
                for (const game::Creature& c : w.creatures)
                    if (c.owner == p.id && c.definition != sim.balance().workerCreature && c.life.health > 0 && c.life.lairTile < 0)
                        std::printf(" %s(%s, no-lair anger %d, at %d,%d)", name(defs, data::DefinitionKind::Creatures, c.definition).c_str(), jobName(c.job.kind),
                                    c.life.anger[std::size_t(game::Anger::NoLair)], c.position.x / game::kTile, c.position.y / game::kTile);
                std::printf("\n");
            }
            std::printf("  went to: %s\n", native_game::DungeonLog::top(l.went).c_str());
            std::printf("  mood: happy %llu%% unhappy %llu%% angry %llu%%; grumbled (creature-s): %s\n",
                        static_cast<unsigned long long>(l.mood[0] * 100 / moods), static_cast<unsigned long long>(l.mood[1] * 100 / moods),
                        static_cast<unsigned long long>(l.mood[2] * 100 / moods), native_game::DungeonLog::top(l.grumbled).c_str());
            std::printf("  researched:");
            for (const auto& [n, m] : l.researched) std::printf(" %s (%.0f)", n.c_str(), m);
            std::printf("%s\n  ai began: %s; attack held (s): %s\n", l.researched.empty() ? " -" : "", native_game::DungeonLog::top(l.tasks).c_str(),
                        native_game::DungeonLog::top(l.held).c_str());
            std::printf("  ai decided:");
            for (const auto& [why, n] : l.decided) std::printf(" [%s] %d", why.c_str(), n);
            std::printf("\n");
        }
        if (site && p.computer.x1 >= p.computer.x0) {
            const auto& c = p.computer;
            for (int y = std::max(0, c.y0 - 2); y <= std::min(w.height - 1, c.y1 + 2); ++y) {
                std::printf("   ");
                for (int x = std::max(0, c.x0 - 3); x <= std::min(w.width - 1, c.x1 + 3); ++x) {
                    const game::Tile& t = w.tile(x, y);
                    const bool in = x >= c.x0 && x <= c.x1 && y >= c.y0 && y <= c.y1;
                    std::printf("%c%2u/%u%s", in ? '[' : ' ', t.terrain, t.owner, (t.tagged & (1u << p.id)) ? "*" : " ");
                }
                std::printf("\n");
            }
        }
        std::map<std::uint16_t, std::size_t> rooms;
        for (const game::Room& r : w.rooms) if (r.owner == p.id) rooms[r.definition] += r.tiles.size();
        std::printf("  rooms:");
        for (const auto& [id, tiles] : rooms) std::printf(" %s %zu", name(defs, data::DefinitionKind::Rooms, id).c_str(), tiles);
        std::printf("\n  came through portals (best level):");
        for (const auto& [type, n] : arrived[p.id])
            std::printf(" %s x%d (L%d)", name(defs, data::DefinitionKind::Creatures, type).c_str(), n, bestLevel[p.id][type]);
        std::printf("\n  work (creature-seconds):");
        for (const auto& [job, t] : jobTicks[p.id]) std::printf(" %s %llu", job.c_str(), static_cast<unsigned long long>(t));
        std::printf("\n  by type (alive now, levels, share of time):\n");
        for (const auto& [type, a] : audit[p.id]) {
            int n = 0, levels = 0, best = 0;
            for (const game::Creature& c : w.creatures)
                if (c.owner == p.id && c.definition == type && c.life.health > 0) { ++n; levels += c.level; best = std::max<int>(best, c.level); }
            std::printf("    %-18s x%-2d L%.1f/%d ", name(defs, data::DefinitionKind::Creatures, type).c_str(), n, n ? double(levels) / n : 0.0, best);
            for (const auto& [job, t] : a.jobs)
                if (t * 100 >= a.total * 3) std::printf(" %s %llu%%", job.c_str(), static_cast<unsigned long long>(t * 100 / std::max<std::uint64_t>(a.total, 1)));
            if (a.noWork) std::printf("  [no work %llu%%]", static_cast<unsigned long long>(a.noWork * 100 / std::max<std::uint64_t>(a.total, 1)));
            std::printf("\n");
        }
        std::printf("  lost:");
        for (const auto& [why, n] : gone[p.id]) std::printf(" %s %d", why.c_str(), n);
        // Pool types that never came, and why.
        std::printf("\n  never came:");
        for (const data::CreaturePoolEntry& e : w.creaturePool) {
            if (e.player != p.id || e.count == 0 || arrived[p.id].count(std::uint16_t(e.creature))) continue;
            const game::CreatureStats& s = sim.stats(std::uint16_t(e.creature));
            std::string why;
            if (!(s.flags & 0x400u)) why = "not by portal";
            for (const auto& a : s.attraction) {
                using T = game::CreatureStats::AttractionType;
                if (a.type == T::Room) {
                    const std::size_t have = rooms.count(a.room) ? rooms[a.room] : 0;
                    if (have < std::max<std::size_t>(a.minTiles, 1))
                        why += (why.empty() ? "" : ", ") + name(defs, data::DefinitionKind::Rooms, a.room) + " " +
                               std::to_string(have) + "/" + std::to_string(std::max<int>(a.minTiles, 1)) + " tiles";
                }
                if (a.type == T::Gold && p.gold < std::int64_t(a.amount)) why += (why.empty() ? "" : ", ") + std::string("gold ") + std::to_string(a.amount);
                if (a.type == T::Mana && p.mana < std::int64_t(a.amount)) why += (why.empty() ? "" : ", ") + std::string("mana ") + std::to_string(a.amount);
            }
            std::printf(" %s (%s)", name(defs, data::DefinitionKind::Creatures, e.creature).c_str(),
                        why.empty() ? "eligible now: weight or limit" : why.c_str());
        }
        std::printf("\n");
    }
    {  // the summary line
        int winner = 0, left = 0;
        for (const auto& [id, cv] : curves) {
            const game::Player& p = *w.player(game::PlayerId(id));
            if (p.playing()) { ++left; winner = p.id; }
            else if (p.status == game::Player::Status::Won) { winner = p.id; left = 1; }
        }
        std::printf("AI_MATCH {\"level\":\"%s\",\"seed\":%llu,\"minutes\":%.2f,\"winner\":%d,\"keepers\":[", levelName.c_str(),
                    static_cast<unsigned long long>(seed), double(w.tick) / game::kTicksPerSecond / 60.0, left == 1 ? winner : 0);
        bool first = true;
        for (const auto& [id, cv] : curves) {
            const game::Player& p = *w.player(game::PlayerId(id));
            std::printf("%s{\"id\":%u,\"status\":%d,\"firstAttack\":%.2f,\"killed\":%lld,\"lost\":%lld,\"gold\":[", first ? "" : ",", p.id,
                        int(p.status), cv.firstAttack, static_cast<long long>(p.creaturesKilled), static_cast<long long>(p.creaturesLost));
            first = false;
            for (std::size_t k = 0; k < cv.gold.size(); ++k) std::printf("%s%lld", k ? "," : "", cv.gold[k]);
            std::printf("],\"creatures\":[");
            for (std::size_t k = 0; k < cv.creatures.size(); ++k) std::printf("%s%d", k ? "," : "", cv.creatures[k]);
            std::printf("],\"tiles\":[");
            for (std::size_t k = 0; k < cv.tiles.size(); ++k) std::printf("%s%d", k ? "," : "", cv.tiles[k]);
            const native_game::DungeonLog::Keeper& l = dungeons.keepers().at(id);
            const auto obj = [](const auto& m) {
                std::string out = "{";
                for (const auto& [k, n] : m) out += (out.size() > 1 ? ",\"" : "\"") + k + "\":" + std::to_string(n);
                return out + "}";
            };
            std::printf("],\"went\":%s,\"grumbled\":%s,\"mood\":[%llu,%llu,%llu],\"tasks\":%s,\"held\":%s,\"decided\":%s,\"researched\":[",
                        obj(l.went).c_str(), obj(l.grumbled).c_str(), static_cast<unsigned long long>(l.mood[0]),
                        static_cast<unsigned long long>(l.mood[1]), static_cast<unsigned long long>(l.mood[2]), obj(l.tasks).c_str(),
                        obj(l.held).c_str(), obj(l.decided).c_str());
            for (std::size_t k = 0; k < l.researched.size(); ++k)
                std::printf("%s[\"%s\",%.1f]", k ? "," : "", l.researched[k].first.c_str(), l.researched[k].second);
            std::printf("]}");
        }
        std::printf("]}\n");
    }
    return 0;
}
