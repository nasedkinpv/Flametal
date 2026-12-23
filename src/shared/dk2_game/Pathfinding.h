#pragma once
// Tile-grid A* for creatures. 8 directions, diagonals only when both
// orthogonal neighbours are walkable (no corner cutting). Damaging terrain
// (lava) is walkable but expensive, so paths avoid it when they can. A
// locked door blocks its owner's and his allies' creatures; enemies path through doors.
//
// NATIVE POLICY: the original engine's navigation (its route cache and
// per-creature passability classes) is not ported yet; this is the grid model
// the systems use until it is. Scratch buffers are reused between calls.
#include "dk2_game/Navigation.h"
#include "dk2_game/Rules.h"
#include "dk2_game/World.h"

#include <cstdint>
#include <vector>

namespace dk2::game {

class Pathfinder {
public:
    explicit Pathfinder(const TerrainRules& rules) : rules_(rules) {}

    bool walkable(const World& w, int x, int y, PlayerId owner) const;

    // Tiles from start (exclusive) to goal (inclusive) as y * width + x.
    // False when the goal is unreachable within `maxExpanded` nodes.
    // moverFlags: the walker's Creatures.kwd flags - without 0x20 it may not step from other ground
    // onto lava, without 0x10 not onto water (0x4C8BD0, 0x4D0F60), unless it flies (0x2000); ~0 any (objects, the AI's plans).
    bool find(const World& w, int fromX, int fromY, int toX, int toY, PlayerId owner,
              std::vector<std::int32_t>& path, int maxExpanded = 20000, std::uint32_t moverFlags = ~0u);

    // The navigation regions (Navigation.h), covered again first (`pieces`: the tiles of hard room
    // furniture): derived from the World's tiles, doors and furniture, never saved.
    const Navigation& navigation(const World& w, const std::vector<std::int32_t>& pieces) {
        nav_.update(w, rules_, pieces);
        return nav_;
    }

private:
    const TerrainRules& rules_;
    Navigation nav_;
    std::vector<std::uint32_t> cost_, stamp_;
    std::vector<std::uint32_t> doorShut_;  // == generation_: a door on the tile keeps this search's walker out
    std::vector<std::int32_t> parent_;
    std::uint32_t generation_ = 0;
    struct Node { std::uint32_t f; std::int32_t tile; };
    std::vector<Node> open_;
};

}  // namespace dk2::game
