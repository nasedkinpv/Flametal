// The keeper's hand: pick up own creatures, drop them on own ground, slap.
//
// Data: MAX_NUMBER_OF_THINGS_IN_HAND; slap from the creature record (slap
// damage 0xf16, anger 0xf30) and the level's work-rate bonus
// (INCREASED_WORK_RATE_PECENTAGE/DURATION_FROM_SLAPPING, research only). Slap
// anger is a one-off amount on the "other" counter; a slapped sleeper wakes
// owing a quarter of its sleep (0x48B8A0).
// NATIVE POLICY: the creature nearest the tile centre is taken, drops go to
// walkable tiles the keeper owns (captives only into its prison or torture
// chamber; a worker also onto unowned dry ground, as the original); gold and chickens are held too (dropped first), specials on
// its ground act when clicked (systems/Specials.cpp);
// a drop does not throw. Set down (0x46EAB0): in a room, that room's work
// (droppedInRoom, systems/Creatures.cpp); off the rooms, or in one with no
// work, dazed; never in a heart's core. Held over 20 s, a creature's in-hand
// anger (Creatures.kwd 0xf32, most are calmed) runs once a second (0x488d60):
// systems/Creatures.cpp.
#include "dk2_game/systems/CombatSystems.h"
#include "dk2_game/systems/CreaturesSystems.h"
#include "dk2_game/systems/EconomySystems.h"
#include "dk2_game/systems/LevelSystems.h"
#include "dk2_game/systems/PlayerSystems.h"
#include "dk2_game/systems/RoomsSystems.h"
#include "dk2_game/RoomFurniture.h"

#include <algorithm>
#include <climits>
#include <cmath>
#include <cstdlib>
#include <optional>

namespace dk2::game {
namespace {

// The keeper's creature (or one it holds captive) nearest the tile centre;
// with `downed`, a downed creature on its own ground (its own or an enemy).
Creature* onTile(World& w, PlayerId owner, int x, int y, bool downed = false, EntityId id=0) {
    Creature* best = nullptr;
    std::int64_t bestD = INT64_MAX;
    const Fixed3 centre = World::tileCenter(x, y);
    for (Creature& c : w.creatures) {
        if (id && c.id!=id) continue;
        const bool captive = c.captive.place != Creature::Captivity::Place::None;
        if (downed ? !c.down(w.tick) || captive || w.tile(x, y).owner != owner
                   : (captive ? c.captive.jailer != owner : (c.owner != owner || c.hero) && !c.toolbox) || c.life.health < 1)
            continue;
        if (c.carriedBy != 0) continue;
        if (c.position.x / kTile != x || c.position.y / kTile != y) continue;
        const std::int64_t dx = c.position.x - centre.x, dy = c.position.y - centre.y;
        if (dx * dx + dy * dy < bestD) { bestD = dx * dx + dy * dy; best = &c; }
    }
    return best;
}

void calm(Creature& c) {
    c.job = Job{};
    c.motion.activity = Activity::Idle;
    c.motion.path.clear();
    c.motion.next = 0;
}

}  // namespace

namespace {

constexpr std::uint32_t kHandPickable = 0x100;  // Objects.kwd flags at 0x344

// Gold or a chicken lying on the keeper's ground, its own or nobody's
// (0x49c160). Also let custom Temple recipes make their pickable ingredients
// hand-manipulable without changing ordinary workshop/research pickup.
bool pickUpObject(SystemContext& ctx, Player& p, int x, int y) {
    World& w = ctx.world;
    if (w.tile(x, y).owner != p.id) return false;
    // A Treasury or Dungeon Heart tile's stored gold: all of it, as a pile in
    // the hand (the stored heap leaving its room takes the tile's whole
    // amount, 0x4C0D49).
    if (Tile& tile = w.tile(x, y); tile.gold > 0 && tileGoldCapacity(ctx, y * w.width + x) > 0) {
        Object pile;
        pile.id = w.newId();
        pile.definition = ctx.balance.ids.gold;
        pile.owner = p.id;
        pile.gold = tile.gold;
        p.gold -= tile.gold;
        tile.gold = 0;
        p.heldObjects.push_back(pile);
        return true;
    }
    const auto it = std::find_if(w.objects.begin(), w.objects.end(), [&](const Object& o) {
        if (o.position.x / kTile != x || o.position.y / kTile != y || !(objectFlags(ctx, o.definition) & kHandPickable) ||
            (o.owner != p.id && o.owner != kNeutralPlayer && o.owner != 0)) return false;
        if (!o.crate.is && (o.gold > 0 || o.definition == ctx.balance.chickenObject)) return true;
        if (o.reserved || o.definition > UINT8_MAX) return false;
        for (const auto& recipe : ctx.balance.variables.sacrifices())
            for (std::uint8_t i = 0; i < recipe.count; ++i)
                if (recipe.kinds[i] == 2 && recipe.ids[i] == o.definition) return true;
        return false;
    });
    if (it == w.objects.end()) return false;
    p.heldObjects.push_back(*it);
    w.objects.erase(it);
    return true;
}

// Gold onto its creature pays all it owes and calms it, the creature keeping
// half; onto a store of its keeper it is stored; elsewhere a pile. A chicken
// onto its creature is eaten; elsewhere it runs loose (0x49efa0..0x49f460).
bool dropObject(SystemContext& ctx, Player& p, int x, int y) {
    World& w = ctx.world;
    Object o = p.heldObjects.back();
    p.heldObjects.pop_back();
    Creature* c = nullptr;
    for (Creature& k : w.creatures)
        if (k.owner == p.id && !k.hero && k.life.health > 0 && k.position.x / kTile == x && k.position.y / kTile == y &&
            k.definition != ctx.balance.workerCreature)
            c = &k;
    if (o.gold > 0) {
        if (c != nullptr) {
            c->goldCarried = std::uint16_t(std::min<std::int32_t>(c->goldCarried + o.gold / 2, ctx.statsOf(*c).maxGoldHeld));
            c->life.owedPay = 0;
            c->life.clearAnger(Anger::NoPay);
            return true;
        }
        const Tile& tile = w.tile(x, y);
        const std::uint16_t room = tile.roomIndex >= 0 ? w.rooms[std::size_t(tile.roomIndex)].definition : 0;
        const std::int32_t rest = room == ctx.balance.treasuryRoom || room == ctx.balance.heartRoom ? storeGold(ctx, p.id, o.gold) : o.gold;
        dropGoldPile(ctx, World::tileCenter(x, y), rest, kNeutralPlayer);
        return true;
    }
    if (o.definition <= UINT8_MAX && templePool(ctx, p.id, x, y)) {
        sacrificeObject(ctx, p.id, o, x, y);
        return true;
    }
    if (c != nullptr && isDefinition(o.definition, ctx.balance.chickenObject)) {  // a chicken: eaten
        c->life.health = std::min(c->life.health + ctx.statsOf(*c).hpFromChicken, ctx.statsOf(*c).hp);
        c->life.mealsNeeded = 0;
        c->life.lastMealTick = w.tick;
        c->life.clearAnger(Anger::NoFood);
        celebrateMeal(ctx, *c);
        return true;
    }
    o.position = World::tileCenter(x, y);
    w.objects.push_back(o);
    return true;
}

}  // namespace

bool pickUp(SystemContext& ctx, PlayerId owner, int x, int y, bool groundOnly, EntityId id) {
    World& w = ctx.world;
    Player* p = w.player(owner);
    if (p == nullptr || !w.inside(x, y)) return false;
    if (p->pendingSpecial != 0) return !groundOnly && targetSpecial(ctx, owner, x, y, id);
    if (static_cast<std::int32_t>(p->hand.size() + p->heldObjects.size()) >= ctx.balance.handCapacity) return false;
    // Never a downed creature (0x48E6A0 / 0x4BC500 refuse stateFlags 0x200000): only workers carry those.
    Creature* c = groundOnly ? nullptr : onTile(w, owner, x, y, false, id);
    if (id && !c) return false;
    if (c == nullptr) return activateSpecial(ctx, owner, x, y) || pickUpObject(ctx, *p, x, y);
    return takeIntoHand(ctx, *p, *c);
}

// From the creature panel (Text 2309 "Left-click to pick up"): one of its own, standing, free.
bool pickUpCreature(SystemContext& ctx, PlayerId owner, EntityId id) {
    World& w = ctx.world;
    Player* p = w.player(owner);
    if (p == nullptr || p->pendingSpecial != 0) return false;
    if (static_cast<std::int32_t>(p->hand.size() + p->heldObjects.size()) >= ctx.balance.handCapacity) return false;
    for (Creature& c : w.creatures)
        if (c.id == id) {
            const bool held = c.captive.place != Creature::Captivity::Place::None;  // its prisoner too (0x48E6A0: prisonOwner)
            if ((held ? c.captive.jailer != owner : c.owner != owner) || c.life.health < 1 || c.down(w.tick) || c.carriedBy != 0 ||
                c.possessed || c.departingSince != 0)
                return false;
            return takeIntoHand(ctx, *p, c);
        }
    return false;
}

bool takeIntoHand(SystemContext& ctx, Player& hand, Creature& creature) {
    World& w = ctx.world;
    const PlayerId owner = hand.id;
    Player* p = &hand;
    Creature* c = &creature;
    calm(*c);
    raisePlayerEvent(w, owner, std::uint8_t(data::TriggerCondition::PlayerCreaturePickedUp));
    raiseCreatureEvent(w, *c, std::uint8_t(data::TriggerCondition::CreaturePickedUp));
    w.addSound(data::DefinitionKind::Creatures, c->definition, SoundEvent::PickUp, c->position);
    c->life.inHandSince = w.tick;
    c->life.guardDuty = false;  // the pick-up forgets guard duty (action 0x39, 0x5134B9)
    p->hand.push_back(*c);
    w.creatures.erase(w.creatures.begin() + (c - w.creatures.data()));
    return true;
}

bool handWouldTake(SystemContext& ctx, PlayerId owner, int x, int y, bool groundOnly) {
    World& w = ctx.world;
    const Player* p = w.player(owner);
    if (p == nullptr || !w.inside(x, y)) return false;
    if (p->pendingSpecial != 0 || (!groundOnly && onTile(w, owner, x, y) != nullptr) || specialAt(ctx, owner, x, y))
        return true;
    if (w.tile(x, y).owner != owner) return false;
    if (w.tile(x, y).gold > 0 && tileGoldCapacity(ctx, y * w.width + x) > 0) return true;
    return std::any_of(w.objects.begin(), w.objects.end(), [&](const Object& o) {
        return o.position.x / kTile == x && o.position.y / kTile == y && (objectFlags(ctx, o.definition) & kHandPickable) &&
               !o.crate.is && (o.owner == owner || o.owner == kNeutralPlayer || o.owner == 0) &&
               (o.gold > 0 || o.definition == ctx.balance.chickenObject);
    });
}

// The nearest free device of the torture chamber at (x, y) for `c` (0x4F2180):
// a wheel, or an electric chair for those that can sit in one (flag 0x80000);
// free with no victim on it. Null when none.
std::optional<RoomObject> freeDevice(const SystemContext& ctx, const Creature& c, int x, int y) {
    const World& w = ctx.world;
    const std::int32_t ri = w.tile(x, y).roomIndex;
    const data::Definition* def = ri >= 0 ? ctx.defs.rooms().find(w.rooms[std::size_t(ri)].definition) : nullptr;
    if (def == nullptr) return std::nullopt;
    std::optional<RoomObject> best;
    float bestD = 1e30f;
    for (const RoomObject& o : roomObjects(w, ctx.rules, *def, w.rooms[std::size_t(ri)])) {
        if (o.object != 8 && !(o.object == 61 && (ctx.statsOf(c).flags & 0x80000u))) continue;
        if (std::any_of(w.creatures.begin(), w.creatures.end(), [&](const Creature& v) {
                return v.captive.place == Creature::Captivity::Place::Torture && (v.position.y / kTile) * w.width + v.position.x / kTile == o.tile;
            }))
            continue;
        const float d = det::hypot(o.x - (x + 0.5f), o.y - (y + 0.5f));
        if (d < bestD) { bestD = d; best = o; }
    }
    return best;
}

// Onto its device (0x484110 / 0x484CE0 / 0x484590):
//   flat wheel  the tile's centre, 0x200 up, laid back as the wheel (0x600), turning with it
//   wall wheel  the wheel, 0x1C2 out from the wall and 0x800 up, facing the room, rolling with it
//   chair       the tile's centre, facing as the chair
void mountDevice(SystemContext& ctx, Creature& c, const RoomObject& device) {
    World& w = ctx.world;
    const Fixed3 centre = World::tileCenter(device.tile % w.width, device.tile / w.width);
    c.captive = {c.captive.place, c.captive.jailer, 0, device.object, device.spin, device.roll, device.tilt[0], w.tick, 0};
    if (device.wall) {
        const float dx = float(centre.x) - device.x * kTile, dy = float(centre.y) - device.y * kTile, len = std::max(det::hypot(dx, dy), 1.0f);
        c.position = {std::int32_t(device.x * kTile + dx / len * 0x1C2), std::int32_t(device.y * kTile + dy / len * 0x1C2), kTile / 2};
        c.motion.heading = det::atan2(dy, dx);
        const data::Definition* def = ctx.defs.rooms().find(w.rooms[std::size_t(w.tiles[std::size_t(device.tile)].roomIndex)].definition);
        for (const RoomObject& o : roomObjects(w, ctx.rules, *def, w.rooms[std::size_t(w.tiles[std::size_t(device.tile)].roomIndex)]))
            if ((o.object == 62 || o.object == 63) && o.tile == device.tile) c.captive.trough = o.object;
        // The wheel's own sound: a fire wheel over coals (795), else 251.
        w.addSound(data::DefinitionKind::Objects, device.object, c.captive.trough == 62 ? 795 : 251, c.position);
    } else {
        c.position = {centre.x, centre.y, device.object == 8 ? kTile / 8 : 0};
        c.motion.heading = device.yaw + 1.5707963f;  // turned as the device (creature models face a quarter round from objects)
    }
    if (device.object == 8 && c.captive.trough == 0) w.addSound(data::DefinitionKind::Creatures, c.definition, 207, c.position);  // its groan
    c.previous = c.position;
}

bool dropFromHand(SystemContext& ctx, PlayerId owner, int x, int y) {
    World& w = ctx.world;
    Player* p = w.player(owner);
    if (p == nullptr || (p->hand.empty() && p->heldObjects.empty()) || !w.inside(x, y)) return false;
    const Tile& tile = w.tile(x, y);
    // A toolbox hero goes back into its Hero Lair whoever owns it (0x40D8F0).
    const bool toolboxHome = !p->hand.empty() && p->heldObjects.empty() && p->hand.back().toolbox &&
                             tile.terrain == ctx.balance.heroLairTerrain && ctx.balance.heroLairTerrain != 0;
    // A worker is also set down on ground nobody owns: no water, no lava, no room (0x450910, the IS_WORKER
    // branch). NATIVE POLICY: only where the keeper has explored.
    const TerrainRule& ground = ctx.rules[tile.terrain];
    const bool workerOut = !p->hand.empty() && p->heldObjects.empty() && isWorker(ctx, p->hand.back()) &&
                           tile.owner == kNeutralPlayer && !ground.water() && !ground.lava() && tile.roomIndex < 0 &&
                           w.exploredBy(y * w.width + x, owner);
    // An ally's ground takes them as the keeper's own does (0x450910 isAlly). NATIVE POLICY: not its rooms
    // (the original refuses only its Portal's centre and Combat Pit; a room's work is its owner's here).
    const bool allyGround = tile.owner != owner && tile.owner != kNeutralPlayer && tile.owner != 0 && tile.roomIndex < 0 &&
                            !hostile(ctx, owner, tile.owner);
    if ((tile.owner != owner && !toolboxHome && !workerOut && !allyGround) || ground.solid) return false;
    if (!p->heldObjects.empty()) {  // chickens are refused on a heart's core (checkAllowObjectToDrop 0x450BE0), gold is not
        if (tile.heartCore && p->heldObjects.back().definition == ctx.balance.chickenObject) return false;
        return dropObject(ctx, *p, x, y);
    }
    if (tile.heartCore) return false;  // no creature is set down in a heart's core (0x450910 via 0x4DA150). NATIVE POLICY: the Imp
                                     // too (the original lets its own in; the core is blocked ground here)
    // A captive goes only into the keeper's prison or torture chamber.
    const std::uint16_t room = tile.roomIndex >= 0 ? w.rooms[static_cast<std::size_t>(tile.roomIndex)].definition : 0;
    Creature::Captivity::Place place = Creature::Captivity::Place::None;
    if (room != 0 && room == ctx.balance.prisonRoom) place = Creature::Captivity::Place::Prison;
    if (room != 0 && room == ctx.balance.tortureRoom) place = Creature::Captivity::Place::Torture;
    const Creature& held = p->hand.back();
    const bool downed = held.life.health < 1;
    const bool enemy = downed && held.owner != owner;
    if (enemy && place == Creature::Captivity::Place::None) return false;
    Creature c = held;
    // A captive set down anywhere but a prison or a torture chamber of its jailer's is free (0x46EAB0's
    // foreign branch fails -> state 0xFF, 0x4810E0 -> 0x101 clears prisonOwner): it falls, is stunned its
    // length and gets up an enemy at the health it has. NATIVE POLICY: one set in a full torture chamber
    // stays in the hand (the original lets it go).
    const bool freed = c.captive.place != Creature::Captivity::Place::None && place == Creature::Captivity::Place::None && !downed;
    if (freed) c.captive = {};
    else if (c.captive.place != Creature::Captivity::Place::None) c.captive.place = place;
    std::optional<RoomObject> device;
    if (c.captive.place == Creature::Captivity::Place::Torture || (enemy && place == Creature::Captivity::Place::Torture)) {
        device = freeDevice(ctx, c, x, y);
        if (!device) return false;  // every wheel and chair taken
    } else if (place == Creature::Captivity::Place::Torture && !downed && c.owner == owner && c.captive.place == Creature::Captivity::Place::None) {
        // One of its own set right on a free wheel or chair is tortured there (0x46EAB0 / 0x4E8DA0):
        // its health and mood change, it never talks or turns.
        if (std::optional<RoomObject> d = freeDevice(ctx, c, x, y); d && d->tile == y * w.width + x) {
            device = d;
            c.captive.place = Creature::Captivity::Place::Torture;
            c.captive.jailer = owner;
        }
    }
    p->hand.pop_back();
    if (downed) c.life.unconsciousUntil += w.tick - c.life.inHandSince;  // its countdown waited in the hand
    if (templePool(ctx, owner, x, y)) {  // into the pool: an offering, gone (0x472930)
        sacrifice(ctx, owner, c, x, y);
        return true;
    }
    // Onto the very centre of its own Portal or Hero Portal (0x46EAB0 -> 0x4E8DA0 -> state 0xC5, 0x459D50 /
    // 0x45A0D0): sacked - gone at once with what it carries, its kind kept away a while (0x4DC7E0), its
    // sound 0xDF; CREATURE_SACKED / PLAYER_CREATURE_SACKED raised twice, as the original does. Not an Imp.
    if (const Tile& onto = w.tile(x, y); !downed && c.captive.place == Creature::Captivity::Place::None && c.owner == owner &&
                                          c.definition != ctx.balance.workerCreature && onto.owner == owner && onto.roomIndex >= 0) {
        const Room& r = w.rooms[std::size_t(onto.roomIndex)];
        bool centre = ctx.balance.kindOf(r.definition) == ctx.balance.portalRoom || (ctx.balance.heroPortalRoom != 0 && ctx.balance.kindOf(r.definition) == ctx.balance.heroPortalRoom);
        for (int dy = -1; dy <= 1 && centre; ++dy)
            for (int dx = -1; dx <= 1; ++dx) centre = centre && w.inside(x + dx, y + dy) && w.tile(x + dx, y + dy).roomIndex == onto.roomIndex;
        if (centre) {
            c.position = c.previous = World::tileCenter(x, y);
            c.goldCarried = 0;
            creatureLeft(ctx, c);
            for (int k = 0; k < 2; ++k) {
                raiseCreatureEvent(w, c, std::uint8_t(data::TriggerCondition::CreatureSacked));
                raisePlayerEvent(w, owner, std::uint8_t(data::TriggerCondition::PlayerCreatureSacked));
            }
            w.addSound(data::DefinitionKind::Creatures, c.definition, 0xDF, c.position);
            return true;
        }
    }
    c.pitTile = pitArena(ctx, owner, x, y) ? y * w.width + x : -1;  // onto the arena: a pit fighter (0x457A70)
    c.pitLevel = std::uint8_t(c.level);
    c.position = World::tileCenter(x, y);
    c.previous = c.position;
    c.job.nextWork = w.tick;
    if (!downed && !freed && c.owner == owner && c.captive.place == Creature::Captivity::Place::None &&
        c.pitTile < 0 && isWorker(ctx, c))
        droppedWorker(ctx,c,y*w.width+x);
    raisePlayerEvent(w, owner, std::uint8_t(data::TriggerCondition::PlayerCreatureDropped));
    // Let go 2 tiles up (0x4C0EE0: z 0x2000, half a tile lower for a flier), it falls (state 0x4C, 0x46EAB0)
    // and thuds on landing (systems/Movement.cpp).
    c.position.z = 2 * kTile - ((ctx.statsOf(c).flags & 0x2000u) ? kTile / 2 : 0);
    c.previous.z = c.position.z;
    c.life.fallSpeed = 0;
    if (!downed && c.captive.place == Creature::Captivity::Place::None && c.pitTile < 0 && !isWorker(ctx, c) &&
        c.owner == owner) {
        bool dazed = false;  // into a room: its work (0x4E8DA0); off the rooms, or a room with none: stunned (0x46f194)
        if (!seatPitSpectator(ctx, c, x, y) && !droppedInRoom(ctx, c, y * w.width + x, dazed) && dazed) stun(ctx, c);
    }
    if (freed) {
        c.job = Job{};
        c.motion.path.clear();
        c.motion.activity = Activity::Idle;
    }
    // Downed: an enemy set into a cell is its prisoner, one of its own set on its lair gets up.
    if (enemy || (downed && c.life.lairTile == y * w.width + x)) recoverDowned(ctx, c, owner, place);
    if (device && c.captive.place == Creature::Captivity::Place::Torture) mountDevice(ctx, c, *device);
    w.creatures.push_back(c);
    if (freed) stun(ctx, w.creatures.back());
    if (c.captive.place == Creature::Captivity::Place::Prison) imprisoned(ctx, y * w.width + x);
    return true;
}

// My Pet Dungeon's Hero Level Selector (object 130): a click (0x514320, state 0x36) takes it up,
// v = (v + 1) % 30, a slap (0x49C2A0, state 0x37) down, v = v ? v - 1 : 9; every toolbox hero
// standing in the Hero Lair is then level (v % 10) + 1.
void stepToolboxLevel(SystemContext& ctx, int delta) {
    World& w = ctx.world;
    w.toolboxLevel = delta > 0 ? (w.toolboxLevel + 1) % 30 : (w.toolboxLevel == 0 ? 9 : w.toolboxLevel - 1);
    for (Creature& c : w.creatures) {
        if (!c.toolbox || w.tile(c.position.x / kTile, c.position.y / kTile).terrain != ctx.balance.heroLairTerrain) continue;
        c.level = w.toolboxLevel % 10 + 1;
        c.life.health = ctx.statsOf(c).hp;
    }
}

bool slap(SystemContext& ctx, PlayerId owner, int x, int y, EntityId id) {
    World& w = ctx.world;
    if (!w.inside(x, y)) return false;
    Creature* c = onTile(w, owner, x, y, false, id);
    if (id && !c) return false;
    if (c == nullptr && std::any_of(w.objects.begin(), w.objects.end(), [&](const Object& o) {
            return isDefinition(o.definition, ctx.balance.ids.heroLevelSelector) && o.position.x / kTile == x && o.position.y / kTile == y;
        })) {
        stepToolboxLevel(ctx, -1);
        return true;
    }
    if (c == nullptr) {
        // One of its own objects (0x4C0FE0 -> 0x49C2A0): a chicken, or one with Objects.kwd flag 0x400
        // (egg, rat, bat, Jack-In-The-Box), dies; a boulder takes BOULDER_SLAP_DAMAGE (broken at its
        // health). NATIVE POLICY: no knock-away (the port's slap has no direction), a chicken goes at once.
        const auto it = std::find_if(w.objects.begin(), w.objects.end(), [&](const Object& o) {
            return o.owner == owner && o.position.x / kTile == x && o.position.y / kTile == y &&
                   (o.roll.on || o.definition == ctx.balance.chickenObject || (objectFlags(ctx, o.definition) & 0x400u));
        });
        if (it == w.objects.end()) return false;
        if (it->roll.on) it->roll.dealt += ctx.balance.variables.misc(data::Misc::BOULDER_SLAP_DAMAGE, 400);
        else w.objects.erase(it);
        if (Player* sp = w.player(owner)) ++sp->slaps;
        return true;
    }
    if (ctx.statsOf(*c).flags & creature_flag::kHornedReaper) { reaperDepart(ctx, *c); return true; }  // a single slap sends Horny away (0x48B8A0)
    const CreatureStats& s = ctx.statsOf(*c);
    const bool stunned = c->stunned(w.tick);
    hurtCreature(ctx, *c, s.slapDamage);
    if (stunned) c->life.stunnedUntil = w.tick;  // a stunned creature slapped gets up at once (0x48B8A0 -> 0x4813C0)
    c->fight.castSlot = -1;                     // and a spell on its way is lost (the action's flag 1)
    w.addEffect(s.slapEffect, {c->position.x, c->position.y, 0x800}, owner);
    // Up from a stun, or on its keeper's torture device, it is only hurt (0x48B8A0): no anger, no hurry.
    const bool hurtOnly = stunned || c->captive.place == Creature::Captivity::Place::Torture;
    if (!hurtOnly && c->life.jackpotOwed > 0) {  // a jackpot winner slapped (0x4D6CB0): loses a quarter, others resent it
        const std::int32_t owed = c->life.jackpotOwed;
        c->goldCarried = static_cast<std::uint16_t>(c->goldCarried - std::min<std::int32_t>(c->goldCarried, owed * 25 / 100));
        c->life.addAnger(Anger::Other, c->life.anger[std::size_t(Anger::Other)] * 25 / 100);
        if (c->life.jackpotSlaps > 0) {
            w.addNotice(owner, PlayerMessage::kJackpotSlapped);
            for (Creature& o : w.creatures) if (o.owner == c->owner && o.id != c->id) o.life.addAnger(Anger::Other, 5000);
        }
        // A quarter spills about its tile: 1 pile under 1000, 2 under 3000, else 3.
        const std::int32_t spill = std::min<std::int32_t>(c->goldCarried, owed / 4);
        if (spill > 0) {
            c->goldCarried = static_cast<std::uint16_t>(c->goldCarried - spill);
            const int piles = spill < 1000 ? 1 : spill < 3000 ? 2 : 3;
            const int tx = c->position.x / kTile, ty = c->position.y / kTile;
            for (int k = 0; k < piles; ++k)
                dropGoldPile(ctx, {tx * kTile + std::int32_t(w.rng.below(kTile)), ty * kTile + std::int32_t(w.rng.below(kTile)), 0},
                             spill / piles + (k == 0 ? spill % piles : 0), 0);
        }
        ++c->life.jackpotSlaps;
    } else if (!hurtOnly) {
        c->life.addAnger(Anger::Other, s.angerSlap);
    }
    if (!hurtOnly) {
        // Woken (state 0x53): it still owes itself a quarter of its record's sleep (0xEC4 / 4), so it goes
        // back to bed a little later.
        if (c->job.kind == JobKind::Sleep && c->motion.activity != Activity::Walking) {
            c->job = Job{};
            c->job.nextWork = w.tick + kTicksPerSecond;
            c->life.sleepNeeded = std::uint32_t(std::max(s.timeSleep, 0)) * kTicksPerSecond / 4;
        }
        c->life.slappedAt = std::max<std::uint64_t>(w.tick, 1);  // faster at its work (CreatureLife::workingFaster)
        // With no change of speed on it, half as fast again for 100 s (its speed timer +0x459, hard-coded;
        // haste, slow and web share the timer).
        if (w.tick >= c->effects.speedUntil) {
            c->effects.speedPercent = 150;
            c->effects.speedUntil = w.tick + 100 * kTicksPerSecond;
        }
    }
    raisePlayerEvent(w, owner, std::uint8_t(data::TriggerCondition::PlayerCreatureSlapped));
    raiseCreatureEvent(w, *c, std::uint8_t(data::TriggerCondition::CreatureSlapped));
    w.addSound(data::DefinitionKind::Creatures, c->definition, SoundEvent::Slap, c->position);
    if (Player* sp = w.player(owner)) ++sp->slaps;
    return true;
}

}  // namespace dk2::game
