// The needs pass of a keeper's creature (0x477C20), run from the creature loop once a game turn:
// the rules of the table (Needs.h, Balance::needs) in order; the first that is due and can start
// takes the creature from what it does, if the rule may take it from that. A need that is due is
// tried every `retryTurns` turns (4 in the original, each need its own count).
// The original's "busy" test (0x477B40) holds a creature set down in a room for 5 s.
//
// What makes the original's four due and how each is met is the creature loop's own
// (systems/Creatures.cpp: meals, the bed, the pile); this file is the pass and the needs mods add:
// due every so many seconds, met by a stay at a room of its keeper's.
#include "dk2_game/systems/CreaturesSystems.h"
#include "dk2_game/NeedTrace.h"
#include "dk2_game/systems/JobInterrupt.h"
#include "dk2_game/RoomFurniture.h"
#include "dk2_game/systems/RoomsSystems.h"

#include <algorithm>

namespace dk2::game {
namespace {

std::uint64_t& metAt(Creature& c, std::size_t index, std::uint64_t now) {
    if (c.life.needMet.size() <= index) c.life.needMet.resize(index + 1, now);  // counted from when it is first looked at
    return c.life.needMet[index];
}

// A free tile of one of its keeper's rooms of this kind, nearest first (`interior`: an inner one
// first, all eight neighbours in the room); -1 none.
std::int32_t roomTile(const SystemContext& ctx, const Creature& c, std::uint16_t room, bool interior, bool centre) {
    const World& w = ctx.world;
    const int cx = c.position.x / kTile, cy = c.position.y / kTile;
    std::int32_t best = -1;
    int bestD = 1 << 30;
    const auto inner = [&](std::int32_t t) {
        const int x = t % w.width, y = t / w.width;
        for (int dy = -1; dy <= 1; ++dy)
            for (int dx = -1; dx <= 1; ++dx)
                if (!w.inside(x + dx, y + dy) || w.tile(x + dx, y + dy).roomIndex != w.tiles[std::size_t(t)].roomIndex) return false;
        return true;
    };
    const auto taken = [&](std::int32_t t) {
        return std::any_of(w.creatures.begin(), w.creatures.end(), [&](const Creature& o) { return o.id != c.id && o.job.kind == JobKind::Need && o.job.tile == t; });
    };
    if (centre)  // the centre of a room's 5x5 (its centrepiece), when free
        for (const Room& r : w.rooms)
            if (r.owner == c.owner && ctx.balance.isRoom(r.definition, room))
                if (const int t = roomplace::ritualTile(w, r); t >= 0 && !taken(t)) return t;
    for (const Room& r : w.rooms) {
        if (r.owner != c.owner || !ctx.balance.isRoom(r.definition, room)) continue;
        for (const std::int32_t t : r.tiles) {
            if (ctx.rules[w.tiles[std::size_t(t)].terrain].solid || w.tiles[std::size_t(t)].heartCore) continue;
            if (taken(t)) continue;
            const int d = std::abs(t % w.width - cx) + std::abs(t / w.width - cy) + (interior && !inner(t) ? 1000 : 0);
            if (d < bestD) { bestD = d; best = t; }
        }
    }
    return best;
}

bool due(SystemContext& ctx, Creature& c, const NeedRule& r, std::size_t index) {
    switch (r.due) {
    case NeedRule::Due::Hunger: return hungry(ctx, c, r.percent);
    case NeedRule::Due::Tired: return tired(ctx, c, r.percent);
    case NeedRule::Due::PayOwed: return owedPay(ctx, c);
    case NeedRule::Due::Hurt: return hurt(ctx, c, r.percent);
    case NeedRule::Due::Timer:
        return r.everySeconds > 0 && ctx.world.tick - metAt(c, index, ctx.world.tick) >= std::uint64_t(r.everySeconds) * kTicksPerSecond;
    }
    return false;
}

bool start(SystemContext& ctx, Creature& c, const NeedRule& r, std::size_t index, NeedOutcome& failure) {
    switch (r.act) {
    case NeedRule::Act::Eat: return goEat(ctx, c);
    case NeedRule::Act::Sleep: return goSleep(ctx, c);
    case NeedRule::Act::CollectPay: return goCollectPay(ctx, c);
    case NeedRule::Act::VisitRoom: {
        const std::int32_t t = r.room != 0 ? roomTile(ctx, c, r.room, r.interior != 0, r.centre != 0) : -1;
        if (t < 0) { failure = NeedOutcome::NoRoomTile; return false; }
        if (!walkTo(ctx, c, JobKind::Need, t)) { failure = NeedOutcome::NoRoute; return false; }
        c.job.object = std::uint16_t(index);
        c.life.actionTicksLeft = 0;
        return true;
    }
    }
    return false;
}

// Evaluate exactly once: checking hunger/timers and attempting a route can both
// change simulation state. The trace consumes the result, never reruns a test.
NeedOutcome tryNeed(SystemContext& ctx, Creature& c, const NeedRule& r, std::size_t i) {
    if (!r.enabled || !r.applies(c.definition) || !due(ctx, c, r, i)) return NeedOutcome::NotDue;
    if (!r.takesFrom(c.job.kind)) return NeedOutcome::CannotInterrupt;
    const auto now = ctx.world.tick;
    const auto wait = turnsToTicks(std::uint64_t(std::max(r.retryTurns, 0)), ctx.balance.workPeriodTicks);
    if (c.life.needTry[i] != 0 && now < c.life.needTry[i] + wait) return NeedOutcome::RetryLater;
    c.life.needTry[i] = now;
    NeedOutcome failure = NeedOutcome::CannotStart;
    if (tryJobInterrupt(c, [&] { return start(ctx, c, r, i, failure); })) return NeedOutcome::Started;
    // As the original's no-lair and no-food anger: only for a room the keeper may build or has.
    if (r.angerPerTurn != 0 && (r.room == 0 || roomUsable(ctx, c.owner, r.room)))
        c.life.addAnger(Anger::Other, r.angerPerTurn * std::max(r.retryTurns, 1));
    return failure;
}

}  // namespace

bool runNeeds(SystemContext& ctx, Creature& c, NeedTrace* trace) {
    // Not looked at while it eats, goes to bed or sleeps, or is at its pay (state category 7).
    if (c.job.kind == JobKind::Eat || c.job.kind == JobKind::Sleep || c.job.kind == JobKind::ClaimLair || c.job.kind == JobKind::CollectPay)
        return false;
    if (c.life.droppedAt != 0 && ctx.world.tick < c.life.droppedAt + 5 * kTicksPerSecond) return false;
    const std::vector<NeedRule>& needs = ctx.balance.needs;
    if (c.life.needTry.size() < needs.size()) c.life.needTry.resize(needs.size(), 0);
    for (std::size_t i = 0; i < needs.size(); ++i) {
        const NeedRule& r = needs[i];
        const JobKind from = c.job.kind;
        const auto outcome = tryNeed(ctx, c, r, i);
        if (trace && (!trace->watch || trace->watch == c.id) && outcome != NeedOutcome::NotDue)
            trace->entries.push_back({c.id, i, from, c.job.kind, outcome});
        if (outcome == NeedOutcome::Started) return true;
    }
    return false;
}

// At the room of a mod's need: its stay, then what it gives. False when over.
bool serveNeed(SystemContext& ctx, Creature& c) {
    const std::vector<NeedRule>& needs = ctx.balance.needs;
    if (c.job.object >= needs.size()) return false;
    const NeedRule& r = needs[c.job.object];
    const std::uint32_t stay = std::uint32_t(std::max(r.staySeconds, 1)) * kTicksPerSecond;
    if (c.life.actionTicksLeft == 0) c.life.actionTicksLeft = stay;
    if (r.healPercent != 0) {  // spread over the stay
        const CreatureStats& s = ctx.statsOf(c);
        const std::int64_t total = std::int64_t(s.hp) * r.healPercent / 100;
        const std::uint32_t done = stay - c.life.actionTicksLeft;
        c.life.health = std::clamp<std::int32_t>(c.life.health + std::int32_t(total * (done + 1) / stay - total * done / stay), 1, s.hp);
    }
    if (--c.life.actionTicksLeft > 0) return true;
    for (std::size_t a = 0; a < c.life.anger.size(); ++a) c.life.addAnger(Anger(a), -r.calm);
    if (r.drunkPercent > 0 && std::int32_t(ctx.world.rng.below(100)) < r.drunkPercent) getDrunk(ctx, c, r.drunkSeconds);  // NATIVE, for mods
    metAt(c, c.job.object, ctx.world.tick) = ctx.world.tick;
    return false;
}

}  // namespace dk2::game
