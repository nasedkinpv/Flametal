#pragma once
// How rooms look: the mesh pieces, furniture and torch lights of every room in
// a World, as the original builds them from Rooms.kwd (construction type and
// "complete" resource name + piece number, e.g. LAIR0..LAIR9 in Meshes.WAD).
//
// Construction rules follow the original executable: normal rooms and
// bridges 0x444970/0x443910 (quarter tables, whole piece 9 per room type),
// double quad (prison, temple, pit) 0x443F20, 3x3, the heart 5x5 table and
// centre objects 0x4DB737, hero gates (final, 2x2). From OpenKeeper: pillars
// on convex corners, floor furniture on inner tiles. Wall torches (corridor
// "Torch1" with DEFAULT_TORCH_LIGHT_*, or the room's) follow 0x439BC0.
// Terrain and room walls: 0x43E860 terrain plan, 0x443610/0x444F10 room walls:
// tops, wall faces, Claimed Floor/Top quarters per owner, liquid beds, room
// walls <name>4..8, hero walls.
// Not yet: texture variation frames, fog of war, wall furniture, prison/pit
// centre piece 14, hero gate 3x1 (direction unknown) and front end, destroyed
// sets, liquid surfaces under bridges (the backdrop draws liquids).
//
// Output is presentation only: the game never reads it.
#include "dk2_data/Definitions.h"
#include "dk2_game/Rules.h"
#include "dk2_game/Systems.h"
#include "dk2_game/World.h"
#include "dk2_render/NativeLighting.h"

#include <string>
#include <vector>

namespace native_game {

struct MeshPiece {
    std::string mesh;      // Meshes.WAD member without .kmf (empty: an object, see object)
    std::uint16_t object = 0;  // Objects.kwd id drawn with its own (maybe animated) mesh
    float x = 0, y = 0;    // world units, tile (x, y) spans [x, x+1)
    float z = 0;           // added to the mesh's own z (floor pieces carry their height)
    float yaw = 0;         // radians about +z, turning +x toward +y
    float tilt[2] = {0, 0};      // radians, the object tipped over before it is turned (dk2::game::RoomObject)
    float offset[3] = {0, 0, 0};  // its mesh drawn this far from (x, y, z), tiles
    float spin = 0;              // radians a second added to yaw (the torture chamber's flat wheel)
    float roll = 0;              // radians a second added to tilt[1] (a wall wheel on its axle)
    std::uint8_t art = 0;        // the object's additional resource drawn instead of its mesh (a bookcase's look)
    float frame = -1;            // its animation held at this fraction, -1 played on
    std::uint64_t playFrom = 0;  // > 0: played once from this world tick
    // A wall torch's holder: it casts no traced shadow (DK2M_DRAW_MESH_NO_CAST). Its light stands at its foot
    // and its cup reaches 0.3 of a tile above that, past the 0.15 a shadow's ray stops short of a light
    // (lightSkip) - so the cup's rim lay on the ceiling over every torch as a dark triangle. NATIVE POLICY.
    bool fixture = false;
    bool operator==(const MeshPiece& o) const {
        return mesh == o.mesh && object == o.object && x == o.x && y == o.y && z == o.z && yaw == o.yaw && tilt[0] == o.tilt[0] &&
               tilt[1] == o.tilt[1] && offset[0] == o.offset[0] && offset[1] == o.offset[1] && offset[2] == o.offset[2] && spin == o.spin && roll == o.roll && art == o.art && frame == o.frame && playFrom == o.playFrom && fixture == o.fixture;
    }
};

// A torch flame: the animated additive sprite "ktorch0..19" (createMeshes
// 0x43CC30): 0.25 x 0.25 tiles, 0.293 tiles above the torch and 0.125 tiles
// out from the wall, all flames on one animation phase.
struct Flame { float x = 0, y = 0, z = 0; };

struct RoomGeometry {
    std::vector<MeshPiece> pieces;
    // lights[i] flickers when flicker[i] (wall torches: light flag 0x4000).
    std::vector<std::uint8_t> flicker;
    std::vector<Flame> flames;
    std::vector<dk2::render::PointLight> lights;
    std::vector<std::uint8_t> cells;  // 1 where these pieces draw the tile (the plain backdrop skips it)
};

// Pure function of the world's tiles and rooms; call again when they change.
// `balance`: the rooms' behaviour (furniture spacing) as the game has it, mods included.
void buildRoomGeometry(const dk2::game::World& world, const dk2::data::GameDefinitions& defs,
                       const dk2::game::TerrainRules& rules, const dk2::game::Balance& balance, RoomGeometry& out);

// The bed pieces under the level's liquids alone, as buildRoomGeometry puts
// them there (for the liquids' shore, LiquidShore.h).
void buildLiquidBeds(const dk2::game::World& world, const dk2::data::GameDefinitions& defs,
                     const dk2::game::TerrainRules& rules, const dk2::game::Balance& balance, std::vector<MeshPiece>& out);

}  // namespace native_game
