#pragma once
// What a mod's skinned model gives the game for each of a creature's moves: the contract between a
// model (Data/Models/<model>.glb, GltfModel.h) and the engine, in one table. The guide to making one
// is mods/MODELS.md; model_mods_check (tests/session/model_mods.cpp) holds every shipped mod to it.
//
// A move is drawn by the first of its row's names the model has (any case: clip names are lowered
// when read), then "idle", then the model's first clip. A name with a dot is a variant of the name
// before it: "melee.claw" answers "melee", and a move with several plays one of them for
// CreatureModels::kVariantSeconds from its start, then another (CreatureModels::variantClip). Which
// move the game plays when is WorldStream::animationFor; the table below says it beside each row.
#include <cstddef>

namespace native_game {

// Slot indices of the animation ArtResources in a creature record, in file
// order as OpenKeeper's KwdFile reads them (1 walk, 2 run, 3 dragged,
// 4 recoil forwards, 5 melee, 6 cast, 7 die, 8 happy, 9 angry, 10 stunned,
// 11 in hand, 12 sleeping, 13 eating, ..., 20 idle 1, 24 fall back,
// 27 get up, 31 idle 2). Imps reuse slots: 5 dig, 13 claim floor; the Horned
// Reaper too (its victory and its chicken stamp, the last four names).
enum class AnimSlot : int {
    Move = 1, Run = 2, Dragged = 3, Melee = 5, Cast = 6, Die = 7, Happy = 8, Angry = 9, Stunned = 10, InHand = 11, Sleep = 12, Eat = 13, Research = 14,
    Tortured = 17, Drink = 19, Idle = 20, Manufacture = 22, Pray = 23, FallBack = 24, ElectricChair = 25, GetUp = 27, Dance = 28, Entrance = 30, Idle2 = 31, Whip = 32, Drunk = 34,
    ReaperGemIntro = 3, ReaperRoar = 20, ReaperGemPickUp = 23, ReaperStomp = 25,
};

struct SlotClips {
    AnimSlot slot;
    const char* names[6];  // tried in order (null ends the row); the first is the move's own name
};

// One row a slot. After the move's own name: what other people's models call it ("walking", "attack",
// "punch", "death", "held", "spell"), then the near move a model without one takes.
inline constexpr SlotClips kSlotClips[] = {
    {AnimSlot::Idle, {"idle"}},                                         // nothing to do (its first frame: how it stands between idles); the Reaper's roar
    {AnimSlot::Idle2, {"idle2"}},                                       // now and then, with nothing to do
    {AnimSlot::Move, {"walk", "walking", "move"}},                      // going anywhere, fleeing too; by the way gone, not the clock
    {AnimSlot::Run, {"run", "running", "walk", "walking"}},             // going to report danger
    {AnimSlot::Drunk, {"drunk", "walk"}},                               // walking drunk
    {AnimSlot::Melee, {"melee", "attack", "punch"}},                    // fighting, training, digging, tolling a bell
    {AnimSlot::Cast, {"cast", "spell", "melee", "attack", "punch"}},    // once, from choosing a spell to its going off; held at its end
    {AnimSlot::Die, {"die", "death"}},                                  // once, falling dead or knocked out; its last frame a body's
    {AnimSlot::Stunned, {"stunned", "idle"}},                           // frozen, held in a whirlwind
    {AnimSlot::Happy, {"happy"}},                                       // celebrating, cheering at its spot
    {AnimSlot::Dance, {"dance", "happy"}},                              // at a crypt, at a casino's jackpot
    {AnimSlot::Angry, {"angry"}},                                       // not played
    {AnimSlot::InHand, {"in_hand", "held"}},                            // in the hand; without one it hangs by its head as it stands
    {AnimSlot::Sleep, {"sleep"}},                                       // in its lair; an imp reinforcing a wall
    {AnimSlot::Eat, {"eat"}},                                           // eating; an imp claiming a tile
    {AnimSlot::Drink, {"drink", "eat"}},                                // at a casino's barrels
    {AnimSlot::Research, {"research"}},                                 // in the library, at a casino's tables
    {AnimSlot::Manufacture, {"manufacture", "melee", "punch"}},         // in the workshop
    {AnimSlot::Pray, {"pray"}},                                         // in the temple; the Reaper taking the Portal Gem
    {AnimSlot::Whip, {"whip", "melee", "punch"}},                       // torturing a prisoner
    {AnimSlot::Tortured, {"tortured"}},                                 // on a torture wheel
    {AnimSlot::ElectricChair, {"chair", "tortured"}},                   // in the electric chair; the Reaper stamping a chicken
    {AnimSlot::Dragged, {"dragged", "die", "death"}},                   // the Reaper's entrance (its gem intro)
    {AnimSlot::FallBack, {"fall_back", "die", "death"}},                // once, stunned: off its feet, and lying till it gets up
    {AnimSlot::Entrance, {"entrance", "idle"}},                         // once, out of the portal in the scene that shows a new creature
    {AnimSlot::GetUp, {"get_up"}},                                      // once, the end of a stun
};

inline const SlotClips* slotClips(AnimSlot slot) {
    for (const SlotClips& row : kSlotClips)
        if (row.slot == slot) return &row;
    return nullptr;
}

// The first of `slot`'s names a model `has` (a clip of that name, or a variant of it); null: none, and
// the move is drawn by the clip named exactly "idle", else by the model's first clip.
template <typename Has>
const char* clipNameFor(AnimSlot slot, const Has& has) {
    if (const SlotClips* row = slotClips(slot))
        for (const char* name : row->names)
            if (name != nullptr && has(name)) return name;
    return nullptr;
}

}  // namespace native_game
