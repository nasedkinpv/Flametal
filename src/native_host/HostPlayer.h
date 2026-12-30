#pragma once
// The player: what a shell (mac_main.mm; a UIKit one on a tablet) runs
// between its window and the game. Its arguments, the level menu, one level
// after another (GameSession), each frame drawn by the host core. Plain C++:
// the shell hands in the input state every display refresh and owns
// everything of the platform.
//
//   native_play [--game DIR] [--level NAME | --menu] [options]
//   (no --game: the remembered folder or a usual install, else the shell asks - findGame;
//    --choose-game asks again; no --level: the menu)
// The game:
//   [--viewport W H] [--render-config FILE]... [--game-config FILE]... [--mod-dir DIR]...
//   [--mods-root DIR]... [--mod NAME]... [--no-mods]   (Mods.h; --mod/--no-mods: this run's, not the settings')
//   [--look X Y] [--camera-height H] [--gold N] [--mana N] [--speed F] [--seed N] [--no-fog] [--possess] [--ceiling]
//   [--dig X Y]... [--build ROOM X Y]... [--room ROOM X Y W H]... [--terrain TERRAIN X Y W H]... [--spawn CREATURE PLAYER X Y]... [--all-rooms]
//   [--computer N]... [--skirmish] [--teams 3+4,5+6] [--faction PLAYER NAME]... [--ai-level N] [--all-levels]
//   [--shadows N] [--no-sound] [--no-music] [--input-script FILE] [--env NAME=VALUE]...   (DK2_STATS=1 and the like, for the browser)
// The host (everything is on unless switched off):
//   [--no-bloom] [--model-lighting auto|off|light|full] [--no-model-lighting] [--no-vsync] [--no-rt-shadows] [--no-wall-shadows] [--rt-strength F] [--rt-lights N] [--rt-budget-ms F]
//   [--no-hd] [--resource-pack DIR] [--samples N] [--render-scale F] [--hud] [--settings FILE | --no-settings]
//   [--movie NAME]... [--unlocks LEVEL]... [--no-movies]   (a movie of Data/Movies, or what a level gives, before
//   anything else; none of them at the start and after a level)
//   [--fingers]   (the interface in its finger sizes, as on a tablet)
//   [--pictures] [--camera-track FILE]   (no interface and no pointer; the camera on a track: tools/showcase)
//   [--stand-in NAME X Y Z FACING MOVE SECOND [--stand-in-circle RADIUS SECONDS] [--stand-in-hold]]
//   (a creature's model stood for a picture, not in the world; going round its place; held still)
//   [--capture PATH --capture-after N]   (the Nth frame as a PNG, then exit)
//   [--capture-frames K --capture-step S] (K pictures S frames apart from the Nth: PATH_00.png ...)
//   [--menu-tab campaign|secret|pet|skirmish|custom] [--menu-setup MAP] [--menu-screen options|load|movies]
//   (where the menu opens: a capture of any of its screens)
#include "GameConfig.h"
#include "GameFolder.h"
#include "GameSession.h"
#include "HostCore.h"
#include "Menu.h"
#include "Mods.h"
#include "NetGame.h"
#include "Settings.h"
#include "Stats.h"
#include "UnlockScene.h"
#include "ui/MoviesScreen.h"
#include "ui/OptionsScreen.h"

#include "dk2_data/Kwd.h"
#include "dk2_data/Text.h"

#include <cstdlib>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <ctime>
#include <deque>
#include <filesystem>
#include <atomic>
#include <fstream>
#include <thread>
#include <mutex>
#include <iterator>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace native_host {

struct PlayerArguments {
    std::string game, inputScript, capturePath;
    std::string cameraTrack;                  // --camera-track FILE (pictures: tools/showcase)
    bool pictures = false;                    // --pictures
    std::vector<native_game::SessionHost::StandIn> standIns;  // --stand-in
    std::string menuTab, menuSetup, menuScreen;  // where the menu opens (captures): a kind, a map's set-up, Options or Load
    std::vector<std::string> renderConfigs, modDirs;
    std::vector<std::string> modRoots;        // where mods are found, before the player's Mods folder
    std::vector<std::string> modNames;        // --mod: the mods on for this run (with modsForced)
    bool modsForced = false;
    native_game::SessionSetup setup;          // how levels start (GameSession.h)
    int netHostPort = 0, netPlayers = 2, netDelay = 0;      // --host / --join: a game over the network (NetGame.h)
    std::string loadPath, savePath;           // --load, --save-after
    std::uint32_t saveAfter = 0;
    std::string netJoin;
    // What has the screen to itself for a while: a movie by its file's name, or what a won level gives.
    struct Show { bool unlocks = false; std::string name; };
    std::vector<Show> shows;                  // --movie, --unlocks: played first
    bool noMovies = false;                    // --no-movies
    HostOptions host;                         // resourcePack: the shell's default, before parse()
    std::uint32_t viewW = 1280, viewH = 960;  // the view the game composes for, in points
    std::uint32_t captureAfter = 60;
    std::uint32_t captureFrames = 1, captureStep = 4;  // --capture-frames N --capture-step S: N pictures S frames apart
    int shadowLevel = 3;      // the original's dynamic shadows, drawn while the core traces none (Shadows.h)
    bool sound = true, music = true;
    bool menu = false;        // pick levels in the level menu, back to it after a skirmish
    bool menu2d = false;      // the plain menu, not the 3D hall (checks, captures)
    bool allLevels = false;   // every campaign level open in the menu
    bool hud = false;         // Metal's performance HUD over the game
    bool chooseGame = false;  // ask for the game's folder even when one is remembered (findGame)
    bool fingers = false;     // a device worked by fingers (the iPad's shell sets it; --fingers): the interface's finger sizes
    // The player's settings file (Settings.h); empty: the fallbacks only (tests).
    // What the command line sets wins over it for this run (`forced` keys).
    std::string settingsPath = native_game::Settings::defaultPath();
    std::set<std::string> forced;

    // A release's layout: the shipped config and mods in `dir` (beside the program, or the app's
    // Resources), taken when the command line named none of its own.
    void shippedIn(const std::string& dir) {
        std::error_code ec;
        if (renderConfigs.empty() && std::filesystem::is_regular_file(dir + "/config/native-render.toml", ec))
            renderConfigs.push_back(dir + "/config/native-render.toml");
        if (modRoots.empty() && std::filesystem::is_directory(dir + "/mods", ec)) modRoots.push_back(dir + "/mods");
    }

    // False with `error` naming an unknown or incomplete argument.
    bool parse(int argc, char** argv, std::string& error) {
        for (int i = 1; i < argc; ++i) {
            const std::string a = argv[i];
            const auto more = [&](int n) { return i + n < argc; };
            if (a == "--game" && more(1)) game = argv[++i];
            else if (a == "--level" && more(1)) setup.level = argv[++i];
            else if (a == "--menu") menu = true;
            else if (a == "--choose-game") chooseGame = true;
            else if (a == "--fingers") fingers = true;
            else if (a == "--all-levels") allLevels = true;
            else if (a == "--viewport" && more(2)) {
                viewW = std::uint32_t(std::stoul(argv[i + 1]));
                viewH = std::uint32_t(std::stoul(argv[i + 2]));
                i += 2;
            }
            else if (a == "--render-config" && more(1)) renderConfigs.push_back(argv[++i]);
            else if (a == "--game-config" && more(1)) setup.gameConfigs.push_back(argv[++i]);
            else if (a == "--mod-dir" && more(1)) modDirs.push_back(argv[++i]);
            else if (a == "--mods-root" && more(1)) modRoots.push_back(argv[++i]);
            else if (a == "--mod" && more(1)) { modNames.push_back(argv[++i]); modsForced = true; }
            else if (a == "--no-mods") { modNames.clear(); modsForced = true; }
            else if (a == "--camera-height" && more(1)) setup.cameraHeight = std::stod(argv[++i]);
            else if (a == "--look" && more(2)) { setup.lookX = std::stoi(argv[i + 1]); setup.lookY = std::stoi(argv[i + 2]); i += 2; }
            else if (a == "--hold-camera") setup.holdCamera = true;  // the level's script moves no camera (benchmarks, captures)
            else if (a == "--gold" && more(1)) setup.startGold = std::stoi(argv[++i]);
            else if (a == "--mana" && more(1)) setup.startMana = std::stoi(argv[++i]);
            else if (a == "--speed" && more(1)) { setup.speed = std::max(0.1, std::stod(argv[++i])); forced.insert("game.speed"); }
            else if (a == "--seed" && more(1)) setup.seed = std::stoull(argv[++i]);
            else if (a == "--legacy-ids") setup.idsByName = false;  // a new game with the mods' records numbered as before 2026-11-29 (checks: old saves)
            else if (a == "--load" && more(1)) loadPath = argv[++i];  // a saved game's file (with --host: gone on with for two)
            else if (a == "--save-after" && more(2)) { saveAfter = std::uint32_t(std::max(1, std::stoi(argv[i + 1]))); savePath = argv[i + 2]; i += 2; }  // the game saved at that frame (checks)
            else if (a == "--net-delay" && more(1)) netDelay = std::clamp(std::stoi(argv[++i]), 1, 40);  // with --host: ticks from a command given to played (0: by the players' number)
            else if (a == "--players" && more(1)) netPlayers = std::clamp(std::stoi(argv[++i]), 2, 4);  // with --host: how many play (the host and its guests)
            else if (a == "--host" && more(1)) netHostPort = std::stoi(argv[++i]);   // a game for two: wait for the other player on this port
            else if (a == "--join" && more(1)) netJoin = argv[++i];                 // ... or join one: HOST:PORT
            else if (a == "--no-fog") setup.fog = false;
            else if (a == "--front-end") { setup.frontEnd = true; setup.fog = false; }  // a level as the menu's hall (captures)
            else if (a == "--possess") setup.possessAtStart = true;
            else if (a == "--ceiling") setup.ceilingAlways = true;
            else if (a == "--dig" && more(2)) { setup.digOrders.emplace_back(std::stoi(argv[i + 1]), std::stoi(argv[i + 2])); i += 2; }
            else if (a == "--build" && more(3)) {
                setup.buildOrders.push_back({argv[i + 1], std::stoi(argv[i + 2]), std::stoi(argv[i + 3])});
                i += 3;
            }
            else if (a == "--spawn" && more(4)) {
                setup.spawns.push_back({argv[i + 1], std::stoi(argv[i + 2]), std::stoi(argv[i + 3]), std::stoi(argv[i + 4])});
                i += 4;
            }
            else if (a == "--terrain" && more(5)) {
                setup.terrainAreas.push_back({argv[i + 1], std::stoi(argv[i + 2]), std::stoi(argv[i + 3]), std::stoi(argv[i + 4]), std::stoi(argv[i + 5])});
                i += 5;
            }
            else if (a == "--room" && more(5)) {
                setup.roomAreas.push_back({argv[i + 1], std::stoi(argv[i + 2]), std::stoi(argv[i + 3]), std::stoi(argv[i + 4]), std::stoi(argv[i + 5])});
                i += 5;
            }
            else if (a == "--all-rooms") setup.allRooms = true;
            else if (a == "--computer" && more(1)) setup.computers.push_back(std::stoi(argv[++i]));
            else if (a == "--skirmish") setup.skirmish = setup.allRooms = true;
            else if (a == "--teams" && more(1)) setup.teams = argv[++i];
            else if (a == "--faction" && more(2)) { setup.factions.push_back({std::stoi(argv[i + 1]), argv[i + 2]}); i += 2; }
            else if (a == "--ai-level" && more(1)) setup.aiLevel = std::stoi(argv[++i]);
            else if (a == "--shadows" && more(1)) { shadowLevel = std::stoi(argv[++i]); forced.insert("graphics.original_shadows"); }
            else if (a == "--no-sound") sound = false;
            else if (a == "--no-music") music = false;
            else if (a == "--input-script" && more(1)) inputScript = argv[++i];
            else if (a == "--stand-in" && more(7)) {  // NAME X Y Z FACING MOVE SECOND: a creature stood for a picture (SessionHost::standIns)
                standIns.push_back({argv[i + 1], std::stof(argv[i + 2]), std::stof(argv[i + 3]), std::stof(argv[i + 4]), std::stof(argv[i + 5]), argv[i + 6], std::stod(argv[i + 7]), 0.0f, 0.0, false});
                i += 7;
                pictures = true;
            }
            else if (a == "--stand-in-circle" && more(2) && !standIns.empty()) {  // RADIUS SECONDS: the last one goes round its place
                standIns.back().circle = std::stof(argv[i + 1]);
                standIns.back().period = std::stod(argv[i + 2]);
                i += 2;
            }
            else if (a == "--stand-in-hold" && !standIns.empty()) standIns.back().hold = true;  // the last one still, at that second of its move
            else if (a == "--pictures") pictures = true;  // no interface, no pointer of the window's (SessionHost::pictures)
            else if (a == "--camera-track" && more(1)) { cameraTrack = argv[++i]; pictures = true; }  // and the camera on a track (SessionHost::cameraTrack)
            else if (a == "--env" && more(1)) {  // a switch read from the environment, where a page has none to set
                const std::string pair = argv[++i];
                if (const std::size_t eq = pair.find('='); eq != std::string::npos && eq != 0) {
#ifdef _WIN32
                    _putenv_s(pair.substr(0, eq).c_str(), pair.substr(eq + 1).c_str());
#else
                    setenv(pair.substr(0, eq).c_str(), pair.substr(eq + 1).c_str(), 1);
#endif
                }
            }
            else if (a == "--movie" && more(1)) shows.push_back({false, argv[++i]});
            else if (a == "--unlocks" && more(1)) shows.push_back({true, argv[++i]});
            else if (a == "--no-movies") noMovies = true;
            else if (a == "--menu-2d") menu2d = true;
            else if (a == "--menu-tab" && more(1)) menuTab = argv[++i];
            else if (a == "--menu-setup" && more(1)) menuSetup = argv[++i];
            else if (a == "--menu-screen" && more(1)) menuScreen = argv[++i];
            else if (a == "--no-bloom") { host.bloom = false; forced.insert("graphics.bloom"); }
            else if (a == "--no-model-lighting") { host.modelLighting = 0; forced.insert("graphics.model_lighting"); }
            else if (a == "--model-lighting" && more(1)) {  // auto, off, light, full (graphics.model_lighting)
                const std::string level = argv[++i];
                host.modelLighting = level == "off" ? 0 : level == "light" ? 1 : level == "full" ? 2 : -1;
                forced.insert("graphics.model_lighting");
            }
            else if (a == "--no-vsync") { host.vsync = false; forced.insert("graphics.vsync"); }
            else if (a == "--no-rt-shadows") { host.rtShadows = false; forced.insert("graphics.rt_shadows"); }
            else if (a == "--no-wall-shadows") { host.wallShadows = false; forced.insert("graphics.wall_shadows"); }
            else if (a == "--rt-strength" && more(1)) { host.rtStrength = std::clamp(std::stof(argv[++i]), 0.0f, 8.0f); forced.insert("graphics.rt_strength"); }
            else if (a == "--rt-lights" && more(1)) { host.rtLights = std::clamp(std::stoi(argv[++i]), 1, 8); forced.insert("graphics.rt_lights"); }
            else if (a == "--rt-budget-ms" && more(1)) host.rtBudgetMs = std::max(1.0, std::stod(argv[++i]));
            else if (a == "--no-hd") { host.resourcePack.clear(); forced.insert("graphics.hd_textures"); }
            else if (a == "--resource-pack" && more(1)) { host.resourcePack = argv[++i]; forced.insert("graphics.hd_textures"); }
            else if (a == "--samples" && more(1)) { host.sampleCount = std::stoi(argv[++i]); forced.insert("graphics.msaa"); }
            else if (a == "--render-scale" && more(1)) { host.renderScale = std::clamp(std::stof(argv[++i]), 0.25f, 2.0f); forced.insert("graphics.render_scale"); }
            else if (a == "--hud") hud = true;
            else if (a == "--settings" && more(1)) settingsPath = argv[++i];
            else if (a == "--no-settings") settingsPath.clear();
            else if (a == "--capture" && more(1)) capturePath = argv[++i];
            else if (a == "--capture-after" && more(1)) captureAfter = std::uint32_t(std::max(1, std::stoi(argv[++i])));
            else if (a == "--capture-frames" && more(1)) captureFrames = std::uint32_t(std::max(1, std::stoi(argv[++i])));
            else if (a == "--capture-step" && more(1)) captureStep = std::uint32_t(std::max(1, std::stoi(argv[++i])));
            else { error = "unknown or incomplete argument " + a; return false; }
        }
        if (netHostPort != 0 && setup.level.empty() && loadPath.empty()) { error = "--host PORT needs --level NAME or --load FILE"; return false; }
        if (!netJoin.empty() && netJoin.rfind(':') == std::string::npos) { error = "--join HOST:PORT"; return false; }
        if (setup.level.empty() && netJoin.empty() && loadPath.empty()) menu = true;  // no level named: the menu, as a player starts
        if (viewW == 0 || viewH == 0) {
            error = "usage: native_play [--game DIR] [--level NAME | --menu] [options]";
            return false;
        }
        return true;
    }
};

// The game's folder when the command line names none: the remembered one or a usual install, else
// the shell's `ask` (its dialog; returns a folder gameFolderAt accepted, or empty when the player
// gives up). A folder found or chosen is remembered in the settings; one given by --game is not.
template <class Ask>
bool findGame(PlayerArguments& a, Ask ask) {
    if (!a.game.empty() && !a.chooseGame) return true;
    a.game = a.chooseGame ? std::string() : native_game::findGameFolder(a.settingsPath);
    if (a.game.empty()) a.game = ask();
    if (a.game.empty()) return false;
    std::string error;
    if (!native_game::rememberGameFolder(a.settingsPath, a.game, error)) std::fprintf(stderr, "NATIVE_SETTINGS %s\n", error.c_str());
    return true;
}


// The level menu (native_game/Menu.h) over an empty frame: the fonts and
// icons once, then the menu's
// interface every frame until a level is picked.
class LevelMenu {
public:
    // nullptr with `error` when the game's interface data cannot be loaded.
    // `options`: the Options screens (with the Mods tab), opened by the menu's button.
    static std::unique_ptr<LevelMenu> open(const dk2::data::DataFiles& files, native_game::CampaignProgress& campaign, bool allLevels,
                                           std::uint32_t viewW, std::uint32_t viewH, const native_game::Settings* settings,
                                           std::function<std::unique_ptr<dk2::ui::Screen>()> options, bool overScene, std::string& error) {
        std::unique_ptr<LevelMenu> m(new LevelMenu(files, campaign, allLevels, viewW, viewH, settings));
        // Over the 3D hall the session draws it (drawOver), into its own interface: no fonts or frame of the menu's.
        if (overScene) {
        } else if (!m->models_.init(dk2::data::readAll(files.path("Data/Meshes.WAD")), dk2::data::readAll(files.path("DK2TextureCache/EngineTextures.dir")),
                             dk2::data::readAll(files.path("DK2TextureCache/EngineTextures.dat")), error) ||
            !m->hud_.init(files, m->models_, m->ui_, error))
            return nullptr;
        native_world_camera::WorldCameraState camera;
        if (!overScene && (!native_world_camera::initialiseWorldCamera(0.5, 0.5, -1.0, viewW, viewH, camera) ||
                           !native_world_camera::composeWorldCamera(camera, m->camera_))) {
            error = "menu camera";
            return nullptr;
        }
        const std::vector<std::uint8_t> mb = dk2::data::readAll(files.path("Data/Text/Default/MBToUni.dat")),
                                        str = dk2::data::readAll(files.path("Data/Text/Default/Text.str"));
        m->text_.parse(mb.data(), mb.size(), str.data(), str.size());
        std::vector<std::string> levels;  // every <name>.kwd of the game and the mods
        for (const std::string& f : files.list("Data/editor/maps"))
            if (f.size() > 4 && (f.compare(f.size() - 4, 4, ".kwd") == 0 || f.compare(f.size() - 4, 4, ".KWD") == 0))
                levels.push_back(f.substr(0, f.size() - 4));
        LevelMenu* const self = m.get();
        m->menu_.emplace(std::move(levels), [self](const std::string& level) { return self->title(level); },
                         [self](const std::string& level) { return self->allLevels_ || self->campaign_.open(level); },
                         [self](const std::string& level) { return self->campaign_.won(level); });
        m->menu_->overScene = overScene;
        const auto word = [&](std::uint32_t id, std::string& to) { if (m->text_.size() > id && !m->text_[id].empty()) to = m->text_[id]; };
        word(1476, m->menu_->briefingTitle);  // Text.str: Mission Briefing, Main Objective, Sub Objective
        word(1408, m->menu_->mainObjective);
        word(1409, m->menu_->subObjective);
        if (options) m->menu_->onOptions = [self, options] { self->screens_.push(options()); };
        m->menu_->onLoad = [self] {
            native_game::ui::GameActions a;
            a.saves = native_game::listSaves;
            a.load = [self](const std::string& path) { self->loadPath_ = path; };
            a.remove = [](const std::string& path) { std::error_code ec; return std::filesystem::remove(path, ec); };
            self->screens_.push(native_game::ui::loadScreen(std::move(a)));
        };
        std::vector<native_game::MovieEntry> movies = native_game::movieEntries(m->files_, [self](const std::string& level) { return self->allLevels_ || self->campaign_.won(level); });
        if (!movies.empty()) {  // the game's folder has them
            native_game::ui::MovieWords words;
            word(93, words.title);  // Text.str: View Movies, Unavailable
            word(322, words.unavailable);
            m->menu_->moviesTitle = words.title;
            m->menu_->moviePictures = native_game::ui::moviePictures(movies);
            m->menu_->onMovies = [self, movies, words] {
                self->screens_.push(native_game::ui::moviesScreen(movies, words, [self](const std::string& movie) { self->movie_ = movie; }));
            };
        }
#ifndef __EMSCRIPTEN__  // a page has nowhere to quit to
        m->menu_->onQuit = [self] { self->quit_ = true; };
#endif
        m->menu_->word = [self](std::uint32_t id, const char* plain) { return self->text_.size() > id && !self->text_[id].empty() ? self->text_[id] : std::string(plain); };
        m->menu_->mapSize = [self](const std::string& level) {
            dk2::data::LevelData data;
            std::string ignored;
            return data.load(self->files_, level, ignored) ? std::pair<int, int>{data.width, data.height} : std::pair<int, int>{0, 0};
        };
        m->menu_->keepers = [self](const std::string& level) {  // the map's keepers (players 3 on), by name
            std::vector<std::string> names;
            dk2::data::LevelData data;
            std::string ignored;
            if (data.load(self->files_, level, ignored))
                for (const dk2::data::LevelPlayer& p : data.players) if (p.id >= 3) names.push_back(p.name.empty() ? "Keeper " + std::to_string(p.id - 2) : p.name);
            return names;
        };
        return m;
    }
    native_game::Menu& menu() { return *menu_; }
    void setTextDensity(float density) { ui_.setTextDensity(density); }
    bool quit() const { return quit_; }  // its Quit button was pressed
    // Over the 3D hall: one frame of the menu into the session's interface; take() what was picked.
    void drawOver(dk2::ui::Ui& ui) {
        if (screens_.open()) screens_.frame(ui, theme_, ui.pressed(dk2::ui::NavKey::Back) > 0);
        else if (std::optional<native_game::Menu::Choice> c = menu_->frame(ui)) picked_ = std::move(c);
    }
    std::optional<native_game::Menu::Choice> take() {
        std::optional<native_game::Menu::Choice> c = std::exchange(picked_, std::nullopt);
        if (!loadPath_.empty()) {  // a saved game picked
            c.emplace();
            c->save = std::exchange(loadPath_, std::string());
        }
        return c;
    }
    // Opens on a screen by name - options, load, join, net (the wait for a network game, as a picture) - as its buttons would (captures, checks).
    bool show(const std::string& screen) {
        if (screen == "options" && menu_->onOptions) menu_->onOptions();
        else if (screen == "load" && menu_->onLoad) menu_->onLoad();
        else if (screen == "movies" && menu_->onMovies) menu_->onMovies();
        else if (screen == "join") menu_->showJoin();
        else if (screen == "net") { menu_->netStatus = "Waiting for the other player on port 7777. 1 joined."; menu_->netAction = "Start with 2 players"; }
        else return false;
        return true;
    }
    bool busy() const { return screens_.open(); }  // Options (or Load) open over it
    std::string takeMovie() { return std::exchange(movie_, std::string()); }  // one picked to watch again
    void forgetInput(const DK2MInputState& input) { mouse_.forget(input); }  // what a movie over it was sent

    void resize(std::uint32_t viewW, std::uint32_t viewH) {
        viewW_ = viewW;
        viewH_ = viewH;
        uiScale_ = native_game::interfaceScale(viewH, settings_);
    }

    // One frame of the menu from this input: the player's choice once made,
    // else the frame to draw.
    std::optional<native_game::Menu::Choice> frame(const DK2MInputState& input, double now, native_game::GameSession::Frame& out) {
        mouse_.keys = true;  // the menu is walked with the keyboard too
        mouse_.feed(input, float(viewW_), float(viewH_), uiScale_, now, gestures_);
        ui_.begin({float(viewW_) / uiScale_, float(viewH_) / uiScale_}, uiScale_, {}, gestures_);
        std::optional<native_game::Menu::Choice> choice;
        menu_->loadArt(ui_);
        if (screens_.open()) {
            ui_.fill({0, 0, ui_.canvas().x, ui_.canvas().y}, dk2::ui::palette::black);
            screens_.frame(ui_, theme_, ui_.pressed(dk2::ui::NavKey::Back) > 0);
        } else {
            choice = menu_->frame(ui_);
        }
        // The game's hand over the menu, as over a level (the shells hide the system's pointer).
        if ((input.flags & DK2M_INPUT_CURSOR_VALID) != 0u) hud_.pointer(ui_, now);
        ui_.end();
        if (mouse_.buttons == 0) uiScale_ = native_game::interfaceScale(viewH_, settings_);  // a new Interface size, once its slider is let go
        if (!loadPath_.empty()) {  // a saved game picked
            choice.emplace();
            choice->save = std::exchange(loadPath_, std::string());
        }
        if (choice) return choice;
        bytes_.clear();
        std::uint32_t commands = 0;
        if (!texturesSent_) {  // once: the core keeps them
            bytes_ = models_.textureCommands();
            commands = models_.textureCommandCount();
            texturesSent_ = true;
        }
        native_game::writeUi(ui_.draw(), bytes_, commands);
        out.clear.header.type = DK2M_COMMAND_CLEAR;
        out.clear.header.size = sizeof out.clear;
        out.clear.alpha = 1.0f;
        out.camera = camera_;
        out.bytes = bytes_.data();
        out.size = bytes_.size();
        out.commands = commands;
        return std::nullopt;
    }

private:
    LevelMenu(const dk2::data::DataFiles& files, native_game::CampaignProgress& campaign, bool allLevels, std::uint32_t viewW,
              std::uint32_t viewH, const native_game::Settings* settings)
        : files_(files), campaign_(campaign), allLevels_(allLevels), viewW_(viewW), viewH_(viewH), settings_(settings),
          uiScale_(native_game::interfaceScale(viewH, settings)) {}

    // The level info's title text (id at +0x63B9, Text.str) where it reads as a campaign title;
    // levels 14-20, the secret levels and the pet dungeons hold other ids there, and go by their
    // briefing's land name (Hud::levelTitle). A map with neither: its file's name.
    std::string title(const std::string& level) const {
        const auto briefed = [&] {
            const std::string t = native_game::Hud::levelTitle(files_, level);
            return t.empty() ? level : t;
        };
        dk2::data::KwdFile info;
        std::string ignored;
        if (!info.load(files_.path("Data/editor/maps/" + level + ".kwd"), ignored)) return briefed();
        const dk2::data::KwdSection* s = info.section(220);
        if (s == nullptr || s->data.size() < 0x63BB) return briefed();
        const std::string& t = text_[dk2::data::le16(s->data.data() + 0x63B9)];
        return t.rfind("Level", 0) == 0 || t.rfind("Secret", 0) == 0 ? t : briefed();
    }

    const dk2::data::DataFiles& files_;
    native_game::CampaignProgress& campaign_;
    bool allLevels_;
    std::uint32_t viewW_, viewH_;
    const native_game::Settings* settings_;  // Interface size
    float uiScale_;
    native_game::CreatureModels models_;  // the texture stream for fonts and icons
    dk2::ui::Ui ui_;
    native_game::Hud hud_;                // fonts and the hand cursor
    dk2::data::StringTable text_;
    std::optional<native_game::Menu> menu_;
    dk2::ui::ScreenStack screens_;  // Options over the menu
    std::optional<native_game::Menu::Choice> picked_;  // over the hall: the level picked this frame
    std::string movie_;             // one picked in the Movies screen
    std::string loadPath_;          // a save picked in the Load screen
    bool quit_ = false;
    dk2::ui::Theme theme_;
    native_game::MouseGestures mouse_;
    std::vector<dk2::ui::Gesture> gestures_;
    DK2MCameraSetCommand camera_{};
    std::vector<std::uint8_t> bytes_;
    bool texturesSent_ = false;
};

// The game and what it plays with, from launch to quit.
class Player {
public:
    std::unique_ptr<HostCore> core;  // the shell makes it once it has a layer

    // A network game is stepped between frames too (GameSession::netStep), by a thread of this player's: a
    // window that is hidden or on a screen that is off gets a frame a second or none, and the other players
    // must not wait on that. The session is one thread's at a time: frame() and the rest hold `held_` while
    // they are in it - not while the core draws and waits for the screen.
    ~Player() {
        stepping_ = false;
        if (stepper_.joinable()) stepper_.join();
    }

    explicit Player(PlayerArguments a)
        : args_(std::move(a)), files_(args_.game), sounds_(audio_, files_), campaign_(native_game::userPath("campaign.txt")) {
        {  // the player's own maps folder (made on first run, with a word on what goes in)
            const std::string maps = native_game::userMapsDir();
            std::error_code ec;
            std::filesystem::create_directories(maps, ec);
            if (!std::filesystem::exists(maps + "/README.txt", ec))
                std::ofstream(maps + "/README.txt")
                    << "Put Dungeon Keeper 2 maps here: all the files of a map (NameMap.kld, NamePlayers.kld, NameThings.kld,\n"
                       "NameTriggers.kld, NameVariables.kld, Name.kwd ...), as they sit in the game's Data/editor/maps.\n"
                       "They show in the native game's menu; take them out to remove them. The game's own files are never touched.\n";
            files_.addFolder("Data/editor/maps", maps);
        }
        if (!args_.settingsPath.empty()) {  // the player's settings, under what the command line set
            std::string settingsError;
            if (!settings_.load(args_.settingsPath, settingsError)) std::fprintf(stderr, "NATIVE_SETTINGS %s\n", settingsError.c_str());
        }
        const auto mine = [&](const char* key) { return !args_.forced.count(key); };
        if (mine("graphics.bloom")) args_.host.bloom = settings_.on("graphics.bloom");
        if (mine("graphics.vsync")) args_.host.vsync = settings_.on("graphics.vsync");
        if (mine("graphics.rt_shadows")) args_.host.rtShadows = settings_.on("graphics.rt_shadows");
        if (mine("graphics.wall_shadows")) args_.host.wallShadows = settings_.on("graphics.wall_shadows");
        if (mine("graphics.rt_strength")) args_.host.rtStrength = settings_.get("graphics.rt_strength");
        if (mine("graphics.rt_lights")) args_.host.rtLights = int(settings_.get("graphics.rt_lights"));
        if (mine("graphics.render_scale")) args_.host.renderScale = settings_.get("graphics.render_scale");
        if (mine("graphics.model_lighting")) args_.host.modelLighting = int(settings_.meaning("graphics.model_lighting"));
        if (mine("graphics.msaa")) args_.host.sampleCount = int(settings_.meaning("graphics.msaa"));
        if (mine("graphics.hd_textures") && !settings_.on("graphics.hd_textures")) args_.host.resourcePack.clear();
        if (mine("graphics.original_shadows")) args_.shadowLevel = int(settings_.meaning("graphics.original_shadows"));
        if (mine("game.speed")) args_.setup.speed = settings_.get("game.speed");
        {  // the mods: found, the ones on for this run, a new game's
            std::vector<std::string> roots = args_.modRoots;
            roots.push_back(native_game::userModsDir());
            mods_ = native_game::scanMods(roots);
            on_ = native_game::withRequired(mods_, args_.modsForced ? args_.modNames : settings_.mods);
            for (const std::string& name : on_)
                if (!native_game::findMod(mods_, name)) std::fprintf(stderr, "NATIVE_MODS unknown mod %s\n", name.c_str());
            baseRenderConfigs_ = args_.renderConfigs;
            baseGameConfigs_ = args_.setup.gameConfigs;
            for (const native_game::ModInfo& m : mods_)
                if (m.textures && on(m.name)) args_.host.modTextures.push_back(m.dir + "/textures");
            newGameMods();
            renderMods();
        }
        if (args_.sound && !audio_.start()) std::fprintf(stderr, "NATIVE_AUDIO no output: silent\n");
        layer_.lighting = true;
        layer_.streamDrawsTerrain = false;  // the World stream holds actors only
        layer_.uploadOnce = true;           // the core keeps every texture it was sent
        native_render_config::RenderSettings presentation;  // [audio] and [relief] of the files the render layer reads
        std::string error;
        for (const char* path : layer_.configs)
            if (!native_render_config::overlay(path, presentation, error)) std::fprintf(stderr, "NATIVE_RENDER_CONFIG %s\n", error.c_str());
        args_.host.relief = presentation.relief;
        // Names find a texture's replacement, and its relief map. Kept on once wanted: a mod turned on later.
        layer_.textureNames = !args_.host.resourcePack.empty() || !args_.host.modTextures.empty() || presentation.relief.on() ||
                              std::any_of(mods_.begin(), mods_.end(), [](const native_game::ModInfo& m) { return m.render; });
        audioBase_ = presentation.audio;
        sounds_.configure(audio());
        if (args_.music) sounds_.music(presentation.audio.musicTrack, audio().music);
    }

    // A setting changed on the Options screen: saved, and applied where it
    // takes effect now (the rest at the next level or start, Settings.h).
    void settingChanged(const std::string& key) {
        std::string error;
        if (!args_.settingsPath.empty() && !settings_.save(args_.settingsPath, error)) std::fprintf(stderr, "NATIVE_SETTINGS %s\n", error.c_str());
        const float v = settings_.get(key);
        if (key == "graphics.bloom" && core) core->setBloom(v != 0);
        else if (key == "graphics.vsync" && core) core->setVsync(v != 0);
        else if (key == "graphics.rt_shadows" && core) core->setRtShadows(v != 0);
        else if (key == "graphics.wall_shadows" && core) core->setWallShadows(v != 0);
        else if (key == "graphics.rt_strength" && core) core->setRtStrength(v);
        else if (key == "graphics.rt_lights" && core) core->setRtLights(int(v));
        else if (key == "graphics.render_scale" && core) core->setRenderScale(v);
        else if (key == "graphics.model_lighting" && core) core->setModelLighting(int(settings_.meaning(key)));
        else if (key == "graphics.original_shadows") args_.shadowLevel = int(settings_.meaning(key));
        else if (key.rfind("audio.", 0) == 0) sounds_.configure(audio());
        else if (key == "interface.dungeon_panel" && session_) session_->showDungeons(v != 0);
        else if (key == "mods") {  // graphics: the lighting now; gameplay: the next new game
            on_ = native_game::withRequired(mods_, settings_.mods);
            if (on_ != settings_.mods) {  // what a mod turned on requires is on too, and shown so
                settings_.mods = on_;
                if (!args_.settingsPath.empty() && !settings_.save(args_.settingsPath, error)) std::fprintf(stderr, "NATIVE_SETTINGS %s\n", error.c_str());
            }
            menuStale_ = menu_ != nullptr;  // the level list and the sides: their maps and factions
            renderMods();
            std::string relightError;
            if (session_ && !session_->reloadLighting(layer_.configs, relightError))
                std::fprintf(stderr, "NATIVE_MODS %s\n", relightError.c_str());
            native_render_config::RenderSettings presentation;  // [relief]: the host's maps now
            for (const char* path : layer_.configs) native_render_config::overlay(path, presentation, relightError);
            if (core) core->setRelief(presentation.relief);
        }
        else if (key == "game.speed") {
            args_.setup.speed = v;
            if (session_) session_->setSpeed(v);
        }
    }

    const PlayerArguments& arguments() const { return args_; }

    // The game as it stands, to the "autosave" slot (the iPad going to the
    // background: the system may end the app while it is away). False with no
    // game running or a failed write.
    bool autosave() {
        const std::lock_guard<std::recursive_mutex> hold(held_);
        if (!session_) return false;
        std::string error;
        const bool saved = session_->save(native_game::savePath("autosave"), error);
        std::fprintf(stderr, "NATIVE_SAVE autosave %s\n", saved ? "ok" : error.c_str());
        return saved;
    }

    // The level asked for, or the menu. Needs no core: a level that cannot be
    // loaded is a plain error before any window.
    bool start(std::string& error) {
        const std::lock_guard<std::recursive_mutex> hold(held_);
#ifndef __EMSCRIPTEN__
        if (!stepper_.joinable()) {
            stepping_ = true;
            stepper_ = std::thread([this] {
                while (stepping_) {
                    std::this_thread::sleep_for(std::chrono::milliseconds(5));
                    const std::lock_guard<std::recursive_mutex> step(held_);
                    if (session_) session_->netStep(std::chrono::duration<double>(Clock::now() - clock_).count());
                }
            });
        }
#endif
        session_.reset();  // the last level ends before the next loads
        if (!std::exchange(greeted_, true)) {  // this run's first start: the logo and the intro, where the menu is what opens
            films_.assign(args_.shows.begin(), args_.shows.end());
            const bool plain = args_.setup.level.empty() && args_.loadPath.empty() && args_.netJoin.empty() && args_.capturePath.empty() && args_.inputScript.empty() &&
                               args_.menuTab.empty() && args_.menuSetup.empty() && args_.menuScreen.empty();
            if (films_.empty() && plain && !args_.noMovies && settings_.on("interface.intro_movies")) films_ = {{false, "BullfrogIntro"}, {false, "INTRO"}};
        }
        if (!films_.empty()) return startAfter_ = true;  // frame() plays them, then starts what was asked for
        if (!args_.loadPath.empty()) {  // --load: the first thing played
            if (!takeSave(std::exchange(args_.loadPath, std::string()), error)) return false;
        }
        if (!netFromArguments(error)) return false;
        clock_ = statsStart_ = Clock::now();
        if (args_.setup.level.empty()) {
            useData(on_);  // the mods' maps in the list
            // The menu in the game's own hall where the data has it and the player has not turned it off:
            // the hall is a level drawn by a session (SessionSetup::frontEnd), the menu over it.
            std::error_code ec;
            const bool hall = !args_.menu2d && settings_.get("interface.front_end_3d") != 0 &&
                              std::filesystem::is_regular_file(files_.path("Data/editor/maps/FrontEnd3DLevel.kwd"), ec);
            menu_ = LevelMenu::open(files_, campaign_, args_.allLevels, args_.viewW, args_.viewH, &settings_, [this] { return options(); }, hall, error);
            if (std::ifstream last(args_.settingsPath + ".last-join"); menu_ && !args_.settingsPath.empty() && last) std::getline(last, menu_->menu().joinAddress);  // the game last joined
            if (menu_ && hall) {
                native_game::SessionSetup setup;
                setup.level = "FrontEnd3DLevel";
                setup.frontEnd = true;
                setup.fog = false;
                native_game::SessionHost host{files_, sounds_, campaign_, layer_, args_.viewW, args_.viewH, args_.shadowLevel, false, args_.inputScript, &settings_,
                                              [this](const std::string& key) { settingChanged(key); }, mods_, {}};
                host.frontEndUi = [this](dk2::ui::Ui& ui, double) { if (menu_) menu_->drawOver(ui); };
                host.fingers = args_.fingers;
                host.briefed = false;
                host.conquered = std::exchange(conquered_, std::string());
                std::string why;
                session_ = native_game::GameSession::start(host, setup, std::nullopt, why);
                if (!session_) {  // the plain menu instead
                    std::fprintf(stderr, "NATIVE_MENU no 3D hall (%s): the plain menu\n", why.c_str());
                    menu_ = LevelMenu::open(files_, campaign_, args_.allLevels, args_.viewW, args_.viewH, &settings_, [this] { return options(); }, false, error);
                    if (std::ifstream last(args_.settingsPath + ".last-join"); menu_ && !args_.settingsPath.empty() && last) std::getline(last, menu_->menu().joinAddress);  // the game last joined
                } else {
                    session_->setTextDensity(density_);
                    if (std::exchange(toMap_, false)) menu_->menu().toMap();
                    menu_->menu().briefing = [this](const std::string& level) { return native_game::Hud::briefing(files_, level); };
                    menu_->menu().narrate = [this](const std::string& level, bool on) {  // the Mentor's line for a level about to be played
                        sounds_.clearSpeech();
                        dk2::data::LevelData data;
                        std::string ignored;
                        if (!on || !data.load(files_, level, ignored) || data.info.size() < 0x640B) return;
                        // The level's own lines, from one: before it, won, lost (level 3: 1206, 1207, 1208; the secrets and pet
                        // dungeons have none). advisor() counts from nothing, as Speech.str does.
                        if (const std::uint16_t said = dk2::data::le16(data.info.data() + 0x6409); said != 0) sounds_.advisor(std::uint32_t(said) - 1);
                    };
                    menu_->menu().flying = [this] { return session_ != nullptr && session_->frontEndFlying(); };
                    menu_->menu().mapSpot = [this](const std::string& level, dk2::ui::Vec2& at) {
                        return session_ != nullptr && !session_->frontEndFlying() && session_->frontEndSpot(level, at);
                    };
                    menu_->menu().mapLand = [this](dk2::ui::Vec2 at) {
                        return session_ != nullptr && !session_->frontEndFlying() ? session_->frontEndLand(at) : std::string();
                    };
                }
            }
            if (menu_) menu_->menu().factions = [this] {  // the sides of the mods a new game would have
                newGameMods();
                dk2::game::GameOverrides o;
                std::string ignored;
                for (const std::string& config : args_.setup.gameConfigs) native_game::loadGameConfig(config, o, ignored);
                std::vector<std::pair<std::string, std::string>> out;
                for (const dk2::game::GameOverrides::Faction& f : o.factions) out.push_back({f.name, f.title});
                return out;
            };
            if (menu_) menu_->setTextDensity(density_);
            if (menu_ && !menuShown_) {  // this run's first menu: where the command line opens it
                menuShown_ = true;
                if ((!args_.menuTab.empty() && !menu_->menu().showKind(args_.menuTab)) ||
                    (!args_.menuSetup.empty() && !menu_->menu().showSetup(args_.menuSetup)) ||
                    (!args_.menuScreen.empty() && !menu_->show(args_.menuScreen))) {
                    error = "no such menu tab, map or screen (--menu-tab campaign|secret|pet|skirmish|custom, --menu-setup MAP, --menu-screen options|load|movies)";
                    return false;
                }
            }
            return menu_ != nullptr;
        }
        if (pendingLoad_) loadedMods();  // a save's mods by name, found where they are now
        useData(args_.setup.mods);  // the game's own (a loaded one's: its save's)
        native_game::SessionHost host{files_,       sounds_,          campaign_,  layer_,           args_.viewW,
                                      args_.viewH,  args_.shadowLevel, args_.menu, args_.inputScript, &settings_,
                                      [this](const std::string& key) { settingChanged(key); }, mods_, {}};
        host.briefed = briefed_;
        host.fingers = args_.fingers;
        host.pictures = args_.pictures;
        host.cameraTrack = args_.cameraTrack;
        host.standIns = args_.standIns;
        // The mods' own pictures: those on in this run, and the game's own mods too - a loaded game's, or a
        // network game's host's - whose rooms and creatures need their icons whatever is switched on here.
        std::vector<std::string> pictured = on_;
        for (const std::string& name : args_.setup.mods)
            if (std::find(pictured.begin(), pictured.end(), name) == pictured.end()) pictured.push_back(name);
        for (auto it = pictured.rbegin(); it != pictured.rend(); ++it)  // a later mod's picture wins
            if (const native_game::ModInfo* m = native_game::findMod(mods_, *it); m && m->textures) host.imageDirs.push_back(m->dir + "/textures");
        session_ = native_game::GameSession::start(host, args_.setup, std::move(pendingLoad_), error);
        args_.setup.netLinks.clear();  // a network game is that one session's: the next level is one's own
        args_.setup.netListener.reset();
        args_.setup.netSides = 0;
        pendingLoad_.reset();
        if (session_) session_->setTextDensity(density_);
        return session_ != nullptr;
    }

    // The view's size in points, whenever it changes: the game composes for it.
    void resize(std::uint32_t viewW, std::uint32_t viewH) {
        if (viewW == 0 || viewH == 0 || (viewW == args_.viewW && viewH == args_.viewH)) return;
        const std::lock_guard<std::recursive_mutex> hold(held_);
        args_.viewW = viewW;
        args_.viewH = viewH;
        if (menu_) menu_->resize(viewW, viewH);
        if (session_) session_->resize(viewW, viewH);
    }
    // The frame's height in pixels, beside resize(): where it is finer than the view's points (a
    // Retina window, a capture) the interface's text is drawn from the font that many times larger.
    void pixels(std::uint32_t pixelsH) {
        const std::lock_guard<std::recursive_mutex> hold(held_);
        density_ = args_.viewH ? std::max(1.0f, float(pixelsH) / float(args_.viewH)) : 1.0f;
        if (menu_) menu_->setTextDensity(density_);
        if (session_) session_->setTextDensity(density_);
    }

    // A finger (a touch shell), x and y 0..1 of the view from the top left:
    // a level takes it as a touch (taps, drags, two-finger pan and pinch);
    // the level menu as a mouse (a press held at least one frame).
    void touch(std::uint32_t id, dk2::ui::Phase phase, float x, float y) {
        const std::lock_guard<std::recursive_mutex> hold(held_);
        if (film_ || unlocks_) {
            if (phase == dk2::ui::Phase::Began) film_ ? film_->skip() : unlocks_->skip();
            return;
        }
        if (session_) { session_->touch(id, phase, x, y); return; }
        finger_ = {x, y};
        if (phase == dk2::ui::Phase::Began) { fingerDown_ = true; fingerShown_ = false; }
        if (phase == dk2::ui::Phase::Ended || phase == dk2::ui::Phase::Cancelled) fingerUp_ = true;
        fingerUsed_ = true;
    }

    // One frame from this input. False when the run is over: with `error`
    // empty it ended (the capture is written, there is no level to go on to).
    bool frame(DK2MInputState input, std::string& error) {
        using native_game::GameSession;
        std::unique_lock<std::recursive_mutex> hold(held_);
        if (menu_ && fingerUsed_) {  // the menu's mouse is the finger
            input.cursor_x = finger_.x;
            input.cursor_y = finger_.y;
            input.flags |= DK2M_INPUT_CURSOR_VALID | DK2M_INPUT_ACTIVE;
            if (fingerUp_ && fingerShown_) { fingerDown_ = fingerUp_ = false; }  // up only once the down was seen
            input.buttons = fingerDown_ ? 1u : 0u;
            fingerShown_ = fingerShown_ || fingerDown_;
        }
        // The game leaves its shadow decals out while the core traces.
        input.flags = core->tracesShadows() ? input.flags | DK2M_INPUT_RT_SHADOWS : input.flags & ~std::uint32_t(DK2M_INPUT_RT_SHADOWS);
        input.flags = core->posesClips() ? input.flags | DK2M_INPUT_POSES_CLIPS : input.flags & ~std::uint32_t(DK2M_INPUT_POSES_CLIPS);
        input.flags = core->shadowsWalls() ? input.flags | DK2M_INPUT_WALL_SHADOWS : input.flags & ~std::uint32_t(DK2M_INPUT_WALL_SHADOWS);
        input.flags = core->posesSkins() ? input.flags | DK2M_INPUT_POSES_SKINS : input.flags & ~std::uint32_t(DK2M_INPUT_POSES_SKINS);
        input.flags = core->drawsShadowMasks() ? input.flags | DK2M_INPUT_DRAWS_SHADOW_MASKS : input.flags & ~std::uint32_t(DK2M_INPUT_DRAWS_SHADOW_MASKS);
        // DK2_FIXED_FRAME_MS=N (captures): every frame N ms of the game's time, whatever the clock - a series of
        // pictures the same from run to run, one term switched off against another.
        static const double fixedMs = [] { const char* v = std::getenv("DK2_FIXED_FRAME_MS"); return v != nullptr ? std::atof(v) : 0.0; }();
        const double now = fixedMs > 0.0 ? double(frames_) * fixedMs / 1000.0 : std::chrono::duration<double>(Clock::now() - clock_).count();
        if (fixedMs > 0.0) audio_.renderTo(now);  // DK2_AUDIO_FILE: the sound of the frames so far, in the pictures' time
        const double t0 = threadCpuMs();
        GameSession::Frame out;
        bool filmed = false;
        if (film_ || unlocks_ || !films_.empty()) {
            filmed = film(input, now, out);
            if (!filmed) return !std::exchange(startAfter_, false) || start(error);
        }
        if (menu_ && !filmed && menuStale_ && !menu_->busy()) {  // the mods changed: the menu again, once Options closes
            menuStale_ = false;
            if (!start(error)) return false;
        }
        if (filmed) {  // a movie has the whole screen
        } else if (menu_) {
            if (menu_->quit()) return false;  // the run is over, as a level's Quit
            std::optional<native_game::Menu::Choice> choice;
            if (session_) {  // the hall: its camera to the view of what the menu shows, the menu drawn in the session's frame
                using V = native_game::GameSession::HallView;
                static constexpr V kViews[] = {V::Table, V::FirstLeft, V::SecondLeft, V::FirstRight, V::SecondRight};  // My Pet Dungeon: the barred bay
                session_->frontEndGo(menu_->busy() || menu_->menu().home() ? V::Entry : menu_->menu().briefingOpen() && menu_->menu().kind() == 0 ? V::Briefing : kViews[std::clamp(menu_->menu().kind(), 0, 4)], now);
                session_->frontEndPoint(menu_->menu().pointed());
                session_->input(input, kHostSession, now);
                choice = menu_->take();
            } else {
                choice = menu_->frame(input, now, out);
            }
            if (const std::string movie = menu_->takeMovie(); !movie.empty()) films_.push_back({false, movie});  // over the menu, from the next frame on
            if (choice && !choice->save.empty() && menu_->menu().loadForTwo) {  // a saved game hosted for two: the menu waits as for a new one
                menu_->menu().loadForTwo = false;
                std::string why;
                netHosting_.emplace();
                netHosting_->wanted = dk2::net::kMaxSides - 1;  // (the player starts it sooner: "Start with N players")
                if (takeSave(choice->save, why)) {
                    netHostContent_ = netContent();
                    netHosting_->save = fileBytes(choice->save);
                    netWaiting_ = "Waiting for players to go on with the saved game. They join at " +
                                  (dk2::net::Socket::ownAddress().empty() ? std::string("this machine's address") : dk2::net::Socket::ownAddress()) + ".";
                }
                if (why.empty() && netHosting_->listen(native_game::kNetPort, why)) menu_->menu().netStatus = netWaiting_;
                else { menu_->menu().netStatus = "Not hosted: " + why + "."; netHosting_.reset(); pendingLoad_.reset(); }
            } else if (choice && !choice->save.empty()) {
                native_game::SaveGame load;
                if (!load.read(choice->save, error)) return false;
                args_.setup.restore(load.setup);
                args_.setup.level = load.level;
                pendingLoad_ = std::move(load);
                std::fprintf(stderr, "NATIVE_MENU load %s\n", choice->save.c_str());
                menu_.reset();
                return start(error);
            } else if (choice && !choice->netJoin.empty()) {  // a game for two, joined: the host says what is played
                const std::size_t colon = choice->netJoin.rfind(':');
                const std::string host = choice->netJoin.substr(0, colon);
                const int port = colon == std::string::npos ? 0 : std::atoi(choice->netJoin.c_str() + colon + 1);
                std::string why;
                native_game::NetContent theirs;
                std::string save;
                bool in = native_game::joinNetGame(args_.setup, theirs, save, host, std::uint16_t(port > 0 ? port : native_game::kNetPort), why);
                if (in) native_game::answerNetGame(args_.setup, in = netGuestSave(save, why) && netGuestContent(theirs, why), why);
                if (!in) {
                    args_.setup.netLinks.clear();
                    pendingLoad_.reset();
                    menu_->menu().netStatus = "Not joined: " + why + ".";
                } else {  // in: the host gives the word to begin when its players are there
                    if (!args_.settingsPath.empty()) std::ofstream(args_.settingsPath + ".last-join") << choice->netJoin << "\n";  // put in again next time
                    std::fprintf(stderr, "NATIVE_NET joined %s: %s\n", choice->netJoin.c_str(), args_.setup.level.c_str());
                    netJoined_ = true;
                    menu_->menu().netStatus = "Joined: " + args_.setup.level + ". Waiting for the host to start the game.";
                }
            } else if (choice) {
                args_.setup.level = choice->level;
                args_.setup.skirmish = args_.setup.allRooms = args_.setup.allComputers = choice->skirmish;
                args_.setup.aiLevel = choice->aiLevel;
                args_.setup.computers.clear();
                args_.setup.aiLevels = choice->aiLevels;
                args_.setup.teams = choice->teams;
                args_.setup.factions = choice->factions;
                args_.setup.startGold = choice->startGold;
                args_.setup.seed = choice->seed;  // 0: a new game, its own
                if (choice->netHost) {  // a game for two, hosted: the menu waits with the player until the other has come
                    netHosting_.emplace();
                netHosting_->wanted = dk2::net::kMaxSides - 1;  // (the player starts it sooner: "Start with N players")
                    netHostContent_ = netContent();
                    std::string why;
                    netWaiting_ = "Waiting for players. They join at " +
                                  (dk2::net::Socket::ownAddress().empty() ? std::string("this machine's address") : dk2::net::Socket::ownAddress()) + ".";
                    if (netHosting_->listen(native_game::kNetPort, why)) menu_->menu().netStatus = netWaiting_;
                    else { menu_->menu().netStatus = "Not hosted: " + why + "."; netHosting_.reset(); }
                } else {
                    newGameMods();
                    briefed_ = choice->briefed;
                    std::fprintf(stderr, "NATIVE_MENU %s%s\n", choice->level.c_str(), choice->skirmish ? " (skirmish)" : "");
                    menu_.reset();
                    return start(error);
                }
            }
            if (menu_->menu().netCancelled) {  // given up (or told why not): the menu again
                menu_->menu().netCancelled = false;
                menu_->menu().netStatus.clear();
                menu_->menu().netAction.clear();
                netHosting_.reset();
                netJoined_ = false;
                args_.setup.netLinks.clear();
                pendingLoad_.reset();
            }
            if (netJoined_) {  // a guest, in: the host's word to begin
                const int word = native_game::startedNetGame(args_.setup);
                if (word > 0) {
                    netJoined_ = false;
                    menu_.reset();
                    return start(error);
                }
                if (word < 0) {
                    netJoined_ = false;
                    args_.setup.netLinks.clear();
                    pendingLoad_.reset();
                    menu_->menu().netStatus = "The host has gone.";
                }
            }
            if (netHosting_) {
                // The host: the game starts when it says so (with those who have joined), or when the level's
                // seats are full.
                const bool go = std::exchange(menu_->menu().netActed, false) && netHosting_->begin(args_.setup);
                if (go || netHosting_->met(args_.setup, netHostContent_)) {
                    netHosting_.reset();
                    menu_->menu().netAction.clear();
                    std::fprintf(stderr, "NATIVE_NET hosting %s for %u players\n", args_.setup.level.c_str(), args_.setup.netSides);
                    menu_.reset();
                    return start(error);
                }
                const std::size_t in = netHosting_->guests.size();
                menu_->menu().netAction = in == 0 ? std::string() : "Start with " + std::to_string(in + 1) + " players";
                menu_->menu().netStatus = netWaiting_ + (in == 0 ? "" : " " + std::to_string(in) + " joined.") +
                                          (netHosting_->last.empty() ? "" : " The last to come could not join: " + netHosting_->last + ".");
            }
            if (session_ && !session_->frame(kHostSession, now, out, error)) return false;
        } else {
            const GameSession::Flow flow = session_->input(input, kHostSession, now).flow;
            if (flow != GameSession::Flow::Running) {  // the level is over: what comes next
                if (flow == GameSession::Flow::Quit || (flow == GameSession::Flow::Menu && !args_.menu)) return false;
                if (flow == GameSession::Flow::Menu) {
                    conquered_ = session_->conquered();
                    toMap_ = !session_->setup().skirmish && campaign_.inCampaign(session_->setup().level);
                }
                args_.setup = session_->setup();  // a loaded game's own
                args_.setup.level = flow == GameSession::Flow::Menu ? std::string() : session_->nextLevel();
                if (flow == GameSession::Flow::NextLevel) briefed_ = false;
                pendingLoad_ = session_->takeLoad();
                // Won and left for the map or the next land, not to be played again: what it gives and its movie
                // first, as the original.
                if (const std::string won = session_->wonLevel(); !args_.noMovies && !pendingLoad_ && args_.setup.level != won) {
                    if (!native_game::unlocksOf(files_, won).empty()) films_.push_back({true, won});
                    if (const std::string movie = native_game::movieAfter(won); !movie.empty()) films_.push_back({false, movie});
                }
                sounds_.clearSpeech();  // the last level's voice ends with it
                return start(error);
            }
            if (!session_->frame(kHostSession, now, out, error)) return false;
        }
        const double t1 = threadCpuMs();
        if (args_.saveAfter != 0 && session_ && ++savedFrames_ == args_.saveAfter) {  // --save-after
            std::string why;
            std::fprintf(stderr, "NATIVE_SAVE %s: %s\n", args_.savePath.c_str(), session_->save(args_.savePath, why) ? "saved" : why.c_str());
        }
        // The picture(s): one at --capture-after, or a series of --capture-frames, --capture-step frames apart, as
        // <name>_00.png, _01 ... (a move looked at frame by frame); the player stops after the last.
        ++frames_;
        const std::uint32_t since = frames_ >= args_.captureAfter ? frames_ - args_.captureAfter : 0;
        const bool capture = !args_.capturePath.empty() && frames_ >= args_.captureAfter && since % args_.captureStep == 0 &&
                             since / args_.captureStep < args_.captureFrames;
        const bool lastCapture = capture && since / args_.captureStep + 1 == args_.captureFrames;
        std::string capturePath = args_.capturePath;
        if (capture && args_.captureFrames > 1) {
            char number[16];
            std::snprintf(number, sizeof number, "_%02u", unsigned(since / args_.captureStep));
            const std::size_t dot = capturePath.rfind('.');
            capturePath.insert(dot == std::string::npos || dot < capturePath.find_last_of('/') + 1 ? capturePath.size() : dot, number);
        }
        hold.unlock();  // the frame is built: drawing it, and waiting for the screen, is not the session's time
        // DK2_FRAME_NAP_MS=N: every frame waits N ms more here, as a hidden window's does for the screen (checks:
        // a network game must keep its pace with one player's frames a second apart).
        static const int nap = [] { const char* v = std::getenv("DK2_FRAME_NAP_MS"); return v != nullptr ? std::atoi(v) : 0; }();
        if (nap > 0) std::this_thread::sleep_for(std::chrono::milliseconds(nap));
        if (!core->submit(out.clear, out.camera, out.bytes, out.size, out.commands, args_.viewW, args_.viewH,
                          capture ? capturePath.c_str() : nullptr)) {
            error = capture ? "capture failed: " + capturePath : "the host core could not draw the frame";
            if (const std::string lost = core->lostReason(); !lost.empty()) error = lost;
            return false;
        }
        // DK2_FRAME_TIMES=path: every frame's time on the wall clock (ms from the last one's end to this one's), a
        // line each - for measuring a scene's worst frames, which the averages of NATIVE_PLAY do not show.
        static std::FILE* const times = [] { const char* v = std::getenv("DK2_FRAME_TIMES"); return v != nullptr ? std::fopen(v, "w") : nullptr; }();
        if (times != nullptr) {
            const Clock::time_point end = Clock::now();
            if (frameEnd_ != Clock::time_point{}) std::fprintf(times, "%.3f\n", std::chrono::duration<double, std::milli>(end - frameEnd_).count());
            frameEnd_ = end;
            if (lastCapture) std::fflush(times);
        }
        gameMs_ += t1 - t0;
        submitMs_ += threadCpuMs() - t1;
        if ((++statsFrames_ == 600 && native_game::statsOn()) || lastCapture) report();
        return !lastCapture;
    }

    void report() {
        const double seconds = std::chrono::duration<double>(Clock::now() - statsStart_).count();
        if (statsFrames_ != 0 && seconds > 0)
            std::fprintf(stderr, "NATIVE_PLAY {\"frames\":%u,\"fps\":%.1f,\"game_cpu_ms\":%.2f,\"submit_cpu_ms\":%.2f,\"rt_shadows\":%s}\n",
                         statsFrames_, statsFrames_ / seconds, gameMs_ / statsFrames_, submitMs_ / statsFrames_,
                         core && core->tracesShadows() ? "true" : "false");
        statsStart_ = Clock::now();
        statsFrames_ = 0;
        gameMs_ = submitMs_ = 0;
    }

private:
    using Clock = std::chrono::steady_clock;
    static constexpr std::uint32_t kHostSession = 1;  // one core for the whole run
    Clock::time_point frameEnd_{};  // DK2_FRAME_TIMES
    std::string conquered_;         // the level just won, for the hall to show
    bool briefed_ = false;          // the level being played had its briefing in the hall
    bool toMap_ = false;            // the hall after a campaign level opens at the campaign's map

    static double threadCpuMs() {  // this thread's CPU time: waiting for the display does not count
        timespec t{};
        clock_gettime(CLOCK_THREAD_CPUTIME_ID, &t);
        return double(t.tv_sec) * 1e3 + double(t.tv_nsec) * 1e-6;
    }

    bool on(const std::string& name) const { return std::find(on_.begin(), on_.end(), name) != on_.end(); }

    // The movies waiting, one after another: a frame of the one on. False once there is none left; one that cannot
    // be played is passed over.
    bool film(const DK2MInputState& input, double now, native_game::GameSession::Frame& out) {
        for (;;) {
            if (!film_ && !unlocks_) {
                if (films_.empty()) {  // the menu under them goes on from where it was left, and never sees what they were sent
                    if (filmsFrom_ >= 0) clock_ += std::chrono::duration_cast<Clock::duration>(std::chrono::duration<double>(now - filmsFrom_));
                    filmsFrom_ = -1;
                    if (menu_) menu_->forgetInput(input);
                    if (session_) session_->forgetInput(input);
                    return false;
                }
                std::string why;
                if (filmsFrom_ < 0) filmsFrom_ = now;
                sounds_.hush();
                const PlayerArguments::Show show = films_.front();
                films_.pop_front();
                if (show.unlocks) unlocks_ = native_game::UnlockScene::open(files_, show.name, sounds_, &settings_, why);
                else film_ = native_game::MoviePlayer::open(files_, show.name, audio_, why);
                if (!film_ && !unlocks_) { std::fprintf(stderr, "NATIVE_MOVIE %s\n", why.c_str()); continue; }
            }
            if (film_ ? film_->frame(input, now, args_.viewW, args_.viewH, out) : unlocks_->frame(input, now, args_.viewW, args_.viewH, density_, out)) return true;
            film_.reset();
            unlocks_.reset();
        }
    }

    // A new game takes the gameplay and content mods that are on now (its
    // save keeps them by name; the configs by path).
    // A saved game to start from: its setup and level, the file kept to be loaded (and sent to a guest).
    bool takeSave(const std::string& path, std::string& error) {
        native_game::SaveGame load;
        if (!load.read(path, error)) return false;
        args_.setup.restore(load.setup);
        args_.setup.level = load.level;
        pendingLoad_ = std::move(load);
        pendingLoadPath_ = path;
        return true;
    }
    static std::string fileBytes(const std::string& path) {
        std::ifstream f(path, std::ios::binary);
        return std::string(std::istreambuf_iterator<char>(f), {});
    }
    // A game over the network: what shapes this side's game (NetGame.h) - the mods a new game has on that
    // change it (a saved game's: its own), and the command line's game configs.
    native_game::NetContent netContent() {
        if (pendingLoad_) loadedMods();
        else newGameMods();
        native_game::NetContent c = native_game::netContentOf(mods_, args_.setup.mods, baseGameConfigs_);
        useData(args_.setup.mods);  // the game's own data, its mods' files over the original's
        c.data = native_game::netDataOf(files_, args_.setup.level);
        return c;
    }
    // The guest's side: the host's mods on for this game in place of its own of that kind (its look-only
    // ones stay). False with why: one it has not, or not the same one.
    bool netGuestContent(const native_game::NetContent& theirs, std::string& why) {
        if (!native_game::netTakeContent(mods_, baseGameConfigs_, theirs, args_.setup, why)) return false;
        useData(args_.setup.mods);  // as the game will have it: the host's mods' files over this machine's
        return native_game::netSameData(native_game::netDataOf(files_, args_.setup.level), theirs.data, why);
    }
    // The guest's side: the saved game the host goes on with, kept as this side's own file and taken up.
    bool netGuestSave(const std::string& save, std::string& error) {
        if (save.empty()) return true;
        const std::string path = native_game::savePath("joined game");
        std::error_code ec;
        std::filesystem::create_directories(std::filesystem::path(path).parent_path(), ec);
        if (!(std::ofstream(path, std::ios::binary) << save)) { error = "the host's saved game cannot be kept here (" + path + ")"; return false; }
        return takeSave(path, error);  // (a save's setup restores the game's options: the links are not among them)
    }
    // A game for two named on the command line (--host / --join): the other player is met when the first
    // level would start, the mods known by then.
    bool netFromArguments(std::string& error) {
        if (!args_.netJoin.empty()) {
            const std::string join = std::exchange(args_.netJoin, std::string());
            const std::size_t colon = join.rfind(':');
            native_game::NetContent theirs;
            std::string save;
            if (!native_game::joinNetGame(args_.setup, theirs, save, join.substr(0, colon), std::uint16_t(std::atoi(join.c_str() + colon + 1)), error)) return false;
            const bool in = netGuestSave(save, error) && netGuestContent(theirs, error);
            native_game::answerNetGame(args_.setup, in, error);
            if (!in) return false;
            std::fprintf(stderr, "NATIVE_NET joined %s: %s, %zu mods of the host's\n", join.c_str(), args_.setup.level.c_str(), theirs.mods.size());
            for (int word = 0; word <= 0; std::this_thread::sleep_for(std::chrono::milliseconds(5)))  // the host's word to begin
                if ((word = native_game::startedNetGame(args_.setup)) < 0) { error = "the host has gone"; return false; }
            std::fprintf(stderr, "NATIVE_NET %u players, this is player %u\n", args_.setup.netSides, args_.setup.netSide + 1);
        } else if (args_.netHostPort != 0) {
            const int port = std::exchange(args_.netHostPort, 0);
            std::fprintf(stderr, "NATIVE_NET waiting for %d other player(s) on port %d\n", std::max(args_.netPlayers, 2) - 1, port);
            if (!native_game::hostNetGame(args_.setup, netContent(), pendingLoad_ ? fileBytes(pendingLoadPath_) : std::string(), std::uint16_t(port),
                                          std::uint32_t(std::max(args_.netPlayers, 2) - 1), std::uint32_t(args_.netDelay), [] { return true; }, error))
                return false;
            std::fprintf(stderr, "NATIVE_NET the players are here: %u\n", args_.setup.netSides);
        }
        return true;
    }
    void newGameMods() {
        args_.setup.gameConfigs = baseGameConfigs_;
        args_.setup.mods.clear();
        for (const std::string& name : on_)
            if (const native_game::ModInfo* m = native_game::findMod(mods_, name); m && m->changesGame()) {
                args_.setup.mods.push_back(name);
                if (m->game) args_.setup.gameConfigs.push_back(m->dir + "/game.toml");
            }
    }
    // The render configs: the base ones, then each graphics mod's render.toml.
    void renderMods() {
        args_.renderConfigs = baseRenderConfigs_;
        for (const std::string& name : on_)
            if (const native_game::ModInfo* m = native_game::findMod(mods_, name); m && m->render)
                args_.renderConfigs.push_back(m->dir + "/render.toml");
        layer_.configs.clear();
        for (const std::string& config : args_.renderConfigs) layer_.configs.push_back(config.c_str());
    }
    // A loaded game's configs: the command line's, then its mods' game.toml as
    // the catalog finds them now - a save keeps paths, and an app's own folder
    // moves when it is installed again (iPad).
    void loadedMods() {
        args_.setup.gameConfigs = baseGameConfigs_;
        for (const std::string& name : args_.setup.mods)
            if (const native_game::ModInfo* m = native_game::findMod(mods_, name); m && m->game)
                args_.setup.gameConfigs.push_back(m->dir + "/game.toml");
    }
    // The original files these mods replace, over the command line's --mod-dir.
    void useData(const std::vector<std::string>& names) {
        std::vector<std::string> dirs = args_.modDirs;
        for (const std::string& name : names) {
            const native_game::ModInfo* m = native_game::findMod(mods_, name);
            if (m == nullptr) std::fprintf(stderr, "NATIVE_MODS missing mod %s: played without it\n", name.c_str());
            else if (m->data) dirs.push_back(m->dir);
        }
        files_.setMods(std::move(dirs));
    }
    std::unique_ptr<dk2::ui::Screen> options() {
        return native_game::ui::optionsScreen(settings_, [this](const std::string& key) { settingChanged(key); }, mods_);
    }

    PlayerArguments args_;
    dk2::data::DataFiles files_;  // the game's files, mods over them
    std::vector<native_game::ModInfo> mods_;  // every mod found
    std::vector<std::string> on_;             // the ones on, in order (the settings', or --mod's)
    bool menuStale_ = false;                  // mods turned on or off under the menu: its lists are old
    std::vector<std::string> baseRenderConfigs_, baseGameConfigs_;  // the command line's, under the mods
    native_game::Settings settings_;              // the player's (Options), loaded at start
    native_render_config::AudioSettings audioBase_;  // the configs' [audio], under the volumes set
    native_render_config::AudioSettings audio() const {
        native_render_config::AudioSettings a = audioBase_;
        a.volume = settings_.get("audio.volume");
        a.speech = settings_.get("audio.speech");
        a.effects = settings_.get("audio.effects");
        a.music = settings_.get("audio.music");
        a.interface = settings_.get("audio.interface");
        return a;
    }
    native_game::Audio audio_;
    native_game::Sounds sounds_;
    native_game::CampaignProgress campaign_;  // the levels won
    native_render_layer::Options layer_;
    float density_ = 1;                                 // frame pixels a point (pixels())
    bool menuShown_ = false;                            // --menu-tab and its like were applied
    std::deque<PlayerArguments::Show> films_;           // the movies, and what a level gives, to play next
    std::unique_ptr<native_game::MoviePlayer> film_;    // the one on
    double filmsFrom_ = -1;                             // when the first of them began
    std::unique_ptr<native_game::UnlockScene> unlocks_;  // ... or what a level gives
    bool greeted_ = false, startAfter_ = false;         // the start's movies were asked for; start() goes on once the movies are over
    std::unique_ptr<LevelMenu> menu_;                   // shown while no level is played
    std::optional<native_game::NetHosting> netHosting_;  // a game for two hosted from the menu: waiting for the other player
    std::string netWaiting_;                            // ... what its screen says
    bool netJoined_ = false;                            // a guest from the menu, in: waiting for the host's word to begin
    std::string pendingLoadPath_;                       // the file pendingLoad_ was read from (a guest is sent it)
    native_game::NetContent netHostContent_;            // ... and what it is played with
    dk2::ui::Vec2 finger_;                              // touch in the menu: where, and its press
    bool fingerDown_ = false, fingerUp_ = false, fingerShown_ = false, fingerUsed_ = false;
    std::unique_ptr<native_game::GameSession> session_;
    std::optional<native_game::SaveGame> pendingLoad_;  // replayed when the level starts
    Clock::time_point clock_ = Clock::now(), statsStart_ = clock_;
    std::uint32_t frames_ = 0, statsFrames_ = 0, savedFrames_ = 0;
    std::recursive_mutex held_;       // the session and the menu: one thread's at a time
    std::thread stepper_;             // steps a network game between frames
    std::atomic<bool> stepping_{false};
    double gameMs_ = 0, submitMs_ = 0;
};

}  // namespace native_host
