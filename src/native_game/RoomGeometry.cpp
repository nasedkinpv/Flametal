#include "RoomGeometry.h"
#include "dk2_game/RoomFurniture.h"

#include <algorithm>
#include <cmath>

namespace native_game {
namespace {

constexpr float kPi = 3.14159265f;
// OpenKeeper angles turn +Z toward +X about the up axis; ours turn +x toward
// +y about +z with y = their Z, so the sign flips.
float yawOf(float degrees) { return -degrees * kPi / 180.0f; }

// Rooms.kwd fields (offsets as OpenKeeper's KwdFile reads them).
constexpr std::size_t kComplete = 0x20 + 2 * 84;  // ArtResource name[64]
constexpr std::size_t kTorchIntensity = 0x36e, kFlags = 0x370, kTorchHeight = 0x380, kConstruction = 0x395;
constexpr std::size_t kTorchColor = 0x397, kTorchRadius = 0x3c3, kTorchArt = 0x3c7;
constexpr std::uint32_t kTorchRed = 0x200, kTorchGreen = 0x400, kTorchBlue = 0x800;
constexpr std::uint32_t kTerrainTorch = 0x40, kTerrainImpenetrable = 0x2;
enum Construction : std::uint8_t {
    kQuad = 2, kThreeByThree = 3, kNormal = 5, kDoubleQuad = 7, kFiveByFive = 8, kHeroGateFinal = 9, kHeroGate2x2 = 11, kFrontEnd = 12
};

// Pillar objects per room (0x4E4300 / 0x4E4360; the Work Shop's pillars and
// the Temple's candlesticks are its own corner pieces, dk2::game::roomObjects).
int pillarObject(const std::string& room) {
    if (room == "Treasury") return 76;
    if (room == "Hatchery") return 78;
    if (room == "Torture Chamber") return 82;
    if (room == "Graveyard") return 84;
    if (room == "Casino") return 85;
    if (room == "Combat Pit") return 79;
    if (room == "Crypt") return 141;
    return 0;
}

// 8 directions as the original's table at 0x6BC370: N, NE, E, SE, S, SW, W, NW
// (x east, y south); the 4-direction index d is 2d here.
constexpr int kDx[8] = {0, 1, 1, 1, 0, -1, -1, -1};
constexpr int kDy[8] = {-1, -1, 0, 1, 1, 1, 0, -1};
// Quarter positions in a tile (0x7956D0): NW, NE, SE, SW.
constexpr float kQx[4] = {0.25f, 0.75f, 0.75f, 0.25f};
constexpr float kQy[4] = {0.25f, 0.25f, 0.75f, 0.75f};
// Orientation k turns a piece k quarter turns N -> E -> S -> W (0x795640).
float yawOfK(int k) { return (k & 3) * kPi * 0.5f; }

// Terrain.kwd record: ArtResource slots (name[64] ...) and flags.
constexpr std::size_t kTerrainComplete = 0x20, kTerrainSide = 0x74, kTerrainTop = 0xC8;  // (0x11C: the tagged top, not drawn)
constexpr std::uint32_t kPlayerPath = 0x400, kPlayerWall = 0x800, kLiquid = 0x1000, kAllowRoomWalls = 0x10000;
constexpr std::uint32_t kRoomHasWalls = 0x8;
constexpr dk2::game::PlayerId kHeroes = dk2::game::kGoodPlayer;

struct Builder {
    const dk2::game::World& w;
    const dk2::data::GameDefinitions& defs;
    const dk2::game::TerrainRules& rules;
    const dk2::game::Balance& balance;
    RoomGeometry& out;
    std::vector<std::pair<int, int>> anchors;  // per room: wall parity alignment (x, y), -1 none

    // The level may already place the heart object itself.
    bool heartPlaced(float cx, float cy) const {
        for (const dk2::game::Object& o : w.objects)
            if (dk2::game::isDefinition(o.definition, balance.ids.heartObject) && std::abs(o.position.x / float(dk2::game::kTile) - cx) < 1.5f &&
                std::abs(o.position.y / float(dk2::game::kTile) - cy) < 1.5f)
                return true;
        return false;
    }

    bool same(int room, int x, int y) const { return w.inside(x, y) && w.tile(x, y).roomIndex == room; }

    void object(int id, float x, float y, float yawDegrees, float z = -1.0f) {  // z: floor
        if (defs.objects().find(static_cast<std::uint16_t>(id)) == nullptr) return;
        out.pieces.push_back({std::string(), static_cast<std::uint16_t>(id), x, y, z, yawOf(yawDegrees)});
    }

    void pillars(int room, const std::string& roomName, const dk2::game::Room& r) {
        const int id = pillarObject(roomName);
        if (id == 0) return;
        for (const std::int32_t t : r.tiles) {
            const int x = t % w.width, y = t / w.width;
            const bool n = same(room, x, y - 1), s = same(room, x, y + 1), e = same(room, x + 1, y), wv = same(room, x - 1, y);
            int dx = 0, dy = 0;
            float angle = 0;
            if (!n && !wv && s && e) { dx = 1; dy = 1; angle = 0; }
            else if (!n && !e && s && wv) { dx = -1; dy = 1; angle = -90; }
            else if (!s && !e && n && wv) { dx = -1; dy = -1; angle = 180; }
            else if (!s && !wv && n && e) { dx = 1; dy = -1; angle = 90; }
            else continue;
            bool block = true;  // the 3x3 into the room from this corner
            for (int j = 0; j < 3 && block; ++j)
                for (int i = 0; i < 3 && block; ++i) block = same(room, x + i * dx, y + j * dy);
            if (block) object(id, x + 0.5f, y + 0.5f, angle);
        }
    }

    void furniture(const dk2::data::Definition& def, const dk2::game::Room& r) {  // placed by the game's rule (0x4EDFC0)
        const std::uint16_t centre = balance.behaviourOf(r.definition).ritualObject;  // a mod's in place of the hand or bell
        for (const dk2::game::RoomObject& o : dk2::game::roomObjects(w, rules, def, r)) {
            const std::uint16_t object = centre != 0 && (o.object == 66 || o.object == 142) ? centre : o.object;
            if (defs.objects().find(object) == nullptr) continue;
            MeshPiece p{std::string(), object, o.x, o.y, o.z, o.yaw};
            p.tilt[0] = o.tilt[0];
            p.tilt[1] = o.tilt[1];
            for (int k = 0; k < 3; ++k) p.offset[k] = o.offset[k];
            p.spin = o.spin;
            p.roll = o.roll;
            p.art = o.art;
            p.frame = o.frame;
            p.playFrom = o.playFrom;
            out.pieces.push_back(p);
        }
        // A mod's centrepiece in a room whose base has none (the Temple's hand, the Crypt's bell are
        // replaced above), and the objects round it: at the centre of the first 5x5 all of the room.
        const dk2::game::RoomBehaviour& b = balance.behaviourOf(r.definition);
        const std::string& base = def.originalName();
        alongWalls(b, r);
        if ((centre != 0 && base != "Temple" && base != "Crypt") || !b.aroundCentre.empty())
            if (const int t = dk2::game::roomplace::ritualTile(w, r); t >= 0) {
                const float cx = t % w.width + 0.5f, cy = t / w.width + 0.5f;
                if (centre != 0 && base != "Temple" && base != "Crypt" && defs.objects().find(centre) != nullptr)
                    out.pieces.push_back({std::string(), centre, cx, cy, 0.0f, yawOf(0.0f)});  // a mod's mesh is drawn from its floor at -1, as the Temple's hand (z 0)
                // yaw 0 keeps the mesh as drawn (its x along the map's x).
                for (const dk2::game::RoomBehaviour::Placed& pl : b.aroundCentre)
                    if (defs.objects().find(pl.object) != nullptr)
                        out.pieces.push_back({std::string(), pl.object, cx + pl.dx, cy + pl.dy, 0.0f, yawOf(pl.yaw)});
            }
    }

    // A mod's objects along a room's walls (RoomBehaviour::alongWalls): a tile with one solid wall
    // beside it and room on its other three sides (not a corner, not by an opening), every n-th by
    // (x + y), pushed toward the wall and turned to face the room; none within 1.6 tiles of an
    // object round the centre (the bar).
    void alongWalls(const dk2::game::RoomBehaviour& b, const dk2::game::Room& r) {
        if (b.alongWalls.empty()) return;
        const int room = w.tile(r.tiles.front() % w.width, r.tiles.front() / w.width).roomIndex;
        std::vector<std::pair<float, float>> taken;
        if (const int t = dk2::game::roomplace::ritualTile(w, r); t >= 0)
            for (const dk2::game::RoomBehaviour::Placed& pl : b.aroundCentre) taken.push_back({t % w.width + 0.5f + pl.dx, t / w.width + 0.5f + pl.dy});
        constexpr int kDx4[4] = {0, 1, 0, -1}, kDy4[4] = {-1, 0, 1, 0};
        for (const dk2::game::RoomBehaviour::Placed& pl : b.alongWalls) {
            const int every = std::max(1, int(pl.dx));
            for (const std::int32_t t : r.tiles) {
                const int x = t % w.width, y = t / w.width;
                if ((x + y) % every != 0) continue;
                int wallSide = -1, walls = 0, room3 = 0;
                for (int d = 0; d < 4; ++d) {
                    if (same(room, x + kDx4[d], y + kDy4[d])) ++room3;
                    else if (solidAt(x + kDx4[d], y + kDy4[d])) { ++walls; wallSide = d; }
                }
                if (walls != 1 || room3 != 3) continue;
                const float px = x + 0.5f + 0.18f * kDx4[wallSide], py = y + 0.5f + 0.18f * kDy4[wallSide];
                if (std::any_of(taken.begin(), taken.end(), [&](const auto& o) { return std::hypot(o.first - px, o.second - py) < 1.6f; })) continue;
                if (defs.objects().find(pl.object) != nullptr)  // a mesh's back (-y) to the wall
                    out.pieces.push_back({std::string(), pl.object, px, py, 0.0f, yawOf(float(wallSide) * 90.0f)});
            }
        }
    }

    // A torch's look and light: a room's (Rooms.kwd torch fields) or the
    // default corridor torch (mesh "Torch1", DEFAULT_TORCH_LIGHT_* variables).
    struct TorchStyle { std::string mesh; float rgb[3]; float height, radius, intensity; bool lit; };
    TorchStyle roomTorch(const dk2::data::Definition& def) const {
        const std::uint8_t* raw = def.raw.data();
        const std::uint32_t flags = dk2::data::le32(raw + kFlags);
        TorchStyle t{dk2::data::fixedString(raw + kTorchArt, 64),
                     {float(raw[kTorchColor]), float(raw[kTorchColor + 1]), float(raw[kTorchColor + 2])},
                     static_cast<std::int16_t>(dk2::data::le16(raw + kTorchHeight)) / 4096.0f,
                     std::min(dk2::data::les32(raw + kTorchRadius) / 4096.0f, 4.0f),
                     dk2::data::le16(raw + kTorchIntensity) / 128.0f, true};
        if (flags & kTorchRed) t.rgb[0] += 255;
        if (flags & kTorchGreen) t.rgb[1] += 255;
        if (flags & kTorchBlue) t.rgb[2] += 255;
        t.lit = t.rgb[0] + t.rgb[1] + t.rgb[2] > 0;
        return t;
    }

    // Wall torches (0x439BC0..0x43A0B6, 0x452D80): every face of a TORCH wall
    // (Reinforced Wall, Impenetrable Rock, Edge of Map; standard solid blocks
    // only if impenetrable) toward an open tile, by parity: north/south faces
    // where x + ax is odd, east/west faces where y + ay is even; ax/ay are 0 in
    // corridors and the room's wall alignment next to a room. The torch sits
    // 1/8 tile out from the face in the open tile, facing away from the wall.
    // A room's torch replaces the default one on its faces.
    void torches(const TorchStyle& corridor) {
        static constexpr float kSubX[4] = {0.5f, 0.125f, 0.5f, 0.875f}, kSubY[4] = {0.875f, 0.5f, 0.125f, 0.5f};
        static constexpr float kFacing[4] = {270, 0, 90, 180};
        for (int y = 0; y < w.height; ++y)
            for (int x = 0; x < w.width; ++x) {
                const dk2::game::Tile& wall = w.tile(x, y);
                const dk2::game::TerrainRule& rule = rules[wall.terrain];
                if (!rule.solid || !(rule.flags & kTerrainTorch)) continue;
                const bool standard = !art(wall.terrain, kTerrainSide).empty() && !art(wall.terrain, kTerrainTop).empty();
                if (standard && !(rule.flags & kTerrainImpenetrable)) continue;
                for (int d = 0; d < 4; ++d) {
                    const int nx = x + kDx[2 * d], ny = y + kDy[2 * d];
                    if (solidAt(nx, ny)) continue;
                    const int room = w.tile(nx, ny).roomIndex;
                    int ax = 0, ay = 0;
                    if (room >= 0 && static_cast<std::size_t>(room) < anchors.size()) {
                        ax = std::max(anchors[room].first, 0);  // policy: no anchor -> corridor parity
                        ay = std::max(anchors[room].second, 0);
                    }
                    if (d % 2 == 0 ? (x + ax) % 2 != 1 : (y + ay) % 2 != 0) continue;
                    TorchStyle style = corridor;
                    if (room >= 0)
                        if (const dk2::data::Definition* def = defs.rooms().find(w.rooms[room].definition);
                            def != nullptr && def->raw.size() >= kTorchArt + 64) {
                            const TorchStyle own = roomTorch(*def);
                            if (own.lit) style = own;
                        }
                    if (!style.lit) continue;
                    const float fx = nx + kSubX[d], fy = ny + kSubY[d];
                    // Heights count from the ground plane (floor = 1 tile); ours go up as -z.
                    if (!style.mesh.empty()) {
                        out.pieces.push_back({style.mesh, 0, fx, fy, -style.height, kFacing[d] * kPi / 180.0f});
                        out.pieces.back().fixture = true;  // (its own light's shadow of it would fall on the ceiling)
                    }
                    dk2::render::PointLight l;
                    l.x = fx;
                    l.y = fy;
                    l.z = -style.height;
                    l.r = std::min(style.rgb[0], 300.0f) / 255.0f;
                    l.g = std::min(style.rgb[1], 300.0f) / 255.0f;
                    l.b = std::min(style.rgb[2], 300.0f) / 255.0f;
                    l.radius = style.radius;
                    l.intensity = style.intensity;
                    l.shadow = true;
                    out.lights.push_back(l);
                    out.flicker.resize(out.lights.size(), 0);
                    out.flicker.back() = 1;
                    if (!style.mesh.empty())
                        out.flames.push_back({fx + kDx[2 * d] * 0.125f, fy + kDy[2 * d] * 0.125f, -style.height - 0.293f});
                }
            }
    }

    bool solidAt(int x, int y) const { return !w.inside(x, y) || rules[w.tile(x, y).terrain].solid; }
    std::string art(std::uint8_t terrain, std::size_t slot) const {
        const dk2::data::Definition* d = defs.terrain().find(terrain);
        if (d == nullptr || d->raw.size() < slot + 84) return {};
        return dk2::data::fixedString(d->raw.data() + slot, 64);
    }
    void piece(const std::string& mesh, float x, float y, int k) { out.pieces.push_back({mesh, 0, x, y, 0, yawOfK(k)}); }
    bool roomHasWalls(int x, int y) const {
        if (!w.inside(x, y) || w.tile(x, y).roomIndex < 0) return false;
        const dk2::data::Definition* d = defs.rooms().find(w.rooms[w.tile(x, y).roomIndex].definition);
        if (d == nullptr || d->raw.size() <= kFlags + 4) return false;
        if (dk2::data::le32(d->raw.data() + kFlags) & kRoomHasWalls) return true;
        // NATIVE POLICY: a room whose construction draws walls (room(): the Guard Room, whose flags
        // lack the bit) takes the wall too - else its wall piece and the terrain's face stood in one
        // plane and fought for every pixel.
        return drawsWalls(d->raw[kConstruction]);
    }
    static bool drawsWalls(std::uint8_t construction) {  // constructions with walls (0x443610)
        switch (construction) {
        case 1: case 5: case 7: case 9: case 12: case 13: return true;
        default: return false;
        }
    }

    // Four quarter pieces <prefix><n> (0x43E860): per quarter its two sides
    // and the diagonal, a bit set where that neighbour "borders" the tile.
    template <class Border> void quarterSet(const std::string& prefix, int x, int y, Border border) {
        static constexpr int kPiece[8] = {3, 0, 2, 0, 4, 1, 4, 1};  // 0x66DA08
        struct Q { int pos, k, a, b, c; };
        static constexpr Q kQ[4] = {{1, 3, 0, 1, 2}, {2, 0, 2, 3, 4}, {3, 1, 4, 5, 6}, {0, 2, 6, 7, 0}};
        for (const Q& q : kQ) {
            const int i = (border(x + kDx[q.a], y + kDy[q.a]) << 2) | (border(x + kDx[q.b], y + kDy[q.b]) << 1) |
                          int(border(x + kDx[q.c], y + kDy[q.c]));
            piece(prefix + std::to_string(kPiece[i]), x + kQx[q.pos], y + kQy[q.pos], q.k);
        }
    }

    // Liquid beds (0x43E440): one whole piece by the 8-neighbour pattern, else quarters.
    void liquidBed(const std::string& name, bool water, int x, int y) {
        const std::uint8_t id = w.tile(x, y).terrain;
        int mask = 0;
        for (int i = 0; i < 8; ++i) {
            const int nx = x + kDx[i], ny = y + kDy[i];
            if (!w.inside(nx, ny) || w.tile(nx, ny).terrain == id) mask |= 1 << i;
        }
        if (water && mask == 0xFF) return;
        struct P { int value, care, piece, k; };  // 0x66CC30, first match wins
        static constexpr P kTable[] = {
            {0x07, 0x57, 1, 0}, {0x1C, 0x5D, 1, 1}, {0x70, 0x75, 1, 2}, {0xC1, 0xD5, 1, 3},
            {0xFD, 0xFF, 2, 0}, {0xF7, 0xFF, 2, 1}, {0xDF, 0xFF, 2, 2}, {0x7F, 0xFF, 2, 3},
            {0xC7, 0xD7, 0, 0}, {0x1F, 0x5F, 0, 1}, {0xF1, 0xF5, 0, 3}, {0x7C, 0x7D, 0, 2},
            {0xFF, 0xFF, 3, 0},
        };
        for (const P& p : kTable)
            if ((mask & p.care) == p.value) { piece(name + std::to_string(p.piece), x + 0.5f, y + 0.5f, p.k); return; }
        static constexpr int kPiece[8][2] = {{5, 1}, {4, 1}, {5, 1}, {4, 1}, {4, 2}, {6, 3}, {4, 2}, {7, 2}};  // 0x66DEA0
        for (int q = 0; q < 4; ++q) {
            const int ccw = (2 * q + 6) & 7, diag = (2 * q + 7) & 7, cw = (2 * q) & 7;  // p0: W, NW, N
            const int i = (((mask >> ccw) & 1) << 2) | (((mask >> diag) & 1) << 1) | ((mask >> cw) & 1);
            piece(name + std::to_string(kPiece[i][0]), x + kQx[q], y + kQy[q], kPiece[i][1] + q);
        }
    }

    // A wall face run along its neighbours (rooms 0x444F10, hero walls 0x43F1B6):
    // a full piece when both sides continue, else two half pieces.
    void wallRun(const std::string& prefix, int x, int y, int d, bool left, bool right, int full, int leftEnd,
                 int rightEnd) {
        if (left && right) { piece(prefix + std::to_string(full), x + 0.5f, y + 0.5f, d); return; }
        piece(prefix + std::to_string(left ? 6 : leftEnd), x + kQx[d], y + kQy[d], d);
        piece(prefix + std::to_string(right ? 6 : rightEnd), x + kQx[(d + 1) & 3], y + kQy[(d + 1) & 3], d);
    }

    void terrain(int x, int y) {
        const dk2::game::Tile& t = w.tile(x, y);
        const dk2::game::TerrainRule& rule = rules[t.terrain];
        if (rule.room || !rule.known) return;  // room tiles: room()
        const std::size_t cell = std::size_t(y) * w.width + x;
        const std::string player = std::to_string(std::max(int(t.owner) - 1, 0));
        if (!rule.solid) {
            if (rule.flags & kLiquid) {  // the surface stays with the backdrop
                liquidBed(art(t.terrain, kTerrainComplete), art(t.terrain, kTerrainTop) == "Water", x, y);
                return;
            }
            out.cells[cell] = 1;
            if (rule.flags & kPlayerPath)
                quarterSet("Claimed Floor" + player + "_", x, y, [&](int nx, int ny) {
                    return !w.inside(nx, ny) || w.tile(nx, ny).terrain != t.terrain;
                });
            else if (const std::string m = art(t.terrain, kTerrainComplete); !m.empty())
                piece(m, x + 0.5f, y + 0.5f, 0);
            return;
        }
        const std::string side = art(t.terrain, kTerrainSide), top = art(t.terrain, kTerrainTop);
        const bool standard = !side.empty() && !top.empty();
        if (!standard && !(rule.flags & kPlayerWall)) return;
        out.cells[cell] = 1;
        if (standard) {
            // NATIVE PRESENTATION: a tile tagged for digging keeps its top (the overlays mark it,
            // WorldStream::overlays); the original's tagged art (Terrain.kwd 0x11C) is another picture
            // in a pack - its stones elsewhere - and the original showed anyone's tags to everyone.
            piece(top, x + 0.5f, y + 0.5f, 0);
        } else {
            quarterSet("Claimed Top" + player + "_", x, y, [&](int nx, int ny) { return !solidAt(nx, ny); });
        }
        for (int d = 0; d < 4; ++d) {
            const int nx = x + kDx[2 * d], ny = y + kDy[2 * d];
            if (w.inside(nx, ny) && rules[w.tile(nx, ny).terrain].solid) continue;
            if ((rule.flags & kAllowRoomWalls) && roomHasWalls(nx, ny)) continue;  // the room draws this wall
            if (t.owner == kHeroes && (rule.flags & kPlayerWall)) {
                const auto continues = [&](int side8, int diag8) {
                    return solidAt(x + kDx[side8 & 7], y + kDy[side8 & 7]) && !solidAt(x + kDx[diag8 & 7], y + kDy[diag8 & 7]);
                };
                const bool even = d % 2 == 0 ? x % 2 == 0 : y % 2 == 1;
                wallRun("Herowall_LevelDefaultPart", x, y, d, continues(2 * d - 2 + 8, 2 * d - 1 + 8),
                        continues(2 * d + 2, 2 * d + 1), even ? 8 : 7, 5, 4);
            } else if (!side.empty()) {
                piece(side, x + 0.5f, y + 0.5f, d);
            }
        }
    }

    // Walls of a room against ALLOW_ROOM_WALLS terrain, drawn by the room tile
    // (0x444F10): pieces <name>4..8; 7/8 alternate by parity aligned per room
    // on its first full wall piece (0x4ECEB0).
    void roomWalls(int room, const std::string& name, const dk2::game::Room& r) {
        const auto wallAt = [&](int x, int y) {
            return w.inside(x, y) && rules[w.tile(x, y).terrain].solid && (rules[w.tile(x, y).terrain].flags & kAllowRoomWalls);
        };
        std::vector<std::int32_t> tiles(r.tiles);
        std::sort(tiles.begin(), tiles.end());
        int alignX = -1, alignY = -1;
        for (int pass = 0; pass < 2; ++pass)
            for (const std::int32_t t : tiles) {
                const int x = t % w.width, y = t / w.width;
                for (int d = 0; d < 4; ++d) {
                    if (!wallAt(x + kDx[2 * d], y + kDy[2 * d])) continue;
                    const int l = (2 * d + 6) & 7, ld = (2 * d + 7) & 7, rr = (2 * d + 2) & 7, rd = (2 * d + 1) & 7;
                    const bool left = same(room, x + kDx[l], y + kDy[l]) && wallAt(x + kDx[ld], y + kDy[ld]);
                    const bool right = same(room, x + kDx[rr], y + kDy[rr]) && wallAt(x + kDx[rd], y + kDy[rd]);
                    if (pass == 0) {
                        if (left && right && d % 2 == 0 && alignX < 0) alignX = x & 1;
                        if (left && right && d % 2 == 1 && alignY < 0) alignY = (y & 1) ^ 1;
                        continue;
                    }
                    if (static_cast<std::size_t>(room) < anchors.size()) anchors[room] = {alignX, alignY};
                    const bool eight = d % 2 == 0 ? alignX >= 0 && (x + alignX) % 2 == 0 : alignY >= 0 && (y + alignY) % 2 == 1;
                    wallRun(name, x, y, d, left, right, eight ? 8 : 7, 4, 5);
                }
            }
    }

    // Same-room bits of the 8 neighbours (tile byte +0xC, 0x4EFF00).
    int mask8(int room, int x, int y) const {
        int m = 0;
        for (int i = 0; i < 8; ++i) m |= int(same(room, x + kDx[i], y + kDy[i])) << i;
        return m;
    }
    // Quarter q of a tile: code = A | D<<1 | B<<2 from neighbours side A (2q),
    // diagonal D (2q-1), side B (2q-2) of `bits`; table -> (piece, k0); k = k0 + q + turn.
    struct PK { int piece, k; };
    void quarterPieces(const std::string& name, int x, int y, int bits, const PK table[8], int turn = 0) {
        for (int q = 0; q < 4; ++q) {
            const int code = ((bits >> (2 * q)) & 1) | (((bits >> ((2 * q + 7) & 7)) & 1) << 1) |
                             (((bits >> ((2 * q + 6) & 7)) & 1) << 2);
            if (table[code].piece < 0) continue;
            piece(name + std::to_string(table[code].piece), x + kQx[q], y + kQy[q], table[code].k + q + turn);
        }
    }
    void quarterAll(const std::string& name, int pieceNo, int x, int y) {
        for (int q = 0; q < 4; ++q) piece(name + std::to_string(pieceNo), x + kQx[q], y + kQy[q], q);
    }

    // Interior tiles of normal rooms get the whole piece 9 (0x454110) except
    // these rooms; some alternate it in a checkerboard (room +0x80 phase
    // unknown, taken as 0), the Graveyard not under its crypt (object 75).
    std::vector<std::int32_t> cryptTiles;  // this room's crypts (RoomFurniture.h, 0x4DD5C0)
    bool wholePiece(const std::string& room, int x, int y) const {
        if (room == "Portal" || room == "Dungeon Heart" || room == "Wooden Bridge" || room == "Stone Bridge" ||
            room == "Hero Stone Bridge")
            return false;
        if (room == "Guard Room" || room == "Work Shop" || room == "Casino") return (x + y) % 2 == 0;
        if (room == "Graveyard") {
            if (std::find(cryptTiles.begin(), cryptTiles.end(), y * w.width + x) != cryptTiles.end()) return false;  // the room's own
            for (const dk2::game::Object& o : w.objects)  // a level's placed ones
                if (dk2::game::isDefinition(o.definition, balance.ids.graveyardCrypt) && o.position.x / dk2::game::kTile == x && o.position.y / dk2::game::kTile == y) return false;
        }
        return true;
    }

    // Normal rooms (0x444970) and bridges (0x443910): quarters by table 0x66DDA0
    // (Stone Bridge: 0x66DE60); interior tiles one whole piece 9 or four piece 3.
    void normalFloor(const dk2::data::Definition& def, const std::string& name, int room, int x, int y, bool bridge) {
        static constexpr PK kNormal[8] = {{1, 3}, {0, 3}, {1, 3}, {0, 3}, {0, 0}, {2, 1}, {0, 0}, {3, 0}};
        static constexpr PK kStone[8] = {{1, 3}, {0, 3}, {1, 3}, {0, 3}, {0, 2}, {2, 1}, {0, 2}, {3, 0}};
        const int m = mask8(room, x, y);
        if (!bridge && m == 0xFF) {
            if (wholePiece(def.name, x, y)) piece(name + "9", x + 0.5f, y + 0.5f, 0);
            else quarterAll(name, 3, x, y);
            return;
        }
        quarterPieces(name, x, y, m, def.originalName() == "Stone Bridge" ? kStone : kNormal);
    }

    // Prison, Temple, Combat Pit (0x443F20): interior tiles piece 13 in each
    // quarter; the ring around the interior by "inner" neighbours (table
    // 0x66DDE0), the outer edge by missing neighbours (0x66DE20, turned twice).
    // A prison's door tile is one piece 14 instead (room(), 0x4E32C0).
    void doubleQuadFloor(const std::string& name, int room, int x, int y) {
        static constexpr PK kInner[8] = {{-1, 0}, {10, 2}, {11, 1}, {10, 2}, {10, 1}, {12, 3}, {10, 1}, {12, 3}};
        static constexpr PK kOuter[8] = {{3, 2}, {0, 2}, {2, 1}, {0, 2}, {0, 1}, {3, 0}, {0, 1}, {1, 1}};
        const int m = mask8(room, x, y);
        if (m == 0xFF) { quarterAll(name, 13, x, y); return; }
        int inner = 0;
        for (int i = 0; i < 8; ++i)
            if ((m >> i) & 1) inner |= int(mask8(room, x + kDx[i], y + kDy[i]) == 0xFF) << i;
        for (int q = 0; q < 4; ++q) {
            const int code = ((inner >> (2 * q)) & 1) | (((inner >> ((2 * q + 7) & 7)) & 1) << 1) |
                             (((inner >> ((2 * q + 6) & 7)) & 1) << 2);
            const int miss = ~m & 0xFF;
            const int outer = ((miss >> (2 * q)) & 1) | (((miss >> ((2 * q + 7) & 7)) & 1) << 1) |
                              (((miss >> ((2 * q + 6) & 7)) & 1) << 2);
            const PK pk = code != 0 ? kInner[code] : PK{kOuter[outer].piece, kOuter[outer].k + 2};
            piece(name + std::to_string(pk.piece), x + kQx[q], y + kQy[q], pk.k + q);
        }
    }

    void room(int index) {
        const dk2::game::Room& r = w.rooms[index];
        if (r.tiles.empty()) return;  // e.g. hidden by the fog of war (FogOfWar.h)
        const dk2::data::Definition* def = defs.rooms().find(r.definition);
        if (def == nullptr || def->raw.size() < kTorchArt + 84) return;
        const std::string name = dk2::data::fixedString(def->raw.data() + kComplete, 64);
        if (name.empty()) return;
        for (const std::int32_t t : r.tiles) out.cells[t] = 1;
        switch (def->raw[kConstruction]) {
        case kNormal:
        case kQuad:
            cryptTiles.clear();
            if (def->originalName() == "Graveyard")
                for (const dk2::game::RoomObject& o : dk2::game::roomObjects(w, rules, *def, r))
                    if (o.object == balance.ids.graveyardCrypt) cryptTiles.push_back(o.tile);
            for (const std::int32_t t : r.tiles)
                normalFloor(*def, name, index, t % w.width, t / w.width, def->raw[kConstruction] == kQuad);
            break;
        case kDoubleQuad: {
            std::int32_t door = -1;  // a prison's door tile draws its one piece 14 (0x443F20)
            if (def->originalName() == "Prison")
                for (const dk2::game::RoomObject& o : dk2::game::roomObjects(w, rules, *def, r)) if (o.object == 109) door = o.tile;
            for (const std::int32_t t : r.tiles) {
                if (t == door) piece(name + "14", t % w.width + 0.25f, t / w.width + 0.25f, 0);  // set like a first quarter, unturned
                else doubleQuadFloor(name, index, t % w.width, t / w.width);
            }
            break;
        }
        case kHeroGateFinal:
        case kHeroGate2x2: {  // one whole piece per tile from a fixed table (0x66DCC8, 0x4F0070)
            static constexpr PK kFinal[6][3] = {{{2, 0}, {0, 0}, {2, 2}}, {{2, 0}, {1, 0}, {2, 2}}, {{2, 0}, {1, 0}, {2, 2}},
                                                {{2, 0}, {1, 0}, {2, 2}}, {{2, 0}, {1, 0}, {2, 2}}, {{-1, 0}, {8, 0}, {-1, 0}}};
            int x0 = w.width, y0 = w.height;
            for (const std::int32_t t : r.tiles) { x0 = std::min(x0, t % w.width); y0 = std::min(y0, t / w.width); }
            for (const std::int32_t t : r.tiles) {
                const int lx = t % w.width - x0, ly = t / w.width - y0;
                if (def->raw[kConstruction] == kHeroGate2x2) {
                    if (lx < 2 && ly < 2) piece(name + std::to_string(ly * 2 + lx), t % w.width + 0.5f, t / w.width + 0.5f, 0);
                } else if (lx < 3 && ly < 6 && kFinal[ly][lx].piece >= 0) {  // files are numbered from 1
                    piece(name + std::to_string(kFinal[ly][lx].piece + 1), t % w.width + 0.5f, t / w.width + 0.5f, kFinal[ly][lx].k);
                }
            }
            break;
        }
        case kFrontEnd: {
            // The 3D front end's hall (FrontEnd3DLevel's "Hero Gate [ FrontEnd ]"): a whole piece a
            // tile, 3DFrontend1.. in the room's tile order, each at its tile; the thirteenth and the
            // fifteenth stand once more a tile further down the hall (the pieces' layout from
            // OpenKeeper's notes).
            std::vector<std::int32_t> tiles(r.tiles);
            std::sort(tiles.begin(), tiles.end());  // row-major: y, then x
            for (std::size_t i = 0; i < tiles.size(); ++i) {
                const float cx = tiles[i] % w.width + 0.5f, cy = tiles[i] / w.width + 0.5f;
                out.pieces.push_back({name + std::to_string(i + 1), 0, cx, cy, 0, 0});
                if (i + 1 == 13 || i + 1 == 15) out.pieces.push_back({name + std::to_string(i + 1), 0, cx, cy + 1.0f, 0, 0});
                // The hall's own things, as the original's routine sets them (0x4DEF30, by the tile's
                // place in the room, each at the tile's centre, facing 0x400 of 2048 unless said):
                // a chain down each side (object 132: tiles 0, 3, 6, 9, and 5, 8, 11, 14 facing 0),
                // the banners in pairs along the middle (89 and 134 on tiles 1 and 7, 135 and 136 on
                // 4 and 10), the gem holder on tile 1 (131).
                // Not placed: tile 3's seven My Pet Dungeon tables (133, each with its level's name)
                // and tile 10's thirty map objects (102) - the map below stands for those.
                const auto facing = [](int of2048) { return -float(of2048) * 360.0f / 2048.0f; };
                switch (i) {
                case 0: case 3: case 6: case 9: object(132, cx, cy, facing(0x400)); break;
                case 5: case 8: case 11: case 14: object(132, cx, cy, facing(0)); break;
                default: break;
                }
                if (i == 1 || i == 7) { object(89, cx, cy, facing(0x400)); object(134, cx, cy, facing(0x400)); }
                if (i == 4 || i == 10) { object(135, cx, cy, facing(0x400)); object(136, cx, cy, facing(0x400)); }
                if (i == 1) object(131, cx, cy, facing(0x400));
                if (i + 1 == 11) {
                    // The campaign's map on its table: the land's base and every level's own piece of it
                    // (3dmap_level21 here; the levels' pieces, 3dmap_level<n>, are the menu's to draw - GameSession,
                    // each as the campaign stands with it).
                    // They stand on the floor (a floor's height up, as OpenKeeper sets them), not at the pieces' zero.
                    out.pieces.push_back({"3dmap_level21", 0, cx, cy, -1.0f, 0});
                }
                // NATIVE POLICY: a warm light over every tile of the hall - its own lamps are not decoded,
                // and by the candles alone the vault stood black.
                dk2::render::PointLight l;
                l.x = cx; l.y = cy; l.z = -2.6f;
                l.r = 1.0f; l.g = 0.92f; l.b = 0.78f;  // near white: the map's greens stay green
                l.radius = 3.6f;
                l.intensity = 0.7f;
                out.lights.push_back(l);
            }
            return;  // its walls are the pieces' own
        }
        case kThreeByThree: {
            std::vector<std::int32_t> tiles(r.tiles);
            std::sort(tiles.begin(), tiles.end());  // row-major: y, then x
            for (std::size_t i = 0; i < tiles.size() && i < 9; ++i)
                out.pieces.push_back({name + std::to_string(i), 0, tiles[i] % w.width + 0.5f, tiles[i] / w.width + 0.5f, 0, 0});
            if (def->originalName() == "Portal") {  // OpenKeeper's extra centre light
                dk2::render::PointLight l;
                l.x = tiles[tiles.size() / 2] % w.width + 0.5f;
                l.y = tiles[tiles.size() / 2] / w.width + 0.5f;
                l.z = -2.0f;
                l.r = 1.0f; l.g = 33 / 255.0f; l.b = 26 / 255.0f;
                l.radius = 2.0f;
                l.intensity = 1.0f;
                out.lights.push_back(l);
            }
            break;
        }
        case kFiveByFive: {
            int x0 = w.width, y0 = w.height;
            for (const std::int32_t t : r.tiles) { x0 = std::min(x0, t % w.width); y0 = std::min(y0, t / w.width); }
            for (const std::int32_t t : r.tiles) {
                const int lx = t % w.width - x0, ly = t / w.width - y0;
                const float cx = t % w.width + 0.5f, cy = t / w.width + 0.5f;
                int piece = -1;
                float angle = 0;
                const bool outerX = lx == 0 || lx == 4, outerY = ly == 0 || ly == 4;
                const bool innerX = lx == 1 || lx == 3, innerY = ly == 1 || ly == 3;
                if (outerX && outerY) { piece = 3; angle = lx == 0 ? (ly == 0 ? 90 : 180) : (ly == 0 ? 0 : -90); }
                else if (outerX || outerY) { piece = 2; angle = lx == 0 ? 180 : lx == 4 ? 0 : ly == 0 ? 90 : -90; }
                else if (innerX && innerY) { piece = 0; angle = lx == 1 ? (ly == 1 ? 0 : 90) : (ly == 1 ? -90 : 180); }
                else if (innerX || innerY) { piece = 1; angle = lx == 1 ? 90 : lx == 3 ? -90 : ly == 1 ? 0 : 180; }
                if (piece >= 0) out.pieces.push_back({name + std::to_string(piece), 0, cx, cy, 0, yawOf(angle)});
            }
            // Centre objects (0x4DB737): the heart 13, three big steps 88 at
            // 0, 682 and 1364 of 2048, the arches 86, all at the centre tile's
            // height 0, one tile below the floor (the plug 96 belongs to decay).
            const float cx = x0 + 2.5f, cy = y0 + 2.5f;
            const dk2::game::Player* keeper = w.player(r.owner);
            if (keeper != nullptr && !keeper->playing()) break;  // destroyed: nothing stands there (0x4DAA10)
            if (!heartPlaced(cx, cy)) object(balance.ids.heartObject, cx, cy, 0, 0.0f);
            for (const float a : {0.0f, 682.0f, 1364.0f}) object(88, cx, cy, -a * 360.0f / 2048.0f, 0.0f);
            object(86, cx, cy, 0, 0.0f);
            break;
        }
        default:
            for (const std::int32_t t : r.tiles) out.cells[t] = 0;  // not built yet: the plain backdrop shows it
            return;
        }
        if (drawsWalls(def->raw[kConstruction])) roomWalls(index, name, r);
        if (!w.localHeartLost(r.owner)) {
            pillars(index, def->name, r);
            furniture(*def, r);
        }
    }
};

}  // namespace

void buildRoomGeometry(const dk2::game::World& world, const dk2::data::GameDefinitions& defs,
                       const dk2::game::TerrainRules& rules, const dk2::game::Balance& balance, RoomGeometry& out) {
    out.pieces.clear();
    out.lights.clear();
    out.flames.clear();
    out.flicker.clear();
    out.cells.assign(world.tiles.size(), 0);
    Builder b{world, defs, rules, balance, out, std::vector<std::pair<int, int>>(world.rooms.size(), {-1, -1}), {}};
    for (std::size_t i = 0; i < world.rooms.size(); ++i) b.room(static_cast<int>(i));
    for (int y = 0; y < world.height; ++y)
        for (int x = 0; x < world.width; ++x) b.terrain(x, y);
    dk2::data::Variables v;
    v.load(defs.globalVariables(), world.variables);
    using dk2::data::Misc;
    const Builder::TorchStyle corridor{"Torch1",
                                       {float(v.misc(Misc::DEFAULT_TORCH_LIGHT_RED, 300)),
                                        float(v.misc(Misc::DEFAULT_TORCH_LIGHT_GREEN, 200)),
                                        float(v.misc(Misc::DEFAULT_TORCH_LIGHT_BLUE, 100))},
                                       v.misc(Misc::DEFAULT_TORCH_LIGHT_HEIGHT_TILES, 6144) / 4096.0f,
                                       std::min(v.misc(Misc::DEFAULT_TORCH_LIGHT_RADIUS_TILES, 6144) / 4096.0f, 4.0f),
                                       v.misc(Misc::DEFAULT_TORCH_LIGHT_INTENSITY, 180) / 128.0f, true};
    b.torches(corridor);
}

void buildLiquidBeds(const dk2::game::World& world, const dk2::data::GameDefinitions& defs,
                     const dk2::game::TerrainRules& rules, const dk2::game::Balance& balance, std::vector<MeshPiece>& out) {
    RoomGeometry geometry;
    Builder b{world, defs, rules, balance, geometry, {}, {}};
    for (int y = 0; y < world.height; ++y)
        for (int x = 0; x < world.width; ++x) {
            const dk2::game::Tile& t = world.tile(x, y);
            const dk2::game::TerrainRule& rule = rules[t.terrain];
            if (rule.room || !rule.known || rule.solid || !(rule.flags & kLiquid)) continue;  // as Builder::terrain
            b.liquidBed(b.art(t.terrain, kTerrainComplete), b.art(t.terrain, kTerrainTop) == "Water", x, y);
        }
    out = std::move(geometry.pieces);
}

}  // namespace native_game
