#pragma once
// One level being played, as a library: the world and its simulation, the
// camera, the interface, what the pointer does, sound cues and the frame as
// DK2M command bytes. The app around it owns the window: it hands in the
// input state and a clock, and draws the bytes that come back (native_host:
// one process, on a Mac or a tablet). Nothing here knows about the window,
// the process or its arguments.
//
//   auto s = GameSession::start(host, setup, load, error);
//   each frame:  s->input(state, hostSession, now);   // may end the level
//                s->frame(hostSession, now, out, error);
#include "Audio.h"
#include "Campaign.h"
#include "DungeonLog.h"
#include "Mods.h"
#include "Settings.h"
#include "Effects.h"
#include "FogOfWar.h"
#include "LiquidShore.h"
#include "Hud.h"
#include "MapInput.h"
#include "MapRenderer.h"
#include "MouseGestures.h"
#include "SaveGame.h"
#include "WorldStream.h"
#include "ui/OptionsScreen.h"
#include "ui/PauseMenu.h"

#include "../native_frontend/NativeRenderLayer.h"
#include "../native_frontend/NativeWorldCamera.h"
#include "dk2_data/DataFiles.h"
#include "dk2_data/Definitions.h"
#include "dk2_data/Level.h"
#include "dk2_game/Simulation.h"
#include "dk2_game/World.h"
#include "dk2_net/Lockstep.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace native_game {

// How a level is started: what the player or the menu chose. A save keeps it
// as lines (lines / restore) beside the snapshot and replay log.
std::vector<ui::SaveEntry> listSaves();  // the saved games, newest first

struct SessionSetup {
    std::string level;
    bool skirmish = false;       // everything available, the last keeper standing wins
    bool allRooms = false;       // sandbox: the level's availability ignored
    bool fog = true;
    bool allComputers = false;   // every keeper but the local one plays itself
    bool possessAtStart = false; // Possession on the keeper's first creature once it stands
    bool ceilingAlways = false;  // the first-person ceiling for any camera under the blocks' tops (a picture from inside; MapRenderer setCeiling)
    int aiLevel = 1;             // skirmish difficulty 0 Master .. 8 Paranoid, -1 the level's own
    std::int32_t startGold = 0;
    int startMana = 0;
    std::string teams;           // "3+4,5+6": allies
    std::vector<std::pair<int, std::string>> factions;  // a keeper's side (player, [factions.<name>] of a mod)
    std::vector<int> computers;  // players that play themselves
    std::vector<std::pair<int, int>> aiLevels;  // a computer keeper's own difficulty (player, AiLevel), else aiLevel
    struct Spawn { std::string creature; int player = 0, x = 0, y = 0; };
    std::vector<Spawn> spawns;
    struct BuildOrder { std::string room; int x = 0, y = 0; };
    std::vector<BuildOrder> buildOrders;       // start orders (not replayed: a save's log has them)
    struct RoomArea { std::string room; int x = 0, y = 0, w = 1, h = 1; };
    std::vector<RoomArea> roomAreas;           // rooms laid at the start, dug out and the keeper's (checks, captures)
    std::vector<RoomArea> terrainAreas;        // terrain laid at the start, by Terrain.kwd name (a mod's too); owned kinds the keeper's
    std::vector<std::pair<int, int>> digOrders;
    std::vector<std::string> gameConfigs;      // game.toml files (GameConfig.h)
    std::vector<std::string> mods;             // the gameplay / content mods it was started with (Mods.h), by name
    // The 3D front end: the level is the menu's hall (FrontEnd3DLevel) - no interface of the game's,
    // no orders, the camera on the original's front-end paths; the host draws its menu over it
    // (SessionHost::frontEndUi). Not a game: never saved.
    bool frontEnd = false;
    int lookX = -1, lookY = -1;                // the camera starts over this tile
    double cameraHeight = 0;                   // and this high (0: the default; checks, captures)
    // The camera stays where the player (lookX, cameraHeight) put it: the level's script flies no path,
    // zooms and turns nothing, draws no cinema bars (benchmarks and captures of a campaign level, whose
    // opening would otherwise take the camera). Only the look: the script runs as ever.
    bool holdCamera = false;
    double speed = 1.0;
    // The game's random seed: 0 picks one at the start (kept in a save, so it
    // replays the same game); the computer keepers' characters come from it.
    std::uint64_t seed = 0;
    // The mods' new records take their ids from their names (GameOverrides::idsByName): a new game's way,
    // kept in its save ("ids names"). A save without the line was made with first-free ids and is loaded so.
    bool idsByName = true;
    // A game over the network (NetGame.h), its players met already: the host's links to its guests in the
    // order of their sides, or a guest's one link to the host; this side's number (0 hosts) and how many
    // sides there are (0: not a network game). Side k plays the level's k-th keeper. Not saved.
    std::vector<std::shared_ptr<dk2::net::Socket>> netLinks;
    std::uint32_t netSide = 0, netSides = 0;
    std::uint32_t netDelay = 4;  // ticks between a command given and played: the host's to say (more with guests whose turns it passes on)
    bool net() const { return netSides != 0; }
    // For a link that drops (Lockstep::rejoin): the host's socket still listening on its port and the word
    // it gave each guest; a guest's word and where the host is.
    std::shared_ptr<dk2::net::Socket> netListener;
    std::vector<std::uint64_t> netTokens;
    std::uint64_t netToken = 0;
    std::string netHostAddress;
    std::uint16_t netHostPort = 0;

    std::vector<std::string> lines() const;
    void restore(const std::vector<std::string>& lines);
};

// What the app lends a session; all of it outlives the session.
struct SessionHost {
    const dk2::data::DataFiles& files;
    Sounds& sounds;
    CampaignProgress& campaign;
    native_render_layer::Options layer;  // lighting, configs; the session fills in the data paths
    std::uint32_t viewW = 1280, viewH = 960;
    int shadowLevel = 3;                 // the original's dynamic shadows (Shadows.h)
    bool menu = false;                   // a level with nothing after it goes back to the menu
    std::string inputScript;             // "seconds x y buttons [key]" lines standing in for the pointer and a key (tests)
    Settings* settings = nullptr;        // the player's (the Options screen edits them); null: none to show
    std::function<void(const std::string& key)> settingChanged;  // the app saves and applies a change
    std::vector<ModInfo> mods;           // every mod found, for the Options screen's Mods tab
    std::vector<std::string> imageDirs;  // the textures/ of the mods that are on, the last turned on first (CreatureModels::setImageDirs)
    // The menu drawn over the 3D front end's hall (SessionSetup::frontEnd), each frame, into the session's Ui.
    std::function<void(dk2::ui::Ui&, double seconds)> frontEndUi = {};
    bool fingers = false;                // a device worked by fingers (a tablet): the interface in its finger sizes from the start
    // Pictures (tools/showcase): the interface hidden from the first frame as by H and the window's own
    // pointer not seen (no hand, no light of its, no tile picked out), so a picture does not depend on
    // where the mouse was; and the camera on a track - lines "seconds eyeX eyeY eyeZ aimX aimY aimZ [fov]"
    // in tiles, heights up from the floor, the vertical field of view in degrees (50, the game's, without) -
    // read straight between its lines, held before the first and after the last. Presentation only: the
    // simulation is not told.
    bool pictures = false;
    std::string cameraTrack = {};
    // ... and creatures stood for a picture (WorldStream::StandIn): the creature's name, where (tiles; z up from
    // the floor), facing (degrees; 0 looks along +x, 90 along +y), the move by its name in ModelClips.h
    // ("idle", "walk", "melee", "dance" ...) and the second of it the run starts at. Drawn, never simulated.
    struct StandIn { std::string creature; float x = 0, y = 0, z = 0, facing = 0; std::string move = "idle"; double phase = 0;
                     float circle = 0; double period = 0; bool hold = false; };  // (WorldStream::StandIn)
    std::vector<StandIn> standIns = {};
    bool briefed = false;                // the menu showed the level's briefing: not again on the level's own panel
    // The hall (SessionSetup::frontEnd) after a level first won: that level. Its land turns to the conquered
    // look once the camera is at the table, and only then do the arrows show where to go on.
    std::string conquered = {};
};

// The interface's scale for a view this many points high: its points are view
// points over this (1 at 720 lines, in halves), times the player's Interface size (no settings: 1).
inline float interfaceScale(std::uint32_t viewH, const Settings* settings) {
    return std::max(1.0f, std::round(float(viewH) / 720.0f * 2.0f) / 2.0f) * (settings != nullptr ? settings->get("interface.size") : 1.0f);
}

class GameSession {
public:
    // nullptr with `error` when the level or its data cannot be loaded. A
    // `load` restores the simulation before the first frame (legacy files replay).
    static std::unique_ptr<GameSession> start(const SessionHost& host, SessionSetup setup, std::optional<SaveGame> load,
                                              std::string& error);
    GameSession(const GameSession&) = delete;
    GameSession& operator=(const GameSession&) = delete;
    ~GameSession();  // a network game left: how it stood, said once

    // What the level does next, after an input.
    enum class Flow { Running, NextLevel, Menu, Quit };
    struct InputResult {
        Flow flow = Flow::Running;
        bool cameraStepped = false;  // the app acknowledges the input's sequence to the host
    };
    // The pointer, keys and wheel as the host publishes them; `now` in seconds on the app's clock.
    InputResult input(const DK2MInputState& state, std::uint32_t hostSession, double now);
    // Fingers (a touch shell): each touch's phases, x and y in 0..1 of the view
    // from the top left; taken with the next input(). One finger taps, drags
    // an area, long-presses for a tip; two pan (the ground follows them) and
    // pinch (zoom); a two-finger tap is the right click.
    void touch(std::uint32_t id, dk2::ui::Phase phase, float x, float y);
    // After NextLevel: the level to play (and the setup and save to play it with).
    const std::string& nextLevel() const { return nextLevel_; }
    const SessionSetup& setup() const { return setup_; }
    std::optional<SaveGame> takeLoad() { return std::move(pendingLoad_); }

    struct Frame {
        DK2MClearCommand clear{};
        DK2MCameraSetCommand camera{};
        const std::uint8_t* bytes = nullptr;  // valid until the next frame()
        std::size_t size = 0;
        std::uint32_t commands = 0;           // in `bytes` (clear and camera go before them)
    };
    // The view changed size (a window resized, a tablet turned): the camera's
    // aspect and the interface's layout follow from the next input on.
    void resize(std::uint32_t viewW, std::uint32_t viewH);
    // Frame pixels a point of the view (2 on a Retina window): the interface's text takes the font that fine.
    void setTextDensity(float density) { ui_.setTextDensity(density); }
    // The front end's camera goes to one of the hall's views by the original's flights (through the
    // entry when it stands at another), then rests there; frontEndFlying() while it is on its way.
    enum class HallView : std::uint8_t { Entry, Table, FirstRight, SecondRight, FirstLeft, SecondLeft, PetTable, Briefing };
    void frontEndGo(HallView view, double now);
    bool frontEndFlying() const { return !feQueue_.empty(); }
    // Where a campaign level's piece of the hall's map is on the screen (interface points), over its
    // highest point; false when the map has none for it or it is behind the camera.
    bool frontEndSpot(const std::string& level, dk2::ui::Vec2& at) const;
    // The level whose land is under a point of the screen (lower case; a secret one once found), empty: none.
    std::string frontEndLand(dk2::ui::Vec2 at) const;
    // The land pointed at on the hall's map (lower case, empty: none): it rises off the table.
    void frontEndPoint(const std::string& level) { fePointed_ = level; }
    // The level won for the first time in this session, empty: none (SessionHost::conquered of the hall after it).
    std::string conquered() const {
        return !wonBefore_ && !setup_.skirmish && host_.campaign.won(setup_.level) ? setup_.level : std::string();
    }
    // This level as it stands won and is left: its name, for its movie (empty: not won, a skirmish, over the network).
    std::string wonLevel() const {
        const bool won = outcome() == Hud::Input::Outcome::Won || !conquered().empty();
        return won && !setup_.skirmish && !setup_.net() ? setup_.level : std::string();
    }
    void forgetInput(const DK2MInputState& input) { mouse_.forget(input); }  // what a movie over it was sent
    // Steps the world to `now` and composes the frame. False with `error` on a failure.
    bool frame(std::uint32_t hostSession, double now, Frame& out, std::string& error);

    // Writes the game as it stands (setup, snapshot, and replay log). The app
    // calls it when it goes to the background; F5 is the quick save.
    bool save(const std::string& path, std::string& error) const;
    const Tool& tool() const { return tool_; }  // what the pointer does on the map
    dk2::game::World& world() { return world_; }
    // A graphics mod switched: its lighting at once (NativeRenderLayer.h).
    bool reloadLighting(const std::vector<const char*>& configs, std::string& error) { return layer_.reloadLighting(configs, error); }
    void setSpeed(double speed) { setup_.speed = std::max(0.1, speed); }
    void showDungeons(bool on) { showDungeons_ = on && !dungeons_.keepers().empty(); }
    dk2::game::Simulation& simulation() { return *simulation_; }
    const dk2::data::GameDefinitions& definitions() const { return defs_; }

private:
    GameSession(const SessionHost& host, SessionSetup setup) : host_(host), setup_(std::move(setup)) {}
    bool init(std::optional<SaveGame> load, std::string& error);
    void selectTool(Tool next);
    Hud::Input::Outcome outcome() const;
    // Won, the campaign goes on from the hall's map, where the next land is picked (with no menu to go to: straight on).
    bool continuesOnMap() const { return host_.menu && !setup_.skirmish && !setup_.net() && host_.campaign.inCampaign(setup_.level); }

    SessionHost host_;
    SessionSetup setup_;
    std::string terrainKwd_, texIndex_, texData_;  // layer options point into these
    dk2::data::GameDefinitions baseDefs_, defs_;
    dk2::data::LevelData level_;
    dk2::game::World world_;
    native_render_layer::Layer layer_;
    native_world_camera::WorldCameraState camera_;
    DK2MCameraSetCommand composed_{};
    DK2MClearCommand clear_{};
    dk2::game::GameOverrides overrides_;
    HudConfig hudConfig_;  // the mods' [hud] tables
    std::optional<dk2::game::Simulation> simulation_;
    std::vector<dk2::game::Simulation::LoggedCommand> commandLog_;  // what a save replays
    std::vector<std::pair<unsigned, Tool>> toolKeys_;
    Tool tool_;
    std::array<bool, 256> keyWasHeld_{};
    std::array<bool, 256> flashing_{};  // action point id -> flashing (FLASH_ACTION_POINT)
    // The script's camera (ZOOM_TO_ACTION_POINT, ZOOM_TO, ROTATE_AROUND_ACTION_POINT): a glide to a
    // point, then a turn about it; and the widescreen bars (SET_WIDESCREEN).
    struct Flight { bool on = false; double fromX = 0, fromY = 0, toX = 0, toY = 0, start = 0, seconds = 1.5, orbitUntil = 0, orbitRate = 0; } flight_;
    bool widescreen_ = false;
    HallView feView_ = HallView::Entry;   // where the hall's camera stands or is going
    std::vector<std::uint32_t> feQueue_;  // the flights still to fly, the first under way since feStart_
    double feStart_ = 0, feOriginX_ = 0, feOriginY_ = 0;
    std::uint32_t feStill_ = 0;           // a view forced by number (captures), 0: none
    DK2MCameraSetCommand feCamera_{};     // the hall's camera as last drawn
    void hallPiece(const std::string& mesh, float x, float y, float yaw, const char* suffix, float lift = 0, std::uint32_t tint = 0xFFFFFFFFu);
    std::string fePointed_;               // the land under the pointer (frontEndPoint)
    std::map<std::string, float> feLift_;  // how far each land has risen, 0..1
    double feLiftAt_ = 0;
    float feMapX_ = 0, feMapY_ = 0;       // the map's tile centre in the hall
    bool feSpotsFound_ = false;
    void hallSpots();
    void hallLand(const std::string& level, const std::string& mesh, float cx, float cy);
    bool hallPoint(const std::array<float, 3>& p, dk2::ui::Vec2& at, float& depth) const;  // a point of the hall on the screen
    std::map<std::string, std::vector<std::array<float, 3>>> feLands_;  // each piece's triangles, three points each
    double feConquerAt_ = -1;             // when the camera came to the table with a land to turn (SessionHost::conquered)
    std::map<std::string, std::array<float, 3>> feSpots_;  // a level's (lower case) place on the map: its piece's middle, at its top
    bool pathFlown_ = false;      // the last frame's camera was a path's
    bool cinemaSkipped_ = false;  // the player tapped the bars away; until the script next sets them
    double flightLast_ = 0;
    double nextAmbience_ = 0;  // a room near the camera sounds its ambience (746 / 747) then
    // Camera paths (Paths.WAD EnginePath<id>.KCS): 14 floats a frame - position, direction, left, up,
    // lens, near - and the one playing over the keeper's camera (FOLLOW_CAMERA_PATH, 0x44A370).
    std::map<std::uint32_t, std::vector<float>> cameraPaths_;
    std::vector<std::uint16_t> met_;  // the creature types this keeper has had (LevelData::introductions: each is introduced once)
    bool metFirst_ = true;
    struct PathPlay {
        dk2::game::EntityId introduced = 0;  // the creature a scene of paths 50-66 is about
        bool on = false; std::uint32_t id = 0; double start = 0, originX = 0, originY = 0, firstFrame = 0; } pathPlay_;
    // A ROTATE_AROUND_ACTION_POINT turn: the yaw from, to, over [start, end].
    struct Turn { bool on = false; double from = 0, to = 0, start = 0, end = 0; } turn_;
    std::vector<std::int32_t> flashTiles_;
    std::vector<bool> flashSolid_;
    double lastTick_ = -1, lastEffects_ = -1;
    std::uint32_t modelTexturesSession_ = ~0u, modelTextureCommandsSent_ = 0;
    std::size_t modelTextureBytesSent_ = 0;
    std::uint32_t clipsSession_ = ~0u, clipCommandsSent_ = 0;  // the clips the host was sent (CreatureModels::clipCommands)
    std::size_t clipBytesSent_ = 0;
    CreatureModels models_;
    float uiScale_ = 1;
    // key: a DirectInput scan code held (0 none); scrollY, scrollX: a touchpad's scroll as the step begins, view points
    struct ScriptStep { double t; float x, y; std::uint32_t buttons, key; float scrollY, scrollX; };
    std::vector<ScriptStep> script_;
    struct TrackKey { double t, v[7]; };  // SessionHost::cameraTrack: eye, aim, field of view
    std::vector<TrackKey> track_;
    const ScriptStep* scriptAt_ = nullptr;
    dk2::ui::Vec2 scriptScroll_;
    std::uint32_t lastWheel_ = 0, cameraWheel_ = 0;  // the host's wheel, and the part of it turned over the world
    bool wheelSeen_ = false;
    dk2::ui::Ui ui_;
    MouseGestures mouse_;
    std::vector<dk2::ui::Gesture> gestures_;
    Hud hud_;
    Effects effects_;
    // How the creatures' lights are shown (config [glow]): the settings last given to the world stream, each
    // creature's by its id, and the halo's picture.
    native_render_config::GlowSettings glow_;
    std::map<std::uint16_t, native_render_config::GlowCreature> glowOf_;
    std::uint32_t glowTexture_ = 0;
    void applyGlow();
    bool wasOnUi_ = false;                 // last frame's pointer was over the interface
    dk2::game::EntityId possessedId_ = 0;  // the possessed creature the view follows
    double possessYaw_ = 0, lastPossessInput_ = 0;
    // Possession on touch: a finger down on the left half is a stick (walk, step aside), one on the
    // right half drags the look (turn, up and down); a tap still strikes. NATIVE POLICY: the original
    // has no touch controls.
    struct PossessTouch { std::uint32_t id; bool stick; float x0, y0, x, y; double since; };
    std::vector<PossessTouch> possessTouches_;
    float stickForward_ = 0, stickSide_ = 0;  // -1..1
    double possessPitch_ = 0;                // the touch look's up and down
    bool escWasHeld_ = false;
    std::vector<std::uint8_t> uiCommands_;
    WorldStream worldStream_;
    std::optional<MapRenderer> map_;
    bool handValid_ = false;
    float handX_ = 0, handY_ = 0;
    float cursorU_ = -1, cursorV_ = -1;  // the pointer, 0..1 of the view (below 0: none): what the hand holds hangs from it
    std::vector<std::uint8_t> stream_, gridTerrain_;
    std::uint32_t streamCommands_ = 0;
    std::map<std::pair<std::uint16_t, std::string>, WorldStream::Clip> needClips_;  // [creature_animations.*]
    std::vector<std::uint8_t> worldPart_;  // the creatures' and objects' draws, placed in stream_ at worldAt_
    std::uint32_t worldCommands_ = 0;
    std::size_t worldAt_ = 0;
    int hoverX_ = -1, hoverY_ = -1;
    float hoverZ_ = -1.0f;
    MapInput mapInput_;
    std::vector<std::uint8_t> overlay_, framed_;
    std::uint32_t overlayCommands_ = 0;
    dk2::game::PlayerId keeper_ = dk2::game::kFirstKeeper;  // the local player (a network game's guest: the next keeper)
    // A game over the network: this side's commands on their way out, the lockstep, what was told.
    std::vector<dk2::game::Command> netOut_;
    std::unique_ptr<dk2::net::Lockstep> net_;
    bool netBegun_ = false, netToldDesync_ = false;
    // The game's own state over the network, the same on both sides at the same tick: who holds it paused
    // (this side, the other), the speed (the host's), and what this side last asked for.
    bool netPausedBy_[dk2::net::kMaxSides] = {}, netPauseAsked_ = false, netToldGone_[dk2::net::kMaxSides] = {};
    std::vector<dk2::game::PlayerId> netSeats_;  // the keeper each side plays
    std::uint32_t netWaitingFor_ = ~0u;          // a side whose link dropped and is waited for (told once)
    bool netHanded_[dk2::net::kMaxSides] = {};   // a gone side's keeper given to the computer
    double netTickedAt_ = -1, netStallTold_ = 0;  // when a lockstep step last passed; when a wait was last said
    // The pace over the network, said every ten seconds: ticks and frames in that time, and how long a tick
    // that was due waited on each other side's turn.
    double netPaceAt_ = -1, netWaited_[dk2::net::kMaxSides] = {};
    std::uint64_t netPaceTick_ = 0;
    int netPaceFrames_ = 0;
    double netSpeed_ = 1.0, netSpeedAsked_ = 0;
    void netEnd(const std::string& why);
    void netHand(std::uint32_t side);  // a side's keeper to the computer
public:
    // How a network game stands (checks, the app's lines): its sides, the state hashes compared, the first
    // tick the states differed at (~0: none), and the lockstep's own tick.
    struct NetState { std::uint32_t sides = 0; std::uint64_t hashes = 0, desync = ~0ull, tick = 0; };
    NetState netState() const { return net_ ? NetState{net_->sides(), net_->hashesCompared(), net_->desyncTick(), net_->nextTick()} : NetState{}; }
    // A network game's step without a frame (GameSession.cpp): the app calls it between frames, from the
    // thread that holds the session. False: not a network game (any more).
    bool netStep(double now);
private:
    std::vector<std::string> nextLevels_;
    std::optional<FogOfWar> fogOfWar_;
    std::optional<LiquidShore> liquidShore_;  // where the liquids meet their beds, for the render layer
    bool f5WasHeld_ = false, f9WasHeld_ = false, f2WasHeld_ = false, hWasHeld_ = false;
    bool uiHidden_ = false;  // H: the interface hidden, for pictures
    DungeonLog dungeons_;  // the computer keepers' life, shown with F2 (on when computers play)
    dk2::ui::ScreenStack menus_;  // the pause menu and its screens (Esc); the game stands still while open
    enum class Asked : std::uint8_t { Nothing, Restart, Menu, Quit, Load } asked_ = Asked::Nothing;
    std::string askedLoad_;
    ui::GameActions menuActions();
    bool showDungeons_ = false;
    void drawDungeons();
    bool wonBefore_ = false;  // the level was won already when it was entered
    bool outcomeSaid_ = false;  // the Mentor has said how the level ended
    bool petWon_ = false;  // a pet dungeon's score reached (it plays on)
    bool playOnAsked_ = false;  // "Play on" pressed; the world keeps it (ScriptState::playingOn) from the next tick
    bool possessPending_ = false;
    std::uint32_t buttons_ = 0;  // the last input's
    struct Touch { std::uint32_t id; dk2::ui::Phase phase; float x, y; };
    std::vector<Touch> touches_;           // not yet taken by input()
    std::vector<std::uint32_t> fingers_;   // down now
    float touchX_ = 0, touchY_ = 0;        // where the last finger was: the pointer while touch is in use
    bool touchMode_ = false;               // the last pointer was a finger: no hand cursor
    bool fingersSeen_ = false;             // a finger has been used: the interface stays in its finger sizes
    double frameMsSum_ = 0, buildMsSum_ = 0, layerMsSum_ = 0;
    std::uint32_t frameMsCount_ = 0, frames_ = 0;
    std::string nextLevel_;
    std::optional<SaveGame> pendingLoad_;
    std::int32_t lastTimeLeft_ = 0;  // the countdown speech said for this second
    void adviseCountdown();
    void roomEffects(dk2::game::World& world, double now, bool fog);  // rooms' own effects rising near the camera
    double nextRoomEffect_ = 0;
    void adviseNotices(double seconds);
    void directMusic();
};

// A frame of nothing but black, for what has the whole screen to itself: its own commands go into `out` after.
inline void emptyFrame(std::uint32_t viewW, std::uint32_t viewH, GameSession::Frame& out) {
    native_world_camera::WorldCameraState camera;
    if (native_world_camera::initialiseWorldCamera(0.5, 0.5, -1.0, viewW, viewH, camera)) native_world_camera::composeWorldCamera(camera, out.camera);
    out.clear.header.type = DK2M_COMMAND_CLEAR;
    out.clear.header.size = sizeof out.clear;
    out.clear.alpha = 1.0f;
}

}  // namespace native_game
