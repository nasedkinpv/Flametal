#pragma once

// Cycle 2621: the world camera -- the operator's camera, prioritised after the
// operator's feedback. The parent's healthy RED actual operator camera runs
// depth parallax false and W dolly false; this header is the PRIMITIVE rig,
// not the full feature.
//
// A real 3D rig on the bridge's OWN camera contract: a ground target that the
// keys walk in the XY plane at 6 world units/second relative to the current
// yaw, an eye that hangs height*tan-free above it on the yaw bearing, and a
// column-major 4x4 whose X/Y rows are the viewport planes, whose Z row is the
// standard perspective (clipZ == clipW) and whose six depth scalars carry the
// engine's piecewise map (near: z_mul2*z + z_add2, far: z_add3 - z_mul3_f/z,
// capped at depth_cap, switched at far_threshold). The wire's W row is the
// forward distance, positive in front.
//
// No screen pan and no XY magnification: the wheel dollies the EYE HEIGHT
// (the target stays centred and stays centred after the dolly), Q/E turn yaw at
// +/- pi/2 radians per second, pitch is fixed at 55 degrees (bounds 30..80 for a
// first version), and R restores the initial XYZ plus defaults.
//
// Liveness bookkeeping mirrors the interactive controller: first input and
// host/session changes re-baseline the wheel, the heartbeat and the clock and
// suppress that tick's motion; a heartbeat older than 2 s, or an inactive
// input, freezes motion and re-baselines without paying back the stall.
// Elapsed is monotonic, dt is clamped to 100 ms, and every rejection leaves
// state AND the out command byte-exact (a local candidate commits only on
// success).
//
// Self-contained and allocation-free: the only dependencies are the bridge
// protocol (DK2MCameraSetCommand, DK2MInputState, DK2M_COMMAND_CAMERA_SET) and
// the five standard headers below.

#include "dk2_render/FrameProtocol.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <limits>

namespace native_world_camera {

// The default rig, in RADIANS for the angles. Target = the caller's own XYZ;
// world height 8; yaw pi/4; pitch 55 degrees; vertical FOV 50 degrees.
inline constexpr double kPi = 3.141592653589793116e0;
inline constexpr double kYawDefault = 7.853981633974482801e-1;   // pi/4
inline constexpr double kPitchDefault = 9.599310885968813092e-1; // 55 deg
inline constexpr double kPitchMin = 5.235987755982988907e-1;     // 30 deg
inline constexpr double kPitchMax = 1.396263401595463671e0;      // 80 deg
inline constexpr double kVerticalFieldOfView =
    8.726646259971647678e-1;                                  // 50 deg
inline constexpr double kHeightDefault = 8.0;
inline constexpr double kHeightMin = 2.0;
inline constexpr double kHeightMax = 64.0;
inline constexpr double kNearDepth = 0.1;
inline constexpr double kFarDepth = 256.0;

// Ground motion, wheel and yaw rates.
inline constexpr double kMoveUnitsPerSecond = 6.0;
inline constexpr double kYawRatePerSecond = 1.570796326794896619; // pi/2
inline constexpr double kWheelUnitsPerHeightFactor = 2400.0;
inline constexpr double kWheelMaxDelta = 1200.0;
inline constexpr double kHeightKeyFactorPerSecond = 1.6;
inline constexpr double kDiagonalScale = 0.70710678118654752455;

// Bounded catch-up and liveness.
inline constexpr std::uint64_t kMaxStepMs = 100ull;
inline constexpr std::uint64_t kHeartbeatStaleMs = 2000ull;

// DIK scancodes (the same map the interactive controller reads).
inline constexpr std::uint8_t kKeyQ = 0x10u, kKeyE = 0x12u;
inline constexpr std::uint8_t kKeyW = 0x11u, kKeyS = 0x1fu;
inline constexpr std::uint8_t kKeyA = 0x1eu, kKeyD = 0x20u;
inline constexpr std::uint8_t kKeyLeft = 0xcbu, kKeyRight = 0xcdu;
inline constexpr std::uint8_t kKeyUp = 0xc8u, kKeyDown = 0xd0u;
inline constexpr std::uint8_t kKeyMinus = 0x0cu;  // '-' (height INCREASE)
inline constexpr std::uint8_t kKeyPlus = 0x0du;   // '+' (height DECREASE)
inline constexpr std::uint8_t kKeyReset = 0x13u;  // 'R'

// One rig, entirely in double, entirely self-owned. `height` is the EYE height
// above the ground target; yaw/pitch are radians. host/session/wheel/heartbeat
// and the liveness stamps keep the exact meaning the interactive
// controller gave them, so the caller's predicates keep working unchanged.
struct WorldCameraState {
    double targetX = 0.0;
    double targetY = 0.0;
    double targetZ = 0.0;
    double height = kHeightDefault;
    double yaw = kYawDefault;
    double pitch = kPitchDefault;
    double initialX = 0.0;
    double initialY = 0.0;
    double initialZ = 0.0;
    std::uint32_t width = 0u;
    std::uint32_t heightPixels = 0u;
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

inline bool heldKey(const DK2MInputState& s, const std::uint8_t scanCode) noexcept {
    return (s.keys[scanCode >> 3u] &
            static_cast<std::uint8_t>(1u << (scanCode & 7u))) != 0u;
}

inline bool stateValid(const WorldCameraState& st) noexcept {
    return std::isfinite(st.targetX) && std::isfinite(st.targetY) &&
           std::isfinite(st.targetZ) && std::isfinite(st.height) &&
           st.height >= kHeightMin && st.height <= kHeightMax &&
           std::isfinite(st.yaw) && std::isfinite(st.pitch) &&
           st.pitch >= kPitchMin && st.pitch <= kPitchMax &&
           std::isfinite(st.initialX) && std::isfinite(st.initialY) &&
           std::isfinite(st.initialZ);
}

// Wrap-aware delta between two accumulated uint32 wheel counters: defined
// uint32 subtraction, then sign-extension past the half-range.
inline double wheelDelta(const std::uint32_t next, const std::uint32_t prev) noexcept {
    const std::uint32_t raw = next - prev;
    return raw >= 0x80000000u
        ? static_cast<double>(raw) - 4294967296.0
        : static_cast<double>(raw);
}

inline double clampHeight(const double height) noexcept {
    return std::max(kHeightMin, std::min(kHeightMax, height));
}

}  // namespace detail

// A camera at `eye` looking at `at` (world units, Z negative up), composed
// with the same projection and depth as the world rig. Every float the
// consumer reads is validated (finite, inside float representability) on the
// way out, and the command is staged locally so a rejection leaves `out`
// byte-exact.
inline bool composeLookAt(const double eyeX, const double eyeY, const double eyeZ,
                          const double atX, const double atY, const double atZ,
                          const std::uint32_t width, const std::uint32_t heightPixels,
                          DK2MCameraSetCommand& out) noexcept {
    if (width == 0u || heightPixels == 0u) return false;
    const double aspect = static_cast<double>(width) / static_cast<double>(heightPixels);
    if (!std::isfinite(aspect) || !(aspect > 0.0)) return false;
    if (!std::isfinite(eyeX) || !std::isfinite(eyeY) || !std::isfinite(eyeZ)) return false;

    // forward = normalize(target - eye)
    const double dx = atX - eyeX;
    const double dy = atY - eyeY;
    const double dz = atZ - eyeZ;
    const double len = std::sqrt(dx * dx + dy * dy + dz * dz);
    if (!(len > 0.0) || !std::isfinite(len)) return false;
    const double fx = dx / len, fy = dy / len, fz = dz / len;

    // Right is cross(forward, negative-Z world up); the tilted up vector
    // is cross(right, forward). View depth must retain all forward terms.
    const double crx = -fy, cry = fx;
    const double rlen = std::sqrt(crx * crx + cry * cry);
    if (!(rlen > 0.0) || !std::isfinite(rlen)) return false;
    const double rx = crx / rlen, ry = cry / rlen, rz = 0.0;
    const double ux = ry * fz, uy = -rx * fz, uz = rx * fy - ry * fx;
    if (!std::isfinite(ux) || !std::isfinite(uy) || !std::isfinite(uz)) return false;

    // f/aspect on X, f on Y (vertical FOV 50 => f = 1/tan(fov/2)); the Z row is
    // the standard perspective (clipZ == clipW == dot(forward, p - eye)) and
    // the shader replaces clipZ from the six depth scalars.
    const double proj = 1.0 / std::tan(0.5 * kVerticalFieldOfView);
    const double projX = proj / aspect;
    if (!std::isfinite(proj) || !std::isfinite(projX)) return false;
    const double dotRE = rx * eyeX + ry * eyeY + rz * eyeZ;
    const double dotUE = ux * eyeX + uy * eyeY + uz * eyeZ;
    const double dotFE = fx * eyeX + fy * eyeY + fz * eyeZ;
    if (!std::isfinite(dotRE) || !std::isfinite(dotUE) || !std::isfinite(dotFE))
        return false;

    DK2MCameraSetCommand staged;
    std::memset(&staged, 0, sizeof staged);  // camera extra zero
    const double finiteFloatMax =
        static_cast<double>(std::numeric_limits<float>::max());
    auto put = [&](float* slot, const double v) -> bool {
        if (!std::isfinite(v) || v < -finiteFloatMax || v > finiteFloatMax)
            return false;
        const float f = static_cast<float>(v);
        if (!std::isfinite(f)) return false;
        *slot = f;
        return true;
    };

    // Column-major: element (row r, column c) lives at index r + 4*c.
    bool ok = true;
    ok = ok && put(&staged.view_proj[0], rx * projX);
    ok = ok && put(&staged.view_proj[4], ry * projX);
    ok = ok && put(&staged.view_proj[8], rz * projX);
    ok = ok && put(&staged.view_proj[12], -dotRE * projX);
    ok = ok && put(&staged.view_proj[1], ux * proj);
    ok = ok && put(&staged.view_proj[5], uy * proj);
    ok = ok && put(&staged.view_proj[9], uz * proj);
    ok = ok && put(&staged.view_proj[13], -dotUE * proj);
    ok = ok && put(&staged.view_proj[2], fx);
    ok = ok && put(&staged.view_proj[6], fy);
    ok = ok && put(&staged.view_proj[10], fz);
    ok = ok && put(&staged.view_proj[14], -dotFE);
    ok = ok && put(&staged.view_proj[3], fx);
    ok = ok && put(&staged.view_proj[7], fy);
    ok = ok && put(&staged.view_proj[11], fz);
    ok = ok && put(&staged.view_proj[15], -dotFE);
    if (!ok) return false;

    // The six depth scalars: W < near linear, W > near hyperbolic, capped.
    const double zMul2 = 1.0 / kNearDepth;
    const double zAdd3 = kFarDepth / (kFarDepth - kNearDepth);
    const double zMul3F =
        kFarDepth * kNearDepth / (kFarDepth - kNearDepth);
    ok = ok && put(&staged.z_mul2, zMul2);
    ok = ok && put(&staged.z_add2, -1.0);
    ok = ok && put(&staged.z_add3, zAdd3);
    ok = ok && put(&staged.z_mul3_f, zMul3F);
    ok = ok && put(&staged.far_threshold, kNearDepth);
    ok = ok && put(&staged.depth_cap, 1.0);
    if (!ok) return false;

    staged.header.type = static_cast<std::uint16_t>(DK2M_COMMAND_CAMERA_SET);
    staged.header.reserved = 0u;
    staged.header.size = static_cast<std::uint32_t>(sizeof(DK2MCameraSetCommand));
    std::memcpy(&out, &staged, sizeof out);  // out may alias nothing of ours
    return true;
}

// The world rig: eye = target + (height / tan(pitch)) * (cos yaw, sin yaw);
// eye.z = target.z - height. World Z is NEGATIVE UP.
inline bool composeWorldCamera(const WorldCameraState& state,
                               DK2MCameraSetCommand& out) noexcept {
    if (!detail::stateValid(state)) return false;
    const double run = state.height / std::tan(state.pitch);
    const double cx = std::cos(state.yaw);
    const double sx = std::sin(state.yaw);
    if (!std::isfinite(run) || !std::isfinite(cx) || !std::isfinite(sx)) return false;
    return composeLookAt(state.targetX + run * cx, state.targetY + run * sx, state.targetZ - state.height,
                         state.targetX, state.targetY, state.targetZ, state.width, state.heightPixels, out);
}

// First person (a possessed creature): the eye looks along `yaw` (map XY,
// radians) and `pitch` (radians, positive down).
inline bool composeEyeCamera(const double eyeX, const double eyeY, const double eyeZ, const double yaw,
                             const double pitch, const std::uint32_t width, const std::uint32_t heightPixels,
                             DK2MCameraSetCommand& out) noexcept {
    const double c = std::cos(pitch);
    return composeLookAt(eyeX, eyeY, eyeZ, eyeX + std::cos(yaw) * c, eyeY + std::sin(yaw) * c, eyeZ + std::sin(pitch),
                         width, heightPixels, out);
}

// Seed the rig deterministically from the caller's own XYZ: the target and
// the captured initial XYZ are both the caller's, height 8, yaw pi/4, pitch
// 55 degrees, angles in RADIANS, liveness stamps cold (lastMs 0, based false).
inline bool initialiseWorldCamera(const double x, const double y, const double z,
                                  const std::uint32_t width,
                                  const std::uint32_t height,
                                  WorldCameraState& state) noexcept {
    if (!std::isfinite(x) || !std::isfinite(y) || !std::isfinite(z)) return false;
    if (width == 0u || height == 0u) return false;

    WorldCameraState next;
    next.targetX = x;
    next.targetY = y;
    next.targetZ = z;
    next.height = kHeightDefault;
    next.yaw = kYawDefault;
    next.pitch = kPitchDefault;
    next.initialX = x;
    next.initialY = y;
    next.initialZ = z;
    next.width = width;
    next.heightPixels = height;
    next.host = 0u;
    next.session = 0u;
    next.wheel = 0u;
    next.heartbeat = 0u;
    next.heartbeatAtMs = 0u;
    next.lastMs = 0u;
    next.based = false;
    next.resetDown = false;
    DK2MCameraSetCommand validated{};
    if (!composeWorldCamera(next, validated)) return false;
    state = next;  // commit only a representable complete camera
    return true;
}

// Retarget the ground centre ONLY: the caller's XYZ becomes the new target,
// the eye follows on the same bearing, and the dolly (height) is untouched,
// so the target centres and remains centred after any dolly. No actor changes.
inline bool focusWorldCamera(const double x, const double y, const double z,
                             WorldCameraState& state) noexcept {
    if (!std::isfinite(x) || !std::isfinite(y) || !std::isfinite(z)) return false;
    if (!detail::stateValid(state)) return false;

    WorldCameraState next = state;
    next.targetX = x;
    next.targetY = y;
    next.targetZ = z;
    DK2MCameraSetCommand validated{};
    if (!composeWorldCamera(next, validated)) return false;
    state = next;
    return true;
}

// One input tick: integrate the ground walk, the wheel dolly, the +/- height
// keys, yaw, and R, then compose the rig into `out`. dt = min(elapsed - last,
// 100 ms); a paused game is irrelevant to camera time, and an inactive span is
// not paid back as one burst. Rejections (state and `out` left byte-exact):
// stale corrupt state, a non-monotonic clock, a zero viewport / out-of-float
// composition.
inline bool stepWorldCamera(const DK2MInputState& input,
                            const std::uint32_t session,
                            const std::uint64_t elapsedMs,
                            WorldCameraState& state,
                            DK2MCameraSetCommand& out) noexcept {
    if (!detail::stateValid(state)) return false;
    if (state.based) {
        if (elapsedMs < state.lastMs) return false;
        if (state.heartbeatAtMs > state.lastMs) return false;
    }

    // Transactional: mutate a local copy, compose, commit only on success.
    WorldCameraState next = state;

    const bool active =
        (input.flags & DK2M_INPUT_ACTIVE) != 0u &&
        input.host_pid != 0u &&
        session != 0u;

    if (!next.based || next.host != input.host_pid ||
        next.session != session) {
        // First input / host / session change: baseline the liveness
        // counters and the clock, suppress this tick's motion, keep the
        // visible pose. R's edge detector starts from the CURRENT bitmap.
        next.wheel = input.wheel_y;
        next.heartbeat = input.heartbeat;
        next.heartbeatAtMs = elapsedMs;
        next.lastMs = elapsedMs;
        next.host = input.host_pid;
        next.session = session;
        next.based = true;
        next.resetDown = detail::heldKey(input, kKeyReset);
    } else {
        if (input.heartbeat != next.heartbeat) {
            next.heartbeat = input.heartbeat;
            next.heartbeatAtMs = elapsedMs;
        }
        const bool stale =
            (elapsedMs - next.heartbeatAtMs) > kHeartbeatStaleMs;
        if (!active || stale) {
            // No motion. Re-baseline the wheel and the clock so nothing
            // accumulated while inactive arrives as one jump.
            next.wheel = input.wheel_y;
            next.lastMs = elapsedMs;
        } else {
            const std::uint64_t dtMs =
                std::min<std::uint64_t>(elapsedMs - next.lastMs, kMaxStepMs);
            const double dtSec = static_cast<double>(dtMs) / 1000.0;

            // Ground walk at 6 units/second, relative to the current yaw.
            // Opposed booleans cancel; a diagonal is normalised so it is not
            // faster. Forward XY = -(cos yaw, sin yaw); right XY = the yaw's
            // perpendicular (sin yaw, -cos yaw).
            const int dF = (detail::heldKey(input, kKeyW) ||
                            detail::heldKey(input, kKeyUp)
                                ? 1 : 0) -
                           (detail::heldKey(input, kKeyS) ||
                            detail::heldKey(input, kKeyDown) ? 1 : 0);
            const int dR = (detail::heldKey(input, kKeyD) ||
                            detail::heldKey(input, kKeyRight)
                                ? 1 : 0) -
                           (detail::heldKey(input, kKeyA) ||
                            detail::heldKey(input, kKeyLeft) ? 1 : 0);
            const double diag =
                (dF != 0 && dR != 0) ? kDiagonalScale : 1.0;
            const double dist = kMoveUnitsPerSecond * dtSec * diag;
            if (dist != 0.0) {
                const double c = std::cos(next.yaw);
                const double s = std::sin(next.yaw);
                if (!std::isfinite(c) || !std::isfinite(s)) return false;
                const double mx =
                    (static_cast<double>(dF) * -c +
                     static_cast<double>(dR) * s) * dist;
                const double my =
                    (static_cast<double>(dF) * -s +
                     static_cast<double>(dR) * -c) * dist;
                next.targetX += mx;
                next.targetY += my;
            }

            // Wheel dolly: the accumulated uint32 counter, wrap-aware,
            // deltas beyond 1200 are jitter. The TARGET is preserved.
            double delta = detail::wheelDelta(input.wheel_y, next.wheel);
            if (delta < -kWheelMaxDelta || delta > kWheelMaxDelta) delta = 0.0;
            if (delta != 0.0) {
                next.height = detail::clampHeight(
                    next.height *
                    std::exp(-delta / kWheelUnitsPerHeightFactor));
            }
            next.wheel = input.wheel_y;

            // '+' decreases, '-' increases, a factor of 1.6 per second of
            // holding, height clamped to [2, 64].
            const int hDir =
                (detail::heldKey(input, kKeyPlus) ? 1 : 0) -
                (detail::heldKey(input, kKeyMinus) ? 1 : 0);
            if (hDir != 0) {
                next.height = detail::clampHeight(
                    next.height *
                    std::pow(kHeightKeyFactorPerSecond,
                             -static_cast<double>(hDir) * dtSec));
            }

            // Yaw: Q/E turn at +/- pi/2 radians per second. Pitch stays 55
            // (bounds 30..80 for a first version).
            const int dYaw =
                (detail::heldKey(input, kKeyQ) ? 1 : 0) -
                (detail::heldKey(input, kKeyE) ? 1 : 0);
            if (dYaw != 0) {
                next.yaw += static_cast<double>(dYaw) * kYawRatePerSecond * dtSec;
            }

            // R: one reset per press, back to the INITIAL xyz plus defaults.
            const bool resetDown = detail::heldKey(input, kKeyReset);
            if (resetDown && !next.resetDown) {
                next.targetX = next.initialX;
                next.targetY = next.initialY;
                next.targetZ = next.initialZ;
                next.height = kHeightDefault;
                next.yaw = kYawDefault;
                next.pitch = kPitchDefault;
            }
            next.resetDown = resetDown;

            next.lastMs = elapsedMs;
        }
    }

    if (!composeWorldCamera(next, out)) return false;
    state = next;  // commit scalar state last
    return true;
}

}  // namespace native_world_camera
