#include "GameSession.h"

namespace native_game {

void GameSession::directMusic() {
    const auto& world = world_;
    auto& sounds = host_.sounds;
    // The level's music (info +0x63B7: 3 Track 3, else Track 1) and, each turn, its level (0x5674F0):
    // 0x103 / 0x102 / 0x101 as the threat of enemy creatures fighting passes MUSIC_LEVEL_FOUR / THREE /
    // TWO_THREAT_THRESHOLD (the battles 0x505310), 0x103 while a Horny walks (0x488A21), none once the
    // level is lost (0x4D9EE0); as intensity 80 / 60 / 40, calm 20, none 0.
    // The threat: each battle's (World::battles) members still fighting, not the keeper's; the
    // greatest counts. NATIVE POLICY: calm from the start (the original waits for a fight or an AI's
    // first move).
    sounds.playMusic(level_.info.size() > 0x63B7 && level_.info[0x63B7] == 3 ? 345 : 343);
    if (dk2::game::beginsTurn(world.tick)) {
        const dk2::game::Simulation& sim = *simulation_;
        std::int64_t threat = 0;
        bool reaper = false;
        std::unordered_map<dk2::game::EntityId, const dk2::game::Creature*> byId;
        for (const dk2::game::Creature& c : world.creatures) {
            byId[c.id] = &c;
            if (c.life.health > 0) reaper |= (sim.stats(c.definition, c.level).flags & dk2::game::creature_flag::kHornedReaper) != 0;
        }
        for (const dk2::game::World::Battle& b : world.battles) {
            std::int64_t sum = 0;
            for (const dk2::game::EntityId id : b.members)
                if (const auto it = byId.find(id); it != byId.end() && it->second->owner != keeper_ && it->second->inCombat())
                    sum += sim.stats(it->second->definition, it->second->level).threat;
            threat = std::max(threat, sum);
        }
        const auto& v = sim.balance().variables;
        namespace Mi = dk2::data;
        int intensity = threat >= v.misc(Mi::Misc::MUSIC_LEVEL_FOUR_THREAT_THRESHOLD, 1500) || reaper ? 80
                      : threat >= v.misc(Mi::Misc::MUSIC_LEVEL_THREE_THREAT_THRESHOLD, 500) ? 60
                      : threat >= v.misc(Mi::Misc::MUSIC_LEVEL_TWO_THREAT_THRESHOLD, 100) ? 40 : 20;
        if (outcome() == Hud::Input::Outcome::Lost) intensity = 0;
        sounds.musicIntensity(intensity);
    }
}

}  // namespace native_game
