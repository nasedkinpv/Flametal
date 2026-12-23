// Mana, once a second per keeper, as DKII-DX.exe runs it (0x4c10e0):
//   income  = the dungeon heart's DUNGEON_HEART_MANA_GENERATION_INCREASE_PER_SECOND
//           + every owned tile's Terrain.kwd manaGain (claimed path 1, vault 100)
//   upkeep  = each imp costs Create Imp's drain (0x4c1ae0), armed traps their upkeep
//   drains  = running spells (Call To Arms once its prepaid time is over)
//   cap     = MAXIMUM_MANA_GAIN_PER_SECOND + the tiles' maxManaGain
//   net     = min(drains + upkeep + income - upkeep, cap) - drains - upkeep
//   mana    = clamp(mana + net, 0, MAXIMUM_MANA_THRESHOLD)
// As written, a running drain costs only while income is at the cap (it is
// added before the cap and taken after); ported literally, unconfirmed in
// the running original. A drain that cannot be paid ends its spell: the
// banner comes down, possession ends, a summoned Horny leaves.
// Drains: Call To Arms after its prepaid time (x UPGRADED_CALL_TO_ARMS_COST_
// PERCENTAGE once upgraded); possession (x UPGRADED_POSSESSION_COST_
// PERCENTAGE); a summoned Horny's after its first 50 s (0x4c17a0).
// Low mana (0x4c10e0): below LOW_MANA_WARNING_THRESHOLD with no net gain, a
// warning every INSUFFICIENT_MANA_IMP_EVALUATION_PERIOD_SECONDS; the 5th
// (while it has more imps than MINIMUM_IMP_THRESHOLD) starts popping: each
// period one imp - the lowest-levelled, ties the farthest from the heart -
// pops 5 s later unless mana reaches Create Imp's drain (0x4c1bc0, 0x488ce4).
// NATIVE POLICY: possession costs the spell's drain (the per-creature
// POSSESSION_MANA_COST_PER_SECOND field was not found in Creatures.kwd).
// Armed traps cost their Traps.kwd upkeep (0x4C1B60).
#include "dk2_game/systems/PlayerSystems.h"

#include <algorithm>
#include <cstdlib>
#include <vector>

namespace dk2::game {
namespace {

std::int32_t spellDrain(const Balance& balance, const Player& p, std::uint8_t id, std::int32_t upgradedPercent) {
    const auto it = balance.spells.find(id);
    if (it == balance.spells.end()) return 0;
    const auto state = p.spells.find(id);
    const bool upgraded = state != p.spells.end() && state->second.upgraded;
    return it->second.manaDrainPerSecond * (upgraded ? upgradedPercent : 100) / 100;
}

// A summoned (not one-shot) Horny past its free time.
const Creature* drainingReaper(const World& w, const Player& p) {
    for (const Creature& c : w.creatures)
        if (c.owner == p.id && c.drainsFrom != 0 && w.tick >= c.drainsFrom && c.life.health > 0 && c.departingSince == 0) return &c;
    return nullptr;
}

void lowMana(SystemContext& ctx, Player& p, std::int64_t net, std::int64_t imps, std::int64_t impDrain) {
    World& w = ctx.world;
    const std::int32_t threshold = ctx.balance.variables.misc(data::Misc::LOW_MANA_WARNING_THRESHOLD, 100);
    const std::uint64_t period =
        std::uint64_t(std::max(ctx.balance.variables.misc(data::Misc::INSUFFICIENT_MANA_IMP_EVALUATION_PERIOD_SECONDS, 10), 1)) * kTicksPerSecond;
    Player::LowMana& lm = p.lowMana;
    if (p.mana >= impDrain)  // enough for an imp: the marked ones are spared
        for (Creature& c : w.creatures) if (c.owner == p.id) c.popAt = 0;
    if (p.mana >= threshold) { lm = {}; return; }
    if (net > 0 || w.tick < lm.nextCheck) return;
    lm.nextCheck = w.tick + period;
    if (!lm.popping) {
        ++lm.warnings;
        w.script.events.push_back({data::TriggerAction::Information, 0x34, lm.warnings, 0});  // message 0x34
        if (lm.warnings == 4 && imps <= ctx.balance.minimumImps) lm.warnings = 3;
        if (lm.warnings >= 5) lm.popping = true;
        return;
    }
    if (imps <= ctx.balance.minimumImps) return;
    Creature* pop = nullptr;
    std::int64_t far = -1;
    std::int32_t heartX = 0, heartY = 0;
    for (const Room& r : w.rooms)
        if (r.owner == p.id && ctx.balance.kindOf(r.definition) == ctx.balance.heartRoom && !r.tiles.empty()) { heartX = r.tiles.front() % w.width; heartY = r.tiles.front() / w.width; }
    for (Creature& c : w.creatures) {
        if (c.owner != p.id || c.definition != ctx.balance.workerCreature || c.popAt != 0 || c.life.health < 1) continue;
        const std::int64_t d = std::abs(c.position.x / kTile - heartX) + std::abs(c.position.y / kTile - heartY);
        if (pop == nullptr || c.level < pop->level || (c.level == pop->level && d > far)) { pop = &c; far = d; }
    }
    if (pop != nullptr) pop->popAt = w.tick + 5 * kTicksPerSecond;  // hard-coded 5 s (IMP_POP_COUNTDOWN_TIME_SECONDS unread)
}

std::int32_t callToArmsDrain(const World& w, const Balance& balance, const Player& p) {
    if (p.callToArmsTile < 0 || w.tick < p.callToArmsPaidUntil) return 0;
    return spellDrain(balance, p, spell::kCallToArms, balance.upgradedCallToArmsPercent);
}

}  // namespace

ManaFlow manaFlow(const World& w, const TerrainRules& rules, const Balance& balance, const Player& p) {
    ManaFlow f;
    const auto createImp = balance.spells.find(spell::kCreateImp);
    f.impUpkeepEach = createImp != balance.spells.end() ? createImp->second.manaDrainPerSecond : 0;
    std::int64_t tiles = 0, tilesCap = 0;
    for (const Tile& t : w.tiles)
        if (t.owner == p.id) {
            tiles += rules[t.terrain].manaGain;
            tilesCap += rules[t.terrain].maxManaGain;
        }
    for (const Creature& c : w.creatures) f.imps += c.owner == p.id && c.definition == balance.workerCreature;
    std::int64_t trapUpkeep = 0;  // armed traps' Traps.kwd upkeep (0x4C1B60)
    for (const Trap& t : w.traps)
        if (t.owner == p.id && !t.blueprint)
            if (const auto r = balance.traps.find(static_cast<std::uint8_t>(t.definition)); r != balance.traps.end())
                trapUpkeep += r->second.manaUpkeep;
    f.upkeep = f.imps * f.impUpkeepEach + trapUpkeep;
    const std::int64_t possession =
        p.possessing != 0 ? spellDrain(balance, p, spell::kPossession, balance.variables.misc(data::Misc::UPGRADED_POSSESSION_COST_PERCENTAGE, 70)) : 0;
    const Creature* reaper = drainingReaper(w, p);
    const auto horny = balance.spells.find(spell::kSummonHorny);
    const std::int64_t reaperDrain = reaper != nullptr && horny != balance.spells.end() ? horny->second.manaDrainPerSecond : 0;
    f.drains = callToArmsDrain(w, balance, p) + possession + reaperDrain;
    f.gain = balance.heartManaPerSecond + tiles;
    f.cap = balance.maxManaGainPerSecond + tilesCap;
    return f;
}

void runMana(SystemContext& ctx) {
    World& w = ctx.world;
    if (!beginsSecond(w.tick)) return;
    for (Player& p : w.players) {
        if (!p.playing()) continue;  // a beaten keeper's heart is gone
        if (p.id < kFirstKeeper) continue;
        const ManaFlow flow = manaFlow(w, ctx.rules, ctx.balance, p);
        const std::int64_t imps = flow.imps, impUpkeepEach = flow.impUpkeepEach, upkeep = flow.upkeep, drains = flow.drains;
        Creature* reaper = const_cast<Creature*>(drainingReaper(w, p));
        const std::int64_t income = flow.gain - upkeep;
        const std::int64_t cap = flow.cap;
        const std::int64_t net = std::min(drains + upkeep + income, cap) - drains - upkeep;
        p.mana = std::clamp<std::int64_t>(p.mana + net, 0, ctx.balance.maxMana);
        if (drains > p.mana) {  // cannot be paid: the spells end
            p.callToArmsTile = -1;
            if (p.possessing != 0) endPossession(ctx, p.id);
            if (reaper != nullptr) reaperDepart(ctx, *reaper);  // it leaves (0x491B70)
        }
        lowMana(ctx, p, net, imps, impUpkeepEach);
        // Fewer imps than MINIMUM_IMP_THRESHOLD: its heart makes one, free, every
        // TIME_BEFORE_FREE_IMP_GENERATED_SECONDS - a Create Imp cast with no availability, mana or
        // recharge, 2 tiles from the heart's centre (player tick 0x4BB2A0; the wait starts even if it
        // fails). NATIVE POLICY: on a random tile of the heart's ring (2 tiles at a random angle can fall
        // in its core).
        const std::int64_t held = std::count_if(p.hand.begin(), p.hand.end(), [&](const Creature& c) { return c.definition == ctx.balance.workerCreature; });
        if (imps + held < ctx.balance.minimumImps && w.tick >= p.nextFreeImp) {  // one in the hand is still the keeper's
            p.nextFreeImp = w.tick + std::uint64_t(std::max(ctx.balance.freeImpSeconds, 1)) * kTicksPerSecond;
            std::vector<std::int32_t> ring;
            for (const Room& r : w.rooms)
                if (r.owner == p.id && ctx.balance.kindOf(r.definition) == ctx.balance.heartRoom)
                    for (const std::int32_t t : r.tiles)
                        if (!w.tiles[std::size_t(t)].heartCore) ring.push_back(t);
            if (!ring.empty()) {
                const std::int32_t t = ring[w.rng.below(std::uint32_t(ring.size()))];
                castSpell(ctx, p.id, spell::kCreateImp, t % w.width, t / w.width, 0, true);
            }
        }
    }
}

}  // namespace dk2::game
