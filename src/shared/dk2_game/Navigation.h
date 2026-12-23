#pragma once
// The ground as the original's navigation sees it: rectangles of one kind of
// ground. The original keeps a class byte a tile (its NavigationSystemMap,
// 0x4D1840) and, where tiles change, cuts the changed area out of its mesh and
// covers it again with rectangles of one class each (0x4CE770; 0x4CE570 takes
// the next one: the first free tile, as far right as the class holds, then as
// many whole rows down), every rectangle two triangles of a constrained
// Delaunay triangulation (0x4CCCB0: its corners inserted, its sides
// constrained). Its routes cross the triangles' shared edges.
// NATIVE POLICY: the rectangles are kept, the triangulation is not: a way's
// portals are the shared sides of the rectangles it crosses (systems/
// Movement.cpp), not the triangle edges the Delaunay flips leave between them.
// The kinds (blocked, floor, water, lava, other harmful or healing ground, a
// door, a hard piece of room furniture) stand in for the original's class
// bits, which are not decoded; a door's and a piece's tile is a region of its
// own, so a room is covered round its pieces (whether the original's map holds
// furniture is not decoded).
#include "dk2_game/Rules.h"
#include "dk2_game/World.h"

#include <cstdint>
#include <vector>

namespace dk2::game {

struct NavRect { std::int32_t x0 = 0, y0 = 0, x1 = 0, y1 = 0; std::uint8_t kind = 0; };  // tiles [x0, x1) x [y0, y1)

class Navigation {
public:
    enum Kind : std::uint8_t { kBlocked = 0, kFloor, kWater, kLava, kHarmful, kDoor, kPiece };
    // Covers the ground again where its kinds changed since the last call (the whole map; the
    // original redoes the changed area only). `pieces`: the tiles of hard room furniture.
    void update(const World& w, const TerrainRules& rules, const std::vector<std::int32_t>& pieces);
    std::int32_t rectAt(std::int32_t tile) const {
        return tile >= 0 && std::size_t(tile) < rectOf_.size() ? rectOf_[std::size_t(tile)] : -1;
    }
    const NavRect& rect(std::int32_t i) const { return rects_[std::size_t(i)]; }

private:
    std::vector<std::uint8_t> kind_, scratch_;
    std::vector<std::int32_t> rectOf_;
    std::vector<NavRect> rects_;
};

}  // namespace dk2::game
