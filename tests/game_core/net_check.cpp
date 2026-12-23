// The lockstep (dk2_net/Lockstep.h) as a standing check: several simulations of one level in this one
// process, each a side with its own world, linked over this machine's own sockets, each giving orders
// of its own by its own dice. What must hold:
//   two sides        - every tick's state hash the same on both;
//   a spoilt state   - a coin added outside the commands on one side is a desync at the next tick, on both;
//   three sides      - the same through the host's passing on of turns; one guest leaves (says so) and
//                      the two go on at once, the same;
//   a dropped link   - a guest's link cut without a word: the game waits, the guest comes back by its
//                      word, the turns are sent again and the game goes on, the same; cut for good: the
//                      guest is gone after the wait and the host goes on;
//   a pause          - a side's word holds every side's ticks and its word lets them go, at one tick;
//   an order's way   - an order given is known to its giver at once and to both while it crosses (what a
//                      saved game keeps), and to no one once played.
// Usage: net_check <game dir> [first port]   (ports from 47700 by default)
#include "dk2_data/Definitions.h"
#include "dk2_data/Level.h"
#include "dk2_game/Simulation.h"
#include "dk2_game/World.h"
#include "dk2_net/Lockstep.h"

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <random>
#include <string>
#include <thread>
#include <vector>

using namespace dk2;

namespace {

data::GameDefinitions defs;
data::LevelData level;
std::uint16_t nextPort = 47700;
int failures = 0;

void expect(bool ok, const char* what) {
    std::printf("  %s: %s\n", ok ? "ok" : "FAILED", what);
    failures += !ok;
}

struct Side {
    game::World world;
    std::unique_ptr<game::Simulation> sim;
    std::unique_ptr<net::Lockstep> net;
    std::mt19937_64 dice;
    game::PlayerId keeper = 0;
    std::uint32_t words[net::kMaxSides] = {};
    bool paused = false, pausedBy[net::kMaxSides] = {};
};

// `sides` sides of one game, linked as the game links them: the host listening, each guest connected.
struct Game {
    std::vector<std::unique_ptr<Side>> sides;
    std::shared_ptr<net::Socket> listener;
    std::vector<std::uint64_t> tokens;
    std::uint16_t port = 0;

    bool start(std::uint32_t count, double hold) {
        std::string error;
        listener = std::make_shared<net::Socket>();
        for (int tries = 0; tries < 50 && !listener->listen(port = nextPort++, error); ++tries) {}
        std::vector<std::shared_ptr<net::Socket>> hostLinks, guestLinks;
        for (std::uint32_t g = 1; g < count; ++g) {
            auto guest = std::make_shared<net::Socket>();
            if (!guest->connect("127.0.0.1", port, error)) { std::printf("  %s\n", error.c_str()); return false; }
            std::shared_ptr<net::Socket> came;
            for (int tries = 0; tries < 500 && !(came = listener->acceptPeer()); ++tries) std::this_thread::sleep_for(std::chrono::milliseconds(2));
            if (!came) return false;
            hostLinks.push_back(came);
            guestLinks.push_back(guest);
            tokens.push_back(1000 + g);
        }
        for (std::uint32_t s = 0; s < count; ++s) {
            auto side = std::make_unique<Side>();
            if (!game::World::fromLevel(defs, level, side->world, error)) { std::printf("  %s\n", error.c_str()); return false; }
            std::vector<game::PlayerId> keepers;
            for (game::Player& p : side->world.players)
                if (p.id >= game::kFirstKeeper) { p.computer.on = true; keepers.push_back(p.id); }
            side->keeper = keepers[s % keepers.size()];
            side->world.skirmish = true;
            side->sim = std::make_unique<game::Simulation>(defs, side->world, 7);
            side->sim->balance().everythingAvailable = true;
            side->dice.seed(std::random_device{}());
            side->net = s == 0 ? std::make_unique<net::Lockstep>(hostLinks, 0u, count, 4u)
                               : std::make_unique<net::Lockstep>(std::vector<std::shared_ptr<net::Socket>>{guestLinks[s - 1]}, s, count, 4u);
            side->net->rejoin(s == 0 ? listener : nullptr, s == 0 ? tokens : std::vector<std::uint64_t>{}, "127.0.0.1", port, s == 0 ? 0 : tokens[s - 1], hold);
            sides.push_back(std::move(side));
        }
        for (auto& side : sides) side->net->begin(side->world.tick, side->sim->stateHash());
        return true;
    }
    // Every side still here takes its turns and runs a tick if it may; false when none could.
    bool step() {
        bool any = false;
        for (auto& side : sides) {
            if (!side || !side->net->pump() || !side->net->ready()) continue;
            if (side->dice() % 6 == 0) {  // an order of its own
                game::Command c;
                c.player = side->keeper;
                c.x = std::int32_t(side->dice() % std::uint64_t(side->world.width));
                c.y = std::int32_t(side->dice() % std::uint64_t(side->world.height));
                c.kind = side->dice() % 3 == 0 ? game::Command::Kind::UntagDig : game::Command::Kind::TagDig;
                side->net->submit(c);
            }
            side->net->play(*side->sim, side->words);
            for (std::uint32_t s = 0; s < side->net->sides(); ++s)
                if (side->words[s] & net::kControlPause) side->pausedBy[s] = (side->words[s] & net::kControlPaused) != 0;
            side->paused = false;
            for (std::uint32_t s = 0; s < side->net->sides(); ++s) side->paused = side->paused || (side->pausedBy[s] && !side->net->gone(s));
            if (side->paused) { side->net->ran(0); any = true; continue; }
            side->sim->tick();
            side->net->ran(side->sim->stateHash());
            any = true;
        }
        return any;
    }
    // Steps until side `who` is at `tick` (false: it did not get there in `seconds`).
    bool until(std::size_t who, std::uint64_t tick, double seconds = 20) {
        const auto began = std::chrono::steady_clock::now();
        while (sides[who] && sides[who]->world.tick < tick) {
            if (!step()) std::this_thread::sleep_for(std::chrono::milliseconds(1));
            if (std::chrono::duration<double>(std::chrono::steady_clock::now() - began).count() > seconds) return false;
        }
        return true;
    }
    bool same() const {
        for (const auto& side : sides)
            if (side && side->net->desyncTick() != ~0ull) return false;
        return true;
    }
};

}  // namespace

int main(int argc, char** argv) {
    if (argc < 2) { std::fprintf(stderr, "usage: %s <game dir> [first port]\n", argv[0]); return 2; }
    if (argc > 2) nextPort = std::uint16_t(std::atoi(argv[2]));
    const std::string editor = std::string(argv[1]) + "/Data/editor", maps = editor + "/maps";
    std::string error;
    data::GameDefinitions base;
    if (!base.load(editor, error) || !level.load(maps, "Caverns", error) || !level.definitions(maps, base, defs, error)) { std::fprintf(stderr, "%s\n", error.c_str()); return 1; }

    std::printf("two sides, 600 ticks, each side's own orders\n");
    {
        Game g;
        expect(g.start(2, 0) && g.until(0, 600) && g.until(1, 600), "both reach tick 600");
        expect(g.same() && g.sides[0]->net->hashesCompared() >= 590, "every tick's hash the same");
    }
    std::printf("a state spoilt on one side about tick 100\n");
    {
        Game g;
        bool ok = g.start(2, 0) && g.until(0, 100) && g.until(1, 100);
        const std::uint64_t spoilt = ok ? g.sides[1]->world.tick : 0;  // (the hash of the state at this tick has gone out already)
        if (ok) g.sides[1]->world.player(g.sides[1]->keeper)->gold += 1;
        g.until(0, spoilt + 30, 5);
        g.until(1, spoilt + 30, 5);
        expect(ok && g.sides[0]->net->desyncTick() == spoilt + 1 && g.sides[1]->net->desyncTick() == spoilt + 1, "both name the next tick as the desync");
    }
    std::printf("three sides; a guest leaves at tick 200\n");
    {
        Game g;
        expect(g.start(3, 5) && g.until(0, 200) && g.until(1, 200) && g.until(2, 200), "three reach tick 200");
        expect(g.same(), "every tick's hash the same on the three");
        g.sides[2].reset();  // says it leaves (Lockstep's end)
        const auto began = std::chrono::steady_clock::now();
        expect(g.until(0, 400) && g.until(1, 400), "the two go on to tick 400");
        expect(std::chrono::duration<double>(std::chrono::steady_clock::now() - began).count() < 4.0, "at once: not after the wait for a dropped link");
        expect(g.same() && g.sides[0]->net->gone(2) && g.sides[1]->net->gone(2), "the same on both, each knowing the third gone");
    }
    std::printf("three sides; a guest's link cut at tick 150 and taken up again\n");
    {
        Game g;
        bool ok = g.start(3, 20) && g.until(0, 150) && g.until(1, 150) && g.until(2, 150);
        expect(ok, "three reach tick 150");
        g.sides[2]->net->cutLinks();
        expect(g.until(0, 400, 30) && g.until(1, 400, 30) && g.until(2, 400, 30), "the three go on to tick 400 after it comes back");
        expect(g.same() && !g.sides[0]->net->gone(2), "every hash the same, the guest still in");
    }
    std::printf("two sides; the guest's link cut for good at tick 100\n");
    {
        Game g;
        bool ok = g.start(2, 2) && g.until(0, 100) && g.until(1, 100);
        g.sides[1].reset();
        const std::uint64_t at = g.sides[0]->world.tick;
        for (int k = 0; k < 400 && g.sides[0]->net->pump(); ++k) std::this_thread::sleep_for(std::chrono::milliseconds(10));
        expect(ok && g.sides[0]->net->others() == 0 && g.sides[0]->world.tick <= at + 8, "the host is alone, and ran no further than the turns it had");
    }
    std::printf("a pause: one side's word holds both, its word lets them go\n");
    {
        Game g;
        bool ok = g.start(2, 0) && g.until(0, 60) && g.until(1, 60);
        g.sides[1]->net->control(net::kControlPause | net::kControlPaused);
        for (int k = 0; k < 400; ++k) { if (!g.step()) std::this_thread::sleep_for(std::chrono::milliseconds(1)); }
        const std::uint64_t a = g.sides[0]->world.tick, b = g.sides[1]->world.tick;
        expect(ok && a == b && g.sides[0]->paused && g.sides[1]->paused && a < 80, "both stand at one tick");
        g.sides[1]->net->control(net::kControlPause);
        expect(g.until(0, a + 100) && g.until(1, a + 100) && g.same(), "both go on, the same");
    }
    std::printf("an order on its way is known until it is played (a saved game keeps it)\n");
    {
        Game g;
        bool ok = g.start(2, 0) && g.until(0, 40) && g.until(1, 40);
        game::Command order;
        order.kind = game::Command::Kind::PlayOn;  // (one the sides' own dice never give)
        order.player = g.sides[0]->keeper;
        const auto count = [&](std::size_t side) {
            int n = 0;
            for (const game::Command& c : g.sides[side]->net->waiting()) n += c.kind == game::Command::Kind::PlayOn;
            return n;
        };
        g.sides[0]->net->submit(order);
        expect(ok && count(0) == 1 && count(1) == 0, "the giver knows it at once");
        const std::uint64_t given = g.sides[0]->world.tick;
        g.until(0, given + 2);
        g.until(1, given + 2);
        expect(count(0) == 1 && count(1) == 1, "both know it while it crosses, once each");
        g.until(0, given + 12);
        g.until(1, given + 12);
        expect(count(0) == 0 && count(1) == 0 && g.same(), "played: no longer waiting, the states the same");
    }
    std::printf(failures == 0 ? "net check: ok\n" : "net check: %d FAILED\n", failures);
    return failures == 0 ? 0 : 1;
}
