#pragma once
// Level scripts: <Level>Triggers.kld records (tag 213 condition, 214 action),
// 16 bytes each: 8 bytes of data, u16 id, u16 next sibling, u16 first child,
// u8 type, u8 repeat count (255 = always). Siblings mix conditions and
// actions; conditions own children. Roots: the level info (u16 at 0x1180),
// each player (Players.kld +0xa6) and things (action points +20).
// Layout and type names as OpenKeeper's KwdFile/TriggerGeneric/TriggerAction
// read them.
#include "dk2_data/Kwd.h"

#include <cstdint>
#include <unordered_map>
#include <vector>

namespace dk2::data {

// Condition and action ids as DKII-DX.exe's evaluators and dispatchers read
// them (systems/Triggers.cpp has each one's layout and meaning).
enum class TriggerCondition : std::uint8_t {
    Flag = 1, Timer = 2,
    // Creature events (raised on the creature, 0x49AA30).
    CreatureCreated = 3, CreatureKilled = 4, CreatureSlapped = 5, CreatureAttacked = 6, CreatureImprisoned = 7,
    CreatureTortured = 8, CreatureConverted = 9, CreatureClaimed = 10, CreatureAngry = 11, CreatureAfraid = 12,
    CreatureSteals = 13, CreatureLeaves = 14, CreatureStunned = 15, CreatureDying = 16,
    PlayerCreatures = 19, PlayerHappyCreatures = 20, PlayerAngryCreatures = 21, PlayerCreaturesKilled = 22,
    PlayerKillsCreatures = 23, PlayerRoomSlabs = 24, PlayerRooms = 25, PlayerRoomSize = 26, PlayerDoors = 27,
    PlayerTraps = 28, PlayerKeeperSpell = 29, PlayerGold = 30, PlayerGoldMined = 31, PlayerMana = 32,
    PlayerDestroys = 33, LevelTime = 34, LevelCreatures = 35, CreatureHealth = 36, CreatureGoldHeld = 37,
    ApCongregateIn = 39, ApClaimPartOf = 40, ApClaimAllOf = 41, ApSlabTypes = 42,
    PartyCreated = 43, PartyMembersKilled = 44, PartyMembersCaptured = 45, LevelPayDay = 46, PlayerKilled = 47,
    CreatureExperienceLevel = 49, PlayerCreaturesAtLevel = 52, GuiButtonPressed = 53, CreatureHungerSated = 54,
    PlayerDungeonBreached = 56, PlayerEnemyBreached = 57,
    PlayerCreaturePickedUp = 58, PlayerCreatureDropped = 59, PlayerCreatureSlapped = 60, PlayerCreatureSacked = 61,
    ApTagPartOf = 62, CreatureSacked = 63, PartyMembersIncapacitated = 64, CreaturePickedUp = 65,
    LevelPlayed = 67, PlayerRoomFurniture = 68, ApTagAllOf = 69, ApPossessedCreatureEnters = 70, PlayerSlaps = 71,
    GuiTransitionEnds = 72, PlayerCreaturesGrouped = 73, PlayerCreaturesDying = 74,
};

enum class TriggerAction : std::uint8_t {
    CreateCreature = 1, CreatePortalGem = 2, SendToActionPoint = 3, DisplayObjective = 4, Information = 5, Make = 6,
    Flag = 7, InitializeTimer = 8, FlashButton = 9, WinGame = 10, LoseGame = 11, WinSubObjective = 12,
    LoseSubObjective = 13, CreateHeroParty = 14, SetObjective = 15, FlashActionPoint = 16, RevealActionPoint = 17,
    SetAlliance = 18, AttachPortalGem = 20, ForceFirstPerson = 21, AlterTerrainType = 22, SetTimeLimit = 23,
    PlaySpeech = 24, DisplayTextString = 25, ZoomToActionPoint = 26, RotateAroundActionPoint = 27,
    GenerateCreature = 28, ShowHealthFlower = 30, FollowCameraPath = 31, CollapseHeroGate = 32, AlterSpeed = 33,
    SetMusicLevel = 34, RemoveFromMap = 35, SetFightFlag = 36, SetPortalStatus = 37, SetWidescreen = 38,
    MakeObjective = 42, ZoomTo = 43, SetCreatureMoods = 44, SetSystemMessages = 45, DisplaySlabOwner = 46,
    DisplayNextRoomType = 47, ChangeRoomOwner = 49, SetSlapsLimit = 50, SetTimerSpeech = 51,
};

enum class Comparison : std::uint8_t { None = 0, Less = 1, LessOrEqual = 2, Equal = 3, Greater = 4, GreaterOrEqual = 5, NotEqual = 6 };

struct TriggerRecord {
    bool action = false;
    std::uint16_t id = 0, next = 0, child = 0;
    std::uint8_t type = 0, repeat = 0;
    std::uint8_t d[8] = {};
    std::uint32_t value() const { return le32(d + 4); }
    std::uint16_t u16at(int o) const { return le16(d + o); }
};

class TriggerScript {
public:
    void parse(const std::vector<KwdRecord>& records);  // tags 213/214; others ignored
    const TriggerRecord* find(std::uint16_t id) const {
        const auto it = byId_.find(id);
        return it == byId_.end() ? nullptr : &it->second;
    }
    std::size_t size() const { return byId_.size(); }

private:
    std::unordered_map<std::uint16_t, TriggerRecord> byId_;
};

}  // namespace dk2::data
