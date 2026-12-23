#include "GameSession.h"

namespace native_game {

void GameSession::adviseCountdown() {
    const auto& world = world_;
    auto& sounds = host_.sounds;
    // The time limit's countdown (SET_TIMER_SPEECH, 0x4B9740): Speech 0-7 at 30, 20, 10, 5, 4, 3, 2 and
    // 1 minutes left, 8-17 at ten to one seconds; straight to the advisor, no subtitle.
    if (const std::int32_t left = world.script.timeLimitSeconds; world.script.timerSpeech && left != lastTimeLeft_) {
        static constexpr std::int32_t kAt[8] = {1800, 1200, 600, 300, 240, 180, 120, 60};
        for (int k = 0; k < 8; ++k) if (left == kAt[k]) sounds.advisor(std::uint32_t(k));
        if (left >= 1 && left <= 10) sounds.advisor(std::uint32_t(18 - left));
        lastTimeLeft_ = left;
    }
}

void GameSession::adviseNotices(double seconds) {
    auto& world = world_;
    auto& sounds = host_.sounds;
    // The keeper's messages (World::Notice): the Mentor speaks the original's line for the message
    // (0x4C4600's table at 0x6A0B00: message -> Speech.str line, its sample event + 1 in
    // speech_mentor); the text is ours where it says more (a room, a spell, an amount), else that line.
    for (const dk2::game::World::Notice& n : world.notices) {
        if (n.to != keeper_) continue;
        const dk2::data::Definition* room = n.subject && n.subject < 256 ? defs_.rooms().find(n.subject) : nullptr;
        const std::string what = room ? room->name : std::string("room");
        namespace M = dk2::game::PlayerMessage;
        // A research subject: kind << 8 | id (1 room, 2 door, 3 trap, 4 spell).
        const auto researched = [&] {
            using K = dk2::data::DefinitionKind;
            const unsigned kind = n.subject >> 8, id = n.subject & 0xFFu;
            const K bank = kind == 1 ? K::Rooms : kind == 2 ? K::Doors : kind == 3 ? K::Traps : K::KeeperSpells;
            const dk2::data::Definition* d = defs_.bank(bank).find(std::uint16_t(id));
            return d ? d->name : std::string("something new");
        };
        const std::string text = n.message == M::kResearched ? "Research complete: " + researched()
                               : n.message == M::kSpellUpgraded ? researched() + " is stronger now"
                               : n.message == M::kLibraryFull ? "Your Libraries are full: research waits for room"
                               : n.message == M::kInterrogated ? "You have interrogated an enemy creature in the Torture Chamber"
                               : n.message == M::kKeeperInfoDivulged ? "The victim has divulged a rival Keeper's information"
                               : n.message == M::kMapDivulged ? "The victim has divulged map information"
                               : n.message == M::kBeingTortured ? "One of your creatures is being tortured"
                               : n.message == M::kJackpot ? "Jackpot! One of your creatures has won " + std::to_string(n.subject) + " gold"
                               : n.message == M::kJackpotSlapped ? "Your creatures have noticed your evil actions"
                               : n.message == M::kJackpotUnpaid ? "A creature has been unable to pick up its jackpot winnings"
                               : n.message == M::kJackpotMissed ? "Your creatures are angry: a jackpot went unpaid"
                               : n.message == M::kPrisonOpened ? "Your Prison is open: your Imps will bring captives"
                               : n.message == M::kPrisonClosed ? "Your Prison is closed: your Imps will take no captives"
                               : n.message == M::kNeedRoom ? "You need a " + what
                               : n.message == M::kRoomFull ? "Your " + what + " is full"
                               : n.message == M::kRoomUnreachable ? "Your " + what + " cannot be reached"
                               : n.message == M::kCreatureLostToTorture ? "A creature of yours has been turned"
                               : n.message == M::kCreatureConverted ? "A creature has joined you under torture"
                               : n.message == M::kSkeletonRisen ? "A prisoner has risen as a Skeleton"
                               : n.message == M::kJailBreak ? "Your prisoners have broken out!"
                               : n.message == M::kVampireRisen ? "A Vampire has risen in your Graveyard"
                               : n.message == M::kTrapsPowerless ? "Your traps need more mana to fire"
                                                               : std::string();
        const auto& rule = world.messageRule(n.message);
        if (rule.speech >= 0) sounds.advisor(std::uint32_t(rule.speech));
        const std::string shown = !text.empty() ? text : rule.speech >= 0 ? hud_.speechText(std::uint32_t(rule.speech)) : std::string();
        if (n.message == M::kBattleJoined) hud_.beginBattleCue(seconds);
        else hud_.message(n, rule, shown, world.tick);
    }
    world.notices.clear();
}

}  // namespace native_game
