// A level played as a library: GameSession driven with no bridge, no host
// and no real clock - input states in, frames of DK2M bytes out. The pointer
// script is the one input bugs were found with: pick a room on the panel,
// right click it away, drag a dig area, tap one tile.
//   session_check <game dir> <render config>
#include "dk2_render/Relief.h"
#include "../native_frontend/NativeRenderConfig.h"
#include "GameSession.h"
#include "GameConfig.h"
#include "GameFolder.h"
#include "HudStyle.h"

#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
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
    native_game::Sounds sounds(audio, files);
    native_game::CampaignProgress campaign(scratch + "/session_check_campaign.txt");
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
    // A session with its pointer.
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
    {  // The pointer at an edge of the screen moves the camera that way, a step in from it does not; nor under a menu, nor switched off
        native_game::Settings own;
        native_game::SessionHost h{files, sounds, campaign, layer, 1280, 960, 3, false, {}, &own, {}, {}, {}};
        Driven d;
        d.s = native_game::GameSession::start(h, setup, std::nullopt, error);
        CHECK(d.s != nullptr);
        d.input.host_pid = 1;
        const auto rest = [&](float x, float y, int frames) {  // how far the camera went, across and into the map
            native_game::GameSession::Frame before, after;
            bool ok = d.s->frame(1, d.frame / 60.0, before, error);
            for (int i = 0; i < frames; ++i) { ++d.input.heartbeat; d.step(x, y, 0, error); }
            ok = d.s->frame(1, d.frame / 60.0, after, error) && ok;
            if (!ok) return std::array<float, 2>{NAN, NAN};  // (neither still nor moved: every check on it fails)
            return std::array<float, 2>{after.camera.view_proj[12] - before.camera.view_proj[12], after.camera.view_proj[13] - before.camera.view_proj[13]};
        };
        const auto still = [](const std::array<float, 2>& m) { return std::fabs(m[0]) < 1e-3f && std::fabs(m[1]) < 1e-3f; };
        rest(0.5f, 0.4f, 30);
        CHECK(still(rest(0.001f, 0.4f, 20)));  // the opening's own camera is not the player's to move
        d.click(0.5f, 0.4f, error);            // its bars away
        rest(0.5f, 0.4f, 30);
        CHECK(still(rest(0.5f, 0.4f, 30)) && still(rest(0.03f, 0.4f, 30)) && still(rest(0.97f, 0.4f, 30)));
        const auto left = rest(0.0f, 0.4f, 30), right = rest(0.9999f, 0.4f, 30), up = rest(0.5f, 0.0f, 30), down = rest(0.5f, 0.9999f, 30);
        std::printf("session: edges left %.2f %.2f right %.2f %.2f up %.2f %.2f down %.2f %.2f\n", double(left[0]), double(left[1]), double(right[0]), double(right[1]),
                    double(up[0]), double(up[1]), double(down[0]), double(down[1]));
        CHECK(left[0] > 1 && right[0] < -1 && std::fabs(left[0] + right[0]) < 0.2f && std::fabs(up[1]) > 0.5f && std::fabs(up[1] + down[1]) < 0.2f);
        rest(0.5f, 0.9999f, 900);
        CHECK(still(rest(0.5f, 0.9999f, 30)));  // it stops at the map's end, and comes back
        CHECK(std::fabs(rest(0.5f, 0.0f, 30)[1]) > 0.5f);
        own.set("interface.edge_scroll", 0);
        CHECK(still(rest(0.0f, 0.4f, 30)));
        own.set("interface.edge_scroll", 1);
        d.input.keys[0] |= 2;  // Esc: the pause menu
        rest(0.5f, 0.4f, 2);
        d.input.keys[0] = 0;
        CHECK(still(rest(0.0f, 0.4f, 30)));
    }
    std::printf("session check: ok\n");
    return 0;
}
