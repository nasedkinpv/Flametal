#pragma once
// Unique creatures (Creatures.kwd 32..44) come to a keeper whose rooms form
// a pattern (0x4DCF50, table at 0x6A1998, read from DKII-DX.exe): a key room
// of an exact type and tile count, and from its top-left a w x h grid of room
// types. Mods add patterns of their own (game.toml [unique_creatures.*]).
#include <cstdint>
#include <vector>

namespace dk2::game {

struct UniquePattern {
    std::uint16_t creature = 0;            // Creatures.kwd id
    std::uint16_t keyRoom = 0;             // Rooms.kwd id
    std::uint32_t keyTiles = 0;            // the key room's exact size
    std::vector<std::vector<std::uint8_t>> grid;  // rows of Rooms.kwd ids, from the key room's top-left
};

// The original's table, in its order (the first that matches comes first).
inline std::vector<UniquePattern> originalUniquePatterns() {
    using Row = std::vector<std::uint8_t>;
    const auto corners = [](std::uint8_t corner, std::uint8_t fill) {  // 5x5 of `fill` with `corner` corners
        Row edge{corner, fill, fill, fill, corner}, mid(5, fill);
        return std::vector<Row>{edge, mid, mid, mid, edge};
    };
    const auto ring = [](int size, std::uint8_t outer, std::uint8_t inner) {  // a square ring round a filled core
        std::vector<Row> g(std::size_t(size), Row(std::size_t(size), inner));
        for (int i = 0; i < size; ++i) g[0][i] = g[size - 1][i] = g[i][0] = g[i][size - 1] = outer;
        return g;
    };
    return {
        {32, 2, 1, {{2, 4, 2}, {4, 4, 4}, {2, 4, 2}}},                     // Firefly: lair corners, hatchery cross
        {33, 4, 1, {{4, 2, 4}, {2, 2, 2}, {4, 2, 4}}},                     // Goblin: hatchery corners, lair cross
        {34, 2, 1, corners(2, 6)},                                         // Warlock: library, lair corners
        {35, 2, 1, corners(2, 10)},                                        // Troll: workshop, lair corners
        {36, 7, 16, ring(5, 7, 9)},                                        // Dark Elf: training round a guard room
        {37, 1, 1, corners(1, 11)},                                        // Skeleton: prison, treasury corners
        {38, 12, 16, ring(5, 12, 11)},                                     // Mistress: torture round a prison
        {39, 2, 1, corners(2, 7)},                                         // Salamander: training, lair corners
        {40, 1, 1, corners(1, 15)},                                        // Rogue: casino, treasury corners
        {41, 10, 24, ring(7, 10, 4)},                                      // Bile Demon: workshop round a hatchery
        {42, 6, 32, {{6, 6, 6, 6, 6, 6, 6}, {6, 6, 6, 14, 14, 14, 6}, {6, 6, 6, 14, 14, 14, 6}, {6, 14, 14, 14, 14, 14, 6},
                     {6, 14, 14, 14, 6, 6, 6}, {6, 14, 14, 14, 6, 6, 6}, {6, 6, 6, 6, 6, 6, 6}}},  // Vampire: library, graveyard S
        {43, 7, 24, ring(7, 7, 16)},                                       // Black Knight: training round a combat pit
        {44, 1, 7, {{1, 2, 2, 2, 2, 2, 7}, {1, 13, 13, 13, 13, 13, 7}, {1, 13, 13, 13, 13, 13, 7}, {1, 13, 13, 13, 13, 13, 7},
                    {1, 13, 13, 13, 13, 13, 7}, {1, 13, 13, 13, 13, 13, 7}, {1, 12, 12, 12, 12, 12, 7}}},  // Dark Angel
    };
}

}  // namespace dk2::game
