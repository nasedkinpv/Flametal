// Manufacture, as DKII-DX.exe runs it:
//   placing   a door or trap blueprint (CPlayer 0x4C33B0 / 0x4C3860) needs
//             the keeper's open tile outside rooms with no door or trap (a door
//             also walls on two opposite sides, a barricade none), costs the
//             record's gold at once, and queues an order while the keeper's
//             blueprints of that type outnumber its crates (0x5066E0);
//   building  creatures working the Workshop add their level-scaled
//             manufacture points (0x47B190) to the keeper's progress; at the
//             first order's points a crate appears in the keeper's Workshop
//             nearest the blueprint that has a free tile (3 crates a tile) and
//             a worker in it, else the order waits (0x4C3B50); without workers
//             progress loses MANUFACTURE_POINT_LOSS_WHILE_NO_WORKERS_PER_SECOND;
//   hauling   workers bring crates to blueprints (job 9, before digging) and
//             arm them (0x467460 / 0x4671B0);
//   selling   refunds ROOM_SELL_VALUE_PERCENTAGE_OF_COST of the gold (the door
//             and trap percentages are never read) and drops a queued order.
// NATIVE POLICY (bug fix): compare progress with the head, not physical
// slot zero of the original's ring (0x506B50).
// Arming is immediate on arrival, as the original's states 0x23 / 0x25 do it
// (0x4671B0 / 0x467460: no timer, no animation); workers stand on the crate's
// and the blueprint's tiles (their centres, 0x4651A0).
#include "dk2_game/systems/EconomySystems.h"
#include "dk2_game/systems/LevelSystems.h"

#include <algorithm>
#include <cstdlib>

namespace dk2::game {
namespace {

constexpr std::int32_t kCratesPerTile = 3;
constexpr std::size_t kOriginalSlots = 128;

void eraseOrder(Player& p, std::size_t i, bool sold) {
    if (sold && p.manufacture.size() == 1) {  // 0x506B18 clears the ring on the last cancellation
        p.manufactureHead = 0;
        p.manufactureSlotZero = 0;
    } else if (i == 0) {  // pop/cancel head: the stale slot remains
        p.manufactureHead = (p.manufactureHead + 1) % kOriginalSlots;
    } else {
        // Cancellation inside the ring shifts subsequent entries left.
        const std::size_t zero = (kOriginalSlots - p.manufactureHead) % kOriginalSlots;
        if (i <= zero && zero + 1 < p.manufacture.size())
            p.manufactureSlotZero = std::uint16_t(p.manufacture[zero + 1].required);
    }
    p.manufacture.erase(p.manufacture.begin() + static_cast<std::ptrdiff_t>(i));
}

bool doorAt(const World& w, int x, int y) {
    return std::any_of(w.doors.begin(), w.doors.end(), [&](const Door& d) { return d.x == x && d.y == y; });
}
bool trapAt(const World& w, int x, int y) {
    return std::any_of(w.traps.begin(), w.traps.end(), [&](const Trap& t) { return t.x == x && t.y == y; });
}

std::int32_t blueprints(const World& w, PlayerId p, DefenceKind kind, std::uint8_t type) {
    std::int32_t n = 0;
    if (kind == DefenceKind::Door)
        for (const Door& d : w.doors) n += d.owner == p && d.blueprint && d.definition == type;
    else
        for (const Trap& t : w.traps) n += t.owner == p && t.blueprint && t.definition == type;
    return n;
}

std::int32_t crates(const World& w, PlayerId p, DefenceKind kind, std::uint8_t type) {
    std::int32_t n = 0;
    for (const Object& o : w.objects)
        n += o.crate.is && o.owner == p && o.crate.kind == static_cast<std::uint8_t>(kind) && o.crate.type == type;
    return n;
}

std::int32_t queued(const Player& p, DefenceKind kind, std::uint8_t type) {
    std::int32_t n = 0;
    for (const Player::ManufactureOrder& o : p.manufacture) n += o.kind == static_cast<std::uint8_t>(kind) && o.type == type;
    return n;
}

std::int32_t manufacturePoints(const SystemContext& ctx, DefenceKind kind, std::uint8_t type) {
    if (kind == DefenceKind::Door) {
        const auto it = ctx.balance.doors.find(type);
        return it == ctx.balance.doors.end() ? 0 : it->second.manufacturePoints;
    }
    const auto it = ctx.balance.traps.find(type);
    return it == ctx.balance.traps.end() ? 0 : it->second.manufacturePoints;
}

std::uint16_t crateObject(const SystemContext& ctx, DefenceKind kind, std::uint8_t type) {
    if (kind == DefenceKind::Door) {
        const auto it = ctx.balance.doors.find(type);
        return it == ctx.balance.doors.end() ? 0 : it->second.crateObject;
    }
    const auto it = ctx.balance.traps.find(type);
    return it == ctx.balance.traps.end() ? 0 : it->second.crateObject;
}

void queueIfShort(SystemContext& ctx, Player& p, DefenceKind kind, std::uint8_t type) {
    const World& w = ctx.world;
    if (blueprints(w, p.id, kind, type) <= crates(w, p.id, kind, type) + queued(p, kind, type)) return;
    const std::int32_t required = manufacturePoints(ctx, kind, type);
    if ((p.manufactureHead + p.manufacture.size()) % kOriginalSlots == 0)
        p.manufactureSlotZero = std::uint16_t(required);
    p.manufacture.push_back({static_cast<std::uint8_t>(kind), type, required});
}

// A Workshop tile of the keeper with room for a crate, in a Workshop someone
// works in, nearest (x, y); -1 none.
std::int32_t crateTile(const SystemContext& ctx, PlayerId keeper, int x, int y) {
    const World& w = ctx.world;
    std::int32_t best = -1;
    int bestD = 1 << 30;
    for (std::size_t ri = 0; ri < w.rooms.size(); ++ri) {
        const Room& r = w.rooms[ri];
        if (r.owner != keeper || ctx.balance.kindOf(r.definition) != ctx.balance.workshopRoom) continue;
        const bool staffed = std::any_of(w.creatures.begin(), w.creatures.end(), [&](const Creature& c) {
            return c.job.kind == JobKind::Manufacture && c.job.tile >= 0 && w.tiles[c.job.tile].roomIndex == std::int32_t(ri);
        });
        if (!staffed) continue;
        for (const std::int32_t t : r.tiles) {
            std::int32_t here = 0;
            for (const Object& o : w.objects)
                here += o.crate.is && o.carriedBy == 0 && (o.position.y / kTile) * w.width + o.position.x / kTile == t;
            const int d = std::abs(t % w.width - x) + std::abs(t / w.width - y);
            if (here < kCratesPerTile && d < bestD) { bestD = d; best = t; }
        }
    }
    return best;
}

Object* crateById(World& w, EntityId id) {
    for (Object& o : w.objects) if (o.id == id) return &o;
    return nullptr;
}

bool inWorkshop(const SystemContext& ctx, const Object& o) {
    const World& w = ctx.world;
    const int x = o.position.x / kTile, y = o.position.y / kTile;
    if (!w.inside(x, y) || w.tile(x, y).roomIndex < 0) return false;
    return ctx.balance.kindOf(w.rooms[static_cast<std::size_t>(w.tile(x, y).roomIndex)].definition) == ctx.balance.workshopRoom;
}

// A blueprint of the crate's type nobody is bringing a crate to yet; -1 none.
std::int32_t blueprintFor(const SystemContext& ctx, const Object& crate, EntityId except) {
    const World& w = ctx.world;
    const auto served = [&](int x, int y) {
        return std::any_of(w.creatures.begin(), w.creatures.end(), [&](const Creature& c) {
            return c.id != except && c.job.kind == JobKind::DeliverCrate && c.job.tile == y * w.width + x;
        });
    };
    if (crate.crate.kind == static_cast<std::uint8_t>(DefenceKind::Door)) {
        for (const Door& d : w.doors)
            if (d.owner == crate.owner && d.blueprint && d.definition == crate.crate.type && !served(d.x, d.y)) return d.y * w.width + d.x;
    } else {
        for (const Trap& t : w.traps)
            if (t.owner == crate.owner && t.blueprint && t.definition == crate.crate.type && !served(t.x, t.y)) return t.y * w.width + t.x;
    }
    return -1;
}

}  // namespace

// Where a crate the keeper takes up goes (job 8, 0x46B9C0): a blueprint of
// its type waiting for one, else the nearest Workshop tile with room; -1 none.
std::int32_t looseCrateDestination(const SystemContext& ctx, const Object& crate, PlayerId keeper, int x, int y, bool& blueprint) {
    const World& w = ctx.world;
    Object mine = crate;
    mine.owner = keeper;
    const std::int32_t to = blueprintFor(ctx, mine, 0);
    blueprint = to >= 0;
    if (blueprint) return to;
    std::int32_t best = -1;
    int bestD = 1 << 30;
    for (const Room& r : w.rooms) {
        if (r.owner != keeper || ctx.balance.kindOf(r.definition) != ctx.balance.workshopRoom) continue;
        for (const std::int32_t t : r.tiles) {
            std::int32_t here = 0;
            for (const Object& o : w.objects)
                here += o.crate.is && o.carriedBy == 0 && (o.position.y / kTile) * w.width + o.position.x / kTile == t;
            const int d = std::abs(t % w.width - x) + std::abs(t / w.width - y);
            if (here < kCratesPerTile && d < bestD) { bestD = d; best = t; }
        }
    }
    return best;
}


bool placeDefence(SystemContext& ctx, PlayerId keeper, DefenceKind kind, std::uint8_t type, int x, int y) {
    World& w = ctx.world;
    Player* p = w.player(keeper);
    if (p == nullptr || !w.inside(x, y)) return false;
    const Tile& tile = w.tile(x, y);
    if (tile.owner != keeper || ctx.rules[tile.terrain].solid || tile.roomIndex >= 0 || doorAt(w, x, y) || trapAt(w, x, y))
        return false;
    const data::AvailabilityKind availability = kind == DefenceKind::Door ? data::AvailabilityKind::Door : data::AvailabilityKind::Trap;
    if (!w.usable(availability, keeper, type, ctx.balance.everythingAvailable)) return false;
    std::int32_t cost = 0;
    if (kind == DefenceKind::Door) {
        const auto rule = ctx.balance.doors.find(type);
        if (rule == ctx.balance.doors.end()) return false;
        const auto solid = [&](int nx, int ny) { return !w.inside(nx, ny) || ctx.rules[w.tile(nx, ny).terrain].solid; };
        if (!rule->second.barricade() && !((solid(x, y - 1) && solid(x, y + 1)) || (solid(x - 1, y) && solid(x + 1, y))))
            return false;
        cost = rule->second.goldCost;
    } else {
        const auto rule = ctx.balance.traps.find(type);
        if (rule == ctx.balance.traps.end()) return false;
        cost = rule->second.goldCost;
    }
    if (p->gold < cost || spendGold(ctx, keeper, cost) < cost) return false;
    p->goldSpent += cost;
    if (kind == DefenceKind::Door) {
        Door d;
        d.id = w.newId();
        d.definition = type;
        d.owner = keeper;
        d.x = x;
        d.y = y;
        d.blueprint = true;
        d.health = ctx.balance.doors.at(type).health;
        d.barricade = ctx.balance.doors.at(type).barricade();
        d.hidden = ctx.balance.doors.at(type).secret();
        w.doors.push_back(d);
    } else {
        Trap t;
        t.id = w.newId();
        t.definition = type;
        t.owner = keeper;
        t.x = x;
        t.y = y;
        t.blueprint = true;
        t.health = ctx.balance.traps.at(type).health;
        w.traps.push_back(t);
    }
    queueIfShort(ctx, *p, kind, type);
    return true;
}

bool sellDefence(SystemContext& ctx, PlayerId keeper, int x, int y) {
    World& w = ctx.world;
    Player* p = w.player(keeper);
    if (p == nullptr) return false;
    DefenceKind kind;
    std::uint8_t type = 0;
    bool blueprint = false;
    std::int32_t cost = 0;
    if (auto d = std::find_if(w.doors.begin(), w.doors.end(), [&](const Door& o) { return o.x == x && o.y == y && o.owner == keeper; });
        d != w.doors.end()) {
        kind = DefenceKind::Door;
        type = static_cast<std::uint8_t>(d->definition);
        blueprint = d->blueprint;
        if (const auto rule = ctx.balance.doors.find(type); rule != ctx.balance.doors.end()) cost = rule->second.goldCost;
        w.doors.erase(d);
    } else if (auto t = std::find_if(w.traps.begin(), w.traps.end(), [&](const Trap& o) { return o.x == x && o.y == y && o.owner == keeper; });
               t != w.traps.end()) {
        kind = DefenceKind::Trap;
        type = static_cast<std::uint8_t>(t->definition);
        blueprint = t->blueprint;
        if (const auto rule = ctx.balance.traps.find(type); rule != ctx.balance.traps.end()) cost = rule->second.goldCost;
        w.traps.erase(t);
    } else {
        return false;
    }
    storeGold(ctx, keeper, cost * ctx.balance.roomSellPercent / 100);
    if (blueprint) {  // its order goes too (0x5069E0); a head order loses its progress
        for (std::size_t i = p->manufacture.size(); i-- > 0;)
            if (p->manufacture[i].kind == static_cast<std::uint8_t>(kind) && p->manufacture[i].type == type) {
                if (i == 0) p->manufactureProgress = 0;
                eraseOrder(*p, i, true);
                break;
            }
    }
    return true;
}

bool hasManufactureWork(const SystemContext& ctx, PlayerId keeper) {
    const Player* p = ctx.world.player(keeper);
    return p != nullptr && !p->manufacture.empty() && ctx.balance.workshopRoom != 0;
}

void manufactureStep(SystemContext& ctx, Player& p, std::int32_t points) {
    if (p.manufacture.empty()) return;
    p.manufactureProgress += points;
    const Player::ManufactureOrder order = p.manufacture.front();
    if (ctx.balance.policy.fixManufactureSlot != 0 ? p.manufactureProgress < order.required
                                                  : std::uint16_t(p.manufactureProgress) < p.manufactureSlotZero) return;
    World& w = ctx.world;
    // The order's blueprint position steers which Workshop gets the crate.
    int bx = 0, by = 0;
    for (const Door& d : w.doors) if (d.owner == p.id && d.blueprint && d.definition == order.type && order.kind == 0) { bx = d.x; by = d.y; }
    for (const Trap& t : w.traps) if (t.owner == p.id && t.blueprint && t.definition == order.type && order.kind == 1) { bx = t.x; by = t.y; }
    const std::int32_t tile = crateTile(ctx, p.id, bx, by);
    if (tile < 0) return;  // no Workshop with room and a worker: the order waits
    const DefenceKind kind = static_cast<DefenceKind>(order.kind);
    Object crate;
    crate.id = w.newId();
    crate.definition = crateObject(ctx, kind, order.type);
    crate.owner = p.id;
    crate.position = World::tileCenter(tile % w.width, tile / w.width);
    crate.crate = {true, order.kind, order.type};
    w.objects.push_back(crate);
    petScore(ctx, data::Misc::MPD_SCORE_ITEM_MANUFACTURED);  // 0x4F5442
    ++p.itemsManufactured;  // 0x4F5340
    w.addEffect(recordEffect(ctx.defs.rooms().find(ctx.balance.workshopRoom), 898), crate.position, p.id);      // Manufactured Item
    w.addEffect(recordEffect(ctx.defs.rooms().find(ctx.balance.workshopRoom), 898 + 2), crate.position, p.id);  // New Manufacture Crate
    eraseOrder(p, 0, false);
    p.manufactureProgress = 0;
}

void runWorkshop(SystemContext& ctx) {
    World& w = ctx.world;
    if (!beginsSecond(w.tick)) return;
    for (Player& p : w.players) {
        if (p.id < kFirstKeeper || p.manufactureProgress <= 0) continue;
        const bool working = std::any_of(w.creatures.begin(), w.creatures.end(), [&](const Creature& c) {
            return c.owner == p.id && c.job.kind == JobKind::Manufacture;
        });
        if (!working) p.manufactureProgress = std::max(0, p.manufactureProgress - ctx.balance.manufactureLossPerSecond);
    }
}

// --- worker jobs (Workers.cpp's table: job 9, before digging) ---

std::vector<std::int32_t> findCrateTiles(SystemContext& ctx, const Creature& worker) {
    World& w = ctx.world;
    std::vector<std::int32_t> tiles;
    for (const Object& o : w.objects)
        if (o.crate.is && o.carriedBy == 0 && o.owner == worker.owner && inWorkshop(ctx, o) && blueprintFor(ctx, o, 0) >= 0)
            tiles.push_back((o.position.y / kTile) * w.width + o.position.x / kTile);
    return tiles;
}

void workFetchCrate(SystemContext& ctx, Creature& worker) {
    World& w = ctx.world;
    for (Object& o : w.objects) {
        if (!o.crate.is || o.carriedBy != 0 || o.owner != worker.owner ||
            (o.position.y / kTile) * w.width + o.position.x / kTile != worker.job.tile)
            continue;
        const std::int32_t to = blueprintFor(ctx, o, worker.id);
        if (to < 0) continue;
        const EntityId id = o.id;
        if (!assignWorker(ctx, worker, JobKind::DeliverCrate, to, to)) break;
        worker.job.target = id;
        crateById(w, id)->carriedBy = worker.id;
        return;
    }
    stopWorker(worker);
}

// A crate on the tile of an unarmed blueprint of its type and keeper arms it and is used up: brought by
// a worker (states 0x23 / 0x25, 0x4671B0 / 0x467460) or landing there (object state 1, 0x49EF90).
bool armWithCrate(SystemContext& ctx, const Object& crate, int x, int y) {
    World& w = ctx.world;
    bool armed = false;
    if (crate.crate.kind == static_cast<std::uint8_t>(DefenceKind::Door)) {
        for (Door& d : w.doors)
            if (!armed && d.x == x && d.y == y && d.owner == crate.owner && d.blueprint && d.definition == crate.crate.type) {
                d.blueprint = false, armed = true;
                w.addSound(data::DefinitionKind::Doors, d.definition, SoundEvent::Built, World::tileCenter(x, y));
            }
    } else {
        for (Trap& t : w.traps)
            if (!armed && t.x == x && t.y == y && t.owner == crate.owner && t.blueprint && t.definition == crate.crate.type) {
                t.blueprint = false;
                w.addSound(data::DefinitionKind::Traps, t.definition, SoundEvent::Built, World::tileCenter(x, y));
                armed = true;
                const auto rule = ctx.balance.traps.find(static_cast<std::uint8_t>(t.definition));
                t.hidden = rule != ctx.balance.traps.end() && rule->second.invisible();  // 0x4A7A18
            }
    }
    if (armed) {
        const EntityId id = crate.id;
        w.objects.erase(std::remove_if(w.objects.begin(), w.objects.end(), [&](const Object& o) { return o.id == id; }), w.objects.end());
    }
    return armed;
}

void workDeliverCrate(SystemContext& ctx, Creature& worker) {
    World& w = ctx.world;
    Object* crate = crateById(w, worker.job.target);
    const int x = worker.job.tile % w.width, y = worker.job.tile / w.width;
    if (crate != nullptr && crate->carriedBy == worker.id && !armWithCrate(ctx, *crate, x, y))
        crate->carriedBy = 0;  // the blueprint went: the crate stays where it is
    finishWorker(worker);
}

}  // namespace dk2::game
