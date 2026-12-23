// Dungeon Hearts, as DKII-DX.exe runs them:
//   health    lives on the heart object (id 13): DUNGEON_HEART_OBJECT_HEALTH,
//             +DUNGEON_HEART_HEALTH_REGENERATION_PER_SECOND once a second
//             (tickDungeonHeart 0x4D9A60);
//   hits      creatures strike three proxy objects (94) on the heart room's
//             inner tiles (2,1), (1,3), (3,3) (0x4DB700); a hit passes to the
//             heart as plain health loss, no creature modifiers (0x4DA200);
//             targets: the nearest proxy of an enemy heart in sight (0x45CB00,
//             systems/Combat.cpp);
//   defence   every 4 ticks, an enemy within DUNGEON_HEART_REPORTING_DISTANCE
//             of the heart's centre calls the keeper's free fighters within
//             DUNGEON_HEART_CREATURE_GATHERING_DISTANCE above a quarter of
//             their health to fight it (0x4D9690);
//   defeat    at 0 (0x49B5E0 / 0x4DA560 / 0x4DAA10): the killer takes the
//             victim's mana; the gold in its heart spills as neutral piles;
//             its rooms but the heart turn neutral, the rest of its land its
//             terrain's destroyed type (paths dirt, walls rock), neutral; its
//             creatures leave (Creatures.kwd flag 0x1 clear) or die, its
//             prisoners die; what its hand held dies; beaten by a keeper or
//             by heroes; in skirmish the last keeper playing wins (0x4BE630).
//   local     in a single-player session, the losing keeper's rooms are
//             gutted, then downgraded after 15 s; objects 98 relay the
//             collapse across its owned land (0x4DAE40 / 0x4A2CE0).
// NATIVE POLICY: leavers walk to the nearest portal or vanish; no Portal Gem.
#include "dk2_game/systems/CombatSystems.h"
#include "dk2_game/systems/CreaturesSystems.h"
#include "dk2_game/systems/EconomySystems.h"
#include "dk2_game/systems/RoomsSystems.h"

#include <algorithm>
#include <climits>
#include <cmath>
#include <cstdlib>

namespace dk2::game {
namespace {

constexpr std::uint32_t kStays = 0x1;  // Creatures.kwd 0xEFC bit 0 set: dies with its keeper instead of leaving

const Room* heartRoom(const SystemContext& ctx, PlayerId keeper) {
    for (const Room& r : ctx.world.rooms)
        if (r.owner == keeper && ctx.balance.kindOf(r.definition) == ctx.balance.heartRoom && !r.tiles.empty()) return &r;
    return nullptr;
}

Fixed3 heartCentre(const SystemContext& ctx, const Room& r) {
    const World& w = ctx.world;
    long sx = 0, sy = 0;
    for (const std::int32_t t : r.tiles) { sx += t % w.width; sy += t / w.width; }
    return World::tileCenter(int(sx / long(r.tiles.size())), int(sy / long(r.tiles.size())));
}

bool exemptCollapseRoom(const SystemContext& ctx, const Room& room) {
    if (ctx.balance.kindOf(room.definition) == ctx.balance.portalRoom || ctx.balance.kindOf(room.definition) == ctx.balance.heroPortalRoom) return true;
    const auto* def = ctx.defs.rooms().find(room.definition);
    if (def == nullptr) return false;
    const auto rule = RoomRule::from(*def);
    return (rule.onWater() || rule.onLava()) && !rule.onLand();
}

void startCollapse(SystemContext& ctx, PlayerId owner, Fixed3 centre) {
    World& w = ctx.world;
    w.objects.erase(std::remove_if(w.objects.begin(), w.objects.end(), [&](const Object& o) {
        const int x = o.position.x / kTile, y = o.position.y / kTile;
        if (!w.inside(x, y) || w.tile(x, y).owner != owner || w.tile(x, y).roomIndex < 0) return false;
        const auto* d = ctx.defs.objects().find(o.definition);
        return d != nullptr && d->raw.size() >= 0x348 && (data::le32(d->raw.data() + 0x344) & 0x4000u) != 0;
    }), w.objects.end());  // room fixtures, not gold or the loose special boxes
    Object obstacle;
    obstacle.id = w.newId();
    obstacle.definition = ctx.balance.ids.heartObstacle;
    obstacle.owner = owner;
    obstacle.position = centre;
    obstacle.state = Object::State::CollapseDelay;
    w.objects.push_back(obstacle);
}

bool eligibleCollapseTile(const SystemContext& ctx, PlayerId owner, int tile) {
    const World& w = ctx.world;
    const Tile& t = w.tiles[tile];
    if (t.owner != owner) return false;
    if (t.roomIndex < 0) return true;
    const Room& r = w.rooms[t.roomIndex];
    return ctx.balance.kindOf(r.definition) != ctx.balance.heartRoom && !exemptCollapseRoom(ctx, r);
}

Object destructor(SystemContext& ctx, PlayerId owner, Fixed3 at, EntityId parent = 0) {
    Object d;
    d.id = ctx.world.newId();
    d.definition = ctx.balance.ids.destructor;
    d.owner = owner;
    d.position = at;
    d.belongsTo = parent;
    return d;
}

void runCollapse(SystemContext& ctx, Player& owner) {
    World& w = ctx.world;
    auto obstacle = std::find_if(w.objects.begin(), w.objects.end(), [&](const Object& o) {
        return o.owner == owner.id && (o.state == Object::State::CollapseDelay || o.state == Object::State::CollapseActive);
    });
    if (obstacle == w.objects.end()) return;
    const EntityId marker = obstacle->id;
    if (obstacle->state == Object::State::CollapseDelay) {
        if (w.tick < owner.defeatedAt + 15 * kTicksPerSecond) return;
        const Fixed3 centre = obstacle->position;
        obstacle->state = Object::State::CollapseActive;
        const auto* path = ctx.defs.terrain().findByName("Claimed Path");
        if (path != nullptr)
            for (int i = 0; i < int(w.tiles.size()); ++i) {
                Tile& t = w.tiles[i];
                if (t.roomIndex < 0 || !eligibleCollapseTile(ctx, owner.id, i)) continue;
                if (t.gold > 0) {
                    owner.gold -= t.gold;
                    dropGoldPile(ctx, World::tileCenter(i % w.width, i / w.width), t.gold, kNeutralPlayer);
                }
                t.terrain = path->id;
                t.health = ctx.rules[t.terrain].startingHealth;
                t.gold = 0;
            }
        w.rebuildRooms(ctx.defs);
        w.objects.push_back(destructor(ctx, owner.id, centre));
    }
    if (!beginsTurn(w.tick, ctx.balance.workPeriodTicks)) return;
    const auto at = [&](const Object& o) { return (o.position.y / kTile) * w.width + o.position.x / kTile; };
    const auto isNode = [&](const Object& o) { return o.definition == ctx.balance.ids.destructor && o.owner == owner.id; };
    std::vector<Object> children;
    bool changed = false;
    for (Object& node : w.objects) {
        if (!isNode(node) || node.state != Object::State::Destructor) continue;
        if (node.timer == 0) {
            const auto g = std::max<std::uint32_t>(1, kTicksPerSecond / turnPeriod(ctx.balance.workPeriodTicks));
            const auto delay = std::max(1u, w.rng.below(g) + g / 2);
            node.timer = static_cast<std::int32_t>(w.tick + turnsToTicks(delay, ctx.balance.workPeriodTicks));
            std::vector<int> candidates;
            for (int y = node.position.y / kTile - 3; y <= node.position.y / kTile + 3; ++y)
                for (int x = node.position.x / kTile - 3; x <= node.position.x / kTile + 3; ++x) {
                    const int tile = y * w.width + x;
                    if (!w.inside(x, y) || !eligibleCollapseTile(ctx, owner.id, tile)) continue;
                    const auto duplicate = [&](const Object& o) { return isNode(o) && at(o) == tile; };
                    if (std::none_of(w.objects.begin(), w.objects.end(), duplicate) &&
                        std::none_of(children.begin(), children.end(), duplicate))
                        candidates.push_back(tile);
                }
            for (int n = 0; n < 2 && !candidates.empty(); ++n) {
                const auto i = w.rng.below(std::uint32_t(candidates.size()));
                const int tile = candidates[i];
                children.push_back(destructor(ctx, owner.id, World::tileCenter(tile % w.width, tile / w.width), node.id));
                candidates.erase(candidates.begin() + i);
            }
        } else if (w.tick > std::uint64_t(node.timer)) {
            for (Object& child : w.objects) {
                if (!isNode(child) || child.belongsTo != node.id) continue;
                child.belongsTo = 0;
                if (const auto shot = ctx.balance.shots.find(63); shot != ctx.balance.shots.end()) {
                    Creature aim;  // launchShotFrom reads its fixed target position; no creature is spawned
                    aim.position = child.position;
                    const auto& rule = shot->second;
                    const auto range = det::hypot(double(aim.position.x - node.position.x), double(aim.position.y - node.position.y));
                    launchShotFrom(ctx, rule, rule.data1, rule.data2, owner.id, 0, node.position, aim, std::int64_t(range));
                }
            }
            const int i = at(node);
            if (i >= 0 && i < int(w.tiles.size()) && eligibleCollapseTile(ctx, owner.id, i)) {
                Tile& t = w.tiles[i];
                const auto destroyed = ctx.rules[t.terrain].destroyedType;
                if (ctx.rules[destroyed].known) t.terrain = destroyed;
                t.owner = kNeutralPlayer;
                t.health = ctx.rules[t.terrain].startingHealth;
                t.tagged = 0;
                t.gold = 0;
                w.addSound(data::DefinitionKind::Objects, node.definition, 244, node.position);
                changed = true;
            }
            node.definition = 0;
        }
    }
    w.objects.erase(std::remove_if(w.objects.begin(), w.objects.end(), [](const Object& o) {
        return o.state == Object::State::Destructor && o.definition == 0;
    }), w.objects.end());
    w.objects.insert(w.objects.end(), children.begin(), children.end());
    if (changed) w.rebuildRooms(ctx.defs);
    int active = int(std::count_if(w.objects.begin(), w.objects.end(), [&](const Object& o) {
        return isNode(o) && o.state == Object::State::Destructor;
    }));
    for (Object& node : w.objects) {
        if (active >= 2) break;
        if (isNode(node) && node.belongsTo == 0 && node.state == Object::State::None) {
            node.state = Object::State::Destructor;
            ++active;
        }
    }
    if (active > 0) return;
    int chosen = -1;
    std::uint32_t count = 0;
    for (int i = 0; i < int(w.tiles.size()); ++i)
        if (eligibleCollapseTile(ctx, owner.id, i) && w.rng.below(++count) == 0) chosen = i;
    if (chosen >= 0) {
        w.objects.push_back(destructor(ctx, owner.id, World::tileCenter(chosen % w.width, chosen / w.width)));
    } else {
        for (Object& o : w.objects)
            if (o.id == marker) { o.state = Object::State::CollapseDone; break; }
    }
}

void defeat(SystemContext& ctx, Player& victim) {
    World& w = ctx.world;
    const PlayerId killer = victim.lastHeartAttacker;
    victim.killedBy = killer;
    victim.defeatedAt = w.tick;
    victim.status = killer >= kFirstKeeper ? Player::Status::BeatenByKeeper : Player::Status::BeatenByHeroes;
    const bool local = w.localHeartLost(victim.id) && ctx.balance.ids.destructor != 0 && ctx.balance.ids.heartObstacle != 0;
    w.addNotice(victim.id, PlayerMessage::kHeartDestroyed);  // 0x4DA5D0
    if (killer >= kFirstKeeper) w.addNotice(killer, PlayerMessage::kKeeperDefeated);  // 0x4DA776
    if (Player* k = w.player(killer); k != nullptr && killer >= kFirstKeeper) ++k->heartsDestroyed;  // 0x4DA560
    if (const Room* h = heartRoom(ctx, victim.id)) {  // Heart Explosion Effect (the object's death, Objects.kwd 854)
        w.addEffect(recordEffect(ctx.defs.objects().findByName("Dungeon Heart"), 854), heartCentre(ctx, *h), victim.id);
        if (local) startCollapse(ctx, victim.id, heartCentre(ctx, *h));
    }
    victim.computer.on = false;
    if (Player* k = w.player(killer); k != nullptr && killer >= kFirstKeeper) {
        k->mana = std::min<std::int64_t>(k->mana + victim.mana, ctx.balance.maxMana);
        victim.mana = 0;
    }
    // Its heart's gold spills as neutral piles (0x4F38C0); its rooms, the heart aside, turn neutral;
    // the rest of its land falls to its destroyed type, neutral (0x4DAA10).
    for (std::size_t i = 0; i < w.tiles.size(); ++i) {
        Tile& t = w.tiles[i];
        if (t.owner != victim.id) continue;
        if (t.roomIndex >= 0 && ctx.balance.kindOf(w.rooms[t.roomIndex].definition) == ctx.balance.heartRoom) {
            if (t.gold > 0) {
                dropGoldPile(ctx, World::tileCenter(int(i % std::size_t(w.width)), int(i / std::size_t(w.width))), t.gold, kNeutralPlayer);
                victim.gold -= t.gold;
                t.gold = 0;
            }
            continue;
        }
        t.tagged = 0;
        if (local && (t.roomIndex < 0 || !exemptCollapseRoom(ctx, w.rooms[t.roomIndex]))) continue;
        t.owner = kNeutralPlayer;
        if (t.roomIndex >= 0) continue;
        const std::uint8_t to = ctx.rules[t.terrain].destroyedType;
        if (to != t.terrain && ctx.rules[to].known) {
            t.terrain = to;
            t.health = ctx.rules[to].startingHealth;
            t.gold = 0;
        }
    }
    w.rebuildRooms(ctx.defs);
    // What its hand held falls dead by the heart (0x4BCA40); its creatures leave or die, its prisoners die.
    if (const Room* h = heartRoom(ctx, victim.id)) {
        for (Creature& c : victim.hand) {
            c.position = c.previous = heartCentre(ctx, *h);
            c.position.x = c.previous.x = c.position.x + 2 * kTile;  // on the ring: the core is not stood on
            c.life.health = 0;
            c.life.unconsciousUntil = 0;
            w.creatures.push_back(c);
        }
    }
    victim.hand.clear();
    for (Creature& c : w.creatures)
        if (c.owner != victim.id && c.captive.jailer == victim.id && c.captive.place != Creature::Captivity::Place::None && c.life.health > 0) {
            c.lastHitBy = killer;
            c.life.health = 0;
            c.life.unconsciousUntil = 0;
        }
    for (Creature& c : w.creatures) {
        if (c.owner != victim.id || c.life.health < 1) continue;
        c.job = Job{};
        c.motion.path.clear();
        c.motion.activity = Activity::Idle;
        if (ctx.statsOf(c).flags & kStays) { hurtCreature(ctx, c, c.life.health); continue; }
        std::int32_t portal = -1;
        int best = INT_MAX;
        for (const Room& r : w.rooms) {
            if (ctx.balance.kindOf(r.definition) != ctx.balance.portalRoom) continue;
            const int d = std::abs(r.tiles.front() % w.width - c.position.x / kTile) + std::abs(r.tiles.front() / w.width - c.position.y / kTile);
            if (d < best) { best = d; portal = r.tiles.front(); }
        }
        if (portal >= 0 && ctx.paths.find(w, c.position.x / kTile, c.position.y / kTile, portal % w.width, portal / w.width, c.owner,
                                          c.motion.path, 4000, ctx.statsOf(c).flags)) {
            c.job = Job{JobKind::Leave, portal, portal, w.tick};
            c.motion.next = 0;
            c.motion.activity = Activity::Walking;
        } else {
            c.life.health = 0;  // nowhere to go: gone
            c.life.unconsciousUntil = 0;
        }
    }
    if (!w.skirmish) return;
    // The last side standing wins: every keeper still playing, once none of
    // them is hostile to another (allies win together; 0x4BE630 counts keepers).
    std::vector<Player*> left;
    for (Player& p : w.players)
        if (p.id >= kFirstKeeper && heartRoom(ctx, p.id) != nullptr && p.playing()) left.push_back(&p);
    for (const Player* a : left)
        for (const Player* b : left)
            if (a != b && hostile(ctx, a->id, b->id)) return;
    if (!left.empty() && left.size() < std::size_t(std::count_if(w.players.begin(), w.players.end(), [&](const Player& p) {
            return p.id >= kFirstKeeper && p.heartSet;
        })))
        for (Player* p : left)  // 0x4BEDBB; one that won and plays on is not won again (NATIVE: endless)
            if (!(w.script.playingOn >> p->id & 1u)) { p->status = Player::Status::Won; w.addNotice(p->id, PlayerMessage::kConquered); }
}

// Free fighters near the heart go for an enemy close to it (0x4D9690).
void callDefenders(SystemContext& ctx, const Player& keeper, const Room& heart) {
    World& w = ctx.world;
    if ((w.tick + keeper.id) % 4 != 0) return;
    const Fixed3 centre = heartCentre(ctx, heart);
    const std::int64_t alarm = std::int64_t(ctx.balance.heartAlarmTiles) * kTile, gather = std::int64_t(ctx.balance.heartGatherTiles) * kTile;
    const auto near = [&](const Creature& c, std::int64_t r) {
        const std::int64_t dx = c.position.x - centre.x, dy = c.position.y - centre.y;
        return dx * dx + dy * dy <= r * r;
    };
    const Creature* intruder = nullptr;
    for (const Creature& c : w.creatures)
        if (c.life.health > 0 && c.carriedBy == 0 && c.captive.place == Creature::Captivity::Place::None &&  // a prisoner is no intruder
            hostile(ctx, keeper.id, c.owner) && near(c, alarm)) { intruder = &c; break; }
    if (intruder == nullptr) return;
    for (Creature& c : w.creatures) {
        if (c.owner != keeper.id || c.inCombat() || c.job.kind == JobKind::ReportDanger || !canFight(c, w.tick) || ctx.statsOf(c).fightStyle == 0) continue;
        if (c.life.health <= ctx.statsOf(c).hp / 4 || !near(c, gather)) continue;
        const int x = intruder->position.x / kTile, y = intruder->position.y / kTile;
        if (ctx.paths.find(w, c.position.x / kTile, c.position.y / kTile, x, y, c.owner, c.motion.path, 4000, ctx.statsOf(c).flags)) {
            c.job = Job{JobKind::ReportDanger, y * w.width + x, -1, 0};  // 0xFD transit, 0xFE at arrival
            c.motion.next = 0;
            c.motion.activity = Activity::Walking;
        } else {
            // An occupied/non-walkable goal is handled by combat's own approach planner.
            c.job = Job{JobKind::Fight, -1, -1, w.tick};
            c.job.target = intruder->id;
            c.motion.activity = Activity::Idle;
        }
    }
}

}  // namespace

bool heartCollapseRunning(const World& w) {
    return w.localHeartLost(w.localKeeper) && std::any_of(w.objects.begin(), w.objects.end(), [&](const Object& o) {
        return o.owner == w.localKeeper && (o.state == Object::State::CollapseDelay || o.state == Object::State::CollapseActive);
    });
}

std::vector<Fixed3> heartTargets(const SystemContext& ctx, PlayerId keeper) {
    const Room* r = heartRoom(ctx, keeper);
    const Player* p = ctx.world.player(keeper);
    if (r == nullptr || p == nullptr || !p->playing()) return {};
    const World& w = ctx.world;
    int x0 = INT_MAX, y0 = INT_MAX;
    for (const std::int32_t t : r->tiles) { x0 = std::min(x0, t % w.width); y0 = std::min(y0, t / w.width); }
    static constexpr int kProxy[3][4] = {{2, 1, 0x800, 0x4cd}, {1, 3, 0x667, 0x19a}, {3, 3, 0x999, 0x19a}};
    std::vector<Fixed3> out;
    for (const auto& k : kProxy) out.push_back({(x0 + k[0]) * kTile + k[2], (y0 + k[1]) * kTile + k[3], 0});
    return out;
}

void damageHeart(SystemContext& ctx, PlayerId keeper, std::int32_t damage, PlayerId attacker) {
    Player* p = ctx.world.player(keeper);
    if (p == nullptr || !p->playing() || !p->heartSet) return;
    const std::int32_t before = p->heartHealth;
    p->heartHealth = std::min(p->heartHealth - damage, ctx.balance.heartHealth);
    if (damage > 0) {
        p->lastHeartAttacker = attacker;  // falls in runHearts (combat may be walking the creatures)
        const Room* h = heartRoom(ctx, keeper);
        const std::int32_t at = h != nullptr ? h->tiles.front() + 2 * ctx.world.width + 2 : -1;  // its centre
        ctx.world.addNotice(keeper, PlayerMessage::kHeartAttacked, 0, at);  // 0x4DA323
        // Below a quarter: critical (0x4D9AFD) [the threshold inferred].
        if (before * 4 >= ctx.balance.heartHealth && p->heartHealth * 4 < ctx.balance.heartHealth)
            ctx.world.addNotice(keeper, PlayerMessage::kHeartCritical, 0, at);
    }
}

void runHearts(SystemContext& ctx) {
    World& w = ctx.world;
    for (Player& p : w.players) {
        if (p.id < kFirstKeeper || !p.playing()) continue;
        const Room* h = heartRoom(ctx, p.id);
        if (h == nullptr) continue;
        if (!p.heartSet) { p.heartHealth = ctx.balance.heartHealth; p.heartSet = true; }
        if (p.heartHealth <= 0) { defeat(ctx, p); continue; }
        if (beginsSecond(w.tick)) damageHeart(ctx, p.id, -ctx.balance.heartRegenPerSecond, 0);
        callDefenders(ctx, p, *h);
    }
    if (w.localHeartLost(w.localKeeper)) runCollapse(ctx, *w.player(w.localKeeper));
}

}  // namespace dk2::game
