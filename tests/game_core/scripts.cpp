#include "Checks.h"

namespace core_check {

int checkLevelOneScript(Context& ctx) {
    [[maybe_unused]] auto& maps = ctx.maps;
    [[maybe_unused]] auto& defs = ctx.defs;
    [[maybe_unused]] auto& error = ctx.error;
    // Level1's script (Triggers.kld, roots in the level info and players):
    // the start speech plays, and once the portal is claimed the script
    // generates a Goblin through it (GENERATE_CREATURE) before any Lair exists.
    {
        data::LevelData level;
        game::World w;
        CHECK(level.load(maps, "Level1", error) && game::World::fromLevel(defs, level, w, error));
        CHECK(level.triggerId == 89 && level.ticksPerSecond == 4 && w.player(3)->triggerId == 1);
        game::Simulation sim(defs, w, 5);
        for (int x = 18; x <= 20; ++x) sim.submit({game::Command::Kind::TagDig, 3, x, 28});
        bool speech = false, generated = false;
        std::uint64_t goblinAt = 0;
        for (int i = 0; i < 60 * game::kTicksPerSecond && !goblinAt; ++i) {
            sim.tick();
            for (const game::ScriptEvent& e : w.script.events) {
                speech |= e.action == data::TriggerAction::PlaySpeech;
                generated |= e.action == data::TriggerAction::GenerateCreature && e.b == 1;
            }
            w.script.events.clear();
            for (const game::Creature& c : w.creatures) if (c.owner == 3 && c.definition == 7) goblinAt = w.tick;
        }
        CHECK(speech && generated && goblinAt > 0);
        // CREATE_HERO_PARTY: party 0 (one hero, go to action point 26 at 17,8)
        // and party 1 (two dwarves) appear at the start; the first reaches its
        // point and patrols on (26 -> 25 -> 3 -> 24 -> 26, waypoints 0x472150).
        int heroes = 0;
        bool reached = false;
        for (int i = 0; i < 60 * game::kTicksPerSecond && !reached; ++i) {
            heroes = 0;
            for (const game::Creature& c : w.creatures) {
                heroes += c.hero;
                reached |= c.hero && c.objective == 23 && c.objectiveActionPoint != 26 &&
                           (c.objectiveActionPoint == 25 || c.objectiveActionPoint == 3 || c.objectiveActionPoint == 24);
            }
            if (!reached) sim.tick();
        }
        CHECK(level.heroParties.size() == 2 && heroes == 3 && reached);
        // Each party walks at its slowest member's speed; a follower's leader is in its party.
        for (const game::Creature& c : w.creatures) {
            if (!c.hero || c.party == 0) continue;
            std::int32_t slowest = INT32_MAX;
            for (const game::Creature& o : w.creatures)
                if (o.hero && o.party == c.party) slowest = std::min(slowest, sim.stats(o.definition, o.level).speed);
            CHECK(c.partySpeed == slowest);
            for (const game::Creature& o : w.creatures) if (o.id == c.leader) CHECK(o.party == c.party);
        }
        std::size_t oneShots = 0;
        for (const std::uint8_t off : w.script.off) oneShots += off;
        std::printf("script: Level1 generated a goblin at tick %llu, %zu records switched off\n",
                    static_cast<unsigned long long>(goblinAt), oneShots);
    }
    return 0;
}

int checkCampaignEarly(Context& ctx) {
    [[maybe_unused]] auto& maps = ctx.maps;
    [[maybe_unused]] auto& defs = ctx.defs;
    [[maybe_unused]] auto& error = ctx.error;
    // End to end, the script's half: Level1 and Level3 are won once their
    // heroes fall (CreatureKilled on a party member -> flag -> WinGame),
    // after a few minutes with the computer keeper in the player's seat.
    // Level2 needs its tutorial steps first (below).
    for (const char* name : {"Level1", "Level3"}) {
        data::LevelData level;
        data::GameDefinitions levelDefs;
        game::World w;
        CHECK(level.load(maps, name, error) && level.definitions(maps, defs, levelDefs, error) &&
              game::World::fromLevel(levelDefs, level, w, error));
        w.player(3)->computer.on = true;
        game::Simulation sim(levelDefs, w, 1);
        for (int i = 0; i < 3 * 60 * game::kTicksPerSecond; ++i) sim.tick();
        CHECK(w.script.outcome == game::ScriptState::Outcome::None);
        for (game::Creature& c : w.creatures) if (c.owner == 1) { c.life.health = 0; c.life.unconsciousUntil = 0; }
        for (int k = 0; k < 120 * game::kTicksPerSecond && w.script.outcome == game::ScriptState::Outcome::None; ++k) sim.tick();
        CHECK(w.script.outcome == game::ScriptState::Outcome::Won);
    }
    return 0;
}

int checkCampaignTutorial(Context& ctx) {
    [[maybe_unused]] auto& maps = ctx.maps;
    [[maybe_unused]] auto& defs = ctx.defs;
    [[maybe_unused]] auto& error = ctx.error;
    // End to end through a tutorial: Level2 walked as a player would (its
    // steps done directly): claim action point 17, dig out 3 and 8; party 1
    // comes, falls (party 0 follows), its leader falls: won.
    {
        data::LevelData level;
        data::GameDefinitions levelDefs;
        game::World w;
        CHECK(level.load(maps, "Level2", error) && level.definitions(maps, defs, levelDefs, error) &&
              game::World::fromLevel(levelDefs, level, w, error));
        game::Simulation sim(levelDefs, w, 1);
        const std::uint8_t claimedPath = defs.terrain().findByName("Claimed Path")->id;
        const auto setAp = [&](int id, std::uint8_t terrain, std::uint8_t owner) {
            for (const data::ActionPoint& ap : w.actionPoints)
                if (ap.id == id)
                    for (int y = ap.y1; y <= ap.y2; ++y)
                        for (int x = ap.x1; x <= ap.x2; ++x) w.tile(x, y) = {terrain, owner, 0, -1};
        };
        const auto heroes = [&] {
            int n = 0;
            for (const game::Creature& c : w.creatures) n += c.owner == 1 && c.life.health > 0;
            return n;
        };
        const auto killHeroes = [&] {
            for (game::Creature& c : w.creatures) if (c.owner == 1) { c.life.health = 0; c.life.unconsciousUntil = 0; }
        };
        int i = 0;
        for (; i < 10 * 60 * game::kTicksPerSecond && w.script.outcome == game::ScriptState::Outcome::None; ++i) {
            sim.tick();
            if (i == 20 * game::kTicksPerSecond) setAp(17, claimedPath, 3);  // ApClaimAllOf
            if (i == 120 * game::kTicksPerSecond) { setAp(3, 3, game::kNeutralPlayer); setAp(8, 3, game::kNeutralPlayer); }  // dug (ApSlabTypes)
            if (i == 240 * game::kTicksPerSecond) { CHECK(w.script.flags[0x28] == 1 && w.script.flags[0x18] == 1); killHeroes(); }
            if (i == 260 * game::kTicksPerSecond) CHECK(w.script.flags[0x0a] == 4 && heroes() > 0);  // party 1 down: party 0 here
            if (i == 400 * game::kTicksPerSecond) killHeroes();
        }
        CHECK(w.script.outcome == game::ScriptState::Outcome::Won);
        std::printf("e2e: Level2 tutorial walked, won at %d s\n", i / game::kTicksPerSecond);
    }
    return 0;
}

int checkCampaignLords(Context& ctx) {
    [[maybe_unused]] auto& maps = ctx.maps;
    [[maybe_unused]] auto& defs = ctx.defs;
    [[maybe_unused]] auto& error = ctx.error;
    // Levels 4-8 and 14-16: nothing is decided in a first idle minute (no health or
    // camera condition fires early), and each is won when its Lord of the
    // Land (29) falls - CreatureKilled on him sets the flag WinGame hangs on.
    for (const char* name : {"Level4", "Level5", "Level6a", "Level6b", "Level7", "Level8", "Level14", "Level15a", "Level15b", "Level16"}) {
        data::LevelData level;
        data::GameDefinitions levelDefs;
        game::World w;
        CHECK(level.load(maps, name, error) && level.definitions(maps, defs, levelDefs, error) &&
              game::World::fromLevel(levelDefs, level, w, error));
        game::Simulation sim(levelDefs, w, 1);
        for (int i = 0; i < 60 * game::kTicksPerSecond; ++i) sim.tick();
        int lords = 0;
        for (game::Creature& c : w.creatures)
            if (c.owner == 1 && c.definition == 29 && c.life.health > 0) { ++lords; c.life.health = 0; c.life.unconsciousUntil = 0; }
        const bool undecided = w.script.outcome == game::ScriptState::Outcome::None;
        for (int k = 0; k < 120 * game::kTicksPerSecond && w.script.outcome == game::ScriptState::Outcome::None; ++k) sim.tick();
        std::printf("e2e: %s idle minute %s, %d lord(s) killed -> %s\n", name, undecided ? "undecided" : "DECIDED", lords,
                    w.script.outcome == game::ScriptState::Outcome::Won ? "won" : "NOT won");
        CHECK(undecided && lords > 0 && w.script.outcome == game::ScriptState::Outcome::Won);
    }
    // MAKE_OBJECTIVE (0x49AFFA) marks them from the start: Level4's Lord to be killed (1), Level19's
    // three heroes to be converted (3) - each once, though the script may run the action again.
    struct Marked { const char* level; int kind, count; };
    for (const Marked& m : {Marked{"Level4", 1, 1}, Marked{"Level19", 3, 3}}) {
        data::LevelData level;
        data::GameDefinitions levelDefs;
        game::World w;
        CHECK(level.load(maps, m.level, error) && level.definitions(maps, defs, levelDefs, error) &&
              game::World::fromLevel(levelDefs, level, w, error));
        game::Simulation sim(levelDefs, w, 1);
        for (int i = 0; i < 5 * game::kTicksPerSecond; ++i) sim.tick();
        int marked = 0;
        for (const auto& mark : w.script.objectiveMarks)
            for (const game::Creature& c : w.creatures) marked += c.id == mark.creature && c.owner == game::kGoodPlayer && mark.kind == m.kind;
        std::printf("e2e: %s marks %d objective creature(s) of kind %d\n", m.level, marked, m.kind);
        CHECK(marked == m.count && int(w.script.objectiveMarks.size()) == m.count);
    }
    return 0;
}

int checkCampaignWinChains(Context& ctx) {
    [[maybe_unused]] auto& maps = ctx.maps;
    [[maybe_unused]] auto& defs = ctx.defs;
    [[maybe_unused]] auto& error = ctx.error;
    // The rest of the campaign's win chains: rival keepers whose hearts fall
    // (PlayerKilled: Level10, 11a-c, 12, 13, 17, 18), a Lord who comes later
    // with his party (Level9), two Stone Knights (Level20). An idle minute
    // decides nothing; the named deed wins.
    {
        struct Deed { const char* level; std::uint16_t creature; };  // creature 0: every other keeper's heart
        for (const Deed& d : {Deed{"Level9", 29}, Deed{"Level10", 0}, Deed{"Level11a", 0}, Deed{"Level11b", 0}, Deed{"Level11c", 0},
                              Deed{"Level12", 0}, Deed{"Level13", 0}, Deed{"Level17", 0}, Deed{"Level18", 0}, Deed{"Level20", 28}}) {
            data::LevelData level;
            data::GameDefinitions levelDefs;
            game::World w;
            CHECK(level.load(maps, d.level, error) && level.definitions(maps, defs, levelDefs, error) &&
                  game::World::fromLevel(levelDefs, level, w, error));
            game::Simulation sim(levelDefs, w, 1);
            for (int i = 0; i < 60 * game::kTicksPerSecond; ++i) sim.tick();
            const bool undecided = w.script.outcome == game::ScriptState::Outcome::None;
            int done = 0;
            for (int k = 0; k < 20 * 60 * game::kTicksPerSecond && w.script.outcome == game::ScriptState::Outcome::None; ++k) {
                if (k % game::kTicksPerSecond == 0) {  // the deed, as its targets appear
                    if (d.creature == 0) {
                        for (game::Player& pl : w.players)
                            if (pl.id > 3 && pl.playing() && pl.heartSet && pl.heartHealth > 0) { pl.lastHeartAttacker = 3; pl.heartHealth = 0; ++done; }
                    } else {
                        for (game::Creature& c : w.creatures)
                            if (c.owner == 1 && c.definition == d.creature && c.life.health > 0) { c.life.health = 0; c.life.unconsciousUntil = 0; ++done; }
                    }
                }
                sim.tick();
            }
            std::printf("e2e: %s idle minute %s, %d %s -> %s at %llu s\n", d.level, undecided ? "undecided" : "DECIDED", done,
                        d.creature ? "killed" : "heart(s) broken", w.script.outcome == game::ScriptState::Outcome::Won ? "won" : "NOT won",
                        static_cast<unsigned long long>(w.tick / game::kTicksPerSecond));
            CHECK(undecided && done > 0 && w.script.outcome == game::ScriptState::Outcome::Won);
        }
    }
    return 0;
}

int checkPrinces(Context& ctx) {
    [[maybe_unused]] auto& maps = ctx.maps;
    [[maybe_unused]] auto& defs = ctx.defs;
    [[maybe_unused]] auto& error = ctx.error;
    // Level19 (three Princes to take alive): the script counts the hero
    // parties' creatures the turn it creates them - they have their health
    // at once, so nothing is lost in 50 idle seconds. (Left alone, the level
    // is lost a little later all the same: a hero walks off at about 55 s and
    // the script ends it 5 s on - so not a whole minute.)
    {
        data::LevelData level;
        data::GameDefinitions levelDefs;
        game::World w;
        CHECK(level.load(maps, "Level19", error) && level.definitions(maps, defs, levelDefs, error) &&
              game::World::fromLevel(levelDefs, level, w, error));
        game::Simulation sim(levelDefs, w, 1);
        for (int i = 0; i < 50 * game::kTicksPerSecond; ++i) sim.tick();
        CHECK(w.script.outcome == game::ScriptState::Outcome::None);
    }
    return 0;
}

int checkTimeLimit(Context& ctx) {
    [[maybe_unused]] auto& maps = ctx.maps;
    [[maybe_unused]] auto& defs = ctx.defs;
    [[maybe_unused]] auto& error = ctx.error;
    // A level's time limit counts down in seconds (as the My Pet Dungeon
    // scripts pair it with their unlocks) and ends nothing by itself: the
    // level's script decides.
    {
        data::LevelData level;
        game::World w;
        CHECK(level.load(maps, "Level1", error) && game::World::fromLevel(defs, level, w, error));
        game::Simulation sim(defs, w, 3);
        w.script.timeLimitSeconds = 3;  // 3 s
        for (int i = 0; i < 2 * game::kTicksPerSecond; ++i) sim.tick();
        CHECK(w.script.timeLimitSeconds == 1);
        for (int i = 0; i < 2 * game::kTicksPerSecond; ++i) sim.tick();
        CHECK(w.script.outcome == game::ScriptState::Outcome::None && w.script.timeLimitSeconds == 0);
    }
    return 0;
}

int checkPetDungeon(Context& ctx) {
    [[maybe_unused]] auto& maps = ctx.maps;
    [[maybe_unused]] auto& defs = ctx.defs;
    [[maybe_unused]] auto& error = ctx.error;
    // My Pet Dungeon (play mode 4): the Hero Portal Control's "single
    // invasion" button (GUI_BUTTON_PRESSED {0, 244}) brings party 0 - its
    // first a Dwarf, a random wave - and the engine scores (LAND_OWNED as the
    // imps claim, HERO_KILLED, ...).
    {
        data::LevelData level;
        game::World w;
        CHECK(level.load(maps, "mpd1", error) && game::World::fromLevel(defs, level, w, error));
        game::Simulation sim(defs, w, 7);
        w.script.petDungeon = true;
        const auto heroes = [&] { int n = 0; for (const game::Creature& c : w.creatures) n += c.owner == 1 && c.party == 1; return n; };
        bool dwarfFirst = false;
        for (int i = 0; i < 60 * game::kTicksPerSecond; ++i) {
            if (i == 5 * game::kTicksPerSecond) sim.submit({game::Command::Kind::PressButton, 3, 0, 0, 244});
            sim.tick();
            if (!dwarfFirst)
                for (const game::Creature& c : w.creatures)
                    if (c.owner == 1 && c.party == 1) { dwarfFirst = c.definition == defs.creatures().findByName("Dwarf")->id; break; }
        }
        const int wave = heroes();
        const std::int32_t before = w.script.flags[128];
        for (game::Creature& c : w.creatures)
            if (c.owner == 1 && c.party == 1) { c.life.health = -1; c.life.unconsciousUntil = 0; break; }  // one falls
        for (int i = 0; i < 2 * game::kTicksPerSecond; ++i) sim.tick();
        std::printf("pet dungeon: a wave of %d heroes, a Dwarf first %d, score %d -> %d with one killed (%d killed)\n", wave, int(dwarfFirst),
                    before, w.script.flags[128], w.script.heroesKilled);
        CHECK(wave > 0 && dwarfFirst && w.script.flags[128] >= before + 50 && w.script.heroesKilled == 1);
    }
    return 0;
}

}  // namespace core_check
