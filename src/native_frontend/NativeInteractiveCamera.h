#pragma once

// Cycle 2558: the CONTINUOUS --interactive camera controller.
//
// The bounded --live-preview path keeps its own native_live_preview::stepCamera
// (+1 per 60Hz tick, pan clamped to the demo's +/-300). This header is a
// separate, time-based policy for the continuous session only: the same
// screen-plane model, integrated against real elapsed time.
//
//   * WASD/arrows move at ~half a viewport WIDTH per second (one pan unit is
//     1/600 of a clip-space half-width, exactly as the existing composition
//     interprets it), diagonals normalised so they are not faster.
//   * pan is a finite double with NO +/-300 demo stop; the compose step is what
//     has to stay float-representable, so a non-finite / out-of-float-range
//     result rejects the step transactionally instead of wrapping.
//   * zoom is MULTIPLICATIVE (a positive scale factor on rows X/Y of the base
//     view_proj, the same lever the old additive zoom pulled), driven by the
//     wheel and by continuous +/- integration, clamped to positive finite
//     [kZoomMinScale, kZoomMaxScale].
//   * R resets pan/zoom to the fitted base.
//
// Liveness bookkeeping (host/session rebaseline, 2 s heartbeat staleness,
// inactive-means-no-motion, suppress-the-first-tick) mirrors stepCamera so the
// caller's existing predicates (state.based, state.heartbeatAtMs) and the
// input ACK accounting keep working unchanged. Z/W rows, the six depth scalars,
// pad/cull and the header stay byte-exact; pan/zoom touches ONLY the camera
// payload, the world and the captured poses stay as built.
//
// This is still an honest screen-plane camera policy, not a reconstruction of
// the original DK2 camera rig or its collision behaviour.

#include "NativeLivePreview.h" // detail::baseValid + the DK2M protocol types

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>

namespace native_interactive_camera {

// One pan unit == 1/600 of a clip-space half-width (the divisor the existing
// composition uses). 600 units == 1.0 NDC == half the viewport width, so this
// rate is "half a viewport per second" on the nose.
inline constexpr double kPanUnitsPerNdc = 600.0;
inline constexpr double kPanUnitsPerSecond = 600.0;
// Bounded catch-up: a stalled tick may integrate at most this much motion.
inline constexpr std::uint64_t kMaxStepMs = 100ull;
inline constexpr std::uint64_t kHeartbeatStaleMs = 2000ull;
// Multiplicative zoom window. Positive and finite by construction.
inline constexpr double kZoomMinScale = 0.125;  // 1/8
inline constexpr double kZoomMaxScale = 8.0;
// Wheel: one unit of the host's accumulated wheel_y is ~1/24 of a percent,
// i.e. the same feel the old additive zoom/2400 had, now multiplicative.
inline constexpr double kWheelUnitsPerZoomFactor = 2400.0;
// +/- keys: a factor of 1.6 per second of holding.
inline constexpr double kZoomKeyFactorsPerSecond = 1.6;

// DIK scancodes (the same set the bounded preview reads).
inline constexpr std::uint8_t kKeyA = 0x1eu, kKeyD = 0x20u;
inline constexpr std::uint8_t kKeyW = 0x11u, kKeyS = 0x1fu;
inline constexpr std::uint8_t kKeyLeft = 0xcbu, kKeyRight = 0xcdu;
inline constexpr std::uint8_t kKeyUp = 0xc8u, kKeyDown = 0xd0u;
inline constexpr std::uint8_t kKeyMinus = 0x0cu;   // '-'
inline constexpr std::uint8_t kKeyPlus = 0x0du;    // '+' / '=' key
inline constexpr std::uint8_t kKeyReset = 0x13u;   // 'R'

// Time-integrated camera state. `.based` / `.heartbeatAtMs` keep the exact
// meaning stepCamera gave them, so the caller's click gate and host-liveness
// check are unchanged. pan is a double in pan units, zoom a positive factor.
struct InteractiveCameraState {
    double panX = 0.0;
    double panY = 0.0;
    double zoomScale = 1.0;
    std::uint32_t host = 0u;
    std::uint32_t session = 0u;
    std::uint32_t wheel = 0u;
    std::uint32_t heartbeat = 0u;
    std::uint64_t heartbeatAtMs = 0u;
    std::uint64_t lastMs = 0u;
    bool based = false;
    bool resetDown = false;  // rising-edge detector for R
};

namespace detail {

// Little-endian, alignment-safe readers over the capture's OWNED byte buffer.
inline std::uint16_t rdU16(const std::uint8_t* at) noexcept {
    std::uint16_t v = 0u;
    std::memcpy(&v, at, sizeof v);
    return v;
}
inline std::uint32_t rdU32(const std::uint8_t* at) noexcept {
    std::uint32_t v = 0u;
    std::memcpy(&v, at, sizeof v);
    return v;
}

inline bool heldKey(const DK2MInputState& s, const std::uint8_t scanCode) noexcept {
    return (s.keys[scanCode >> 3u] &
            static_cast<std::uint8_t>(1u << (scanCode & 7u))) != 0u;
}

inline bool stateValid(const InteractiveCameraState& st) noexcept {
    return std::isfinite(st.panX) && std::isfinite(st.panY) &&
           std::isfinite(st.zoomScale) && st.zoomScale > 0.0;
}

// Wrap-aware delta between two accumulated uint32 wheel counters: defined
// uint32 subtraction, then sign-extension past the half-range (the exact
// convention stepCamera uses, so the host's wheel_y needs no translation).
inline double wheelDelta(const std::uint32_t next, const std::uint32_t prev) noexcept {
    const std::uint32_t raw = next - prev;
    return raw >= 0x80000000u
        ? static_cast<double>(raw) - 4294967296.0
        : static_cast<double>(raw);
}

inline double clampZoom(const double zoom) noexcept {
    return std::max(kZoomMinScale, std::min(kZoomMaxScale, zoom));
}

} // namespace detail

// Compose the current camera out of the constant fitted base. Rows X/Y per
// column only; Z/W, the six depth scalars, pad, cull and header stay verbatim.
// Rejects (leaving `out` untouched) on a non-base camera, a non-finite state,
// or a component that is not float-representable - no wrap, no truncation.
inline bool composeCamera(const DK2MCameraSetCommand& base,
                          const InteractiveCameraState& state,
                          DK2MCameraSetCommand& out) noexcept {
    if (!native_live_preview::detail::baseValid(base)) return false;
    if (!detail::stateValid(state)) return false;

    DK2MCameraSetCommand staged;
    std::memcpy(&staged, &base, sizeof staged);
    const double finiteFloatMax =
        static_cast<double>(std::numeric_limits<float>::max());
    for (int c = 0; c < 4; ++c) {
        for (int r = 0; r <= 1; ++r) {
            const double rowPan = (r == 0) ? state.panX : state.panY;
            if (rowPan == 0.0 && state.zoomScale == 1.0) continue; // neutral row
            const int k = r + 4 * c;
            const double v =
                static_cast<double>(base.view_proj[k]) * state.zoomScale +
                (rowPan / kPanUnitsPerNdc) *
                    static_cast<double>(base.view_proj[3 + 4 * c]);
            if (!std::isfinite(v) || v < -finiteFloatMax || v > finiteFloatMax) {
                return false;
            }
            const float f = static_cast<float>(v);
            if (!std::isfinite(f)) return false;
            staged.view_proj[k] = f;
        }
    }
    std::memcpy(&out, &staged, sizeof out); // base/out may alias
    return true;
}

// One input tick of the continuous camera. Called on EVERY stable input of the
// interactive loop (a held key keeps acting on identical sequence numbers),
// with elapsedMs = ms since the session entry. Motion is integrated over
// dt = elapsedMs - lastMs, bounded to kMaxStepMs, so 20 Hz and 60 Hz callers
// travel the same distance per second and a long stall cannot jump.
// Rejections (state and `out` left byte-exact): malformed base camera,
// non-finite state, a non-monotonic clock, a non-representable composition.
inline bool stepInteractiveCamera(const DK2MInputState& input,
                                  const std::uint32_t consumerSession,
                                  const std::uint64_t elapsedMs,
                                  const DK2MCameraSetCommand& base,
                                  InteractiveCameraState& state,
                                  DK2MCameraSetCommand& out) noexcept {
    if (!native_live_preview::detail::baseValid(base)) return false;
    if (!detail::stateValid(state)) return false;
    if (state.based) {
        if (elapsedMs < state.lastMs) return false;
        if (state.heartbeatAtMs > state.lastMs) return false;
    }

    // Transactional: mutate a local copy, compose, commit only on success.
    InteractiveCameraState next = state;
    DK2MCameraSetCommand staged;

    const bool active =
        (input.flags & DK2M_INPUT_ACTIVE) != 0u &&
        input.host_pid != 0u &&
        consumerSession != 0u;

    if (!next.based || next.host != input.host_pid ||
        next.session != consumerSession) {
        // First input / host / session change: baseline the liveness counters
        // and the clock, suppress this tick's motion, keep the visible
        // pan/zoom (no jump on re-attach). R's edge detector starts from the
        // CURRENT bitmap, so a key held across a re-attach is one reset.
        next.wheel = input.wheel_y;
        next.heartbeat = input.heartbeat;
        next.heartbeatAtMs = elapsedMs;
        next.lastMs = elapsedMs;
        next.host = input.host_pid;
        next.session = consumerSession;
        next.based = true;
        next.resetDown = detail::heldKey(input, kKeyReset);
    } else {
        if (input.heartbeat != next.heartbeat) {
            next.heartbeat = input.heartbeat;
            next.heartbeatAtMs = elapsedMs;
        }
        const bool stale = (elapsedMs - next.heartbeatAtMs) > kHeartbeatStaleMs;
        if (!active || stale) {
            // No motion. Re-baseline the wheel and the clock so nothing
            // accumulated while inactive is paid back in one burst.
            next.wheel = input.wheel_y;
            next.lastMs = elapsedMs;
        } else {
            const std::uint64_t dtMs =
                std::min<std::uint64_t>(elapsedMs - next.lastMs, kMaxStepMs);
            const double dtSec = static_cast<double>(dtMs) / 1000.0;

            // Opposed boolean axes cancel; two equivalent held keys do not
            // double up. Diagonal is normalised so it is not faster.
            const int dX = (detail::heldKey(input, kKeyD) ||
                            detail::heldKey(input, kKeyRight) ? 1 : 0) -
                           (detail::heldKey(input, kKeyA) ||
                            detail::heldKey(input, kKeyLeft) ? 1 : 0);
            const int dY = (detail::heldKey(input, kKeyW) ||
                            detail::heldKey(input, kKeyUp) ? 1 : 0) -
                           (detail::heldKey(input, kKeyS) ||
                            detail::heldKey(input, kKeyDown) ? 1 : 0);
            const double diag = (dX != 0 && dY != 0) ? 0.70710678118654752 : 1.0;
            next.panX += static_cast<double>(dX) * diag * kPanUnitsPerSecond * dtSec;
            next.panY += static_cast<double>(dY) * diag * kPanUnitsPerSecond * dtSec;

            // Wheel: accumulated counter -> multiplicative nudge. A delta
            // beyond the old +/-1200 span is treated as jitter: re-baseline.
            double delta = detail::wheelDelta(input.wheel_y, next.wheel);
            if (delta < -1200.0 || delta > 1200.0) delta = 0.0;
            if (delta != 0.0) {
                next.zoomScale = detail::clampZoom(
                    next.zoomScale * std::exp(delta / kWheelUnitsPerZoomFactor));
            }
            next.wheel = input.wheel_y;

            // +/- zoom keys, integrated on the same dt.
            const bool zoomIn = detail::heldKey(input, kKeyPlus);
            const bool zoomOut = detail::heldKey(input, kKeyMinus);
            const int zoomDir = (zoomIn ? 1 : 0) - (zoomOut ? 1 : 0);
            if (zoomDir != 0) {
                next.zoomScale = detail::clampZoom(
                    next.zoomScale *
                    std::pow(kZoomKeyFactorsPerSecond, zoomDir * dtSec));
            }

            // R: one reset per press, pan/zoom back to the fitted base.
            const bool resetDown = detail::heldKey(input, kKeyReset);
            if (resetDown && !next.resetDown) {
                next.panX = 0.0;
                next.panY = 0.0;
                next.zoomScale = 1.0;
            }
            next.resetDown = resetDown;

            next.lastMs = elapsedMs;
        }
    }

    if (!composeCamera(base, next, staged)) return false;
    std::memcpy(&out, &staged, sizeof out); // commit camera
    state = next;                           // commit scalar state last
    return true;
}

// ---------------------------------------------------------------------------
// Cycle 2559: fit the START view to the room's own wire floor.
//
// The capture's fitted base frames the WHOLE capture envelope, so the opening
// frame of the continuous session shows the room small and off-centre. This is
// a pure frontend re-framing of the SAME camera family: walk the capture's
// already-validated owned command buffer (read-only, no geometry copy, no
// mirror), collect every vertex that lies on the room's flat floor plane,
// project them through the existing base matrix into NDC, and derive a
// scale+pan that lands the floor centred and filling a declared fraction of
// the viewport (leaving headroom for the walls). The result is produced by the
// EXISTING composeCamera, so it is by construction a legal pan/zoom base:
// rows X/Y per column change, and Z/W, the six depth scalars, pad/cull and the
// header stay byte-exact. Because it replaces the base (not the user pan/zoom),
// R's zero-state reset returns exactly this fitted view.
//
// The floor plane z = -1.0f is a property of THIS bounded room profile (the
// 91 flat meshes of the accepted room), not a universal rule for every map -
// hence it selects geometry, it does not gate it: any number of fully-flat
// meshes qualifies, and only their vertices bound the view.
// ---------------------------------------------------------------------------
inline constexpr float kFloorPlaneZ = -1.0f;
inline constexpr double kFloorPlaneTolerance = 1e-5;   // world units
// Target floor footprint in NDC: ~70% of a width, ~60% of a height.
inline constexpr double kFitFloorNdcWidth = 1.4;
inline constexpr double kFitFloorNdcHeight = 1.2;
// The fit is a zoom factor, so it lives in the controller's zoom window.
inline constexpr double kFitMinScale = kZoomMinScale;
inline constexpr double kFitMaxScale = kZoomMaxScale;

static_assert(sizeof(DK2MCommandHeader) == 8u, "wire command header = <HHI>");
static_assert(offsetof(DK2MCommandHeader, size) == 4u, "header size field offset");
static_assert(sizeof(DK2MDrawMeshInlineCommand) == 92u, "wire inline draw header");
static_assert(sizeof(DK2MMeshVertex) == 36u, "wire mesh vertex");
static_assert(offsetof(DK2MDrawMeshInlineCommand, vertex_count) == 20u,
              "inline vertex_count offset");
static_assert(offsetof(DK2MDrawMeshInlineCommand, index_count) == 24u,
              "inline index_count offset");

// commands/bytes == the capture's OWNED buffer: one full-size CAMERA command
// followed by the inline payload (there is NO CLEAR command in this span).
// Rejections (leaving `out` byte-exact): null/short buffer, a malformed or
// truncated command stream, a header size that disagrees with its own
// vertex/index payload, a non-finite vertex, a non-positive clip w, a floor
// with no extent, and a non-representable composition.
inline bool fitRoomFloor(const std::uint8_t* commands, const std::size_t bytes,
                         const DK2MCameraSetCommand& base,
                         DK2MCameraSetCommand& out) noexcept {
    if (commands == nullptr || bytes < sizeof(DK2MCameraSetCommand)) return false;
    if (!native_live_preview::detail::baseValid(base)) return false;

    // The camera command first: it is part of the span we are given.
    std::size_t pos = 0u;
    if (detail::rdU16(commands + pos) !=
            static_cast<std::uint16_t>(DK2M_COMMAND_CAMERA_SET) ||
        detail::rdU32(commands + pos + offsetof(DK2MCommandHeader, size)) !=
            sizeof(DK2MCameraSetCommand)) {
        return false;
    }
    pos += sizeof(DK2MCameraSetCommand);

    double ndcMinX = 0.0, ndcMaxX = 0.0, ndcMinY = 0.0, ndcMaxY = 0.0;
    std::size_t floorVertices = 0u;
    const float* vp = base.view_proj;  // column-major: row r of column c = vp[r + 4*c]
    while (pos < bytes) {
        if (bytes - pos < sizeof(DK2MCommandHeader)) return false;
        const std::uint16_t type = detail::rdU16(commands + pos);
        const std::uint32_t size = detail::rdU32(
            commands + pos + offsetof(DK2MCommandHeader, size));
        if (size < sizeof(DK2MCommandHeader) || size > bytes - pos) return false;
        // Texture uploads are part of the validated baseline, not floor geometry.
        if (type == static_cast<std::uint16_t>(DK2M_COMMAND_TEXTURE_UPDATE)) {
            if (size < sizeof(DK2MTextureUpdateCommand)) return false;
            const auto pixels = detail::rdU32(commands + pos +
                offsetof(DK2MTextureUpdateCommand, data_size));
            if (pixels != size - sizeof(DK2MTextureUpdateCommand)) return false;
            pos += size;
            continue;
        }
        if (type != static_cast<std::uint16_t>(DK2M_COMMAND_DRAW_MESH_INLINE) ||
            size < sizeof(DK2MDrawMeshInlineCommand)) return false;
        const std::uint32_t vertexCount = detail::rdU32(
            commands + pos + offsetof(DK2MDrawMeshInlineCommand, vertex_count));
        const std::uint32_t indexCount = detail::rdU32(
            commands + pos + offsetof(DK2MDrawMeshInlineCommand, index_count));
        const std::size_t indexBytes =
            (static_cast<std::size_t>(indexCount) * sizeof(std::uint16_t) + 3u) &
            ~static_cast<std::size_t>(3u);
        const std::size_t expected = sizeof(DK2MDrawMeshInlineCommand) +
            static_cast<std::size_t>(vertexCount) * sizeof(DK2MMeshVertex) + indexBytes;
        if (vertexCount == 0u || static_cast<std::size_t>(size) != expected) return false;

        const std::uint8_t* vertices = commands + pos + sizeof(DK2MDrawMeshInlineCommand);
        // Pass 1 over this mesh: EVERY vertex must sit on the flat floor plane.
        bool flat = true;
        for (std::uint32_t v = 0u; v < vertexCount; ++v) {
            DK2MMeshVertex vertex{};
            std::memcpy(&vertex,
                        vertices + static_cast<std::size_t>(v) * sizeof(DK2MMeshVertex),
                        sizeof vertex);
            if (!std::isfinite(vertex.px) || !std::isfinite(vertex.py) ||
                !std::isfinite(vertex.pz)) return false;
            if (std::fabs(static_cast<double>(vertex.pz) - static_cast<double>(kFloorPlaneZ)) >
                    kFloorPlaneTolerance) flat = false;
        }
        // Pass 2 (floor meshes only): project through the base camera.
        if (flat) {
            for (std::uint32_t v = 0u; v < vertexCount; ++v) {
                DK2MMeshVertex vertex{};
                std::memcpy(&vertex,
                            vertices + static_cast<std::size_t>(v) * sizeof(DK2MMeshVertex),
                            sizeof vertex);
                const double x = static_cast<double>(vertex.px);
                const double y = static_cast<double>(vertex.py);
                const double z = static_cast<double>(vertex.pz);
                const double clipX = vp[0] * x + vp[4] * y + vp[8] * z + vp[12];
                const double clipY = vp[1] * x + vp[5] * y + vp[9] * z + vp[13];
                const double clipW = vp[3] * x + vp[7] * y + vp[11] * z + vp[15];
                if (!std::isfinite(clipX) || !std::isfinite(clipY) ||
                    !std::isfinite(clipW) || clipW <= 0.0) {
                    return false;
                }
                const double ndcX = clipX / clipW;
                const double ndcY = clipY / clipW;
                if (floorVertices == 0u) {
                    ndcMinX = ndcMaxX = ndcX;
                    ndcMinY = ndcMaxY = ndcY;
                } else {
                    if (ndcX < ndcMinX) ndcMinX = ndcX;
                    if (ndcX > ndcMaxX) ndcMaxX = ndcX;
                    if (ndcY < ndcMinY) ndcMinY = ndcY;
                    if (ndcY > ndcMaxY) ndcMaxY = ndcY;
                }
                ++floorVertices;
            }
        }
        pos += size;
    }
    if (floorVertices == 0u) return false;  // no floor on this profile

    // Scale that lands the floor on the declared footprint, centred on 0/0.
    const double width = ndcMaxX - ndcMinX;
    const double height = ndcMaxY - ndcMinY;
    if (!(width > 0.0) || !(height > 0.0)) return false;
    const double centreX = 0.5 * (ndcMinX + ndcMaxX);
    const double centreY = 0.5 * (ndcMinY + ndcMaxY);
    double scale = std::min(kFitFloorNdcWidth / width, kFitFloorNdcHeight / height);
    if (!std::isfinite(scale)) return false;
    scale = std::max(kFitMinScale, std::min(kFitMaxScale, scale));
    if (scale <= 0.0) return false;

    // Same composition the interactive controller uses:
    //   new row = scale * (base row - centre * base W row),
    // i.e. pan = -centre * scale * 600 with zoomScale = scale.
    InteractiveCameraState fitted{};
    fitted.panX = -centreX * scale * kPanUnitsPerNdc;
    fitted.panY = -centreY * scale * kPanUnitsPerNdc;
    fitted.zoomScale = scale;
    return composeCamera(base, fitted, out);
}

} // namespace native_interactive_camera
