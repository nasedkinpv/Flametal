#include "dk2_game/Navigation.h"

#include <algorithm>

namespace dk2::game {

void Navigation::update(const World& w, const TerrainRules& rules, const std::vector<std::int32_t>& pieces) {
    const std::size_t n = std::size_t(w.width) * std::size_t(w.height);
    std::uint8_t byTerrain[256];
    for (int id = 0; id < 256; ++id) {
        const TerrainRule& r = rules[std::uint8_t(id)];
        byTerrain[id] = !r.known || r.solid ? kBlocked : r.water() ? kWater : r.lava() ? kLava : r.damage != 0 ? kHarmful : kFloor;
    }
    std::vector<std::uint8_t>& kind = scratch_;
    kind.resize(n);
    for (std::size_t t = 0; t < n; ++t) kind[t] = w.tiles[t].heartCore ? std::uint8_t(kBlocked) : byTerrain[w.tiles[t].terrain];
    for (const Door& d : w.doors)
        if (!d.blueprint && w.inside(d.x, d.y)) kind[std::size_t(d.y * w.width + d.x)] = kDoor;
    for (const std::int32_t t : pieces)
        if (t >= 0 && std::size_t(t) < n && kind[std::size_t(t)] != kBlocked) kind[std::size_t(t)] = kPiece;
    if (kind == kind_ && rectOf_.size() == n) return;
    kind_.swap(kind);
    rectOf_.assign(n, -1);
    rects_.clear();
    // 0x4CE570: the first free tile, as far right as its kind holds, then whole rows down.
    // A door (its passing depends on who walks) and a piece stay rectangles of their own.
    for (int y = 0; y < w.height; ++y)
        for (int x = 0; x < w.width; ++x) {
            const std::size_t t = std::size_t(y * w.width + x);
            const std::uint8_t k = kind_[t];
            if (k == kBlocked || rectOf_[t] >= 0) continue;
            int x1 = x + 1;
            if (k != kDoor && k != kPiece)
                while (x1 < w.width && kind_[std::size_t(y * w.width + x1)] == k && rectOf_[std::size_t(y * w.width + x1)] < 0) ++x1;
            int y1 = y + 1;
            if (k != kDoor && k != kPiece)
                for (; y1 < w.height; ++y1) {
                    bool row = true;
                    for (int i = x; i < x1 && row; ++i)
                        row = kind_[std::size_t(y1 * w.width + i)] == k && rectOf_[std::size_t(y1 * w.width + i)] < 0;
                    if (!row) break;
                }
            const std::int32_t index = std::int32_t(rects_.size());
            rects_.push_back({x, y, x1, y1, k});
            for (int j = y; j < y1; ++j)
                for (int i = x; i < x1; ++i) rectOf_[std::size_t(j * w.width + i)] = index;
        }
}

}  // namespace dk2::game
