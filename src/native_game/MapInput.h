#pragma once
// What the keeper's pointer does on the map: the tool in hand (Hud's Tool)
// and the map's gestures - taps, right clicks, area drags - become game
// commands. The viewer feeds it the gestures the interface passed on and the
// tile under the pointer, and submits what comes back; a touch shell or a
// replay can drive it the same way. Rules asked of the game (handWouldTake),
// not guessed here.
//   tap        the tool's order on the tile: dig tag, room, spell, door, trap,
//              sell; with the pick, the hand takes what is there first
//   right      with a tool: put it away (back to the pick, the original's
//              way); with the pick: drop what the hand holds, slap, or untag
//   drag       with the pick or a room: a rectangle from the pressed tile,
//              tagged / untagged (begun on a tag) / built when it ends
#include "Hud.h"
#include "dk2_game/Simulation.h"
#include "dk2_ui/Input.h"

#include <cstdint>
#include <vector>

namespace native_game {

class MapInput {
public:
    struct Frame {
        dk2::game::World& world;
        dk2::game::Simulation& simulation;
        dk2::game::PlayerId keeper;
        const Tool& tool;
        int hoverX, hoverY;     // the tile under the pointer, -1 none (over the interface)
        bool buttonDown;        // the primary button, now
        int startX = -1, startY = -1;  // DragBegan: the tile under where the pointer went down
        dk2::game::EntityId pointed = 0; // nearest visible creature, never inferred from the floor tile
    };
    struct Result {
        std::vector<dk2::game::Command> commands;
        bool putToolAway = false;
        Hand animation = Hand::Count;  // a one-shot hand to play (slap, drop, cast)
    };
    Result gesture(const dk2::ui::Gesture& g, const Frame& f);
    // The dragged area's tiles that the order would take, and its colour (0:
    // none). Call after the frame's gestures (a drag released elsewhere ends here).
    std::vector<std::int32_t> selection(const Frame& f, std::uint32_t& colour);

private:
    struct Area { bool on = false; int x = 0, y = 0; dk2::game::Command::Kind kind{}; std::uint16_t room = 0; } area_;
};

}  // namespace native_game
