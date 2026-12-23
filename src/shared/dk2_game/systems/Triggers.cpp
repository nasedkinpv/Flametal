// Level scripts (<Level>Triggers.kld), as DKII-DX.exe runs them.
//
// Trees and owners: the level's (world, walked as keeper 3's player), each
// player's, each action point's, each creature's (placed creatures and hero
// party members) and each hero party's (switched off until the party is
// created, 0x519A20). Every original turn each tree's root sibling chain is
// walked (0x518150 and its four twins):
//   condition  if switched on (repeat > 0) and it holds now, its child chain
//              is walked at once, carrying its repeat;
//   action     if switched on and it succeeds, it is switched off when the
//              carried repeat is 1 (one-shot), else it runs again every turn
//              its condition holds; then its child chain is walked; a failed
//              action stays on and is tried again next turn.
// So nesting is level-triggered and conditions are never used up. Events
// (creature created/killed/attacked..., pay day, panel buttons, hand) do not
// hold when walked: raised where they happen, they run the children of the
// matching top-level conditions of the owner's tree (0x49AA30, 0x4C7A50).
// A creature's conditions and actions fall through to its owner player's,
// then the world's; a player's to the world's; an action point's to the
// world's (the evaluator/dispatcher chains). Flags are bytes; flag 128 is
// the score.
// NATIVE POLICY: camera transitions end after Policy::transitionSeconds;
// a kill goes to the player whose creature hit last (lastHitBy); actions that
// only show something (camera, buttons, widescreen, speech) succeed and
// queue a ScriptEvent for the app.
#include "dk2_game/RoomFurniture.h"
#include "dk2_game/systems/CombatSystems.h"
#include "dk2_game/systems/CreaturesSystems.h"
#include "dk2_game/systems/LevelSystems.h"

#include <algorithm>

namespace dk2::game {
namespace {

using data::TriggerAction;
using data::TriggerCondition;
using data::TriggerRecord;

// Who a tree belongs to: `this` of the original's evaluators.
struct Owner {
    PlayerId player = 0;            // the player (a creature's owner)
    EntityId creature = 0;          // creature trees (found again on each use: actions spawn creatures)
    std::int16_t actionPoint = -1;  // action point trees (index into World::actionPoints)
};

Creature* creatureById(World& w, EntityId id) {
    if (id == 0) return nullptr;
    for (Creature& c : w.creatures) if (c.id == id) return &c;
    return nullptr;
}

bool compare(std::int64_t target, data::Comparison c, std::int64_t value) {
    switch (c) {
    case data::Comparison::Less: return target < value;
    case data::Comparison::LessOrEqual: return target <= value;
    case data::Comparison::Equal: return target == value;
    case data::Comparison::Greater: return target > value;
    case data::Comparison::GreaterOrEqual: return target >= value;
    case data::Comparison::NotEqual: return target != value;
    default: return false;
    }
}

bool isOff(const World& w, std::uint16_t id) { return id < w.script.off.size() && w.script.off[id] != 0; }
void setOff(World& w, std::uint16_t id, bool off) {
    if (w.script.off.size() <= id) w.script.off.resize(std::size_t(id) + 1, 0);
    w.script.off[id] = off ? 1 : 0;
}

// Switches a whole subtree on or off (0x519A20).
void switchTree(World& w, std::uint16_t first, bool on) {
    for (std::uint16_t id = first, guard = 0; id != 0 && guard < 4096; ++guard) {
        const TriggerRecord* t = w.scriptData.find(id);
        if (t == nullptr) break;
        setOff(w, id, !on);
        switchTree(w, t->child, on);
        id = t->next;
    }
}

std::int64_t seconds(const World& w) { return static_cast<std::int64_t>(ticksToSeconds(w.tick)); }

std::int64_t timerSeconds(const World& w, std::uint8_t id, std::uint32_t period) {
    if (id >= w.script.timerStartTurn.size() || w.script.timerStartTurn[id] == 0) return 0;
    return static_cast<std::int64_t>(ticksToSeconds(turnsToTicks(ticksToTurns(w.tick, period) + 1 - w.script.timerStartTurn[id], period)));
}

std::int32_t& flag(World& w, std::uint8_t id) {
    static std::int32_t scratch = 0;
    return id < w.script.flags.size() ? w.script.flags[id] : (scratch = 0);
}

bool worker(const SystemContext& ctx, const Creature& c) { return (ctx.statsOf(c).flags & 0x1u) != 0; }  // trigger counts leave workers out (0x4C7B20)

template <class Pred> std::int64_t count(const World& w, Pred pred) {
    std::int64_t n = 0;
    for (const Creature& c : w.creatures) n += pred(c) ? 1 : 0;
    return n;
}

const data::HeroParty* party(const World& w, std::uint8_t id) {
    for (const data::HeroParty& p : w.heroParties) if (p.id == id) return &p;
    return nullptr;
}

template <class Pred> void eachApTile(const World& w, const data::ActionPoint& ap, Pred pred) {
    for (int y = std::max(ap.y1, 0); y <= std::min(ap.y2, w.height - 1); ++y)
        for (int x = std::max(ap.x1, 0); x <= std::min(ap.x2, w.width - 1); ++x) pred(x, y);
}

bool available(const World& w, data::AvailabilityKind kind, PlayerId p, std::uint32_t id) {
    return data::availabilityOf(w.availability, kind, p, id) == data::AvailabilityValue::Available;
}

// --- conditions ----------------------------------------------------------------

// Creature attributes (0x49AAA0).
bool creatureHolds(SystemContext& ctx, const TriggerRecord& t, const Creature& c, bool& handled) {
    const auto cmp = static_cast<data::Comparison>(t.d[0]);
    handled = true;
    switch (static_cast<TriggerCondition>(t.type)) {
    case TriggerCondition::CreatureHealth:
        return compare(std::int64_t(c.life.health) * 100 / std::max(ctx.statsOf(c).hp, 1), cmp, t.value());
    case TriggerCondition::CreatureGoldHeld:
        return compare(std::int64_t(c.goldCarried) * 100 / std::max(ctx.statsOf(c).maxGoldHeld, 1), cmp, t.value());
    case TriggerCondition::CreatureExperienceLevel:
        return compare(c.level, cmp, t.value());
    default:
        handled = false;
        return false;
    }
}

// Player quantities (0x4C7B20), compared with the value word.
bool playerHolds(SystemContext& ctx, const TriggerRecord& t, PlayerId pid, bool& handled) {
    World& w = ctx.world;
    const auto cmp = static_cast<data::Comparison>(t.d[0]);
    const Player* p = w.player(pid);
    const std::int64_t value = t.value();
    handled = true;
    switch (static_cast<TriggerCondition>(t.type)) {
    case TriggerCondition::PlayerCreatures:  // {cmp, type (0: all but workers)}
        return compare(count(w, [&](const Creature& c) {
                           return c.owner == pid && c.life.health > 0 && (t.d[1] == 0 ? !worker(ctx, c) : c.definition == t.d[1]);
                       }), cmp, value);
    case TriggerCondition::PlayerHappyCreatures:
    case TriggerCondition::PlayerAngryCreatures: {
        const int mood = static_cast<TriggerCondition>(t.type) == TriggerCondition::PlayerHappyCreatures ? 0 : 2;
        return compare(count(w, [&](const Creature& c) {
                           return c.owner == pid && !worker(ctx, c) && (t.d[1] == 0 || c.definition == t.d[1]) &&
                                  c.life.mood(ctx.statsOf(c).unhappyPercent) == mood;
                       }), cmp, value);
    }
    case TriggerCondition::PlayerCreaturesKilled: return p && compare(p->creaturesLost, cmp, value);
    case TriggerCondition::PlayerKillsCreatures: return p && compare(p->creaturesKilled, cmp, value);
    case TriggerCondition::PlayerRoomSlabs: {
        std::int64_t n = 0;
        for (const Room& r : w.rooms) if (r.owner == pid && (t.d[1] == 0 || r.definition == t.d[1])) n += std::int64_t(r.tiles.size());
        return compare(n, cmp, value);
    }
    case TriggerCondition::PlayerRooms: {  // cmp 0: the room (any room) is available
        if (cmp == data::Comparison::None) {
            if (t.d[1] != 0) return available(w, data::AvailabilityKind::Room, pid, t.d[1]);
            for (const data::Definition& d : ctx.defs.rooms().all())
                if (available(w, data::AvailabilityKind::Room, pid, d.id)) return true;
            return false;
        }
        std::int64_t n = 0;
        for (const Room& r : w.rooms) n += r.owner == pid && (t.d[1] == 0 || r.definition == t.d[1]);
        return compare(n, cmp, value);
    }
    case TriggerCondition::PlayerRoomSize: {
        std::int64_t most = 0;
        for (const Room& r : w.rooms) if (r.owner == pid && r.definition == t.d[1]) most = std::max<std::int64_t>(most, r.tiles.size());
        return compare(most, cmp, value);
    }
    case TriggerCondition::PlayerDoors:
    case TriggerCondition::PlayerTraps: {  // cmp 0: available; else count (d[2] & 8 blueprints, & 0x10 armed)
        const bool doors = static_cast<TriggerCondition>(t.type) == TriggerCondition::PlayerDoors;
        if (cmp == data::Comparison::None)
            return available(w, doors ? data::AvailabilityKind::Door : data::AvailabilityKind::Trap, pid, t.d[1]);
        std::int64_t n = 0;
        const auto counts = [&](PlayerId owner, std::uint16_t def, bool blueprint) {
            return owner == pid && (t.d[1] == 0 || def == t.d[1]) &&
                   ((t.d[2] & 0x08u) ? blueprint : (t.d[2] & 0x10u) ? !blueprint : true);
        };
        if (doors) for (const Door& d : w.doors) n += counts(d.owner, d.definition, d.blueprint);
        else for (const Trap& x : w.traps) n += counts(x.owner, x.definition, x.blueprint);
        return compare(n, cmp, value);
    }
    case TriggerCondition::PlayerKeeperSpell: {  // {0, spell (0 any)}: researched
        if (t.d[1] != 0) return available(w, data::AvailabilityKind::Spell, pid, t.d[1]);
        for (const auto& [id, rule] : ctx.balance.spells) if (available(w, data::AvailabilityKind::Spell, pid, id)) return true;
        return false;
    }
    case TriggerCondition::PlayerGold: return p && compare(p->gold, cmp, value);
    case TriggerCondition::PlayerGoldMined: return p && compare(p->goldMined, cmp, value);
    case TriggerCondition::PlayerMana: return p && compare(p->mana, cmp, value);
    case TriggerCondition::PlayerDestroys: return true;
    case TriggerCondition::PlayerKilled:  // {killer (0 any)}: a state
        return p && !p->playing() && (t.d[0] == 0 || p->killedBy == t.d[0]);
    case TriggerCondition::PlayerCreaturesAtLevel:  // {cmp, 0, 1, level, value}
        return compare(count(w, [&](const Creature& c) { return c.owner == pid && !worker(ctx, c) && c.level >= t.d[3]; }), cmp, value);
    case TriggerCondition::PlayerSlaps: return p && compare(p->slaps, cmp, value);
    case TriggerCondition::PlayerCreaturesDying:
        return compare(count(w, [&](const Creature& c) {
                           return c.owner == pid && c.down(w.tick) && (t.d[1] == 0 || c.definition == t.d[1]);
                       }), cmp, value);
    case TriggerCondition::GuiTransitionEnds: return w.script.transitionEndsAt == 0;  // not the turn a camera action starts one
    case TriggerCondition::PlayerRoomFurniture: {  // {cmp, room (0 any)}: the rooms' capacities summed (0x4C7B20 case 0x44)
        std::int64_t n = 0;
        for (const Room& r : w.rooms)
            if (r.owner == pid && (t.d[1] == 0 || r.definition == t.d[1]))
                if (const data::Definition* d = ctx.defs.rooms().find(r.definition)) n += roomCapacity(w, ctx.rules, *d, r, ctx.balance.behaviourOf(r.definition));
        return compare(n, cmp, value);
    }
    default:
        handled = false;
        return false;
    }
}

// Action point conditions (0x4B0D70).
bool actionPointHolds(SystemContext& ctx, const TriggerRecord& t, const data::ActionPoint& ap, bool& handled) {
    World& w = ctx.world;
    const auto cmp = static_cast<data::Comparison>(t.d[0]);
    handled = true;
    const auto inside = [&](const Creature& c) {
        const int x = c.position.x / kTile, y = c.position.y / kTile;
        return x >= ap.x1 && x <= ap.x2 && y >= ap.y1 && y <= ap.y2;
    };
    switch (static_cast<TriggerCondition>(t.type)) {
    case TriggerCondition::ApCongregateIn:  // {cmp, player, creature, kind 0/3 creatures, value}
        if (t.d[3] != 0 && t.d[3] != 3) return false;
        return compare(count(w, [&](const Creature& c) {
                           return inside(c) && (t.d[1] == 0 || c.owner == t.d[1]) && (t.d[2] == 0 || c.definition == t.d[2]);
                       }), cmp, t.value());
    case TriggerCondition::ApClaimPartOf:
    case TriggerCondition::ApClaimAllOf: {
        std::int64_t owned = 0, all = 0;
        eachApTile(w, ap, [&](int x, int y) { ++all; owned += w.tile(x, y).owner == t.d[1]; });
        return static_cast<TriggerCondition>(t.type) == TriggerCondition::ApClaimAllOf ? owned == all && all > 0
                                                                                        : compare(owned, cmp, t.value());
    }
    case TriggerCondition::ApTagPartOf:
    case TriggerCondition::ApTagAllOf: {
        if (t.d[1] >= 8) return false;
        std::int64_t tagged = 0, all = 0;
        eachApTile(w, ap, [&](int x, int y) { ++all; tagged += (w.tile(x, y).tagged >> t.d[1]) & 1u; });
        return static_cast<TriggerCondition>(t.type) == TriggerCondition::ApTagAllOf ? tagged == all && all > 0
                                                                                      : compare(tagged, cmp, t.value());
    }
    case TriggerCondition::ApSlabTypes: {  // {cmp, player (0 any), terrain (0 any: Level4's AP18), -, value}
        std::int64_t n = 0;
        eachApTile(w, ap, [&](int x, int y) {
            n += (t.d[1] == 0 || w.tile(x, y).owner == t.d[1]) && (t.d[2] == 0 || w.tile(x, y).terrain == t.d[2]);
        });
        return compare(n, cmp, t.value());
    }
    case TriggerCondition::ApPossessedCreatureEnters:  // {-, player, creature, kind}
        return count(w, [&](const Creature& c) {
                   return c.possessed && inside(c) && (t.d[1] == 0 || c.owner == t.d[1]) && (t.d[2] == 0 || c.definition == t.d[2]);
               }) > 0;
    default:
        handled = false;
        return false;
    }
}

// World conditions (0x518270).
bool worldHolds(SystemContext& ctx, const TriggerRecord& t) {
    World& w = ctx.world;
    const auto cmp = static_cast<data::Comparison>(t.d[0]);
    switch (static_cast<TriggerCondition>(t.type)) {
    case TriggerCondition::Flag:
        return compare(flag(w, t.d[1]), cmp, t.d[2] == 1 ? std::int64_t(t.value()) : flag(w, t.d[3]));
    case TriggerCondition::Timer:
        return compare(t.d[1] == 16 ? w.script.timeLimitSeconds : timerSeconds(w, t.d[1], ctx.balance.workPeriodTicks), cmp,
                       t.d[2] == 1 ? std::int64_t(t.value()) : timerSeconds(w, t.d[3], ctx.balance.workPeriodTicks));
    case TriggerCondition::LevelTime: return compare(seconds(w), cmp, t.value());
    case TriggerCondition::LevelCreatures:  // {cmp, type (0 any)}
        return compare(count(w, [&](const Creature& c) { return t.d[1] == 0 || c.definition == t.d[1]; }), cmp, t.value());
    case TriggerCondition::PartyCreated: return true;  // its tree is on only once the party exists
    case TriggerCondition::PartyMembersKilled:
    case TriggerCondition::PartyMembersCaptured:
    case TriggerCondition::PartyMembersIncapacitated: {  // {cmp, party, -, -, value}: defined members minus those still fit
        const data::HeroParty* hp = party(w, t.d[1]);
        if (hp == nullptr) return false;
        const auto type = static_cast<TriggerCondition>(t.type);
        const std::int64_t fit = count(w, [&](const Creature& c) {
            if (c.party != t.d[1] + 1) return false;
            if (type == TriggerCondition::PartyMembersKilled) return true;
            if (type == TriggerCondition::PartyMembersCaptured) return c.owner == kGoodPlayer && c.captive.place == Creature::Captivity::Place::None;
            return c.life.health > 0 && !c.down(w.tick);
        });
        return compare(std::int64_t(hp->members.size()) - fit, cmp, t.value());
    }
    default: return false;  // events, and the types no evaluator handles
    }
}

bool holds(SystemContext& ctx, const TriggerRecord& t, const Owner& o) {
    bool handled = false;
    if (Creature* c = creatureById(ctx.world, o.creature)) {
        const bool r = creatureHolds(ctx, t, *c, handled);
        if (handled) return r;
    }
    if (o.actionPoint >= 0) {
        const bool r = actionPointHolds(ctx, t, ctx.world.actionPoints[std::size_t(o.actionPoint)], handled);
        if (handled) return r;
    } else if (o.player != 0) {
        const bool r = playerHolds(ctx, t, o.player, handled);
        if (handled) return r;
    }
    return worldHolds(ctx, t);
}

// --- actions --------------------------------------------------------------------

void walk(SystemContext& ctx, std::uint16_t first, const Owner& o, std::uint8_t repeat);
void raise(World& w, const Creature& c, std::uint8_t type);

Creature& spawnMember(SystemContext& ctx, const data::CreaturePlacement& m, std::uint8_t partyId, int x, int y) {
    World& w = ctx.world;
    Creature& c = w.spawnCreature(m.creatureId, kGoodPlayer, m.level, x, y);
    c.healthPercent = m.initialHealth > 0 ? m.initialHealth : 100;
    c.goldCarried = m.gold;
    c.objective = m.objective;
    c.objectiveActionPoint = m.objectiveActionPoint;
    c.objectivePlayer = m.objectivePlayer;
    c.heroFlags = m.flags;
    c.triggerId = m.triggerId;
    c.mercenary = (m.flags2 & 0x08) != 0;  // 0x51A567
    c.party = static_cast<std::uint8_t>(partyId + 1);
    initHealth(ctx, c);  // conditions later this turn count it (Level19's princes)
    return c;
}

// CREATE_HERO_PARTY (0x519F90): {party, onlyIfNoneAlive, -, -, action point}.
bool createParty(SystemContext& ctx, const TriggerRecord& t) {
    World& w = ctx.world;
    const data::ActionPoint* ap = nullptr;
    for (const data::ActionPoint& p : w.actionPoints) if (p.id == t.d[4]) ap = &p;
    const data::HeroParty* hp = party(w, t.d[0]);
    if (ap == nullptr || hp == nullptr) return true;
    if (t.d[1] != 0 && count(w, [&](const Creature& c) { return c.party == t.d[0] + 1 && c.life.health > 0; }) > 0) return true;
    w.script.events.push_back({TriggerAction::CreateHeroParty, t.d[0], t.d[4], t.id});  // only when it comes
    std::vector<std::int32_t> tiles;
    eachApTile(w, *ap, [&](int x, int y) { if (!ctx.rules[w.tile(x, y).terrain].solid) tiles.push_back(y * w.width + x); });
    if (tiles.empty()) return true;
    if (hp->triggerId != 0) switchTree(w, hp->triggerId, true);
    if (t.d[0] < w.script.partiesCreated.size()) ++w.script.partiesCreated[t.d[0]];
    std::vector<EntityId> spawned;
    // A random party (d[1] != 0, 0x51A1E6..0x51A2C6): its first a Dwarf (it can
    // dig its way in), the rest plain heroes at random, each a level up for every
    // time this party came before (wrapping after 10). NATIVE POLICY: the plain
    // heroes the draw is from (0x51A1F7's table is not decoded).
    static const char* const kPlainHeroes[] = {"Knight", "Dwarf", "Wizard", "Elven Archer", "Thief", "Monk", "Fairy", "Giant", "Guard"};
    const std::uint32_t times = t.d[0] < w.script.partiesCreated.size() ? w.script.partiesCreated[t.d[0]] - 1u : 0u;
    for (std::size_t i = 0; i < hp->members.size(); ++i) {
        data::CreaturePlacement m = hp->members[i];
        if (t.d[1] != 0) {
            const data::Definition* pick =
                ctx.defs.creatures().findByName(i == 0 ? "Dwarf" : kPlainHeroes[w.rng.below(std::uint32_t(std::size(kPlainHeroes)))]);
            if (pick != nullptr) m.creatureId = pick->id;
            m.level = std::uint8_t((std::max<int>(m.level, 1) - 1 + int(times)) % 10 + 1);
        }
        if (ctx.defs.creatures().find(m.creatureId) == nullptr) continue;
        const std::int32_t at = tiles[i % tiles.size()];
        spawned.push_back(spawnMember(ctx, m, t.d[0], at % w.width, at / w.width).id);
    }
    // The party walks at its slowest member's speed; followers (flag 4) go
    // with the leader (flag 2) (finalizeSpawnParty in Flame's CWorld.cpp).
    // A door or trap on the action point's centre breaks (spawnWholeParty).
    constexpr std::uint8_t kLeader = 0x2, kFollower = 0x4;
    std::int32_t slowest = INT32_MAX;
    EntityId leader = 0;
    for (std::size_t i = 0, k = 0; i < hp->members.size(); ++i) {
        if (ctx.defs.creatures().find(hp->members[i].creatureId) == nullptr) continue;
        for (const Creature& c : w.creatures)
            if (c.id == spawned[k]) {
                slowest = std::min(slowest, ctx.statsOf(c).speed);
                if (hp->members[i].flags & kLeader) leader = c.id;
            }
        ++k;
    }
    std::uint8_t followers = 0;
    for (std::size_t i = 0, k = 0; i < hp->members.size(); ++i) {
        if (ctx.defs.creatures().find(hp->members[i].creatureId) == nullptr) continue;
        for (Creature& c : w.creatures)
            if (c.id == spawned[k]) {
                c.partySpeed = slowest;
                if ((hp->members[i].flags & kFollower) && c.id != leader && leader != 0) {
                    c.leader = leader;
                    c.positionInParty = ++followers;  // followers are numbered 1..n
                }
            }
        ++k;
    }
    for (Creature& c : w.creatures)
        if (c.id == leader) c.positionInParty = followers;  // the leader's is n
    {  // on the action point's centre tile
        const int x = (ap->x1 + ap->x2) / 2, y = (ap->y1 + ap->y2) / 2;
        // Effects (spawnWholeParty / finalizeSpawnParty): on a 2x2 Hero Gate
        // (terrain 33) effect 311 at the gate, elsewhere but a 3x1 gate (37)
        // effect 43 over the leader.
        constexpr std::uint8_t kGate2x2 = 33, kGate3x1 = 37;
        const std::uint8_t ground = w.inside(x, y) ? w.tile(x, y).terrain : 0;
        if (ground == kGate2x2) w.addEffect(311, {(x + 1) * kTile, (y + 1) * kTile, 0}, kGoodPlayer);
        else if (ground != kGate3x1 && leader != 0)
            for (const Creature& c : w.creatures)
                if (c.id == leader) w.addEffect(43, {c.position.x, c.position.y, 0x2000}, c.owner);
        w.doors.erase(std::remove_if(w.doors.begin(), w.doors.end(), [&](const Door& d) { return d.x == x && d.y == y; }), w.doors.end());
        w.traps.erase(std::remove_if(w.traps.begin(), w.traps.end(), [&](const Trap& d) { return d.x == x && d.y == y; }), w.traps.end());
    }
    for (const EntityId id : spawned)
        for (const Creature& c : w.creatures) if (c.id == id) raise(w, c, std::uint8_t(TriggerCondition::CreatureCreated));
    return true;
}

// Creature actions (0x49AC80); false: not a creature action.
bool creatureAct(SystemContext& ctx, const TriggerRecord& t, Creature& c, bool& ok) {
    ok = true;
    switch (static_cast<TriggerAction>(t.type)) {
    case TriggerAction::SetObjective:  // {player, objective, -, -, value}: heroes only
        if (c.owner != kGoodPlayer || c.down(ctx.world.tick)) return true;
        c.objective = t.d[1];
        if (t.d[1] == 22 || t.d[1] == 23) c.objectiveActionPoint = std::int32_t(t.value());  // wait / go to action point
        else c.objectivePlayer = t.d[0];  // kill player d[0], steal from it, ...
        c.job = Job{};
        return true;
    case TriggerAction::ForceFirstPerson:
        if (Player* p = ctx.world.player(c.owner); p && p->possessing == 0) { c.possessed = true; p->possessing = c.id; }
        return true;
    case TriggerAction::RemoveFromMap:  // mode 0: gone at once
        c.life.healthSet = true;
        c.life.health = 0;
        c.life.unconsciousUntil = 0;
        c.triggerId = 0;
        return true;
    case TriggerAction::SetFightFlag: c.willFight = t.d[0] == 1; return true;
    case TriggerAction::MakeObjective: {
        // 0x49AFFA: d[0] 0 takes its mark off; else it goes in the first free of six slots. NATIVE
        // POLICY: one slot a creature (the original takes another each time), the dead give theirs up.
        auto& marks = ctx.world.script.objectiveMarks;
        const auto gone = [&](const ScriptState::ObjectiveMark& m) {
            return m.creature == c.id || std::none_of(ctx.world.creatures.begin(), ctx.world.creatures.end(),
                                                      [&](const Creature& o) { return o.id == m.creature; });
        };
        marks.erase(std::remove_if(marks.begin(), marks.end(), gone), marks.end());
        if (t.d[0] != 0 && marks.size() < 6) marks.push_back({c.id, t.d[0]});
        return true;
    }
    case TriggerAction::AlterSpeed:  // d[0]: 0 walk, else run (0x49AC80 case 0x21)
        c.running = t.d[0] != 0;
        return true;
    case TriggerAction::ShowHealthFlower:  // its first four bytes: seconds (0x49AF08)
        ctx.world.script.events.push_back({TriggerAction::ShowHealthFlower, c.id,
                                           std::uint32_t(t.d[0]) | std::uint32_t(t.d[1]) << 8 | std::uint32_t(t.d[2]) << 16 | std::uint32_t(t.d[3]) << 24, t.id});
        return true;
    case TriggerAction::AttachPortalGem:
    case TriggerAction::ZoomTo:
        ctx.world.script.events.push_back({static_cast<TriggerAction>(t.type), c.id, t.d[0], t.id});
        return true;
    default: return false;
    }
}

// Player actions (0x4C8620).
bool playerAct(SystemContext& ctx, const TriggerRecord& t, PlayerId pid, bool& ok) {
    World& w = ctx.world;
    ok = true;
    switch (static_cast<TriggerAction>(t.type)) {
    case TriggerAction::GenerateCreature: {  // {creature, level} at this player's portal
        std::vector<std::int32_t> tiles;
        for (const Room& r : w.rooms)
            if (r.owner == pid && ctx.balance.kindOf(r.definition) == ctx.balance.portalRoom) tiles.insert(tiles.end(), r.tiles.begin(), r.tiles.end());
        if (tiles.empty() || ctx.defs.creatures().find(t.d[0]) == nullptr) { ok = false; return true; }
        const std::int32_t at = tiles[w.rng.below(std::uint32_t(tiles.size()))];
        initHealth(ctx, w.spawnCreature(t.d[0], pid, t.d[1], at % w.width, at / w.width));
        w.script.events.push_back({TriggerAction::GenerateCreature, t.d[0], 1, t.id});  // b: it came
        return true;
    }
    case TriggerAction::ZoomToActionPoint:
    case TriggerAction::SetWidescreen:
    case TriggerAction::SetMusicLevel:
    case TriggerAction::SetSlapsLimit:
        w.script.events.push_back({static_cast<TriggerAction>(t.type), t.d[0], pid, t.id});
        if (static_cast<TriggerAction>(t.type) == TriggerAction::ZoomToActionPoint)  // a pan of half a second at most (0x442650)
            w.script.transitionEndsAt = w.tick + kTicksPerSecond / 2;
        return true;
    default: return false;
    }
}

// World actions (0x518AD0); false: no dispatcher knows it (retried).
bool worldAct(SystemContext& ctx, const TriggerRecord& t) {
    World& w = ctx.world;
    const auto event = [&](std::uint32_t a, std::uint32_t b) { w.script.events.push_back({static_cast<TriggerAction>(t.type), a, b, t.id}); };
    switch (static_cast<TriggerAction>(t.type)) {
    case TriggerAction::Flag: {  // {flag, mode 8 set / 16 add / 32 subtract (| 4: by another flag), -, -, value}
        const std::int32_t v = (t.d[1] & 4u) ? flag(w, static_cast<std::uint8_t>(t.value())) : static_cast<std::int32_t>(t.value());
        std::int32_t& f = flag(w, t.d[0]);
        if (t.d[1] & 8u) f = v;
        else if (t.d[1] & 16u) f += v;
        else if (t.d[1] & 32u) f -= v;
        if (t.d[0] != 128) f &= 0xFF;  // flags are bytes, the score an int
        return true;
    }
    case TriggerAction::InitializeTimer:
        if (t.d[0] == 16) w.script.timeLimitSeconds = static_cast<std::int32_t>(t.value());
        else if (t.d[0] < w.script.timerStartTurn.size()) w.script.timerStartTurn[t.d[0]] = ticksToTurns(w.tick, ctx.balance.workPeriodTicks) + 1;
        return true;
    case TriggerAction::SetTimeLimit:
        w.script.timeLimitSeconds = static_cast<std::int32_t>(t.value());
        event(t.value(), 0);
        return true;
    case TriggerAction::Make: {  // {player, kind 1 room / 2 creature / 3 door / 4 trap / 5 spell, id, available}
        data::setAvailability(w.availability, static_cast<data::AvailabilityKind>(t.d[1]), t.d[0], t.d[2],
                              t.d[3] != 0 ? data::AvailabilityValue::Available : data::AvailabilityValue::Unavailable);
        event(t.d[1] << 8 | t.d[2], t.d[3]);
        return true;
    }
    case TriggerAction::AlterTerrainType: {  // {terrain, player, -, -, x+1, y+1}
        const int x = t.u16at(4) - 1, y = t.u16at(6) - 1;
        if (!w.inside(x, y) || !ctx.rules[t.d[0]].known) return true;
        Tile& tile = w.tile(x, y);
        tile.terrain = t.d[0];
        tile.owner = t.d[1];
        tile.health = ctx.rules[t.d[0]].startingHealth;
        w.rebuildRooms(ctx.defs);
        return true;
    }
    case TriggerAction::ChangeRoomOwner: {  // {-, player, -, -, x+1, y+1}
        const int x = t.u16at(4) - 1, y = t.u16at(6) - 1;
        if (!w.inside(x, y) || w.tile(x, y).roomIndex < 0) return true;
        for (const std::int32_t i : w.rooms[w.tile(x, y).roomIndex].tiles) w.tiles[i].owner = t.d[1];
        w.rebuildRooms(ctx.defs);
        return true;
    }
    case TriggerAction::CollapseHeroGate: {  // {-, -, -, -, x+1, y+1}: the room there falls (0x4E9130)
        const int x = t.u16at(4) - 1, y = t.u16at(6) - 1;
        if (!w.inside(x, y) || w.tile(x, y).roomIndex < 0) return true;
        const Room room = w.rooms[w.tile(x, y).roomIndex];
        if (ctx.balance.kindOf(room.definition) == ctx.balance.heartRoom)
            if (Player* p = w.player(room.owner); p && p->heartSet) p->heartHealth = 0;  // the keeper falls (systems/Heart.cpp)
        for (const std::int32_t i : room.tiles) {
            Tile& tile = w.tiles[i];
            tile.terrain = ctx.rules[tile.terrain].destroyedType;
            tile.owner = kNeutralPlayer;
            tile.health = ctx.rules[tile.terrain].startingHealth;
        }
        w.rebuildRooms(ctx.defs);
        event(std::uint32_t(x), std::uint32_t(y));
        return true;
    }
    case TriggerAction::CreateCreature: {  // {creature, player, level, flags, x, y}
        const int x = t.u16at(4) - 1, y = t.u16at(6) - 1;
        if (!w.inside(x, y) || ctx.defs.creatures().find(t.d[0]) == nullptr) return true;
        Creature& c = w.spawnCreature(t.d[0], t.d[1], t.d[2], x, y);
        initHealth(ctx, c);
        raise(w, c, std::uint8_t(TriggerCondition::CreatureCreated));
        return true;
    }
    case TriggerAction::CreatePortalGem: {  // {object, player, -, -, x, y}
        const int x = t.u16at(4) - 1, y = t.u16at(6) - 1;
        if (!w.inside(x, y) || ctx.defs.objects().find(t.d[0]) == nullptr) return true;
        Object o;
        o.id = w.newId();
        o.definition = t.d[0];
        o.owner = t.d[1];
        o.position = World::tileCenter(x, y);
        w.objects.push_back(o);
        return true;
    }
    case TriggerAction::CreateHeroParty: return createParty(ctx, t);
    case TriggerAction::SetAlliance: {  // {player a, player b, break}
        auto& a = w.alliances;
        a.erase(std::remove_if(a.begin(), a.end(), [&](const auto& e) {
                    return (e.first == t.d[0] && e.second == t.d[1]) || (e.first == t.d[1] && e.second == t.d[0]);
                }),
                a.end());
        if (t.d[2] == 0) a.push_back({t.d[0], t.d[1]});
        return true;
    }
    case TriggerAction::RevealActionPoint: revealActionPoint(ctx, t.d[0], t.d[1] == 0); return true;  // 0 reveals (0x519257 -> 0x454B80), else conceals (0x454E00)
    case TriggerAction::SetPortalStatus: w.script.portalsOpen = t.d[0] != 0; return true;
    case TriggerAction::SetCreatureMoods: w.script.creatureMoods = t.d[0] == 1; return true;
    case TriggerAction::SetSystemMessages: w.script.systemMessages = t.d[0] == 1; return true;
    case TriggerAction::SetTimerSpeech: w.script.timerSpeech = t.d[0] == 1; return true;
    case TriggerAction::WinGame: w.script.outcome = ScriptState::Outcome::Won; event(0, 0); return true;
    case TriggerAction::LoseGame: w.script.outcome = ScriptState::Outcome::Lost; event(0, 0); return true;
    case TriggerAction::FollowCameraPath: {  // {path, action point, flag}: its frames at 30 a second (0x44C1EE)
        const auto it = w.script.cameraPathFrames.find(t.d[0]);
        const std::uint64_t ticks = it == w.script.cameraPathFrames.end()
                                        ? std::uint64_t(ctx.balance.policy.transitionSeconds) * kTicksPerSecond
                                        : std::uint64_t(it->second) * kTicksPerSecond / 30 + 1;
        w.script.transitionEndsAt = w.tick + ticks;
        event(t.d[0], t.d[1]);
        return true;
    }
    case TriggerAction::RotateAroundActionPoint: {  // {point, absolute, s16 degrees, u32 seconds} (0x442650)
        const std::int16_t degrees = std::int16_t(t.d[2] | t.d[3] << 8);
        const std::uint32_t seconds = data::le32(t.d + 4);
        w.script.transitionEndsAt = w.tick + std::uint64_t(std::min<std::uint32_t>(seconds, 600)) * kTicksPerSecond + kTicksPerSecond / 2;
        // b: the degrees (low 16), the seconds (next 15), absolute (bit 31)
        event(t.d[0], std::uint32_t(std::uint16_t(degrees)) | std::min<std::uint32_t>(seconds, 0x7FFF) << 16 | (t.d[1] ? 0x80000000u : 0));
        return true;
    }
    case TriggerAction::PlaySpeech:
    case TriggerAction::DisplayObjective:
    case TriggerAction::Information:
    case TriggerAction::DisplayTextString:
        event(data::le32(t.d), t.d[4]);  // {id u32, action point / text flag}
        return true;
    case TriggerAction::FlashButton:  // {type, id, on, -, u32 seconds} (0x510260): a: type | id << 8 | on << 16, b: seconds
        event(std::uint32_t(t.d[0]) | std::uint32_t(t.d[1]) << 8 | std::uint32_t(t.d[2] != 0) << 16, data::le32(t.d + 4));
        return true;
    case TriggerAction::FlashActionPoint:
    case TriggerAction::DisplaySlabOwner:
    case TriggerAction::DisplayNextRoomType:
        event(t.d[0], t.d[1]);
        return true;
    default:
        event(t.d[0], t.d[1]);  // "Unhandled Trigger Action": tried again next turn
        return false;
    }
}

bool act(SystemContext& ctx, const TriggerRecord& t, const Owner& o) {
    bool ok = true;
    if (Creature* c = creatureById(ctx.world, o.creature); c != nullptr && creatureAct(ctx, t, *c, ok)) return ok;
    if (o.actionPoint < 0 && o.player != 0 && playerAct(ctx, t, o.player, ok)) return ok;
    return worldAct(ctx, t);
}

// --- the walker -------------------------------------------------------------------

void walk(SystemContext& ctx, std::uint16_t first, const Owner& o, std::uint8_t repeat) {
    World& w = ctx.world;
    for (std::uint16_t id = first, guard = 0; id != 0 && guard < 4096; ++guard) {
        const TriggerRecord* t = w.scriptData.find(id);
        if (t == nullptr) break;
        if (!isOff(w, id)) {
            if (!t->action) {
                if (t->repeat > 0 && holds(ctx, *t, o)) walk(ctx, t->child, o, t->repeat);
            } else if (act(ctx, *t, o)) {
                if (repeat == 1) setOff(w, id, true);
                walk(ctx, t->child, o, repeat);
            }
        }
        id = t->next;
    }
}

// An event: the children of the tree's top-level, switched-on conditions of that type.
void runEvent(SystemContext& ctx, std::uint16_t root, const Owner& o, std::uint8_t type, std::uint8_t a, std::uint8_t b) {
    World& w = ctx.world;
    for (std::uint16_t id = root, guard = 0; id != 0 && guard < 4096; ++guard) {
        const TriggerRecord* t = w.scriptData.find(id);
        if (t == nullptr) break;
        if (!t->action && t->type == type && t->repeat > 0 && !isOff(w, id) &&
            (type != std::uint8_t(TriggerCondition::GuiButtonPressed) || (t->d[0] == a && t->d[1] == b)))
            walk(ctx, t->child, o, t->repeat);
        id = t->next;
    }
}

void raise(World& w, const Creature& c, std::uint8_t type) {
    if (c.triggerId != 0) w.script.creatureEvents.push_back({c.id, c.triggerId, c.owner, type});
}

void start(SystemContext& ctx) {
    World& w = ctx.world;
    w.script.started = true;
    for (const data::HeroParty& p : w.heroParties)  // party trees wait for their party (0x519A20)
        if (p.triggerId != 0) switchTree(w, p.triggerId, false);
    for (const Creature& c : w.creatures) raise(w, c, std::uint8_t(TriggerCondition::CreatureCreated));  // placed at load (0x50BDAC)
}

}  // namespace

void raiseCreatureEvent(World& w, const Creature& c, std::uint8_t type) { raise(w, c, type); }

void raisePlayerEvent(World& w, PlayerId player, std::uint8_t type, std::uint8_t a, std::uint8_t b) {
    w.script.playerEvents.push_back({player, type, a, b});
}

void runTriggers(SystemContext& ctx) {
    World& w = ctx.world;
    if (beginsTurn(w.tick, ctx.balance.workPeriodTicks)) {
        // Breaches: the turn an enemy creature first stands on a keeper's floor,
        // DUNGEON_BREACHED for it and ENEMY_BREACHED for the intruder's keeper.
        // NATIVE POLICY (the original's raise is not traced): once until no enemy
        // is left on its ground.
        for (Player& p : w.players) {
            if (p.id < kFirstKeeper) continue;
            PlayerId by = 0;
            std::int32_t where = -1;
            for (const Creature& c : w.creatures) {
                if (c.life.health < 1 || c.carriedBy != 0 || c.captive.place != Creature::Captivity::Place::None ||
                    !hostile(ctx, p.id, c.owner))
                    continue;
                const int x = c.position.x / kTile, y = c.position.y / kTile;
                if (w.inside(x, y) && w.tile(x, y).owner == p.id && !ctx.rules[w.tile(x, y).terrain].solid) { by = c.owner; where = y * w.width + x; break; }
            }
            if (by != 0 && !p.breached) {
                w.addNotice(p.id, PlayerMessage::kBreached, 0, where);  // 0x45313E
                raisePlayerEvent(w, p.id, std::uint8_t(TriggerCondition::PlayerDungeonBreached));
                if (by >= kFirstKeeper) raisePlayerEvent(w, by, std::uint8_t(TriggerCondition::PlayerEnemyBreached));
            }
            p.breached = by != 0;
        }
    }
    // The level's time limit (SET_TIME_LIMIT, world +0x72AA), counted in
    // seconds: every My Pet Dungeon script sets N exactly N seconds before its
    // next LEVEL_TIME unlock, and the campaign's values read as seconds too
    // (Level10 2700: 45 min). [inferred from the data; the decrement at
    // 0x50A64E was read as once a turn and is not re-traced.] At zero the
    // original only raises a flag (+0x72A1 |= 8) and, in multiplayer modes
    // 2/3, ends the keepers; a level's own script decides what time up means.
    if (w.script.timeLimitSeconds > 0 && beginsSecond(w.tick)) --w.script.timeLimitSeconds;
    if (w.scriptData.size() == 0) return;
    if (!w.script.started) start(ctx);
    if (!beginsTurn(w.tick, ctx.balance.workPeriodTicks)) return;
    if (w.script.transitionEndsAt != 0 && w.tick >= w.script.transitionEndsAt) w.script.transitionEndsAt = 0;

    // Events first, against the trees they belong to.
    const auto creatureEvents = std::move(w.script.creatureEvents);
    const auto playerEvents = std::move(w.script.playerEvents);
    w.script.creatureEvents.clear();
    w.script.playerEvents.clear();
    for (const ScriptState::CreatureEvent& e : creatureEvents)
        runEvent(ctx, e.root, {e.owner, e.creature, -1}, e.type, 0, 0);
    for (const ScriptState::PlayerEvent& e : playerEvents) {
        for (const Player& p : w.players)
            if (p.id == e.player && p.triggerId != 0) runEvent(ctx, p.triggerId, {p.id, 0, -1}, e.type, e.a, e.b);
        if (w.levelTrigger != 0) runEvent(ctx, w.levelTrigger, {kFirstKeeper, 0, -1}, e.type, e.a, e.b);
    }

    // The level's tree, the hero parties', each player's, each action point's, each creature's.
    if (w.levelTrigger != 0)
        if (const TriggerRecord* r = w.scriptData.find(w.levelTrigger)) walk(ctx, w.levelTrigger, {kFirstKeeper, 0, -1}, r->repeat);
    for (const data::HeroParty& p : w.heroParties)
        if (p.triggerId != 0) walk(ctx, p.triggerId, {kGoodPlayer, 0, -1}, 1);
    for (std::size_t i = 0; i < w.players.size(); ++i)
        if (const std::uint16_t root = w.players[i].triggerId)
            if (const TriggerRecord* r = w.scriptData.find(root)) walk(ctx, root, {w.players[i].id, 0, -1}, r->repeat);
    for (std::size_t i = 0; i < w.actionPoints.size(); ++i)
        if (const std::uint16_t root = w.actionPoints[i].triggerId)
            if (const TriggerRecord* r = w.scriptData.find(root)) walk(ctx, root, {kFirstKeeper, 0, std::int16_t(i)}, r->repeat);
    std::vector<EntityId> scripted;
    for (const Creature& c : w.creatures) if (c.triggerId != 0) scripted.push_back(c.id);
    for (const EntityId id : scripted)
        if (Creature* c = creatureById(w, id); c != nullptr && c->triggerId != 0)
            if (const TriggerRecord* r = w.scriptData.find(c->triggerId)) walk(ctx, c->triggerId, {c->owner, id, -1}, r->repeat);
}

void petScore(SystemContext& ctx, data::Misc event, std::int32_t times) {
    World& w = ctx.world;
    if (!w.script.petDungeon || times == 0) return;
    std::int32_t& score = w.script.flags[128];
    score = std::max(0, score + times * ctx.balance.variables.misc(event, 0));
}

void runPetDungeon(SystemContext& ctx) {
    World& w = ctx.world;
    if (!w.script.petDungeon) return;
    std::int32_t land = 0;  // the human keeper's (0x455A7B counts player 3's alone)
    for (const Tile& t : w.tiles) land += t.owner == kFirstKeeper;
    if (w.script.petLand >= 0) petScore(ctx, data::Misc::MPD_SCORE_LAND_OWNED, land - w.script.petLand);
    w.script.petLand = land;
}

}  // namespace dk2::game
