#pragma once

#include <cstdint>
#include <string>

namespace dk2::game {

struct PlayerMessageRule {
    std::int32_t speech = -1;  // Speech.str, -1 = no unconditional line
    std::uint32_t seconds = 50;
    std::uint8_t icon = 0;     // original icon family; the HUD maps supported families
    std::uint16_t flags = 0;
    std::uint32_t repeatGap = 30;  // native admission cooldown, separate from display lifetime
    // repeatGap kUntilCleared: a state's message (the portal full, nothing to manufacture), said once
    // when it begins and again only after World::clearNotice (the state has ended). NATIVE POLICY.
    static constexpr std::uint32_t kUntilCleared = 0xFFFFFFFFu;

    bool allowsDuplicates() const { return (flags & 0x4000) != 0; }
    bool perSubject() const { return (flags & 0x8000) != 0; }
};

const PlayerMessageRule& defaultPlayerMessage(std::uint8_t id);
bool setPlayerMessageField(PlayerMessageRule& rule, const std::string& key, std::int32_t value);

}  // namespace dk2::game
