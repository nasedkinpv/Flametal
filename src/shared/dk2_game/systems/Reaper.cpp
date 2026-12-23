// Presentation/ambient states outside the spell dispatch. EF -> F0:
// when roaming, try a nearby chicken (0x474960); scare, approach, stomp
// and play the original sounds (0x474AF0). E4-EA (0x4BF410): a local
// Portal Gem win brings in Horny (or reuses the one already on the map),
// has him approach and take the gem, then returns to the victory result.
#include "dk2_game/systems/CreaturesSystems.h"

#include <algorithm>
#include <cmath>

namespace dk2::game {
namespace {

constexpr auto kStompTicks = kTicksPerSecond;  // native clip window, not measured from the original
constexpr auto kIntroTicks = 2 * kTicksPerSecond, kRoarTicks = kTicksPerSecond, kPickUpTicks = 2 * kTicksPerSecond;

bool isReaper(const SystemContext& ctx, const Creature& c) {
    return (ctx.statsOf(c).flags & creature_flag::kHornedReaper) != 0 && c.life.health > 0;
}

void stand(Creature& c) {
    c.motion.path.clear();
    c.motion.next = 0;
    c.motion.activity = Activity::Idle;
}

void face(Creature& c, Fixed3 at) {
    if (at.x != c.position.x || at.y != c.position.y)
        c.motion.heading = det::atan2(double(at.y - c.position.y), double(at.x - c.position.x));
}

bool approach(SystemContext& ctx, Creature& c, Fixed3 at) {
    std::vector<std::int32_t> path;
    if (!ctx.paths.find(ctx.world, c.position.x / kTile, c.position.y / kTile, at.x / kTile, at.y / kTile,
                        c.owner, path, 2000, ctx.statsOf(c).flags))
        return false;
    c.motion.path = std::move(path);
    c.motion.next = 0;
    c.motion.activity = c.motion.path.empty() ? Activity::Idle : Activity::Walking;
    return true;
}

void phase(Creature& c, ReaperVictoryPhase phase, std::uint64_t until) {
    c.job.object = static_cast<std::uint16_t>(phase);
    c.job.nextWork = until;
}

}  // namespace

void runReaperStomps(SystemContext& ctx) {
    World& w = ctx.world;
    if (ctx.balance.chickenObject == 0 || !beginsTurn(w.tick, ctx.balance.workPeriodTicks)) return;
    for (Creature& c : w.creatures) {
        if (!isReaper(ctx, c) || c.departingSince != 0 || w.tick < c.arrivingUntil || c.helpless(w.tick) || c.carriedBy != 0) continue;
        if (c.job.kind == JobKind::StompChicken) {
            if (c.motion.activity == Activity::Walking) continue;
            const auto chicken = std::find_if(w.objects.begin(), w.objects.end(), [&](const Object& o) {
                return o.id == c.job.target && o.definition == ctx.balance.chickenObject && !o.possessed;
            });
            if (chicken == w.objects.end() || chicken->position.x / kTile != c.position.x / kTile ||
                chicken->position.y / kTile != c.position.y / kTile) {
                c.job = {};
            } else if (c.job.nextWork == 0) {
                face(c, chicken->position);
                c.job.nextWork = w.tick + kStompTicks;
                w.addSound(data::DefinitionKind::Creatures, c.definition, 0x323, c.position);
                w.addSound(data::DefinitionKind::Objects, chicken->definition, 0x111, chicken->position);
            } else if (w.tick >= c.job.nextWork) {
                w.addEffect(recordEffect(ctx.defs.objects().find(chicken->definition), 854), chicken->position, chicken->owner);
                w.objects.erase(chicken);
                c.job = {};
            }
            continue;
        }
        if (c.job.kind != JobKind::Explore) continue;
        std::int64_t nearest = 16LL * kTile * kTile + 1;
        Object* chicken = nullptr;
        for (Object& o : w.objects) {
            if (o.definition != ctx.balance.chickenObject || o.carriedBy != 0 || o.possessed || o.reserved) continue;
            const std::int64_t dx = o.position.x - c.position.x, dy = o.position.y - c.position.y, d = dx * dx + dy * dy;
            if (d < nearest) { nearest = d; chicken = &o; }
        }
        if (chicken == nullptr || w.rng.below(2) == 0 || !approach(ctx, c, chicken->position)) continue;
        c.job = Job{JobKind::StompChicken, -1, -1, 0};
        c.job.target = chicken->id;
        chicken->state = Object::State::Peck;
        chicken->timer = static_cast<std::int32_t>(w.tick + 8 * kTicksPerSecond);
    }
}

bool runReaperVictory(SystemContext& ctx) {
    World& w = ctx.world;
    if (w.skirmish || w.script.petDungeon || w.localKeeper < kFirstKeeper || w.script.reaperVictoryDone ||
        ctx.balance.ids.portalGem == 0)
        return false;
    const Player* keeper = w.player(w.localKeeper);
    if (keeper == nullptr || (w.script.outcome != ScriptState::Outcome::Won && keeper->status != Player::Status::Won)) return false;
    if (const Creature* active = w.reaperVictory()) {
        Creature& c = *std::find_if(w.creatures.begin(), w.creatures.end(), [&](const Creature& o) { return o.id == active->id; });
        const auto step = static_cast<ReaperVictoryPhase>(c.job.object);
        if (step == ReaperVictoryPhase::Walk && c.motion.activity == Activity::Idle) {
            face(c, c.job.faces);
            phase(c, ReaperVictoryPhase::TakeGem, w.tick + kPickUpTicks);
        } else if (w.tick >= c.job.nextWork) {
            switch (step) {
            case ReaperVictoryPhase::Intro:
                phase(c, ReaperVictoryPhase::Roar, w.tick + kRoarTicks);
                w.addSound(data::DefinitionKind::Creatures, c.definition, 300, c.position, true);
                break;
            case ReaperVictoryPhase::Roar:
                if (approach(ctx, c, c.job.faces) && c.motion.activity == Activity::Walking)
                    phase(c, ReaperVictoryPhase::Walk, w.tick + 13 * kTicksPerSecond);
                else phase(c, ReaperVictoryPhase::TakeGem, w.tick + kPickUpTicks);
                break;
            case ReaperVictoryPhase::Walk:  // a blocked late route must not stall the outcome screen
                stand(c);
                phase(c, ReaperVictoryPhase::TakeGem, w.tick + kPickUpTicks);
                break;
            case ReaperVictoryPhase::TakeGem:
                w.objects.erase(std::remove_if(w.objects.begin(), w.objects.end(), [&](const Object& o) {
                    return o.id == c.job.target && o.definition == ctx.balance.ids.portalGem;
                }), w.objects.end());
                w.addSound(data::DefinitionKind::Creatures, c.definition, 0x32E, c.position, true);
                w.script.reaperVictoryDone = true;
                c.job = {};
                stand(c);
                break;
            }
        }
        return true;
    }

    const auto gem = std::find_if(w.objects.begin(), w.objects.end(), [&](const Object& o) { return o.definition == ctx.balance.ids.portalGem; });
    if (gem == w.objects.end()) return false;  // levels without a gem keep their normal outcome screen
    Creature* actor = nullptr;
    for (Creature& c : w.creatures)
        if (c.owner == w.localKeeper && isReaper(ctx, c) && c.carriedBy == 0 && !c.possessed) { actor = &c; break; }
    if (actor == nullptr) {
        std::uint16_t definition = 0;
        for (const auto& def : ctx.defs.creatures().all())
            if (ctx.stats.has(def.id) && (ctx.stats.of(def.id, 1).flags & creature_flag::kHornedReaper)) { definition = def.id; break; }
        if (definition == 0) return false;
        const int gx = gem->position.x / kTile, gy = gem->position.y / kTile;
        int startX = gx, startY = gy;
        std::vector<std::int32_t> path;
        for (int radius = 6; radius > 0 && startX == gx && startY == gy; --radius)
            for (auto [dx, dy] : {std::pair{radius, 0}, {0, -radius}, {-radius, 0}, {0, radius}})
                if (ctx.paths.find(w, gx + dx, gy + dy, gx, gy, w.localKeeper, path, 1000, ctx.stats.of(definition, 1).flags) &&
                    ctx.paths.walkable(w, gx + dx, gy + dy, w.localKeeper)) {
                    startX += dx;
                    startY += dy;
                    break;
                }
        actor = &w.spawnCreature(definition, w.localKeeper, 10, startX, startY);
        initHealth(ctx, *actor);
    }
    for (Creature& c : w.creatures) stand(c);
    actor->leavesAt = actor->drainsFrom = actor->arrivingUntil = actor->departingSince = 0;
    actor->job = Job{JobKind::ReaperVictory, -1, -1, 0};
    actor->job.target = gem->id;
    actor->job.faces = gem->position;
    face(*actor, gem->position);
    phase(*actor, ReaperVictoryPhase::Intro, w.tick + kIntroTicks);
    w.addEffect(0x7E, actor->position, actor->owner);
    w.addSound(data::DefinitionKind::Creatures, actor->definition, 0x32D, actor->position, true);
    if (w.explored.size() == w.tiles.size()) {
        const int minX = std::min(actor->position.x, gem->position.x) / kTile - 2;
        const int minY = std::min(actor->position.y, gem->position.y) / kTile - 2;
        const int maxX = std::max(actor->position.x, gem->position.x) / kTile + 2;
        const int maxY = std::max(actor->position.y, gem->position.y) / kTile + 2;
        for (int y = minY; y <= maxY; ++y)
            for (int x = minX; x <= maxX; ++x)
                if (w.inside(x, y)) w.explored[y * w.width + x] |= std::uint8_t(1u << w.localKeeper);
    }
    return true;
}

}  // namespace dk2::game
