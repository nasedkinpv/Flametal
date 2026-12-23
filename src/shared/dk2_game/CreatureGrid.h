#pragma once
// Creatures by tile, for the questions about who is near (movement's crowding and separation, combat's
// targets): built when a system's turn over the creatures starts, a creature's cell kept as it moves
// (`moved` at the end of its turn). A question gets the creatures of the cells its square touches in
// w.creatures order - the order the scans went in when they asked everyone - so their results (sums
// of doubles, the first of equals) come out bit for bit the same. One born or gone meanwhile: everyone.
#include "dk2_game/World.h"

#include <algorithm>
#include <bitset>
#include <cmath>
#include <cstdint>
#include <vector>

namespace dk2::game {

class CreatureGrid {
public:
    void build(const World& w) {
        width_ = std::max(w.width, 1);
        height_ = std::max(w.height, 1);
        cells_.assign(std::size_t(width_) * std::size_t(height_), {});
        cellOf_.assign(w.creatures.size(), 0);
        for (std::size_t i = 0; i < w.creatures.size(); ++i) {
            cellOf_[i] = cellAt(w.creatures[i].position.x, w.creatures[i].position.y);
            cells_[std::size_t(cellOf_[i])].push_back(std::uint32_t(i));
        }
    }
    void moved(const World& w, std::size_t i) {
        if (i >= cellOf_.size() || cellOf_.size() != w.creatures.size()) return;
        const int cell = cellAt(w.creatures[i].position.x, w.creatures[i].position.y);
        if (cell == cellOf_[i]) return;
        auto& from = cells_[std::size_t(cellOf_[i])];
        from.erase(std::find(from.begin(), from.end(), std::uint32_t(i)));
        cells_[std::size_t(cell)].push_back(std::uint32_t(i));
        cellOf_[i] = cell;
    }
    // Each creature within `reach` of (x, y) on both axes, perhaps more (the caller tests), in order.
    // `owners` (optional): only creatures whose owner (as it is now) is set there - a filter the caller's
    // own test would make anyway, done before the sort.
    template <class F>
    void near(const World& w, std::int32_t x, std::int32_t y, std::int32_t reach, F&& f, const std::bitset<256>* owners = nullptr) const {
        const auto keep = [&](const Creature& o) { return owners == nullptr || owners->test(o.owner); };
        if (cellOf_.size() != w.creatures.size()) {  // one born or gone this turn: everyone, as before
            for (const Creature& o : w.creatures)
                if (keep(o)) f(o);
            return;
        }
        const auto clampX = [&](std::int32_t v) { return std::clamp(int(std::floor(double(v) / kTile)), 0, width_ - 1); };
        const auto clampY = [&](std::int32_t v) { return std::clamp(int(std::floor(double(v) / kTile)), 0, height_ - 1); };
        // The ones found are marked, a bit each by their place in w.creatures, and the marks read off
        // from the lowest: w.creatures order without sorting (a crowd's questions were a quarter of its
        // tick in the sort). The marks are taken off a word at a time before `f` is called, so `f` may ask too.
        const std::size_t words = (w.creatures.size() + 63) / 64;
        if (marks_.size() < words) marks_.resize(words, 0);
        std::size_t found = 0, low = words, high = 0;
        for (int ty = clampY(y - reach); ty <= clampY(y + reach); ++ty)
            for (int tx = clampX(x - reach); tx <= clampX(x + reach); ++tx) {
                for (const std::uint32_t i : cells_[std::size_t(ty) * std::size_t(width_) + std::size_t(tx)])
                    if (keep(w.creatures[i])) {
                        marks_[i / 64] |= std::uint64_t(1) << (i % 64);
                        low = std::min<std::size_t>(low, i / 64);
                        high = std::max<std::size_t>(high, i / 64);
                        ++found;
                    }
            }
        if (found * 4 > w.creatures.size()) {  // most of them: everyone in order, as before (what `f` is given is part of the answer)
            for (std::size_t word = low; word <= high && word < words; ++word) marks_[word] = 0;
            for (const Creature& o : w.creatures)
                if (keep(o)) f(o);
            return;
        }
        for (std::size_t word = low; word <= high && word < words; ++word) {
            std::uint64_t bits = marks_[word];
            marks_[word] = 0;
            for (; bits != 0; bits &= bits - 1) f(w.creatures[word * 64 + std::size_t(__builtin_ctzll(bits))]);
        }
    }

private:
    int cellAt(std::int32_t x, std::int32_t y) const {
        const int tx = std::clamp(int(std::floor(double(x) / kTile)), 0, width_ - 1);
        const int ty = std::clamp(int(std::floor(double(y) / kTile)), 0, height_ - 1);
        return ty * width_ + tx;
    }
    int width_ = 1, height_ = 1;
    std::vector<std::vector<std::uint32_t>> cells_;
    std::vector<int> cellOf_;
    mutable std::vector<std::uint64_t> marks_;  // a bit a creature, all clear between questions
};

// Through the grid when the system set one (SystemContext::creatureGrid), else everyone.
template <class F>
void forNear(const CreatureGrid* grid, const World& w, std::int32_t x, std::int32_t y, std::int32_t reach, F&& f,
             const std::bitset<256>* owners = nullptr) {
    if (grid != nullptr) grid->near(w, x, y, reach, f, owners);
    else
        for (const Creature& o : w.creatures)
            if (owners == nullptr || owners->test(o.owner)) f(o);
}

}  // namespace dk2::game
