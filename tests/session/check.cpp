// A level played as a library: GameSession driven with no bridge, no host
// and no real clock - input states in, frames of DK2M bytes out. The pointer
// script is the one input bugs were found with: pick a room on the panel,
// right click it away, drag a dig area, tap one tile.
//   session_check <game dir> <render config>
#include "dk2_render/Relief.h"
#include "../native_frontend/NativeRenderConfig.h"
#include "CameraPath.h"
#include "GameSession.h"
#include "GameConfig.h"
#include "GameFolder.h"
#include "HudStyle.h"
#include "MinimapView.h"
#include "MoviePlayer.h"
#include "UnlockScene.h"

#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>

#define CHECK(c) do { if (!(c)) { std::fprintf(stderr, "FAIL %s:%d %s\n", __FILE__, __LINE__, #c); return 1; } } while (0)

int main(int argc, char** argv) {
    if (argc < 3) { std::fprintf(stderr, "usage: %s <game dir> <render config>\n", argv[0]); return 2; }
    const std::string scratch = argc > 3 ? argv[3] : "/tmp";
    {
        dk2::game::Balance balance;
        balance.traps[4].shot = 13;
        balance.traps[5].shot = 1;
        dk2::game::World world;
        world.tick = 10;
        for (int id : {4, 1, 3, 2, 5}) {
            auto& trap = world.traps.emplace_back();
            trap.id = id;
            trap.definition = id == 5 ? 5 : 4;
            trap.owner = id == 4 ? 4 : 3;
            trap.health = 100;
            trap.rechargedAt = id == 3 ? 9 : 10;
        }
        const auto next = [&](dk2::game::EntityId id) { return native_game::nextActiveAlarm(world, balance, 3, id); };
        CHECK(next(0) != nullptr && next(0)->id == 1);
        CHECK(next(1) != nullptr && next(1)->id == 2);
        CHECK(next(2) != nullptr && next(2)->id == 1);
        ++world.tick;
        CHECK(next(0) == nullptr);
        std::printf("session: alarm focus cycles through only the keeper's active alarms\n");
    }
    {
        // The panel's tabs are data: a mod's [hud] adds one after another, hides and orders them.
        const std::string path = scratch + "/hud_check.toml";
        if (FILE* f = std::fopen(path.c_str(), "w")) {
            std::fputs("[[hud.tab]]\nkey = \"defences\"\ntitle = \"Defences\"\nitems = [\"door:*\", \"trap:Sentry Trap\"]\nafter = \"rooms\"\n"
                       "[hud.tabs]\nhide = [\"workshop\"]\norder = [\"spells\"]\n[hud.colours]\nrainbow_neutral = true\n", f);
            std::fclose(f);
        }
        native_game::HudConfig config;
        std::string error;
        CHECK(native_game::loadHudConfig(path, config, error));
        native_game::PanelRegistry registry;
        CHECK(registry.tabs().size() == 4 && registry.tabs()[0].key == "creatures" && registry.tabs()[0].tall());
        registry.apply(config);
        std::string keys;
        for (const native_game::PanelTab& t : registry.tabs()) keys += t.key + " ";
        CHECK(keys == "spells creatures rooms defences ");
        CHECK(registry.tabs()[3].has("trap") && !registry.tabs()[3].tall() && config.rainbowNeutral == 1);
        // The neutral side shimmers with the clock; without one, and every other side, it is steady.
        using native_game::hud_style::flowerColour;
        const auto same = [](native_game::hud_style::Colour a, native_game::hud_style::Colour b) { return a.r == b.r && a.g == b.g && a.b == b.b; };
        CHECK(!same(flowerColour(dk2::game::kNeutralPlayer, 0.0), flowerColour(dk2::game::kNeutralPlayer, 1.0)));
        CHECK(same(flowerColour(dk2::game::kNeutralPlayer, 0.0), flowerColour(dk2::game::kNeutralPlayer, 7.0 / 3.0 + 0.01)));  // seven steps round
        CHECK(same(flowerColour(3, 0.0), flowerColour(3, 1.0)) && flowerColour(3, 0.0).r == 0xE6);
        std::printf("session: mods add, hide and order panel tabs; the neutral side's colour cycles\n");
    }
    {
        dk2::game::Balance b;
        b.treasuryRoom = 1;
        b.treasuryPerTile = 150;
        b.creaturesPerFirstPortal = 15;
        b.creaturesPerExtraPortal = 5;
        dk2::game::World w;
        w.width = 3; w.height = 1; w.tiles.resize(3);
        auto& treasury = w.rooms.emplace_back();
        treasury.definition = b.treasuryRoom;
        treasury.tiles = {0, 1};
        w.tiles[0].gold = 70;
        w.tiles[1].gold = 18;
        w.tiles[2].gold = 80;
        const auto [used, max] = native_game::roomCardCapacity(w, b, dk2::game::TerrainRules(dk2::data::GameDefinitions{}), {}, 0);
        CHECK(used == 88 && max == 300);
        CHECK(b.portalCreatureLimit(0) == 0 && b.portalCreatureLimit(1) == 15 && b.portalCreatureLimit(3) == 25);
        std::printf("session: treasury card uses stored gold and portal limit shares the arrival rule\n");
    }
    {
        dk2::game::World w;
        dk2::game::Player keeper;
        keeper.id = 3;
        keeper.specialsFound = 2;
        for (auto [def, owner] : {std::pair{117, 3}, {129, 3}, {120, 4}, {140, 3}, {127, 3}}) {
            auto& o = w.objects.emplace_back();
            o.id = w.newId();
            o.definition = def;
            o.owner = owner;
        }
        keeper.pendingSpecial = w.objects.back().id;
        const auto [found, total] = native_game::levelSpecials(w, keeper);
        CHECK(found == 2 && total == 4);
        std::printf("session: outcome counts missed owned boxes without counting a pending choice twice\n");
    }
    dk2::data::DataFiles files(argv[1]);
    {
        const auto bytes = [&](const char* asset) {
            std::ifstream in(files.path(asset), std::ios::binary);
            return std::vector<std::uint8_t>(std::istreambuf_iterator<char>(in), {});
        };
        native_game::CreatureModels models;
        std::string error;
        CHECK(models.init(bytes("Data/Meshes.WAD"), bytes("DK2TextureCache/EngineTextures.dir"),
                          bytes("DK2TextureCache/EngineTextures.dat"), error));
        dk2::ui::Ui ui;
        const std::vector<dk2::ui::Gesture> noInput;
        ui.begin({1280, 960}, 1, {}, noInput);
        const auto sparkle = models.textureId("TabletSparkle"), front = models.textureId("gui\\icons\\a-fight-00");
        CHECK(sparkle != 0 && front != 0);
        CHECK(models.emitHudMesh(ui, "Tablet", 640, 100, 200, 0.4f, front) && ui.draw().vertices().size() == 294);
        for (const auto& v : ui.draw().vertices()) CHECK(std::isfinite(v.x) && std::isfinite(v.y) && v.x > 500 && v.x < 780);
        std::printf("session: original Tablet projects 98 HUD triangles and its sparkle texture loads\n");
    }
    {  // One sound for a batch (Sounds::together, NATIVE POLICY): a dragged room's tiles are one cue, where the loudest is
        using Heard = native_game::Sounds::Heard;
        std::vector<Heard> cues;
        for (int i = 0; i < 25; ++i) cues.push_back({"bathhouse", 241, 28.5f + float(i % 5), 20.5f + float(i / 5), 0.5f + 0.01f * float(i), false});
        std::vector<Heard> one = native_game::Sounds::together(cues, 3.0f);
        CHECK(one.size() == 1 && one[0].gain > 0.739f && one[0].x == 32.5f && one[0].y == 24.5f);
        cues.push_back({"bathhouse", 241, 40.5f, 20.5f, 0.3f, false});   // the same sound far off: its own
        cues.push_back({"bathhouse", 245, 30.5f, 22.5f, 0.6f, false});   // another event in the same place
        cues.push_back({"lair", 241, 30.5f, 22.5f, 0.6f, false});        // another category's
        cues.push_back({"bathhouse", 241, 0, 0, 1.0f, true});            // heard everywhere, twice: once
        cues.push_back({"bathhouse", 241, 0, 0, 1.0f, true});
        one = native_game::Sounds::together(cues, 3.0f);
        CHECK(one.size() == 5 && one[0].gain > 0.739f && one[1].x == 40.5f && one[2].event == 245 && one[3].category == "lair" && one[4].everywhere);
        CHECK(native_game::Sounds::together(cues, -1.0f).size() == cues.size());  // same_tiles below 0: every cue
        CHECK(native_game::Sounds::together(cues, 0.0f).size() == 29);            // 0: only the same spot (the two everywhere)
        std::printf("session: 25 tiles built at once sound once; the same sound far off, another event and another category sound too\n");
    }
    native_game::Audio audio;  // never started: silent
    {  // The movies: which follows which level, what may be watched again, and how one ends.
        CHECK(native_game::movieAfter("Level6a") == "CutSceneLevel6" && native_game::movieAfter("level15b") == "CutSceneLevel15" &&
              native_game::movieAfter("Level20") == "Outro");
        for (const char* none : {"", "secret1", "MPD1", "FrontEnd3DLevel", "No Mans Land", "level", "level21", "Level1 copy"}) CHECK(native_game::movieAfter(none).empty());
        const std::vector<native_game::MovieEntry> all = native_game::movieEntries(files, [](const std::string& l) { return l == "level1" || l == "level6b"; });
        CHECK(all.empty() || (all.size() == 21 && all[0].seen && all[1].seen && !all[2].seen && all[6].seen && !all[20].seen && all[20].movie == "Outro"));
        std::string why;
        CHECK(!native_game::MoviePlayer::open(files, "NoSuchMovie", audio, why) && !why.empty());
        const std::filesystem::path broken = std::filesystem::temp_directory_path() / "flametal_broken.tgq";
        std::ofstream(broken, std::ios::binary) << "SCHl garbage that is no movie";
        dk2::data::Movie movie;
        CHECK(!movie.load(broken.string(), why));
        std::filesystem::remove(broken);
        if (!all.empty()) {
            CHECK(movie.load(native_game::movieFile(files, "BullfrogIntro"), why) && movie.pictures() == 189 && movie.width() == 320 && movie.height() == 480);
            std::vector<std::uint8_t> bgra;
            CHECK(movie.picture(188, bgra) && bgra.size() == 320u * 480u * 4u && !movie.sound().empty());
            const auto play = [&](DK2MInputState& in, double from, double to, native_game::MoviePlayer& p) {  // seconds it went on for, -1 to the end
                native_game::GameSession::Frame out;
                for (double t = from; t < to; t += 1.0 / 60) if (!p.frame(in, t, 1440, 900, out)) return t;
                return -1.0;
            };
            const auto event = [](DK2MInputState& in, std::uint16_t type, std::uint16_t code, int value) {
                in.events[in.event_write++ % DK2M_INPUT_EVENT_CAPACITY] = {type, code, value};
            };
            {  // to its own end; a button held since before it and a key that means nothing do not end it
                DK2MInputState in{};
                event(in, DK2M_INPUT_EVENT_BUTTON, 0, 1);
                std::unique_ptr<native_game::MoviePlayer> p = native_game::MoviePlayer::open(files, "BullfrogIntro", audio, why);
                CHECK(p && play(in, 10, 12, *p) < 0);
                event(in, DK2M_INPUT_EVENT_KEY, 0x1E, 1);
                const double end = play(in, 12, 30, *p);
                CHECK(end > 17.5 && end < 17.7);
            }
            {  // a click too soon after it began is the last screen's; a later one ends it, once let go of
                DK2MInputState in{};
                std::unique_ptr<native_game::MoviePlayer> p = native_game::MoviePlayer::open(files, "BullfrogIntro", audio, why);
                CHECK(p && play(in, 0, 0.2, *p) < 0);
                event(in, DK2M_INPUT_EVENT_BUTTON, 0, 1);
                CHECK(play(in, 0.2, 2, *p) < 0);
                event(in, DK2M_INPUT_EVENT_BUTTON, 0, 1);
                in.buttons = 1;
                CHECK(play(in, 2, 2.5, *p) < 0);
                in.buttons = 0;
                CHECK(play(in, 2.5, 3, *p) > 0);
            }
            {  // Esc
                DK2MInputState in{};
                std::unique_ptr<native_game::MoviePlayer> p = native_game::MoviePlayer::open(files, "INTRO", audio, why);
                CHECK(p && play(in, 0, 1, *p) < 0);
                event(in, DK2M_INPUT_EVENT_KEY, 0x01, 1);
                CHECK(play(in, 1, 2, *p) > 0);
            }
        }
    }
    native_game::Sounds sounds(audio, files);
    native_game::CampaignProgress campaign(scratch + "/session_check_campaign.txt");
    {  // What a won level gives: its own record, against what the next level newly has to build
        const auto names = [&](const char* level) { std::string all; for (const native_game::Unlock& u : native_game::unlocksOf(files, level)) all += std::string(u.name) + ","; return all; };
        CHECK(names("Level1") == "Library,Training Room," && names("level2") == "Treasury,Workshop,Sentry Trap,Wooden Door," && names("Level17") == "Temple,Fireburst Trap,");
        for (const char* none : {"Level3", "Level16", "Level20", "secret1", "MPD1", "No Such Level", ""}) CHECK(names(none).empty());
        std::string why;
        CHECK(!native_game::UnlockScene::open(files, "Level3", sounds, nullptr, why) && !why.empty());
        const auto play = [&](DK2MInputState& in, double from, double to, native_game::UnlockScene& u) {  // when it was over, -1: not by then
            native_game::GameSession::Frame out;
            for (double t = from; t < to; t += 1.0 / 60) if (!u.frame(in, t, 1440, 900, 1, out)) return t;
            return -1.0;
        };
        DK2MInputState in{};
        std::unique_ptr<native_game::UnlockScene> u = native_game::UnlockScene::open(files, "Level1", sounds, nullptr, why);
        const double end = u ? play(in, 10, 30, *u) : 0;
        CHECK(end > 17.9 && end < 18.1);  // the first, the last and the black after them
        u = native_game::UnlockScene::open(files, "Level1", sounds, nullptr, why);
        CHECK(u && play(in, 0, 1, *u) < 0);
        in.events[in.event_write++ % DK2M_INPUT_EVENT_CAPACITY] = {DK2M_INPUT_EVENT_KEY, 0x39, 1};
        CHECK(play(in, 1, 2, *u) > 0);
        std::printf("session: what a won level gives\n");
    }
    const std::string script = scratch + "/session_check_input.txt";
    if (FILE* f = std::fopen(script.c_str(), "w")) {
        std::fputs("0.2 0.50 0.40 0\n0.4 0.50 0.40 1\n0.6 0.50 0.40 0\n"                 // the opening's cinema bars tapped away
                   "1.0 0.2556 0.8406 0\n1.5 0.2556 0.8406 1\n1.6 0.2556 0.8406 0\n"   // the panel's first room
                   "2.5 0.50 0.40 0\n3.0 0.50 0.40 2\n3.1 0.50 0.40 0\n"                 // right click: put it away
                   "4.0 0.66 0.22 0\n4.5 0.66 0.22 1\n4.7 0.69 0.25 1\n4.9 0.72 0.28 1\n5.1 0.75 0.31 1\n5.3 0.75 0.31 0\n"  // drag an area
                   "6.0 0.60760 0.20676 0\n6.5 0.60760 0.20676 1\n6.6 0.60760 0.20676 0\n", f); // centre of the roof at (15,25)
        std::fclose(f);
    }
    native_render_layer::Options layer;
    layer.lighting = true;
    layer.streamDrawsTerrain = false;
    layer.configs.push_back(argv[2]);
    native_game::SessionSetup setup;
    setup.level = "Level1";
    setup.lookX = 16;
    setup.lookY = 28;
    const native_game::SessionHost host{files, sounds, campaign, layer, 1280, 960, 3, false, script, nullptr, {}, {}, {}};
    std::string error;
    std::unique_ptr<native_game::GameSession> s = native_game::GameSession::start(host, setup, std::nullopt, error);
    if (!s) { std::fprintf(stderr, "FAIL start: %s\n", error.c_str()); return 1; }
    DK2MInputState input{};
    input.flags = DK2M_INPUT_ACTIVE;
    std::size_t bytes = 0;
    for (int i = 0; i < 8 * 60; ++i) {  // 8 s at 60 frames a second
        const double now = i / 60.0;
        input.sequence += 2;
        CHECK(s->input(input, 1, now).flow == native_game::GameSession::Flow::Running);
        native_game::GameSession::Frame out;
        CHECK(s->frame(1, now, out, error));
        CHECK(out.bytes != nullptr && out.size > 0 && out.commands > 0);
        bytes += out.size;
    }
    const dk2::game::World& w = s->world();
    int tagged = 0;
    for (const dk2::game::Tile& t : w.tiles) tagged += (t.tagged >> 3) & 1;
    std::printf("session: %llu ticks, %zu KB of frames, %d tiles tagged\n", static_cast<unsigned long long>(w.tick), bytes / 1024, tagged);
    {
        // Walls' shadows by the host (DK2M_INPUT_WALL_SHADOWS): the frame then names the map of solid blocks, its
        // texture a texel a tile, solid where the terrain's rule is (the unexplored as the fog's own terrain) - sent
        // once, named every frame; without the flag neither.
        const auto wallMap = [&](std::uint32_t flags, DK2MWallMapCommand& map, std::vector<std::uint8_t>& solid) {
            DK2MInputState in = input;
            in.flags = flags;
            in.sequence += 2;
            input.sequence = in.sequence;
            const double now = 8.0;
            if (s->input(in, 1, now).flow != native_game::GameSession::Flow::Running) return -1;
            native_game::GameSession::Frame out;
            if (!s->frame(1, now, out, error)) return -1;
            int found = 0;
            std::size_t at = 0;
            for (std::uint32_t c = 0; c < out.commands && out.size - at >= sizeof(DK2MCommandHeader); ++c) {
                DK2MCommandHeader h;
                std::memcpy(&h, out.bytes + at, sizeof h);
                if (h.type == DK2M_COMMAND_WALL_MAP && h.size == sizeof map) {
                    std::memcpy(&map, out.bytes + at, sizeof map);
                    ++found;
                } else if (h.type == DK2M_COMMAND_TEXTURE_UPDATE && h.size >= sizeof(DK2MTextureUpdateCommand)) {
                    DK2MTextureUpdateCommand u;
                    std::memcpy(&u, out.bytes + at, sizeof u);
                    if (u.texture_id == DK2M_WALL_MAP_TEXTURE && u.row_pitch == u.width * 4 && sizeof u + std::size_t(u.width) * u.height * 4 <= h.size) {
                        solid.resize(std::size_t(u.width) * u.height);
                        for (std::size_t i = 0; i < solid.size(); ++i) solid[i] = out.bytes[at + sizeof u + i * 4 + 2];
                    }
                }
                at += h.size;
            }
            return found;
        };
        DK2MWallMapCommand map{};
        std::vector<std::uint8_t> solid, again;
        CHECK(wallMap(DK2M_INPUT_ACTIVE, map, solid) == 0 && solid.empty());
        CHECK(wallMap(DK2M_INPUT_ACTIVE | DK2M_INPUT_WALL_SHADOWS, map, solid) == 1);
        CHECK(map.texture_id == DK2M_WALL_MAP_TEXTURE && int(map.width) == w.width && int(map.height) == w.height && map.cap_z == -2.0f);
        CHECK(solid.size() == w.tiles.size());
        int blocks = 0, differ = 0, open = 0;
        for (std::size_t i = 0; i < solid.size(); ++i) {
            const bool is = s->simulation().rules()[w.tiles[i].terrain].solid;
            blocks += solid[i] == 255;
            open += solid[i] == 0;
            differ += (solid[i] == 255) != is;  // (an unexplored tile is the fog's terrain to the map: it may differ)
        }
        CHECK(blocks > 0 && open > 0 && blocks + open == int(solid.size()));
        CHECK(wallMap(DK2M_INPUT_ACTIVE | DK2M_INPUT_WALL_SHADOWS, map, again) == 1 && again.empty());  // the texture once
        CHECK(wallMap(DK2M_INPUT_ACTIVE, map, again) == 0);
        std::printf("session: the walls' map for a host that shadows them: %d of %zu tiles solid (%d unlike the rules: the fog's)\n", blocks, solid.size(), differ);
    }
    {
        // The indicators' rule (0x48E830, 0x596EB0) on the level's own imps: a healthy one of the
        // keeper's shows nothing until it is pointed at or its health changes; another side's always.
        native_game::Indicators indicators;  // no art loaded: the rule alone
        dk2::game::World w = s->world();
        const dk2::game::PlayerId keeper = w.localKeeper;
        dk2::game::Creature* own = nullptr;
        for (dk2::game::Creature& c : w.creatures) if (c.owner == keeper && own == nullptr) own = &c;
        CHECK(own != nullptr);
        using Show = native_game::Indicators::Show;
        const auto shown = [&](dk2::game::EntityId pointed, double seconds, Show show = Show::Smart) -> const native_game::Indicator* {
            for (const native_game::Indicator& i : indicators.collect({w, s->simulation(), s->definitions(), keeper, pointed, -1, seconds, 1.0, nullptr, show}))
                if (i.id == own->id) return &i;
            return nullptr;
        };
        // (With nothing to report it is there for a close view only: `closeOnly`, drawn by the zoom.)
        const auto reports = [&](dk2::game::EntityId pointed, double seconds, Show show = Show::Smart) {
            const native_game::Indicator* i = shown(pointed, seconds, show);
            return i != nullptr && !i->closeOnly;
        };
        CHECK(shown(0, 0.0) != nullptr && !reports(0, 0.0) && reports(0, 0.0, Show::Always) && shown(0, 0.0, Show::Off) == nullptr);
        CHECK(reports(own->id, 1.0) && reports(0, 1.5) && !reports(0, 2.0));  // it lingers 0.75 s
        own->life.health -= 1;
        const native_game::Indicator* hit = shown(0, 3.0);
        CHECK(hit != nullptr && !hit->closeOnly && hit->pulse && !reports(0, 4.0));
        indicators.force(own->id, w.tick + 5);  // SHOW_HEALTH_FLOWER
        CHECK(reports(0, 5.0));
        w.tick += 6;
        CHECK(!reports(0, 5.0));
        own->owner = keeper + 1;
        CHECK(reports(0, 6.0) && shown(0, 6.0)->owner == keeper + 1);
        // A door: another side's shows its health always, the keeper's own only when pointed at.
        const auto& doorKinds = s->definitions().doors().all();
        CHECK(!doorKinds.empty());
        dk2::game::Door& door = w.doors.emplace_back();
        door.id = w.newId();
        door.definition = doorKinds.front().id;
        door.owner = keeper + 1;
        door.x = 3; door.y = 4;
        door.health = 1;
        const auto doorShown = [&](std::int32_t pointedTile) {
            for (const native_game::Indicator& i : indicators.collect({w, s->simulation(), s->definitions(), keeper, 0, pointedTile, 9.0, 1.0, nullptr, Show::Smart}))
                if (i.id == door.id) return true;
            return false;
        };
        CHECK(doorShown(-1));
        door.owner = keeper;
        CHECK(!doorShown(-1) && doorShown(4 * w.width + 3));
        using I = native_game::Indicators;
        CHECK(I::ringFrame(1.0f, false) == 0 && I::ringFrame(0.8f, false) == 1 && I::ringFrame(0.5f, false) == 2 && I::ringFrame(0.3f, false) == 3 &&
              I::ringFrame(0.1f, false) == 4 && I::ringFrame(0.9f, true) == 5);
        std::printf("session: indicators follow the original's rule for when and with which ring\n");
    }
    CHECK(w.tick >= 7 * dk2::game::kTicksPerSecond);  // the world ran on the given clock
    CHECK(tagged == 3 && (w.tile(15, 25).tagged >> 3 & 1) && (w.tile(16, 25).tagged >> 3 & 1) && (w.tile(17, 25).tagged >> 3 & 1));
    {  // Esc opens the pause menu and the world stands still; Esc again closes it and it runs on
        DK2MInputState esc = input, none = input;
        esc.keys[0] |= 1u << 1;  // DIK 0x01
        double now = 8.0;
        bool ok = true;
        const auto step = [&](const DK2MInputState& in) {
            DK2MInputState frameIn = in;
            frameIn.sequence = input.sequence += 2;
            ok &= s->input(frameIn, 1, now).flow == native_game::GameSession::Flow::Running;
            native_game::GameSession::Frame out;
            ok &= s->frame(1, now, out, error);
            now += 1 / 60.0;
        };
        step(esc);
        step(none);
        const std::uint64_t pausedAt = s->world().tick;
        for (int i = 0; i < 60; ++i) step(none);
        CHECK(s->world().tick == pausedAt);  // a second paused
        step(esc);
        step(none);
        for (int i = 0; i < 60; ++i) step(none);
        CHECK(ok);
        CHECK(s->world().tick > pausedAt + dk2::game::kTicksPerSecond / 2);  // running again
        std::printf("session: paused a second at tick %llu, then on to %llu\n", static_cast<unsigned long long>(pausedAt),
                    static_cast<unsigned long long>(s->world().tick));
    }
    {  // the camera's keys (W A S D Q E R, arrows) move the view and pick no tool
        DK2MInputState keys = input;
        for (unsigned code : {0x11u, 0x1Eu, 0x1Fu, 0x20u, 0x10u, 0x12u, 0x13u, 0xC8u, 0xCBu, 0xCDu, 0xD0u}) keys.keys[code >> 3] |= std::uint8_t(1u << (code & 7));
        keys.sequence += 2;
        CHECK(s->input(keys, 1, 8.0).flow == native_game::GameSession::Flow::Running);
        CHECK(s->tool().kind == native_game::Tool::Dig);
    }
    // The actual session file restores the snapshot and preserves the command log.
    {
        const std::string path = scratch + "/session_check.save";
        CHECK(s->save(path, error));
        native_game::SaveGame loaded;
        CHECK(loaded.read(path, error) && loaded.tick == w.tick && !loaded.versionMismatch() && !loaded.snapshot.empty());
        const std::string savedState = loaded.snapshot;
        const std::vector<std::string> savedView = loaded.view;  // the camera the keys moved above
        const std::size_t logged = loaded.commands.size();
        const native_game::SessionHost plain{files, sounds, campaign, layer, 1280, 960, 3, false, {}, nullptr, {}, {}, {}};
        if (argc > 4) { // Optional snapshot from a previous build, read-only.
            native_game::SaveGame legacy;
            CHECK(legacy.read(argv[4], error) && !legacy.snapshot.empty());
            native_game::SessionSetup before;
            before.restore(legacy.setup);
            before.level = legacy.level;
            const auto tick = legacy.tick;
            auto migrated = native_game::GameSession::start(plain, before, std::move(legacy), error);
            CHECK(migrated && migrated->world().tick == tick);
            std::printf("session: previous snapshot restored at tick %llu\n", static_cast<unsigned long long>(tick));
        }
        native_game::SessionSetup again;
        again.restore(loaded.setup);
        again.level = loaded.level;
        std::unique_ptr<native_game::GameSession> r = native_game::GameSession::start(plain, again, std::move(loaded), error);
        CHECK(r != nullptr);
        const std::string copy = scratch + "/session_check_copy.save";
        CHECK(r->save(copy, error) && loaded.read(copy, error));
        CHECK(loaded.snapshot == savedState && loaded.commands.size() == logged && logged != 0);
        CHECK(!savedView.empty() && loaded.view == savedView);  // the loaded game looks where the saved one did
        ++loaded.simulationVersion;
        CHECK(loaded.write(copy, error) && loaded.read(copy, error, true));
        CHECK(loaded.versionMismatch() && loaded.snapshot.empty());  // both load screens use this flag
        CHECK(loaded.read(copy, error) && loaded.snapshot == savedState);
        CHECK(native_game::GameSession::start(plain, again, std::move(loaded), error) != nullptr);
        std::printf("session: snapshot and replay log round trip at tick %llu\n", static_cast<unsigned long long>(w.tick));
    }
    {  // Pending input, fractional tick, RNG, and state which did not come from replay.
        using namespace dk2::game;
        dk2::data::GameDefinitions defs;
        dk2::data::LevelData level;
        World a, b;
        CHECK(defs.load(files, error) && level.load(files, "Level1", error));
        CHECK(World::fromLevel(defs, level, a, error));
        // A walk runs by the way gone (0x4B41E0): the Mistress's walk (dist 573, 48 frames at 20 fps) five
        // times its pace at her level 1 speed (2867), at level 10 (7167) held to a cycle a turn.
        CHECK(std::abs(native_game::WorldStream::strideRate(2867, 573, 2.4) - 2867.0 / 573) < 1e-9 &&
              std::abs(native_game::WorldStream::strideRate(7167, 573, 2.4) - 9.6) < 1e-9 &&
              native_game::WorldStream::strideRate(0, 573, 2.4) == 0 && native_game::WorldStream::strideRate(3000, 0, 2.4) == 1.0);
        // Lights carried (Creatures.kwd 0xD94 -> CreatureStats -> the stream's Look): an Imp's lantern, 2 tiles, half
        // a tile up, in its keeper's colour (flag 0x80); a Firefly's glow with full red and green added (0x800,
        // 0x1000); a mod's light_color / light_radius replace the record's.
        {
            World lit = a;
            lit.creatures.clear();
            const std::uint16_t imp = defs.creatures().findByName("Imp")->id, firefly = defs.creatures().findByName("Firefly")->id;
            lit.spawnCreature(imp, kFirstKeeper, 1, 15, 26);
            lit.spawnCreature(firefly, kFirstKeeper, 1, 16, 26);
            native_game::WorldStream stream;
            stream.setModels(nullptr, &defs);
            bool modded = false;
            stream.setLook([&](std::uint16_t creature) {
                CreatureStats s = CreatureStats::from(*defs.creatures().find(creature));
                if (modded && creature == firefly) { s.lightColor = 0x0000FF; s.lightFlags = 0; s.lightRadius = 4096; }
                return native_game::WorldStream::Look{0xFFFFFFFFu, 1.0f, s.lightColor, s.lightRadius, s.lightHeight, s.lightFlags};
            });
            std::vector<std::uint8_t> out;
            std::uint32_t commands = 0;
            stream.build(lit, 0.0, 0.0, out, commands);
            const auto& lights = stream.lights();
            CHECK(lights.size() == 2 && std::abs(lights[0].radius - 2.0f) < 1e-6f && std::abs(lights[0].z - (-1.5f)) < 1e-6f &&
                  lights[0].r > lights[0].b &&  // keeper 3's red
                  lights[1].r == 300.0f / 255 && lights[1].g == 300.0f / 255 && lights[1].b < 0.1f);
            modded = true;
            stream.build(lit, 0.0, 0.0, out, commands);
            CHECK(stream.lights().size() == 2 && stream.lights()[1].b == 1.0f && stream.lights()[1].r == 0 && stream.lights()[1].radius == 1.0f);
        }
        // Relief (dk2_render/Relief.h): a flat picture has flat normals; a step up to the right tilts the
        // normal left at the step (R below the middle), not up or down (G the middle), a ridge's height above.
        {
            std::vector<std::uint8_t> flat(32 * 32 * 4, 100), step(32 * 32 * 4, 40);
            for (int y = 0; y < 32; ++y)
                for (int x = 16; x < 32; ++x) for (int c = 0; c < 3; ++c) step[(y * 32 + x) * 4 + c] = 220;
            const auto f = dk2::render::reliefMap(flat.data(), 32, 32, 32 * 4, true);
            const auto s = dk2::render::reliefMap(step.data(), 32, 32, 32 * 4, false);
            const auto px = [](const std::vector<std::uint8_t>& m, int x, int y, int c) { return int(m[(y * 32 + x) * 4 + c]); };
            CHECK(px(f, 5, 5, 2) == 128 && px(f, 5, 5, 1) == 128 && px(s, 16, 16, 2) < 120 && std::abs(px(s, 16, 16, 1) - 128) <= 1 &&
                  px(s, 18, 16, 0) > px(s, 13, 16, 0));
        }
        {  // the relief mod's groups: later ones win, any case; unnamed textures get none
            native_render_config::RenderSettings rs;
            std::string err;
            CHECK(native_render_config::overlay("mods/relief/render.toml", rs, err));
            const auto gold = rs.relief.lookup("t_gold_top"), top = rs.relief.lookup("t_rock_top2"), path = rs.relief.lookup("brick");
            CHECK(gold && gold->gloss > 1.0f && gold->metal && gold->strength == rs.relief.base.strength && top && top->strength > rs.relief.base.strength &&
                  path && *path == rs.relief.base && !rs.relief.lookup("water0"));
        }
        // A unique creature goes by its own name (0x14DF: Grubb, text 1766), any other by its kind's.
        CHECK(native_game::hud_style::creatureNameText(*defs.creatures().findByName("Unique Goblin")) == 1766 &&
              native_game::hud_style::creatureNameText(*defs.creatures().findByName("Goblin")) ==
                  native_game::hud_style::field16(*defs.creatures().findByName("Goblin"), native_game::hud_style::kCreatureName));
        b = a;
        Simulation original(defs, a, 42), restored(defs, b, 71);
        for (int i = 0; i < 80; ++i) original.tick();
        const auto extra = a.spawnCreature(original.balance().workerCreature, kFirstKeeper, 3, 15, 26).id;
        a.script.flags[3] = 19;
        original.submit({Command::Kind::TagDig, kFirstKeeper, 15, 25, 0});
        CHECK(original.advance(0.025) == 0); // half a tick carried across the save
        const auto snapshot = original.snapshot();
        CHECK(!restored.restoreSnapshot(std::string_view(snapshot).substr(0, snapshot.size() - 1), a.tick));
        CHECK(b.tick == 0 && restored.restoreSnapshot(snapshot, a.tick) && restored.snapshot() == snapshot);
        CHECK(a.creatures.back().id == extra && b.newId() == a.newId());
        std::vector<Simulation::LoggedCommand> applied;
        restored.setLog(&applied);
        CHECK(original.advance(0.025) == 1 && restored.advance(0.025) == 1);
        CHECK(applied.size() == 1 && applied.front().command.kind == Command::Kind::TagDig);
        for (int i = 0; i < 120; ++i) { original.tick(); restored.tick(); }
        CHECK(restored.snapshot() == original.snapshot());
        std::printf("session: independent snapshot continues identically for 121 ticks\n");
    }
    // The same orders by touch, on a new session: fingers instead of the
    // mouse (a tap, a two-finger tap for the right click, a one-finger drag),
    // then two fingers pan the ground and pinch the height.
    {
        const native_game::SessionHost touchHost{files, sounds, campaign, layer, 1280, 960, 3, false, {}, nullptr, {}, {}, {}};
        std::unique_ptr<native_game::GameSession> t = native_game::GameSession::start(touchHost, setup, std::nullopt, error);
        if (!t) { std::fprintf(stderr, "FAIL start: %s\n", error.c_str()); return 1; }
        using P = dk2::ui::Phase;
        struct Step { int frame; std::uint32_t id; P phase; float x, y; };
        const Step steps[] = {
            {20, 1, P::Began, 0.50f, 0.40f}, {26, 1, P::Ended, 0.50f, 0.40f},          // the opening's cinema bars tapped away
            {60, 1, P::Began, 0.2556f, 0.8406f}, {66, 1, P::Ended, 0.2556f, 0.8406f},  // tap the panel's first room
            {120, 1, P::Began, 0.48f, 0.40f}, {121, 2, P::Began, 0.52f, 0.40f},        // two-finger tap: put it away
            {126, 1, P::Ended, 0.48f, 0.40f}, {127, 2, P::Ended, 0.52f, 0.40f},
            {180, 1, P::Began, 0.66f, 0.22f}, {180, 1, P::Moved, 0.69f, 0.25f}, {200, 1, P::Moved, 0.72f, 0.28f},  // drag an area: it starts where the
            // finger landed, though its first move came in the same frame and the pointer was last seen elsewhere
            {210, 1, P::Moved, 0.75f, 0.31f}, {220, 1, P::Ended, 0.75f, 0.31f},
            {270, 1, P::Began, 0.60760f, 0.20676f}, {276, 1, P::Ended, 0.60760f, 0.20676f}, // same roof centre as the mouse
            {330, 1, P::Began, 0.40f, 0.50f}, {331, 2, P::Began, 0.60f, 0.50f},        // two fingers: pan left...
            {340, 1, P::Moved, 0.30f, 0.50f}, {340, 2, P::Moved, 0.50f, 0.50f},
            {350, 1, P::Moved, 0.25f, 0.50f}, {350, 2, P::Moved, 0.55f, 0.50f},        // ...then spread: zoom in
            {360, 1, P::Ended, 0.25f, 0.50f}, {361, 2, P::Ended, 0.55f, 0.50f},
        };
        DK2MInputState none{};
        none.flags = DK2M_INPUT_ACTIVE;
        DK2MCameraSetCommand before{}, afterPan{}, afterPinch{};
        for (int i = 0; i < 7 * 60; ++i) {
            for (const Step& st : steps) if (st.frame == i) t->touch(st.id, st.phase, st.x, st.y);
            none.sequence += 2;
            CHECK(t->input(none, 1, i / 60.0).flow == native_game::GameSession::Flow::Running);
            native_game::GameSession::Frame out;
            CHECK(t->frame(1, i / 60.0, out, error));
            if (i == 320) before = out.camera;
            if (i == 345) afterPan = out.camera;
            if (i == 365) afterPinch = out.camera;
        }
        const dk2::game::World& tw = t->world();
        int touched = 0;
        for (const dk2::game::Tile& tile : tw.tiles) touched += (tile.tagged >> 3) & 1;
        std::printf("session: by touch %d tiles tagged\n", touched);
        CHECK(touched == 3 && (tw.tile(15, 25).tagged >> 3 & 1) && (tw.tile(16, 25).tagged >> 3 & 1) && (tw.tile(17, 25).tagged >> 3 & 1));
        CHECK(std::memcmp(before.view_proj, afterPan.view_proj, sizeof before.view_proj) != 0);      // the pan moved the camera
        CHECK(std::memcmp(afterPan.view_proj, afterPinch.view_proj, sizeof before.view_proj) != 0);  // the pinch zoomed it
    }
    {  // the player's settings: a file round trip, clamped values, a choice by its word, fallbacks for the rest
        native_game::Settings a;
        CHECK(a.on("graphics.bloom") && a.get("audio.music") > 0.3f && a.meaning("graphics.msaa") == 4);
        CHECK(a.set("graphics.bloom", 0) && !a.set("graphics.bloom", 0) && !a.set("no.such", 1));
        a.set("audio.music", 7);           // clamped to 1
        a.set("graphics.rt_lights", 3.4f);  // snapped to 3
        a.set("graphics.msaa", 1);          // "2x"
        const std::string path = scratch + "/settings.toml";
        std::string e;
        CHECK(a.save(path, e));
        native_game::Settings b;
        CHECK(b.load(path, e) && !b.on("graphics.bloom") && b.get("audio.music") == 1 && b.get("graphics.rt_lights") == 3 &&
              b.meaning("graphics.msaa") == 2 && b.get("audio.speech") == 1);
        b.reset("graphics");
        CHECK(b.on("graphics.bloom") && b.get("audio.music") == 1);  // a group's fallbacks, the others kept
        std::printf("session: settings saved and read back\n");
    }
    {  // Load the shipped compatibility profile, then let the actual web hit both worlds.
        using namespace dk2::game;
        dk2::data::GameDefinitions defs;
        dk2::data::LevelData level;
        World a, b;
        CHECK(defs.load(files, error) && level.load(files, "Level1", error));
        CHECK(World::fromLevel(defs, level, a, error));
        b = a;
        GameOverrides overrides;
        const auto profile = std::filesystem::path(__FILE__).parent_path().parent_path().parent_path() / "mods/original-quirks/game.toml";
        CHECK(native_game::loadGameConfig(profile.string(), overrides, error));
        Simulation fixed(defs, a, 42), legacy(defs, b, 42, overrides);
        CHECK(legacy.unknownOverrides().empty() && !legacy.balance().policy.fixWebSpeed &&
              !legacy.balance().policy.fixBackstabAngle && !legacy.balance().policy.fixManufactureSlot);
        CHECK(fixed.balance().policy.fixWebSpeed && fixed.balance().policy.fixBackstabAngle &&
              fixed.balance().policy.fixManufactureSlot);
        const auto web = std::find_if(fixed.balance().shots.begin(), fixed.balance().shots.end(),
                                      [](const auto& row) { return row.second.process == 0x25; });
        CHECK(web != fixed.balance().shots.end() && !a.creatures.empty());
        auto x = fixed.context(), y = legacy.context();
        applyShot(x, web->second, 6, 0, nullptr, a.creatures.front());
        applyShot(y, web->second, 6, 0, nullptr, b.creatures.front());
        const int speed = legacy.stats(b.creatures.front().definition).speed;
        CHECK(speed > 0 && a.creatures.front().speedPercent(0) == 10 &&
              b.creatures.front().speedPercent(0) == kTile * 4 * 100 / speed);
        CHECK(a.creatures.front().effects.speedUntil == 120 && b.creatures.front().effects.speedUntil == 120);
        applyShot(y, web->second, 20, 0, nullptr, b.creatures.front());
        CHECK(b.creatures.front().effects.speedUntil == 120);
        std::printf("session: original-quirks restores the Maiden web's capped speed-up\n");
    }
    {  // Worker priorities layer independently, from game.toml to the simulation's policy.
        using namespace dk2::game;
        using T = WorkerTask;
        GameOverrides overrides;
        const std::string path = scratch + "/workers.toml";
        const auto read = [&](const char* body, std::string& why) {
            std::ofstream(path) << "[workers]\n" << body << '\n';
            return native_game::loadGameConfig(path, overrides, why);
        };
        std::string why;
        const auto profile = std::filesystem::path(__FILE__).parent_path().parent_path().parent_path() / "mods/imp-triage/game.toml";
        CHECK(native_game::loadGameConfig(profile.string(), overrides, why));
        CHECK((overrides.workerPriorities.drop == WorkerPriorities::Order{T::Dig, T::Rescue, T::Corpse}));
        CHECK(read("drop = ['dig']", why)); // replace drop without losing the profile's idle order
        dk2::data::GameDefinitions defs;
        CHECK(defs.load(files, error));
        World w;
        Simulation sim(defs, w, 42, overrides);
        const WorkerPriorities::Order idle{T::Rescue, T::Dig, T::Corpse};
        CHECK(sim.balance().workerPriorities.idle == idle && sim.balance().workerPriorities.drop == WorkerPriorities::Order{T::Dig});
        for (const char* invalid : {"idle = ['dgi']", "idle = ['dig','dig']", "drop = [1]", "drop = 'dig'", "drops = []"})
            CHECK(!read(invalid, why) && why.find("workers.") != std::string::npos);
        CHECK(overrides.workerPriorities.idle == idle && overrides.workerPriorities.drop == WorkerPriorities::Order{T::Dig});
        CHECK(read("idle = []", why) && overrides.workerPriorities.idle.empty() && !overrides.workerPriorities.drop.empty());
        std::printf("session: independent worker priorities loaded, layered, validated and reset\n");
    }
    {  // The very same overridden row controls simulation admission and presentation.
        using namespace dk2::game;
        dk2::data::GameDefinitions defs;
        CHECK(defs.load(files, error));
        const std::string path = scratch + "/messages.toml";
        std::ofstream(path) << "[messages.\"0x2e\"]\nrepeat_gap = 2\nseconds = 8\nicon = 3\nspeech = 345\nduplicates = true\n";
        GameOverrides overrides;
        CHECK(native_game::loadGameConfig(path, overrides, error));
        World w;
        Simulation sim(defs, w, 42, overrides);
        const auto id = PlayerMessage::kPayDay;
        CHECK(sim.unknownOverrides().empty() && defaultPlayerMessage(id).speech == 1152);
        const auto& rule = w.messageRule(id);
        CHECK(rule.repeatGap == 2 && rule.seconds == 8 && rule.icon == 3 && rule.speech == 345 && rule.allowsDuplicates());
        w.addNotice(kFirstKeeper, id);
        w.tick += 20;
        w.addNotice(kFirstKeeper, id);
        CHECK(w.notices.size() == 1);
        w.tick += 21;
        w.addNotice(kFirstKeeper, id);
        CHECK(w.notices.size() == 2);
        std::printf("session: shared message rules loaded from game.toml\n");
    }
    {  // mods: found under the roots (a later root's of the same name wins), named by mod.toml or their files;
       // the ones on kept in the settings; a game's gameplay mods kept in its setup lines
        namespace fs = std::filesystem;
        const fs::path roots = fs::path(scratch) / "mods-check";
        fs::remove_all(roots);
        fs::create_directories(roots / "a" / "glow");
        fs::create_directories(roots / "a" / "harder");
        fs::create_directories(roots / "b" / "harder" / "Data");
        std::ofstream(roots / "a" / "glow" / "render.toml") << "[lighting]\n";
        std::ofstream(roots / "a" / "glow" / "mod.toml") << "title = \"Glow\"\nkind = \"graphics\"\ndescription = \"More light\"\n";
        std::ofstream(roots / "a" / "harder" / "game.toml") << "[policy]\n";
        std::ofstream(roots / "b" / "harder" / "game.toml") << "[policy]\n";
        const std::vector<native_game::ModInfo> mods = native_game::scanMods({(roots / "a").string(), (roots / "b").string()});
        const native_game::ModInfo* glow = native_game::findMod(mods, "glow");
        const native_game::ModInfo* harder = native_game::findMod(mods, "harder");
        CHECK(mods.size() == 2 && glow && harder && mods[0].name == "glow");
        CHECK(glow->title == "Glow" && glow->kind == native_game::ModKind::Graphics && glow->render && !glow->changesGame());
        CHECK(harder->dir == (roots / "b" / "harder").string() && harder->data && harder->changesGame() &&
              harder->kind == native_game::ModKind::Content);
        native_game::Settings a;
        a.mods = {"harder", "glow"};
        std::string e;
        CHECK(a.save((roots / "settings.toml").string(), e));
        native_game::Settings b;
        CHECK(b.load((roots / "settings.toml").string(), e) && b.mods == a.mods);
        // The game's folder: found from itself, its Data or its parent; remembered beside the rest.
        const std::string game = fs::path(argv[1]).lexically_normal().string();
        CHECK(native_game::gameFolderAt(game) == game && native_game::gameFolderAt(game + "/Data") == game);
        CHECK(native_game::gameFolderAt((roots / "a").string()).empty());
        const std::string quoted = (roots / "a").string() + "\\\"odd\" name";  // backslash and quote survive the file
        CHECK(native_game::rememberGameFolder((roots / "settings.toml").string(), quoted, e));
        native_game::Settings c;
        CHECK(c.load((roots / "settings.toml").string(), e) && c.gameFolder == quoted && c.mods == a.mods);
        CHECK(native_game::rememberGameFolder((roots / "settings.toml").string(), game, e) &&
              native_game::findGameFolder((roots / "settings.toml").string()) == game);
        native_game::SessionSetup setup;
        setup.mods = {"harder"};
        native_game::SessionSetup back;
        back.restore(setup.lines());
        CHECK(back.mods == setup.mods);
        fs::remove_all(roots);
        std::printf("session: mods found, kept on, kept in a save\n");
    }
    {  // the camera's outline on the minimap is cut to the map
        const dk2::ui::Rect r{10, 10, 100, 50};
        dk2::ui::Vec2 a{0, 20}, b{200, 20};
        CHECK(native_game::clipLine(a, b, r) && a.x == 10 && b.x == 110 && a.y == 20 && b.y == 20);
        a = {20, 20}; b = {50, 40};
        CHECK(native_game::clipLine(a, b, r) && a.x == 20 && a.y == 20 && b.x == 50 && b.y == 40);  // inside: as it was
        a = {0, 0}; b = {0, 100};
        CHECK(!native_game::clipLine(a, b, r));
        a = {-100, 30}; b = {60, -130};  // passes the corner by
        CHECK(!native_game::clipLine(a, b, r));
        std::printf("session: the minimap's view outline is cut to the map\n");
    }
    // A session with its pointer in canvas points, y from the bottom edge (the dock stands there).
    struct Driven {
        std::unique_ptr<native_game::GameSession> s;
        DK2MInputState input{};
        int frame = 0;
        native_game::GameSession::Flow step(float x, float y, std::uint32_t buttons, std::string& error) {
            input.flags = DK2M_INPUT_ACTIVE | DK2M_INPUT_CURSOR_VALID;
            input.cursor_x = x;
            input.cursor_y = y;
            input.buttons = buttons;
            input.sequence += 2;
            const double now = frame++ / 60.0;
            const native_game::GameSession::Flow flow = s->input(input, 1, now).flow;
            native_game::GameSession::Frame out;
            if (flow == native_game::GameSession::Flow::Running && !s->frame(1, now, out, error)) std::fprintf(stderr, "frame: %s\n", error.c_str());
            return flow;
        }
        native_game::GameSession::Flow click(float x, float y, std::string& error) {
            native_game::GameSession::Flow flow = native_game::GameSession::Flow::Running;
            for (const std::uint32_t b : {0u, 0u, 1u, 1u, 1u, 0u, 0u})
                if (flow == native_game::GameSession::Flow::Running) flow = step(x, y, b, error);
            return flow;
        }
    };
    {  // Interface size: the same button is under the pointer where it is drawn, at every size and after a change
        native_game::Settings sized;
        CHECK(sized.get("interface.size") > 0.799f && sized.get("interface.size") < 0.801f);
        CHECK(native_game::interfaceScale(960, nullptr) == 1.5f && std::fabs(native_game::interfaceScale(960, &sized) - 1.2f) < 1e-5f);
        native_game::SessionHost sizedHost{files, sounds, campaign, layer, 1280, 960, 3, false, {}, &sized, {}, {}, {}};
        Driven d;
        d.s = native_game::GameSession::start(sizedHost, setup, std::nullopt, error);
        CHECK(d.s != nullptr);
        for (int i = 0; i < 30; ++i) d.step(0.5f, 0.4f, 0, error);
        d.click(0.5f, 0.4f, error);  // the opening's bars away
        // The panel's first room, from the script above: 218 points in, 102 up at a scale of 1.5.
        const auto room = [&](float scale, float& x, float& y) { x = 218.1f * scale / 1280; y = 1 - 102.0f * scale / 960; };
        for (const float size : {0.6f, 0.8f, 1.0f, 1.2f}) {
            sized.set("interface.size", size);
            d.step(0.5f, 0.4f, 0, error);
            float x = 0, y = 0;
            room(1.5f * size, x, y);
            d.click(x, y, error);
            if (d.s->tool().kind != native_game::Tool::Room) std::fprintf(stderr, "size %.2f: no room picked at %.3f %.3f\n", double(size), double(x), double(y));
            CHECK(d.s->tool().kind == native_game::Tool::Room);
            for (const std::uint32_t b : {0u, 2u, 2u, 0u, 0u}) d.step(0.5f, 0.4f, b, error);  // put away
            CHECK(!(d.s->tool().kind == native_game::Tool::Room));
        }
        // Not under a held button: a slider stays under the pointer that drags it.
        float x = 0, y = 0;
        room(1.5f * 1.2f, x, y);
        d.step(x, y, 0, error);
        d.step(x, y, 1, error);
        sized.set("interface.size", 0.6f);
        d.step(x, y, 1, error);
        d.step(x, y, 0, error);
        CHECK(d.s->tool().kind == native_game::Tool::Room);
        std::printf("session: the interface's size moves its buttons and where they are pressed together\n");
    }
    {  // Won: Continue goes to the hall's map where there is a menu, a branch or not; Play on stays; without a menu straight on
        using Flow = native_game::GameSession::Flow;
        const auto result = [&](const char* level, bool menu, bool skirmish, float side, std::string& next, bool& playing) {
            native_game::CampaignProgress own(scratch + "/session_check_map.txt");
            native_game::SessionHost h{files, sounds, own, layer, 1280, 960, 3, menu, {}, nullptr, {}, {}, {}};
            native_game::SessionSetup won;
            won.level = level;
            won.skirmish = skirmish;
            Driven d;
            d.s = native_game::GameSession::start(h, won, std::nullopt, error);
            if (!d.s) return Flow::Quit;
            for (int i = 0; i < 10; ++i) d.step(0.5f, 0.05f, 0, error);
            d.s->world().script.outcome = dk2::game::ScriptState::Outcome::Won;
            d.step(0.5f, 0.05f, 0, error);
            Flow flow = Flow::Running;
            for (float y = 0.5f; y < 0.95f && flow == Flow::Running && !playing; y += 0.02f) {
                flow = d.click(0.5f + side * 105 * 1.5f / 1280, y, error);
                playing = (d.s->world().script.playingOn >> 3 & 1u) != 0;
            }
            next = d.s->nextLevel();
            if (!skirmish && !own.won(level)) return Flow::Quit;
            return flow;
        };
        std::filesystem::remove(scratch + "/session_check_map.txt");
        std::string next;
        bool playing = false;
        CHECK(result("Level1", true, false, -1, next, playing) == Flow::Menu && next.empty() && !playing);
        CHECK(result("level5", true, false, -1, next, playing) == Flow::Menu && next.empty() && !playing);  // 6a or 6b: picked on the map
        native_game::CampaignProgress after(scratch + "/session_check_map.txt");
        CHECK(after.won("level5") && after.open("Level6a") && after.open("Level6b") && !after.open("level7"));
        CHECK(result("Level1", false, false, -1, next, playing) == Flow::NextLevel && next == "level2" && !playing);
        CHECK(result("Level1", true, false, 1, next, playing) == Flow::Running && playing);
        std::filesystem::remove(scratch + "/session_check_map.txt");
        std::printf("session: a won campaign level goes back to the map, its branches open there; Play on stays\n");
    }
    {  // the hall's map after a win: lands to go on to, the land pointed at, the one just won
        const std::string path = scratch + "/session_check_hall.txt";
        std::filesystem::remove(path);
        native_game::CampaignProgress own(path);
        for (const char* l : {"level1", "level2", "level3", "level4", "level5"}) own.win(l);
        CHECK(own.ahead("Level6a") && own.ahead("Level6b") && !own.ahead("level5") && !own.ahead("level7"));
        own.win("Level6a");  // the way not taken stays open, but the arrows go on
        CHECK(own.open("Level6b") && !own.ahead("Level6b") && own.ahead("level7") && !own.ahead("secret1"));
        native_game::SessionSetup hall;
        hall.level = "FrontEnd3DLevel";
        hall.frontEnd = true;
        hall.fog = false;
        native_game::SessionHost h{files, sounds, own, layer, 1280, 960, 3, false, {}, nullptr, {}, {}, {}};
        h.conquered = "Level6a";
        std::string over;  // the land under each level's own place
        h.frontEndUi = {};
        Driven d;
        d.s = native_game::GameSession::start(h, hall, std::nullopt, error);
        CHECK(d.s != nullptr);
        d.step(0.5f, 0.5f, 0, error);
        for (float y = 0; y < 640; y += 40) for (float x = 0; x < 853; x += 40) CHECK(d.s->frontEndLand({x, y}).empty());  // not from the hall's entry
        d.s->frontEndPoint("level7");  // raised once there; a land it does not know is nothing
        d.s->frontEndGo(native_game::GameSession::HallView::Table, 0);
        CHECK(d.s->frontEndFlying());
        for (int i = 0; i < 60 * 20 && d.s->frontEndFlying(); ++i) d.step(0.5f, 0.5f, 0, error);
        CHECK(!d.s->frontEndFlying());
        for (int i = 0; i < 180; ++i) d.step(0.5f, 0.5f, 0, error);  // its change of look played through
        int found = 0, all = 0;
        for (int n = 1; n <= 20; ++n)
            for (const std::string way : {"", "a", "b", "c"}) {
                const std::string level = "level" + std::to_string(n) + way;
                dk2::ui::Vec2 at{};
                if (!d.s->frontEndSpot(level, at)) continue;
                ++all;
                const std::string land = d.s->frontEndLand(at);
                if (land == level) ++found;
                else over += " " + level + ">" + (land.empty() ? "-" : land);
            }
        std::printf("session: %d of %d lands under their own places;%s\n", found, all, over.c_str());
        CHECK(all == 24 && found >= 18);  // (a hill's top may stand before the land behind it)
        // The briefing's view: from the table and back to it, not by the entry.
        using View = native_game::GameSession::HallView;
        dk2::ui::Vec2 table{}, again{};
        CHECK(d.s->frontEndSpot("level3", table));
        for (const View v : {View::Briefing, View::Table}) {
            d.s->frontEndGo(v, d.frame / 60.0);
            int frames = 0;
            for (; frames < 60 * 20 && d.s->frontEndFlying(); ++frames) d.step(0.5f, 0.5f, 0, error);
            CHECK(frames > 0 && frames < 90);  // one flight of a second (two by the entry)
        }
        CHECK(d.s->frontEndSpot("level3", again) && std::abs(again.x - table.x) < 4 && std::abs(again.y - table.y) < 4);
        // Its words and the Mentor's line: every campaign level has both, from the player's own files.
        const std::vector<std::string> words = native_game::Hud::briefing(files, "level3");
        CHECK(words.size() >= 3 && !words[0].empty() && !words[1].empty() && !words[2].empty());
        CHECK(native_game::Hud::briefing(files, "secret1").size() >= 3 && native_game::Hud::briefing(files, "Small").empty());
        // Secret lands: nothing there until found.
        std::string seen;
        const auto secrets = [&] {
            int n = 0;
            for (float y = 0; y < 640; y += 6) for (float x = 0; x < 853; x += 6) n += d.s->frontEndLand({x, y}).rfind("secret", 0) == 0;
            return n;
        };
        CHECK(secrets() == 0);
        own.unlockSecretFrom("level5");
        CHECK(own.open("secret1") && secrets() > 0);
        CHECK(d.s->frontEndLand({-50, -50}).empty());
        // Won the first time only.
        native_game::SessionHost play{files, sounds, own, layer, 1280, 960, 3, true, {}, nullptr, {}, {}, {}};
        for (const char* level : {"Level1", "level7"}) {
            native_game::SessionSetup setup7;
            setup7.level = level;
            Driven w7;
            w7.s = native_game::GameSession::start(play, setup7, std::nullopt, error);
            CHECK(w7.s != nullptr && w7.s->conquered().empty());
            for (int i = 0; i < 5; ++i) w7.step(0.5f, 0.05f, 0, error);
            w7.s->world().script.outcome = dk2::game::ScriptState::Outcome::Won;
            w7.step(0.5f, 0.05f, 0, error);
            CHECK(w7.s->conquered() == (std::string(level) == "level7" ? "level7" : ""));
        }
        std::filesystem::remove(path);
        std::printf("session: the hall's map shows the land won, the ones ahead and the secret ones found\n");
    }
    {   // the creatures a level introduces, by its own table, each with a written line
        const auto lines = [&](const char* name) { dk2::data::LevelData l; std::string e; l.load(files, name, e); return l.introductions; };
        using Lines = std::vector<std::pair<std::uint8_t, std::uint16_t>>;
        CHECK((lines("Level1") == Lines{{7, 54}}) && (lines("Level2") == Lines{{5, 45}}));
        CHECK((lines("Level3") == Lines{{12, 28}, {10, 27}}) && lines("Level10").empty());
        // The paths that turn about a point look at it all the way (as read the wrong way about: ten tiles past it).
        std::ifstream paths(files.path("Data/Paths.WAD"), std::ios::binary);
        const std::vector<std::uint8_t> wad{std::istreambuf_iterator<char>(paths), {}};
        for (const std::uint32_t id : {230u, 231u, 232u}) {
            const std::vector<float> path = native_game::camera_path::load(wad, id);
            CHECK(native_game::camera_path::frames(path) > 0);
            for (std::size_t f = 0; f < native_game::camera_path::frames(path); f += 10) {
                native_game::camera_path::Pose p;
                CHECK(native_game::camera_path::pose(path, double(f), 20, 20, p) && p.forward[2] > 0.05);
                const double t = (-1.0 - p.eye[2]) / p.forward[2];
                CHECK(std::hypot(p.eye[0] + p.forward[0] * t - 20, p.eye[1] + p.forward[1] * t - 20) < 1.5);
            }
        }
        std::printf("session: a level's introductions and the turning camera\n");
    }
    std::printf("session check: ok\n");
    return 0;
}
