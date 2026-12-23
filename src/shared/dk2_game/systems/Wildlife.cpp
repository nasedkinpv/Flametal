// Original room-based populations (0x4BA0D0): bats from Graveyards, capped
// at min(16, Graveyard tiles / 9); rats from Prisons, with Prison and Torture
// tiles both contributing to their cap. The roll is 5% per eligible turn.
// Native policy: adjacent-tile motion and a separate deterministic cosmetic
// roll; piranhas follow water when placed by a map, with no invented spawn.
#include "dk2_game/systems/RoomsSystems.h"

#include <algorithm>
#include <array>
#include <cmath>

namespace dk2::game {
namespace {

std::uint32_t cosmeticRoll(std::uint64_t key) {
    key = (key ^ (key >> 30)) * 0xbf58476d1ce4e5b9ULL;
    key = (key ^ (key >> 27)) * 0x94d049bb133111ebULL;
    return static_cast<std::uint32_t>(key ^ (key >> 31));
}

bool habitat(const SystemContext& ctx, int x, int y, bool bat, bool fish) {
    const World& w = ctx.world;
    if (!w.inside(x, y) || w.tile(x, y).heartCore) return false;
    const auto& t = ctx.rules[w.tile(x, y).terrain];
    if (!t.known || t.solid || (fish ? !t.water() : !bat && (t.water() || t.lava()))) return false;
    return std::none_of(w.doors.begin(), w.doors.end(), [&](const Door& d) {
        return !d.blueprint && !d.open && d.x == x && d.y == y;
    });
}

void step(SystemContext& ctx, Object& o, int speed, bool bat, bool fish) {
    const World& w = ctx.world;
    if (o.state == Object::State::Move) {
        if (!habitat(ctx, o.target.x / kTile, o.target.y / kTile, bat, fish)) {
            o.state = Object::State::None;
            return;
        }
        const double dx = o.target.x - o.position.x, dy = o.target.y - o.position.y;
        const double distance = det::hypot(dx, dy);
        if (distance <= speed) {
            o.position = o.target;
            o.state = Object::State::None;
            o.timer = static_cast<std::int32_t>(w.tick + kTicksPerSecond / 2);
        } else {
            o.heading = static_cast<float>(det::atan2(dy, dx));
            o.position.x += std::lround(dx * speed / distance);
            o.position.y += std::lround(dy * speed / distance);
        }
        return;
    }
    if (w.tick < std::uint64_t(o.timer)) return;
    const auto roll = cosmeticRoll((w.tick << 32) ^ o.id);
    constexpr int dx[] = {1, 0, -1, 0}, dy[] = {0, 1, 0, -1};
    for (unsigned k = 0; k < 4; ++k) {
        const unsigned d = (roll + k) & 3u;
        const int x = o.position.x / kTile + dx[d], y = o.position.y / kTile + dy[d];
        if (!habitat(ctx, x, y, bat, fish)) continue;
        o.target = World::tileCenter(x, y);
        o.target.z = o.position.z;
        o.state = Object::State::Move;
        break;
    }
    o.timer = static_cast<std::int32_t>(w.tick + kTicksPerSecond / 2);
}

}  // namespace

void runWildlife(SystemContext& ctx) {
    World& w = ctx.world;
    const auto& ids = ctx.balance.ids;
    const auto stepSpeed = [&](std::uint16_t id, int fallback) {
        const auto* d = ctx.defs.objects().find(id);
        const int value = d && d->raw.size() >= 0x33c ? data::les32(d->raw.data() + 0x338) : 0;
        return std::max(1, (value > 0 ? value : fallback) / kTicksPerSecond);
    };
    const int ratSpeed = stepSpeed(ids.rat, 1024), batSpeed = stepSpeed(ids.bat, 2560), fishSpeed = stepSpeed(ids.piranha, 1300);
    for (Object& o : w.objects) {
        if (isDefinition(o.definition, ids.rat)) step(ctx, o, ratSpeed, false, false);
        else if (isDefinition(o.definition, ids.bat)) step(ctx, o, batSpeed, true, false);
        else if (isDefinition(o.definition, ids.piranha)) step(ctx, o, fishSpeed, false, true);
    }
    if (!beginsTurn(w.tick, ctx.balance.workPeriodTicks)) return;
    for (const Player& p : w.players) {
        if (p.id < kFirstKeeper || !p.playing()) continue;
        for (const bool bat : {false, true}) {
            const auto def = bat ? ids.bat : ids.rat;
            const auto room = bat ? ctx.balance.graveyardRoom : ctx.balance.prisonRoom;
            if (def == 0 || room == 0) continue;
            const std::uint32_t roll = cosmeticRoll((w.tick << 16) ^ (p.id * 2 + unsigned(bat)));
            if (roll % 100 < 95) continue;
            int area = 0, spawnArea = 0;
            for (const Room& r : w.rooms) {
                if (r.owner != p.id) continue;
                if (ctx.balance.isRoom(r.definition, room)) { area += int(r.tiles.size()); spawnArea += int(r.tiles.size()); }
                else if (!bat && ctx.balance.kindOf(r.definition) == ctx.balance.tortureRoom) area += int(r.tiles.size());
            }
            if (spawnArea == 0 || area < 9) continue;
            const auto existing = std::count_if(w.objects.begin(), w.objects.end(), [&](const Object& o) {
                return o.definition == def && o.owner == p.id;
            });
            if (existing >= std::min(16, area / 9)) continue;
            int choice = int((roll >> 8) % std::uint32_t(spawnArea));
            for (const Room& r : w.rooms) {
                if (r.owner != p.id || !ctx.balance.isRoom(r.definition, room)) continue;
                if (choice >= int(r.tiles.size())) { choice -= int(r.tiles.size()); continue; }
                const int tile = r.tiles[choice];
                Object o;
                o.id = w.newId();
                o.definition = def;
                o.owner = p.id;
                o.position = World::tileCenter(tile % w.width, tile / w.width);
                if (bat) o.position.z = 0xc00;  // +0x1c00 above map datum, floor at +0x1000
                w.objects.push_back(o);
                break;
            }
        }
    }
}

}  // namespace dk2::game
