#pragma once
// The life of each computer keeper's dungeon, watched from outside the
// simulation (it changes nothing): where its creatures went (job starts),
// how they felt and what they grumbled about (creature-seconds with an anger
// reason past their unhappy line), what it researched and when, the tasks
// its computer began and why its attack was held. game_ai_match prints it,
// the live window shows it (GameSession, F2).
//
//   DungeonLog log;  log.start(world, defs);
//   each tick, or each frame after the world stepped: log.observe(world, simulation);
#include "dk2_data/Definitions.h"
#include "dk2_game/Simulation.h"
#include "dk2_game/World.h"

#include <algorithm>
#include <cstdint>
#include <map>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace native_game {

const char* jobName(dk2::game::JobKind k);
const char* angerName(int reason);
const char* taskName(dk2::game::ComputerKeeper::Task t);
const char* holdName(dk2::game::ComputerKeeper::Hold h);

class DungeonLog {
public:
    struct Keeper {
        std::map<std::string, int> went;                  // job starts by job
        std::map<std::string, std::uint64_t> grumbled;    // creature-seconds by anger reason
        std::uint64_t mood[3] = {};                       // creature-seconds happy, unhappy, angry
        std::vector<std::pair<std::string, double>> researched;  // name, minute
        std::map<std::string, int> tasks;                 // computer tasks begun
        std::map<std::string, int> decided;               // why it set out to do things (numbers left out)
        std::string why;                                  // the last of them, as it stands
        std::map<std::string, std::uint64_t> held;        // seconds by attack hold reason
        std::set<std::string> known;                      // available at the start or since
        dk2::game::ComputerKeeper::Task task = dk2::game::ComputerKeeper::Task::Choose;
    };

    // The computer keepers of `world` (those with their computer on now).
    void start(const dk2::game::World& world, const dk2::data::GameDefinitions& defs);
    void observe(const dk2::game::World& world, const dk2::game::Simulation& sim);
    const std::map<int, Keeper>& keepers() const { return keepers_; }

    // The biggest entries of a count map, "a 3 b 2"; "-" when empty.
    template <class M> static std::string top(const M& m, std::size_t n = 99);

private:
    void lookResearch(const dk2::game::World& world, bool atStart);
    const dk2::data::GameDefinitions* defs_ = nullptr;
    std::map<int, Keeper> keepers_;
    std::map<dk2::game::EntityId, dk2::game::JobKind> lastJob_;
    std::uint64_t lastTick_ = 0;
};

template <class M> std::string DungeonLog::top(const M& m, std::size_t n) {
    std::vector<std::pair<std::uint64_t, std::string>> v;
    for (const auto& [k, c] : m) v.push_back({std::uint64_t(c), k});
    std::sort(v.rbegin(), v.rend());
    std::string out;
    for (std::size_t i = 0; i < v.size() && i < n; ++i) out += (out.empty() ? "" : " ") + v[i].second + " " + std::to_string(v[i].first);
    return out.empty() ? "-" : out;
}

}  // namespace native_game
