// Gold, rooms bought and sold.
//
// As OpenKeeper models the original (GameWorldController.addGold /
// substractGold / payForRoom / sellTile): a keeper's gold is what its storage
// rooms hold (Treasury MAX_GOLD_PER_TREASURY_TILE, Dungeon Heart
// MAX_GOLD_PER_DUNGEON_HEART_TILE on each of the 16 accessible tiles, the
// ring around the heart's 3x3 core: FiveByFiveRotatedController); starting gold is stored at the
// start and what does not fit is lost; spending takes evenly from the storage
// rooms; a room costs Rooms.kwd cost per tile, paid only when the keeper has
// it; a sold tile returns ROOM_SELL_VALUE_PERCENTAGE_OF_COST of the cost and
// turns into the room terrain's destroyed type.
// NATIVE POLICY: rooms are placed on the keeper's own claimed floor one tile
// at a time; only rooms the level or research makes Available can be placed.
#include "dk2_game/systems/EconomySystems.h"

#include <algorithm>

namespace dk2::game {

namespace {

// The heart's accessible tiles: on the border of the room's bounding box.
bool heartRing(const World& w, const Room& room, std::int32_t tile) {
    int x0 = w.width, y0 = w.height, x1 = -1, y1 = -1;
    for (const std::int32_t t : room.tiles) {
        x0 = std::min(x0, t % w.width); x1 = std::max(x1, t % w.width);
        y0 = std::min(y0, t / w.width); y1 = std::max(y1, t / w.width);
    }
    const int x = tile % w.width, y = tile / w.width;
    return x == x0 || x == x1 || y == y0 || y == y1;
}

bool isStore(const SystemContext& ctx, const Room& room) {
    return room.definition != 0 && (ctx.balance.kindOf(room.definition) == ctx.balance.treasuryRoom || ctx.balance.kindOf(room.definition) == ctx.balance.heartRoom);
}

}  // namespace

std::int32_t tileGoldCapacity(const SystemContext& ctx, std::int32_t tile) {
    const World& w = ctx.world;
    const std::int32_t ri = w.tiles[tile].roomIndex;
    if (ri < 0) return 0;
    const Room& room = w.rooms[ri];
    if (room.definition == kNoDefinition) return 0;
    if (ctx.balance.kindOf(room.definition) == ctx.balance.treasuryRoom) return ctx.balance.treasuryPerTile;
    if (ctx.balance.kindOf(room.definition) == ctx.balance.heartRoom && heartRing(w, room, tile)) return ctx.balance.heartGoldPerTile;
    return 0;
}

void spillGold(SystemContext& ctx, PlayerId owner, std::int32_t amount) {
    World& w = ctx.world;
    if (amount <= 0) return;
    const std::int32_t pile = std::max(ctx.balance.variables.misc(data::Misc::MAX_GOLD_PILE_OUTSIDE_TREASURY, 2000), 1);
    int hx = -1, hy = -1;
    for (const Room& r : w.rooms)
        if (r.owner == owner && ctx.balance.kindOf(r.definition) == ctx.balance.heartRoom && !r.tiles.empty()) {
            hx = r.tiles.front() % w.width + 2;  // its centre (5x5)
            hy = r.tiles.front() / w.width + 2;
        }
    if (hx < 0) return;
    std::vector<std::pair<std::int32_t, std::int32_t>> floor;  // distance, tile
    for (std::int32_t t = 0; t < std::int32_t(w.tiles.size()); ++t) {
        const Tile& tile = w.tiles[std::size_t(t)];
        if (tile.owner != owner || tile.roomIndex >= 0 || ctx.rules[tile.terrain].solid) continue;
        const std::int32_t dx = t % w.width - hx, dy = t / w.width - hy;
        floor.push_back({dx * dx + dy * dy, t});
    }
    std::sort(floor.begin(), floor.end());
    for (std::size_t i = 0; amount > 0 && !floor.empty(); ++i) {  // every tile used: round again, the piles growing alike
        const std::int32_t t = floor[i % floor.size()].second, put = std::min(amount, pile);
        dropGoldPile(ctx, World::tileCenter(t % w.width, t / w.width), put, owner);
        amount -= put;
    }
}

std::int32_t storeGold(SystemContext& ctx, PlayerId owner, std::int32_t amount) {
    World& w = ctx.world;
    std::int32_t left = amount;
    for (const Room& room : w.rooms) {
        if (room.owner != owner || !isStore(ctx, room)) continue;
        for (const std::int32_t t : room.tiles) {
            if (left <= 0) break;
            const std::int32_t put = std::min(left, std::max(tileGoldCapacity(ctx, t) - w.tiles[t].gold, 0));
            w.tiles[t].gold += put;
            left -= put;
        }
    }
    if (Player* p = w.player(owner)) p->gold += amount - left;
    return left;
}

std::int32_t spendGold(SystemContext& ctx, PlayerId owner, std::int32_t amount) {
    World& w = ctx.world;
    std::vector<Room*> stores;
    for (Room& room : w.rooms)
        if (room.owner == owner && isStore(ctx, room)) stores.push_back(&room);
    const auto held = [&](const Room& r) {
        std::int32_t g = 0;
        for (const std::int32_t t : r.tiles) g += w.tiles[t].gold;
        return g;
    };
    std::int32_t left = amount;
    while (left > 0 && !stores.empty()) {  // even shares, rounded up, until the stores run dry
        const std::int32_t share = (left + static_cast<std::int32_t>(stores.size()) - 1) / static_cast<std::int32_t>(stores.size());
        for (auto it = stores.begin(); it != stores.end() && left > 0;) {
            std::int32_t want = std::min(share, left);
            for (const std::int32_t t : (*it)->tiles) {
                const std::int32_t take = std::min(want, w.tiles[t].gold);
                w.tiles[t].gold -= take;
                want -= take;
                left -= take;
            }
            it = held(**it) == 0 ? stores.erase(it) : it + 1;
        }
    }
    if (Player* p = w.player(owner)) p->gold -= amount - left;
    return amount - left;
}

bool placeRoom(SystemContext& ctx, PlayerId owner, int x, int y, std::uint16_t roomId) {
    World& w = ctx.world;
    const data::Definition* def = ctx.defs.rooms().find(roomId);
    Player* player = w.player(owner);
    if (def == nullptr || player == nullptr || !w.inside(x, y)) return false;
    const RoomRule room = RoomRule::from(*def);
    Tile& tile = w.tile(x, y);
    const TerrainRule& here = ctx.rules[tile.terrain];
    // Water and lava take a room placeable on them (a bridge) next to the
    // keeper's own ground; land takes the rest on its own claimed floor.
    const bool liquid = here.water() || here.lava();
    if (liquid) {
        if (!(here.water() ? room.onWater() : room.onLava())) return false;
        bool next = false;
        for (const auto& [dx, dy] : {std::pair{1, 0}, {-1, 0}, {0, 1}, {0, -1}})
            next |= w.inside(x + dx, y + dy) && w.tile(x + dx, y + dy).owner == owner && ctx.rules[w.tile(x + dx, y + dy).terrain].owned;
        if (!next) return false;
    } else if (!room.onLand() || tile.owner != owner || tile.roomIndex >= 0 || here.solid || !here.owned || here.room) {
        return false;
    }
    const bool available = w.usable(data::AvailabilityKind::Room, owner, roomId, ctx.balance.everythingAvailable);
    if (!available || player->gold < room.cost || !ctx.rules[room.terrain].known) return false;
    player->goldSpent += spendGold(ctx, owner, room.cost);
    if (liquid) {
        tile.under = tile.terrain;
        tile.owner = owner;
    }
    tile.terrain = room.terrain;
    tile.health = ctx.rules[room.terrain].startingHealth;
    w.rebuildRooms(ctx.defs);
    w.addSound(data::DefinitionKind::Rooms, roomId, SoundEvent::RoomCreate, World::tileCenter(x, y));
    return true;
}

namespace {

// A room tile gone (CPlayer::destroyRoom 0x4C5D..): sold pays back
// roomSellPercent of its cost, burnt or destroyed nothing.
bool removeRoomTile(SystemContext& ctx, PlayerId owner, int x, int y, bool forSale) {
    World& w = ctx.world;
    if (!w.inside(x, y)) return false;
    Tile& tile = w.tile(x, y);
    if (tile.owner != owner || tile.roomIndex < 0) return false;
    const Room& room = w.rooms[tile.roomIndex];
    if (ctx.balance.kindOf(room.definition) == ctx.balance.heartRoom || ctx.balance.kindOf(room.definition) == ctx.balance.portalRoom) return false;
    const data::Definition* def = ctx.defs.rooms().find(room.definition);
    if (def == nullptr) return false;
    const std::int32_t refund = forSale ? RoomRule::from(*def).cost * ctx.balance.roomSellPercent / 100 : 0;
    const std::int32_t stored = tile.gold;  // a Treasury tile's gold moves to the other stores
    tile.gold = 0;
    if (Player* p = w.player(owner)) p->gold -= stored;
    tile.terrain = tile.under != 0 ? tile.under : ctx.rules[tile.terrain].destroyedType;  // a bridge: the liquid again
    if (tile.under != 0) tile.owner = kNeutralPlayer;
    tile.under = 0;
    tile.burn = 0;
    tile.health = ctx.rules[tile.terrain].startingHealth;
    w.rebuildRooms(ctx.defs);
    const std::int32_t sold = y * w.width + x;
    for (Creature& c : w.creatures) {
        if (c.life.lairTile != sold) continue;
        c.life.lairTile = -1;
        const auto bed = std::find_if(w.objects.begin(), w.objects.end(), [&](const Object& o) {
            return o.belongsTo == c.id && (o.position.y / kTile) * w.width + o.position.x / kTile == sold;
        });
        if (bed != w.objects.end()) w.objects.erase(bed);
    }
    if (forSale) w.addSound(data::DefinitionKind::Rooms, def->id, SoundEvent::RoomSell, World::tileCenter(x, y));
    storeGold(ctx, owner, stored + refund);
    return true;
}

}  // namespace

bool sellRoomTile(SystemContext& ctx, PlayerId owner, int x, int y) { return removeRoomTile(ctx, owner, x, y, true); }

// Wooden bridges over lava burn (CRoom::ticctx.balance.ids.woodenBridge, as Flame
// decompiles it): every 5 s, staggered by room, each of its lava tiles
// burns a level; at 8 it is set to 9 and burns away (no refund), at most 8
// tiles a tick. NATIVE POLICY: the stagger is the room's first tile, not
// its object id; no fire effect at level 4 or sound.
void runBridges(SystemContext& ctx) {
    World& w = ctx.world;
    const std::uint64_t period = 5u * kTicksPerSecond;
    std::vector<std::int32_t> burnt;
    for (const Room& r : w.rooms) {
        if (r.definition != ctx.balance.ids.woodenBridge || r.tiles.empty()) continue;
        const bool fireTick = (std::uint64_t(r.tiles.front()) + w.tick) % period == 0;
        int count = 0;
        for (const std::int32_t t : r.tiles) {
            Tile& tile = w.tiles[std::size_t(t)];
            if (tile.under == 0 || !ctx.rules[tile.under].lava()) continue;
            if (fireTick && tile.burn < 9 && ++tile.burn == 8) tile.burn = 9;
            if (fireTick && tile.burn == 4)  // it catches fire (the level-4 bridge command): Burning Bridge
                w.addEffect(recordEffect(ctx.defs.rooms().find(ctx.balance.ids.woodenBridge), 898), World::tileCenter(t % w.width, t / w.width), r.owner);
            if (tile.burn == 9 && count < 8) { burnt.push_back(t); ++count; }
        }
    }
    for (const std::int32_t t : burnt)  // rooms rebuild as they go
        removeRoomTile(ctx, w.tiles[std::size_t(t)].owner, t % w.width, t / w.width, false);
}

// The spark (0x4E7CD0, every tick for every room): in an owned room whose
// Rooms.kwd flags (u32 @880) hold 0x1000, a runner walks clockwise round the
// inside of the outline, 1/8 tile in, 800/4096 tile a tick; on odd ticks it
// leaves effect 20 "Flame Round Room" (the keeper's colour, its sparkles
// after it). At a side's end the table at 0x6A22F8 turns it: the first of
// three neighbours not in the room picks the turn, all three in: straight on.
void runRoomSparks(SystemContext& ctx) {
    World& w = ctx.world;
    struct Turn { std::int8_t checkX, checkY, moveX, moveY; std::uint8_t edge; };
    static constexpr Turn kTurns[4][4] = {
        {{1, 0, 0, 0, 1}, {1, -1, 1, 0, 0}, {0, -1, 1, -1, 3}, {0, 0, 1, 0, 0}},
        {{0, 1, 0, 0, 2}, {1, 1, 0, 1, 1}, {1, 0, 1, 1, 0}, {0, 0, 0, 1, 1}},
        {{-1, 0, 0, 0, 3}, {-1, 1, -1, 0, 2}, {0, 1, -1, 1, 1}, {0, 0, -1, 0, 2}},
        {{0, -1, 0, 0, 0}, {-1, -1, 0, -1, 3}, {-1, 0, -1, -1, 2}, {0, 0, 0, -1, 3}},
    };
    constexpr std::int32_t kStep = 800, kSide = 0x1000, kIn = 0x200;
    constexpr std::uint16_t kFlame = 20;
    for (std::size_t ri = 0; ri < w.rooms.size(); ++ri) {
        Room& r = w.rooms[ri];
        const data::Definition* def = ctx.defs.rooms().find(r.definition);
        if (r.owner == 0 || def == nullptr || def->raw.size() < 884 || !(data::le32(def->raw.data() + 880) & 0x1000u) || r.spark.tile < 0) continue;
        Room::Spark& s = r.spark;
        const auto in = [&](int x, int y) {
            return w.inside(x, y) && w.tile(x, y).roomIndex == std::int32_t(ri) && w.tile(x, y).owner == r.owner;
        };
        s.pos += kStep;
        while (s.pos >= kSide) {
            s.pos -= kSide;
            const int x = s.tile % w.width, y = s.tile / w.width;
            const Turn* t = &kTurns[s.edge][3];
            for (int k = 0; k < 3; ++k)
                if (!in(x + kTurns[s.edge][k].checkX, y + kTurns[s.edge][k].checkY)) { t = &kTurns[s.edge][k]; break; }
            s.tile = (y + t->moveY) * w.width + x + t->moveX;
            s.edge = t->edge;
        }
        if (w.tick & 1u) {
            const std::int32_t tx = (s.tile % w.width) * kTile, ty = (s.tile / w.width) * kTile;
            const std::int32_t along = std::clamp(s.pos, kIn, kSide - kIn), back = std::clamp(kSide - 1 - s.pos, kIn, kSide - kIn);
            Fixed3 at{tx, ty, 0};
            switch (s.edge) {
            case 0: at.x += along; at.y += kIn; break;
            case 1: at.x += kSide - kIn; at.y += along; break;
            case 2: at.x += back; at.y += kSide - kIn; break;
            default: at.x += kIn; at.y += back; break;
            }
            w.addEffect(kFlame, at, r.owner);
        }
    }
}

}  // namespace dk2::game
