#include "GameSession.h"

namespace native_game {
namespace {

// The Speech.str line of a message whose rule names none, -1 for none: one a room, else one of the message's.
int ownLine(std::uint8_t message, const std::string& room) {
    namespace M = dk2::game::PlayerMessage;
    if (message == M::kSpellUpgraded) return 393;
    if (message == M::kTrapsPowerless) return 453;
    struct Lines { const char* room; int need, full, unreachable; };
    static constexpr Lines kLines[] = {
        {"Treasury", 1306, 213, 1312},    {"Lair", 336, 214, 334},         {"Hatchery", 341, 215, 339},   {"Training Room", 1508, 216, 1315},
        {"Combat Pit", 1509, 217, 1316},  {"Temple", 1510, 218, 1317},     {"Workshop", 1506, 219, 1318}, {"Casino", 1507, 220, 1319},
        {"Graveyard", 1309, 221, 1320},   {"Torture Chamber", 1310, 223, 1324}, {"Prison", 1311, 224, 390}, {"Library", 1505, 225, 1326},
        {"Guard Room", 1511, 226, -1}};
    for (const Lines& l : kLines)
        if (room == l.room) return message == M::kNeedRoom ? l.need : message == M::kRoomFull ? l.full : message == M::kRoomUnreachable ? l.unreachable : -1;
    return -1;
}

}  // namespace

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
    // speech_mentor); the text is that line, or the one Speech.str has for the room (ownLine).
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
        // The game's own words: the line spoken, or for a room its own line; what they leave out after them.
        const auto& rule = world.messageRule(n.message);
        const int line = rule.speech >= 0 ? rule.speech : ownLine(n.message, room ? room->name : std::string());
        std::string shown = line >= 0 ? hud_.speechText(std::uint32_t(line)) : std::string();
        if (n.message == M::kResearched) {  // the line speaks of a spell: for a room, a door or a trap it would be wrong
            if ((n.subject >> 8) == 4 && !shown.empty()) shown += ": " + researched();
            else shown = "Research complete: " + researched();
        } else if (n.message == M::kSpellUpgraded) {
            shown = shown.empty() ? researched() + " is stronger now" : shown + ": " + researched();
        } else if (n.message == M::kJackpot && !shown.empty()) {
            shown += " " + std::to_string(n.subject) + " gold";
        } else if (shown.empty()) {  // no line of the game's (a mod's room)
            shown = n.message == M::kNeedRoom ? "You need a " + what : n.message == M::kRoomFull ? "Your " + what + " is full"
                  : n.message == M::kRoomUnreachable ? "Your " + what + " cannot be reached" : std::string();
        }
        if (rule.speech >= 0) sounds.advisor(std::uint32_t(rule.speech));
        if (n.message == M::kBattleJoined) hud_.beginBattleCue(seconds);
        else hud_.message(n, rule, shown, world.tick);
    }
    world.notices.clear();
}

}  // namespace native_game
