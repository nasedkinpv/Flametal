#pragma once

#include "dk2_game/SystemContext.h"

namespace dk2::game {

// Keeper hand (systems/Hand.cpp).
bool pickUp(SystemContext& ctx, PlayerId owner, int x, int y, bool groundOnly=false, EntityId target=0);

bool dropFromHand(SystemContext& ctx, PlayerId owner, int x, int y);

struct RoomObject;

void mountDevice(SystemContext& ctx, Creature& c, const RoomObject& device);

void reaperDepart(SystemContext& ctx, Creature& c);

bool pickUpCreature(SystemContext& ctx, PlayerId owner, EntityId id);  // the creature panel's pick-up (Hand.cpp)

bool takeIntoHand(SystemContext& ctx, Player& hand, Creature& c);     // into its keeper's hand, off the map

void stepToolboxLevel(SystemContext& ctx, int delta);  // the Hero Level Selector clicked (+1) or slapped (-1) (Hand.cpp)

bool slap(SystemContext& ctx, PlayerId owner, int x, int y, EntityId target=0);

bool isSpecialObject(std::uint16_t objectDefinition);  // a special box (Objects.kwd 117-129, 140; systems/Specials.cpp)

// Special objects (systems/Specials.cpp): one on the keeper's ground acts
// when its hand clicks it; Kill / Transfer Creature then want a creature.
bool activateSpecial(SystemContext& ctx, PlayerId keeper, int x, int y);

bool specialAt(const SystemContext& ctx, PlayerId keeper, int x, int y);  // a special the hand would use there

// Whether a left click of the hand on (x, y) takes something (pickUp's own
// rules: a creature of its own, a downed one, a special, stored gold, a
// pickable object) - what a pointer means there, asked rather than guessed.
bool handWouldTake(SystemContext& ctx, PlayerId keeper, int x, int y, bool groundOnly=false);

bool targetSpecial(SystemContext& ctx, PlayerId keeper, int x, int y, EntityId target=0);

void runMana(SystemContext& ctx);      // keepers' mana, once a second (systems/Mana.cpp)
// A keeper's mana a second as runMana counts it now (read only: the interface shows it): what its heart
// and land give, what its imps and armed traps cost, what its running spells drain, and the most it may
// gain. Its mana changes by min(gain + drains, cap) - drains - upkeep.
struct ManaFlow { std::int64_t gain = 0, upkeep = 0, drains = 0, cap = 0, imps = 0, impUpkeepEach = 0; };
ManaFlow manaFlow(const World& w, const TerrainRules& rules, const Balance& balance, const Player& p);

void runSpellEffects(SystemContext& ctx);  // spells running out on creatures (systems/Spells.cpp)

// Keeper spells (systems/Spells.cpp): the mana a cast costs now (-1: no such
// spell), a cast at tile (x, y) (false: not allowed there or not now), and
// taking down the Call To Arms banner.
std::int64_t spellCost(const SystemContext& ctx, PlayerId player, std::uint8_t spell);

// `pointed`: the creature under the hand, 0 for a cast at the tile.
// `free`: no availability, mana or recharge, and its recharge is not started (the heart's free imp, 0x4BBD30 flag 1).
bool castSpell(SystemContext& ctx, PlayerId player, std::uint8_t spell, int x, int y, EntityId pointed = 0, bool free = false);

void cancelCallToArms(SystemContext& ctx, PlayerId player);

void endPossession(SystemContext& ctx, PlayerId keeper);

}  // namespace dk2::game
