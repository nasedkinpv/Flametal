#include "MapInput.h"
#include "SaveGame.h"
#include "WorldStream.h"
#include "../native_frontend/NativeWorldCamera.h"
#include <cstdio>
#include <fstream>
#include <iterator>

using namespace native_game;
using namespace native_game::picking;
namespace g = dk2::game;
#define CHECK(x)                                                                                                                                \
    do {                                                                                                                                        \
        if (!(x)) {                                                                                                                             \
            std::fprintf(stderr, "FAIL line %d: %s\n", __LINE__, #x);                                                                           \
            return 1;                                                                                                                           \
        }                                                                                                                                       \
    } while (false)

static Ray through(const DK2MCameraSetCommand& c, Vec p) {
    const auto row = [&](int i) {
        const float* m = c.view_proj;
        return m[i] * p.x + m[i + 4] * p.y + m[i + 8] * p.z + m[i + 12];
    };
    Ray r{};
    if (!ray(c, float((1 + row(0) / row(3)) / 2), float((1 - row(1) / row(3)) / 2), r)) std::abort();
    return r;
}

int main(int argc, char** argv) {
    CHECK(argc == 2 || argc == 3);
    const auto wall = [](int x, int y) { return x == 64 && y == 64; };
    for (int height : {8, 64}) {
        native_world_camera::WorldCameraState s;
        DK2MCameraSetCommand c{};
        CHECK(native_world_camera::initialiseWorldCamera(64.5, 64.5, -1, 1280, 960, s));
        s.height = height;
        CHECK(native_world_camera::composeWorldCamera(s, c));
        auto r = through(c, {64.05, 65, -1.5});
        auto hit = terrain(r, 128, 128, wall);
        CHECK(hit.x == 64 && hit.y == 64 && hit.block && std::abs(hit.t - 0.5) < 0.0001);
        CHECK(int(std::floor(r.origin.x + r.dir.x)) == 63); // the old floor-only fallback
        hit = terrain(through(c, {64.5, 64.5, -2}), 128, 128, wall);
        CHECK(hit.block && hit.t == 0);
        hit = terrain(through(c, {65.5, 66.5, -1}), 128, 128, wall);
        CHECK(!hit.block && hit.t == 1 && hit.x == 65 && hit.y == 66);
    }
    auto hit = terrain({{-0.2, 0.5, -2}, {0, 0, 1}, -2}, 3, 3, [](int, int) { return false; });
    CHECK(hit.x == -1); // truncation to zero once picked cell (0,0)
    hit = terrain({{-1, 0.5, -2}, {2, 0, 1}, -2}, 3, 3, [](int, int) { return true; });
    CHECK(hit.x == 0 && hit.t == 0.5);
    hit = terrain({{0.5, 0.5, -2}, {1, 1, 1}, -2}, 3, 3, [](int x, int y) { return x == 1 && y == 0; });
    CHECK(!hit.block && hit.x == 1 && hit.y == 1); // corner-only contact

    // Use the actual posed model and submitted world-space packet, not a synthetic capsule.
    dk2::data::DataFiles files(argv[1]);
    dk2::data::GameDefinitions defs;
    std::string error;
    CHECK(defs.load(files, error));
    auto bytes = [&](const char* name) {
        std::ifstream in(files.path(name), std::ios::binary);
        return std::vector<std::uint8_t>(std::istreambuf_iterator<char>(in), {});
    };
    CreatureModels models;
    CHECK(
        models.init(bytes("Data/Meshes.WAD"), bytes("DK2TextureCache/EngineTextures.dir"), bytes("DK2TextureCache/EngineTextures.dat"), error));
    g::World w;
    w.width = w.height = 128;
    w.tiles.resize(128 * 128);
    w.players.emplace_back().id = 3;
    g::Simulation sim(defs, w, 2);
    auto& a = w.spawnCreature(defs.creatures().findByName("Warlock")->id, 3, 1, 64, 64);
    const auto id = a.id;
    a.position.x = 64 * g::kTile + 80;
    a.position.y = 64 * g::kTile + 80;
    a.previous = a.position;
    WorldStream stream;
    stream.setModels(&models, &defs);
    std::vector<std::uint8_t> mesh;
    std::uint32_t commands = 0;
    stream.build(w, 1, 0, mesh, commands);
    CHECK(stream.pickBodies.size() == 1 && commands > 1);
    auto alpha = [&](auto tex, double u, double v) { return models.pickAlpha(tex, u, v); };
    // Two overlapping screen triangles: holes reveal the other ID, depth wins
    // over draw order and a reverse-wound opaque face is not a hit.
    {
        const auto mask = models.addTexture("pick-check-mask", 2, 1, {0, 0, 0, 0, 255, 255, 255, 255});
        std::vector<std::uint8_t> packet;
        std::vector<BodySpan> bodies;
        const auto put = [&](const auto& v) {
            auto p = reinterpret_cast<const std::uint8_t*>(&v);
            packet.insert(packet.end(), p, p + sizeof v);
        };
        auto face = [&](int target, float z, bool cut, bool back) {
            const auto begin = packet.size();
            DK2MDrawMeshInlineCommand d{};
            d.header.size = sizeof d + 3 * sizeof(DK2MMeshVertex) + 8;
            d.vertex_count = d.index_count = 3;
            d.flags = cut ? DK2M_DRAW_MESH_ALPHA_TEST | DK2M_DRAW_MESH_ALPHA_BLEND : 0;
            d.texture_id = mask;
            put(d);
            for (auto p : {Vec{0, 0, z}, Vec{1, 0, z}, Vec{0, 1, z}}) {
                DK2MMeshVertex v{};
                v.px = p.x;
                v.py = p.y;
                v.pz = p.z;
                v.u = p.x;
                v.v = .5;
                put(v);
            }
            put(std::uint16_t(0));
            put(std::uint16_t(back ? 2 : 1));
            put(std::uint16_t(back ? 1 : 2));
            put(std::uint16_t(0));
            bodies.push_back(bounds(target, packet, begin));
        };
        face(1, -1.3f, false, false);
        face(2, -1.6f, true, false);
        face(3, -1.8f, false, true);
        auto at = [&](double x) { return body({{x, .1, -2}, {0, 0, 1}, -10}, 1, bodies, packet.data(), alpha); };
        CHECK(at(.25) == 1 && at(.75) == 2);
        std::reverse(bodies.begin(), bodies.end());
        CHECK(at(.25) == 1 && at(.75) == 2);
    }
    for (int height : {8, 64}) {
        native_world_camera::WorldCameraState s;
        DK2MCameraSetCommand c{};
        CHECK(native_world_camera::initialiseWorldCamera(64, 64, -1, 1280, 960, s));
        s.height = height;
        CHECK(native_world_camera::composeWorldCamera(s, c));
        bool exposed = false;
        for (int j = 0; j < 40; ++j)
            for (int i = 0; i < 40; ++i) {
                // Sample the projected body above the neighbouring floor, not the foot tile.
                const Ray r = through(c, {63.01 + i * .025, 63.01 + j * .025, -1});
                if (body(r, 1, stream.pickBodies, mesh.data(), alpha) != id) continue;
                exposed = true;
            }
        CHECK(exposed);
    }
    {
        // The creature stands in a different cell from the wall. Sweep
        // screen rays and compare the same pixels with/without the wall.
        w.creatures[0].position.x = 65 * g::kTile - 120;
        w.creatures[0].previous = w.creatures[0].position;
        stream.build(w, 1, 0, mesh, commands);
        native_world_camera::WorldCameraState s;
        DK2MCameraSetCommand c{};
        CHECK(native_world_camera::initialiseWorldCamera(65, 64, -1, 1280, 960, s));
        s.height = 64;
        s.yaw = 0;
        CHECK(native_world_camera::composeWorldCamera(s, c));
        int hidden = 0;
        for (int j = 0; j < 24; ++j)
            for (int i = 0; i < 36; ++i) {
                const Ray r = through(c, {64.2 + i * .025, 63.8 + j * .025, -1});
                const auto wallHit = terrain(r, 128, 128, [](int x, int y) { return x == 65 && y == 64; });
                if (wallHit.block && body(r, 1, stream.pickBodies, mesh.data(), alpha) == id) {
                    CHECK(body(r, wallHit.t, stream.pickBodies, mesh.data(), alpha) == 0);
                    ++hidden;
                }
            }
        CHECK(hidden > 0);
    }
    // Two occupants: a pick/slap acts on the ID, not the occupant nearest
    // the tile centre; a stale ID and a ground pick must not take the other.
    auto& b = w.spawnCreature(defs.creatures().findByName("Warlock")->id, 3, 1, 64, 64);
    const auto other = b.id;
    auto sc = sim.context();
    for (auto& creature : w.creatures) g::initHealth(sc, creature);
    w.fogOfWar = false;
    MapInput input;
    Tool tool{Tool::Dig, 0};
    MapInput::Frame frame{w, sim, 3, tool, 63, 63, false};
    frame.pointed = id;
    dk2::ui::Gesture tap{};
    tap.type = dk2::ui::Gesture::Type::SecondaryTap;
    std::vector<g::Simulation::LoggedCommand> log;
    sim.setLog(&log);
    auto cmd = input.gesture(tap, frame).commands;
    CHECK(cmd.size() == 1 && cmd[0].kind == g::Command::Kind::MapSlapCreature && std::uint32_t(cmd[0].x) == id);
    sim.submit(cmd[0]);
    sim.tick();
    CHECK(w.creatures[0].life.workingFaster(w.tick) && !w.creatures[1].life.slappedAt);
    tap.type = dk2::ui::Gesture::Type::Tap;
    cmd = input.gesture(tap, frame).commands;
    CHECK(cmd.size() == 1 && cmd[0].kind == g::Command::Kind::MapPickCreature);
    sim.submit(cmd[0]);
    sim.tick();
    sim.submit(cmd[0]);
    sim.submit({g::Command::Kind::PickUpGround, 3, 64, 64});
    sim.tick();
    CHECK(w.player(3)->hand.size() == 1 && w.player(3)->hand[0].id == id && w.creatures.front().id == other);
    if (argc == 3) {
        const std::string path=std::string(argv[2])+"/map_pick_check.save";
        SaveGame saved{"Small",{},w.tick,log,g::kSimulationVersion,sim.snapshot(),{}}, loaded;
        CHECK(saved.write(path,error) && loaded.read(path,error));
        CHECK(log.size()==4 && loaded.commands.size()==log.size());
        for (std::size_t i=0;i<log.size();++i)
            CHECK(loaded.commands[i].command.kind==log[i].command.kind && loaded.commands[i].command.x==log[i].command.x);
    }
    std::puts("map picking: wall side/top/floor, map edge/corner, animated body, terrain occlusion and exact hand commands OK");
}
