#pragma once
// The native game world: all mutable game state, built from original data.
//
// Positions are fixed-point world units, 4096 per tile (the original engine's
// scale; the old native Scene uses the same), z up from the floor plane.
// Entities live in flat arrays per kind and are addressed by EntityId; ids are
// never reused within a World. Systems (movement, jobs, AI, combat...) are
// added as separate files operating on World and must not reach into the
// data readers for anything but definitions.
#include "dk2_game/Clock.h"
#include "dk2_game/DetMath.h"
#include "dk2_game/ComputerKeeper.h"
#include "dk2_data/Definitions.h"
#include "dk2_data/Level.h"
#include "dk2_game/Random.h"
#include "dk2_game/PlayerMessages.h"
#include "dk2_data/Triggers.h"
#include "dk2_data/Variables.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <map>
#include <string>
#include <vector>

namespace dk2::game {

inline constexpr std::int32_t kTile = 4096;

struct Fixed3 { std::int32_t x = 0, y = 0, z = 0; };
// Original squared planar distance in Q12: truncate each term before adding.
inline std::int64_t distanceSquaredQ12(Fixed3 a, Fixed3 b) {
    const std::int64_t dx = std::int64_t(a.x) - b.x, dy = std::int64_t(a.y) - b.y;
    return (dx*dx >> 12) + (dy*dy >> 12);
}
using EntityId = std::uint32_t;
using PlayerId = std::uint8_t;
inline constexpr PlayerId kGoodPlayer = 1;     // heroes
inline constexpr PlayerId kNeutralPlayer = 2;

// Event ids of the original's SFX maps (*SFX.map group type ids), named as
// OpenKeeper's GlobalType reads them (facts).
namespace SoundEvent {
inline constexpr std::uint16_t PickUp = 195, Drop = 196, Slap = 197, StunnedDropped = 199, Attack = 214, MagicAttack = 217, Die = 218,
                               Hit = 219, Flee = 220, Melee = 221, TrapFires = 235, Built = 271, DigHit = 268, SpellHit = 276, Sulk = 222, Fall = 230, DoorOpen = 231, DoorClose = 232,
                               DoorLock = 233, DoorUnlock = 234, SpellIn = 239, RoomCreate = 241, Destroyed = 244, RoomSell = 245, GuiClick = 260, Claim = 266, Claim2 = 267, Repair = 268, Drag = 269,
                               Footstep1 = 788, Footstep2 = 789;
}
inline constexpr PlayerId kFirstKeeper = 3;  // players 1 and 2 are Good and Neutral in every level

struct Tile {
    std::uint8_t terrain = 0;  // Terrain.kwd id
    PlayerId owner = 0;
    std::uint8_t flags = 0;    // original map flags byte
    std::int32_t roomIndex = -1;  // into World::rooms, -1 when not a room tile
    std::int32_t health = 0;      // Terrain startingHealth when the level starts
    std::uint8_t tagged = 0;      // bit p: player p ordered this tile dug
    std::int32_t gold = 0;        // gold stored on a Treasury tile (a Gold tile's worth follows its health)
    std::uint8_t under = 0;       // a bridge: the water or lava it spans (back when it is sold)
    std::uint8_t burn = 0;        // a wooden bridge over lava: its burn level (map element bits 1-4), 9 burns
    bool heartCore = false;       // the inner 3x3 of a 5x5 Dungeon Heart: no one walks or is dropped there (CRoom 0x4DA150)
};


// Something a script did that the presentation shows (speech, objective,
// camera, flashing); the app drains World::script.events.
inline constexpr std::uint16_t kEngineEvent = 0xFFFF;

struct ScriptEvent {
    data::TriggerAction action{};
    std::uint32_t a = 0, b = 0;     // the action's main operands (ids, flags)
    std::uint16_t trigger = 0;      // record id, for tracing; kEngineEvent: raised by the engine, not a script
};

// Running state of the level's scripts (systems/Triggers.cpp).
struct ScriptState {
    // Records switched off: one-shot actions that ran, hero-party trees until
    // their party is created (record enable bits, 0x508600 / 0x519A20).
    std::vector<std::uint8_t> off;
    bool started = false;
    std::array<std::int32_t, 129> flags{};       // u8 flags; 128 is the level score (an int)
    std::array<std::uint64_t, 17> timerStartTurn{};  // turn + 1 once initialised, 0 = not running
    std::int32_t timeLimitSeconds = 0;   // SET_TIME_LIMIT as supplied by the scripts, 0 none
    bool portalsOpen = true;
    bool creatureMoods = true, systemMessages = true, timerSpeech = true;  // world +0x72A1 bits (actions 44, 45, 51)
    std::array<std::uint8_t, 32> partiesCreated{};  // times each hero party was created (world +0x70F0)
    // My Pet Dungeon (the game's play mode 4, set by the app for mpd* levels):
    // the engine adds to the score itself (systems/Triggers.cpp petScore).
    bool petDungeon = false;
    std::int32_t petLand = -1;         // the keeper's tiles last counted (LAND_OWNED is per change)
    std::int32_t heroesKilled = 0;     // the Heroes Killed counter (window 48)
    enum class Outcome : std::uint8_t { None, Won, Lost } outcome = Outcome::None;
    bool reaperVictoryDone = false;
    std::uint8_t playingOn = 0;  // a bit per player who won and chose to play on (Command PlayOn): not won again
    std::vector<ScriptEvent> events;
    // Events since the last script pass, raised where they happen and run
    // against the matching top-level conditions of the owner's tree.
    struct CreatureEvent { EntityId creature = 0; std::uint16_t root = 0; PlayerId owner = 0; std::uint8_t type = 0; };
    struct PlayerEvent { PlayerId player = 0; std::uint8_t type = 0, a = 0, b = 0; };
    std::vector<CreatureEvent> creatureEvents;
    std::vector<PlayerEvent> playerEvents;
    // The creatures the script made objectives (MAKE_OBJECTIVE, 0x49AFFA: six slots), marked over
    // their heads: 1 to be killed, 2 imprisoned, 3 converted.
    struct ObjectiveMark { EntityId creature = 0; std::uint8_t kind = 0; };
    std::vector<ObjectiveMark> objectiveMarks;
    std::uint64_t transitionEndsAt = 0;  // tick, 0 = none running
    // Each camera path's frames (Paths.WAD EnginePath<id>.KCS, 30 a second), from the app: how long
    // FOLLOW_CAMERA_PATH's transition lasts.
    std::map<std::uint32_t, std::uint32_t> cameraPathFrames;
};

enum class Activity : std::uint8_t { Idle, Walking };

struct CreatureMotion {
    Activity activity = Activity::Idle;
    std::vector<std::int32_t> path;   // remaining tiles, y * width + x
    std::uint32_t next = 0;           // index into path
    std::uint64_t idleUntil = 0;      // tick
    // With nothing to do (systems/Wander.cpp): on a wander hop, or playing idle 1 / idle 2 until idleUntil.
    enum : std::uint8_t { Still = 0, Idle1 = 1, Idle2 = 2, Hop = 3, Settle = 4 };  // Settle: idle 1 over and over (state 0xFA)
    std::uint8_t fidget = Still;
    float heading = 0.0f;             // radians, 0 = +x, counter-clockwise in map XY
    EntityId blockedBy = 0;           // an enemy door in the way (systems/Defences.cpp breaks it)
    // The pilot's stuck history (0x4D4760): a bit a turn it made no way; 5 of the last 15 and it
    // plans again and escapes (no furniture push), 2 or fewer and it is out.
    std::uint16_t stuck = 0;
    Fixed3 lastTurnAt;
    bool escaping = false;
    // The pilot's velocity (+0x8C, systems/Movement.cpp), in position units a turn; zeroed where the
    // original resets its pilot (0x4D5B30).
    float velocityX = 0.0f, velocityY = 0.0f;
};

enum class JobKind : std::uint8_t {
    None,
    Dig, Claim, Deposit, ConvertRoom,          // workers
    Reinforce, RepairWall, AttackFloor,
    ClaimLair, Sleep, Eat, Leave,               // creature needs
    Sulk,                                       // an unhappy creature in its lair (job 15)
    AttackRoom, AttackWall,                     // angry creatures (jobs 11, 12; systems/Angry.cpp)
    Steal, Escape,                              // hero thieves: to the loot, then home with it (systems/Heroes.cpp)
    HeroMove,                                   // heroes heading for their objective
    Fight,                                      // fighting job.target (systems/Combat.cpp)
    Flee,                                       // running from job.target
    Disarm,                                     // working on an enemy trap (systems/Defences.cpp)
    Train, Research, Manufacture,               // creature work in a room (systems/Work.cpp)
    Pray, Gamble, Guard,                        // Temple, Casino, Guard Room (systems/Work.cpp)
    Torture,                                    // on its own torture wheel (job 7, a Mistress's pleasure)
    Explore,                                    // walking to unclaimed land (job 24)
    CallToArms,                                 // walking to / standing at the keeper's banner
    CollectGold,                                // workers: picking up a gold object
    FetchCaptive, DeliverCaptive,               // workers: a downed creature to a lair or prison
    FetchBody, DeliverBody,                     // workers: a body to a graveyard
    FetchCrate, DeliverCrate,                   // workers: a workshop crate to its blueprint
    FetchObject, DeliverObject,                 // workers: a loose book or crate to a Library or Workshop (job 8)
    CollectPay,                                 // pay day: to a gold pile in its Treasury or heart (states 187-189)
    Rescue,                                     // a hero to its side's captive in an enemy chamber (state 0x86)
    AttackTrap,                                 // breaking an enemy trap in sight, job.target its id (0x45CB00's fallback)
    Celebrate, Cheer, ReportDanger,              // ambient states and Heart response
    StompChicken, ReaperVictory, TollBell, CryptDance,
    Need,                                       // a mod's own need: at a room for a while, job.object its rule (Needs.h)
};

enum class ReaperVictoryPhase : std::uint16_t { Intro, Roar, Walk, TakeGem };

inline bool isRoomWork(JobKind k) {
    return k == JobKind::Train || k == JobKind::Research || k == JobKind::Manufacture || k == JobKind::Pray ||
           k == JobKind::Gamble || k == JobKind::Guard || k == JobKind::Torture;
}

// Independent anger counters, as the original keeps them (OpenKeeper
// CreatureMood): resolving one complaint leaves the others.
enum class Anger : std::uint8_t { General, NoFood, NoLair, NoWork, NoPay, Other, Count };
inline constexpr std::int32_t kMaxAnger = 65533;

// What a slap adds to all its work for a while (0x199 / 4096 of WorkEnhancement, 0x48B8A0).
inline constexpr std::int32_t kSlapWorkPercent = 10;

// Needs and life of a creature (not of workers, which neither sleep nor are paid).
struct CreatureLife {
    std::int32_t health = 0;        // absolute; valid once healthSet
    bool healthSet = false;         // health was initialised from the definition
    // Sleep (0x477C20, state 0x53): awake its record's time since lastSlept, it owes itself its record's
    // sleep; asleep the debt runs down and lastSlept follows the clock.
    std::uint64_t lastSlept = 0;    // tick; 0 = not looked at yet
    std::uint32_t sleepNeeded = 0;  // ticks of sleep owed; > 0 means tired
    std::uint32_t actionTicksLeft = 0;  // of the current sleep or meal
    std::int32_t lairTile = -1;     // y * width + x of its lair, -1 none
    std::int32_t owedPay = 0;       // wages not taken from the keeper yet
    std::uint8_t payAttempts = 0;   // collections that found no gold since pay day
    // A casino jackpot won (0x4D6AA0): owed by its keeper, taken from a treasury
    // before jackpotUntil (+0x3F2), slapped jackpotSlaps times since (+0x3F6).
    std::int32_t jackpotOwed = 0;
    std::uint64_t jackpotUntil = 0;
    std::uint8_t jackpotSlaps = 0;
    std::uint64_t nextPayTry = 0;
    std::uint64_t lastMealTick = 0; // hunger counts from here (arrival, the last chicken, or the last time a meal was added)
    std::uint8_t mealsNeeded = 0;   // chickens owed: a meal's worth more each of its record's hunger times; hungry at a meal or more
    std::array<std::int32_t, static_cast<std::size_t>(Anger::Count)> anger{};
    std::uint64_t lastMeleeTurn = 0;    // original turn of the last swing, 0 = never
    std::uint64_t unconsciousUntil = 0; // tick; knocked out while now < it
    std::uint64_t downSince = 0;        // tick it was knocked out (the fall plays once from here)
    // Its last slap (LastSlapTick +0x4BB), 0 never: everything it does goes ~10% faster for 25 s after
    // (WorkFasterTimer +0x4D7: 0x199/4096 on WorkEnhancement +0x3B3, 0x48C9B0), and its research by
    // INCREASED_WORK_RATE_*_FROM_SLAPPING within that duration of it (0x4C2DC0).
    std::uint64_t slappedAt = 0;
    bool workingFaster(std::uint64_t now) const { return slappedAt != 0 && now < slappedAt + 25 * std::uint64_t(kTicksPerSecond); }
    std::uint64_t stunnedSince = 0, stunnedUntil = 0;  // stunned (state 0xff) while now < stunnedUntil
    std::int32_t experience = 0;        // towards the next level
    std::uint64_t workUntil = 0;        // tick a work session ends (needs are looked at again)
    bool idleNoWork = false;            // found nothing it wants to do (no-work anger)
    bool justPaid = false;              // took wages: gambles them next if it can (0x472740)
    std::uint64_t arrivedAt = 0;        // tick it came (pay-day cut-off)
    std::uint64_t inHandSince = 0;      // tick its keeper picked it up
    std::uint64_t lastMoodPick = 0;     // tick its unhappy/angry picker last chose a job (5 s apart)
    std::uint8_t moodSeen = 0;          // its mood when last looked at (0 normal, 1 unhappy, 2 angry): CREATURE_ANGRY on the change
    // Needs (Needs.h, systems/Needs.cpp), for each rule of the table: when it was last tried (a need
    // is tried every few turns) and last met (a mod's timed needs count from it).
    std::vector<std::uint64_t> needTry;  // per rule: the tick it was last tried
    std::vector<std::uint64_t> needMet;
    // The job its keeper's hand gave it (state +0x6E, a drop into a room, table 0x6A1E9F): taken up
    // again before its own choice until it first fails; 0 none.
    std::int32_t handJob = 0;
    std::uint64_t droppedAt = 0;        // tick it was set down in a room: no need takes it for 5 s (0x477B40)
    std::uint64_t drunkUntil = 0;       // a drink went to its head (+0x4CE): walks drunk (slot 34) while now < it
    std::uint64_t drankFor = 0;         // the casino job (its start tick) its drink was had for
    // Given away under torture (0x4F2370): shows the ground round it to `shownTo` for its next `shownLooks` looks.
    std::uint8_t shownTo = 0, shownLooks = 0;
    std::uint64_t lastHappyPick = 0;    // tick its happy list last gave it a job (state +0xFD): no roll for 5 s after
    // Guard duty remembered (state +0x68 ReturnToJobId = 6, set by any guard job begun, 0x462919): taken up
    // again after the hand's job, at its room (Creature::guardHome) or another; the hand's pick-up forgets it.
    bool guardDuty = false;
    std::int32_t fallSpeed = 0;         // set down by the hand it falls from 2 tiles up (z), this fast a tick (0x46EAB0)

    void addAnger(Anger reason, std::int32_t delta) {
        std::int32_t& a = anger[static_cast<std::size_t>(reason)];
        a = std::clamp(a + delta, 0, kMaxAnger);
    }
    void clearAnger(Anger reason) { anger[static_cast<std::size_t>(reason)] = 0; }
    std::int32_t maxAnger() const { return *std::max_element(anger.begin(), anger.end()); }
    // 0 normal, 1 unhappy, 2 angry; threshold is the record's percentage.
    int mood(int unhappyPercent) const {
        const std::int32_t m = maxAnger();
        return m < unhappyPercent * 32767 / 100 ? 0 : m <= 32767 ? 1 : 2;
    }
};

struct Job {
    Job() = default;
    Job(JobKind k, std::int32_t t, std::int32_t stand, std::uint64_t next) : kind(k), tile(t), standTile(stand), nextWork(next) {}
    JobKind kind = JobKind::None;
    std::int32_t tile = -1;       // tile worked on (y * width + x)
    std::int32_t standTile = -1;  // tile the worker works from
    std::uint64_t nextWork = 0;   // tick of the next work step
    EntityId target = 0;          // entity the job is about (food), 0 none
    PlayerId heart = 0;           // Fight: the keeper whose Dungeon Heart it attacks (systems/Heart.cpp)
    // Where in its tile it works and what it faces (a training dummy): the
    // walk ends at `spot`, not the tile's centre (the pilot's go-to takes a
    // sub-tile point, 0x471890). Only with `atSpot`.
    bool atSpot = false;
    Fixed3 spot, faces;
    std::uint16_t object = 0;     // the room piece it works at (Objects.kwd id), 0 none
};

struct Creature {
    EntityId id = 0;
    std::uint16_t definition = 0;  // Creatures.kwd id
    PlayerId owner = 0;
    Fixed3 position;
    Fixed3 previous;  // position at the start of the last tick (render interpolation)
    std::uint8_t level = 1;
    std::int32_t healthPercent = 100;
    std::uint16_t goldCarried = 0;
    bool mustHaul = false;  // a dig step was refused: the next gold would not fit
    bool justWorked = false;  // worker local-search flag (+0x99): just dropped from its keeper's hand (state 0xB)
    JobKind lastJob = JobKind::None;  // the job a worker last finished (its follow-up search, 0x463DF0)
    bool hero = false;
    std::uint8_t objective = 0;              // heroes: data::HeroParty objective values
    std::int32_t home = -1;                  // the tile it came in at (where a thief escapes to)
    // A guard's patrol (GuardState.cpp 0x462D00 / 0x463190 / 0x4632A0): when it next walks to one of
    // its Guard Room's posts, and the room tile it guards from.
    std::uint64_t patrolAtTurn = 0;
    std::int32_t guardHome = -1;
    bool toolbox = false;                    // a My Pet Dungeon toolbox hero: any keeper's hand takes it; it comes back
                                             // to its home tile when it dies or turns (+0x3EA 0x100, 0x487CFA)
    bool carriesCrate = false;               // a thief with a stolen workshop crate
    std::int32_t objectiveActionPoint = 0;   // action point id for "go to action point"
    PlayerId objectivePlayer = 0;            // SET_OBJECTIVE's target keeper (0: the nearest)
    CreatureMotion motion;
    Job job;
    CreatureLife life;
    // Spells and shots on the creature (systems/Spells.cpp, systems/Shots.cpp), ticks.
    struct SpellEffects {
        std::uint64_t chickenUntil = 0;   // turned into a chicken: no actions
        std::uint64_t turncoatUntil = 0;  // fights for another keeper meanwhile
        PlayerId turncoatFrom = 0;        // its owner before
        std::uint64_t frozenUntil = 0;    // no actions, takes 160/128 damage
        std::uint64_t armourUntil = 0;    // takes 64/128 damage
        std::uint64_t invulnerableUntil = 0;
        std::uint64_t invisibleUntil = 0; // enemies do not see it
        std::uint64_t speedUntil = 0;     // haste, slow, web
        std::int32_t speedPercent = 100;
        std::uint64_t poisonUntil = 0;
        std::int32_t poisonPerSecond = 0;
    } effects;
    bool chickened(std::uint64_t now) const { return now < effects.chickenUntil; }
    bool possessed = false;              // its keeper controls it (Possession, systems/Spells.cpp)
    struct Steer { std::int16_t forward = 0, side = 0; } steer;
    PlayerId grudge = 0;                 // the keeper an angry creature turns on (systems/Angry.cpp)  // a possessed creature's walk, thousandths of its speed
    std::uint64_t popAt = 0;             // an imp marked to pop for want of mana (0x4c1bc0), 0 none
    std::uint64_t leavesAt = 0;          // a one-shot Reaper's end (+0x4e9), 0 none
    // The Horned Reaper's own states (ReaperState.cpp): arriving until (0xEB-0xED), leaving since (0xF2).
    std::uint64_t arrivingUntil = 0, departingSince = 0;
    std::int8_t battle = -1;               // its World::battles slot (+0x37A), -1 none
    std::uint64_t canLeaveBattleAt = 0;    // (+0x37E): 4 s after it joined
    std::uint64_t drainsFrom = 0;        // a summoned Horny costs mana from this tick on (+0x4c9)
    bool frozen(std::uint64_t now) const { return now < effects.frozenUntil; }
    bool stunned(std::uint64_t now) const { return now < life.stunnedUntil; }
    bool helpless(std::uint64_t now) const { return chickened(now) || frozen(now) || stunned(now) || possessed; }  // can do nothing itself
    std::int32_t speedPercent(std::uint64_t now) const { return now < effects.speedUntil ? effects.speedPercent : 100; }
    bool inCombat() const {  // fighting, fleeing, in the pit or disarming: those systems own it
        return job.kind == JobKind::Fight || job.kind == JobKind::AttackTrap || job.kind == JobKind::Flee ||
               job.kind == JobKind::Disarm || job.kind == JobKind::StompChicken || pitTile >= 0;
    }
    // Fear and spell timing in fights (systems/Combat.cpp, DKII-DX.exe 0x45E4F0).
    struct FightState {
        std::int32_t tempFear = 0;       // threat pushed onto it this turn
        std::int32_t fear = 0;           // last turn's, scaled by distance from its heart
        std::uint8_t overThreat = 0;     // consecutive turns over its fear (flees at 3)
        std::array<std::uint64_t, 3> lastCastTurn{};  // per spell slot, 0 never
        EntityId struckBy = 0;           // the enemy creature that last hit it, and when (tick)
        std::uint64_t struckAt = 0;
        EntityId unreachable = 0;        // an enemy it found no way to, passed over until the tick
        std::uint64_t unreachableUntil = 0;
        // A spell on its way (action 0x10, 0x498870): its slot (-1 none), its target, the turn it goes.
        std::int8_t castSlot = -1;
        EntityId castTarget = 0;
        std::uint64_t castAt = 0;
        // After one that runs (CreatureRetreatingCounter +0x53D, 0x4710F3): turns of it so far. Let go
        // (0x47113F), it passes over all who run until the tick (AvoidRetreatersCounter, 0x489AA3).
        std::uint16_t chasedRunner = 0;
        std::uint64_t avoidRunnersUntil = 0;
    } fight;
    // Defeat (systems/Defeated.cpp).
    EntityId carriedBy = 0;  // a worker carrying it (downed)
    std::int32_t sightTile = -1;  // the tile it last looked around from (systems/Visibility.cpp)
    bool fromPortal = false;      // came through a portal: counts towards the portals' limit (+0x3E6 bit 2)
    // A mercenary (state flags 2 & 0x200, 0x48E0F5): a hero the level marks (Thing byte 31 & 8), a party
    // member so marked, or one that came through a Hero Portal. Only its look: the "unique_" textures.
    bool mercenary = false;
    std::uint16_t triggerId = 0;  // root of its own script (placed creatures, party members)
    PlayerId lastHitBy = 0;       // the player whose creature last hurt it (kill counts)
    std::uint8_t party = 0;       // hero party id + 1, 0 none (+0x417)
    EntityId leader = 0;          // a party follower: its leader (myLeadersId), 0 none
    std::uint8_t positionInParty = 0;  // a follower's number 1..n, the leader's is n (+0x3e1)
    std::uint8_t heroFlags = 0;   // Things GoodCreature flags (+0x46f): 1 will fight, 2 leader, 4 follower, 0x10 return to hero lair
    bool healing = false;         // a hero back at its hero lair until its health is full (state 0x10a)
    bool huntStarted = false;     // a hero on job 18 made its first pick (then it picks at random)
    std::int32_t tunnelGoal = -1; // a hero digger tunnelling towards this tile for its party (0x485B80), -1 none
    bool running = false;  // ALTER_SPEED 1 (0x4887D0): at its RunSpeed until it next fights or is told to walk
    std::int32_t partySpeed = 0;  // a party walks at its slowest member's speed (setMovementSpeed), 0 its own
    bool willFight = true;        // SET_FIGHT_FLAG (creature flag 0x01): false, it starts no fights
    std::int32_t pitTile = -1;    // dropped into a Combat Pit's arena: a fighter there (flag 0x8000, systems/Temple.cpp)
    std::uint8_t pitLevel = 0;  // its level when dropped into the pit: one at the cap stays without fighting
    struct Captivity {
        enum class Place : std::uint8_t { None, Prison, Torture } place = Place::None;
        PlayerId jailer = 0;             // the keeper holding it
        std::uint64_t tortureTicks = 0;  // spent in torture since the last conversion check
        std::uint16_t device = 0;        // in torture: the wheel (8) or electric chair (61) it is on (0x484110)
        float spin = 0;                  // radians a second it turns with a flat wheel
        float roll = 0;                  // radians a second it rolls with a wall wheel, about its facing
        float tilt = 0;                  // radians it is laid back (a flat wheel's 0x600)
        std::uint64_t since = 0;         // tick it was set on its device (the chair's cycle counts from it)
        std::uint16_t trough = 0;        // the coals (62) or water (63) under its wall wheel, 0 none
    } captive;
    std::int32_t lastMineTile = -1; // retained job-2 coordinates (+0x8C/+0x90); ignored after any other job
    bool down(std::uint64_t now) const { return life.health < 1 && now < life.unconsciousUntil; }
};

// Player messages (0x4C4600) the port raises; their wording is native_game's.
namespace PlayerMessage {
// Research (0x4E0F00): something new researched (0x16, subject kind << 8 | id: 1 room, 2 door, 3 trap,
// 4 spell), a spell made stronger (0x17), the libraries full (0x19).
inline constexpr std::uint8_t kResearched = 0x16, kSpellUpgraded = 0x17, kLibraryFull = 0x19;
// A casino jackpot (0x4D6AA0): won (0x49), its winner slapped again (0x4C), unpaid (0x4D), its time missed (0x5B).
inline constexpr std::uint8_t kJackpot = 0x49, kJackpotSlapped = 0x4C, kJackpotUnpaid = 0x4D, kJackpotMissed = 0x5B;
inline constexpr std::uint8_t kPrisonClosed = 0x3E, kPrisonOpened = 0x3F;
// One of the keeper's creatures on an enemy's wheel (0x38, speech 381, every turn at 0x484590).
inline constexpr std::uint8_t kBeingTortured = 0x38;
// The heart under attack (0x01), destroyed (0x02), critical (0x28); an enemy keeper defeated (0x03);
// the dungeon breached (0x0C); a new species (0x0D); the portals full (0x0F); nothing left to
// research (0x18) or manufacture (0x1C); pay day (0x2E); the realm conquered (0x32) or lost (0x33).
inline constexpr std::uint8_t kHeartAttacked = 0x01, kHeartDestroyed = 0x02, kKeeperDefeated = 0x03, kBreached = 0x0C,
                              kNewSpecies = 0x0D, kPortalFull = 0x0F, kNothingToResearch = 0x18, kNothingToManufacture = 0x1C,
                              kHeartCritical = 0x28, kPayDay = 0x2E, kConquered = 0x32, kDefeated = 0x33,
                              kMistressesWantTorture = 0x63;
// A victim talked (0x4F2370): interrogated (0x61), then a rival keeper's information (0x60) or map (0x3B).
// One of the keeper's creatures held in an enemy prison (0x3C), its creatures rebelling (0x13), wages
// it cannot pay (0x37), Horny's slap tip (0x5F) and Summon Horny available (0x5A).
// The port's own: one of the keeper's creatures has joined a battle it had none in (the GUI cue
// 0x42C0D0; subject: the battle's slot).
inline constexpr std::uint8_t kBattleJoined = 0xF0;
// A trap without the mana to fire (0x4C1A30, from the trap at 0x4A8490).
inline constexpr std::uint8_t kTrapsPowerless = 0x35;
inline constexpr std::uint8_t kHeldInPrison = 0x3C, kRebelling = 0x13, kCannotPayWages = 0x37, kHornyTip = 0x5F, kHornyAvailable = 0x5A;
inline constexpr std::uint8_t kInterrogated = 0x61, kKeeperInfoDivulged = 0x60, kMapDivulged = 0x3B;  // the bolt (0x4E3680) [which is which: inferred]
inline constexpr std::uint8_t kNeedRoom = 0x29, kRoomFull = 0x2A, kRoomUnreachable = 0x2B, kCreatureLostToTorture = 0x39,
                              kCreatureConverted = 0x3A, kSkeletonRisen = 0x41, kJailBreak = 0x42, kVampireRisen = 0x48;
}

// What is left of a creature that died with Creatures.kwd flag 0x8000 (a
// CDeadBody, 0x4b7fc0): it rots after DEAD_BODY_DIES_AFTER_SECONDS, counting
// towards a vampire if it rots in a graveyard.
struct Body {
    EntityId id = 0;
    std::uint16_t creature = 0;  // Creatures.kwd id
    std::uint8_t level = 1;
    Fixed3 position;
    std::uint64_t rotsAt = 0;    // tick
    EntityId carriedBy = 0;
};

struct Object;  // below; a player's hand holds some

struct Player {
    PlayerId id = 0;
    std::string name;
    std::int64_t gold = 0;
    std::int64_t goldMined = 0;     // total dug out (PLAYER_GOLD_MINED)
    std::uint16_t triggerId = 0;    // root of the player's script
    std::vector<Creature> hand;  // picked up, last on top; out of the world meanwhile
    std::vector<Object> heldObjects;  // gold and chickens in the hand; dropped before creatures
    EntityId pendingSpecial = 0;      // Kill / Transfer Creature waiting for a creature (systems/Specials.cpp)
    std::int32_t specialsUsed = 0;
    // Library research: points towards the current ResearchOrder entry.
    std::int64_t researchPoints = 0;
    std::int32_t researchTarget = -1;  // index into the order, -1 none
    std::int32_t researchDone = 0;
    std::uint64_t libraryFullSaid = 0;  // tick of the last "library full" (message 0x19)
    bool breached = false;
    std::int32_t workerSearches = 0;  // idle workers' full searches this turn (player +0x7A; 4 at most, 0x463DF0)  // an enemy creature stands on its ground (PLAYER_DUNGEON_BREACHED raised on the change)
    // Mana (systems/Mana.cpp) and keeper spells (systems/Spells.cpp).
    std::int64_t mana = 0;
    struct SpellState {
        std::uint64_t lastCast = 0;  // tick, 0 never
        bool upgraded = false;       // researched twice: bonus shot data
    };
    std::map<std::uint8_t, SpellState> spells;  // by KeeperSpells.kwd id
    std::int32_t callToArmsTile = -1;           // banner tile, -1 none
    std::uint64_t callToArmsPaidUntil = 0;      // the cast cost prepays cost/drain seconds
    // Manufacture (systems/Workshop.cpp): orders in placing order, points
    // towards the first.
    struct ManufactureOrder {
        std::uint8_t kind = 0;     // DefenceKind
        std::uint8_t type = 0;
        std::int32_t required = 0;
    };
    std::vector<ManufactureOrder> manufacture;
    std::int32_t manufactureProgress = 0;
    ComputerKeeper computer;  // on for computer keepers (systems/ComputerKeeper.cpp)
    EntityId possessing = 0;          // the creature it possesses (keeper +0x134), 0 none
    bool reaperUsed = false;          // the one-shot Reaper was cast (keeper +0x76 & 0x1000)
    // Low mana (systems/Mana.cpp, 0x4c10e0): warnings, then imps popping.
    struct LowMana { std::uint8_t warnings = 0; std::uint64_t nextCheck = 0; bool popping = false; } lowMana;
    // Who comes through its portals (systems/Portals.cpp, CPlayer +0xB57):
    // per creature type, ever eligible and the 1/4096 weight multiplier
    // (10.0 for a newly eligible type) and divisor (10.0 for one that left).
    struct Entrance { bool everEligible = false; std::int32_t multiplier = 0, divisor = 0; };
    std::map<std::uint16_t, Entrance> entrances;
    std::vector<std::uint16_t> uniquesCome;  // unique creatures already granted (player +0xFCE + 4 id), once each
    // Its Dungeon Heart (systems/Heart.cpp): the heart object's health
    // (set when the heart is first seen) and the end of its game.
    std::int32_t heartHealth = 0;
    // Sight of Evil (systems/Spells.cpp): a window the eye sees through the
    // fog, growing to `radius` tiles and shrinking back (bridge 0x441510/0x441B00).
    struct SightOfEvil { std::int32_t x = 0, y = 0, radius = 0; std::uint64_t from = 0, until = 0; } sightOfEvil;
    bool heartSet = false;
    enum class Status : std::uint8_t { Playing = 0, BeatenByKeeper = 1, Won = 2, BeatenByHeroes = 3 } status = Status::Playing;
    PlayerId killedBy = 0;
    PlayerId lastHeartAttacker = 0;
    // Counts scripts read (PLAYER_CREATURES_KILLED / KILLS_CREATURES / SLAPS).
    std::int64_t creaturesLost = 0, creaturesKilled = 0, slaps = 0;
    std::int64_t goldSpent = 0;  // on rooms, doors and traps (+0x177, 0x4C33B0): with its gold, its dungeon's value
    // The level's statistics (CPlayer +0x142, 0x507240): hearts destroyed, heroes destroyed (of the kills),
    // rooms taken over and their extra points (tiles x cost / 100), items manufactured, creatures
    // converted, specials found.
    std::int64_t heartsDestroyed = 0, heroesDestroyed = 0, roomsTakenOver = 0, roomExtraPoints = 0, itemsManufactured = 0,
                 creaturesConverted = 0, specialsFound = 0;
    std::uint64_t defeatedAt = 0;  // tick
    // The original manufacture ring's physical slot zero and head. Only the
    // threshold bug reads slot zero; order contents still live in manufacture.
    std::uint16_t manufactureSlotZero = 0;
    std::uint8_t manufactureHead = 0;
    std::uint64_t nextFreeImp = 0;  // tick its heart may next make a free imp (player +0xA2, 0x4BB2A0)
    bool playing() const { return status == Status::Playing; }
};

struct Object {
    EntityId id = 0;
    std::uint16_t definition = 0;  // Objects.kwd id
    PlayerId owner = 0;
    Fixed3 position;
    std::int32_t gold = 0;         // gold piles: their worth (the level's money, Create Gold)
    // Research books (systems/Work.cpp, object +0x14a/+0x14e): what research
    // put on a library shelf - 1 room, 2 door, 3 trap, 4 spell - and its id.
    struct Book { std::uint8_t kind = 0; std::uint8_t id = 0; } book;
    EntityId belongsTo = 0;        // lair beds: the creature that sleeps there
    struct Crate {                 // workshop crates: what they arm
        bool is = false;
        std::uint8_t kind = 0;     // DefenceKind
        std::uint8_t type = 0;     // Doors/Traps.kwd id
    } crate;
    EntityId carriedBy = 0;        // a worker carrying it (a crate, a loose book); it follows them
    // Objects that act (hatchery chickens, Hatchery.cpp): the original's
    // object state ids, where a move goes, a countdown in ticks, and whether a
    // creature has picked it to eat (it stands still, scared).
    // The original's object states: 6 wander, 8 peck, 9 move, 0xa a chicken
    // loose outside its hatchery, 0x20 an egg hatching.
    enum class State : std::uint8_t {
        None = 0, Wander = 6, Peck = 8, Move = 9, Loose = 0xA, Hatch = 0x20, Destructor = 0x26,
        CollapseDelay, CollapseActive, CollapseDone
    };
    State state = State::None;
    Fixed3 target;
    std::int32_t timer = 0;
    bool reserved = false;
    float heading = 0.0f;          // radians, as Motion::heading
    bool possessed = false;        // a chicken its keeper possesses (steered like a creature)
    Creature::Steer steer;
    // A rolling boulder (systems/Shots.cpp, object 0x4A): its way and the
    // damage it has done; it breaks when that reaches its health.
    struct Roll {
        bool on = false;
        float dx = 0, dy = 0;
        std::int32_t dealt = 0;
        std::int8_t leanX = 0, leanY = 0;  // its first way's signs (+0x15B / +0x15A): the side it takes when both are free
    } roll;
};

// Doors and traps (systems/Workshop.cpp, systems/Defences.cpp). A blueprint
// is placed and paid for; it becomes real when a worker brings its crate.
// Health starts at the record's (Doors/Traps.kwd) when it is created.
struct Trap {
    EntityId id = 0;
    std::uint16_t definition = 0;
    PlayerId owner = 0;
    int x = 0, y = 0;
    std::int32_t health = 0;
    bool blueprint = false;
    std::uint64_t rechargedAt = 0;  // tick it may fire again
    bool hidden = false;            // invisible to enemies (record flag 0x20) until it fires or is found
    std::int32_t threat = 0;        // fear it radiates once it has fired (+0x10F, never cleared)
    EntityId disarmer = 0;          // an enemy disarming it (+0x115)
    std::uint64_t disarmedAt = 0;   // tick the disarming ends
    std::uint64_t firedAt = 0;      // tick of its last shot: its firing animation plays from it
    float heading = 0;              // radians: a tracking trap (flag 0x80, a sentry) turns to its target
    EntityId rolledOnBy = 0;        // the boulder that last rolled over it (each boulder strikes it once)
};
struct Door {
    EntityId id = 0;
    std::uint16_t definition = 0;
    PlayerId owner = 0;
    int x = 0, y = 0;
    bool locked = false;            // the owner's creatures stay out too
    bool barricade = false;         // Doors.kwd flag 0x40: no creature passes, its own neither
    bool hidden = false;            // a secret door (flag 0x20) no enemy has found: a wall to them
    std::int32_t health = 0;
    bool blueprint = false;
    std::uint64_t magicRechargedAt = 0;  // a Magic Door's own shot (systems/Defences.cpp)
    bool open = false;              // one of its keeper's creatures in it (+0x10D, CDoor::tick 0x4A606A)
    std::uint64_t openChangedAt = 0;  // tick it last opened or shut: its animation plays from it
};

struct Room {
    std::uint16_t definition = 0;  // Rooms.kwd id
    std::uint8_t terrain = 0;
    PlayerId owner = 0;
    std::vector<std::int32_t> tiles;  // y * width + x
    // Production timer (hatchery chickens); kept across rebuildRooms for the
    // room that keeps the first tile, reset for a new or captured room.
    std::uint64_t nextSpawn = 0;      // 0: not started
    bool spawned = false;             // produced at least once
    std::int32_t captureDamage = 0;   // what enemy imps have worn off the whole room (CRoom +0x35 counts down)
    std::int32_t decomposed = 0;      // graveyards: rotted bodies' worth towards a vampire
    // Portals (systems/Portals.cpp, CRoom +0x49 / +0x4D): the last arrival
    // attempt (0: not yet) and the creatures this portal has brought.
    std::uint64_t portalAttempt = 0;
    // Temples (systems/Temple.cpp, room +0x49..0x5D): the last three
    // offerings, oldest first: {kind 1 creature / 2 object / 3 spell, id, level}.
    struct Offering { std::uint8_t kind = 0, id = 0, level = 0; };
    std::vector<Offering> offerings;
    std::uint32_t portalArrivals = 0;
    // The flame running round the room's outline (CRoom +0x81..+0x89,
    // systems/Economy.cpp runRoomSparks): the tile it is on, which side of
    // it (0 north, 1 east, 2 south, 3 west, clockwise) and how far along.
    struct Spark { std::int32_t tile = -1; std::uint8_t edge = 3; std::int32_t pos = 0; } spark;
    // The room's switch: a prison's bolt (CRoom +0x59: open takes captives, a new
    // prison is open), a casino's lever (+0x4A: false generous, true rigged).
    bool open = true;
    bool rigged = false;
    std::int32_t takings = 0;  // a rigged casino's gold taken from its gamblers, piled by its lever every 4 s
    std::uint64_t discoUntil = 0, nextFirework = 0;  // a casino's jackpot party (+0x41 / +0x45, 0x4D6270)
    // A prison's door (+0x5D): opened for its keeper's imps, shut 2 s after the last (0x4E2940, 0x4E2AC0).
    std::uint64_t doorOpenedAt = 0, doorClosedAt = 0, doorImpAt = 0;
    bool doorOpen() const { return doorOpenedAt > doorClosedAt; }
};

class World {
public:
    // Builds the initial state of `level`. Every referenced definition must
    // exist; error names the first that does not.
    static bool fromLevel(const data::GameDefinitions& defs, const data::LevelData& level, World& out,
                          std::string& error);

    int width = 0, height = 0;
    std::vector<Tile> tiles;
    std::vector<Player> players;
    std::vector<Creature> creatures;
    std::vector<Object> objects;
    std::vector<Body> bodies;
    // Effects.kwd effects the simulation set off this tick (the original's
    // createEffect 0x509580 calls); the presentation drains and plays them.
    // Not part of the game state: never read back by the systems.
    struct VisualEffect { std::uint16_t effect = 0; Fixed3 at; PlayerId owner = 0; };
    std::vector<VisualEffect> effects;
    void addEffect(std::uint16_t effect, Fixed3 at, PlayerId owner) {
        if (effect != 0 && effects.size() < 512) effects.push_back({effect, at, owner});
    }
    // Sounds the simulation set off this tick, as the original names them: a
    // record's sound category (its bank and id: Creatures.kwd 0xF56, ...) and
    // an event of its SFX map (SoundEvent below), at a place (0: everywhere).
    // Presentation only, like effects: drained and played by native_game.
    struct SoundCue { data::DefinitionKind bank = data::DefinitionKind::Count; std::uint16_t id = 0, event = 0; Fixed3 at; bool everywhere = false; };
    std::vector<SoundCue> sounds;
    void addSound(data::DefinitionKind bank, std::uint16_t id, std::uint16_t event, Fixed3 at, bool everywhere = false) {
        if (id != 0 && event != 0 && sounds.size() < 256) sounds.push_back({bank, id, event, at, everywhere});
    }
    // What a keeper is told (the original's player messages, 0x4C4600): a
    // message id and what it is about (a room's Rooms.kwd id). Presentation
    // only: drained and worded by native_game. One of a kind every 30 s.
    struct Notice { PlayerId to = 0; std::uint8_t message = 0; std::uint16_t subject = 0; std::int32_t tile = -1; };  // tile: where it is, -1 nowhere
    std::vector<Notice> notices;
    std::map<std::uint32_t, std::uint64_t> noticeAt;  // (to, message, subject) -> the tick it was last raised
    const PlayerMessageRule& messageRule(std::uint8_t message) const;
    void addNotice(PlayerId to, std::uint8_t message, std::uint16_t subject = 0, std::int32_t tile = -1);
    // A state's message may be said again (PlayerMessageRule::kUntilCleared): its state has ended.
    void clearNotice(PlayerId to, std::uint8_t message, std::uint16_t subject = 0);
    std::vector<Trap> traps;
    std::vector<Door> doors;
    std::vector<Room> rooms;
    std::vector<data::ActionPoint> actionPoints;
    std::vector<data::HeroParty> heroParties;  // templates for CREATE_HERO_PARTY
    std::vector<data::VariableRecord> variables;  // the level's own (balance overrides)
    std::uint64_t tick = 0;
    Random rng;  // every random game decision draws from here
    // Creatures still to arrive through portals, per player (from the level's
    // creature pool variables; counts go down as they arrive).
    std::vector<data::CreaturePoolEntry> creaturePool;
    std::uint64_t nextPayDay = 0;  // tick; 0 = not scheduled yet
    // Level script: the records (static) and their running state.
    data::TriggerScript scriptData;
    std::uint16_t levelTrigger = 0;
    ScriptState script;
    // What players may build or recruit; starts as the level's variables, scripts change it.
    std::vector<data::AvailabilityEntry> availability;
    // A skirmish's factions (GameOverrides::Faction): what a keeper's side never has, whatever the
    // availability says (rooms, spells, traps, doors), and the keepers whose portal brings any
    // creature of their pool - heroes too.
    std::vector<data::AvailabilityEntry> forbidden;
    std::vector<PlayerId> anyByPortal;
    // Whether a keeper may have this room, spell, trap or door now: not barred by its faction, and
    // available (`everything`: Balance::everythingAvailable - a skirmish, a sandbox).
    bool usable(data::AvailabilityKind kind, PlayerId player, std::uint32_t id, bool everything) const {
        for (const data::AvailabilityEntry& e : forbidden)
            if (e.kind == kind && e.player == player && e.id == id) return false;
        return everything || data::availabilityOf(availability, kind, player, id) == data::AvailabilityValue::Available;
    }
    // Fog of war (systems/Visibility.cpp): per tile, a bit per player
    // (1 << id) for explored and perceived; sticky. The original keeps them
    // for the local player only (MyMapElement +9 & 0x20, +0xB & 0x40).
    bool fogOfWar = true;
    std::vector<std::uint8_t> explored, perceived;
    // What keepers learnt of each other under torture (PlayerManager +0x14, 0x4C2B60): bit i of
    // knows[knower][about] is information i (3 dungeon value ... 10 happiness); its own always.
    std::array<std::array<std::uint16_t, 8>, 8> knows{};
    // My Pet Dungeon's Hero Level Selector (object 130, +0x14A): toolbox heroes in the Hero Lair
    // are level (v % 10) + 1.
    std::int32_t toolboxLevel = 0;
    bool fogSeeded = false;
    bool exploredBy(std::int32_t tile, PlayerId p) const {
        return !fogOfWar || !fogSeeded || (static_cast<std::size_t>(tile) < explored.size() && (explored[tile] >> p & 1u));
    }
    // Area spells running in the world (systems/Spells.cpp).
    struct Tremor { std::int32_t x = 0, y = 0, radius = 0; std::uint64_t untilTurn = 0; };  // world +0x9bb0, 8 slots
    struct Inferno { Fixed3 at; std::int64_t radius = 0; std::int32_t damage = 0; std::uint64_t untilTurn = 0; PlayerId caster = 0; };
    std::vector<Tremor> tremors;
    std::vector<Inferno> infernos;
    // The battles (world +0x9C50, 8 slots; 0x504F00): who fights there, their centre, its age in turns.
    struct Battle { std::vector<EntityId> members; Fixed3 centre; std::uint32_t age = 0; };
    std::array<Battle, 8> battles;
    // Creature shots in flight (systems/Shots.cpp, 0x4ab180).
    struct Shot {
        std::uint8_t shot = 0;               // Shots.kwd id
        std::int32_t data1 = 0, data2 = 0;
        PlayerId owner = 0;
        EntityId caster = 0;
        EntityId target = 0;                 // a guided shot turns after it
        Fixed3 at;                           // z above the floor
        std::int32_t dx = 0, dy = 0;         // per tick
        std::int32_t dz = 0;                 // per tick, up positive: aimed at the target's middle, falling with mass
        std::int32_t rebound = 0;            // its last bounce's speed up (+0x16F): 0 none yet, -1 done bouncing
        std::int32_t ticksLeft = 0;          // its range: on reaching it, it ends as at its end of life
        std::int32_t turnsLeft = 0;          // its life (Shots.kwd 0xBC turns, flag 4); area shots strike each turn
        std::uint32_t age = 0;               // ticks
    };
    std::vector<Shot> shots;
    // Alliances between players (variables, then SET_ALLIANCE, +0x1AE).
    std::vector<std::pair<PlayerId, PlayerId>> alliances;
    // Multiplayer and skirmish rules (no level script decides the game): the
    // last keeper standing wins (0x4BE630).
    bool skirmish = false;
    PlayerId localKeeper = 0;  // single-player presentation rules; 0 for simulations without a local seat

    EntityId newId() { return nextId_++; }

    bool inside(int x, int y) const { return x >= 0 && y >= 0 && x < width && y < height; }
    Tile& tile(int x, int y) { return tiles[static_cast<std::size_t>(y) * width + x]; }
    const Tile& tile(int x, int y) const { return tiles[static_cast<std::size_t>(y) * width + x]; }
    Player* player(PlayerId id);
    const Player* player(PlayerId id) const { return const_cast<World*>(this)->player(id); }
    const Creature* reaperVictory() const {
        if (localKeeper < kFirstKeeper || skirmish || script.petDungeon || script.reaperVictoryDone) return nullptr;
        const Player* p = player(localKeeper);
        if (script.outcome != ScriptState::Outcome::Won && (!p || p->status != Player::Status::Won)) return nullptr;
        for (const Creature& c : creatures)
            if (c.owner == localKeeper && c.job.kind == JobKind::ReaperVictory) return &c;
        return nullptr;
    }
    bool localHeartLost(PlayerId owner) const {
        if (skirmish || owner < kFirstKeeper || owner != localKeeper) return false;
        const Player* p = player(owner);
        return p && p->heartSet && p->heartHealth <= 0 &&
               (p->status == Player::Status::BeatenByKeeper || p->status == Player::Status::BeatenByHeroes);
    }
    // Recomputes rooms (4-connected regions of one room terrain and owner)
    // after tiles changed terrain or owner; room indices change.
    void rebuildRooms(const data::GameDefinitions& defs);

    static Fixed3 tileCenter(int x, int y) { return {x * kTile + kTile / 2, y * kTile + kTile / 2, 0}; }

    // A new creature at the centre of tile (x, y); heroes when owned by the good player.
    Creature& spawnCreature(std::uint16_t definition, PlayerId owner, int level, int x, int y) {
        Creature c;
        c.id = newId();
        c.definition = definition;
        c.owner = owner;
        c.hero = owner == kGoodPlayer;
        c.level = static_cast<std::uint8_t>(std::clamp(level, 1, 10));
        c.position = tileCenter(x, y);
        c.previous = c.position;
        c.life.lastMealTick = tick;
        c.life.arrivedAt = tick;
        c.home = y * width + x;
        return creatures.emplace_back(c);
    }

private:
    friend struct WorldSnapshot;
    friend class Simulation;
    std::map<std::uint8_t, PlayerMessageRule> messageOverrides_;  // immutable setup; reconstructed when loading
    EntityId nextId_ = 1;
};

// The same keeper, or two in alliance (isAlly 0x4BF3D0).
inline bool allied(const World& w, PlayerId a, PlayerId b) {
    if (a == b) return true;
    for (const auto& [x, y] : w.alliances)
        if ((x == a && y == b) || (x == b && y == a)) return true;
    return false;
}

}  // namespace dk2::game
