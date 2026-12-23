#include "dk2_game/Pathfinding.h"

#include <algorithm>
#include <cstdlib>

namespace dk2::game {
namespace {

constexpr std::uint32_t kStraight = 10, kDiagonal = 14, kDamagePenalty = 200;

std::uint32_t heuristic(int x, int y, int gx, int gy) {
    const int dx = std::abs(x - gx), dy = std::abs(y - gy);
    return kStraight * static_cast<std::uint32_t>(std::max(dx, dy)) +
           (kDiagonal - kStraight) * static_cast<std::uint32_t>(std::min(dx, dy));
}

}  // namespace

bool Pathfinder::walkable(const World& w, int x, int y, PlayerId owner) const {
    if (!w.inside(x, y)) return false;
    const TerrainRule& r = rules_[w.tile(x, y).terrain];
    if (!r.known || r.solid || w.tile(x, y).heartCore) return false;  // a heart's core (path filters 0x5179D0..)
    // Doors (0x4C8BD0): a locked door or a barricade keeps its keeper's and his
    // allies' creatures out; a secret door nobody has found is a wall to everyone
    // else; enemies path through other doors and break them (systems/Defences.cpp).
    for (const Door& d : w.doors) {
        if (d.x != x || d.y != y || d.blueprint) continue;
        if (allied(w, d.owner, owner) ? (d.locked || d.barricade) : d.hidden) return false;
    }
    return true;
}

bool Pathfinder::find(const World& w, int fromX, int fromY, int toX, int toY, PlayerId owner,
                      std::vector<std::int32_t>& path, int maxExpanded, std::uint32_t moverFlags) {
    path.clear();
    if (!walkable(w, toX, toY, owner) || !w.inside(fromX, fromY)) return false;
    const std::size_t n = static_cast<std::size_t>(w.width) * w.height;
    if (cost_.size() != n) {
        cost_.assign(n, 0);
        stamp_.assign(n, 0);
        doorShut_.assign(n, 0);
        parent_.assign(n, -1);
        generation_ = 0;
    }
    if (++generation_ == 0) {  // stamps wrapped: reset once every 2^32 searches
        std::fill(stamp_.begin(), stamp_.end(), 0);
        std::fill(doorShut_.begin(), doorShut_.end(), 0);
        generation_ = 1;
    }
    // walkable()'s doors, once for this search (they do not change during it): a tile's test is then
    // the terrain alone - walkable() looked through every door of the map for each neighbour.
    for (const Door& d : w.doors)
        if (!d.blueprint && w.inside(d.x, d.y) && (allied(w, d.owner, owner) ? (d.locked || d.barricade) : d.hidden))
            doorShut_[std::size_t(d.y) * std::size_t(w.width) + std::size_t(d.x)] = generation_;
    const auto open = [&](int x, int y) {
        if (!w.inside(x, y)) return false;
        const TerrainRule& r = rules_[w.tile(x, y).terrain];
        return r.known && !r.solid && !w.tile(x, y).heartCore && doorShut_[std::size_t(y) * std::size_t(w.width) + std::size_t(x)] != generation_;
    };
    const auto index = [&](int x, int y) { return static_cast<std::int32_t>(y * w.width + x); };
    // A min-heap with no ties: equal f by tile - the heap's own tie order is the standard library's
    // (libc++ and libstdc++ differ), and the paths with it.
    const auto better = [](const Node& a, const Node& b) { return a.f != b.f ? a.f > b.f : a.tile > b.tile; };
    open_.clear();
    const std::int32_t start = index(fromX, fromY), goal = index(toX, toY);
    stamp_[start] = generation_;
    cost_[start] = 0;
    parent_[start] = -1;
    open_.push_back({heuristic(fromX, fromY, toX, toY), start});
    int expanded = 0;
    while (!open_.empty()) {
        std::pop_heap(open_.begin(), open_.end(), better);
        const Node node = open_.back();
        open_.pop_back();
        const int x = node.tile % w.width, y = node.tile / w.width;
        if (node.f != cost_[node.tile] + heuristic(x, y, toX, toY)) continue;  // stale entry
        if (node.tile == goal) {
            for (std::int32_t t = goal; t != start; t = parent_[t]) path.push_back(t);
            std::reverse(path.begin(), path.end());
            return true;
        }
        if (++expanded > maxExpanded) return false;
        for (int dy = -1; dy <= 1; ++dy) {
            for (int dx = -1; dx <= 1; ++dx) {
                if (dx == 0 && dy == 0) continue;
                const int nx = x + dx, ny = y + dy;
                if (!open(nx, ny)) continue;
                if (dx != 0 && dy != 0 && (!open(x + dx, y) || !open(x, y + dy))) continue;
                const TerrainRule& to = rules_[w.tile(nx, ny).terrain], &from = rules_[w.tile(x, y).terrain];
                const bool flies = (moverFlags & 0x2000u) != 0;  // a flier is not harmed by the ground (0x488930) and crosses it
                if (to.lava() && !from.lava() && !(moverFlags & 0x20u) && !flies) continue;    // lava only for the fire-proof
                if (to.water() && !from.water() && !(moverFlags & 0x10u) && !flies) continue;  // water only for those it spares
                const std::int32_t t = index(nx, ny);
                std::uint32_t c = cost_[node.tile] + (dx != 0 && dy != 0 ? kDiagonal : kStraight);
                if (rules_[w.tile(nx, ny).terrain].damage != 0) c += kDamagePenalty;
                if (stamp_[t] == generation_ && cost_[t] <= c) continue;
                stamp_[t] = generation_;
                cost_[t] = c;
                parent_[t] = node.tile;
                open_.push_back({c + heuristic(nx, ny, toX, toY), t});
                std::push_heap(open_.begin(), open_.end(), better);
            }
        }
    }
    return false;
}

}  // namespace dk2::game
