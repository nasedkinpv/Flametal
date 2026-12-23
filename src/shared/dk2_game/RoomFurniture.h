#pragma once
// Room furniture: which object stands on which tile of a room. One rule for
// the simulation (a room's capacity, the PLAYER_ROOM_FURNITURE condition) and
// the renderer (RoomGeometry draws what this places).
// Placed as the original does (roomObjects below, 0x4EDFC0).
#include "dk2_data/Definitions.h"
#include "dk2_game/Rules.h"
#include "dk2_game/World.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace dk2::game {

// What a room does beyond its Rooms.kwd record, by room id: the original's
// room table (0x6A1E98: what a creature set down there does, 0x4E8DA0) and
// its capacity rule (CRoom +0x67, 0x4E3ED0). Balance holds one per room,
// filled with the original's (originalRoomBehaviour) and game.toml
// [rooms."<name>"] keys (setRoomField) - new rooms of mods declare theirs.
struct RoomBehaviour {
    // Set down there: nothing special, dazed (as off the rooms), the room's
    // job (dropJob, a Creatures.kwd job id), eat (Hatchery), take a lair place.
    enum class Drop : std::uint8_t { None, Daze, Job, Eat, Lair } drop = Drop::None;
    std::int32_t dropJob = 0;
    // Capacity: its tiles, nothing, its furniture, furniture + 1 once it has
    // any, or unbounded (0xFFFF: the Prison keeps its own).
    enum class Capacity : std::uint8_t { Tiles, None, Furniture, FurniturePlusOne, Unbounded } capacity = Capacity::Tiles;
    // How many creatures it draws through the portal (CRoom 0x4DCE70): its
    // tiles, its interior (all 8 neighbours in the room), or 2 once it has an
    // interior for its altar.
    enum class Lodging : std::uint8_t { Tiles, Interior, Altar } lodging = Lodging::Tiles;
    // The computer keeper: whether it builds this room at all, and the room
    // it would have it next to (0x6A3088; 0 any).
    bool aiBuilds = false;
    std::uint16_t aiNextTo = 0;
    // Its workers stand at a piece of its furniture, facing it, where their
    // bodies would touch it: half its width (Objects.kwd +0x32C) and half
    // theirs (Creatures.kwd +0xEA0), times standPercent. The bearing: none
    // (any free tile, no furniture), random, one of two sides (0 or 180
    // degrees), or fixed by the tile (the same spot every time).
    // Rim: no furniture - a free tile on its edge, a quarter tile out from
    // the room's centre, facing the centre (the Temple round its pool).
    enum class Stand : std::uint8_t { Anywhere, Random, TwoSides, ByTile, Rim } stand = Stand::Anywhere;
    // The shape a computer keeper gives it, wide x deep tiles; 0: its
    // preset's square (DefaultRoomSize). NATIVE POLICY: read off the rooms
    // people built in the game's maps (tests/game_core/layout_corpus).
    std::uint8_t aiWide = 0, aiDeep = 0;
    // The rooms people put it next to, most often first (0: none; the heart
    // is 5): a computer keeper grows it beside the first of them it has.
    std::array<std::uint16_t, 3> aiNear{};
    std::uint8_t perPiece = 1;     // workers a piece of furniture takes
    std::int32_t standPercent = 100;
    // (Last: the table below fills the fields above by position.) How it is drawn
    // (native_game): its pieces' and its panel picture's colour multiplied by 0xRRGGBB.
    // A mod's room has its base's pieces; this tells the two apart.
    std::int32_t tint = 0xFFFFFF;
    // Who stands on an inner tile (all eight neighbours the room) is drawn this many hundredths of
    // a tile lower: in a sunken pool, waist-deep (a mod's bath). 0: on the floor. Not fliers.
    std::int32_t wadePercent = 0;
    // The record's effects (Rooms.kwd 0x382, up to eight: the Temple's pool mist and bubbles, the
    // Workshop's steam and smoke) rise in it about once in this many seconds near the camera; 0 never
    // (the original rooms, until how and when the original sets them off is decoded). NATIVE POLICY.
    std::int32_t ambienceSeconds = 0;
    // What stands at its centre when the whole 5x5 round it is the room (the Temple's hand, the
    // Crypt's bell; roomObjects ritualTile): an Objects.kwd id in their place (a mod's fountain), and
    // an Effects.kwd id rising from it this many times a second (steam). 0: as the base has it / none.
    std::uint16_t ritualObject = 0, ritualEffect = 0;
    std::int32_t ritualEffectsPerSecond = 2;
    // Objects around that centre (a mod's room: a bar counter by the dancers' pole), placed when the
    // centre is: its offset in tiles and its turn in degrees. Any room's base may have them.
    struct Placed { std::uint16_t object = 0; float dx = 0, dy = 0, yaw = 0; };
    std::vector<Placed> aroundCentre{};
    // Objects along its walls (`along_walls = [["Club Table", 2]]`): on each tile with one solid wall
    // beside it, every `dx`-th along, facing into the room; not in corners, by an opening or where an
    // object round the centre stands. Drawn only (native_game RoomGeometry).
    std::vector<Placed> alongWalls{};
};

// The original's, by Rooms.kwd id (1 Treasury .. 17 Stone Bridge); rooms
// not listed (mods' new ones until they say) behave as RoomBehaviour{}.
inline RoomBehaviour originalRoomBehaviour(std::uint16_t room);

// The shapes people built (layout_corpus over the 220 maps: the median
// bounding box per room kind), by Rooms.kwd id.
// TODO(ai-training): a stand-in from designers' maps - learn it again from
// players' games once there is a base of them.
inline void corpusShape(RoomBehaviour& b, std::uint16_t room) {
    struct Shape { std::uint16_t room; std::uint8_t wide, deep; std::array<std::uint16_t, 3> near; };
    // ids: 1 Treasury, 2 Lair, 4 Hatchery, 5 Heart, 6 Library, 7 Training,
    // 9 Guard, 10 Work Shop, 11 Prison, 12 Torture, 13 Temple, 14 Graveyard.
    static constexpr Shape kShapes[] = {
        {1, 5, 3, {5, 4, 2}},     // Treasury: by the heart, a Hatchery, a Lair
        {2, 3, 3, {2, 4, 5}},     // Lair (grown as its creatures come): lairs, a Hatchery, the heart
        {4, 5, 4, {2, 1, 5}},     // Hatchery
        {6, 4, 4, {4, 1, 5}},     // Library
        {7, 5, 4, {4, 2, 5}},     // Training Room
        {9, 4, 3, {9, 11, 1}},    // Guard Room
        {10, 4, 3, {4, 2, 7}},    // Work Shop
        {11, 3, 3, {11, 9, 12}},  // Prison
        {12, 4, 3, {2, 4, 5}},    // Torture Chamber
        {13, 5, 5, {13, 5, 2}},   // Temple
        {14, 5, 3, {14, 2, 5}},   // Graveyard
        {15, 6, 5, {4, 1, 2}},    // Casino
        {16, 5, 5, {4, 1, 7}},    // Combat Pit
    };
    for (const Shape& s : kShapes)
        if (s.room == room) { b.aiWide = s.wide; b.aiDeep = s.deep; b.aiNear = s.near; }
}

inline RoomBehaviour originalRoomBehaviour(std::uint16_t room) {
    RoomBehaviour b = [&]() -> RoomBehaviour {
    using D = RoomBehaviour::Drop;
    using C = RoomBehaviour::Capacity;
    using L = RoomBehaviour::Lodging;
    //                 drop     job capacity             lodging      ai     next to
    using S = RoomBehaviour::Stand;
    const auto at = [](RoomBehaviour b, S stand, std::uint8_t perPiece = 1, std::int32_t percent = 100) {
        b.stand = stand;
        b.perPiece = perPiece;
        b.standPercent = percent;
        return b;
    };
    // Training (state 108, 0x4F2FF0): the nearest free dummy, a random bearing.
    if (room == 7) return at({D::Job, 4, C::FurniturePlusOne, L::Tiles, true, 5}, S::Random);
    // Library (53, 0x4E1ED0): a bookcase, in front or (50%) behind it.
    if (room == 6) return at({D::Job, 3, C::FurniturePlusOne, L::Tiles, true, 2}, S::TwoSides);
    // Workshop (63, 0x4F5BE0): two to an anvil, bucket or bench, its spot fixed by its tile.
    if (room == 10) return at({D::Job, 5, C::FurniturePlusOne, L::Tiles, true, 5}, S::ByTile, 2);
    // Temple (103/104): on the rim round the pool, facing its centre.
    if (room == 13) return at({D::Job, 8, C::Tiles, L::Altar, true, 12}, S::Rim);
    // Casino (145): one to a table or barrel, 1.1 x the touching distance.
    if (room == 15) return at({D::Job, 9, C::FurniturePlusOne, L::Tiles, true, 1}, S::Random, 1, 110);
    switch (room) {
    case 1: return {D::None, 0, C::Tiles, L::Tiles, true, 5};                // Treasury, by the heart
    case 2: return {D::Lair, 0, C::Tiles, L::Tiles, true, 4};                // Lair (state 0x4F), by a Hatchery
    case 3: return {D::None, 0, C::None, L::Tiles, true, 0};                 // Portal
    case 4: return {D::Eat, 0, C::Tiles, L::Tiles, true, 2};                  // Hatchery (state 0x5C), by a Lair
    case 8: case 17: return {D::None, 0, C::Tiles, L::Tiles, false, 0};      // bridges: no state
    case 9: return {D::Job, 6, C::Tiles, L::Tiles, false, 0};                // Guard Room: guard
    case 11: return {D::None, 0, C::Unbounded, L::Interior, true, 7};        // Prison (captives: systems/Hand.cpp)
    case 12: return {D::Job, 7, C::Furniture, L::Tiles, true, 11};           // Torture Chamber
    case 14: return {D::None, 0, C::Tiles, L::Tiles, true, 12};              // Graveyard: no state
    case 16: return {D::None, 0, C::Tiles, L::Interior, true, 11};           // Combat Pit (own handling)
    default: return {};                                                             // Heart, heroes' and unused rooms
    }
    }();
    corpusShape(b, room);
    return b;
}

// game.toml [rooms."<name>"]: drop (0 none, 1 daze, 2 job, 3 eat, 4 lair),
// drop_job, capacity (0 tiles, 1 none, 2 furniture, 3 furniture + 1, 4
// unbounded), lodging (0 tiles, 1 interior, 2
// altar), ai_builds (0/1), ai_next_to (a Rooms.kwd id), stand (0 any free
// tile, 1 random bearing, 2 two sides, 3 by tile, 4 rim), per_piece, stand_percent,
// ai_wide, ai_deep (a computer keeper's shape for it; 0 its preset's square).
// False for an unknown key.
inline bool setRoomField(RoomBehaviour& r, const std::string& key, std::int32_t v) {
    if (key == "drop") { r.drop = RoomBehaviour::Drop(std::clamp(v, 0, 4)); return true; }
    if (key == "drop_job") { r.dropJob = v; return true; }
    if (key == "tint") { r.tint = v & 0xFFFFFF; return true; }
    if (key == "wade_percent") { r.wadePercent = std::clamp(v, 0, 100); return true; }
    if (key == "ambience_seconds") { r.ambienceSeconds = std::max(v, 0); return true; }
    if (key == "ritual_object") { r.ritualObject = std::uint16_t(std::clamp(v, 0, 65535)); return true; }
    if (key == "ritual_effect") { r.ritualEffect = std::uint16_t(std::clamp(v, 0, 65535)); return true; }
    if (key == "ritual_effects_per_second") { r.ritualEffectsPerSecond = std::clamp(v, 1, 20); return true; }
    if (key == "capacity") { r.capacity = RoomBehaviour::Capacity(std::clamp(v, 0, 4)); return true; }
    if (key == "lodging") { r.lodging = RoomBehaviour::Lodging(std::clamp(v, 0, 2)); return true; }
    if (key == "ai_builds") { r.aiBuilds = v != 0; return true; }
    if (key == "ai_next_to") { r.aiNextTo = std::uint16_t(std::clamp(v, 0, 65535)); return true; }
    if (key == "stand") { r.stand = RoomBehaviour::Stand(std::clamp(v, 0, 4)); return true; }
    if (key == "per_piece") { r.perPiece = std::uint8_t(std::clamp(v, 1, 8)); return true; }
    if (key == "stand_percent") { r.standPercent = std::clamp(v, 10, 400); return true; }
    if (key == "ai_wide") { r.aiWide = std::uint8_t(std::clamp(v, 0, 15)); return true; }
    if (key == "ai_deep") { r.aiDeep = std::uint8_t(std::clamp(v, 0, 15)); return true; }
    return false;
}

struct Furniture {
    std::uint16_t object = 0;  // Objects.kwd id
    std::int32_t tile = 0;
    bool wall = false;         // a wall piece (the room's capacity counts it; work is at the centre pieces)
};

// A piece of a room as the original places it (0x4EDFC0 and the per-room
// functions it calls): an object at a point, turned, maybe tilted, its mesh
// drawn moved by an offset; the wheel in the middle of a torture chamber
// lies flat and turns.
struct RoomObject {
    std::uint16_t object = 0;     // Objects.kwd id
    std::int32_t tile = 0;
    float x = 0, y = 0;           // tiles (its logical place)
    float z = -1;                 // its floor (ours: -1 a normal floor, up negative)
    float yaw = 0;                // radians, turning +x toward +y (0x200 a quarter)
    float tilt[2] = {0, 0};       // radians, render info +0x20 / +0x24 (the mesh tipped over)
    float offset[3] = {0, 0, 0};  // where its mesh is drawn from its place, tiles (z up negative)
    float spin = 0;               // radians a second its yaw turns (the flat wheel, state 30)
    float roll = 0;               // radians a second tilt[1] turns (a wall wheel rolling on its axle, +0x68)
    std::uint8_t art = 0;         // its Objects.kwd additional resource drawn instead of its mesh (1..4), 0 the mesh
    float frame = -1;             // its animation held at this fraction (0 first frame, 1 last), -1 played on
    std::uint64_t playFrom = 0;   // > 0: its animation played once from this tick (a door opening, shutting)
    bool counts = true;           // one of the room's object slots (capacity, 0x4E3ED0)
    bool wall = false;            // placed by the wall pass
};

namespace roomplace {
// The original's random step (0x5558D0): s = s x 0x19660D + 0x3C6EF35F, rotated
// right 13; a tile's seed from its x and y, so a tile always gets the same piece.
inline std::uint32_t next(std::uint32_t mod, std::uint32_t& s) {
    s = s * 0x19660Du + 0x3C6EF35Fu;
    const std::uint32_t r = (s >> 13) | (s << 19);
    return mod ? r % mod : 0;
}
inline std::uint32_t seed(int x, int y) {
    std::uint32_t a = std::uint32_t(y), b = std::uint32_t(x);
    return next(0x2286, a) ^ next(0x16F2, b);
}
constexpr float kAngle = 3.14159265f / 1024.0f;  // the original's 2048 a turn
constexpr int kDx[8] = {0, 1, 1, 1, 0, -1, -1, -1};  // N, NE, E, SE, S, SW, W, NW
constexpr int kDy[8] = {-1, -1, 0, 1, 1, 1, 0, -1};

// The Temple hand (0x4F1240) and Crypt bell (0x4D8CB0): all eight
// neighbouring slabs are interior, i.e. the entire 5x5 is in this room.
inline int ritualTile(const World& w, const Room& r) {
    if (r.tiles.size() < 25) return -1;
    const int room = w.tiles[r.tiles.front()].roomIndex;
    int first = -1;
    for (const int tile : r.tiles) {
        if (first >= 0 && tile >= first) continue;
        const int x = tile % w.width, y = tile / w.width;
        if (!w.inside(x-2, y-2) || !w.inside(x+2, y+2)) continue;
        bool deep = true;
        for (int dy=-2; deep && dy<=2; ++dy)
            for (int dx=-2; dx<=2; ++dx)
                if (w.tile(x+dx, y+dy).roomIndex != room) { deep = false; break; }
        if (deep) first = tile;
    }
    return first;
}
}  // namespace roomplace

// Every piece of room `r` (0x4ED1A0 / 0x4ED440 rebuild it whenever the room
// changes): the per-room functions (coops, corner posts, the prison's door,
// the casino's adjuster, the temple's hand), then the centre pass (Rooms.kwd
// flag 0x20: tiles with all 8 neighbours in the room, 0x454110; a
// chequerboard in the Guard Room, Work Shop and Casino) and the wall pass
// (flag 0x100: in front of every other full wall, facing the room, 0x454230)
// with the pieces' own turns, tilts, heights and offsets. A piece's kind
// comes from the tile's own seed. Object slots: Rooms.kwd 0x39A..0x39F,
// the centre list [0..3] (cut to 3 with wall furniture), the wall list [3..5].
// NATIVE POLICY where untraced: a slab order of rows (y, then x).
inline std::vector<RoomObject> roomObjects(const World& w, const TerrainRules& rules, const data::Definition& def, const Room& r) {
    using namespace roomplace;
    std::vector<RoomObject> out;
    if (r.tiles.empty() || def.raw.size() < 0x3A0) return out;
    const std::uint8_t* raw = def.raw.data();
    const std::uint32_t flags = data::le32(raw + 0x370);
    const std::string& name = def.originalName();  // a mod's room is furnished as the one it was made from
    const std::int32_t room = w.tiles[std::size_t(r.tiles.front())].roomIndex;
    const auto same = [&](int x, int y) { return w.inside(x, y) && w.tile(x, y).roomIndex == room; };
    const auto mask8 = [&](int x, int y) {
        int m = 0;
        for (int i = 0; i < 8; ++i) m |= int(same(x + kDx[i], y + kDy[i])) << i;
        return m;
    };
    std::vector<std::int32_t> tiles(r.tiles);
    std::sort(tiles.begin(), tiles.end());  // rows, then x
    const auto interior = [&](int x, int y) { return mask8(x, y) == 0xFF; };
    // The floor a piece stands on (0x4545C0): ours -1 is the original's 0x1000.
    const float floor = name == "Hatchery" ? -0xE00 / 4096.0f : name == "Temple" ? 0.0f
                      : name == "Graveyard" || name == "Crypt" ? -0xF00 / 4096.0f : name == "Combat Pit" ? -0x400 / 4096.0f : -1.0f;
    const auto add = [&](std::uint16_t id, std::int32_t t, float px, float py, float yaw, bool counts) -> RoomObject& {
        RoomObject o;
        o.object = id;
        o.tile = t;
        o.x = px;
        o.y = py;
        o.z = floor;
        // The original's angles turn our meshes half round from where it draws them (seen on the wall
        // pieces, which face the room so, and the prison door, which so fills its arch) [inferred].
        o.yaw = yaw + 3.14159265f;
        o.counts = counts;
        out.push_back(o);
        return out.back();
    };
    std::uint8_t centre[4] = {}, wall[3] = {};
    int nCentre = 0, nWall = 0;
    for (int k = 0; k < 4 && raw[0x39A + k] != 0; ++k) centre[nCentre++] = raw[0x39A + k];
    if ((flags & 0x100) && nCentre == 4) nCentre = 3;
    for (int k = 3; k < 6 && raw[0x39A + k] != 0; ++k) wall[nWall++] = raw[0x39A + k];

    // Convex corners (neighbour mask within 0xF8 / 0xE3 / 0x8F / 0x3E: the NE, SE, SW, NW corner).
    const auto corner = [&](int x, int y) {
        const int m = mask8(x, y);
        static constexpr int kMasks[4] = {0xF8, 0xE3, 0x8F, 0x3E};
        for (int c = 0; c < 4; ++c)
            if ((m & ~kMasks[c]) == 0) return c;
        return -1;
    };
    static constexpr float kCornerX[4] = {1, 1, -1, -1}, kCornerY[4] = {-1, 1, 1, -1};
    // The first interior tile whose three tiles above are all not interior (0x4E32C0 / 0x4D6ED0): the
    // casino's adjuster stands on it, the prison's door on the bar-ring tile above it.
    std::int32_t firstTop = -1;
    for (const std::int32_t t : tiles) {
        const int x = t % w.width, y = t / w.width;
        if (interior(x, y) && !interior(x - 1, y - 1) && !interior(x, y - 1) && !interior(x + 1, y - 1)) { firstTop = t; break; }
    }
    // The per-room functions.
    if (name == "Hatchery") {  // 0x4DE220: tiles / 6 coops (36 at most), at least sqrt 3 apart
        const std::size_t want = std::min<std::size_t>(r.tiles.size() / 6, 36);
        for (const std::int32_t t : tiles) {
            if (out.size() >= want || raw[0x39A] == 0) break;
            const int x = t % w.width, y = t / w.width;
            if (!interior(x, y)) continue;
            bool clear = true;
            for (const RoomObject& o : out) clear = clear && (o.x - (x + 0.5f)) * (o.x - (x + 0.5f)) + (o.y - (y + 0.5f)) * (o.y - (y + 0.5f)) >= 3.0f;
            if (!clear) continue;
            std::uint32_t s = seed(x, y);
            add(raw[0x39A], t, x + 0.5f, y + 0.5f, float(next(4, s)) * 0x200 * kAngle, true);
        }
    } else if (name == "Guard Room" || name == "Work Shop" || name == "Temple") {  // posts / pillars / candles at the corners
        const std::uint16_t id = name == "Guard Room" ? 70 : name == "Work Shop" ? 80 : 111;
        const float out1 = name == "Temple" ? 0x400 / 4096.0f : 0x82A / 4096.0f / 1.41421356f;
        for (const std::int32_t t : tiles) {
            const int x = t % w.width, y = t / w.width, c = corner(x, y);
            if (c < 0) continue;
            // Pushed 0x82A (candles 0x400) into the corner (angle 0x10C + c x 0x200 only aims the push); not turned.
            RoomObject& o = add(id, t, x + 0.5f + kCornerX[c] * out1, y + 0.5f + kCornerY[c] * out1, 0, false);
            // The Work Shop's pillar is set at z 0 there; on our floor it stands in the corner as a beam,
            // at 0 it is buried [inferred from captures].
            if (name == "Temple") o.z = -1.0f;  // the candles stand at 0x1000, above the sunken floor
        }
    } else if (name == "Prison" && firstTop >= 0) {  // its door and bolt (0x4E32C0), in the ring of bars above
        const std::int32_t door = firstTop - w.width;
        RoomObject& leaf = add(109, door, door % w.width + 0.5f, door / w.width + 0.5f, 0x400 * kAngle, false);
        if (r.doorOpen()) leaf.playFrom = r.doorOpenedAt;  // "dooropen" played (anim 0x2C)
        else if (r.doorClosedAt > 0) { leaf.art = 1; leaf.playFrom = r.doorClosedAt; }  // "doorclose" (0x2D)
        else leaf.frame = 0;  // held shut
        add(116, door, door % w.width + 0.5f, door / w.width + 0.5f, 0x400 * kAngle, false).frame = r.open ? 0.0f : 1.0f;  // "barclose": drawn when shut
    } else if (name == "Casino" && firstTop >= 0) {  // the payout adjuster (0x4D6ED0)
        // Its indicator at its end (0x4D6890): right generous, left rigged (additional resources 1, 2).
        RoomObject& lever = add(95, firstTop, firstTop % w.width + 0.5f, firstTop / w.width + 0.5f, 0x400 * kAngle, false);
        lever.art = r.rigged ? 2 : 1;
        lever.frame = 1;
    }

    // The Temple hand (0x4F1240) and Crypt bell (0x4D8CB0) both need a ring
    // of eight interior tiles. Only the first qualifying slab receives one.
    if (name == "Temple" || name == "Crypt") {
        const bool bell = name == "Crypt";
        const int t = ritualTile(w, r);
        if (t >= 0) {
            const int x = t % w.width, y = t / w.width;
            add(bell ? 142 : 66, t, x + 0.5f, y + 0.5f, bell ? 0 : 0x400 * kAngle, false);
        }
    }

    // The Graveyard's crypts (0x4DD5C0, before the centre pass): tiles / 10 times, a tile free of
    // crypts whose eight neighbours are the room's and free of crypts too (0x4DD9B0, 0x454110),
    // one of those at random - so no two touch - object 75 at its centre, z 0xE00, turned 0x200.
    // NATIVE POLICY: the pick is drawn from the room's own seed (its first tile's, as a piece's
    // kind is), not the world's random stream, so the furniture stays a function of the room; the
    // original draws anew at each rebuild too, so a changed room may move its crypts.
    std::vector<std::int32_t> crypts;
    if (name == "Graveyard") {
        constexpr std::uint16_t kCrypt = 75;  // hard-coded 0x4B in 0x4DD5C0
        const auto hasCrypt = [&](std::int32_t t) { return std::find(crypts.begin(), crypts.end(), t) != crypts.end(); };
        const auto candidate = [&](std::int32_t t) {
            const int x = t % w.width, y = t / w.width;
            if (hasCrypt(t) || !interior(x, y)) return false;
            for (int i = 0; i < 8; ++i)
                if (hasCrypt((y + kDy[i]) * w.width + x + kDx[i])) return false;
            return true;
        };
        std::uint32_t s = seed(tiles.front() % w.width, tiles.front() / w.width);
        for (std::size_t k = 0; k < r.tiles.size() / 10; ++k) {
            std::uint32_t n = 0;
            for (const std::int32_t t : tiles) n += candidate(t);
            if (n == 0) break;
            std::uint32_t pick = next(n, s);
            for (const std::int32_t t : tiles)
                if (candidate(t) && pick-- == 0) {
                    crypts.push_back(t);
                    add(kCrypt, t, t % w.width + 0.5f, t / w.width + 0.5f, 0x200 * kAngle, true).z = -0xE00 / 4096.0f;
                    break;
                }
        }
    }

    // The centre pass.
    if ((flags & 0x20) && nCentre > 0) {
        const bool chequer = name == "Guard Room" || name == "Work Shop" || name == "Casino";
        int phase = 0;  // the first inner tile of the smallest x (0x4EF5E0)
        int bestX = 1 << 30, bestY = 1 << 30;
        for (const std::int32_t t : tiles) {
            const int x = t % w.width, y = t / w.width;
            if (interior(x, y) && (x < bestX || (x == bestX && y < bestY))) { bestX = x; bestY = y; }
        }
        if (bestX < (1 << 30)) phase = (bestX + bestY) & 1;
        for (const std::int32_t t : tiles) {
            const int x = t % w.width, y = t / w.width;
            if (!interior(x, y) || name == "Portal" || name == "Dungeon Heart" || name.find("Bridge") != std::string::npos) continue;
            if (chequer && ((x + y + phase) & 1)) continue;
            if (name == "Casino" && t == firstTop) continue;
            if (std::find(crypts.begin(), crypts.end(), t) != crypts.end()) continue;  // a crypt's tile is taken (0x454110)
            std::uint32_t s = seed(x, y);
            const std::uint8_t id = centre[next(std::uint32_t(nCentre), s)];
            const auto draw = [&](std::uint32_t mod) { std::uint32_t f = seed(x, y); return next(mod, f); };  // each further draw from a fresh seed
            RoomObject& o = add(id, t, x + 0.5f, y + 0.5f, 0, true);
            switch (id) {
            case 8:  // a torture wheel laid flat, turning (0x4F2950, state 30)
                o.tilt[0] = 0x600 * kAngle;
                o.spin = float(((x + y) & 3) + 4) * kAngle * 4.0f * (((x + y) & 1) ? 1.0f : -1.0f);  // a turn, 4 a second; odd x + y: +1 (0x4A1C60)
                break;
            case 0x0E: case 0x2E: o.yaw = float(draw(2048)) * kAngle; break;  // Training Dummy, Work Bench
            case 0x31: case 0x32: case 0x33:  // Skull, Bone, Lavatory: jittered, turned
                o.x += (float(draw(0x800)) - 0x400) / 4096.0f;
                o.y += (float(draw(0x800)) - 0x400) / 4096.0f;
                o.yaw = float(draw(2048)) * kAngle;
                break;
            case 0x1F: case 0x20: case 0x21: case 0x22: {  // tomb stones lean (0x4DD5C0): rand(0xAA) first, then rand(100)
                const std::uint32_t lean = draw(0xAA), tip = draw(100);
                o.tilt[1] = float(0x7A8 + lean) * kAngle;
                o.tilt[0] = float(0x7CE + tip) * kAngle;
                o.offset[1] = -0x555 / 4096.0f;
                break;
            }
            case 0x40:  // a bookcase by its row, one of its 3 looks (additional resources 1..3)
                o.yaw = (y & 1) ? 0.0f : 3.14159265f;  // 0x400 on odd rows, half round as add()
                o.art = std::uint8_t(1 + draw(3));
                break;
            case 0x57:  // a roulette table and its two wheels
                add(0x1E, t, x + 0.5f, y + 0.5f - 2000 / 4096.0f, 0, false);
                add(0x1E, t, x + 0.5f, y + 0.5f + 2000 / 4096.0f, 0, false);
                break;
            default: break;
            }
        }
    }

    // The wall pass: in front of the full wall pieces (every other along a wall, the room's own parity).
    if ((flags & 0x100) && nWall > 0) {
        const auto wallAt = [&](int x, int y) {
            return w.inside(x, y) && rules[w.tile(x, y).terrain].solid && (rules[w.tile(x, y).terrain].flags & 0x10000u);
        };
        int alignX = -1, alignY = -1;
        const auto slot = [&](int x, int y, int d, bool& left, bool& right) {
            if (!wallAt(x + kDx[2 * d], y + kDy[2 * d])) return false;
            const int l = (2 * d + 6) & 7, ld = (2 * d + 7) & 7, rr = (2 * d + 2) & 7, rd = (2 * d + 1) & 7;
            left = same(x + kDx[l], y + kDy[l]) && wallAt(x + kDx[ld], y + kDy[ld]);
            right = same(x + kDx[rr], y + kDy[rr]) && wallAt(x + kDx[rd], y + kDy[rd]);
            return left && right;
        };
        for (const std::int32_t t : tiles)
            for (int d = 0; d < 4; ++d) {
                bool left = false, right = false;
                if (!slot(t % w.width, t / w.width, d, left, right)) continue;
                if (d % 2 == 0 && alignX < 0) alignX = (t % w.width) & 1;
                if (d % 2 == 1 && alignY < 0) alignY = ((t / w.width) & 1) ^ 1;
            }
        for (const std::int32_t t : tiles) {
            const int x = t % w.width, y = t / w.width;
            for (int d = 0; d < 4; ++d) {  // N, E, S, W: the first that qualifies, one piece a tile
                bool left = false, right = false;
                if (!slot(x, y, d, left, right)) continue;
                const bool full = d % 2 == 0 ? alignX >= 0 && (x + alignX) % 2 == 0 : alignY >= 0 && (y + alignY) % 2 == 1;
                if (!full) continue;
                std::uint32_t s = seed(x, y);
                const std::uint8_t id = wall[next(std::uint32_t(nWall), s)];
                const float yaw = float(((d + 2) & 3) * 0x200) * kAngle;  // facing the room
                const float wx = float(kDx[2 * d]), wy = float(kDy[2 * d]);
                const bool wheel = id == 8, coals = id == 0x3E, water = id == 0x3F;
                const float shift = (wheel ? 0x7C0 : coals || water ? 0x480 : 0x700) / 4096.0f;
                RoomObject& o = add(id, t, x + 0.5f + wx * shift, y + 0.5f + wy * shift, yaw, true);
                o.wall = true;
                const float rollRate = float(((x + y) & 3) + 4) * kAngle * 4.0f * (((x + y) & 1) ? 1.0f : -1.0f);
                if (wheel) { o.offset[2] = -0x800 / 4096.0f; o.roll = rollRate; }  // up the wall, rolling
                if (coals || water) {  // and a wheel above them
                    RoomObject& above = add(8, t, x + 0.5f + wx * 0x7C0 / 4096.0f, y + 0.5f + wy * 0x7C0 / 4096.0f, yaw, true);
                    above.offset[2] = -0x800 / 4096.0f;
                    above.wall = true;
                    above.roll = rollRate;
                }
                break;
            }
        }
    }
    return out;
}

// Whether `tile` holds the room's switch: a prison's bolt (116) or a casino's payout adjuster (95).
inline bool roomSwitchAt(const World& w, const TerrainRules& rules, const data::Definition& def, const Room& r, std::int32_t tile) {
    for (const RoomObject& o : roomObjects(w, rules, def, r))
        if ((o.object == 116 || o.object == 95) && o.tile == tile) return true;
    return false;
}

// The pieces as the simulation counts and walks round them.
inline std::vector<Furniture> roomFurniture(const World& w, const TerrainRules& rules, const data::Definition& def, const Room& r) {
    std::vector<Furniture> out;
    for (const RoomObject& o : roomObjects(w, rules, def, r))
        if (o.counts) out.push_back({o.object, o.tile, o.wall});
    return out;
}

// A room's capacity as the triggers read it (CRoom +0x67, 0x4E3ED0), by its behaviour.
inline std::int32_t roomCapacity(const World& w, const TerrainRules& rules, const data::Definition& def, const Room& r, const RoomBehaviour& b) {
    using C = RoomBehaviour::Capacity;
    switch (b.capacity) {
    case C::None: return 0;
    case C::Unbounded: return 0xFFFF;
    case C::Furniture: return std::int32_t(roomFurniture(w, rules, def, r).size());
    case C::FurniturePlusOne: {
        const auto n = std::int32_t(roomFurniture(w, rules, def, r).size());
        return n ? n + 1 : 0;
    }
    case C::Tiles: break;
    }
    return std::int32_t(r.tiles.size());
}

}  // namespace dk2::game
