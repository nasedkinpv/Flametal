#pragma once

// Cycle 2555: click-to-select ONE cell in the continuous retained room.
//
// This is frontend UI selection feedback, NOT the game's own mark/dig: the only
// world mutation it drives is the existing single canonical
// scene.applyPlayerTerrainTaskCommand (GameAction kinds 40/41); the 91 flat
// meshes on the wire floor stay exactly as the capture built them.
//
// Two pieces of pure, allocation-free math live here:
//   pickCell()    - normalized host cursor -> world cell through the CURRENT
//                   composed view_proj, by the 2x2 plane solve on the wire floor
//                   (the same solve the 2554 probe validated round-trip).
//   outlineTail() - one transient DK2M_COMMAND_DRAW_MESH_INLINE command
//                   (4 thin quad bands = the selected cell's outline) that the
//                   producer appends AFTER the retained inline payload of the
//                   packet it already publishes. No second geometry cache, no
//                   registry, no new long-lived buffer: the caller builds it on
//                   the stack and the publisher memcpy's it verbatim.
//
// The wire floor is z = -1.0 with one world unit per cell (measured on the
// accepted 2553 packet: 91 flat meshes, all at z = -1.0, corners in
// x 20..26 / y 28..33). Canonical fixed12 coordinates stay where the capture
// put them - the wire vertices are already floats, so no 4096 scaling is applied
// in GPU space.

#include "dk2_render/FrameProtocol.h"

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace native_interactive_selection {

inline constexpr float kFloorZ = -1.0f;          // wire plane of the 91 flat quads
inline constexpr float kCellSize = 1.0f;         // one world unit per cell
inline constexpr std::uint16_t kMaxCell = 60u;   // same 0..60 profile as the feed
inline constexpr float kOutlineRise = 0.02f;     // lifts the bands off the floor
inline constexpr float kOutlineBand = 0.06f;     // band thickness in world units
inline constexpr std::uint32_t kOutlineVertices = 16u;  // 4 bands * 4 corners
inline constexpr std::uint32_t kOutlineIndices = 24u;   // 4 bands * 2 triangles
inline constexpr std::uint32_t kOutlineCommands = 1u;   // one inline draw
inline constexpr std::uint32_t kButtonLeftBit = 1u << 0;
inline constexpr std::uint32_t kButtonRightBit = 1u << 1;
inline constexpr std::uint32_t kTaskKindMark = 40u;
inline constexpr std::uint32_t kTaskKindUnmark = 41u;

inline constexpr std::size_t outlineTailBytes() noexcept {
    // Indices are 2-byte packed and 24 * 2 = 48 is already 4-byte aligned.
    return sizeof(DK2MDrawMeshInlineCommand) +
           static_cast<std::size_t>(kOutlineVertices) * sizeof(DK2MMeshVertex) +
           static_cast<std::size_t>(kOutlineIndices) * sizeof(std::uint16_t);
}

static_assert(sizeof(DK2MDrawMeshInlineCommand) == 92u, "wire inline draw header");
static_assert(sizeof(DK2MMeshVertex) == 36u, "wire mesh vertex");
static_assert(outlineTailBytes() == 716u, "outline tail = header + 16 verts + 24 indices");

// Plain-old selection state, stack/POD only: which host/session the button
// edges were last measured against, the last button bitmap (so a HELD button
// fires once, not every tick), and the selected cell when there is one.
struct SelectionState {
    std::uint32_t host = 0u;
    std::uint32_t session = 0u;
    std::uint32_t lastButtons = 0u;
    std::uint32_t selected = 0u;   // 0 = nothing selected, 1 = x/y below is live
    std::uint16_t x = 0u;
    std::uint16_t y = 0u;
};

// Host / consumer-session change: restart edge detection from the CURRENT
// button bitmap, keep the visible selection (the cell stays selected across a
// host re-attach; only edges create commands).
inline void rebaseline(const std::uint32_t host, const std::uint32_t session,
                       const std::uint32_t buttons, SelectionState& state) noexcept {
    state.host = host;
    state.session = session;
    state.lastButtons = buttons;
}

// Normalized top-down cursor (DK2Metal publishes cursor_x/cursor_y in 0..1 with
// y measured from the top) -> clip-space NDC, then the 2x2 solve of the CURRENT
// composed view_proj against z = kFloorZ:
//   clip = M * (x, y, zf, 1), NDC = (clip.x / w, clip.y / w)
//   (vp[0] - nx*vp[3]) * x + (vp[4] - nx*vp[7]) * y =
//        nx * (vp[11]*zf + vp[15]) - (vp[8]*zf + vp[12])
// and the matching row for ny. Rejections: non-finite cursor/matrix, a singular
// 2x2, a solved point behind the camera (w <= 0), a non-finite result, and a
// cell outside the 0..60 profile.
// Normalized host cursor -> continuous world point on the horizontal plane
// z = planeZ (wire units, up is -z). False when the ray misses it in front of
// the camera.
inline bool pickPlane(const DK2MCameraSetCommand& cam, const float cursorX,
                      const float cursorY, const double planeZ, double& worldXOut,
                      double& worldYOut) noexcept {
    if (!std::isfinite(cursorX) || !std::isfinite(cursorY) ||
        cursorX < 0.0f || cursorX > 1.0f || cursorY < 0.0f || cursorY > 1.0f)
        return false;
    const float nx = 2.0f * cursorX - 1.0f;
    const float ny = 1.0f - 2.0f * cursorY;
    const float* m = cam.view_proj;
    for (int i = 0; i < 16; ++i) {
        if (!std::isfinite(m[i])) return false;
    }

    const double a = static_cast<double>(m[0]) - nx * static_cast<double>(m[3]);
    const double b = static_cast<double>(m[4]) - nx * static_cast<double>(m[7]);
    const double c = static_cast<double>(m[1]) - ny * static_cast<double>(m[3]);
    const double d = static_cast<double>(m[5]) - ny * static_cast<double>(m[7]);
    const double zf = planeZ;
    const double rx = nx * (static_cast<double>(m[11]) * zf + static_cast<double>(m[15])) -
                      (static_cast<double>(m[8]) * zf + static_cast<double>(m[12]));
    const double ry = ny * (static_cast<double>(m[11]) * zf + static_cast<double>(m[15])) -
                      (static_cast<double>(m[9]) * zf + static_cast<double>(m[13]));
    const double det = a * d - b * c;
    if (!std::isfinite(det) || std::fabs(det) < 1e-6) return false; // singular-ish

    const double worldX = (rx * d - b * ry) / det;
    const double worldY = (a * ry - rx * c) / det;
    if (!std::isfinite(worldX) || !std::isfinite(worldY)) return false;

    // The solved point's clip w: positive means it is in front of the camera
    // (the 2554 probe's OUT cells are exactly the negative-w ones).
    const double w = static_cast<double>(m[3]) * worldX +
                     static_cast<double>(m[7]) * worldY +
                     static_cast<double>(m[11]) * zf + static_cast<double>(m[15]);
    if (!std::isfinite(w) || w <= 0.0) return false;
    worldXOut = worldX;
    worldYOut = worldY;
    return true;
}

// The wire floor plane (z = kFloorZ).
inline bool pickFloor(const DK2MCameraSetCommand& cam, const float cursorX,
                      const float cursorY, double& worldXOut,
                      double& worldYOut) noexcept {
    return pickPlane(cam, cursorX, cursorY, static_cast<double>(kFloorZ), worldXOut, worldYOut);
}

inline bool pickCell(const DK2MCameraSetCommand& cam, const float cursorX,
                     const float cursorY, std::uint16_t& outX,
                     std::uint16_t& outY) noexcept {
    double worldX = 0.0, worldY = 0.0;
    if (!pickFloor(cam, cursorX, cursorY, worldX, worldY)) return false;
    const double cellSize = static_cast<double>(kCellSize);
    const double fx = std::floor(worldX / cellSize);
    const double fy = std::floor(worldY / cellSize);
    if (!std::isfinite(fx) || !std::isfinite(fy)) return false;
    if (fx < 0.0 || fy < 0.0 || fx > static_cast<double>(kMaxCell) ||
        fy > static_cast<double>(kMaxCell)) {
        return false;
    }
    outX = static_cast<std::uint16_t>(fx);
    outY = static_cast<std::uint16_t>(fy);
    return true;
}

// Build the transient selected-cell outline: ONE unlit, depth-off inline draw
// (flags 0, texture 0, optional ARGB tint — default 0xFFFFFFFF neutral white —
// over white per-vertex colour) of 4 thin quad
// bands tracing the cell's square at z = kFloorZ + kOutlineRise. Band corners
// run (minX,minY) -> (maxX,minY) -> (maxX,maxY) -> (minX,maxY), which projects
// CLOCKWISE through this camera - the host draws flag-0 inline meshes with
// MTLCullModeBack + MTLWindingClockwise. Writes exactly outlineTailBytes() into
// dst; a tail is a self-contained command, so the publisher only appends it.
inline bool outlineTail(std::uint8_t* dst, const std::size_t capacity,
                        const std::uint16_t cellX, const std::uint16_t cellY,
                        const std::uint32_t tint = 0xFFFFFFFFu) noexcept {
    constexpr std::size_t kNeeded = outlineTailBytes();
    if (dst == nullptr || capacity < kNeeded) return false;

    DK2MDrawMeshInlineCommand cmd{};
    cmd.header.type = static_cast<std::uint16_t>(DK2M_COMMAND_DRAW_MESH_INLINE);
    cmd.header.reserved = 0u;
    cmd.header.size = static_cast<std::uint32_t>(kNeeded);
    cmd.texture_id = 0u;
    cmd.flags = 0u;            // unlit, depth off: the tail rides on top of the capture
    cmd.tint = tint;             // neutral white UI contour by default
    cmd.vertex_count = kOutlineVertices;
    cmd.index_count = kOutlineIndices;
    cmd.ambient_r = 0.0f;
    cmd.ambient_g = 0.0f;
    cmd.ambient_b = 0.0f;
    cmd.light_count = 0u;
    std::memset(cmd.light_indices, 0, sizeof cmd.light_indices);

    const float x0 = static_cast<float>(cellX) * kCellSize;
    const float y0 = static_cast<float>(cellY) * kCellSize;
    const float x1 = x0 + kCellSize;
    const float y1 = y0 + kCellSize;
    const float z = kFloorZ + kOutlineRise;
    const float w = kOutlineBand;
    // minX,minY -> maxX,minY -> maxX,maxY -> minX,maxY per band (clockwise on screen).
    const float corners[kOutlineVertices][2] = {
        {x0, y0},        {x1, y0},        {x1, y0 + w},    {x0, y0 + w},        // south
        {x0, y1 - w},    {x1, y1 - w},    {x1, y1},        {x0, y1},            // north
        {x0, y0 + w},    {x0 + w, y0 + w},{x0 + w, y1 - w},{x0, y1 - w},        // west
        {x1 - w, y0 + w},{x1, y0 + w},    {x1, y1 - w},    {x1 - w, y1 - w},    // east
    };
    const float uvs[4][2] = {{0.0f, 0.0f}, {1.0f, 0.0f}, {1.0f, 1.0f}, {0.0f, 1.0f}};

    DK2MMeshVertex verts[kOutlineVertices];
    for (std::uint32_t i = 0u; i < kOutlineVertices; ++i) {
        DK2MMeshVertex& v = verts[i];
        v.px = corners[i][0];
        v.py = corners[i][1];
        v.pz = z;
        v.nx = 0.0f;
        v.ny = 0.0f;
        v.nz = 1.0f;
        v.u = uvs[i & 3u][0];
        v.v = uvs[i & 3u][1];
        v.base_color = 0xFFFFFFFFu;  // ARGB white, unlit
    }
    std::uint16_t indices[kOutlineIndices];
    for (std::uint32_t band = 0u; band < 4u; ++band) {
        const std::uint16_t base = static_cast<std::uint16_t>(band * 4u);
        std::uint16_t* out = &indices[band * 6u];
        out[0] = base;
        out[1] = static_cast<std::uint16_t>(base + 1u);
        out[2] = static_cast<std::uint16_t>(base + 2u);
        out[3] = base;
        out[4] = static_cast<std::uint16_t>(base + 2u);
        out[5] = static_cast<std::uint16_t>(base + 3u);
    }

    std::memcpy(dst, &cmd, sizeof cmd);
    std::memcpy(dst + sizeof cmd, verts, sizeof verts);
    std::memcpy(dst + sizeof cmd + sizeof verts, indices, sizeof indices);
    return true;
}

} // namespace native_interactive_selection
