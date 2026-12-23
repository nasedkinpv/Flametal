#pragma once
// A game for two to four over the network (dk2_net/Lockstep.h): how they meet and agree what they play.
// The host listens, the guests connect; the host says the level and how it starts (seed, skirmish
// options), each guest starts the same when the host gives the word. From there only commands travel.
// The host is the first keeper (player 3), the guests the next keepers the level has in the order they
// joined; the rest play themselves when the host says so.
// What shapes the game is the host's: it names the mods that change the game (gameplay, content, data)
// with a hash of each one's game.toml, and of the command line's game configs; the guest plays with those
// - whatever of that kind it has on itself - keeps its own look-only mods, and does not join when it lacks
// one or has another version (it is told which). The original game's files are each side's own: the first
// state hash tells when they differ (GameSession: "the two games differ").
#include "GameSession.h"
#include "Mods.h"
#include "dk2_net/Lockstep.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <fstream>
#include <memory>
#include <random>
#include <sstream>
#include <string>
#include <thread>

namespace native_game {

inline constexpr std::uint16_t kNetPort = 47800;  // the menu's (the command line names its own)

// What shapes the game besides the level and its options: the mods that change it, in order, each with
// the hash of its game.toml (0: it has none), and the hash of the command line's game configs.
struct NetContent {
    std::vector<std::pair<std::string, std::uint64_t>> mods;
    std::uint64_t configs = 0;
    // The game's data as the level is made from it, the mods' files over the original's: each definition
    // file (Data/editor/*.kwd) and each of the level's own files, by its name in small letters, with its hash.
    std::vector<std::pair<std::string, std::uint64_t>> data;
};

inline std::uint64_t netFileHash(const std::string& path, std::uint64_t h = 14695981039346656037ull) {
    std::ifstream f(path, std::ios::binary);
    for (char c; f.get(c);) h = (h ^ std::uint8_t(c)) * 1099511628211ull;
    return h;
}
// What a side plays with: the mods named (those of `mods` that change the game, as a new game or a save
// has them) with each one's game.toml hash, and the hash of the configs given besides.
inline NetContent netContentOf(const std::vector<ModInfo>& mods, const std::vector<std::string>& names, const std::vector<std::string>& baseConfigs) {
    NetContent c;
    for (const std::string& name : names)
        if (const ModInfo* m = findMod(mods, name)) c.mods.push_back({name, m->game ? netFileHash(m->dir + "/game.toml") : 0});
    c.configs = 14695981039346656037ull;
    for (const std::string& config : baseConfigs) c.configs = netFileHash(config, c.configs);
    return c;
}
// The guest's side: the host's mods into `setup` in place of its own of that kind (its look-only ones are
// not the setup's). False with why: other configs, a mod it has not, or not the same one.
inline bool netTakeContent(const std::vector<ModInfo>& mods, const std::vector<std::string>& baseConfigs, const NetContent& theirs, SessionSetup& setup, std::string& why) {
    if (netContentOf(mods, {}, baseConfigs).configs != theirs.configs) { why = "the two were started with different game configs (--game-config)"; return false; }
    setup.gameConfigs = baseConfigs;
    setup.mods.clear();
    for (const auto& [name, hash] : theirs.mods) {
        const ModInfo* m = findMod(mods, name);
        if (m == nullptr) { why = "the host plays with the mod \"" + name + "\", which this machine has not"; return false; }
        if ((m->game ? netFileHash(m->dir + "/game.toml") : 0) != hash) { why = "the mod \"" + name + "\" is not the same on the two machines"; return false; }
        setup.mods.push_back(name);
        if (m->game) setup.gameConfigs.push_back(m->dir + "/game.toml");
    }
    return true;
}

// The data a level is made from, as `files` gives it (the mods' over the original's): NetContent::data.
inline std::vector<std::pair<std::string, std::uint64_t>> netDataOf(const dk2::data::DataFiles& files, const std::string& level) {
    const auto small = [](std::string s) { for (char& c : s) c = char(std::tolower(static_cast<unsigned char>(c))); return s; };
    std::vector<std::pair<std::string, std::uint64_t>> out;
    for (const std::string& name : files.list("Data/editor"))
        if (const std::string n = small(name); n.size() > 4 && n.compare(n.size() - 4, 4, ".kwd") == 0) out.push_back({n, netFileHash(files.path("Data/editor/" + name))});
    const std::string prefix = small(level);
    for (const std::string& name : files.list("Data/editor/maps"))  // <Level>.kwd, <Level>Map.kld, ... (not Level1's Level10...)
        if (const std::string n = small(name); !prefix.empty() && n.compare(0, prefix.size(), prefix) == 0 && !(n.size() > prefix.size() && std::isdigit(static_cast<unsigned char>(n[prefix.size()]))))
            out.push_back({"maps/" + n, netFileHash(files.path("Data/editor/maps/" + name))});
    std::sort(out.begin(), out.end());
    return out;
}
// Whether two sides have the same data; `why` names the first file that is not on both, or not the same.
inline bool netSameData(const std::vector<std::pair<std::string, std::uint64_t>>& mine, const std::vector<std::pair<std::string, std::uint64_t>>& theirs, std::string& why) {
    std::size_t a = 0, b = 0;
    while (a < mine.size() || b < theirs.size()) {
        if (b == theirs.size() || (a < mine.size() && mine[a].first < theirs[b].first)) { why = "the host has no " + mine[a].first + " (not the same game data, or another version of a mod)"; return false; }
        if (a == mine.size() || theirs[b].first < mine[a].first) { why = "this machine has no " + theirs[b].first + " (not the same game data, or another version of a mod)"; return false; }
        if (mine[a].second != theirs[b].second) { why = mine[a].first + " is not the same on the two machines (not the same game data, or another version of a mod)"; return false; }
        ++a;
        ++b;
    }
    return true;
}

// The host's side, a frame at a time: it waits on its port; whoever comes is told the game and answers -
// in, or why not (a mod it has not, another version). One who does not join is let go, `last` saying why.
// With `wanted` guests in (or begin() called with those there are: at least one) each is told to start
// with its side, and `setup` has the links.
struct NetHosting {
    std::shared_ptr<dk2::net::Socket> listener = std::make_shared<dk2::net::Socket>();  // on the port from first to last: the next to come waits in its queue
    std::shared_ptr<dk2::net::Socket> coming;  // one who has come and been told the game: their answer is awaited
    std::vector<std::shared_ptr<dk2::net::Socket>> guests;  // those in, in the order of their sides
    std::uint16_t port = 0;
    std::uint32_t wanted = 1;  // guests to wait for before the game starts by itself
    std::uint32_t delay = 0;   // ticks between a command given and played; 0: 4 for two, 6 with guests whose turns the host passes on
    std::string last;    // why the last one who came did not join
    std::string save;    // a saved game to go on with: its file, sent behind the setup (empty: a new game)

    bool listen(std::uint16_t onPort, std::string& error) {
        port = onPort;
        coming.reset();
        return listener->listen(port, error);
    }
    // One frame of waiting. True: the game starts (setup.netLinks and the rest are set).
    bool met(SessionSetup& setup, const NetContent& content) {
        for (std::size_t g = 0; g < guests.size();) {  // one who joined and went again before the start
            std::vector<dk2::net::Socket::Message> none;
            if (guests[g]->receive(none, 0)) { ++g; continue; }
            guests.erase(guests.begin() + std::ptrdiff_t(g));
            last = "a player who had joined left again";
        }
        if (coming == nullptr) {
            if (guests.size() >= dk2::net::kMaxSides - 1 || (coming = listener->acceptPeer()) == nullptr) return false;
            const std::shared_ptr<dk2::net::Socket>& socket = coming;
            if (setup.seed == 0) setup.seed = std::uint64_t(std::chrono::system_clock::now().time_since_epoch().count()) | 1u;
            std::ostringstream said;
            said << "flametal " << dk2::net::kProtocol << " " << dk2::game::kSimulationVersion << "\n"
                 << "level " << setup.level << "\nskirmish " << setup.skirmish << "\nallRooms " << setup.allRooms << "\nallComputers " << setup.allComputers
                 << "\nfog " << setup.fog << "\naiLevel " << setup.aiLevel << "\ngold " << setup.startGold << "\nmana " << setup.startMana << "\nseed " << setup.seed << "\nspeed " << setup.speed << "\n";
            if (!setup.teams.empty()) said << "teams " << setup.teams << "\n";
            for (const auto& [id, level] : setup.aiLevels) said << "aiFor " << id << " " << level << "\n";
            for (const auto& [id, name] : setup.factions) said << "faction " << id << " " << name << "\n";
            said << "configs " << content.configs << "\n";
            for (const auto& [name, hash] : content.mods) said << "mod " << hash << " " << name << "\n";
            for (const auto& [name, hash] : content.data) said << "data " << hash << " " << name << "\n";
            if (!save.empty()) said << "save " << save.size() << "\n";
            const std::string text = said.str();
            socket->send(dk2::net::kMessageSetup, text.data(), text.size());
            if (!save.empty()) socket->send(dk2::net::kMessageSave, save.data(), save.size());
        }
        std::vector<dk2::net::Socket::Message> got;
        const bool there = coming->receive(got, 1);
        if (!got.empty() || !there) {
            if (!got.empty() && got.front().kind == dk2::net::kMessageAccept) guests.push_back(coming);
            else
                last = got.empty() ? "they left before answering (another version of the game?)"
                       : got.front().kind == dk2::net::kMessageRefuse ? "their game says \"" + std::string(got.front().bytes.begin(), got.front().bytes.end()) + "\"" : "that was not a Flametal game";
            coming.reset();  // the wait goes on for another
        }
        return guests.size() >= wanted && begin(setup);
    }
    // The game starts with the guests there are (false: none). Each is told how many sides and which is its.
    bool begin(SessionSetup& setup) {
        if (guests.empty()) return false;
        setup.netTokens.clear();
        setup.netDelay = delay != 0 ? delay : guests.size() > 1 ? 6u : 4u;  // a guest's turn to another guest goes by the host: two hops
        std::random_device dice;
        for (std::size_t g = 0; g < guests.size(); ++g) {  // each its word: what it names itself by if its link drops
            setup.netTokens.push_back(std::uint64_t(dice()) << 32 | dice());
            const std::string word = std::to_string(guests.size() + 1) + " " + std::to_string(g + 1) + " " + std::to_string(setup.netTokens.back()) + " " + std::to_string(setup.netDelay);
            guests[g]->send(dk2::net::kMessageStart, word.data(), word.size());
        }
        setup.netLinks = guests;
        setup.netSide = 0;
        setup.netSides = std::uint32_t(guests.size()) + 1;
        setup.netListener = listener;  // the port stays open through the game, for a guest whose link drops
        coming.reset();
        return true;
    }
};
// The same in one call that waits (the command line): `waiting` is asked now and then, false gives up.
template <class Waiting>
bool hostNetGame(SessionSetup& setup, const NetContent& content, const std::string& save, std::uint16_t port, std::uint32_t guests, std::uint32_t delay, Waiting waiting,
                 std::string& error) {
    NetHosting hosting;
    hosting.delay = delay;
    hosting.save = save;
    hosting.wanted = std::clamp<std::uint32_t>(guests, 1, dk2::net::kMaxSides - 1);
    if (!hosting.listen(port, error)) return false;
    std::string told;
    std::size_t in = 0;
    while (!hosting.met(setup, content)) {
        if (hosting.last != told) std::fprintf(stderr, "NATIVE_NET someone came and did not join: %s - still waiting\n", (told = hosting.last).c_str());
        if (hosting.guests.size() != in) std::fprintf(stderr, "NATIVE_NET %zu of %u players have joined\n", in = hosting.guests.size(), hosting.wanted);
        if (!waiting()) { error = "no one joined"; return false; }
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    return true;
}
// The guest's answer to the host once it knows whether it can play that game: in (true), or `why` not -
// the host is told and goes on waiting for another.
inline void answerNetGame(SessionSetup& setup, bool in, const std::string& why) {
    if (setup.netLinks.empty()) return;
    if (in) setup.netLinks.front()->send(dk2::net::kMessageAccept, "", 0);
    else {
        setup.netLinks.front()->send(dk2::net::kMessageRefuse, why.data(), why.size());
        setup.netLinks.clear();
    }
}
// The guest's side, a frame at a time after it has answered "in": the host's word to begin, which says
// how many play and which side this is. 1: begin (setup.netSide, netSides set); 0: not yet; -1: the host is gone.
inline int startedNetGame(SessionSetup& setup) {
    if (setup.netLinks.empty()) return -1;
    std::vector<dk2::net::Socket::Message> got;
    const bool there = setup.netLinks.front()->receive(got, 1);
    if (got.empty()) return there ? 0 : -1;
    std::istringstream word(std::string(got.front().bytes.begin(), got.front().bytes.end()));
    std::uint32_t sides = 0, side = 0;
    if (got.front().kind != dk2::net::kMessageStart || !(word >> sides >> side >> setup.netToken >> setup.netDelay) || sides < 2 || sides > dk2::net::kMaxSides || side == 0 || side >= sides) return -1;
    setup.netSide = side;
    setup.netSides = sides;
    return 1;
}

// The guest's side: connects, and takes the game the host names into `setup` and what it plays with
// into `content`, and into `save` the file of a saved game the two go on with (empty: a new game). The
// caller turns those mods on and answers the host: answerNetGame().
inline bool joinNetGame(SessionSetup& setup, NetContent& content, std::string& save, const std::string& host, std::uint16_t port, std::string& error) {
    content = NetContent{};
    save.clear();
    std::size_t saveSize = 0;
    auto socket = std::make_shared<dk2::net::Socket>();
    if (!socket->connect(host, port, error)) return false;
    std::vector<dk2::net::Socket::Message> got;
    for (int waited = 0; got.empty(); ++waited) {
        if ((!socket->receive(got, 1) && got.empty()) || waited > 2000) { error = "the host did not say what is played"; return false; }
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    std::istringstream said(std::string(got.front().bytes.begin(), got.front().bytes.end()));
    std::string word;
    std::uint32_t protocol = 0, version = 0;
    said >> word >> protocol >> version;
    if (got.front().kind != dk2::net::kMessageSetup || word != "flametal") { error = "that is not a Flametal game"; return false; }
    if (protocol != dk2::net::kProtocol || version != dk2::game::kSimulationVersion) {
        error = "the host plays another version of the game (its rules " + std::to_string(version) + ", ours " + std::to_string(dk2::game::kSimulationVersion) + ")";
        const std::string theirs = "the other player has another version of the game (rules " + std::to_string(dk2::game::kSimulationVersion) + ")";
        socket->send(dk2::net::kMessageRefuse, theirs.data(), theirs.size());
        return false;
    }
    setup.teams.clear();
    setup.aiLevels.clear();
    setup.factions.clear();
    setup.computers.clear();
    for (std::string key; said >> key;) {
        if (key == "level") std::getline(said >> std::ws, setup.level);
        else if (key == "skirmish") said >> setup.skirmish;
        else if (key == "allRooms") said >> setup.allRooms;
        else if (key == "allComputers") said >> setup.allComputers;
        else if (key == "fog") said >> setup.fog;
        else if (key == "aiLevel") said >> setup.aiLevel;
        else if (key == "gold") said >> setup.startGold;
        else if (key == "mana") said >> setup.startMana;
        else if (key == "seed") said >> setup.seed;
        else if (key == "speed") said >> setup.speed;  // the host's: the game's pace is one
        else if (key == "teams") said >> setup.teams;
        else if (key == "configs") said >> content.configs;
        else if (key == "save") said >> saveSize;
        else if (key == "mod") { std::uint64_t hash = 0; std::string name; said >> hash; std::getline(said >> std::ws, name); content.mods.push_back({name, hash}); }
        else if (key == "data") { std::uint64_t hash = 0; std::string name; said >> hash; std::getline(said >> std::ws, name); content.data.push_back({name, hash}); }
        else if (key == "aiFor") { int id = 0, level = 0; said >> id >> level; setup.aiLevels.push_back({id, level}); }
        else if (key == "faction") { int id = 0; std::string name; said >> id; std::getline(said >> std::ws, name); setup.factions.push_back({id, name}); }
        else { std::string rest; std::getline(said, rest); }
    }
    if (setup.level.empty()) { error = "the host named no level"; return false; }
    if (saveSize != 0) {  // the saved game follows: a few megabytes, as fast as the line is
        got.clear();
        for (int waited = 0; got.empty(); ++waited) {
            if ((!socket->receive(got, 1) && got.empty()) || waited > 12000) { error = "the host's saved game did not come"; return false; }
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        if (got.front().kind != dk2::net::kMessageSave || got.front().bytes.size() != saveSize) { error = "the host's saved game did not come whole"; return false; }
        save.assign(got.front().bytes.begin(), got.front().bytes.end());
    }
    setup.netLinks = {std::move(socket)};
    setup.netHostAddress = host;
    setup.netHostPort = port;
    setup.netSide = 1;   // (the host's word to begin says which: startedNetGame)
    setup.netSides = 0;
    return true;
}

}  // namespace native_game
