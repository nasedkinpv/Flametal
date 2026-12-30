#include "GameSession.h"

#include "dk2_ui/Widgets.h"

#include "GameConfig.h"
#include "HudStyle.h"
#include "Stats.h"
#include "CameraPath.h"
#include "../native_frontend/NativeInteractiveSelection.h"
#include "../native_frontend/NativeLivePreview.h"
#include "dk2_game/ComputerKeeperPresets.h"
#include "dk2_archive/WadResource.h"

#include <array>
#include <algorithm>
#include <cctype>
#include <ctime>
#include <filesystem>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <functional>
#include <iterator>
#include <sstream>

namespace native_game {

namespace {
// The hall's views by the original's paths (the developers' list in Paths.WAD, CameraPath.h): the
// flight from the entry to the view, the one back, and the view's still path (0: where the flight ends).
struct HallPaths { std::uint32_t to, back, still; };
constexpr HallPaths kHallPaths[] = {
    {0, 0, 274},      // Entry
    {251, 252, 0},    // Table (the campaign's map)
    {271, 272, 273},  // FirstRight
    {256, 257, 258},  // SecondRight
    {259, 260, 261},  // FirstLeft
    {262, 263, 264},  // SecondLeft
    {267, 268, 0},    // PetTable
    {253, 254, 0},    // Briefing (from the table, not the entry)
};
// NATIVE POLICY: the flights at twice the original's thirty frames a second - a menu should answer at once.
constexpr double kHallFlightSpeed = 2.0;
}  // namespace

namespace {

struct NamedSceneTexture {  // shape the render layer expects for scene texture names
    std::uint32_t wireId;
    std::uint16_t width, height;
    char name[64];
};

// Camera target: the local keeper's (player 3's) Dungeon Heart, else the map's centre.
void cameraTarget(const dk2::data::GameDefinitions& defs, const dk2::game::World& w, double& x, double& y, dk2::game::PlayerId keeper = dk2::game::kFirstKeeper) {
    x = w.width * 0.5;
    y = w.height * 0.5;
    const dk2::data::Definition* heart = defs.rooms().findByName("Dungeon Heart");
    for (const dk2::game::Room& r : w.rooms) {
        if (heart == nullptr || r.definition != heart->id || r.owner != keeper) continue;  // the local keeper's (player 3; a network game's guest: the next)
        double sx = 0, sy = 0;
        for (const std::int32_t t : r.tiles) { sx += t % w.width + 0.5; sy += t / w.width + 0.5; }
        x = sx / r.tiles.size();
        y = sy / r.tiles.size();
        return;
    }
}

using dk2::data::readAll;

using Clock = std::chrono::steady_clock;
double msSince(Clock::time_point t) { return std::chrono::duration<double, std::milli>(Clock::now() - t).count(); }

}  // namespace

std::vector<std::string> SessionSetup::lines() const {
    std::vector<std::string> out = {"skirmish " + std::to_string(skirmish), "allRooms " + std::to_string(allRooms),
                                    "fog " + std::to_string(fog), "aiLevel " + std::to_string(aiLevel),
                                    "gold " + std::to_string(startGold), "mana " + std::to_string(startMana), "seed " + std::to_string(seed)};
    if (idsByName) out.push_back("ids names");
    if (!teams.empty()) out.push_back("teams " + teams);
    for (const auto& [id, name] : factions) out.push_back("faction " + std::to_string(id) + " " + name);
    for (const int id : computers) out.push_back("computer " + std::to_string(id));
    for (const auto& [id, level] : aiLevels) out.push_back("aiFor " + std::to_string(id) + " " + std::to_string(level));
    for (const Spawn& sp : spawns)
        out.push_back("spawn " + std::to_string(sp.player) + " " + std::to_string(sp.x) + " " + std::to_string(sp.y) + " " + sp.creature);
    for (const std::string& c : gameConfigs) out.push_back("config " + c);
    for (const std::string& m : mods) out.push_back("mod " + m);
    for (const RoomArea& a : roomAreas)
        out.push_back("room " + std::to_string(a.x) + " " + std::to_string(a.y) + " " + std::to_string(a.w) + " " + std::to_string(a.h) + " " + a.room);
    for (const RoomArea& a : terrainAreas)
        out.push_back("terrain " + std::to_string(a.x) + " " + std::to_string(a.y) + " " + std::to_string(a.w) + " " + std::to_string(a.h) + " " + a.room);
    return out;
}

void SessionSetup::restore(const std::vector<std::string>& saved) {
    skirmish = allRooms = false;
    teams.clear(); factions.clear(); computers.clear(); aiLevels.clear(); spawns.clear(); gameConfigs.clear(); mods.clear(); roomAreas.clear(); terrainAreas.clear();
    allComputers = possessAtStart = false;
    idsByName = false;  // (a save says when it was made with them)
    digOrders.clear(); buildOrders.clear();
    fog = true;
    for (const std::string& l : saved) {
        std::istringstream in(l);
        std::string key;
        in >> key;
        if (key == "skirmish") in >> skirmish;
        else if (key == "allRooms") in >> allRooms;
        else if (key == "fog") in >> fog;
        else if (key == "aiLevel") in >> aiLevel;
        else if (key == "gold") in >> startGold;
        else if (key == "mana") in >> startMana;
        else if (key == "seed") in >> seed;
        else if (key == "ids") { std::string how; in >> how; idsByName = how == "names"; }
        else if (key == "teams") in >> teams;
        else if (key == "faction") { int id = 0; std::string name; in >> id; std::getline(in >> std::ws, name); factions.push_back({id, name}); }
        else if (key == "computer") { int id = 0; in >> id; computers.push_back(id); }
        else if (key == "aiFor") { int id = 0, level = 0; in >> id >> level; aiLevels.push_back({id, level}); }
        else if (key == "spawn") { Spawn sp; in >> sp.player >> sp.x >> sp.y; std::getline(in >> std::ws, sp.creature); spawns.push_back(sp); }
        else if (key == "config") { std::string c; std::getline(in >> std::ws, c); gameConfigs.push_back(c); }
        else if (key == "mod") { std::string m; std::getline(in >> std::ws, m); mods.push_back(m); }
        else if (key == "room") { RoomArea a; in >> a.x >> a.y >> a.w >> a.h; std::getline(in >> std::ws, a.room); roomAreas.push_back(a); }
        else if (key == "terrain") { RoomArea a; in >> a.x >> a.y >> a.w >> a.h; std::getline(in >> std::ws, a.room); terrainAreas.push_back(a); }
    }
}

std::unique_ptr<GameSession> GameSession::start(const SessionHost& host, SessionSetup setup, std::optional<SaveGame> load,
                                                std::string& error) {
    std::unique_ptr<GameSession> s(new GameSession(host, std::move(setup)));
    if (!s->init(std::move(load), error)) return nullptr;
    return s;
}

Hud::Input::Outcome GameSession::outcome() const {
    using O = Hud::Input::Outcome;
    if (world_.reaperVictory() != nullptr) return O::None;  // the result follows the gem pickup
    const dk2::game::Player* p = world_.player(keeper_);
    const bool won = world_.script.outcome == dk2::game::ScriptState::Outcome::Won || (p && p->status == dk2::game::Player::Status::Won);
    // Won and staying (asked: the command runs on the next tick; then kept): endless until the heart falls.
    if (won && ((world_.script.playingOn >> keeper_ & 1u) || playOnAsked_) && p &&
        (p->playing() || p->status == dk2::game::Player::Status::Won))
        return O::None;
    if (won) return O::Won;
    if (world_.script.outcome == dk2::game::ScriptState::Outcome::Lost || (p && !p->playing())) return O::Lost;
    return O::None;
}

bool GameSession::save(const std::string& path, std::string& error) const {
    // A network game's orders still on their way through the lockstep (given in the last 200-300 ms) are
    // kept with the save: whoever loads it plays them at its first tick.
    std::vector<dk2::game::Command> onTheirWay;
    if (net_ != nullptr) {
        onTheirWay = net_->waiting();
        onTheirWay.insert(onTheirWay.end(), netOut_.begin(), netOut_.end());
    }
    SaveGame s{setup_.level, setup_.lines(), world_.tick, commandLog_, dk2::game::kSimulationVersion, simulation_->snapshot(onTheirWay.empty() ? nullptr : &onTheirWay), {}};
    char camera[160];  // the view as it was, to the last bit (%.17g)
    std::snprintf(camera, sizeof camera, "camera %.17g %.17g %.17g %.17g", camera_.targetX, camera_.targetY, camera_.height, camera_.yaw);
    s.view.push_back(camera);
    return s.write(path, error);
}

constexpr double kNetHoldSeconds = 30.0;  // how long a dropped link is waited for (NATIVE POLICY)

GameSession::~GameSession() {
    if (net_ != nullptr)
        std::fprintf(stderr, "NATIVE_NET left at tick %llu (%llu state hashes compared, desync %s)\n", static_cast<unsigned long long>(world_.tick),
                     static_cast<unsigned long long>(net_->hashesCompared()), net_->desyncTick() == ~0ull ? "none" : std::to_string(net_->desyncTick()).c_str());
}

// A side's keeper plays itself from here: the skirmish's own computer, at the game's difficulty.
void GameSession::netHand(std::uint32_t side) {
    if (side >= dk2::net::kMaxSides || netHanded_[side]) return;
    netHanded_[side] = true;
    dk2::game::Player* p = side < netSeats_.size() ? world_.player(netSeats_[side]) : nullptr;
    if (p == nullptr || !p->playing()) return;
    p->computer.on = true;
    int level = setup_.aiLevel;
    for (const auto& [pid, l] : setup_.aiLevels) if (pid == int(p->id)) level = l;
    if (setup_.skirmish && level >= 0)
        p->computer.settings = dk2::game::moddedPreset(dk2::game::aiLevelForMap(setup_.level, dk2::game::AiLevel(level)), p->computer.settings, world_.width,
                                                       world_.height, overrides_.ai);
}

// The other player is gone: the game goes on alone, its commands straight into the simulation again.
void GameSession::netEnd(const std::string& why) {
    for (std::uint32_t s = 0; s < net_->sides(); ++s)  // alone now: every other keeper is the computer's
        if (s != net_->side()) netHand(s);
    std::fprintf(stderr, "NATIVE_NET %s at tick %llu (%llu state hashes compared, desync %s)\n", why.c_str(), static_cast<unsigned long long>(world_.tick),
                 static_cast<unsigned long long>(net_->hashesCompared()), net_->desyncTick() == ~0ull ? "none" : std::to_string(net_->desyncTick()).c_str());
    hud_.notice(setup_.netSides > 2 ? "The network game is over: you play on alone." : "The other player has left the game.", world_.tick);
    simulation_->gate = nullptr;
    simulation_->ticked = nullptr;
    simulation_->divert(nullptr);
    for (const dk2::game::Command& c : netOut_) simulation_->submit(c);
    netOut_.clear();
    net_.reset();
}

void GameSession::resize(std::uint32_t viewW, std::uint32_t viewH) {
    if (viewW == 0 || viewH == 0) return;
    host_.viewW = camera_.width = viewW;
    host_.viewH = camera_.heightPixels = viewH;
    uiScale_ = interfaceScale(viewH, host_.settings);
}

// The saved games, newest first (the pause menu's and the level menu's Load).
std::vector<ui::SaveEntry> listSaves() {
    std::vector<ui::SaveEntry> out;
    std::error_code ec;
    const std::filesystem::path dir = std::filesystem::path(userPath("")).parent_path();
    for (const auto& e : std::filesystem::directory_iterator(dir, ec)) {
        if (e.path().extension() != ".dk2save") continue;
        SaveGame s;
        std::string error;
        if (!s.read(e.path().string(), error, true)) continue;
        ui::SaveEntry entry{e.path().string(), e.path().stem().string(), s.level, {},
                            double(s.tick) / dk2::game::kTicksPerSecond / 60, s.versionMismatch(), s.simulationVersion == 0};
        // the file clock to the wall clock (libc++ has no clock_cast)
        const auto written = std::chrono::time_point_cast<std::chrono::system_clock::duration>(
            e.last_write_time(ec) - std::filesystem::file_time_type::clock::now() + std::chrono::system_clock::now());
        const std::time_t t = std::chrono::system_clock::to_time_t(written);
        char when[32];
        std::strftime(when, sizeof when, "%Y-%m-%d %H:%M", std::localtime(&t));
        entry.when = when;
        out.push_back(entry);
    }
    std::sort(out.begin(), out.end(), [](const ui::SaveEntry& a, const ui::SaveEntry& b) { return a.when > b.when; });
    return out;
}

// What the pause menu may ask of the game (ui/PauseMenu.h); done after its frame.
ui::GameActions GameSession::menuActions() {
    ui::GameActions a;
    a.save = [this](std::string& error) {
        char stamp[32];
        const std::time_t now = std::time(nullptr);
        std::strftime(stamp, sizeof stamp, "%Y-%m-%d %H-%M-%S", std::localtime(&now));
        return save(savePath(setup_.level + " " + stamp), error);
    };
    a.saves = listSaves;
    a.load = [this](const std::string& path) { asked_ = Asked::Load; askedLoad_ = path; };
    a.remove = [](const std::string& path) { std::error_code ec; return std::filesystem::remove(path, ec); };
    a.restart = [this] { asked_ = Asked::Restart; };
    a.quitToMenu = [this] { asked_ = Asked::Menu; };
    a.quit = [this] { asked_ = Asked::Quit; };
    a.canQuitToMenu = host_.menu;
    if (host_.settings != nullptr)
        a.options = [this] { return ui::optionsScreen(*host_.settings, host_.settingChanged, host_.mods); };
    return a;
}

// F2: each computer keeper's dungeon at a glance (DungeonLog), top right.
void GameSession::drawDungeons() {
    namespace game = dk2::game;
    const float h = 11, line = 13, wide = 430;
    float y = ui_.safeArea().y + 8;
    const float x = ui_.safeArea().x + ui_.safeArea().w - wide - 8;
    for (const auto& [id, k] : dungeons_.keepers()) {
        const game::Player* p = world_.player(game::PlayerId(id));
        if (p == nullptr) continue;
        int creatures = 0, imps = 0;
        for (const game::Creature& c : world_.creatures)
            if (c.owner == id && c.life.health > 0) ++(c.definition == simulation_->balance().workerCreature ? imps : creatures);
        const std::uint64_t moods = k.mood[0] + k.mood[1] + k.mood[2];
        const std::string happy = moods ? std::to_string(k.mood[0] * 100 / moods) + "%" : "-";
        std::string research = "-";
        if (!k.researched.empty()) research = k.researched.back().first + " (" + std::to_string(k.researched.size()) + ")";
        static const char* kStatus[] = {"", " BEATEN", " WON", " BEATEN BY HEROES"};
        std::string side;  // its faction and allies, if any
        for (const auto& [player, faction] : setup_.factions)
            if (player == id) side = faction;
        std::string allies;
        for (const game::Player& o : world_.players)
            if (o.id >= game::kFirstKeeper && o.id != id && game::allied(world_, o.id, game::PlayerId(id)))
                allies += (allies.empty() ? "" : "+") + std::to_string(o.id);
        if (!allies.empty()) side += (side.empty() ? "" : ", ") + std::string("allied with ") + allies;
        const std::string lines[] = {
            "Keeper " + std::to_string(id) + kStatus[std::min<int>(int(p->status), 3)] + (side.empty() ? "" : " [" + side + "]") + ": " + std::to_string(creatures) + " creatures, " +
                std::to_string(imps) + " imps, gold " + std::to_string(p->gold) + ", happy " + happy,
            "  doing: " + std::string(taskName(p->computer.task)) + (p->computer.why.empty() ? "" : " (" + p->computer.why + ")") + ", attack: " +
                holdName(p->computer.hold) + "; research: " + research,
            "  went: " + DungeonLog::top(k.went, 5),
            "  grumbled: " + DungeonLog::top(k.grumbled, 3),
        };
        ui_.fill({x - 4, y - 2, wide + 8, line * 4 + 4}, dk2::ui::rgba(0, 0, 0, 150));
        for (std::size_t i = 0; i < 4; ++i) ui_.text({x, y + line * float(i)}, lines[i], h,
                                                     i == 0 ? hud_style::colour32(hud_style::owner(game::PlayerId(id))) : dk2::ui::rgba(220, 220, 220));
        y += line * 4 + 8;
    }
}

bool GameSession::init(std::optional<SaveGame> load, std::string& error) {
    const dk2::data::DataFiles& files = host_.files;
    const std::string& levelName = setup_.level;
    const std::string maps = files.path("Data/editor/maps");
    if (!baseDefs_.load(files, error) || !level_.load(files, levelName, error) ||
        !level_.definitions(maps, baseDefs_, defs_, error))
        return false;
    for (const std::string& path : setup_.gameConfigs) {
        std::error_code missing;
        if (!std::filesystem::exists(path, missing)) {  // a save's config moved away (an app reinstalled): played without
            std::fprintf(stderr, "NATIVE_GAME_CONFIG missing %s: played without it\n", path.c_str());
            continue;
        }
        if (!loadGameConfig(path, overrides_, error) || !loadHudConfig(path, hudConfig_, error)) return false;
    }
    std::vector<std::string> unknownContent;
    overrides_.idsByName = setup_.idsByName;
    if (!dk2::game::addNewDefinitions(defs_, overrides_, error, &unknownContent)) return false;
    for (const std::string& name : unknownContent) std::fprintf(stderr, "NATIVE_GAME_CONFIG unknown name %s\n", name.c_str());
    if (!dk2::game::World::fromLevel(defs_, level_, world_, error)) return false;
    dk2::game::World& world = world_;
    std::fprintf(stderr, "NATIVE_LEVEL {\"level\":\"%s\",\"width\":%d,\"height\":%d,\"creatures\":%zu,\"objects\":%zu,\"rooms\":%zu}\n",
                 levelName.c_str(), world.width, world.height, world.creatures.size(), world.objects.size(), world.rooms.size());

    terrainKwd_ = files.path("Data/editor/Terrain.kwd");
    texIndex_ = files.path("DK2TextureCache/EngineTextures.dir");
    texData_ = files.path("DK2TextureCache/EngineTextures.dat");
    host_.layer.terrainKwd = terrainKwd_.c_str();
    host_.layer.textureIndex = texIndex_.c_str();
    host_.layer.textureData = texData_.c_str();
    if (!layer_.init(host_.layer, error)) return false;

    double cx = 0, cy = 0;
    if (setup_.net()) {  // a network game: side k plays the level's k-th keeper (the host the first)
        netSeats_ = {dk2::game::kFirstKeeper};
        for (const dk2::game::Player& p : world.players)
            if (p.id > dk2::game::kFirstKeeper && netSeats_.size() < setup_.netSides) netSeats_.push_back(p.id);
        if (netSeats_.size() < setup_.netSides) {
            error = "the level has " + std::to_string(netSeats_.size()) + " keepers: not enough for " + std::to_string(setup_.netSides) + " players";
            return false;
        }
        keeper_ = netSeats_[std::min<std::size_t>(setup_.netSide, netSeats_.size() - 1)];
    }
    worldStream_.setViewer(keeper_);
    cameraTarget(defs_, world, cx, cy, keeper_);
    if (setup_.lookX >= 0) { cx = setup_.lookX + 0.5; cy = setup_.lookY + 0.5; }
    if (!native_world_camera::initialiseWorldCamera(cx, cy, -1.0, host_.viewW, host_.viewH, camera_)) { error = "camera init"; return false; }
    if (setup_.cameraHeight > 0)
        camera_.height = std::clamp(setup_.cameraHeight, native_world_camera::kHeightMin, native_world_camera::kHeightMax);
    if (!native_world_camera::composeWorldCamera(camera_, composed_)) { error = "camera compose"; return false; }
    if (setup_.frontEnd) {
        // The paths' origin: the keeper's starting camera in the level (Players.kld, the two words
        // before its name; as OpenKeeper reads it), that tile's centre - the hall's entry tile, on its
        // middle line: the table's view then looks at the map's middle, a tile and a half up the hall.
        for (const dk2::data::LevelPlayer& p : level_.players)
            if (p.id == keeper_ && p.raw.size() >= 0xad) {
                feOriginX_ = double(dk2::data::le16(p.raw.data() + 0xa9)) + 0.5;
                feOriginY_ = double(dk2::data::le16(p.raw.data() + 0xab)) + 0.5;
            }
        if (const char* e = std::getenv("DK2_FE_VIEW")) feStill_ = std::uint32_t(std::atoi(e));  // a still view by its path's number (captures)
    }
    clear_.header.type = DK2M_COMMAND_CLEAR;
    clear_.header.size = sizeof clear_;
    clear_.red = 0.02f; clear_.green = 0.02f; clear_.blue = 0.03f; clear_.alpha = 1.0f;

    {  // the terrain as the mods left it; theirs drawn as the terrain each was made from
        std::array<std::uint8_t, 256> base{};
        for (const auto& [id, from] : dk2::game::derivedTerrains(defs_, overrides_)) base[id] = from;
        for (const dk2::data::Definition& d : defs_.terrain().all()) layer_.putTerrain(d.raw.data(), d.raw.size(), base[d.id & 0xFF]);
    }
    if (setup_.seed == 0)  // a new game: its own seed (a loaded one restored its)
        setup_.seed = std::uint64_t(std::chrono::system_clock::now().time_since_epoch().count()) | 1u;
    std::fprintf(stderr, "NATIVE_SEED %llu\n", static_cast<unsigned long long>(setup_.seed));
    {  // a My Pet Dungeon level (mpd1..7): the original's play mode 4
        std::string name = setup_.level;
        for (char& ch : name) ch = char(std::tolower(static_cast<unsigned char>(ch)));
        world.script.petDungeon = name.rfind("mpd", 0) == 0;
    }
    overrides_.playerFactions.clear();
    for (const auto& [id, name] : setup_.factions) overrides_.playerFactions.push_back({dk2::game::PlayerId(id), name});
    simulation_.emplace(defs_, world, setup_.seed, overrides_);
    dk2::game::Simulation& simulation = *simulation_;
    simulation.setLog(&commandLog_);
    const bool replaying = load.has_value();  // the start orders are in the log then
    for (const std::string& name : simulation.unknownOverrides()) std::fprintf(stderr, "NATIVE_GAME_CONFIG unknown name %s\n", name.c_str());
    simulation.balance().everythingAvailable = setup_.allRooms;
    world.skirmish = setup_.skirmish;
    world.localKeeper = keeper_;
    if (setup_.net()) {
        // A game over the network (NetGame.h): no seat of the single player's in the state - it is the same on
        // every side; every command from here goes out through the lockstep and is played on all a few ticks on.
        world.localKeeper = 0;
        simulation.divert(&netOut_);
        net_ = std::make_unique<dk2::net::Lockstep>(setup_.netLinks, setup_.netSide, setup_.netSides, setup_.netDelay);
        net_->rejoin(setup_.netListener, setup_.netTokens, setup_.netHostAddress, setup_.netHostPort, setup_.netToken, kNetHoldSeconds);
    }
    const std::string& teams = setup_.teams;
    for (std::size_t at = 0; at < teams.size();) {  // "3+4,5+6": every pair in a team is allied
        const std::size_t end = std::min(teams.find(',', at), teams.size());
        std::vector<int> ids;
        for (std::size_t k = at; k < end;) {
            const std::size_t plus = std::min(teams.find('+', k), end);
            ids.push_back(std::atoi(teams.substr(k, plus - k).c_str()));
            k = plus + 1;
        }
        for (std::size_t i = 0; i < ids.size(); ++i)
            for (std::size_t j = i + 1; j < ids.size(); ++j)
                world.alliances.push_back({dk2::game::PlayerId(ids[i]), dk2::game::PlayerId(ids[j])});
        at = end + 1;
    }
    std::vector<int> computers = setup_.computers;
    if (setup_.allComputers)
        for (const dk2::game::Player& pl : world.players)
            if (pl.id > dk2::game::kFirstKeeper) computers.push_back(pl.id);
    if (net_ != nullptr)  // the players' keepers are theirs
        computers.erase(std::remove_if(computers.begin(), computers.end(),
                                       [&](int id) { return std::find(netSeats_.begin(), netSeats_.end(), dk2::game::PlayerId(id)) != netSeats_.end(); }),
                        computers.end());
    for (const int id : computers)
        if (dk2::game::Player* p = world.player(static_cast<dk2::game::PlayerId>(id)); p != nullptr && id >= dk2::game::kFirstKeeper) {
            p->computer.on = true;
            int level = setup_.aiLevel;
            for (const auto& [pid, l] : setup_.aiLevels) if (pid == id) level = l;
            if (setup_.skirmish && level >= 0)  // the chosen difficulty's preset (setAiLevel 0x4F8C60)
                p->computer.settings = dk2::game::moddedPreset(dk2::game::aiLevelForMap(levelName, dk2::game::AiLevel(level)),
                                                               p->computer.settings, world.width, world.height, overrides_.ai);
        }
    {  // the camera paths: their frames for the script's transitions, kept for playing
        std::ifstream f(host_.files.path("Data/Paths.WAD"), std::ios::binary);
        const std::vector<std::uint8_t> wad((std::istreambuf_iterator<char>(f)), {});
        for (std::uint32_t id = 0; id < 300 && !wad.empty(); ++id) {
            const std::string name = "EnginePath" + std::to_string(id) + ".KCS";
            const auto r = dk2::native_archive::acquireWadResource(wad.data(), wad.size(), name.c_str(), name.size(), 4u << 20);
            if (r.status != dk2::native_archive::WadResourceStatus::Acquired || r.resource.bytes.size() < 16) continue;
            const std::vector<std::uint8_t>& b = r.resource.bytes;
            std::uint32_t count = 0;
            std::memcpy(&count, b.data(), 4);
            if (count == 0 || b.size() < 16 + std::size_t(count) * 56) continue;
            std::vector<float> frames(std::size_t(count) * 14);
            std::memcpy(frames.data(), b.data() + 16, frames.size() * 4);
            cameraPaths_[id] = std::move(frames);
            world.script.cameraPathFrames[id] = id >= 50 && id < 100 ? std::max<std::uint32_t>(count, 8) - 7 : count;  // 50-99 start at 7
        }
    }
    dungeons_.start(world, defs_);
    showDungeons_ = !dungeons_.keepers().empty() && (host_.settings == nullptr || host_.settings->on("interface.dungeon_panel"));
    std::vector<dk2::game::PlayerId> seats = {keeper_};  // who the start's gold and mana are for: over the network both players, on both sides alike
    if (net_ != nullptr) seats = netSeats_;
    for (const dk2::game::PlayerId seat : seats) {
        if (setup_.startGold > 0)  // what does not fit in its heart and treasuries lies in piles beside it
            if (const std::int32_t left = simulation.addGold(seat, setup_.startGold); left > 0) {
                dk2::game::SystemContext ctx = simulation.context();
                dk2::game::spillGold(ctx, seat, left);
            }
        if (dk2::game::Player* p = world.player(seat); p != nullptr && setup_.startMana > 0) p->mana += setup_.startMana;  // sandbox
    }
    if (!replaying && host_.campaign.inCampaign(levelName) && !setup_.skirmish)  // a creature transferred from the last level
        if (const auto [def, lvl] = host_.campaign.takeTransfer(); def != 0 && defs_.creatures().find(def) != nullptr) {
            double hx = 0, hy = 0;
            cameraTarget(defs_, world, hx, hy, keeper_);  // over the keeper's heart
            world.spawnCreature(def, keeper_, lvl, int(hx) + 3, int(hy));
        }
    for (const SessionSetup::RoomArea& a : setup_.roomAreas) {  // laid as if built: the room's terrain, the keeper's
        const dk2::data::Definition* d = defs_.rooms().findByName(a.room);
        if (d == nullptr) { error = "unknown room " + a.room; return false; }
        const std::uint8_t terrain = std::uint8_t(dk2::game::RoomRule::from(*d).terrain);
        for (int y = a.y; y < a.y + a.h; ++y)
            for (int x = a.x; x < a.x + a.w; ++x)
                if (world.inside(x, y)) { world.tile(x, y).terrain = terrain; world.tile(x, y).owner = keeper_; }
        world.rebuildRooms(defs_);
    }
    for (const SessionSetup::RoomArea& a : setup_.terrainAreas) {  // a terrain laid (a mod's, by name)
        const dk2::data::Definition* d = defs_.terrain().findByName(a.room);
        if (d == nullptr) { error = "unknown terrain " + a.room; return false; }
        const bool owned = simulation.rules()[std::uint8_t(d->id)].owned;
        for (int y = a.y; y < a.y + a.h; ++y)
            for (int x = a.x; x < a.x + a.w; ++x)
                if (world.inside(x, y)) { world.tile(x, y).terrain = std::uint8_t(d->id); world.tile(x, y).owner = owned ? keeper_ : dk2::game::kNeutralPlayer; }
        world.rebuildRooms(defs_);
    }
    for (const SessionSetup::Spawn& s : setup_.spawns) {
        const dk2::data::Definition* d = defs_.creatures().findByName(s.creature);
        if (d == nullptr || !world.inside(s.x, s.y)) { error = "bad spawn " + s.creature; return false; }
        dk2::game::Creature c;
        c.id = world.newId();
        c.definition = d->id;
        c.owner = static_cast<dk2::game::PlayerId>(s.player);
        c.hero = s.player == 1;
        c.objective = c.hero ? 19 : 0;  // heroes head for the keeper's heart
        c.position = dk2::game::World::tileCenter(s.x, s.y);
        c.previous = c.position;
        c.life.lastMealTick = world.tick;
        world.creatures.push_back(c);
    }
    if (!replaying)
        for (const SessionSetup::BuildOrder& b : setup_.buildOrders) {
            const dk2::data::Definition* d = defs_.rooms().findByName(b.room);
            if (d == nullptr) { error = "unknown room " + b.room; return false; }
            simulation.submit({dk2::game::Command::Kind::PlaceRoom, keeper_, b.x, b.y, d->id});
        }
    // Tool keys (DirectInput scan codes '0'..'9'): dig, build a room, cast a
    // spell. Letters stay the camera's (D once picked the Wooden Door while
    // it moved the view). The panel (Hud.h) picks every tool.
    namespace spell = dk2::game::spell;
    toolKeys_ = {
        {0x0Bu, {Tool::Dig, 0}},
        {0x02u, {Tool::Room, simulation.balance().treasuryRoom}},
        {0x03u, {Tool::Room, simulation.balance().lairRoom}},
        {0x04u, {Tool::Room, simulation.balance().hatcheryRoom}},
        {0x06u, {Tool::Spell, spell::kCreateImp}},
        {0x07u, {Tool::Spell, spell::kHeal}},
        {0x08u, {Tool::Spell, spell::kCallToArms}},
        {0x09u, {Tool::Spell, spell::kThunderbolt}},
        {0x0Au, {Tool::Spell, spell::kCreateGold}},
    };
    if (!replaying)
        for (const auto& [x, y] : setup_.digOrders) simulation.submit({dk2::game::Command::Kind::TagDig, keeper_, x, y});
    for (const dk2::game::GameOverrides::NewCreature& n : overrides_.newCreatures)  // a new creature's own meshes, else its base's
        if (!n.artFrom.empty() && !n.artTo.empty()) models_.addArtFallback(n.artTo, n.artFrom);
    for (const dk2::game::GameOverrides::NewRoom& n : overrides_.newRooms)  // ... and a new room's pieces
        if (!n.artFrom.empty() && !n.artTo.empty()) models_.addArtFallback(n.artTo, n.artFrom);
    models_.setFiles(&files);
    if (!models_.init(readAll(files.path("Data/Meshes.WAD")), readAll(texIndex_), readAll(texData_), error)) return false;
    for (const auto& [creature, model] : overrides_.creatureModels)  // a mod's skinned model for a creature
        if (const dk2::data::Definition* d = defs_.creatures().findByName(creature)) models_.setModel(d->id, model);
        else std::fprintf(stderr, "NATIVE_MODELS model %s: no creature named %s\n", model.c_str(), creature.c_str());
    models_.setImageDirs(host_.imageDirs);
    // The interface: points are frame pixels over uiScale (2 on a 1440-line frame).
    uiScale_ = interfaceScale(host_.viewH, host_.settings);
    if (!host_.inputScript.empty())
        if (FILE* f = std::fopen(host_.inputScript.c_str(), "r")) {
            char line[160];
            while (std::fgets(line, sizeof line, f)) {
                ScriptStep s{};
                if (std::sscanf(line, "%lf %f %f %u %u %f %f", &s.t, &s.x, &s.y, &s.buttons, &s.key, &s.scrollY, &s.scrollX) >= 4) script_.push_back(s);
            }
            std::fclose(f);
        }
    uiHidden_ = host_.pictures;
    {
        std::vector<WorldStream::StandIn> standIns;
        for (const SessionHost::StandIn& s : host_.standIns) {
            const dk2::data::Definition* d = defs_.creatures().findByName(s.creature);
            if (d == nullptr) { error = "no creature named " + s.creature + " to stand in"; return false; }
            AnimSlot slot = AnimSlot::Idle;
            bool known = false;
            for (const SlotClips& row : kSlotClips)
                if (s.move == row.names[0]) { slot = row.slot; known = true; }
            if (!known) { error = "no move named " + s.move + " (ModelClips.h)"; return false; }
            standIns.push_back({d->id, s.x, s.y, s.z, float(s.facing * 3.14159265358979 / 180.0), slot, s.phase, s.circle, s.period, s.hold});
        }
        worldStream_.setStandIns(std::move(standIns));
    }
    if (!host_.cameraTrack.empty()) {
        if (FILE* f = std::fopen(host_.cameraTrack.c_str(), "r")) {
            char line[200];
            while (std::fgets(line, sizeof line, f)) {
                TrackKey k{0, {0, 0, 0, 0, 0, 0, 50}};
                if (std::sscanf(line, "%lf %lf %lf %lf %lf %lf %lf %lf", &k.t, &k.v[0], &k.v[1], &k.v[2], &k.v[3], &k.v[4], &k.v[5], &k.v[6]) >= 7) track_.push_back(k);
            }
            std::fclose(f);
        }
        if (track_.empty()) { error = "no camera track in " + host_.cameraTrack; return false; }
    }
    if (!hud_.init(files, models_, ui_, error)) return false;
    hud_.applyConfig(hudConfig_);
    hud_.uiSound = [this](const char* category, std::uint16_t event) { host_.sounds.interface(category, event); };
    effects_.init(defs_, models_);
    effects_.ownerColor = [](dk2::game::PlayerId owner) { return ownerColor(owner); };  // the keepers' colours (WorldStream.h)
    effects_.setModern(layer_.settings().effects.modern);
    hud_.loadLevelText(levelName);
    wonBefore_ = host_.campaign.won(levelName);
    // A campaign or secret level entered from the menu: what it is about, first.
    if (!replaying && host_.menu && !setup_.skirmish && !setup_.net() &&
        !host_.briefed && (host_.campaign.inCampaign(levelName) || dk2::data::lower(levelName).rfind("secret", 0) == 0))
        hud_.openBriefing();
    hud_.overrideText(overrides_.text);
    if (level_.info.size() >= 0x640D)
        hud_.setOutcomeSpeech(dk2::data::le16(level_.info.data() + 0x6409), dk2::data::le16(level_.info.data() + 0x640B));
    hud_.loadCursors();
    worldStream_.setModels(&models_, &defs_);
    worldStream_.setLook([this](std::uint16_t creature) {  // a mod's tint and scale_percent, its light
        const dk2::game::CreatureStats& s = simulation_->stats(creature, 1);
        return WorldStream::Look{0xFF000000u | (std::uint32_t(s.lookTint) & 0xFFFFFFu), float(s.lookScalePercent) / 100.0f,
                                 s.lightColor, s.lightRadius, s.lightHeight, s.lightFlags, s.lightStrengthPercent};
    });
    applyGlow();
    worldStream_.setWade([this](const dk2::game::Creature& c) {  // a room's wade_percent on its inner tiles, fliers above it
        const dk2::game::World& w = world_;
        const int x = c.position.x / dk2::game::kTile, y = c.position.y / dk2::game::kTile;
        if (!w.inside(x, y) || (simulation_->stats(c.definition, c.level).flags & 0x2000u) != 0) return 0.0f;
        const std::int32_t ri = w.tile(x, y).roomIndex;
        if (ri < 0 || ri >= std::int32_t(w.rooms.size())) return 0.0f;
        const std::int32_t wade = simulation_->balance().behaviourOf(w.rooms[std::size_t(ri)].definition).wadePercent;
        if (wade == 0) return 0.0f;
        for (int dy = -1; dy <= 1; ++dy)
            for (int dx = -1; dx <= 1; ++dx)
                if (!w.inside(x + dx, y + dy) || w.tile(x + dx, y + dy).roomIndex != ri) return 0.0f;
        return float(wade) / 100.0f;
    });
    for (const dk2::game::GameOverrides::CreatureClip& k : overrides_.creatureClips)  // the mods' clips by creature and key
        if (const dk2::data::Definition* d = defs_.creatures().findByName(k.creature)) {
            needClips_[{d->id, k.key}] = {k.mesh, k.fps, false, {}};
            for (const dk2::data::Definition& made : defs_.creatures().all())  // a mod's creature made from it shares its body
                if (made.origin == d->name) needClips_.try_emplace({made.id, k.key}, WorldStream::Clip{k.mesh, k.fps, false, {}});
        } else std::fprintf(stderr, "NATIVE_GAME_CONFIG unknown name creature_animations.%s\n", k.creature.c_str());
    worldStream_.setNeedClip([this](std::uint16_t creature, std::uint16_t rule) {
        const auto& needs = simulation_->balance().needs;
        if (rule >= needs.size() || needs[rule].animationName.empty()) return WorldStream::Clip{};
        WorldStream::Clip clip;  // the mod's mesh for its kind, if any; the key for a skinned model's own clip
        if (const auto it = needClips_.find({creature, needs[rule].animationName}); it != needClips_.end()) clip = it->second;
        clip.key = needs[rule].animationName;
        clip.centred = needs[rule].centre != 0;
        return clip;
    });
    worldStream_.setNeedAnimation([this](std::uint16_t rule) {
        const auto& needs = simulation_->balance().needs;
        return rule < needs.size() ? needs[rule].animation : 20;
    });
    worldStream_.setGoldCapacity([this](std::int32_t t) {
        const dk2::game::SystemContext ctx = simulation_->context();
        return dk2::game::tileGoldCapacity(ctx, t);
    });
    worldStream_.setRules(&simulation.rules());
    map_.emplace(defs_, simulation.rules(), simulation.balance(), models_, layer_, host_.shadowLevel);
    worldStream_.setCasters(map_->casters());
    gridTerrain_.resize(world.tiles.size());
    // The level is over for the local keeper: the script said so, or its heart fell (or it is the last side).
    nextLevels_ = setup_.skirmish ? std::vector<std::string>{} : nextCampaignLevels(levelName);
    world.fogOfWar = setup_.fog;
    fogOfWar_.emplace(defs_, models_, layer_, layer_.settings().fog, keeper_);
    liquidShore_.emplace(defs_, simulation.rules(), simulation.balance(), models_, layer_);
    if (setup_.fog) worldStream_.setSeen([this](std::int32_t t) { return fogOfWar_->seen(world_, t); });
    if (setup_.fog) hud_.setSeen([this](std::int32_t t) { return fogOfWar_->known(world_, t); });
    possessPending_ = setup_.possessAtStart;
    if (load) {
        SaveGame& save = *load;
        const auto loadStart = Clock::now();
        if (net_ != nullptr && (save.snapshot.empty() || save.versionMismatch())) {  // (its commands would have to be played again: each side's own way)
            error = "a game saved under other rules cannot be gone on with over the network";
            return false;
        }
        if (!save.snapshot.empty()) {
            if (!simulation.restoreSnapshot(save.snapshot, save.tick)) {
                error = "Invalid snapshot or unsupported snapshot format";
                return false;
            }
            commandLog_ = std::move(save.commands);
        } else {
            std::size_t next = 0;
            while (world.tick < save.tick) {
                while (next < save.commands.size() && save.commands[next].tick == world.tick) simulation.submit(save.commands[next++].command);
                simulation.tick();
                for (const dk2::game::ScriptEvent& e : world.script.events) hud_.scriptEvent(e, world.tick);
                world.script.events.clear();
                world.sounds.clear();  // a replay is silent
                world.notices.clear();
            }
            hud_.endSubtitles();  // what was said before the save
        }
        possessPending_ = false;
        for (const std::string& v : save.view) {  // the view the player saved with, where it still makes sense
            std::istringstream in(v);
            std::string what;
            double x = 0, y = 0, height = 0, yaw = 0;
            if (in >> what >> x >> y >> height >> yaw && what == "camera" && std::isfinite(x) && std::isfinite(y) && std::isfinite(yaw) &&
                x >= 0 && y >= 0 && x <= world.width && y <= world.height) {
                camera_.targetX = x;
                camera_.targetY = y;
                camera_.height = std::clamp(height, native_world_camera::kHeightMin, native_world_camera::kHeightMax);
                camera_.yaw = yaw;
            }
        }
        std::fprintf(stderr, "NATIVE_LOAD %s at tick %llu (%zu commands, %.1f s)\n", save.level.c_str(),
                     static_cast<unsigned long long>(world.tick), commandLog_.size(), msSince(loadStart) / 1000.0);
        hud_.notice(save.versionMismatch() ? "Save uses different game rules" : "Game loaded", world.tick);
        if (net_ != nullptr) {
            // A saved game gone on with for two - whoever played it before: no single player's seat in the
            // state, and the guest's keeper is the guest's (no computer plays it), the same on both sides.
            world.localKeeper = 0;
            for (const dk2::game::PlayerId seat : netSeats_)
                if (dk2::game::Player* pl = world.player(seat)) pl->computer.on = false;
        }
    }
    return true;
}

// Mode changes on the key's press edge: a key whose release the host missed
// must not keep flipping the mode.
// A room's own effects (Rooms.kwd 0x382: up to eight Effects.kwd ids - the Temple's pool mist and
// bubbles, the Workshop's steam and smoke, the Graveyard's mist): about once in its
// ambience_seconds one of them rises over an inner tile of each room of the kind near the camera.
// NATIVE POLICY: how often and where the original sets them off is not decoded.
void GameSession::roomEffects(dk2::game::World& world, double now, bool fog) {
    if (now < nextRoomEffect_) return;
    nextRoomEffect_ = now + 0.05;
    static std::minstd_rand rng(91);
    for (const dk2::game::Room& r : world.rooms) {
        if (r.tiles.empty()) continue;
        const dk2::game::RoomBehaviour& b = simulation_->balance().behaviourOf(r.definition);
        // Its centrepiece's effect (a fountain's steam), from the top of the 5x5's centre.
        if (b.ritualEffect != 0 && rng() % std::uint32_t(std::max(1, 20 / b.ritualEffectsPerSecond)) == 0)
            if (const int t = dk2::game::roomplace::ritualTile(world, r); t >= 0 && (!fog || fogOfWar_->seen(world, t))) {
                const double dx = t % world.width + 0.5 - camera_.targetX, dy = t / world.width + 0.5 - camera_.targetY;
                if (dx * dx + dy * dy < 14.0 * 14.0) {
                    dk2::game::Fixed3 at = dk2::game::World::tileCenter(t % world.width, t / world.width);
                    at.z = dk2::game::kTile * 3 / 4;  // above the floor, at the centrepiece's crown
                    world.addEffect(b.ritualEffect, at, r.owner);
                }
            }
        if (rng() % 5 != 0) continue;  // the record's own effects: their roll a quarter of a second, as before
        if (b.ambienceSeconds <= 0 || rng() % std::uint32_t(b.ambienceSeconds * 4) != 0) continue;
        const dk2::data::Definition* d = defs_.rooms().find(r.definition);
        if (d == nullptr || d->raw.size() < 0x392) continue;
        std::vector<std::uint16_t> kinds;
        for (std::size_t k = 0; k < 8; ++k)
            if (const std::uint16_t e = std::uint16_t(d->raw[0x382 + 2 * k] | d->raw[0x383 + 2 * k] << 8); e != 0) kinds.push_back(e);
        if (kinds.empty()) continue;
        const std::int32_t t = r.tiles[rng() % r.tiles.size()];
        const int x = t % world.width, y = t / world.width;
        const double dx = x + 0.5 - camera_.targetX, dy = y + 0.5 - camera_.targetY;
        if (dx * dx + dy * dy > 14.0 * 14.0 || (fog && !fogOfWar_->seen(world, t))) continue;
        bool inner = true;
        for (int oy = -1; oy <= 1 && inner; ++oy)
            for (int ox = -1; ox <= 1 && inner; ++ox)
                inner = world.inside(x + ox, y + oy) && world.tile(x + ox, y + oy).roomIndex == world.tile(x, y).roomIndex;
        if (!inner) continue;
        dk2::game::Fixed3 at = dk2::game::World::tileCenter(x, y);
        at.x += std::int32_t(rng() % std::uint32_t(dk2::game::kTile)) - dk2::game::kTile / 2;
        at.y += std::int32_t(rng() % std::uint32_t(dk2::game::kTile)) - dk2::game::kTile / 2;
        world.addEffect(kinds[rng() % kinds.size()], at, r.owner);
    }
}

void GameSession::selectTool(Tool next) {
    tool_ = next;
    const dk2::data::Definition* d = tool_.kind == Tool::Room    ? defs_.rooms().find(tool_.id)
                                     : tool_.kind == Tool::Spell ? defs_.bank(dk2::data::DefinitionKind::KeeperSpells).find(tool_.id)
                                     : tool_.kind == Tool::Door  ? defs_.bank(dk2::data::DefinitionKind::Doors).find(tool_.id)
                                     : tool_.kind == Tool::Trap  ? defs_.bank(dk2::data::DefinitionKind::Traps).find(tool_.id)
                                                                 : nullptr;
    std::fprintf(stderr, "NATIVE_LEVEL_MODE %s\n", d ? d->name.c_str() : tool_.kind == Tool::Sell ? "sell" : "dig");
    // GUI_BUTTON_PRESSED {kind, id}: 1 rooms, 3 doors, 4 traps, 5 keeper spells (inferred from the
    // campaign's conditions: Level2 waits on spells 4 and 6 as kind 5, trap 11 is kind 4).
    const int button = tool_.kind == Tool::Room ? 1 : tool_.kind == Tool::Door ? 3 : tool_.kind == Tool::Trap ? 4
                     : tool_.kind == Tool::Spell ? 5 : 0;
    if (button != 0) simulation_->submit({dk2::game::Command::Kind::PressButton, keeper_, button, 0, tool_.id});
}

void GameSession::touch(std::uint32_t id, dk2::ui::Phase phase, float x, float y) { touches_.push_back({id, phase, x, y}); }

GameSession::InputResult GameSession::input(const DK2MInputState& state, std::uint32_t hostSession, double nowSeconds) {
    InputResult result;
    DK2MInputState input = state;
    dk2::game::World& world = world_;
    dk2::game::Simulation& simulation = *simulation_;
    const std::uint32_t vpW = host_.viewW, vpH = host_.viewH;
    {  // the scripted pointer, from its time on
        const ScriptStep* step = nullptr;
        for (const ScriptStep& s : script_) if (s.t <= nowSeconds) step = &s;
        if (step != nullptr) {
            input.cursor_x = step->x;
            input.cursor_y = step->y;
            input.buttons = step->buttons;
            if (step->key != 0 && step->key < 256) input.keys[step->key >> 3] |= std::uint8_t(1u << (step->key & 7));
            if (step != scriptAt_) scriptScroll_ = {step->scrollX, step->scrollY};  // once, as the step begins
            scriptAt_ = step;
            input.flags |= DK2M_INPUT_CURSOR_VALID | DK2M_INPUT_ACTIVE;
        } else if (host_.pictures) {  // the window's own pointer is not part of a picture
            input.flags &= ~std::uint32_t(DK2M_INPUT_CURSOR_VALID);
            input.buttons = 0;
        }
    }
    // Fingers: the last one is the pointer (hover, the pick); the mouse takes over when it moves.
    const bool fingerWasDown = fingers_.size() == 1;  // before this frame's touches: an area drag goes on
    if (!touches_.empty()) {
        touchMode_ = fingersSeen_ = true;
        touchX_ = touches_.back().x;
        touchY_ = touches_.back().y;
    } else if (state.buttons != 0) {
        touchMode_ = false;
    }
    if (touchMode_) {
        input.cursor_x = touchX_;
        input.cursor_y = touchY_;
        input.flags |= DK2M_INPUT_CURSOR_VALID | DK2M_INPUT_ACTIVE;
    }
    buttons_ = input.buttons;
    {
        // The camera's share of the input: the wheel only while the pointer is over the world (over the
        // panel it scrolls a row, in a menu a list - it zoomed the dungeon behind them as well), and no
        // keys while a menu is up (the arrows walk the menu).
        DK2MInputState forCamera = input;
        if (!wheelSeen_) { wheelSeen_ = true; lastWheel_ = cameraWheel_ = input.wheel_y; }
        if (!wasOnUi_ && !menus_.open()) cameraWheel_ += input.wheel_y - lastWheel_;
        lastWheel_ = input.wheel_y;
        forCamera.wheel_y = cameraWheel_;
        if (menus_.open()) std::memset(forCamera.keys, 0, sizeof forCamera.keys);
        result.cameraStepped = native_world_camera::stepWorldCamera(forCamera, hostSession, std::uint64_t(nowSeconds * 1000.0), camera_, composed_);
    }
    layer_.setCursor((input.flags & DK2M_INPUT_CURSOR_VALID) != 0u, input.cursor_x, input.cursor_y);
    map_->setOriginalShadows((input.flags & DK2M_INPUT_RT_SHADOWS) == 0u,    // the host traces them meanwhile
                             (input.flags & DK2M_INPUT_WALL_SHADOWS) != 0u);  // or shadows the walls per pixel
    worldStream_.setCasters(map_->casters());  // none while the host traces: nothing is posed here for a shadow
    static const bool kPoseHere = std::getenv("DK2_CPU_MODELS") != nullptr;  // every model posed here, to compare
    worldStream_.setInstanced((input.flags & DK2M_INPUT_POSES_CLIPS) != 0u && !kPoseHere);
    map_->setInstanced((input.flags & DK2M_INPUT_POSES_CLIPS) != 0u && !kPoseHere);
    static const bool kBaked = std::getenv("DK2_BAKED_MODELS") != nullptr;  // a mod's skinned model as baked clips, to compare
    models_.setSkinned((input.flags & DK2M_INPUT_POSES_SKINS) != 0u && !kBaked);
    static const bool kMasksHere = std::getenv("DK2_CPU_MASKS") != nullptr;  // every shadow mask drawn here, to compare
    map_->setHostMasks((input.flags & DK2M_INPUT_DRAWS_SHADOW_MASKS) != 0u && !kMasksHere);
    models_.setOutlines((input.flags & DK2M_INPUT_DRAWS_SHADOW_MASKS) == 0u || kMasksHere);  // the outlines are for masks drawn here
    // Possession: the keeper sees through the eyes of the creature (or
    // chicken) it possesses and steers it.
    struct Body { dk2::game::EntityId id; dk2::game::Fixed3 previous, position; float heading, eye; };
    Body bodyView{};
    const Body* body = nullptr;
    if (const dk2::game::Player* me = world.player(keeper_); me != nullptr && me->possessing != 0) {
        for (const dk2::game::Creature& c : world.creatures)
            if (c.id == me->possessing) { bodyView = {c.id, c.previous, c.position, c.motion.heading, -1.55f}; body = &bodyView; }
        for (const dk2::game::Object& o : world.objects)
            if (o.id == me->possessing && o.possessed) {  // the chicken's eyes where it is drawn, between its ticks
                const WorldStream::Pose at = worldStream_.objectPose(world, o, simulation.alpha());
                const dk2::game::Fixed3 p{std::int32_t(at.x * dk2::game::kTile), std::int32_t(at.y * dk2::game::kTile), std::int32_t(at.z * dk2::game::kTile)};
                bodyView = {o.id, p, p, o.heading, -0.45f};
                body = &bodyView;
            }
    }
    worldStream_.setHiddenCreature(body ? body->id : 0);
    using native_live_preview::detail::heldKey;
    if (body != nullptr) {
        const double dt = std::min(nowSeconds - lastPossessInput_, 0.1);
        lastPossessInput_ = nowSeconds;
        if (possessedId_ != body->id) { possessedId_ = body->id; possessYaw_ = body->heading; possessPitch_ = 0; }
        const bool cursorIn = (input.flags & DK2M_INPUT_CURSOR_VALID) != 0u;
        const double edge = cursorIn && !touchMode_ ? input.cursor_x : 0.5;  // the cursor at a side turns too
        const double sensitivity = host_.settings ? host_.settings->get("interface.possess_sensitivity") : 1.0;
        possessYaw_ += dt * 2.2 * sensitivity *
                       ((heldKey(input, 0x20) ? 1 : 0) - (heldKey(input, 0x1E) ? 1 : 0) + (edge > 0.9 ? 1 : 0) - (edge < 0.1 ? 1 : 0));
        const int forward = std::clamp((heldKey(input, 0x11) ? 1000 : 0) - (heldKey(input, 0x1F) ? 1000 : 0) + int(stickForward_ * 1000), -1000, 1000);
        const int side = std::clamp((heldKey(input, 0x12) ? 1000 : 0) - (heldKey(input, 0x10) ? 1000 : 0) + int(stickSide_ * 1000), -1000, 1000);
        const double turn = std::fmod(possessYaw_, 6.283185307179586) + (possessYaw_ < 0 ? 6.283185307179586 : 0);
        simulation.submit({dk2::game::Command::Kind::SteerPossessed, keeper_, forward, side, std::uint16_t(turn / 6.283185307179586 * 65536.0)});
        for (int slot = 0; slot < 3; ++slot) {  // keys 1..3: its own spells (press edge)
            const unsigned key = 0x02u + unsigned(slot);
            const bool held = heldKey(input, key);
            if (held && !keyWasHeld_[key]) simulation.submit({dk2::game::Command::Kind::CastPossessed, keeper_, 0, 0, std::uint16_t(slot)});
            keyWasHeld_[key] = held;
        }
        if (heldKey(input, 0x01) && !escWasHeld_) simulation.submit({dk2::game::Command::Kind::EndPossession, keeper_});
        {  // NUM 0 (scan code 0x52): Pick Lock / Disarm / Jailbreak - the prison ahead
            const bool held = heldKey(input, 0x52);
            if (held && !keyWasHeld_[0x52]) simulation.submit({dk2::game::Command::Kind::JailBreakPossessed, keeper_});
            keyWasHeld_[0x52] = held;
        }
        const bool invert = host_.settings && host_.settings->on("interface.invert_possess");
        const double pitch = (touchMode_ ? possessPitch_ : cursorIn ? (input.cursor_y - 0.5) * 1.1 : 0.0) * (invert ? -1.0 : 1.0);
        const double a = simulation.alpha();
        const double ex = (body->previous.x + (body->position.x - body->previous.x) * a) / double(dk2::game::kTile);
        const double ey = (body->previous.y + (body->position.y - body->previous.y) * a) / double(dk2::game::kTile);
        native_world_camera::composeEyeCamera(ex, ey, body->eye, possessYaw_, pitch, vpW, vpH, composed_);
        camera_.targetX = ex;  // leaving the body, the keeper's view is over it
        camera_.targetY = ey;
    } else {
        possessedId_ = 0;
    }
    hoverX_ = hoverY_ = -1;
    handValid_ = false;
    cursorU_ = cursorV_ = -1;
    if ((input.flags & DK2M_INPUT_CURSOR_VALID) && body == nullptr) { cursorU_ = input.cursor_x; cursorV_ = input.cursor_y; }
    const auto tileAt = [&](float cx, float cy, int& x, int& y, float& z, dk2::game::EntityId* id) {
        picking::Ray r;
        x = y = -1;
        if (id) *id = 0;
        if (!picking::ray(frames_ ? worldStream_.pickCamera : composed_, cx, cy, r)) return;
        const auto hit = picking::terrain(r, world.width, world.height, [&](int tx, int ty) {
            // gridTerrain_ is the fog-masked terrain actually submitted with the geometry.
            return simulation.rules()[frames_ ? gridTerrain_[ty * world.width + tx] : world.tile(tx, ty).terrain].solid;
        });
        x = hit.x;
        y = hit.y;
        z = hit.block ? -2.f : -1.f; // tile overlay lies on the roof, not inside the wall
        if (id && !worldStream_.pickBodies.empty()) {
            *id = picking::body(r, hit.t, worldStream_.pickBodies, stream_.data() + worldStream_.pickPrefix,
                                [&](auto tex, double u, double v) { return models_.pickAlpha(tex, u, v); },
                                [&](const std::uint8_t* clip, std::vector<std::uint8_t>& out) { return models_.poseClip(clip, out); });
        }
    };
    dk2::game::EntityId pointed = 0;
    if ((input.flags & DK2M_INPUT_CURSOR_VALID) && body == nullptr) {
        double wx = 0, wy = 0;
        handValid_ = native_interactive_selection::pickFloor(composed_, input.cursor_x, input.cursor_y, wx, wy);
        handX_ = float(wx);
        handY_ = float(wy);
        tileAt(input.cursor_x, input.cursor_y, hoverX_, hoverY_, hoverZ_, &pointed);
        // Over a block the hand (its light and shadows) is over its top, as the render layer's light.
        if (double tx = 0, ty = 0; hoverZ_ < -1.5f && native_interactive_selection::pickPlane(composed_, input.cursor_x, input.cursor_y, -2.0, tx, ty)) {
            handX_ = float(tx);
            handY_ = float(ty);
        }
    }
    for (const auto& [key, next] : toolKeys_) {
        if (body != nullptr) break;  // possessed: the number keys are its spells
        const bool held = heldKey(input, key);
        const bool pressed = held && !keyWasHeld_[key];
        keyWasHeld_[key] = held;
        if (pressed) selectTool(next);
    }
    // F5 saves, F9 loads the quick save (SaveGame.h).
    const bool f5 = heldKey(input, 0x3F), f9 = heldKey(input, 0x43);
    if (f5 && !f5WasHeld_) {
        std::string saveError;
        const bool saved = save(savePath("quick"), saveError);
        hud_.notice(saved ? "Game saved" : "Could not save: " + saveError, world.tick);
        std::fprintf(stderr, "NATIVE_SAVE %s tick %llu\n", saved ? "ok" : saveError.c_str(), static_cast<unsigned long long>(world.tick));
    }
    if (f9 && !f9WasHeld_) {
        SaveGame load;
        std::string loadError;
        if (load.read(savePath("quick"), loadError)) {
            setup_.restore(load.setup);
            nextLevel_ = load.level;
            pendingLoad_ = std::move(load);
            result.flow = Flow::NextLevel;
            return result;
        }
        hud_.notice("No quick save", world.tick);
    }
    f5WasHeld_ = f5;
    f9WasHeld_ = f9;
    const bool f2 = heldKey(input, 0x3C);  // F2: the dungeons' life
    if (f2 && !f2WasHeld_) showDungeons_ = !showDungeons_;
    f2WasHeld_ = f2;
    // H: the interface hidden and shown again - the panel, the hand, the marks over creatures and the
    // tile under the pointer - for pictures of the dungeon alone. A menu opened meanwhile still shows.
    const bool h = heldKey(input, 0x23);
    if (h && !hWasHeld_) uiHidden_ = !uiHidden_;
    hWasHeld_ = h;
    // The mouse as pointer 0 (a touch shell sends each finger as its own pointer). The keys walk a
    // menu while one is up; in a level they are the level's.
    mouse_.keys = setup_.frontEnd || menus_.open();
    if (!mouse_.keys) ui_.dropFocus();
    mouse_.feed(input, float(vpW), float(vpH), uiScale_, nowSeconds, gestures_);
    if (scriptScroll_.x != 0 || scriptScroll_.y != 0) {  // the script's touchpad: that far, as a host's measured distance
        mouse_.recognizer.scroll({{input.cursor_x * float(vpW) / uiScale_, input.cursor_y * float(vpH) / uiScale_}, scriptScroll_ * (1 / uiScale_)}, gestures_);
        scriptScroll_ = {};
    }
    // Possessed, on touch: the stick and the look (see possessTouches_).
    // Those fingers are the possession's alone: the gesture recognizer never sees them, so one held
    // on the stick does not turn another's tap into a two-finger tap (which left the body) or keep
    // the ability bar from being pressed. A short still touch of theirs is the blow.
    std::vector<std::uint32_t> possessFingers;  // this frame's touches that are theirs
    if (body == nullptr) possessTouches_.clear();
    for (const Touch& t : touches_) {
        if (body == nullptr) break;
        using P = dk2::ui::Phase;
        const auto it = std::find_if(possessTouches_.begin(), possessTouches_.end(), [&](const PossessTouch& p) { return p.id == t.id; });
        if (it != possessTouches_.end() || (t.phase == P::Began && t.y > 0.12f && t.y < 0.82f)) possessFingers.push_back(t.id);
        if (t.phase == P::Began && t.y > 0.12f && t.y < 0.82f) possessTouches_.push_back({t.id, t.x < 0.5f, t.x, t.y, t.x, t.y, nowSeconds});
        else if (it != possessTouches_.end() && (t.phase == P::Ended || t.phase == P::Cancelled)) {
            const float moved = std::hypot((t.x - it->x0) * float(vpW), (t.y - it->y0) * float(vpH)) / uiScale_;  // points
            if (t.phase == P::Ended && nowSeconds - it->since < 0.3 && moved < 10.0f)
                simulation.submit({dk2::game::Command::Kind::StrikePossessed, keeper_});
            possessTouches_.erase(it);
        } else if (it != possessTouches_.end()) {
            if (!it->stick) {  // the look: a screen's width a half turn, its height a radian
                const double sensitivity = host_.settings ? host_.settings->get("interface.possess_sensitivity") : 1.0;
                possessYaw_ += double(t.x - it->x) * 3.14159 * sensitivity;
                possessPitch_ = std::clamp(possessPitch_ + double(t.y - it->y) * 1.4 * sensitivity, -0.6, 0.6);
            }
            it->x = t.x;
            it->y = t.y;
        }
    }
    stickForward_ = stickSide_ = 0;
    for (const PossessTouch& p : possessTouches_)
        if (p.stick) {  // a stick of 70 points: down the screen walks back
            const float r = 70.0f * uiScale_;
            stickSide_ = std::clamp((p.x - p.x0) * float(vpW) / r, -1.0f, 1.0f);
            stickForward_ = std::clamp(-(p.y - p.y0) * float(vpH) / r, -1.0f, 1.0f);
        }
    for (const Touch& t : touches_) {  // fingers are pointers 1.. beside the mouse's 0
        using P = dk2::ui::Phase;
        if (t.phase == P::Began) fingers_.push_back(t.id);
        if (t.phase == P::Ended || t.phase == P::Cancelled) fingers_.erase(std::remove(fingers_.begin(), fingers_.end(), t.id), fingers_.end());
        if (std::find(possessFingers.begin(), possessFingers.end(), t.id) != possessFingers.end()) continue;
        mouse_.recognizer.pointer({t.id + 1, dk2::ui::PointerKind::Touch, t.phase, {t.x * float(vpW) / uiScale_, t.y * float(vpH) / uiScale_}, 1, nowSeconds},
                                  gestures_);
    }
    touches_.clear();
    ui_.begin({float(vpW) / uiScale_, float(vpH) / uiScale_}, uiScale_, {}, gestures_);
    // The hand: what it holds, over the interface too; with nothing in it it points there, else the tool decides.
    Hand hand = Hand::Idle;
    const dk2::game::Player* me = world.player(keeper_);
    if (me && !me->hand.empty()) hand = Hand::HoldThing;
    else if (me && !me->heldObjects.empty()) hand = me->heldObjects.back().gold > 0 ? Hand::HoldGold : Hand::HoldThing;  // gold in its palm; a chicken pinched
    else if (wasOnUi_) hand = Hand::Point;
    else if (tool_.kind == Tool::Spell) hand = tool_.id == dk2::game::spell::kPossession ? Hand::Possess : Hand::SpellCast;  // its ring, turning
    else if (!pointed && tool_.kind == Tool::Dig && world.inside(hoverX_, hoverY_) &&
             (simulation.rules()[world.tile(hoverX_, hoverY_).terrain].canDig() ||
              !world.exploredBy(hoverY_ * world.width + hoverX_, keeper_)))  // the fog takes digging orders too (0x512D20)
        hand = (world.tile(hoverX_, hoverY_).tagged >> keeper_ & 1u) ? Hand::PickAxeTag : Hand::PickAxe;
    Tool picked = tool_;
    if (setup_.frontEnd) {  // the menu's hall: the host's menu and the hand, nothing of a game's interface
        if (!feSpotsFound_) {  // once, now the models can be read
            feSpotsFound_ = true;
            hallSpots();
        }
        if (host_.frontEndUi) host_.frontEndUi(ui_, nowSeconds);
        if ((input.flags & DK2M_INPUT_CURSOR_VALID) != 0u && !touchMode_) hud_.pointer(ui_, nowSeconds);
        ui_.end();
        if (mouse_.buttons == 0 && fingers_.empty()) uiScale_ = interfaceScale(vpH, host_.settings);  // Interface size, as below
        escWasHeld_ = heldKey(input, 0x01);
        hoverX_ = hoverY_ = -1;
        handValid_ = false;                 // no hand's light, no tile picked out under the pointer: it points at the menu
        layer_.setCursor(false, 0, 0);
        gridTerrain_.resize(world.tiles.size());
        return result;
    }
    // A scripted scene (the level's widescreen, a camera path): its bars, and the interface out of
    // their way. NATIVE POLICY: a tap ends the bars - the scene's script and speech go on - since the
    // camera does not follow the paths yet and the keeper may as well play.
    const bool cinema = !cinemaSkipped_ && (widescreen_ || pathPlay_.on);
    Hud::setFingers(host_.fingers || fingersSeen_);
    // The hand is over everything: with a menu up it is drawn after the menu, not with the HUD under it.
    const bool handShown = (input.flags & DK2M_INPUT_CURSOR_VALID) != 0u && !touchMode_, menuUp = menus_.open();
    std::optional<std::array<dk2::ui::Vec2, 4>> ground;  // the view's corners on the floor, clockwise from the top left
    {
        std::array<dk2::ui::Vec2, 4> corners;
        static constexpr float kCorners[4][2] = {{0, 0}, {1, 0}, {1, 1}, {0, 1}};
        bool all = true;
        for (std::size_t i = 0; i < corners.size(); ++i) {
            double x = 0, y = 0;
            all = all && native_interactive_selection::pickFloor(composed_, kCorners[i][0], kCorners[i][1], x, y);
            corners[i] = {float(x), float(y)};
        }
        if (all) ground = corners;
    }
    if (const auto over = outcome(); over != Hud::Input::Outcome::None && !outcomeSaid_) {  // the Mentor on how it ended: the panel's words
        outcomeSaid_ = true;
        if (const std::uint16_t said = hud_.outcomeSpeech(over == Hud::Input::Outcome::Won); said != 0) host_.sounds.advisor(said);
    }
    const Hud::Action act = hud_.frame(
        ui_, {world, simulation, defs_, keeper_, float(camera_.targetX), float(camera_.targetY), pointed, hand,
              handShown && body == nullptr && !menuUp, nowSeconds, outcome(),
              continuesOnMap() ? std::vector<std::string>{} : nextLevels_,  // on the map a branch is picked there
              body != nullptr,
              pointed == 0 && !touchMode_ && !wasOnUi_ && world.inside(hoverX_, hoverY_) &&
                      (!setup_.fog || fogOfWar_->seen(world, hoverY_ * world.width + hoverX_))
                  ? hoverY_ * world.width + hoverX_
                  : -1, touchMode_, composed_.view_proj, simulation.alpha(),
              host_.settings ? Indicators::Show(int(host_.settings->get("interface.indicators"))) : Indicators::Show::Smart, cinema, ground,
              host_.sounds.spokenNow(), host_.sounds.spokenDone()},
        picked);
    if (act.skipCinema) cinemaSkipped_ = true;
    if (world.reaperVictory() != nullptr && !(cinema && outcome() == Hud::Input::Outcome::None)) {  // its bars over the interface (a scene's are the Hud's own)
        const dk2::ui::Vec2 c = ui_.canvas();
        ui_.fill({0, 0, c.x, c.y * 0.12f}, dk2::ui::rgba(0, 0, 0));
        ui_.fill({0, c.y * 0.88f, c.x, c.y * 0.12f}, dk2::ui::rgba(0, 0, 0));
    }
    if (act.playOn) {  // won, and staying in the level: the world goes on as it is (a command: saved, replayed)
        simulation.submit({dk2::game::Command::Kind::PlayOn, keeper_});
        playOnAsked_ = true;
        hud_.notice("The level is won and yours. Play on as long as you like; the heart can still fall.", world.tick);
    }
    if (act.continueGame && continuesOnMap()) {  // back to the hall's map: the land conquered, the next to be picked
        std::fprintf(stderr, "NATIVE_LEVEL_NEXT map\n");
        result.flow = Flow::Menu;
        return result;
    }
    if (act.continueGame || act.retry) {  // the level is over: what comes next
        nextLevel_ = act.retry ? setup_.level : act.choice < int(nextLevels_.size()) ? nextLevels_[std::size_t(act.choice)] : std::string();
        result.flow = Flow::NextLevel;
        if (nextLevel_.empty() && host_.menu) result.flow = Flow::Menu;  // the menu picks again
        else if (nextLevel_.empty()) nextLevel_ = setup_.level;           // nothing known after it: play it again
        std::fprintf(stderr, "NATIVE_LEVEL_NEXT %s\n", nextLevel_.c_str());
        return result;
    }
    if (act.toolPicked) {
        selectTool(picked);
        host_.sounds.click();
    }
    if (act.focus) native_world_camera::focusWorldCamera(act.focusX, act.focusY, camera_.targetZ, camera_);
    if (const auto* reaper = world.reaperVictory()) {
        const auto& gem = reaper->job.faces;
        const double k = 0.5 / dk2::game::kTile;
        native_world_camera::focusWorldCamera((reaper->position.x + gem.x) * k, (reaper->position.y + gem.y) * k, camera_.targetZ, camera_);
    }
    if (act.cancelCallToArms)
        if (const dk2::game::Player* p = world.player(keeper_); p != nullptr && p->callToArmsTile >= 0)
            simulation.submit({dk2::game::Command::Kind::CancelCallToArms, keeper_, p->callToArmsTile % world.width, p->callToArmsTile / world.width});
    if (act.castSlot >= 0) simulation.submit({dk2::game::Command::Kind::CastPossessed, keeper_, 0, 0, std::uint16_t(act.castSlot)});
    if (act.strike) simulation.submit({dk2::game::Command::Kind::StrikePossessed, keeper_});
    if (act.leaveBody) simulation.submit({dk2::game::Command::Kind::EndPossession, keeper_});
    if (act.jailBreak) simulation.submit({dk2::game::Command::Kind::JailBreakPossessed, keeper_});
    if (act.pickUp != 0) simulation.submit({dk2::game::Command::Kind::PickUpCreature, keeper_, std::int32_t(act.pickUp), 0});
    for (const dk2::game::Command& c : act.commands) simulation.submit(c);  // a panel button's (the debug tab's)
    if (!act.commands.empty()) host_.sounds.click();
    if (showDungeons_) drawDungeons();
    {  // Esc: the pause menu (not while possessing: Esc leaves the body)
        bool esc = heldKey(input, 0x01) && !escWasHeld_;
        if (touchMode_ && !menus_.open() && body == nullptr) {  // no Esc or right click on a tablet: buttons, top right
            const dk2::ui::Rect safe = ui_.safeArea();
            const dk2::ui::Theme touchTheme = dk2::ui::Theme::touch();
            esc = esc || dk2::ui::button(ui_, touchTheme, {safe.x + safe.w - 64, safe.y + 8, 56, 44}, "II");
            if (!(tool_ == Tool{}) && dk2::ui::button(ui_, touchTheme, {safe.x + safe.w - 168, safe.y + 8, 96, 44}, "Hand")) {
                selectTool(Tool{});  // the tool put away, as a right click does
                host_.sounds.click();
            }
        }
        // My Pet Dungeon: the Hero Portal Control panel (GWID 44, buttons 244 / 241 / 245, 0x426CA0 /
        // 0x426C10: GUI_BUTTON_PRESSED {0, id} to the level's script) and the score.
        if (world.script.petDungeon && !menus_.open() && body == nullptr) {
            const dk2::ui::Theme t = touchMode_ ? dk2::ui::Theme::touch() : dk2::ui::Theme{};
            const dk2::ui::Rect safe = ui_.safeArea();
            const float bw = touchMode_ ? 170.0f : 140.0f, x = safe.x + safe.w - bw - 8, top = safe.y + (touchMode_ ? 60.0f : 8.0f);
            dk2::ui::Column col({x, top, bw, 6 * (t.row + t.gap)}, t.gap);
            const dk2::ui::Rect back{x - 6, top - 6, bw + 12, 5 * (t.row + t.gap) + 6};  // a slate plate, as the interface's
            dk2::ui::plate(ui_, t, back);
            dk2::ui::label(ui_, t, col.next(t.row), "Score " + std::to_string(world.script.flags[128]), dk2::ui::palette::gilt);
            dk2::ui::label(ui_, t, col.next(t.row), "Heroes killed " + std::to_string(world.script.heroesKilled), t.ink);
            const auto press = [&](std::uint16_t id) { simulation.submit({dk2::game::Command::Kind::PressButton, keeper_, 0, 0, id}); host_.sounds.click(); };
            if (dk2::ui::button(ui_, t, col.next(t.row), "Hero wave")) press(244);
            if (dk2::ui::button(ui_, t, col.next(t.row), world.script.flags[9] == 1 ? "Waves: on" : "Waves: off")) press(241);
            if (dk2::ui::button(ui_, t, col.next(t.row), "Hero toolbox")) {
                press(245);
                for (const dk2::data::ActionPoint& ap : world.actionPoints)  // the first with flag 0x20 (0x510E20)
                    if (ap.flags & 0x20) {
                        camera_.targetX = (ap.x1 + ap.x2 + 1) / 2.0;
                        camera_.targetY = (ap.y1 + ap.y2 + 1) / 2.0;
                        native_world_camera::composeWorldCamera(camera_, composed_);
                        break;
                    }
            }
        }
        if (esc && !menus_.open() && body == nullptr) menus_.push(ui::pauseMenu(menuActions()));
        else if (menus_.open()) menus_.frame(ui_, touchMode_ ? dk2::ui::Theme::touch() : dk2::ui::Theme{}, esc);
        if (menuUp && handShown) hud_.pointer(ui_, nowSeconds);
    }
    escWasHeld_ = heldKey(input, 0x01);
    ui_.end();
    if (asked_ != Asked::Nothing) {  // what the menu asked for, now its frame is done
        const Asked asked = asked_;
        asked_ = Asked::Nothing;
        menus_.clear();
        if (asked == Asked::Quit) { result.flow = Flow::Quit; return result; }
        if (asked == Asked::Menu) { result.flow = host_.menu ? Flow::Menu : Flow::Quit; return result; }
        if (asked == Asked::Restart) { nextLevel_ = setup_.level; result.flow = Flow::NextLevel; return result; }
        SaveGame load;
        std::string loadError;
        if (load.read(askedLoad_, loadError)) {
            setup_.restore(load.setup);
            nextLevel_ = load.level;
            pendingLoad_ = std::move(load);
            result.flow = Flow::NextLevel;
            return result;
        }
        hud_.notice("Could not load: " + loadError, world.tick);
    }
    // The player's Interface size, from the next frame on: not while a button or a finger is down, or its
    // own slider would move away under the pointer.
    if (mouse_.buttons == 0 && fingers_.empty()) uiScale_ = interfaceScale(vpH, host_.settings);
    wasOnUi_ = ui_.hovering();
    if (ui_.hovering()) hoverX_ = hoverY_ = -1;
    // The map's gestures: the tool's orders (native_game/MapInput).
    const bool pressed = (input.buttons & 1u) != 0 || fingerWasDown || fingers_.size() == 1;  // a finger that landed and moved in one frame drags already
    buttons_ = pressed ? 1u : 0u;
    MapInput::Frame mapFrame{world, simulation, keeper_, tool_, hoverX_, hoverY_, pressed};
    for (const dk2::ui::Gesture& g : ui_.passed()) {
        using GT = dk2::ui::Gesture::Type;
        if (g.kind == dk2::ui::PointerKind::Touch && body == nullptr && (g.type == GT::Pan || g.type == GT::Pinch || g.type == GT::Rotate)) {
            // Two fingers move the camera: the ground under them follows a pan, a pinch dollies the height.
            const float sx = uiScale_ / float(vpW), sy = uiScale_ / float(vpH);
            if (g.type == GT::Pan) {
                double x0 = 0, y0 = 0, x1 = 0, y1 = 0;
                if (native_interactive_selection::pickFloor(composed_, (g.at.x - g.delta.x) * sx, (g.at.y - g.delta.y) * sy, x0, y0) &&
                    native_interactive_selection::pickFloor(composed_, g.at.x * sx, g.at.y * sy, x1, y1)) {
                    camera_.targetX += x0 - x1;
                    camera_.targetY += y0 - y1;
                }
            } else if (g.type == GT::Rotate) {  // the world turns with the fingers
                camera_.yaw -= g.delta.x;
            } else if (g.scale > 0) {
                camera_.height = std::clamp(camera_.height / double(g.scale), native_world_camera::kHeightMin, native_world_camera::kHeightMax);
            }
            native_world_camera::composeWorldCamera(camera_, composed_);
            continue;
        }
        if (body != nullptr) {  // possessed: a click strikes, a right click leaves the body
            if (g.type == GT::Tap) simulation.submit({dk2::game::Command::Kind::StrikePossessed, keeper_});
            if (g.type == GT::SecondaryTap) simulation.submit({dk2::game::Command::Kind::EndPossession, keeper_});
            continue;
        }
        if (g.type == GT::DragBegan) {  // an area starts where the pointer went down, not where it was last seen
            float z = 0;
            tileAt(g.at.x * uiScale_ / float(vpW), g.at.y * uiScale_ / float(vpH), mapFrame.startX, mapFrame.startY, z, nullptr);
        } else if (g.type == GT::Tap || g.type == GT::SecondaryTap) {
            float z;
            tileAt(g.at.x * uiScale_ / float(vpW), g.at.y * uiScale_ / float(vpH), mapFrame.hoverX, mapFrame.hoverY, z, &mapFrame.pointed);
        }
        const MapInput::Result r = mapInput_.gesture(g, mapFrame);
        for (const dk2::game::Command& c : r.commands) simulation.submit(c);
        if (r.putToolAway) {
            selectTool(Tool{});
            host_.sounds.click();
        }
        if (r.animation != Hand::Count) hud_.playHand(r.animation, nowSeconds);
    }
    return result;
}

// One step of a network game: turns in and out, the words for the game itself, and every tick that is due
// and has its turns. frame() calls it, and so does the app between frames (a hidden window's frames
// come once a second or not at all, and the other players must not wait on that): nothing here draws.
bool GameSession::netStep(double now) {
    if (net_ == nullptr || !simulation_) return false;
    dk2::game::World& world = world_;
    dk2::game::Simulation& simulation = *simulation_;
    if (net_ != nullptr) {
        // Over the network: the state before the first tick is told once; a tick runs when the other side's
        // commands for it are here (the game waits for a slower side), and its hash goes out after it.
        if (!netBegun_) {
            netBegun_ = true;
            net_->begin(world.tick, simulation.stateHash());
            netSpeed_ = setup_.speed;  // the host's from the start (the guest was told it)
            netSpeedAsked_ = setup_.speed;
            simulation.gate = [this]() -> int {
                for (const dk2::game::Command& c : netOut_) net_->submit(c);
                netOut_.clear();
                if (!net_->pump()) return 0;
                if (!net_->ready()) return 0;
                // A keeper whose player has gone plays itself from the tick after that side's last turn - the
                // same tick on every side still in the game, each of which knows by then (NATIVE POLICY: the
                // skirmish's own computer, at the game's difficulty; the original drops the player's dungeon).
                for (std::uint32_t s = 0; s < net_->sides(); ++s)
                    if (net_->gone(s) && net_->nextTick() > net_->lastTurn(s)) netHand(s);
                std::uint32_t words[dk2::net::kMaxSides] = {};
                net_->play(*simulation_, words);
                // The words for the game itself, at the same tick on every side: a pause holds while any
                // side still in the game asks it; the speed is the host's.
                const auto held = [&] {
                    for (std::uint32_t s = 0; s < net_->sides(); ++s)
                        if (netPausedBy_[s] && !net_->gone(s)) return true;
                    return false;
                };
                const bool was = held();
                for (std::uint32_t s = 0; s < net_->sides(); ++s)
                    if (words[s] & dk2::net::kControlPause) netPausedBy_[s] = (words[s] & dk2::net::kControlPaused) != 0;
                if (words[0] & dk2::net::kControlSpeed) netSpeed_ = std::clamp(dk2::net::speedOf(words[0]), 0.1, 16.0);
                const bool paused = held();
                if (paused != was && !netPausedBy_[net_->side()]) hud_.notice(paused ? "Another player has paused the game." : "The game goes on.", world_.tick);
                netTickedAt_ = -1;  // a step passes: nothing is waited for
                if (!paused) return 1;
                net_->ran(0);  // a paused turn: taken, no tick run (turns still pass, or the word to go on could not)
                return -1;
            };
            simulation.ticked = [this] {
                net_->ran(simulation_->stateHash());
                if (world_.tick % (5 * 60 * dk2::game::kTicksPerSecond) == 0)  // every five game minutes: how it stands (a side that is killed says no more)
                    std::fprintf(stderr, "NATIVE_NET tick %llu, %llu state hashes compared, desync %s\n", static_cast<unsigned long long>(world_.tick),
                                 static_cast<unsigned long long>(net_->hashesCompared()), net_->desyncTick() == ~0ull ? "none" : std::to_string(net_->desyncTick()).c_str());
            };
        }
        for (const dk2::game::Command& c : netOut_) net_->submit(c);
        netOut_.clear();
        // What this side asks of the game itself: a pause while its menu is open; the host, its speed.
        if (menus_.open() != netPauseAsked_) {
            netPauseAsked_ = menus_.open();
            net_->control(dk2::net::kControlPause | (netPauseAsked_ ? dk2::net::kControlPaused : 0u));
        }
        if (setup_.netSide == 0 && setup_.speed != netSpeedAsked_) {
            netSpeedAsked_ = setup_.speed;
            net_->control(dk2::net::controlSpeed(setup_.speed));
        }
        if (net_->desyncTick() != ~0ull && !netToldDesync_) {
            netToldDesync_ = true;
            std::fprintf(stderr, "NATIVE_NET desync: the two games differ from tick %llu\n", static_cast<unsigned long long>(net_->desyncTick()));
            hud_.notice(net_->desyncTick() == 0 ? "The two games differ: not the same game data or mods." : "The two games have drifted apart (a desync).", world.tick);
        }
        // The pace: every ten seconds the ticks and frames a second, and whom a due tick waited on, for how long.
        if (simulation.alpha() >= 1.0)  // a tick is owed and has not run: on whose turns it waits
            for (std::uint32_t s = 0, missing = net_->missing(); s < net_->sides(); ++s)
                if (missing >> s & 1u) netWaited_[s] += now - lastTick_;
        if (netPaceAt_ < 0) { netPaceAt_ = now; netPaceTick_ = net_->nextTick(); netPaceFrames_ = 0; }
        else if (now - netPaceAt_ >= 10.0) {
            std::string waits;
            for (std::uint32_t s = 0; s < net_->sides(); ++s) {
                char one[48];
                std::snprintf(one, sizeof one, "%s%u: %.1f s", waits.empty() ? "" : ", ", s + 1, netWaited_[s]);
                if (s != net_->side()) waits += one;
                netWaited_[s] = 0;
            }
            std::fprintf(stderr, "NATIVE_NET pace %.1f ticks a second (20 is full), %.0f frames a second, delay %u; waited on players %s\n",
                         double(net_->nextTick() - netPaceTick_) / (now - netPaceAt_), netPaceFrames_ / (now - netPaceAt_), net_->delay(), waits.c_str());
            netPaceAt_ = now;
            netPaceTick_ = net_->nextTick();
            netPaceFrames_ = 0;
        }
        // A game in which no step has passed for seconds says on whom it waits (a slow or stopped machine, a lost link).
        if (netTickedAt_ < 0) netTickedAt_ = netStallTold_ = now;
        else if (const std::uint32_t missing = net_->missing(); missing != 0 && now - netStallTold_ > 3.0) {
            netStallTold_ = now;
            std::fprintf(stderr, "NATIVE_NET no tick for %.0f s: waiting at tick %llu for the turns of players (bits) %u\n", now - netTickedAt_,
                         static_cast<unsigned long long>(net_->nextTick()), missing);
        }
        if (const std::uint32_t waits = net_->waitingFor(); waits != netWaitingFor_) {  // a link dropped, or back
            netWaitingFor_ = waits;
            std::fprintf(stderr, waits != ~0u ? "NATIVE_NET the link to player %u dropped at tick %llu: waiting for it\n" : "NATIVE_NET the link is back%.0u at tick %llu\n",
                         waits != ~0u ? waits + 1 : 0u, static_cast<unsigned long long>(world.tick));
            hud_.notice(waits != ~0u ? "A player's connection dropped - waiting for it to come back." : "The connection is back.", world.tick);
        }
        for (std::uint32_t s = 0; net_ != nullptr && s < net_->sides(); ++s)  // a guest gone while others play on: said once
            if (net_->gone(s) && !netToldGone_[s] && net_->others() != 0) {
                netToldGone_[s] = true;
                std::fprintf(stderr, "NATIVE_NET player %u has left at tick %llu\n", s + 1, static_cast<unsigned long long>(world.tick));
                hud_.notice("A player has left the game: the computer takes its keeper.", world.tick);
            }
        if (!net_->error().empty() || !net_->pump()) netEnd(net_->error());
    }
    if (net_ != nullptr) simulation.advance((now - lastTick_) * netSpeed_, 10 * static_cast<int>(netSpeed_ + 1));
    lastTick_ = now;
    return net_ != nullptr;
}

bool GameSession::frame(std::uint32_t hostSession, double now, Frame& out, std::string& error) {
    dk2::game::World& world = world_;
    dk2::game::Simulation& simulation = *simulation_;
    const bool fog = setup_.fog, skirmish = setup_.skirmish;
    const std::string& levelName = setup_.level;
    Sounds& sounds = host_.sounds;
    const auto t0 = Clock::now();
    if (lastTick_ < 0) lastTick_ = lastEffects_ = now;
    if (possessPending_ && world.tick >= 2 * dk2::game::kTicksPerSecond) {  // once its creatures stand
        for (const dk2::game::Creature& c : world.creatures)
            if (c.owner == keeper_ && c.definition != simulation.balance().workerCreature && c.life.health > 0) {
                simulation.submit({dk2::game::Command::Kind::CastSpell, keeper_, c.position.x / dk2::game::kTile,
                                   c.position.y / dk2::game::kTile, dk2::game::spell::kPossession});
                break;
            }
        possessPending_ = false;
    }
    // A pet dungeon won does not end (0x403B29: the original asks "continue?" and the
    // keeper may stay): the realm is marked done, the keeper told, and play goes on.
    if (world.script.petDungeon && world.script.outcome == dk2::game::ScriptState::Outcome::Won) {
        world.script.outcome = dk2::game::ScriptState::Outcome::None;
        host_.campaign.win(levelName);
        if (!petWon_) hud_.notice("This realm is yours - the score is reached. Play on as long as you like.", world.tick);
        petWon_ = true;
    }
    if (!skirmish && outcome() == Hud::Input::Outcome::Won) host_.campaign.win(levelName);  // kept at once
    // (Over the network the game does not stop for an outcome - the other side plays on - and a menu pauses
    // it for both, through the lockstep; its pace is the host's. netStep() runs it, here and between frames.)
    if (net_ != nullptr) { ++netPaceFrames_; netStep(now); }
    else if ((outcome() == Hud::Input::Outcome::None || dk2::game::heartCollapseRunning(world)) && !menus_.open())
        simulation.advance((now - lastTick_) * setup_.speed, 10 * static_cast<int>(setup_.speed + 1));
    dungeons_.observe(world, simulation);
    lastTick_ = now;
    sounds.update();
    // Script events: logged, and flashing action points drawn as overlays.
    const auto flyTo = [&](double x, double y, double orbit) {
        flight_ = Flight{true, camera_.targetX, camera_.targetY, x, y, now, 1.5, orbit > 0 ? now + orbit : 0, orbit > 0 ? 0.35 : 0};
    };
    for (const dk2::game::ScriptEvent& e : world.script.events) {
        using TA = dk2::data::TriggerAction;
        const bool mine = !setup_.holdCamera && (e.action != TA::ZoomToActionPoint || e.b == keeper_);  // a player's zoom is its own
        // A pan to the point's centre tile ((x1 + x2) / 2), 25.6 x D^2 ms, half a second at most (0x442650); a
        // rotation then turns the yaw by its degrees (absolute: to them) over its seconds.
        const auto centre = [&](std::uint32_t id, double& x, double& y) {
            for (const dk2::data::ActionPoint& ap : world.actionPoints)
                if (ap.id == id) { x = (ap.x1 + ap.x2) / 2 + 0.5; y = (ap.y1 + ap.y2) / 2 + 0.5; return true; }
            return false;
        };
        if ((e.action == TA::ZoomToActionPoint || e.action == TA::RotateAroundActionPoint) && mine)
            if (double x = 0, y = 0; centre(e.a, x, y)) {
                const double d2 = (x - camera_.targetX) * (x - camera_.targetX) + (y - camera_.targetY) * (y - camera_.targetY);
                flyTo(x, y, 0.0);
                flight_.seconds = std::max(0.05, std::min(0.0256 * d2, 0.5));
                if (e.action == TA::RotateAroundActionPoint && (e.b >> 16 & 0x7FFF) > 0) {
                    const double degrees = double(std::int16_t(e.b & 0xFFFF)) * 3.14159265358979 / 180.0;
                    turn_ = Turn{true, camera_.yaw, (e.b & 0x80000000u) ? degrees : camera_.yaw + degrees, now, now + double(e.b >> 16 & 0x7FFF)};
                }
            }
        if (e.action == TA::FollowCameraPath && cameraPaths_.count(e.a) && !setup_.holdCamera)
            if (double x = 0, y = 0; centre(e.b, x, y)) {  // relative to the point's centre, in tiles (0x44A370)
                const bool intro = e.a >= 50 && e.a < 100;
                if (!widescreen_ && !pathPlay_.on) cinemaSkipped_ = false;  // a scene of its own: an earlier one tapped away does not hide it
                pathPlay_ = PathPlay{0, true, e.a, now, x, y, intro ? 7.0 : 0.0};
                if (intro)  // the newest of the keeper's creatures by the point
                    for (const dk2::game::Creature& c : world.creatures)
                        if (c.owner == keeper_ && c.id > pathPlay_.introduced && std::abs(double(c.position.x) / dk2::game::kTile - x) < 3 &&
                            std::abs(double(c.position.y) / dk2::game::kTile - y) < 3)
                            pathPlay_.introduced = c.id;
                if (statsOn()) {  // the path against the map: where the eye flies, what it looks at
                    double hx = 0, hy = 0;
                    cameraTarget(defs_, world, hx, hy, keeper_);
                    const std::vector<float>& path = cameraPaths_[e.a];
                    {
                        int rock = 0, off = 0, n = 0, seen = 0;
                        double sumHeart = 0, endHeart = -1;
                        for (std::size_t f = 0; f < camera_path::frames(path); f += 5) {
                            camera_path::Pose p;
                            if (!camera_path::pose(path, double(f), x, y, p)) continue;
                            ++n;
                            const int tx = int(std::floor(p.eye[0])), ty = int(std::floor(p.eye[1]));
                            if (!world.inside(tx, ty)) ++off;
                            else if (simulation.rules()[world.tile(tx, ty).terrain].solid && p.eye[2] > -2.0) ++rock;
                            if (p.forward[2] > 0.05) {
                                const double t = (-1.0 - p.eye[2]) / p.forward[2];
                                const double gx = p.eye[0] + p.forward[0] * t, gy = p.eye[1] + p.forward[1] * t;
                                endHeart = std::hypot(gx - hx, gy - hy);
                                sumHeart += endHeart;
                                ++seen;
                            }
                        }
                        std::fprintf(stderr, "NATIVE_PATH %s path %u origin %.1f,%.1f heart %.1f,%.1f: frames %d in-rock %d off-map %d look-to-heart mean %.2f end %.2f\n",
                                     setup_.level.c_str(), e.a, x, y, hx, hy, n, rock, off, seen ? sumHeart / seen : -1.0, endHeart);
                    }
                }
            }
        if (e.action == TA::ZoomTo && !setup_.holdCamera)  // to the creature (the trigger's own)
            for (const dk2::game::Creature& c : world.creatures)
                if (c.id == e.a) flyTo(double(c.position.x) / dk2::game::kTile, double(c.position.y) / dk2::game::kTile, 0.0);
        if (e.action == TA::SetWidescreen && (e.b == 0 || e.b == keeper_)) {
            widescreen_ = e.a != 0;
            cinemaSkipped_ = setup_.holdCamera;
        }
        std::fprintf(stderr, "NATIVE_SCRIPT {\"tick\":%llu,\"trigger\":%u,\"action\":%u,\"a\":%u,\"b\":%u}\n",
                     static_cast<unsigned long long>(world.tick), e.trigger, unsigned(e.action), e.a, e.b);
        if (e.action == dk2::data::TriggerAction::FlashActionPoint) flashing_[static_cast<std::uint8_t>(e.a)] = e.b != 0;
        std::uint32_t voice = 0;
        if (e.action == dk2::data::TriggerAction::PlaySpeech)  // the voice of the text the HUD shows (pet dungeons share one bank)
            voice = sounds.speech(world.script.petDungeon ? std::string("MyPetDungeon") : levelName, e.a);
        hud_.scriptEvent(e, world.tick, voice);
        const bool engine = e.trigger == dk2::game::kEngineEvent && e.action == dk2::data::TriggerAction::Information;
        if (engine && e.a == 0x81 && !skirmish) {  // Locate Hidden Land
            host_.campaign.unlockSecretFrom(levelName);
            hud_.notice("A hidden land is revealed", world.tick);
        }
        if (engine && e.a == 0x8c && !skirmish) {  // Transfer Creature
            host_.campaign.setTransfer(std::uint16_t(e.b >> 8), int(e.b & 0xFF));
            hud_.notice("The creature will follow you to the next land", world.tick);
        }
    }
    world.script.events.clear();
    // The first of a type the level introduces: its line, as the original speaks it. (Those owned at the start, or in a loaded game, are known.)
    for (const auto& [type, line] : level_.introductions) {
        if (std::find(met_.begin(), met_.end(), type) != met_.end()) continue;
        if (std::none_of(world.creatures.begin(), world.creatures.end(), [&, t = type](const dk2::game::Creature& c) { return c.owner == keeper_ && c.definition == t; })) continue;
        met_.push_back(type);
        if (metFirst_) continue;
        const dk2::game::ScriptEvent said{dk2::data::TriggerAction::PlaySpeech, line, 0, 0};
        hud_.scriptEvent(said, world.tick, sounds.speech(levelName, line));
    }
    metFirst_ = false;
    if (flight_.on) {  // the script's camera glides (smoothstep), then turns about its point
        const double t = std::clamp((now - flight_.start) / flight_.seconds, 0.0, 1.0), k = t * t * (3 - 2 * t);
        camera_.targetX = flight_.fromX + (flight_.toX - flight_.fromX) * k;
        camera_.targetY = flight_.fromY + (flight_.toY - flight_.fromY) * k;
        if (t >= 1.0 && now < flight_.orbitUntil) camera_.yaw += flight_.orbitRate * std::min(now - flightLast_, 0.1);
        flightLast_ = now;
        if (t >= 1.0 && now >= flight_.orbitUntil) flight_.on = false;
        native_world_camera::composeWorldCamera(camera_, composed_);
    }
    if (turn_.on) {  // linear (0x44A500 / 0x44A520)
        const double t = turn_.end > turn_.start ? std::clamp((now - turn_.start) / (turn_.end - turn_.start), 0.0, 1.0) : 1.0;
        camera_.yaw = turn_.from + (turn_.to - turn_.from) * t;
        if (t >= 1.0) turn_.on = false;
        native_world_camera::composeWorldCamera(camera_, composed_);
    }
    if (pathPlay_.on) {  // a camera path, 30 frames a second (0x44C1EE): its cinema bars meanwhile
        // The camera flies the path (CameraPath.h: the eye and the camera's axes a frame, from the
        // point's centre) until it ends or the player taps the scene away. At its end the keeper's
        // own camera takes its place: over the ground the path last looked at, from the same side.
        const std::vector<float>& path = cameraPaths_[pathPlay_.id];
        const std::size_t count = camera_path::frames(path);
        const double frame = pathPlay_.firstFrame + (now - pathPlay_.start) * 30.0;
        const bool over = frame >= double(count) - 1;
        camera_path::Pose pose;
        if (!cinemaSkipped_ && camera_path::pose(path, frame, pathPlay_.originX, pathPlay_.originY, pose)) {
            camera_path::compose(pose, host_.viewW, host_.viewH, composed_);
            pathFlown_ = true;
            if (over && pose.forward[2] > 0.15 && pose.eye[2] < camera_.targetZ - 0.5) {  // looking down at the ground from over it
                native_world_camera::WorldCameraState next = camera_;
                const double reach = (camera_.targetZ - pose.eye[2]) / pose.forward[2];
                const double fh = std::hypot(pose.forward[0], pose.forward[1]);
                next.targetX = pose.eye[0] + pose.forward[0] * reach;
                next.targetY = pose.eye[1] + pose.forward[1] * reach;
                if (fh > 1e-3) next.yaw = std::atan2(-pose.forward[1], -pose.forward[0]);
                DK2MCameraSetCommand tried{};
                if (native_world_camera::composeWorldCamera(next, tried)) camera_ = next;
            }
        }
        if (over) pathPlay_.on = false;
        if (over || cinemaSkipped_) {
            if (pathFlown_) native_world_camera::composeWorldCamera(camera_, composed_);
            pathFlown_ = false;
        }
    }
    if (setup_.frontEnd) {  // the hall's camera: the flights still to fly, else the view it rests on
        camera_path::Pose pose;
        bool posed = false;
        while (!feQueue_.empty() && !posed) {
            const auto it = cameraPaths_.find(feQueue_.front());
            const double frame = (now - feStart_) * 30.0 * kHallFlightSpeed;
            if (it == cameraPaths_.end() || frame >= double(camera_path::frames(it->second)) - 1) {
                feQueue_.erase(feQueue_.begin());  // flown (or not in the data): the next from now
                feStart_ = now;
                continue;
            }
            posed = camera_path::pose(it->second, frame, feOriginX_, feOriginY_, pose);
            if (!posed) feQueue_.erase(feQueue_.begin());
        }
        if (!posed) {  // at rest: the view's own still path, else where the flight to it ends
            const HallPaths& h = kHallPaths[std::size_t(feView_)];
            const auto still = cameraPaths_.find(feStill_ ? feStill_ : h.still), to = cameraPaths_.find(h.to);
            if (still != cameraPaths_.end() && (feStill_ || h.still)) posed = camera_path::pose(still->second, 0, feOriginX_, feOriginY_, pose);
            else if (to != cameraPaths_.end()) posed = camera_path::pose(to->second, 1e9, feOriginX_, feOriginY_, pose);
        }
        if (posed && camera_path::compose(pose, host_.viewW, host_.viewH, composed_)) feCamera_ = composed_;
    }
    if (!track_.empty()) {  // pictures: the camera where its track has it now (SessionHost::cameraTrack)
        std::size_t i = 0;
        while (i + 1 < track_.size() && track_[i + 1].t <= now) ++i;
        const TrackKey& a = track_[i];
        const TrackKey& b = track_[std::min(i + 1, track_.size() - 1)];
        const double k = b.t > a.t ? std::clamp((now - a.t) / (b.t - a.t), 0.0, 1.0) : 0.0;
        double v[7];
        for (int n = 0; n < 7; ++n) v[n] = a.v[n] + (b.v[n] - a.v[n]) * k;
        DK2MCameraSetCommand shot;
        if (native_world_camera::composeLookAt(v[0], v[1], -1.0 - v[2], v[3], v[4], -1.0 - v[5], host_.viewW, host_.viewH, shot)) {
            const float zoom = float(std::tan(0.5 * native_world_camera::kVerticalFieldOfView) /
                                     std::tan(0.5 * std::clamp(v[6], 5.0, 120.0) * native_world_camera::kPi / 180.0));
            for (const int n : {0, 4, 8, 12, 1, 5, 9, 13}) shot.view_proj[n] *= zoom;
            composed_ = shot;
            camera_.targetX = v[3];  // what is heard, and where the keeper's own view would be
            camera_.targetY = v[4];
        }
    }
    flashTiles_.clear();
    flashSolid_.clear();
    for (const dk2::data::ActionPoint& ap : world.actionPoints) {
        if (!flashing_[ap.id]) continue;
        for (int y = std::max(ap.y1, 0); y <= std::min(ap.y2, world.height - 1); ++y)
            for (int x = std::max(ap.x1, 0); x <= std::min(ap.x2, world.width - 1); ++x) {
                flashTiles_.push_back(y * world.width + x);
                flashSolid_.push_back(simulation.rules()[world.tile(x, y).terrain].solid);
            }
    }
    // Creatures and objects first (they give the shadows' casters), drawn after the ground and its shadows.
    worldStream_.viewCamera = composed_;  // last frame's camera: culls creatures off screen
    if (!(layer_.settings().glow == glow_)) applyGlow();  // a graphics mod switched
    worldStream_.setEntering(pathPlay_.on && !cinemaSkipped_ && pathPlay_.introduced != 0
                                 ? WorldStream::Entering{pathPlay_.introduced, float(pathPlay_.originX), float(pathPlay_.originY), now - pathPlay_.start}
                                 : WorldStream::Entering{});
    worldStream_.build(world, simulation.alpha(), now, worldPart_, worldCommands_);
    // The map as the original draws it (MapRenderer.h).
    fogOfWar_->lift(pathPlay_.on && !cinemaSkipped_);  // a scripted flight shows the land as it is, as the original does; then the fog is back
    const dk2::game::World& seenWorld = fogOfWar_->view(world);  // unexplored tiles as the Fog Of War terrain
    map_->update(seenWorld);
    map_->setCeiling(possessedId_ != 0 || setup_.ceilingAlways);  // in a body: the ceiling over it (config [ceiling])
    liquidShore_->update(seenWorld);
    stream_.clear();
    streamCommands_ = 0;
    map_->emitGround(seenWorld, composed_, handValid_ ? std::optional<MapRenderer::Point>({handX_, handY_, hoverZ_}) : std::nullopt, &worldPart_,
                     stream_, streamCommands_);
    worldAt_ = stream_.size();
    stream_.insert(stream_.end(), worldPart_.begin(), worldPart_.end());
    streamCommands_ += worldCommands_;
    map_->emitFixtures(seenWorld, composed_, now, simulation.alpha(), stream_, streamCommands_);
    fogOfWar_->emit(world, composed_, now, stream_, streamCommands_);
    const auto seen = [&](const dk2::game::Fixed3& at) {
        return fogOfWar_->seen(world, (at.y / dk2::game::kTile) * world.width + at.x / dk2::game::kTile);
    };
    // Effects the simulation set off (Effects.h), seen ones only.
    if (fog)
        world.effects.erase(std::remove_if(world.effects.begin(), world.effects.end(),
                                           [&](const dk2::game::World::VisualEffect& e) { return !seen(e.at); }),
                            world.effects.end());
    roomEffects(world, now, fog);
    effects_.take(world);
    // Sounds: heard from the camera's spot, those in the fog not at all (as effects).
    sounds.setListener(float(camera_.targetX), float(camera_.targetY));
    {  // a casino's party drowns the music near it (0x4D6270)
        float duck = 1.0f;
        for (const dk2::game::Room& r : world.rooms) {
            if (r.discoUntil <= world.tick || r.tiles.empty()) continue;
            const std::int32_t t = r.tiles[r.tiles.size() / 2];
            const float dx = float(t % world.width) + 0.5f - float(camera_.targetX), dy = float(t / world.width) + 0.5f - float(camera_.targetY);
            duck = std::min(duck, std::min(std::sqrt(dx * dx + dy * dy), 45.0f) / 45.0f);
        }
        sounds.duckMusic(duck);
    }
    // Room ambience (Rooms.kwd sound category, UpdateRoomAmbience): every 3-7 s one of the rooms
    // within 12 tiles of the camera plays one of its ambience events (746, 747: a prison's drips and
    // creaks, a temple's water). NATIVE POLICY on the rate and the pick.
    if (now >= nextAmbience_) {
        static std::minstd_rand rng(77);
        nextAmbience_ = now + 3.0 + (rng() % 4000) / 1000.0;
        std::vector<const dk2::game::Room*> near;
        for (const dk2::game::Room& r : world.rooms) {
            if (r.tiles.empty() || r.owner == 0) continue;
            const std::int32_t t = r.tiles[r.tiles.size() / 2];
            const double dx = t % world.width + 0.5 - camera_.targetX, dy = t / world.width + 0.5 - camera_.targetY;
            if (dx * dx + dy * dy < 144 && (!fog || seen(dk2::game::World::tileCenter(t % world.width, t / world.width)))) near.push_back(&r);
        }
        if (!near.empty()) {
            const dk2::game::Room& r = *near[rng() % near.size()];
            const std::int32_t t = r.tiles[rng() % r.tiles.size()];
            world.sounds.push_back({dk2::data::DefinitionKind::Rooms, r.definition, std::uint16_t(rng() % 2 ? 746 : 747),
                                    dk2::game::World::tileCenter(t % world.width, t / world.width), false});
        }
    }
    if (fog) world.sounds.erase(std::remove_if(world.sounds.begin(), world.sounds.end(), [&](const dk2::game::World::SoundCue& c) { return !c.everywhere && !seen(c.at); }), world.sounds.end());
    sounds.cues(defs_, world.sounds);  // what the frame's ticks set off, as one batch: a room dragged out is one sound, not its tiles'
    world.sounds.clear();
    adviseCountdown();
    directMusic();
    adviseNotices(now);
    effects_.ambient(world, now, fog ? std::function<bool(std::int32_t)>([this](std::int32_t t) { return fogOfWar_->seen(world_, t); })
                                     : std::function<bool(std::int32_t)>());
    effects_.step(now - lastEffects_);
    effects_.shots(world, worldStream_.shotsAt(), fog ? std::function<bool(const dk2::game::Fixed3&)>(seen) : std::function<bool(const dk2::game::Fixed3&)>());
    lastEffects_ = now;
    effects_.emitMeshes(models_, stream_, streamCommands_);
    std::vector<dk2::render::PointLight> lights = effects_.lights();
    lights.insert(lights.end(), worldStream_.lights().begin(), worldStream_.lights().end());
    // The hand: what it holds hangs from its fingers - under the pointer, where the hand's art has
    // its pinch (HoldThing's hot spot), on a plane above the walls' tops; the hand is drawn over the
    // frame after, so its fingers close over the creature's scruff. Without a pointer (a touch
    // screen between touches): above the tile last pointed at.
    constexpr double kHeld = -3.6;
    double heldX = hoverX_ + 0.5, heldY = hoverY_ + 0.5;
    const dk2::game::Player* holder = world.player(keeper_);
    const bool holding = holder != nullptr && !holder->hand.empty() &&
                         ((cursorU_ >= 0 && native_interactive_selection::pickPlane(composed_, cursorU_, cursorV_, kHeld, heldX, heldY)) ||
                          world.inside(hoverX_, hoverY_));
    // The hand is a picture of one size on the screen whatever the camera's height, so what hangs from
    // it is too: a tile's height at the pinch is measured on the screen, and the creature scaled to
    // stand a fixed number of the hand's art pixels tall (150 a tile of its height: an imp about as tall as the hand).
    float heldScale = 1.7f;
    if (holding) {
        const float* m = composed_.view_proj;  // column-major
        const auto onScreen = [&](double x, double y, double z, float& sx, float& sy) {
            const double cx = m[0] * x + m[4] * y + m[8] * z + m[12], cy = m[1] * x + m[5] * y + m[9] * z + m[13],
                         cw = m[3] * x + m[7] * y + m[11] * z + m[15];
            if (!(cw > 1e-6)) return false;
            sx = float((cx / cw * 0.5 + 0.5) * ui_.canvas().x);
            sy = float((0.5 - cy / cw * 0.5) * ui_.canvas().y);
            return true;
        };
        float ax = 0, ay = 0, bx = 0, by = 0;
        if (onScreen(heldX, heldY, kHeld, ax, ay) && onScreen(heldX, heldY, kHeld - 1.0, bx, by)) {
            const float tile = std::hypot(bx - ax, by - ay);  // points a tile of height, there
            if (tile > 1.0f) heldScale = std::clamp(150.0f * Hud::handScale(ui_) / tile, 0.3f, 12.0f);
            if (statsOn()) std::fprintf(stderr, "NATIVE_HAND tile %.1f points, hand %.2f, scale %.2f\n", double(tile), double(Hud::handScale(ui_)), double(heldScale));
        }
    }
    // NATIVE POLICY: a light of the hand's own on what it holds - up there no torch reaches, and
    // the creature hung black against the floor. Beside and above it, as far as its size: with the
    // camera high the creature is drawn several times its floor size and the light goes with it.
    if (holding)
        lights.push_back({float(heldX), float(heldY) + 0.3f * heldScale, float(kHeld) - 0.4f * heldScale, 1.0f, 0.94f, 0.82f,
                          std::min(3.9f, 1.3f * heldScale), std::clamp(0.8f * heldScale, 1.3f, 5.0f), false, false});
    map_->setTransientLights(std::move(lights));
    {  // the glows of what carries a light (config [glow]): halos and sparks, drawn with the effects' sprites
        std::vector<Effects::View> glows;
        glows.reserve(worldStream_.sprites().size());
        for (const WorldStream::GlowSprite& g : worldStream_.sprites())
            glows.push_back({g.x, g.y, g.z, g.radius, g.radius, g.alpha, {g.rgb[0], g.rgb[1], g.rgb[2]}, glowTexture_, true, false});
        effects_.setExtra(std::move(glows));
    }
    effects_.emit(composed_, stream_, streamCommands_);
    // The hall's map (0x4DEF30: thirty objects at the map's tile - the land, a piece a level, the five
    // secret lands, the last of them only under a full moon): each level's piece as the campaign
    // stands with it - its materials' "_D" texture once conquered, the plain one otherwise - and the
    // arrows blinking over a land that may be played: the game's own picture of the table
    // (BackdropMap.png, a new campaign) has the first land plain green under a solid arrow.
    // INFERRED: "_D" for a conquered land and when the arrows show (OpenKeeper's notes); the third
    // texture, "_E", is the notes' blue highlight of the lands ahead and is not used. Secret lands
    // stand once found; the fifth is left out.
    if (setup_.frontEnd && feSpotsFound_) {
        const bool lit = std::fmod(now, 1.0) < 0.62;
        // The land just won: as it was while the camera comes, then flickering into its conquered look, then the
        // arrows on. NATIVE POLICY: the flicker and its times are ours.
        constexpr double kConquerWait = 0.7, kConquerFlicker = 1.4, kConquerStep = 0.14;
        const std::string turning = dk2::data::lower(host_.conquered);
        bool turned = turning.empty() || feSpots_.count(turning) == 0, turningLit = false;
        if (!turned) {
            if (feConquerAt_ < 0 && feView_ == HallView::Table && feQueue_.empty()) feConquerAt_ = now;
            const double t = feConquerAt_ < 0 ? 0 : now - feConquerAt_ - kConquerWait;
            turned = t >= kConquerFlicker;
            turningLit = t > 0 && int(t / kConquerStep) % 2 == 0;
        }
        // The land pointed at rises off the table with the sound of stone, its arrow red and steady, and sinks
        // back slower. How far (0.025 of a tile) and how long (0.25 s, 1.5 s) from OpenKeeper's notes.
        const float past = float(std::clamp(now - feLiftAt_, 0.0, 0.1));
        feLiftAt_ = now;
        for (const auto& [level, spot] : feSpots_) {
            const bool pointed = level == fePointed_ && turned;
            float& up = feLift_[level];
            if (pointed && up <= 0) host_.sounds.interface("OBJECT_FE_MAP", 810);
            up = std::clamp(up + (pointed ? past / 0.25f : -past / 1.5f), 0.0f, 1.0f);
            const float lift = 0.025f * up;
            const bool secret = level.rfind("secret", 0) == 0;
            if (secret && !host_.campaign.open(level)) continue;
            const bool won = host_.campaign.won(level) && (turned || level != turning || turningLit);
            hallPiece(secret ? "Secret_Level" + level.substr(6) : "3dmap_" + level, feMapX_, feMapY_, 0, won ? "_D" : "", lift);
            if (turned && (lit || pointed) && host_.campaign.ahead(level))
                hallPiece("3dmap" + level + "_arrows", feMapX_, feMapY_, 0, "", lift, pointed ? 0xFFFF3C1Eu : 0xFFFFFFFFu);
        }
        // The pet behind the bars of the hall's low-x bay (the view the paths call "2nd right"), as the game's own pictures of that
        // view have it (BackdropMPD1..6: a dwarf after the first pet dungeon, a taller hero after each
        // further one; none before any). Its place and the heroes' order from OpenKeeper's notes.
        static const char* kPets[] = {"Dwarf", "Guard", "Knight", "Lord Of The Land", "Prince Balder", "King Reginald"};
        static const int kShown = std::getenv("DK2_FE_PET") ? std::atoi(std::getenv("DK2_FE_PET")) : 0;  // a pet by number (captures)
        for (int n = 6; n >= 1; --n)
            if (host_.campaign.won("mpd" + std::to_string(n)) || n == kShown) {
                if (const dk2::data::Definition* d = defs_.creatures().findByName(kPets[n - 1]))
                    models_.emit(*d, AnimSlot::Idle, now, feMapX_ - 1.3f, feMapY_ - 1.0f, -1.0f, 0.0f, 0xFFFFFFFFu, stream_, streamCommands_);
                break;
            }
        // Not drawn: the seven My Pet Dungeon pieces (MPD_map1..7; 0x4DEF30 makes them on the room's
        // fourth tile, a tenth of a tile in from its edge, facing 0x600, all hidden) - where that
        // stands against the pet table's view, and which of them show, is not settled.
    }
    // What the hand holds (placed above, with its light): the last picked up at the pinch, the
    // others in a bunch about it - each a little aside, lower and turned - as large as reads beside
    // the hand, which is drawn far larger than a creature on the floor.
    if (holding)
        for (std::size_t i = 0; i < holder->hand.size() && i < 8; ++i) {
            const dk2::game::Creature& c = holder->hand[holder->hand.size() - 1 - i];
            const float side = i == 0 ? 0.0f : (i % 2 ? 1.0f : -1.0f) * 0.095f * heldScale * float((i + 1) / 2);
            if (const dk2::data::Definition* d = defs_.creatures().find(c.definition))
                // (The in-hand clip hangs the body below its origin: the origin is the scruff.)
                models_.emit(*d, AnimSlot::InHand, now + i * 0.3, float(heldX) + side, float(heldY) - 0.03f * heldScale * float(i), float(kHeld) + 0.035f * heldScale * float(i),
                             0.9f * float(i), worldStream_.look(c.definition).tint, stream_, streamCommands_, true, nullptr, 0, 0, uniqueLook(*d, c),
                             worldStream_.look(c.definition).scale * heldScale);
        }
    const auto beforeUploads = stream_.size();
    if (const std::vector<std::uint8_t> minimap = hud_.takeTextureCommands(); !minimap.empty()) {  // the redrawn minimap
        stream_.insert(stream_.begin(), minimap.begin(), minimap.end());
        ++streamCommands_;
    }
    // Model textures first: only those not sent to this host yet (all again for a new host).
    if (modelTexturesSession_ != hostSession) {
        modelTexturesSession_ = hostSession;
        modelTextureBytesSent_ = 0;
        modelTextureCommandsSent_ = 0;
    }
    if (modelTexturesSession_ != clipsSession_) {  // a new host holds no clips
        clipsSession_ = modelTexturesSession_;
        clipBytesSent_ = 0;
        clipCommandsSent_ = 0;
    }
    if (models_.clipCommandCount() > clipCommandsSent_) {  // clips first drawn this frame, before the draws that use them
        const auto& all = models_.clipCommands();
        stream_.insert(stream_.begin(), all.begin() + std::ptrdiff_t(clipBytesSent_), all.end());
        streamCommands_ += models_.clipCommandCount() - clipCommandsSent_;
        clipBytesSent_ = all.size();
        clipCommandsSent_ = models_.clipCommandCount();
    }
    if (models_.textureCommandCount() > modelTextureCommandsSent_) {
        const auto& all = models_.textureCommands();
        stream_.insert(stream_.begin(), all.begin() + std::ptrdiff_t(modelTextureBytesSent_), all.end());
        streamCommands_ += models_.textureCommandCount() - modelTextureCommandsSent_;
        modelTextureBytesSent_ = all.size();
        modelTextureCommandsSent_ = models_.textureCommandCount();
    }
    // Where the creatures' draws begin, for picking - taken here: the render layer adds its own commands behind the stream.
    worldStream_.pickPrefix = stream_.size() - beforeUploads + worldAt_;
    for (std::size_t i = 0; i < world.tiles.size(); ++i) gridTerrain_[i] = seenWorld.tiles[i].terrain;
    const native_render_layer::TerrainGrid grid{world.width, world.height, gridTerrain_.data()};
    const std::uint8_t* bytes = stream_.data();
    std::size_t size = stream_.size();
    std::uint32_t commands = streamCommands_;
    std::vector<NamedSceneTexture> modelNames;
    for (const ModelTexture& t : models_.textures()) {
        NamedSceneTexture n{t.wireId, t.width, t.height, {}};
        std::strncpy(n.name, t.name.c_str(), sizeof n.name - 1);
        modelNames.push_back(n);
    }
    const auto tBuilt = Clock::now();
    if (!layer_.process(grid, composed_, hostSession, modelNames, stream_, bytes, size, commands)) {
        error = "render layer rejected the world stream";
        return false;
    }
    // Hover colour: white digging; building, green where the room can go, red where not.
    const std::uint16_t room = tool_.kind == Tool::Room ? tool_.id : std::uint16_t(0);
    std::uint32_t hoverColor = 0x60FFFFFFu;
    if (room != 0 && world.inside(hoverX_, hoverY_)) {
        const dk2::game::Tile& t = world.tile(hoverX_, hoverY_);
        const dk2::game::TerrainRule& r = simulation.rules()[t.terrain];
        const dk2::data::Definition* d = defs_.rooms().find(room);
        const dk2::game::Player* p = world.player(keeper_);
        const bool can = d && p && t.owner == keeper_ && t.roomIndex < 0 && !r.solid && r.owned && !r.room &&
                         p->gold >= dk2::game::RoomRule::from(*d).cost &&
                         (simulation.balance().everythingAvailable ||
                          dk2::data::availabilityOf(world.availability, dk2::data::AvailabilityKind::Room, keeper_, room) ==
                              dk2::data::AvailabilityValue::Available);
        hoverColor = can ? 0x7040FF40u : 0x70FF3030u;
    }
    // The area being dragged: the tiles it would tag (amber), untag (grey) or build on (green).
    std::uint32_t selectionColor = 0;
    const std::vector<std::int32_t> selection =
        mapInput_.selection({world, simulation, keeper_, tool_, hoverX_, hoverY_, (buttons_ & 1u) != 0}, selectionColor);
    // The cursor's tile is lit only where an order can go: seen tiles, and the fog for the pick (0x512D20).
    const bool hoverSeen = world.inside(hoverX_, hoverY_) &&
                           (world.exploredBy(hoverY_ * world.width + hoverX_, keeper_) || (tool_.kind == Tool::Dig && room == 0));
    worldStream_.overlays(world, keeper_, hoverSeen ? hoverX_ : -1, hoverSeen ? hoverY_ : -1, hoverZ_, hoverColor, flashTiles_, flashSolid_,
                          now, selection, selectionColor, overlay_, overlayCommands_);
    uiCommands_.clear();
    std::uint32_t uiCommandCount = 0;
    const bool showUi = !uiHidden_ || menus_.open();  // H hides it (a menu shows through)
    if (showUi) writeUi(ui_.draw(), uiCommands_, uiCommandCount);
    else overlay_.clear(), overlayCommands_ = 0;
    if (overlayCommands_ != 0 || uiCommandCount != 0) {  // overlays after all world geometry, unlit; the interface last
        framed_.assign(bytes, bytes + size);
        framed_.insert(framed_.end(), overlay_.begin(), overlay_.end());
        framed_.insert(framed_.end(), uiCommands_.begin(), uiCommands_.end());
        bytes = framed_.data();
        size = framed_.size();
        commands += overlayCommands_ + uiCommandCount;
    }
    out.clear = clear_;
    out.camera = composed_;
    worldStream_.pickCamera = composed_;
    out.bytes = bytes;
    out.size = size;
    out.commands = commands;
    ++frames_;
    buildMsSum_ += std::chrono::duration<double, std::milli>(tBuilt - t0).count();
    layerMsSum_ += msSince(tBuilt);
    frameMsSum_ += msSince(t0);
    if (++frameMsCount_ == 300 && statsOn()) {
        const MapRenderer::Stats mapStats = map_->takeStats();
        int tagged = 0, working = 0;
        for (const dk2::game::Tile& t : world.tiles) tagged += (t.tagged & (1u << keeper_)) != 0;
        for (const dk2::game::Creature& c : world.creatures) working += c.job.kind != dk2::game::JobKind::None;
        const dk2::game::Player* p = world.player(keeper_);
        std::fprintf(stderr, "NATIVE_LEVEL_FRAME {\"frame\":%u,\"tick\":%llu,\"producer_ms\":%.2f,\"build_ms\":%.2f,"
                     "\"layer_ms\":%.2f,\"rebuilds\":%d,\"rebuild_ms\":%.1f,\"pieces_ms\":%.1f,\"shadow_casters\":%u,\"shadow_decals\":%u,\"bytes\":%zu,\"tagged\":%d,\"working\":%d,\"gold\":%lld,\"mana\":%lld}\n",
                     frames_, static_cast<unsigned long long>(world.tick), frameMsSum_ / frameMsCount_, buildMsSum_ / frameMsCount_,
                     layerMsSum_ / frameMsCount_, mapStats.rebuilds, mapStats.rebuilds ? mapStats.rebuildMs / mapStats.rebuilds : 0.0,
                     mapStats.rebuilds ? mapStats.piecesMs / mapStats.rebuilds : 0.0, mapStats.shadowCasters, mapStats.shadowDecals, size,
                     tagged, working, p ? static_cast<long long>(p->gold) : 0ll, p ? static_cast<long long>(p->mana) : 0ll);
        buildMsSum_ = layerMsSum_ = frameMsSum_ = 0;
        frameMsCount_ = 0;
    }
    return true;
}

void GameSession::hallSpots() {
    dk2::game::World& world = world_;
    // The levels' places on the map: each piece's middle and top, from its own vertices, where the
    // room builder stands the map (RoomGeometry: the hall's eleventh tile, a floor's height up).
    for (const dk2::game::Room& r : world.rooms) {
        const dk2::data::Definition* def = defs_.rooms().find(r.definition);
        if (def == nullptr || def->raw.size() <= 0x395 || def->raw[0x395] != 12 || r.tiles.size() < 11) continue;
        std::vector<std::int32_t> tiles(r.tiles);
        std::sort(tiles.begin(), tiles.end());
        const float cx = float(tiles[10] % world.width) + 0.5f, cy = float(tiles[10] / world.width) + 0.5f;
        feMapX_ = cx;
        feMapY_ = cy;
        for (int n = 1; n <= 20; ++n)
            for (const char* way : {"", "a", "b", "c"}) {
                // The map's own pieces: 6 and 15 in two ways, 11 in three, the rest whole (RoomGeometry).
                const int ways = n == 6 || n == 15 ? 2 : n == 11 ? 3 : 0;
                if ((ways == 0) != (way[0] == 0) || (ways != 0 && way[0] - 'a' >= ways)) continue;
                const std::string level = "level" + std::to_string(n) + way;
                hallLand(level, "3dmap_" + level, cx, cy);
            }
        for (int n = 1; n <= 4; ++n) hallLand("secret" + std::to_string(n), "Secret_Level" + std::to_string(n), cx, cy);
    }
}

// A level's piece of the map: its middle and top, and its triangles for the pointer.
void GameSession::hallLand(const std::string& level, const std::string& mesh, float cx, float cy) {
    std::vector<std::uint8_t> scratch;
    std::uint32_t count = 0;
    if (!models_.emitMesh(mesh, cx, cy, -1.0f, 0, scratch, count)) return;
    std::vector<std::array<float, 3>>& land = feLands_[level];
    double sum[3] = {0, 0, 0}, top = 0, vertices = 0;
    for (std::size_t at = 0; at + sizeof(DK2MDrawMeshInlineCommand) <= scratch.size();) {
        DK2MDrawMeshInlineCommand draw;
        std::memcpy(&draw, scratch.data() + at, sizeof draw);
        if (draw.header.size < sizeof draw || at + draw.header.size > scratch.size()) break;
        std::vector<std::array<float, 3>> points;
        for (std::uint32_t k = 0; k < draw.vertex_count; ++k) {
            DK2MMeshVertex v;
            std::memcpy(&v, scratch.data() + at + sizeof draw + std::size_t(k) * sizeof v, sizeof v);
            sum[0] += v.px; sum[1] += v.py; sum[2] += v.pz;
            top = vertices == 0 ? v.pz : std::min<double>(top, v.pz);
            ++vertices;
            points.push_back({v.px, v.py, v.pz});
        }
        const std::size_t indices = at + sizeof draw + std::size_t(draw.vertex_count) * sizeof(DK2MMeshVertex);
        for (std::uint32_t k = 0; k < draw.index_count / 3 * 3; ++k) {
            std::uint16_t i = 0;
            std::memcpy(&i, scratch.data() + indices + std::size_t(k) * sizeof i, sizeof i);
            land.push_back(i < points.size() ? points[i] : std::array<float, 3>{});
        }
        at += draw.header.size;
    }
    if (vertices > 0) feSpots_[level] = {float(sum[0] / vertices), float(sum[1] / vertices), float(top)};
}

// A piece of the hall drawn this frame, a floor's height up; `suffix` picks its materials' other
// texture by name ("<texture>_D"), where the game has one.
void GameSession::hallPiece(const std::string& mesh, float x, float y, float yaw, const char* suffix, float lift, std::uint32_t tint) {
    const std::size_t from = stream_.size();
    if (!models_.emitMesh(mesh, x, y, -1.0f - lift, yaw, stream_, streamCommands_)) return;
    for (std::size_t at = from; at + sizeof(DK2MDrawMeshInlineCommand) <= stream_.size();) {
        DK2MDrawMeshInlineCommand draw;
        std::memcpy(&draw, stream_.data() + at, sizeof draw);
        if (draw.header.size < sizeof draw) break;
        if (tint != 0xFFFFFFFFu) {
            draw.tint = tint;
            std::memcpy(stream_.data() + at, &draw, sizeof draw);
        }
        std::string name;
        for (const ModelTexture& t : models_.textures()) if (t.wireId == draw.texture_id) name = t.name;
        if (!name.empty())
            if (const std::uint32_t other = models_.textureId(name + suffix); other != 0 && suffix[0] != 0) {
                draw.texture_id = other;
                std::memcpy(stream_.data() + at, &draw, sizeof draw);
            }
        at += draw.header.size;
    }
}

bool GameSession::frontEndSpot(const std::string& level, dk2::ui::Vec2& at) const {
    const auto it = feSpots_.find(dk2::data::lower(level));
    if (it == feSpots_.end()) return false;
    float depth = 0;
    const dk2::ui::Vec2 c = ui_.canvas();
    return hallPoint(it->second, at, depth) && at.x > -0.1f * c.x && at.x < 1.1f * c.x && at.y > -0.1f * c.y && at.y < 1.1f * c.y;
}

bool GameSession::hallPoint(const std::array<float, 3>& p, dk2::ui::Vec2& at, float& depth) const {
    const float* m = feCamera_.view_proj;  // column-major; the hall's last drawn view (the input step composes the keeper's own in between)
    depth = m[3] * p[0] + m[7] * p[1] + m[11] * p[2] + m[15];
    if (!(depth > 0.05f)) return false;
    const float cx = (m[0] * p[0] + m[4] * p[1] + m[8] * p[2] + m[12]) / depth, cy = (m[1] * p[0] + m[5] * p[1] + m[9] * p[2] + m[13]) / depth;
    at = {(cx * 0.5f + 0.5f) * ui_.canvas().x, (0.5f - cy * 0.5f) * ui_.canvas().y};
    return true;
}

std::string GameSession::frontEndLand(dk2::ui::Vec2 at) const {
    std::string found;
    if (feView_ != HallView::Table || frontEndFlying()) return found;  // the camera is not at the map
    float nearest = 0;
    for (const auto& [level, land] : feLands_) {
        if (level.rfind("secret", 0) == 0 && !host_.campaign.open(level)) continue;  // not found: not there
        for (std::size_t i = 0; i + 2 < land.size(); i += 3) {
            dk2::ui::Vec2 p[3];
            float depth[3];
            if (!hallPoint(land[i], p[0], depth[0]) || !hallPoint(land[i + 1], p[1], depth[1]) || !hallPoint(land[i + 2], p[2], depth[2])) continue;
            const auto side = [&](const dk2::ui::Vec2& a, const dk2::ui::Vec2& b) { return (b.x - a.x) * (at.y - a.y) - (b.y - a.y) * (at.x - a.x); };
            const float u = side(p[1], p[2]), v = side(p[2], p[0]), w = side(p[0], p[1]), area = u + v + w;
            if (std::fabs(area) < 1e-6f || !((u >= 0 && v >= 0 && w >= 0) || (u <= 0 && v <= 0 && w <= 0))) continue;
            const float away = area / (u / depth[0] + v / depth[1] + w / depth[2]);  // as far as the piece is under the point
            if (found.empty() || away < nearest) { found = level; nearest = away; }
        }
    }
    return found;
}

void GameSession::frontEndGo(HallView view, double now) {
    if (view == feView_) return;
    // Every flight starts or ends at the entry: back to it from another view first. A flight under
    // way is let go (the camera cuts to the next one's start: both are at or near the entry).
    feQueue_.clear();
    // The briefing alone is reached from the table and left to it.
    const auto back = [&](HallView v) { if (v != HallView::Entry) feQueue_.push_back(kHallPaths[std::size_t(v)].back); };
    const auto to = [&](HallView v) { if (v != HallView::Entry) feQueue_.push_back(kHallPaths[std::size_t(v)].to); };
    HallView from = feView_;
    if (from == HallView::Briefing) { back(from); from = HallView::Table; }
    const HallView by = view == HallView::Briefing ? HallView::Table : view;
    if (from != by) { back(from); to(by); }
    if (view == HallView::Briefing) to(view);
    feView_ = view;
    feStart_ = now;
}

// Config [glow] to the world stream: each named creature's entry by its id (a mod's creature made from one takes
// its origin's unless it has its own), and the halo's picture - a soft round light, brightest in the middle.
void GameSession::applyGlow() {
    glow_ = layer_.settings().glow;
    glowOf_.clear();
    static const bool kPlain = std::getenv("DK2_GLOW_PLAIN") != nullptr;  // the lights alone, whatever the config says: to compare
    if (!glow_.enabled || kPlain) {
        worldStream_.setGlow(nullptr);
        return;
    }
    if (glowTexture_ == 0) {
        constexpr int kSize = 64;
        std::vector<std::uint8_t> bgra(std::size_t(kSize) * kSize * 4);
        for (int y = 0; y < kSize; ++y)
            for (int x = 0; x < kSize; ++x) {
                const float dx = (float(x) + 0.5f) / float(kSize) * 2.0f - 1.0f, dy = (float(y) + 0.5f) / float(kSize) * 2.0f - 1.0f;
                const float r2 = std::min(dx * dx + dy * dy, 1.0f);
                // A bright middle on a wide, faint skirt that is gone at the edge.
                const float v = 0.55f * std::exp(-r2 * 14.0f) + 0.45f * (1.0f - r2) * (1.0f - r2) * (1.0f - r2);
                const auto c = std::uint8_t(std::clamp(v, 0.0f, 1.0f) * 255.0f + 0.5f);
                std::uint8_t* p = &bgra[(std::size_t(y) * kSize + x) * 4];
                p[0] = p[1] = p[2] = c;
                p[3] = 255;
            }
        glowTexture_ = models_.addTexture("native_glow", kSize, kSize, bgra);
    }
    for (const auto& [name, entry] : glow_.creatures)
        if (const dk2::data::Definition* d = defs_.creatures().findByName(name)) glowOf_[d->id] = entry;
    for (const dk2::data::Definition& made : defs_.creatures().all())  // a mod's creature made from one glows as it does
        if (!made.origin.empty() && !glowOf_.count(made.id))
            if (const auto it = glow_.creatures.find(made.origin); it != glow_.creatures.end()) glowOf_[made.id] = it->second;
    worldStream_.setGlow([this](std::uint16_t creature) -> const WorldStream::Glow* {
        const auto it = glowOf_.find(creature);
        return it == glowOf_.end() ? nullptr : &it->second;
    }, glow_.halo, glow_.motes, glow_.shadows);
}

}  // namespace native_game
