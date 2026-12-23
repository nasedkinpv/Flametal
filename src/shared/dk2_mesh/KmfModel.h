#pragma once
// A static KMF mesh (KMSH 17, kind 1: room pieces, objects, terrain) as a whole, read and written.
// The writer is ours: no other open tool writes KMF. Its layout is the one StaticKmfParser.h reads -
// KMSH { HEAD, MATL { MAT2... }, MESH { HEAD, CTRL, SPRS { SPHD... SPRS... }, GEOM } } - and
// it is checked by writing every static mesh of the game back byte for byte (tools/kmf/kmf_tool
// roundtrip). Mods make pieces with it (kmf_tool from-obj), from a Blender OBJ.
#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace dk2::native_mesh {

struct KmfMaterial {
    std::string name;
    std::vector<std::string> textures;  // EngineTextures names (a mod's textures/ can add one); an animated one's frames follow the first
    std::uint32_t flags = 0;            // the record's flag word (KmfMaterial2048.h rawFlags)
    std::array<std::uint32_t, 2> floatWords{};  // two binary32 words kept as they are
    std::string environment;            // an environment map's name, or empty
};

struct KmfVertex {  // a surface's vertex: a geometry point, its UV and normal
    std::uint16_t point = 0;
    std::uint16_t u = 0, v = 0;   // UV x 32768 (wraps over 2.0)
    std::array<float, 3> normal{};
};

struct KmfSurface {
    std::uint32_t material = 0;          // ordinal into the materials
    std::uint32_t factorWord = 0;        // the SPHD's last word, kept as it is
    std::vector<KmfVertex> vertices;     // at most 256 (indices are bytes)
    std::array<std::vector<std::uint8_t>, 16> lods;  // triangles as vertex index triples, per level of detail (0 nearest)
};

struct KmfStaticModel {
    std::uint32_t headWord = 1;          // the root HEAD's second word
    std::string name;                    // the MESH HEAD's name
    std::vector<KmfMaterial> materials;  // 1..16
    std::array<float, 3> position{};
    float scale = 1.0f;
    std::vector<std::array<std::uint32_t, 2>> controls;  // CTRL pairs, kept as they are
    std::vector<KmfSurface> surfaces;
    std::vector<std::array<float, 3>> points;  // GEOM: shared positions
};

// False with `error` when the bytes are not a static KMF this module can hold.
bool readStaticKmf(const std::uint8_t* data, std::size_t size, KmfStaticModel& out, std::string& error);
// False with `error` when the model breaks the format's limits (vertices, materials, indices).
bool writeStaticKmf(const KmfStaticModel& model, std::vector<std::uint8_t>& out, std::string& error);

// An animated KMF (KMSH 17, kind 2: creatures' and objects' moves): no skeleton, every geometry point
// has its own keyframed path. Established from AnimatedKmfFrame.cpp (the frame decoder) and all 1145
// animated meshes of Meshes.WAD, which write back byte for byte (kmf_tool roundtrip):
//   KMSH { HEAD { 2, headWord }, MATL { count, MAT2... } (as static),
//          ANIM { HEAD { name\0, surfaces, frames, points, keys, loopWord, position x y z, scale, extent, 16 },
//                 [CTRL { count, pairs }]  (optional; kept as it is),
//                 SPRS { SPHD... (as static), SPRS... { material, POLY { the 16 levels' index bytes },
//                                                      VERT { u16 u, u16 v, normal x y z, u16 point }... },
//                        ITAB, GEOM, VGEO } } }
//   GEOM: `keys` 5-byte records, a 10:10:10 position word (the top two bits 0) and the key's frame
//   within its block. A coordinate is (field - 512) / 511 x extent; the extent is the clip's largest
//   coordinate (the fields reach +-511 in 1112 files, 510/509 in the rest).
//   Frames are cut into blocks of 128: (frames - 1) / 128 + 1 of them. For each block, then each point,
//   GEOM holds a run of keys at strictly rising frames, the first at 0, the last at the block's end
//   (128, or the clip's last frame in the final block); a block's last key repeats the next one's first.
//   ITAB holds per block per point (u32, block-major) where its run starts; VGEO per point per frame
//   (point-major) a byte: which key of the run the frame starts from. A frame is drawn between that key
//   and the next, linearly by frame - the key's frame; the last stored frame names its own key and is
//   only ever reached, not played (the decoder takes frame < frames - 1; CreatureModels plays frames - 1).
//   Normals and UVs do not animate. Frames per second are not in the mesh: Creatures.kwd's art
//   resource sets them, so a clip of more frames plays longer.
//   loopWord: 1 in 209 files, each of which ends on its first frame (walks, runs, flights); 0 in the
//   rest, 152 of which also end on their first frame. OpenKeeper names it a frame factor function
//   (0 CLAMP, 1 WRAP); the original engine's use of it is not verified, so it is kept as it is.
// The game's own keys come from an exporter we do not have; ours (animatedKmfFromPositions) are a
// greedy cut with the same invariant, and every one of its outputs decodes through AnimatedKmfFrame.
struct KmfAnimKey {  // a GEOM record: one point's position at one key frame
    std::uint32_t packed = 0;  // x in bits 20..29, y 10..19, z 0..9; each (field - 512) / 511 * extent
    std::uint8_t frame = 0;    // the key's frame within its 128-frame block (0..128)
};

struct KmfAnimatedModel {
    std::uint32_t headWord = 1;          // the root HEAD's second word
    std::vector<KmfMaterial> materials;  // 1..16
    std::string name;                    // the ANIM HEAD's name
    std::uint32_t frames = 0;            // stored frames (>= 2); the game plays frames 0..frames-2
    std::uint32_t points = 0;            // geometry points
    std::uint32_t loopWord = 0;          // the ANIM HEAD's fifth word: 0 or 1, see the format below
    std::array<float, 3> position{};
    float scale = 1.0f;
    float extent = 1.0f;                 // the quantisation's half range (see KmfAnimKey)
    bool hasControls = false;            // CTRL is optional in an animated mesh
    std::vector<std::array<std::uint32_t, 2>> controls;
    std::vector<KmfSurface> surfaces;    // their vertices' points index the geometry points
    std::vector<std::uint32_t> blockKeys;   // ITAB: per 128-frame block ((frames - 1) / 128 + 1 of them), per point, its first key
    std::vector<KmfAnimKey> keys;           // GEOM
    std::vector<std::uint8_t> frameKeys;    // VGEO: per point, per frame, the key (from the block's first) that starts it
};

using KmfFramePositions = std::vector<std::vector<std::array<float, 3>>>;  // [frame][point]

// False with `error` when the bytes are not an animated KMF (kind 2) this module can hold.
bool readAnimatedKmf(const std::uint8_t* data, std::size_t size, KmfAnimatedModel& out, std::string& error);
// False with `error` when the model breaks the format's limits or its tables do not agree.
bool writeAnimatedKmf(const KmfAnimatedModel& model, std::vector<std::uint8_t>& out, std::string& error);
// Every point's decoded position at every stored frame (frames x points), as the game evaluates them.
bool animatedKmfPositions(const KmfAnimatedModel& model, KmfFramePositions& out, std::string& error);
// `base` with a new animation: its materials, surfaces, UVs and normals, `positions` (>= 2 frames,
// each with the base's points) quantised into fresh tables. Keys where a point moves on a straight
// line are dropped (within half a quantisation step), as the game's own files do.
bool animatedKmfFromPositions(const KmfAnimatedModel& base, const KmfFramePositions& positions, KmfAnimatedModel& out,
                              std::string& error);

}  // namespace dk2::native_mesh
