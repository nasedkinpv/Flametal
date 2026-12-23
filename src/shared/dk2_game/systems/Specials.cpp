// The special objects a level places (Objects.kwd 117-129, 140; DKII-DX.exe
// dispatch 0x4a3fc0): the keeper's hand clicks one lying on its own ground
// and it acts at once and is gone (0x407ade); Kill Creatures and Transfer
// Creature first wait for a creature to be clicked (0x408d07).
//   117 Increase Level   every own creature one level up, health full (0x4a42c0)
//   118 Reveal Map       the whole map explored
//   119 Make Safe        rock and walls beside its open ground reinforced (0x4a43e0)
//   120 Destroy Walls    every other keeper's reinforced wall collapses (0x4a45f0)
//   121 Increase Gold    SPECIAL_INCREASE_GOLD_AMOUNT into its stores, the rest a pile (0x4a4710)
//   122 Mana Boost       SPECIAL_INCREASE_MANA_AMOUNT mana, up to its maximum
//   123 Stun Imps        every other keeper's workers stunned (0x4a4870)
//   124 Receive Imps     SPECIAL_RECEIVE_IMPS_AMOUNT level-5 imps around its heart (0x4a4980)
//   125 Make Happy       its creatures' anger gone
//   126 Make Unhappy     every other keeper's creatures as angry as can be (0x4a4c90)
//   127 Kill Creatures   the clicked creature not its own dies (0x4a4d80)
//   128 Heal All         its creatures at full health (0x4a4e50)
//   129 Locate Hidden Land  a campaign secret level found (the app keeps it, 0x4a4f70)
//   140 Transfer Creature   the clicked own creature goes with the keeper to the next level
// Stun Imps: each worker drops its job and is stunned for its own Creatures.kwd stun length (0x4A4870;
// an Imp's is 0: it only falls and gets up). NATIVE POLICY: a transferred creature is handed to the
// app as a ScriptEvent and leaves the level.
#include "dk2_game/systems/CreaturesSystems.h"
#include "dk2_game/systems/EconomySystems.h"
#include "dk2_game/systems/PlayerSystems.h"

#include <algorithm>
#include <cmath>

namespace dk2::game {
namespace {

enum Special : std::uint16_t {
    kIncreaseLevel = 117, kRevealMap, kMakeSafe, kDestroyWalls, kIncreaseGold, kManaBoost, kStunImps, kReceiveImps,
    kMakeHappy, kMakeUnhappy, kKillCreatures, kHealAll, kLocateHiddenLand, kTransferCreature = 140,
};
constexpr std::uint32_t kReinforcedWall = 0x800;  // terrain flag only Reinforced Wall has

bool isSpecial(std::uint16_t def) { return isSpecialObject(def); }

bool own(const Creature& c, PlayerId p) { return c.owner == p && c.life.health > 0 && !c.hero; }

void collapse(SystemContext& ctx, Tile& t) {
    const TerrainRule& r = ctx.rules[t.terrain];
    t.terrain = r.destroyedType;
    t.owner = ctx.rules[t.terrain].owned ? t.owner : kNeutralPlayer;
    t.health = ctx.rules[t.terrain].startingHealth;
}

void makeSafe(SystemContext& ctx, PlayerId p) {
    World& w = ctx.world;
    std::vector<std::int32_t> walls;
    for (int y = 0; y < w.height; ++y)
        for (int x = 0; x < w.width; ++x) {
            const Tile& t = w.tile(x, y);
            if (t.owner != p || ctx.rules[t.terrain].solid) continue;
            for (int dy = -1; dy <= 1; ++dy)
                for (int dx = -1; dx <= 1; ++dx) {
                    if (!w.inside(x + dx, y + dy)) continue;
                    const Tile& n = w.tile(x + dx, y + dy);
                    const TerrainRule& r = ctx.rules[n.terrain];
                    if (r.solid && !r.fixedHealth && (n.owner == p || n.owner == kNeutralPlayer || n.owner == 0))
                        walls.push_back((y + dy) * w.width + x + dx);
                }
        }
    for (const std::int32_t t : walls) {
        Tile& tile = w.tiles[std::size_t(t)];
        const TerrainRule& r = ctx.rules[tile.terrain];
        if (!r.solid || r.fixedHealth) continue;
        if (r.maxHealthType != 0 && ctx.rules[r.maxHealthType].known && r.maxHealthType != tile.terrain) {  // rock -> its wall
            tile.terrain = r.maxHealthType;
            tile.owner = p;
            tile.health = ctx.rules[tile.terrain].startingHealth;
        } else {
            tile.health = std::max<std::int32_t>(tile.health, r.maxHealth);
        }
    }
}

}  // namespace

bool isSpecialObject(std::uint16_t def) { return (def >= kIncreaseLevel && def <= kLocateHiddenLand) || def == kTransferCreature; }

bool specialAt(const SystemContext& ctx, PlayerId p, int x, int y) {
    const World& w = ctx.world;
    if (!w.inside(x, y) || w.tile(x, y).owner != p) return false;
    return std::any_of(w.objects.begin(), w.objects.end(), [&](const Object& o) {
        return isSpecial(o.definition) && o.position.x / kTile == x && o.position.y / kTile == y;
    });
}

bool activateSpecial(SystemContext& ctx, PlayerId p, int x, int y) {
    World& w = ctx.world;
    Player* keeper = w.player(p);
    if (keeper == nullptr || !w.inside(x, y) || w.tile(x, y).owner != p) return false;
    const auto it = std::find_if(w.objects.begin(), w.objects.end(), [&](const Object& o) {
        return isSpecial(o.definition) && o.position.x / kTile == x && o.position.y / kTile == y;
    });
    if (it == w.objects.end()) return false;
    const std::uint16_t kind = it->definition;
    const Fixed3 at = it->position;
    ++keeper->specialsFound;  // 0x4A3FC0
    if (kind == kKillCreatures || kind == kTransferCreature) {  // waits for a creature
        keeper->pendingSpecial = it->id;
        return true;
    }
    w.objects.erase(it);
    const auto var = [&](data::Misc m, std::int32_t d) { return ctx.balance.variables.misc(m, d); };
    switch (kind) {
    case kIncreaseLevel:
        for (Creature& c : w.creatures)
            if (own(c, p)) { levelUp(ctx, c); c.life.health = ctx.statsOf(c).hp; }
        break;
    case kRevealMap:
        if (w.explored.size() == w.tiles.size())
            for (std::uint8_t& e : w.explored) e |= std::uint8_t(1u << p);
        break;
    case kMakeSafe: makeSafe(ctx, p); break;
    case kDestroyWalls:
        for (Tile& t : w.tiles)
            if (t.owner >= kFirstKeeper && t.owner != p && (ctx.rules[t.terrain].flags & kReinforcedWall)) collapse(ctx, t);
        w.rebuildRooms(ctx.defs);
        break;
    case kIncreaseGold:
        dropGoldPile(ctx, at, storeGold(ctx, p, var(data::Misc::SPECIAL_INCREASE_GOLD_AMOUNT, 10000)), kNeutralPlayer);
        break;
    case kManaBoost:
        keeper->mana = std::min<std::int64_t>(keeper->mana + var(data::Misc::SPECIAL_INCREASE_MANA_AMOUNT, 50000), ctx.balance.maxMana);
        break;
    case kStunImps:
        for (Creature& c : w.creatures)
            if (c.owner != p && c.owner >= kFirstKeeper && c.definition == ctx.balance.workerCreature)
                stun(ctx, c);  // each its own stun length (0x4A4870: state 0xD1, then 0xFF); an Imp's is 0
        break;
    case kReceiveImps: {
        Fixed3 centre = at;
        for (const Room& r : w.rooms)
            if (r.owner == p && ctx.balance.kindOf(r.definition) == ctx.balance.heartRoom && !r.tiles.empty())
                centre = World::tileCenter(r.tiles[r.tiles.size() / 2] % w.width, r.tiles[r.tiles.size() / 2] / w.width);
        const int n = var(data::Misc::SPECIAL_RECEIVE_IMPS_AMOUNT, 10);
        for (int i = 0; i < n; ++i) {
            const double a = 6.283185307 * i / std::max(n, 1);
            const int ix = (centre.x + std::int32_t(det::cos(a) * 2.5 * kTile)) / kTile, iy = (centre.y + std::int32_t(det::sin(a) * 2.5 * kTile)) / kTile;
            if (!w.inside(ix, iy) || ctx.rules[w.tile(ix, iy).terrain].solid) continue;
            w.spawnCreature(ctx.balance.workerCreature, p, 5, ix, iy);
        }
        break;
    }
    case kMakeHappy:
        for (Creature& c : w.creatures)
            if (own(c, p)) c.life.anger.fill(0);
        break;
    case kMakeUnhappy:
        for (Creature& c : w.creatures)
            if (c.owner != p && c.owner >= kFirstKeeper && c.life.health > 0) c.life.anger.fill(kMaxAnger);
        break;
    case kHealAll:
        for (Creature& c : w.creatures)
            if (own(c, p)) c.life.health = ctx.statsOf(c).hp;
        break;
    case kLocateHiddenLand:
        w.script.events.push_back({data::TriggerAction::Information, 0x81, p, kEngineEvent});  // the app opens the secret level
        break;
    default: break;
    }
    ++keeper->specialsUsed;
    return true;
}

bool targetSpecial(SystemContext& ctx, PlayerId p, int x, int y, EntityId id) {
    World& w = ctx.world;
    Player* keeper = w.player(p);
    if (keeper == nullptr || keeper->pendingSpecial == 0) return false;
    const auto special = std::find_if(w.objects.begin(), w.objects.end(), [&](const Object& o) { return o.id == keeper->pendingSpecial; });
    keeper->pendingSpecial = 0;
    if (special == w.objects.end() || !w.inside(x, y)) return false;
    const bool kill = special->definition == kKillCreatures;
    Creature* target = nullptr;
    for (Creature& c : w.creatures)
        if ((!id || c.id==id) && c.life.health > 0 && c.position.x / kTile == x && c.position.y / kTile == y && (kill ? c.owner != p : own(c, p)))
            target = &c;
    if (target == nullptr) return false;
    w.objects.erase(special);
    if (kill) {
        hurtCreature(ctx, *target, target->life.health, p);
    } else {  // transfer: it leaves with the keeper for the next level
        w.script.events.push_back({data::TriggerAction::Information, 0x8c, std::uint32_t(target->definition) << 8 | target->level, kEngineEvent});
        const EntityId id = target->id;
        w.creatures.erase(std::remove_if(w.creatures.begin(), w.creatures.end(), [&](const Creature& c) { return c.id == id; }),
                          w.creatures.end());
    }
    ++keeper->specialsUsed;
    return true;
}

}  // namespace dk2::game
