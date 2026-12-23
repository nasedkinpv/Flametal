#pragma once
// Fixed-step game simulation over a World: queued player commands, then the
// systems of Systems.h in a fixed order. Clock.h converts between native
// simulation ticks and the original's slower rule turns.
#include "dk2_game/GameOverrides.h"
#include "dk2_game/ModDefinitions.h"
#include "dk2_game/Systems.h"

#include <algorithm>
#include <cstdint>
#include <functional>
#include <string_view>
#include <unordered_map>
#include <string>
#include <vector>

namespace dk2::game {

// Bump whenever a rules change can make an old command log play differently.
inline constexpr std::uint32_t kSimulationVersion = 34;

struct Command {
    // PressButton: the player picked a panel button (x = button type as in
    // ScriptState::Button, room = its id); scripts may wait for it.
    // CastSpell: room = KeeperSpells.kwd id; CancelCallToArms takes the banner down.
    enum class Kind : std::uint8_t {
        TagDig, UntagDig, PlaceRoom, SellRoom, PressButton, PickUp, Drop, Slap, CastSpell, CancelCallToArms,
        PlaceDoor, PlaceTrap, SellDefence,  // room = Doors/Traps.kwd id
        ToggleDoorLock,                     // its own door at x, y: locked keeps its creatures out too
        ToggleRoomSwitch,                   // its room's switch on tile x, y: a prison's bolt (0x7C), a casino's lever (0x71)
        // The creature it possesses (Possession): x forward and y sideways in
        // thousandths of its speed, room its heading (65536 = a full turn);
        // a strike at what is in front; leaving the body; one of its own
        // spells (room = its slot, 0..2).
        SteerPossessed, StrikePossessed, EndPossession, CastPossessed,
        PickUpCreature, // from the panel; x = id (not a map visibility check)
        MapPickCreature, MapSlapCreature, // x = rendered entity id; revalidate in the world at execution
        PickUpGround, // tile pickup without implicitly selecting a creature on the same slab
        MapCastSpell, // x = the creature under the hand, room = KeeperSpells.kwd id; cast at its tile, on it
        PlayOn,       // the keeper has won and stays in the level (NATIVE: endless): playing again, the win kept
        JailBreakPossessed  // the possessed creature's "Pick Lock/Disarm/Jailbreak" (NUM 0, action 0x88): the prison ahead
    } kind = Kind::TagDig;
    PlayerId player = 0;
    std::int32_t x = 0, y = 0;
    std::uint16_t room = 0;  // PlaceRoom: Rooms.kwd id
};


struct NeedTrace;
struct WorkerTrace;

class Simulation {
public:
    static constexpr int kTicksPerSecond = dk2::game::kTicksPerSecond;

    Simulation(const data::GameDefinitions& defs, World& world, std::uint64_t seed,
               const GameOverrides& overrides = {});
    // Override names that matched nothing (variables and creature fields).
    const std::vector<std::string>& unknownOverrides() const { return unknownOverrides_; }

    // Commands apply at the start of the next tick, in submission order.
    void submit(const Command& command) { (divert_ != nullptr ? *divert_ : pending_).push_back(command); }
    // A game over the network (dk2_net/Lockstep.h): what is submitted goes to `to` instead - to be sent, and
    // played on both sides a few ticks later with play(); advance() asks `gate` before each tick (false: not
    // yet - the other side's commands for it have not come) and calls `ticked` after a tick that ran.
    void divert(std::vector<Command>* to) { divert_ = to; }
    void play(const Command& command) { pending_.push_back(command); }
    std::function<int()> gate;  // 1: run the tick; 0: not yet (the time is owed); -1: the step passes with no tick
    std::function<void()> ticked;
    // Every command as it is applied, with its tick: replaying them from the
    // same level, seed and setup gives the same game (saves, replays).
    struct LoggedCommand { std::uint64_t tick = 0; Command command; };
    void setLog(std::vector<LoggedCommand>* log) { log_ = log; }

    // `more`: commands given and not yet with the simulation (a network game's, on their way through the
    // lockstep): kept with the waiting ones, so a loaded game plays them at its first tick.
    std::string snapshot(const std::vector<Command>* more = nullptr) const;
    bool restoreSnapshot(std::string_view bytes, std::uint64_t expectedTick);
    // FNV-1a 64 of the game's state as two machines playing the same commands must have it alike: the
    // world as a save writes it, without what a host drains at its own pace (the effects, sounds, notices
    // and script events set off for it to show) and without the clock's remainder and the commands waiting.
    std::uint64_t stateHash() const;

    // Optional traces of this tick: the needs considered, the workers' decisions.
    void tick(NeedTrace* needs = nullptr, WorkerTrace* workers = nullptr);
    // Each system's time over the ticks run while set (game_ai_match --crowd): presentation of cost only,
    // nothing of the state. Per system: the total and the worst tick, in milliseconds.
    struct SystemTimes { std::vector<std::string> names; std::vector<double> total, worst; std::vector<std::uint64_t> worstTick; };
    SystemTimes* systemTimes = nullptr;
    // Runs as many whole ticks as `seconds` (plus the carried remainder) covers;
    // returns how many ran. `maxTicks` bounds catch-up after a stall.
    int advance(double seconds, int maxTicks = 10);
    // Fraction of the next tick already elapsed, for interpolating between
    // Creature::previous and Creature::position when rendering.
    double alpha() const { return std::min(carry_, 1.0); }

    const CreatureStats& stats(std::uint16_t creatureDefinition, int level = 1) const {
        return stats_.of(creatureDefinition, level);
    }
    const TerrainRules& rules() const { return rules_; }
    const Balance& balance() const { return balance_; }
    Balance& balance() { return balance_; }  // tools, sandbox and mod overrides
    // What the systems run with, for tools and checks calling one directly.
    SystemContext context() { return {defs_, world_, rules_, paths_, balance_, stats_}; }
    // Gold into a keeper's stores (scripts, cheats); returns what did not fit.
    std::int32_t addGold(PlayerId player, std::int32_t amount);

private:
    void apply(SystemContext& ctx, const Command& command);

    std::vector<std::string> unknownOverrides_;  // first: filled while balance_ is built
    const data::GameDefinitions& defs_;
    World& world_;
    TerrainRules rules_;
    Pathfinder paths_;
    Balance balance_;
    CreatureStatsTable stats_;
    std::vector<Command> pending_;
    std::vector<Command>* divert_ = nullptr;
    std::vector<LoggedCommand>* log_ = nullptr;
    double carry_ = 0.0;
};

}  // namespace dk2::game
