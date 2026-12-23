#include "DungeonLog.h"

#include <algorithm>

namespace native_game {

namespace game = dk2::game;
namespace data = dk2::data;

const char* jobName(game::JobKind k) {
    using J = game::JobKind;
    switch (k) {
    case J::Train: return "train";
    case J::Research: return "research";
    case J::Manufacture: return "manufacture";
    case J::Pray: return "pray";
    case J::Gamble: return "gamble";
    case J::Guard: return "guard";
    case J::Torture: return "torture";
    case J::Explore: return "explore";
    case J::Sleep: return "sleep";
    case J::Sulk: return "sulk";
    case J::AttackRoom: return "attack-room";
    case J::AttackWall: return "attack-wall";
    case J::Steal: return "steal";
    case J::Escape: return "escape";
    case J::Eat: return "eat";
    case J::Fight: return "fight";
    case J::Flee: return "flee";
    case J::CallToArms: return "call-to-arms";
    case J::None: return "idle";
    case J::Leave: return "leave";
    case J::ClaimLair: return "claim-lair";
    case J::CollectPay: return "payday";
    case J::Need: return "need";  // a mod's own (Needs.h)
    default: return "other";
    }
}

const char* angerName(int r) {
    static const char* kNames[] = {"general", "no food", "no lair", "no work", "no pay", "other"};
    return r >= 0 && r < 6 ? kNames[r] : "?";
}

const char* taskName(game::ComputerKeeper::Task t) {
    static const char* kNames[] = {"choose", "find site", "dig room", "place room", "gold", "tunnel", "attack"};
    return kNames[std::min<int>(int(t), 6)];
}

const char* holdName(game::ComputerKeeper::Hold h) {
    static const char* kNames[] = {"-", "never", "cooldown", "banner", "rooms", "few", "levels", "stronger", "no way"};
    return kNames[std::min<int>(int(h), 8)];
}

namespace {
const std::pair<data::DefinitionKind, data::AvailabilityKind> kResearchable[] = {
    {data::DefinitionKind::Rooms, data::AvailabilityKind::Room},
    {data::DefinitionKind::KeeperSpells, data::AvailabilityKind::Spell},
    {data::DefinitionKind::Traps, data::AvailabilityKind::Trap},
    {data::DefinitionKind::Doors, data::AvailabilityKind::Door}};
}  // namespace

void DungeonLog::start(const game::World& world, const data::GameDefinitions& defs) {
    defs_ = &defs;
    keepers_.clear();
    lastJob_.clear();
    lastTick_ = world.tick;
    for (const game::Player& p : world.players)
        if (p.computer.on) keepers_[p.id];
    lookResearch(world, true);
}

void DungeonLog::lookResearch(const game::World& world, bool atStart) {
    if (defs_ == nullptr) return;
    for (auto& [id, k] : keepers_)
        for (const auto& [bank, kind] : kResearchable)
            for (const data::Definition& d : defs_->bank(bank).all())
                if (data::availabilityOf(world.availability, kind, std::uint16_t(id), d.id) == data::AvailabilityValue::Available &&
                    k.known.insert(d.name).second && !atStart)
                    k.researched.push_back({d.name, double(world.tick) / game::kTicksPerSecond / 60});
}

void DungeonLog::observe(const game::World& world, const game::Simulation& sim) {
    // Whole seconds since the last look (a frame may step several ticks):
    // what is counted per second counts that many.
    const std::uint64_t seconds = world.tick / game::kTicksPerSecond - lastTick_ / game::kTicksPerSecond;
    const bool second = seconds > 0, research = world.tick / (5 * game::kTicksPerSecond) != lastTick_ / (5 * game::kTicksPerSecond);
    lastTick_ = world.tick;
    for (auto& [id, k] : keepers_) {  // its computer: a new task begun, the attack held
        const game::Player* p = world.player(game::PlayerId(id));
        if (p == nullptr) continue;
        if (p->computer.task != k.task && p->computer.task != game::ComputerKeeper::Task::Choose) ++k.tasks[taskName(p->computer.task)];
        k.task = p->computer.task;
        if (p->computer.why != k.why) {
            k.why = p->computer.why;
            std::string reason;  // "build Lair: beds 3 short" counts as "build Lair: beds short"
            for (const char ch : k.why)
                if (!(ch >= '0' && ch <= '9') && !(ch == ' ' && !reason.empty() && reason.back() == ' ')) reason += ch;
            if (!reason.empty()) ++k.decided[reason];
        }
        if (second) k.held[holdName(p->computer.hold)] += seconds;
    }
    for (const game::Creature& c : world.creatures) {  // where they go, how they feel
        if (c.definition == sim.balance().workerCreature) continue;
        const auto it = keepers_.find(c.owner);
        if (it == keepers_.end()) continue;
        Keeper& k = it->second;
        game::JobKind& was = lastJob_[c.id];
        if (c.job.kind != was && c.job.kind != game::JobKind::None) ++k.went[jobName(c.job.kind)];
        was = c.job.kind;
        if (!second || c.life.health < 1) continue;
        const std::int32_t unhappy = sim.stats(c.definition, c.level).unhappyPercent;
        const std::int32_t line = unhappy * 32767 / 100;
        for (int r = 0; r < int(game::Anger::Count); ++r)
            if (line > 0 && c.life.anger[std::size_t(r)] >= line) k.grumbled[angerName(r)] += seconds;
        k.mood[std::min(c.life.mood(unhappy), 2)] += seconds;
    }
    if (research) lookResearch(world, false);
}

}  // namespace native_game
