// Crypt room state 112 -> 113 (toller) / 114 (dancing guest).
#include "dk2_game/systems/RoomsSystems.h"
#include "dk2_game/systems/CreaturesSystems.h"

namespace dk2::game {
namespace {
int bellAt(const SystemContext& ctx, const Creature& c, int tile) {
    const World& w = ctx.world;
    if (tile < 0 || std::size_t(tile) >= w.tiles.size()) return -1;
    const auto ri = w.tiles[tile].roomIndex;
    if (ri < 0) return -1;
    const Room& r = w.rooms[ri];
    if (r.owner != c.owner || !isDefinition(r.definition, ctx.balance.ids.cryptRoom) || w.localHeartLost(r.owner)) return -1;
    return roomplace::ritualTile(w, r);
}

int dancers(std::uint16_t kind) { // jump table 0x483990
    switch (kind) {
    case 2:
    case 26:
    case 31:
        return 20;
    case 13:
    case 37:
        return 1;
    case 21:
        return 40;
    case 29:
        return 10;
    default:
        return 0;
    }
}

// Species dispatch at 0x4D8E60, index into the keeper's 20 power bytes.
int powerOf(std::uint16_t kind) {
    static constexpr int power[] = {-1, -1, 9,  12, 17, 0,  17, 17, 4, 17, 17, 17, 17, 8,  -1, 12, 10, 16, 14, 11, 2,  9, 17,
                                    6,  14, 16, 9,  -1, -1, 9,  16, 9, 17, 17, 1,  17, 17, 8,  17, 17, 15, 13, 5,  17, 7, 3};
    return kind < sizeof(power) / sizeof(*power) ? power[kind] : -1;
}

bool able(const Creature& c, const World& w) {
    return !c.helpless(w.tick) && !c.carriedBy && c.life.health > 0 && c.captive.place == Creature::Captivity::Place::None;
}

const Creature* toller(const World& w, int bell, PlayerId owner) {
    for (const auto& c : w.creatures)
        if (c.job.kind == JobKind::TollBell && c.job.tile == bell + 1 && c.owner == owner && able(c, w)) return &c;
    return nullptr;
}
} // namespace

int cryptPower(const SystemContext& ctx, PlayerId owner, CryptPower power) {
    const auto& cs = ctx.world.creatures;
    if (!ctx.hasCryptToller) ctx.hasCryptToller = std::any_of(cs.begin(), cs.end(), [](const auto& c) { return c.job.kind == JobKind::TollBell; });
    if (!*ctx.hasCryptToller) return 0;
    return int(std::count_if(cs.begin(), cs.end(), [&](const auto& c) {
        return c.job.kind == JobKind::TollBell && c.owner == owner && able(c, ctx.world) && powerOf(c.definition) == int(power) &&
               bellAt(ctx, c, c.job.tile) == c.job.tile - 1;
    }));
}

bool startCryptJob(SystemContext& ctx, Creature& c, int tile) {
    const int bell = bellAt(ctx, c, tile);
    if (bell < 0 || !able(c, ctx.world)) return false;
    if (const Creature* active = toller(ctx.world, bell, c.owner)) {
        // State 114 is available only once the bell has actually summoned dancers.
        if (!active->job.atSpot || dancers(active->definition) == 0) return false;
        c.job = Job{JobKind::CryptDance, bell, -1, 0};
        c.job.target = active->id;
        return true;
    }
    if (!walkTo(ctx, c, JobKind::TollBell, bell + 1)) return false;
    ctx.hasCryptToller = true;
    return true;
}

void runCrypts(SystemContext& ctx) {
    World& w = ctx.world;
    for (auto& c : w.creatures) {
        const bool guest = c.job.kind == JobKind::CryptDance;
        if (!guest && c.job.kind != JobKind::TollBell) continue;
        const int x = c.position.x / kTile, y = c.position.y / kTile;
        const int here = w.inside(x, y) ? y * w.width + x : -1;
        const int bell = bellAt(ctx, c, here);
        const Creature* active = bell >= 0 ? toller(w, bell, c.owner) : nullptr;
        if (!able(c, w) || !active || (guest ? active->id != c.job.target || bell != c.job.tile : active->id != c.id || bell + 1 != c.job.tile)) {
            c.job = {};
            c.motion.path.clear();
            c.motion.activity = Activity::Idle;
            continue;
        }
        if (guest || c.motion.activity == Activity::Walking) continue;
        if (here != bell + 1) {
            walkTo(ctx, c, JobKind::TollBell, bell + 1);
            continue;
        }
        c.motion.heading = 3.14159265f; // faces west from the east tile
        // Action 0x50: melee clip (slot 5), sound 0xD7. Repeat on a clip boundary.
        if (!c.job.atSpot || w.tick >= c.job.nextWork) {
            std::uint64_t duration = kTicksPerSecond;
            constexpr unsigned art = 0x20 + 84 * 5;
            const auto* d = ctx.defs.creatures().find(c.definition);
            if (d && d->raw.size() >= art + 84) {
                const auto frames = data::le32(d->raw.data() + art + 68), fps = data::le32(d->raw.data() + art + 72);
                if (frames && fps) duration = std::max<std::uint64_t>(1, (std::uint64_t(frames) * kTicksPerSecond + fps - 1) / fps);
            }
            w.addSound(data::DefinitionKind::Creatures, c.definition, 0xD7, c.position);
            c.job.nextWork = w.tick + duration;
        }
        if (c.job.atSpot) continue;
        // A pickup and a second drop can run in the same command batch,
        // without a tick to retire the old ritual's objects.
        w.objects.erase(
            std::remove_if(w.objects.begin(), w.objects.end(),
                           [&](const Object& o) { return o.belongsTo == c.id && isDefinition(o.definition, ctx.balance.ids.cryptDancer); }),
            w.objects.end());
        c.job.atSpot = true;
        c.job.spot = c.position;
        c.job.faces = World::tileCenter(bell % w.width, bell / w.width);
        for (int n = 0; ctx.balance.ids.cryptDancer && n < dancers(c.definition); ++n) {
            // Original 0x4D9410: random positions in the 3x3 around the bell,
            // excluding the middle and the east-side approach.
            int dx, dy;
            do {
                dx = w.rng.below(3 * kTile);
                dy = w.rng.below(3 * kTile);
            } while (dx >= kTile && dy >= kTile && dy <= 2 * kTile);
            Object o;
            o.id = w.newId();
            o.definition = ctx.balance.ids.cryptDancer;
            o.owner = c.owner;
            o.belongsTo = c.id;
            o.position = {(bell % w.width - 1) * kTile + dx, (bell / w.width - 1) * kTile + dy, 0};
            o.heading = float(w.rng.below(2047)) * 3.14159265f / 1024;
            w.objects.push_back(o);
        }
    }
    // A map-placed dancer has no toller and must not be removed (0x4D9570).
    w.objects.erase(std::remove_if(w.objects.begin(), w.objects.end(),
                                   [&](const Object& o) {
                                       if (!isDefinition(o.definition, ctx.balance.ids.cryptDancer) || !o.belongsTo) return false;
                                       return std::none_of(w.creatures.begin(), w.creatures.end(), [&](const Creature& c) {
                                           return c.id == o.belongsTo && c.owner == o.owner && c.job.kind == JobKind::TollBell && c.job.atSpot;
                                       });
                                   }),
                    w.objects.end());
}
} // namespace dk2::game
