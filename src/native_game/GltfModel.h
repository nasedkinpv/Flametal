#pragma once
// A mod's creature model as glTF 2.0 (.glb): a skinned mesh, its skeleton and its clips.
//
// Two ways to draw it, the same picture:
// - skinned by the host (FrameProtocol.h DK2M_COMMAND_SKIN_REGISTER): the mesh is sent once in its
//   bind pose with each vertex's joints and weights, and a creature a frame is its bone matrices
//   (pose() a clip at a time, blend() between two moves, palette()) - a few dozen rows, whatever
//   the clips' length; the normals turn with the bones;
// - baked (bake()): a clip posed here at so many frames a second and kept as the engine's own posed
//   models are (a clip's points a frame) - for a host that does not skin. It costs memory by the
//   clip's length and has one normal a vertex, the clip's first frame's.
// skin() poses vertices here from a palette: the shadows' outlines, picking, and bake() itself.
//
// Read: one binary file (.glb) with its buffer and pictures inside; triangle meshes on any nodes, with
// or without a skin (up to four joints a vertex), POSITION, NORMAL, TEXCOORD_0, TANGENT (made from the
// UVs when the file has none); animations of node translation, rotation and scale (LINEAR and STEP;
// CUBICSPLINE by its keys, as LINEAR); a material's base colour picture (PNG) and colour
// (baseColorFactor), alphaMode (BLEND, MASK), its normal map (normalTexture, its scale), its
// metallicRoughnessTexture and factors and its occlusionTexture (strength) - all PNG, on TEXCOORD_0; an occlusion a
// vertex (the application's attribute _OCCLUSION, 0..1) for a model whose UVs overlap.
// Not read: morph targets, sparse accessors, cameras, lights, extensions, a second UV set, vertex
// colours, emission.
// Its axes: +y up, facing +z, one unit a tile (glTF's own; `scale_percent` sizes it).
// Limits: 65535 vertices a model in all; 256 joints (a skin's joints, and each node that carries an
// unskinned mesh).
#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace native_game {

struct GltfModel {
    struct Vertex {  // as the file has it: the bind pose, glTF's axes
        float position[3];
        float normal[3];
        float uv[2];
        std::uint8_t joints[4];  // into the model's palette
        float weights[4];        // their sum 1
        float tangent[4];        // towards +u, at right angles to the normal; w: the bitangent's side (glTF's TANGENT)
        float occlusion;         // how open it is, 0..1 (the attribute _OCCLUSION: tools/models/bake_ao.py --vertex); 1 without
    };
    struct Surface {  // a primitive: its run of the vertices and of the indices (from its first vertex), its material
        std::uint32_t firstVertex = 0, vertexCount = 0, firstIndex = 0, indexCount = 0;
        int image = -1;  // into `images`, -1: none (white)
        std::uint32_t colour = 0xFFFFFFFFu;  // the material's baseColorFactor, 0xAARRGGBB: what the picture is multiplied by
        bool blend = false, cutout = false, doubleSided = false;
        // Its surface maps (into `images`, -1: none): the normal map, metallicRoughness (green roughness,
        // blue metal) and occlusion (red) - glTF's own, perhaps one picture for the last two.
        int normalImage = -1, metalRoughImage = -1, occlusionImage = -1;
        float normalScale = 1, occlusion = 1, roughness = 1, metallic = 1;
        bool maps() const { return normalImage >= 0 || metalRoughImage >= 0 || occlusionImage >= 0; }
    };
    struct Clip { std::string name; float seconds = 0; };
    struct Image { std::string name; unsigned width = 0, height = 0; std::vector<std::uint8_t> bgra; };
    std::vector<Vertex> vertices;
    std::vector<std::uint16_t> indices;
    std::vector<Surface> surfaces;
    std::vector<Clip> clips;  // every animation; a model with none: one clip, "rest"
    std::vector<Image> images;
    std::size_t joints = 0;                        // the palette's size
    std::vector<std::array<float, 6>> jointBox;    // a joint's vertices' box in the bind pose (lo, hi; lo > hi: it moves none)

    // A pose: every node's place in its holder.
    struct NodePose { float t[3] = {0, 0, 0}, r[4] = {0, 0, 0, 1}, s[3] = {1, 1, 1}; };
    using Pose = std::vector<NodePose>;
    // The clip's pose at `seconds` into it (wrapped round when `loop`, else held at its end).
    void pose(std::size_t clip, double seconds, bool loop, Pose& out) const;
    // `into` moved `weight` of the way to `other` (0: as it is, 1: the other).
    static void blend(Pose& into, const Pose& other, float weight);
    // The pose's bone matrices: joints x 12 floats, row-major 3x4, taking a bind-pose vertex (glTF's
    // axes) to the model's space as the game has it (up is -z, forward +y).
    void palette(const Pose& pose, std::vector<float>& rows) const;
    // Vertices [first, first + count) through a palette: x, y, z each into `xyz`; their normals into
    // `normals` when given (unit length).
    void skin(const float* rows, std::uint32_t first, std::uint32_t count, float* xyz, float* normals = nullptr) const;
    // The box a palette's model lies in (the joints' boxes through their matrices: a little wide of the vertices).
    void bounds(const float* rows, float lo[3], float hi[3]) const;

    struct Baked {
        std::uint32_t frames = 0;
        std::vector<float> points;                 // frames x vertices x 3
        std::vector<std::array<float, 6>> boxes;   // a frame's box: lo, hi
        std::vector<float> normals;                // vertices x 3, the first frame's
    };
    void bake(std::size_t clip, float framesASecond, Baked& out) const;

    // --- as read (the functions above work from these) ---
    struct Node {
        int parent = -1;
        NodePose rest;
        bool fixed = false;  // given as a matrix: not animated by parts
        std::array<float, 16> matrix{};
    };
    struct Channel { int node = -1, path = 0, width = 3; bool step = false; std::vector<float> times, values; };  // path: 0 translation, 1 rotation, 2 scale
    struct Joint { int node = -1; std::array<float, 16> inverseBind{}; };
    std::vector<Node> nodes;
    std::vector<Joint> palettes;                    // the palette's joints
    std::vector<std::vector<Channel>> channels;     // a clip's
};

// False with `error` set when the file is not a model this reads.
bool loadGltf(const std::vector<std::uint8_t>& glb, GltfModel& out, std::string& error);

}  // namespace native_game
