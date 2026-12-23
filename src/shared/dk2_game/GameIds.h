#pragma once

#include <cstdint>

namespace dk2::game {

// A definition may be absent in a level bank; do not match the placeholder ID.
inline constexpr std::uint16_t kNoDefinition = 0;
constexpr bool isDefinition(std::uint16_t actual, std::uint16_t resolved) {
    return resolved != kNoDefinition && actual == resolved;
}

namespace creature_flag {
// Creatures.kwd +0xEFC: Reaper behaviour, damage/freeze immunity and movement
// priority use the same flag, not the creature's name or numeric ID.
inline constexpr std::uint32_t kHornedReaper = 0x4000u;
// A unique creature (records 32..44, 0x4879B5): never a kind of its own on the panel or in a portal's
// choice; its kind is the record's byte kBaseKind; drawn with the "unique_" textures.
inline constexpr std::uint32_t kUnique = 0x08000000u;
inline constexpr std::size_t kFlagsAt = 0xEFC, kBaseKind = 0xD3B;
}

struct GameplayIds {
    std::uint16_t gold = 0, egg = 0, heroLevelSelector = 0, heartObject = 0, graveyardCrypt = 0;
    std::uint16_t rat = 0, bat = 0, piranha = 0;
    std::uint16_t cryptRoom = 0, cryptDancer = 0;
    std::uint16_t destructor = 0, heartObstacle = 0;
    std::uint16_t portalGem = 0;
    std::uint16_t stoneKnight = 0, darkAngel = 0, woodenBridge = 0;
    std::uint16_t guardPostTrap = 0, spareDoorTrap = 0, jackInTheBoxTrap = 0;
};

}  // namespace dk2::game
