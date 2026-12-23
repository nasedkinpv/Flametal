// A network game as the game itself plays it, with no window: a host's and a guest's GameSession in this
// one process, met through the real handshake (NetGame.h) over this machine's own sockets and driven by
// frames. net_check (tests/game_core) holds the lockstep; this holds what the client adds to it:
//   - two players with a mod of the host's: the guest plays with it, every tick's hash the same;
//   - a guest without that mod: refused by its name, the host told why and still waiting - the next
//     guest, who has it, joins that same host at once;
//   - the game saved by the host and gone on with by both from the save's tick, the same;
//   - a guest whose frames come once a second: stepped between its frames (GameSession::netStep, as the
//     player's thread does), the game keeps its pace.
//   net_session_check <game dir> <render config> <mods root> [scratch dir] [first port]
#include "GameSession.h"
#include "Mods.h"
#include "NetGame.h"
#include "SaveGame.h"

#include <atomic>
#include <chrono>
#include <cstdio>
#include <fstream>
#include <mutex>
#include <string>
#include <thread>

#define CHECK(c) do { if (!(c)) { std::fprintf(stderr, "FAIL %s:%d %s\n", __FILE__, __LINE__, #c); return 1; } } while (0)

namespace {

using native_game::GameSession;
using native_game::SessionSetup;

std::uint16_t nextPort = 47750;

// The two meet as the game's players do: the host waiting on a port, the guest joining from a thread of
// its own (its side of the handshake waits on the host's). True: both are in and told to begin. Else
// `refused` is why the guest did not join (its own words) and `told` what the host was told.
struct Meeting {
    SessionSetup host, guest;
    std::string guestSave, refused, told;
};
// `waiting`: a host already waiting on its port (one guest after another); null: a new one.
bool meet(Meeting& m, const native_game::NetContent& content, const std::vector<native_game::ModInfo>& guestMods, const std::string& save,
          const std::string& scratch, native_game::NetHosting* waiting = nullptr) {
    native_game::NetHosting fresh;
    native_game::NetHosting& hosting = waiting != nullptr ? *waiting : fresh;
    hosting.save = save;
    hosting.last.clear();
    std::string error;
    std::uint16_t port = hosting.port;
    for (int tries = 0; waiting == nullptr && tries < 50 && !hosting.listen(port = nextPort++, error); ++tries) {}
    std::atomic<int> guest{0};  // 1: in and begun, -1: not joined
    std::thread joining([&] {
        native_game::NetContent theirs;
        if (!native_game::joinNetGame(m.guest, theirs, m.guestSave, "127.0.0.1", port, m.refused)) { guest = -1; return; }
        bool in = true;
        if (!m.guestSave.empty()) {  // the host's saved game: kept as a file of this side's and its setup taken, as the player does
            const std::string path = scratch + "/net_session_check_joined.dk2save";
            std::ofstream(path, std::ios::binary) << m.guestSave;
            native_game::SaveGame load;
            in = load.read(path, m.refused);
            if (in) { m.guest.restore(load.setup); m.guest.level = load.level; }
        }
        in = in && native_game::netTakeContent(guestMods, {}, theirs, m.guest, m.refused);
        native_game::answerNetGame(m.guest, in, m.refused);
        int word = 0;
        for (int waited = 0; in && word == 0 && waited < 4000; ++waited) {
            word = native_game::startedNetGame(m.guest);
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        guest = in && word > 0 ? 1 : -1;
    });
    bool begun = false;
    for (int waited = 0; waited < 4000 && !begun && !(guest == -1 && !hosting.last.empty()); ++waited) {
        begun = hosting.met(m.host, content);
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    joining.join();
    m.told = hosting.last;
    return begun && guest == 1;
}

// `frames` frames of both sessions at 60 a second of the game's clock (the guest's only every `guestEvery`th).
bool play(GameSession& host, GameSession& guest, int frames, double& now, std::mutex* guestHeld = nullptr, std::atomic<double>* clock = nullptr, int guestEvery = 1) {
    DK2MInputState input{};
    input.flags = DK2M_INPUT_ACTIVE;
    std::string error;
    for (int i = 0; i < frames; ++i) {
        now += 1.0 / 60.0;
        if (clock != nullptr) *clock = now;
        input.sequence += 2;
        GameSession::Frame out;
        if (host.input(input, 1, now).flow != GameSession::Flow::Running || !host.frame(1, now, out, error)) return false;
        if (i % guestEvery == 0) {
            std::unique_lock<std::mutex> hold;
            if (guestHeld != nullptr) hold = std::unique_lock<std::mutex>(*guestHeld);
            GameSession::Frame theirs;
            if (guest.input(input, 1, now).flow != GameSession::Flow::Running || !guest.frame(1, now, theirs, error)) return false;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(1));  // the sockets' and the stepping thread's time
    }
    return true;
}

}  // namespace

int main(int argc, char** argv) {
    if (argc < 4) { std::fprintf(stderr, "usage: %s <game dir> <render config> <mods root> [scratch dir] [first port]\n", argv[0]); return 2; }
    const std::string scratch = argc > 4 ? argv[4] : "/tmp";
    if (argc > 5) nextPort = std::uint16_t(std::atoi(argv[5]));
    dk2::data::DataFiles files(argv[1]);
    native_game::Audio audio;  // never started: silent
    native_game::Sounds sounds(audio, files);
    native_game::CampaignProgress campaign(scratch + "/net_session_check_campaign.txt");
    native_render_layer::Options layer;
    layer.lighting = true;
    layer.streamDrawsTerrain = false;
    layer.configs.push_back(argv[2]);
    const native_game::SessionHost shell{files, sounds, campaign, layer, 1280, 960, 3, false, {}, nullptr, {}, {}, {}};
    const std::vector<native_game::ModInfo> mods = native_game::scanMods({argv[3]});
    const char* const kMod = "plague-doctor";  // a content mod with a game.toml: a new creature
    CHECK(native_game::findMod(mods, kMod) != nullptr && native_game::findMod(mods, kMod)->game);
    std::string error;
    SessionSetup base;
    base.level = "Small";
    base.skirmish = base.allRooms = base.allComputers = true;
    base.seed = 7;
    const std::string saved = scratch + "/net_session_check.dk2save";
    std::uint64_t savedTick = 0;

    {  // Two players, the host's mod the game's.
        Meeting m;
        m.host = base;
        m.host.mods = {kMod};
        m.host.gameConfigs = {native_game::findMod(mods, kMod)->dir + "/game.toml"};
        CHECK(meet(m, native_game::netContentOf(mods, m.host.mods, {}), mods, {}, scratch));
        CHECK(m.guest.level == "Small" && m.guest.seed == 7 && m.guest.mods == m.host.mods && m.guest.gameConfigs == m.host.gameConfigs);
        CHECK(m.host.netSides == 2 && m.guest.netSides == 2 && m.host.netSide == 0 && m.guest.netSide == 1 && m.guest.netToken != 0);
        std::unique_ptr<GameSession> host = GameSession::start(shell, m.host, std::nullopt, error);
        std::unique_ptr<GameSession> guest = GameSession::start(shell, m.guest, std::nullopt, error);
        if (!host || !guest) { std::fprintf(stderr, "FAIL start: %s\n", error.c_str()); return 1; }
        double now = 0;
        CHECK(play(*host, *guest, 600, now));
        const GameSession::NetState a = host->netState(), b = guest->netState();
        CHECK(a.sides == 2 && b.sides == 2 && host->world().tick > 150 && guest->world().tick > 150);
        CHECK(a.desync == ~0ull && b.desync == ~0ull && a.hashes > 140 && b.hashes > 140);
        std::printf("net session: two players with the host's mod - tick %llu and %llu, %llu hashes the same\n",
                    static_cast<unsigned long long>(host->world().tick), static_cast<unsigned long long>(guest->world().tick), static_cast<unsigned long long>(a.hashes));
        CHECK(host->save(saved, error));
        savedTick = host->world().tick;
    }
    {  // A guest that has not the host's mod.
        Meeting m;
        m.host = base;
        m.host.mods = {kMod};
        native_game::NetHosting hosting;
        CHECK(hosting.listen(nextPort++, error));
        const bool met = meet(m, native_game::netContentOf(mods, m.host.mods, {}), {}, {}, scratch, &hosting);
        CHECK(!met && m.refused.find(kMod) != std::string::npos && m.told.find(kMod) != std::string::npos && m.host.netSides == 0);
        std::printf("net session: a guest without the mod is refused - \"%s\"\n", m.refused.c_str());
        // ... and the next to come, who has it, joins the same host at once (its port open all the while).
        Meeting next;
        next.host = m.host;
        CHECK(meet(next, native_game::netContentOf(mods, m.host.mods, {}), mods, {}, scratch, &hosting) && next.host.netSides == 2 && next.guest.mods == m.host.mods);
        std::printf("net session: the next guest joins the same host\n");
        // The game's data: each side names its files' hashes; a file not the same, or on one side only, is named.
        native_game::NetContent mine = native_game::netContentOf(mods, {}, {});
        mine.data = native_game::netDataOf(files, "Small");
        std::vector<std::pair<std::string, std::uint64_t>> other = mine.data;
        std::string why;
        CHECK(mine.data.size() > 10 && native_game::netSameData(mine.data, other, why));
        for (auto& [name, hash] : other)
            if (name == "creatures.kwd") ++hash;
        CHECK(!native_game::netSameData(mine.data, other, why) && why.find("creatures.kwd is not the same") == 0);
        other = mine.data;
        other.erase(other.begin());
        CHECK(!native_game::netSameData(mine.data, other, why) && why.find("the host has no " + mine.data.front().first) == 0);
        std::printf("net session: the game's data is compared by file (%zu files for Small) - \"%s\"\n", mine.data.size(), why.c_str());
    }
    {  // The saved game gone on with by both.
        Meeting m;
        native_game::SaveGame load;
        CHECK(load.read(saved, error) && load.tick == savedTick && !load.snapshot.empty());
        m.host.restore(load.setup);
        m.host.level = load.level;
        std::ifstream file(saved, std::ios::binary);
        const std::string bytes((std::istreambuf_iterator<char>(file)), {});
        CHECK(meet(m, native_game::netContentOf(mods, m.host.mods, {}), mods, bytes, scratch) && m.guestSave == bytes);
        native_game::SaveGame theirs;
        CHECK(theirs.read(scratch + "/net_session_check_joined.dk2save", error));
        std::unique_ptr<GameSession> host = GameSession::start(shell, m.host, std::move(load), error);
        std::unique_ptr<GameSession> guest = GameSession::start(shell, m.guest, std::move(theirs), error);
        if (!host || !guest) { std::fprintf(stderr, "FAIL load: %s\n", error.c_str()); return 1; }
        CHECK(host->world().tick == savedTick && guest->world().tick == savedTick);
        double now = 0;
        CHECK(play(*host, *guest, 300, now));
        const GameSession::NetState a = host->netState(), b = guest->netState();
        CHECK(host->world().tick > savedTick + 60 && guest->world().tick > savedTick + 60 && a.desync == ~0ull && b.desync == ~0ull && a.hashes > 50);
        std::printf("net session: the saved game gone on with from tick %llu to %llu, %llu hashes the same\n", static_cast<unsigned long long>(savedTick),
                    static_cast<unsigned long long>(host->world().tick), static_cast<unsigned long long>(a.hashes));
    }
    {  // A guest with a frame a second, stepped between its frames.
        Meeting m;
        m.host = base;
        CHECK(meet(m, native_game::netContentOf(mods, {}, {}), mods, {}, scratch));
        std::unique_ptr<GameSession> host = GameSession::start(shell, m.host, std::nullopt, error);
        std::unique_ptr<GameSession> guest = GameSession::start(shell, m.guest, std::nullopt, error);
        if (!host || !guest) { std::fprintf(stderr, "FAIL start: %s\n", error.c_str()); return 1; }
        std::mutex held;
        std::atomic<double> clock{0};
        std::atomic<bool> stepping{true};
        std::thread stepper([&] {  // the player's thread (HostPlayer.h), here
            while (stepping) {
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
                const std::lock_guard<std::mutex> hold(held);
                guest->netStep(clock);
            }
        });
        double now = 0;
        const bool played = play(*host, *guest, 900, now, &held, &clock, 60);  // 15 s of the game's clock, 15 frames of the guest's
        stepping = false;
        stepper.join();
        const GameSession::NetState a = host->netState();
        CHECK(played && a.desync == ~0ull && guest->netState().desync == ~0ull);
        CHECK(host->world().tick > 250);  // 300 at full pace; a game waiting on the guest's frames makes about 100
        std::printf("net session: a guest with a frame a second - the host at tick %llu after 15 s (300 is full pace), %llu hashes the same\n",
                    static_cast<unsigned long long>(host->world().tick), static_cast<unsigned long long>(a.hashes));
    }
    std::printf("net session check: ok\n");
    return 0;
}
