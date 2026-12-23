#include "MapInput.h"
#include "Stats.h"

#include "dk2_game/Spells.h"

#include <algorithm>
#include <cstdio>

namespace native_game {

namespace {
using Kind = dk2::game::Command::Kind;
std::uint16_t roomOf(const Tool& t) { return t.kind == Tool::Room ? t.id : std::uint16_t(0); }
}  // namespace

MapInput::Result MapInput::gesture(const dk2::ui::Gesture& g, const Frame& f) {
    using GT = dk2::ui::Gesture::Type;
    Result out;
    dk2::game::World& w = f.world;
    const dk2::game::PlayerId k = f.keeper;
    const dk2::game::Player* me = w.player(k);
    if (me == nullptr) return out;
    const bool holding = !me->hand.empty() || !me->heldObjects.empty();
    const bool holdingGold = me->hand.empty() && !me->heldObjects.empty() && me->heldObjects.back().gold > 0;  // objects are dropped first
    const std::uint16_t room = roomOf(f.tool);

    if (g.type == GT::DragBegan && w.inside(f.startX, f.startY) && !holding && (f.tool.kind == Tool::Dig || room != 0)) {
        const bool tagged = (w.tile(f.startX, f.startY).tagged >> k & 1u) != 0;
        area_ = {true, f.startX, f.startY, room ? Kind::PlaceRoom : tagged ? Kind::UntagDig : Kind::TagDig, room};
        return out;
    }
    if (g.type == GT::DragCancelled) { area_.on = false; return out; }  // two fingers came: the camera's, no orders
    if (g.type == GT::DragEnded && area_.on) {
        area_.on = false;
        if (!w.inside(f.hoverX, f.hoverY)) return out;
        for (int y = std::min(area_.y, f.hoverY); y <= std::max(area_.y, f.hoverY); ++y)
            for (int x = std::min(area_.x, f.hoverX); x <= std::max(area_.x, f.hoverX); ++x)
                out.commands.push_back({area_.kind, k, x, y, area_.room});
        if (statsOn()) std::fprintf(stderr, "NATIVE_AREA kind %d %d,%d..%d,%d\n", int(area_.kind), area_.x, area_.y, f.hoverX, f.hoverY);
        return out;
    }
    if (g.type != GT::Tap && g.type != GT::SecondaryTap) return out;
    const bool left = g.type == GT::Tap;
    if (statsOn()) std::fprintf(stderr, "NATIVE_TAP %s at %.0f,%.0f tile %d,%d\n", left ? "left" : "right", g.at.x, g.at.y, f.hoverX, f.hoverY);
    if (!left && f.tool.kind != Tool::Dig && !(f.tool.kind == Tool::Spell && f.tool.id == dk2::game::spell::kCallToArms)) {
        out.putToolAway = true;
        return out;
    }
    if (f.pointed && f.tool.kind==Tool::Dig && (left || !holding)) {
        const auto c=std::find_if(w.creatures.begin(),w.creatures.end(),[&](const auto& v){return v.id==f.pointed;});
        if (c==w.creatures.end()) return out; // displayed pose is stale; never substitute a neighbour
        const bool captive=c->captive.place!=dk2::game::Creature::Captivity::Place::None;
        if ((left && me->pendingSpecial) || (captive ? c->captive.jailer==k : (c->owner==k && !c->hero) || c->toolbox)) {
            out.commands.push_back({left ? Kind::MapPickCreature : Kind::MapSlapCreature,k,std::int32_t(c->id),0});
            if (!left) out.animation=Hand::Slap;
            return out;
        }
    }
    if (!w.inside(f.hoverX, f.hoverY)) return out;
    const int x = f.hoverX, y = f.hoverY;
    const bool ownDoor = std::any_of(w.doors.begin(), w.doors.end(), [&](const dk2::game::Door& d) {
        return d.owner == k && !d.blueprint && d.x == x && d.y == y;
    });
    const bool ownDefence = std::any_of(w.doors.begin(), w.doors.end(), [&](const dk2::game::Door& d) { return d.owner == k && d.x == x && d.y == y; }) ||
                            std::any_of(w.traps.begin(), w.traps.end(), [&](const dk2::game::Trap& t) { return t.owner == k && t.x == x && t.y == y; });
    dk2::game::SystemContext ctx = f.simulation.context();
    Kind kind;
    if (left && f.tool.kind == Tool::Sell) kind = ownDefence ? Kind::SellDefence : Kind::SellRoom;
    else if (left && f.tool.kind == Tool::Spell) kind = Kind::CastSpell;
    else if (left && f.tool.kind == Tool::Door) kind = Kind::PlaceDoor;
    else if (left && f.tool.kind == Tool::Trap) kind = Kind::PlaceTrap;
    else if (left && f.tool.kind == Tool::Dig && ownDoor) kind = Kind::ToggleDoorLock;  // its door: lock or unlock
    else if (left && f.tool.kind == Tool::Dig && std::any_of(w.objects.begin(), w.objects.end(), [&](const dk2::game::Object& o) {
                 return dk2::game::isDefinition(o.definition, ctx.balance.ids.heroLevelSelector) && o.position.x / dk2::game::kTile == x && o.position.y / dk2::game::kTile == y;
             }))
        kind = Kind::ToggleRoomSwitch;  // My Pet Dungeon's Hero Level Selector: up a level
    else if (left && f.tool.kind == Tool::Dig && [&] {  // its prison's bolt or casino's lever
                 const std::int32_t ri = w.tile(x, y).roomIndex;
                 if (ri < 0 || w.rooms[std::size_t(ri)].owner != k) return false;
                 const dk2::data::Definition* def = ctx.defs.rooms().find(w.rooms[std::size_t(ri)].definition);
                 return def != nullptr && dk2::game::roomSwitchAt(w, ctx.rules, *def, w.rooms[std::size_t(ri)], y * w.width + x);
             }())
        kind = Kind::ToggleRoomSwitch;
    else if (left && f.tool.kind == Tool::Dig && dk2::game::handWouldTake(ctx, k, x, y, true)) kind = Kind::PickUpGround;
    else if (left) kind = room ? Kind::PlaceRoom : (w.tile(x, y).tagged >> k & 1u) ? Kind::UntagDig : Kind::TagDig;  // a tagged one: untagged, as an area from it
    else if (f.tool.kind == Tool::Spell) kind = Kind::CancelCallToArms;
    else kind = holding ? Kind::Drop : Kind::UntagDig;
    // A spell that takes a creature goes to the one the hand's ray hits (as a pick-up does), whatever
    // tile lies behind it; a spell for the ground keeps the tile.
    bool takesCreature = false;
    if (kind == Kind::CastSpell && f.pointed)
        if (const auto rule = ctx.balance.spells.find(std::uint8_t(f.tool.id)); rule != ctx.balance.spells.end()) {
            using T = dk2::game::SpellTarget;
            const T t = rule->second.target;
            takesCreature = t == T::OwnCreature || t == T::EnemyCreature || t == T::AnyCreature || t == T::Possession;
        }
    if (takesCreature)
        out.commands.push_back({Kind::MapCastSpell, k, std::int32_t(f.pointed), 0, f.tool.id});
    else
        out.commands.push_back({kind, k, x, y, f.tool.kind == Tool::Dig ? std::uint16_t(0) : f.tool.id});
    if (statsOn()) std::fprintf(stderr, "NATIVE_CMD {\"kind\":%d,\"x\":%d,\"y\":%d,\"terrain\":%u,\"explored\":%d}\n", int(kind), x, y,
                 unsigned(w.tile(x, y).terrain), int(w.exploredBy(y * w.width + x, k)));
    out.animation = kind == Kind::Slap ? Hand::Slap : kind == Kind::Drop ? (holdingGold ? Hand::DropGold : Hand::DropThing) : kind == Kind::CastSpell ? Hand::SpellCast : Hand::Count;
    return out;
}

std::vector<std::int32_t> MapInput::selection(const Frame& f, std::uint32_t& colour) {
    std::vector<std::int32_t> tiles;
    colour = 0;
    const dk2::game::World& w = f.world;
    if (!f.buttonDown) area_.on = false;  // after this frame's gestures: released where none ended it (over the interface)
    if (!area_.on || !w.inside(f.hoverX, f.hoverY)) return tiles;
    colour = area_.kind == Kind::UntagDig ? 0x60A0A0A0u : area_.kind == Kind::PlaceRoom ? 0x6040FF40u : 0x70FFB030u;
    for (int y = std::min(area_.y, f.hoverY); y <= std::max(area_.y, f.hoverY); ++y)
        for (int x = std::min(area_.x, f.hoverX); x <= std::max(area_.x, f.hoverX); ++x) {
            const std::int32_t t = y * w.width + x;
            const dk2::game::Tile& tile = w.tiles[std::size_t(t)];
            const dk2::game::TerrainRule& r = f.simulation.rules()[tile.terrain];
            const bool seen = w.exploredBy(t, f.keeper);
            const bool fits = area_.kind == Kind::TagDig ? !seen || r.canDig() || r.mineable()  // the fog takes digging orders (0x512D20)
                            : area_.kind == Kind::UntagDig ? (tile.tagged >> f.keeper & 1u) != 0
                            : seen && tile.owner == f.keeper && tile.roomIndex < 0 && !r.solid && r.owned && !r.room;
            if (fits) tiles.push_back(t);
        }
    return tiles;
}

}  // namespace native_game
