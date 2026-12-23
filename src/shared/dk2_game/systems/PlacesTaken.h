#pragma once
// Which places creatures hold, while the Creatures system's turn over them runs: a count a tile of
// those working there (or on its wheel), of the guards whose remembered place it is, of the beds held
// and of the beds being walked to. freeTile and freeLairTile asked "who else uses this tile" by going
// through every creature for every asker - a crowd choosing its work in one tick was a million looks
// and a sort a creature. Here each creature's share is counted once and counted again after its own
// turn (PlacesTaken::refresh); an asker takes its own share out. The same answers: DK2_CHECK_PLACES=1
// has both ways answer and stops the run on a difference.
#include "dk2_game/World.h"

#include <cstdint>
#include <vector>

namespace dk2::game {

struct PlacesTaken {
    struct Share {  // one creature's: tiles, -1 none
        std::int32_t work = -1, wheel = -1, home = -1, lair = -1, claim = -1;
    };
    std::vector<Share> of;  // by the creature's place in w.creatures
    std::vector<std::uint16_t> work, home, lair, claim;  // by tile
    const Creature* base = nullptr;
    std::size_t count = 0;

    static Share shareOf(const World& w, const Creature& c) {
        Share s;
        const auto tile = [&](std::int32_t t) { return t >= 0 && std::size_t(t) < w.tiles.size() ? t : -1; };
        s.work = tile(isRoomWork(c.job.kind) ? c.job.tile : -1);
        s.wheel = tile(c.captive.place == Creature::Captivity::Place::Torture ? (c.position.y / kTile) * w.width + c.position.x / kTile : -1);
        if (s.wheel == s.work) s.wheel = -1;
        s.home = tile(c.life.guardDuty ? c.guardHome : -1);
        if (s.home == s.work || s.home == s.wheel) s.home = -1;  // as freeTile counted a guard's place: not twice
        s.lair = tile(c.life.lairTile);
        s.claim = tile(c.job.kind == JobKind::ClaimLair ? c.job.tile : -1);
        return s;
    }
    void add(const Share& s, int by) {
        const auto at = [&](std::vector<std::uint16_t>& v, std::int32_t t) {
            if (t >= 0) v[std::size_t(t)] = std::uint16_t(v[std::size_t(t)] + by);
        };
        at(work, s.work);
        at(work, s.wheel);
        at(home, s.home);
        at(lair, s.lair);
        at(claim, s.claim);
    }
    void build(const World& w) {
        base = w.creatures.data();
        count = w.creatures.size();
        for (std::vector<std::uint16_t>* v : {&work, &home, &lair, &claim}) v->assign(w.tiles.size(), 0);
        of.resize(count);
        for (std::size_t i = 0; i < count; ++i) add(of[i] = shareOf(w, w.creatures[i]), 1);
    }
    bool current(const World& w) const { return base == w.creatures.data() && count == w.creatures.size(); }
    // The creature at `i` may have changed what it holds: counted again.
    void refresh(const World& w, std::size_t i) {
        if (!current(w)) { build(w); return; }
        if (i >= count) return;
        const Share now = shareOf(w, w.creatures[i]);
        add(of[i], -1);
        add(of[i] = now, 1);
    }
    // The asker's own share as counted (none: it is not one of w.creatures - in a hand).
    Share mine(const World& w, const Creature& self) const {
        const std::size_t i = std::size_t(&self - w.creatures.data());
        return &self >= w.creatures.data() && i < count ? of[i] : Share{};
    }
};

// Set while runCreatures goes through the creatures.
inline thread_local PlacesTaken* placesNow = nullptr;

}  // namespace dk2::game
