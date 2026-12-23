#pragma once

#include "dk2_render/FrameProtocol.h"
#include <algorithm>
#include <cmath>
#include <chrono>
#include <thread>
#include <cstdint>
#include <cstring>
#include <limits>

// Explicit bounded PREVIEW controls, not recovered DKII camera policy.
// Implemented after frozen healthy future-capable input/camera RED.
namespace native_live_preview {
struct CameraState {
    std::int32_t panX = 0;
    std::int32_t panY = 0;
    std::int32_t zoom = 0;
    std::uint32_t host = 0;
    std::uint32_t session = 0;
    std::uint32_t wheel = 0;
    std::uint32_t heartbeat = 0;
    std::uint64_t heartbeatAtMs = 0;
    std::uint64_t lastMs = 0;
    bool based = false;
};

namespace detail {

// DIK scancode bitmap probe: keys[sc>>3] & (1<<(sc&7)).
inline bool heldKey(const DK2MInputState& s, unsigned scanCode) noexcept {
    return (s.keys[scanCode >> 3u] &
            static_cast<std::uint8_t>(1u << (scanCode & 7u))) != 0u;
}

inline std::int32_t clampPan(std::int32_t v) noexcept {
    return std::max<std::int32_t>(-300, std::min<std::int32_t>(300, v));
}

inline std::int32_t clampZoom(std::int64_t v) noexcept {
    if (v < -1200) return -1200;
    if (v > 1200) return 1200;
    return static_cast<std::int32_t>(v);
}

// A usable fitted base: well-formed camera record, finite clip+depth, and a
// nonzero W row so pan/zoom adjustments have a denominator to lean on.
inline bool baseValid(const DK2MCameraSetCommand& base) noexcept {
    if (base.header.type != DK2M_COMMAND_CAMERA_SET) return false;
    if (base.header.size != sizeof(DK2MCameraSetCommand)) return false;
    for (int i = 0; i < 16; ++i) {
        if (!std::isfinite(base.view_proj[i])) return false;
    }
    const float depth[6] = {base.z_mul2, base.z_add2, base.z_add3,
                            base.z_mul3_f, base.far_threshold, base.depth_cap};
    for (int i = 0; i < 6; ++i) {
        if (!std::isfinite(depth[i])) return false;
    }
    for (int c = 0; c < 4; ++c) {
        if (base.view_proj[3 + 4 * c] != 0.0f) return true; // some W component live
    }
    return false; // all-zero W row
}

inline bool stateValid(const CameraState& st) noexcept {
    if (st.panX < -300 || st.panX > 300) return false;
    if (st.panY < -300 || st.panY > 300) return false;
    if (st.zoom < -1200 || st.zoom > 1200) return false;
    return true;
}

} // namespace detail

// Synchronous primary-protocol snapshot; output unchanged on rejection.
// Bounded seqlock: acquire-load primary sequence, even+nonzero copy, recheck.
inline bool readStableInput(const DK2MFileHeader& h, DK2MInputState& out) noexcept {
    for (unsigned attempt = 0; attempt < 4u; ++attempt) {
        const std::uint32_t seq = __atomic_load_n(&h.input.sequence, __ATOMIC_ACQUIRE);
        if (seq == 0u || (seq & 1u) != 0u) continue; // 0 = unpublished, odd = mid-write
        DK2MInputState local;
        std::memcpy(&local, &h.input, sizeof local); // full 596B snapshot
        __atomic_thread_fence(__ATOMIC_SEQ_CST);
        const std::uint32_t recheck = __atomic_load_n(&h.input.sequence, __ATOMIC_ACQUIRE);
        if (recheck == seq && seq != 0u && (seq & 1u) == 0u && local.sequence == seq) {
            std::memcpy(&out, &local, sizeof out); // publish only after validation
            return true;
        }
    }
    return false; // out left byte-exact
}

// Base camera is the existing fitted command. No geometry or owning world.
// Atomic state/output rejection. Only clip rows X/Y may change on acceptance.
// This is declared screen-plane PREVIEW policy: every accepted call is one
// 60Hz tick, held keys act even when the input sequence is identical.
inline bool stepCamera(const DK2MInputState& input, std::uint32_t consumerSession,
                       std::uint64_t elapsedMs,
                       const DK2MCameraSetCommand& base, CameraState& state,
                       DK2MCameraSetCommand& out) noexcept {
    if (!detail::baseValid(base)) return false;
    if (!detail::stateValid(state)) return false;
    if (state.based) {
        if (elapsedMs < state.lastMs) return false;
        if (state.heartbeatAtMs > state.lastMs) return false;
    }

    // Transactional: mutate a local copy, compose, and only then commit.
    CameraState next = state;
    DK2MCameraSetCommand staged;
    std::memcpy(&staged, &base, sizeof staged); // full command representation

    const bool active =
        (input.flags & DK2M_INPUT_ACTIVE) != 0u &&
        input.host_pid != 0u &&
        consumerSession != 0u;

    if (!next.based || next.host != input.host_pid ||
        next.session != consumerSession) {
        // First input / host / session change: baseline the liveness counters,
        // suppress this tick's motion, keep prior pan/zoom scalars.
        next.wheel = input.wheel_y;
        next.heartbeat = input.heartbeat;
        next.heartbeatAtMs = elapsedMs;
        next.lastMs = elapsedMs;
        next.host = input.host_pid;
        next.session = consumerSession;
        next.based = true;
    } else {
        if (input.heartbeat != next.heartbeat) {
            next.heartbeat = input.heartbeat;
            next.heartbeatAtMs = elapsedMs;
        }
        const bool stale = (elapsedMs - next.heartbeatAtMs) > 2000ull;
        if (!active || stale) {
            // No motion; rebaseline wheel and clock so held state cannot stick.
            next.wheel = input.wheel_y;
            next.lastMs = elapsedMs;
        } else {
            // Opposed boolean axes cancel; two equivalent held keys do not double.
            const int dX = ((detail::heldKey(input, 0x20u) ||
                             detail::heldKey(input, 0xcdu)) ? 1 : 0) -
                           ((detail::heldKey(input, 0x1eu) ||
                             detail::heldKey(input, 0xcbu)) ? 1 : 0);
            const int dY = ((detail::heldKey(input, 0x11u) ||
                             detail::heldKey(input, 0xc8u)) ? 1 : 0) -
                           ((detail::heldKey(input, 0x1fu) ||
                             detail::heldKey(input, 0xd0u)) ? 1 : 0);
            next.panX = detail::clampPan(static_cast<std::int32_t>(
                static_cast<std::int64_t>(next.panX) + dX));
            next.panY = detail::clampPan(static_cast<std::int32_t>(
                static_cast<std::int64_t>(next.panY) + dY));

            // Wrap-aware wheel delta: defined uint32 subtraction, then
            // sign-extend past the half-range (no implementation-defined cast).
            const std::uint32_t raw = input.wheel_y - next.wheel;
            std::int64_t delta;
            if (raw >= 0x80000000u) {
                delta = static_cast<std::int64_t>(raw) - 0x100000000ll;
            } else {
                delta = static_cast<std::int64_t>(raw);
            }
            if (delta < -1200ll || delta > 1200ll) delta = 0; // huge jitter: rebaseline only
            next.zoom = detail::clampZoom(static_cast<std::int64_t>(next.zoom) + delta);
            next.wheel = input.wheel_y;
            next.lastMs = elapsedMs;
        }
    }

    // Compose from the full fitted base using ONLY the scalar state. Rows X/Y
    // per column; Z/W rows, 6 depths, pad, cull and header stay byte-exact.
    for (int c = 0; c < 4; ++c) {
        for (int r = 0; r <= 1; ++r) {
            const std::int32_t rowPan = (r == 0) ? next.panX : next.panY;
            if (rowPan == 0 && next.zoom == 0) continue; // exact neutral/signed-zero row
            const int k = r + 4 * c;
            const double v =
                static_cast<double>(base.view_proj[k]) *
                    (1.0 + static_cast<double>(next.zoom) / 2400.0) +
                (static_cast<double>(rowPan) / 600.0) *
                    static_cast<double>(base.view_proj[3 + 4 * c]);
            const double finiteFloatMax = static_cast<double>(std::numeric_limits<float>::max());
            if (!std::isfinite(v) || v < -finiteFloatMax || v > finiteFloatMax) return false;
            const float f = static_cast<float>(v);
            if (!std::isfinite(f)) return false; // transactional: reject, out/state intact
            staged.view_proj[k] = f;
        }
    }

    std::memcpy(&out, &staged, sizeof out); // commit camera (base/out may alias)
    state = next;                            // commit scalar state last
    return true;
}
// Cycles/1062 live publisher fragment: inserted BEFORE the closing
// "} // namespace native_live_preview" of the former src/native_static_scene/app/
// NativeLivePreview.h. Supervisor adds <chrono>/<thread> above the namespace.
// Assumes the existing readStableInput / stepCamera / detail::baseValid APIs
// and the DK2M protocol types from FrameProtocol.h are in scope.
// No #includes, no namespace wrapper, no main. C++17.

// The wire frame number is a monotonic uint32; slots rotate by (N-1)%3. The
// full uint32 IS the wire range - no arbitrary cap. The bounded legacy
// --live-preview stays at its 120 frames; the continuous interactive loop
// grows through the range and stops cleanly on the last wire number before
// frameNumber overflows (one slot sequence pair per publication:
// 2*ceil(6000/3) = 4000 << UINT32_MAX).
inline constexpr std::uint32_t kWireFrameNumberMax = UINT32_MAX;

enum class PublishFailure : std::uint32_t {
    None       = 0,
    Preflight  = 1,
    BadSlot    = 2,
    AckTimeout = 3,
    TimeLimit  = 4,
    InputCamera= 5,
    AckAhead   = 6,
};

struct PublishReport {
    std::uint32_t frames = 0;
    std::uint32_t inputs = 0;
    std::uint32_t cameraChanges = 0;
    std::uint32_t lastInputSequence = 0;
    std::uint32_t lastAckFrame = 0;
    PublishFailure failure = PublishFailure::None;
};

inline bool publishCompletePacket(DK2MFileHeader& header,
                                  const DK2MClearCommand& clear,
                                  const DK2MCameraSetCommand& cam,
                                  const std::uint8_t* inlineData,
                                  std::size_t inlineBytes,
                                  std::uint32_t commandCount,
                                  std::uint32_t width,
                                  std::uint32_t height,
                                  std::uint32_t frameNumber,
                                  PublishReport& report,
                                  const std::uint8_t* tailData = nullptr,
                                  std::size_t tailBytes = 0u,
                                  std::uint32_t tailCommands = 0u) noexcept {
    const auto fail = [&](PublishFailure f) noexcept {
        report.failure = f;
        return false;
    };
    // Optional transient UI tail (cycle 2555): a caller-built, non-owning run of
    // whole commands appended AFTER the retained inline payload of the SAME
    // packet. Zero tail == the pre-2555 packet byte-for-byte.
    if ((tailData == nullptr) != (tailBytes == 0u)) {
        return fail(PublishFailure::Preflight);
    }
    if ((tailBytes == 0u) != (tailCommands == 0u)) {
        return fail(PublishFailure::Preflight);
    }
    if (header.magic != DK2M_MAGIC ||
        header.version != DK2M_VERSION ||
        header.header_size != sizeof(DK2MFileHeader) ||
        header.file_size != DK2M_FILE_SIZE) {
        return fail(PublishFailure::Preflight);
    }
    if (width == 0u || width > 4096u || height == 0u || height > 4096u ||
        width != header.width || height != header.height) {
        return fail(PublishFailure::Preflight);
    }
    if (header.producer_pid == 0u) {
        return fail(PublishFailure::Preflight);
    }
    if (clear.header.type != DK2M_COMMAND_CLEAR ||
        clear.header.size != sizeof(DK2MClearCommand)) {
        return fail(PublishFailure::Preflight);
    }
    if (!detail::baseValid(cam)) {
        return fail(PublishFailure::Preflight);
    }
    if (inlineData == nullptr || inlineBytes == 0u) {
        return fail(PublishFailure::Preflight);
    }
    const std::size_t totalBody = inlineBytes + tailBytes;
    if (totalBody < inlineBytes ||
        totalBody > static_cast<std::size_t>(DK2M_SLOT_CAPACITY) -
                    sizeof(DK2MClearCommand) - sizeof(DK2MCameraSetCommand)) {
        return fail(PublishFailure::Preflight);
    }
    const std::uint32_t totalCommands = commandCount + tailCommands;
    if (totalCommands < commandCount) {
        return fail(PublishFailure::Preflight);  // command-count overflow
    }
    if (commandCount == 0u ||
        totalCommands > static_cast<std::uint32_t>(
            DK2M_SLOT_CAPACITY / sizeof(DK2MCommandHeader))) {
        return fail(PublishFailure::Preflight);
    }
    if (frameNumber < 1u || frameNumber > kWireFrameNumberMax) {
        return fail(PublishFailure::Preflight);
    }
    if (report.frames == UINT32_MAX) {
        return fail(PublishFailure::Preflight);
    }
    const std::uint32_t slotIndex = (frameNumber - 1u) % DK2M_SLOT_COUNT;
    DK2MFrameSlot& slot = header.slots[slotIndex];
    std::uint32_t seq = __atomic_load_n(&slot.sequence, __ATOMIC_ACQUIRE);
    if ((seq & 1u) != 0u) {
        return fail(PublishFailure::BadSlot);
    }
    seq += 1u;
    __atomic_store_n(&slot.sequence, seq, __ATOMIC_RELEASE);
    std::uint8_t* const region =
        reinterpret_cast<std::uint8_t*>(&header) + DK2M_SLOT_OFFSET(slotIndex);
    std::memcpy(region, &clear, sizeof clear);
    std::memcpy(region + sizeof clear, &cam, sizeof cam);
    std::memcpy(region + sizeof clear + sizeof cam, inlineData, inlineBytes);
    if (tailBytes != 0u) {
        std::memcpy(region + sizeof clear + sizeof cam + inlineBytes, tailData,
                    tailBytes);
    }
    slot.frame_number = frameNumber;
    slot.byte_count = static_cast<std::uint32_t>(
        sizeof clear + sizeof cam + totalBody);
    slot.command_count = totalCommands;
    slot.width = width;
    slot.height = height;
    slot.game_timings[0] = 0u;
    slot.game_timings[1] = 0u;
    slot.producer_timings[0] = 0u;
    slot.producer_timings[1] = 0u;
    seq += 1u;
    __atomic_store_n(&slot.sequence, seq, __ATOMIC_RELEASE);
    __atomic_store_n(&header.latest_slot, slotIndex, __ATOMIC_RELEASE);
    __atomic_store_n(&header.latest_frame, frameNumber, __ATOMIC_RELEASE);
    ++report.frames;
    return true;
}

inline bool waitForCpuAck(DK2MFileHeader& header,
                          std::uint32_t frameNumber,
                          std::chrono::steady_clock::time_point overallDeadline,
                          std::chrono::steady_clock::time_point ackDeadline,
                          PublishReport& report) noexcept {
    using Clock = std::chrono::steady_clock;
    const auto fail = [&](PublishFailure f) noexcept {
        report.failure = f;
        return false;
    };
    if (frameNumber < 1u || frameNumber > kWireFrameNumberMax) {
        return fail(PublishFailure::Preflight);
    }
    for (;;) {
        const std::uint32_t ack =
            __atomic_load_n(&header.consumer_frame, __ATOMIC_ACQUIRE);
        if (ack > frameNumber) {
            return fail(PublishFailure::AckAhead);
        }
        if (ack == frameNumber) {
            report.lastAckFrame = ack;
            return true;
        }
        const Clock::time_point now = Clock::now();
        if (now >= overallDeadline) {
            return fail(PublishFailure::TimeLimit);
        }
        if (now >= ackDeadline) {
            return fail(PublishFailure::AckTimeout);
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
}

// Full-packet live producer over the ALREADY-MAPPED shared mapping rooted at
// &header. The caller owns the mapping (RAII/msync/munmap/close/unlink stay
// in the producer main), owns the placement-new-initialized header (magic,
// version, header/file sizes, width/height, producer_pid, latest_slot =
// DK2M_NO_SLOT, zeroed slots) and owns every borrowed argument below for the
// whole call. clear + fitted are the already-validated primary command
// layout; inlineData points INTO the canonical capture buffer (the bytes
// after the old 200B camera command; 321 commands parsed/validated total,
// 141120B for the 308-mesh genuine packet). The capture buffer stays the
// sole borrowed packet body: every frame copies CLEAR + the current composed
// CAMERA + the SAME inline bytes straight into the rotating mapped slot.
// No second geometry buffer, no world/geometry copy, no new renderer.
//
// Bounded protocol (test consumer = CPU copy-ack, NOT GPU completion):
//   preflight -> publish frame1/slot0 base -> wait real CPU ack (<=3s)
//   -> open 1800ms live window -> per tick: ack-previous, 16667us delay,
//      seqlock input (session before/after), stepCamera(FITTED constant),
//      input-ack, publish next complete packet via slot (N-1)%3.
//   Caps: 120 frames, 6s overall, 3s first ack, 750ms subsequent ack.
//   Success = >=2 frames published AND final packet CPU-acked. No consumer
//   fails bounded (AckTimeout), never silently succeeds.
inline bool publishLiveFrames(DK2MFileHeader& header,
                              const DK2MClearCommand& clear,
                              const DK2MCameraSetCommand& fitted,
                              const std::uint8_t* inlineData,
                              std::size_t inlineBytes,
                              std::uint32_t commandCount,
                              std::uint32_t width,
                              std::uint32_t height,
                              PublishReport& report) noexcept {
    using Clock = std::chrono::steady_clock;
    const Clock::time_point entry = Clock::now();
    const Clock::time_point overallDeadline = entry + std::chrono::seconds(6);
    const Clock::time_point firstAckDeadline = entry + std::chrono::seconds(3);
    constexpr std::uint32_t kMaxFrames = 120u;
    constexpr std::uint64_t kPeriodUs = 16667ull; // ~60Hz, no catch-up burst

    report = PublishReport{};
    const auto fail = [&](PublishFailure f) noexcept {
        report.failure = f;
        return false;
    };
    const auto msSinceEntry = [&]() noexcept {
        return static_cast<std::uint64_t>(
            std::chrono::duration_cast<std::chrono::milliseconds>(
                Clock::now() - entry).count());
    };
    const auto overallExpired = [&]() noexcept {
        return Clock::now() >= overallDeadline;
    };

    // ---- Preflight (synchronous, borrowed-args only; no OS pointer probing,
    // no msync/munmap/close/unlink here — caller-valid span). Report actual
    // progress/failure only. Runs BEFORE any mapping write.
    if (header.magic != DK2M_MAGIC ||
        header.version != DK2M_VERSION ||
        header.header_size != sizeof(DK2MFileHeader) ||
        header.file_size != DK2M_FILE_SIZE) {
        return fail(PublishFailure::Preflight);
    }
    if (width == 0u || width > 4096u || height == 0u || height > 4096u ||
        width != header.width || height != header.height) {
        return fail(PublishFailure::Preflight);
    }
    if (header.producer_pid == 0u) {
        return fail(PublishFailure::Preflight);
    }
    if (clear.header.type != DK2M_COMMAND_CLEAR ||
        clear.header.size != sizeof(DK2MClearCommand)) {
        return fail(PublishFailure::Preflight);
    }
    if (!detail::baseValid(fitted)) {
        return fail(PublishFailure::Preflight);
    }
    if (inlineData == nullptr || inlineBytes == 0u) {
        return fail(PublishFailure::Preflight);
    }
    // Subtraction first: 16 MiB capacity minus the two fixed command headers
    // cannot underflow (capacity >> 224), so the comparison is overflow-safe.
    if (inlineBytes > static_cast<std::size_t>(DK2M_SLOT_CAPACITY) -
                      sizeof(DK2MClearCommand) - sizeof(DK2MCameraSetCommand)) {
        return fail(PublishFailure::Preflight);
    }
    if (commandCount == 0u ||
        commandCount > static_cast<std::uint32_t>(
            DK2M_SLOT_CAPACITY / sizeof(DK2MCommandHeader))) {
        return fail(PublishFailure::Preflight);
    }

    // ---- Live state: fitted is the constant camera base; composition is
    // the scalar CameraState fed to the EXISTING stepCamera (no custom
    // control math). Frame counters are bounded to 120 so frame/seq wrap
    // cannot occur (max per-slot sequence = 2*ceil(120/3) = 80 << UINT32_MAX).
    CameraState state{};                    // pan 0 / zoom 0 / not based
    DK2MCameraSetCommand composed;          // current camera command bytes
    std::memcpy(&composed, &fitted, sizeof composed); // frame 1 = base camera
    DK2MCameraSetCommand previousComposed;  // for cameraChanges diffing
    std::memcpy(&previousComposed, &composed, sizeof composed);

    // ---- Publish one COMPLETE packet (CLEAR + CAMERA + inline body, all 321
    // commands) into rotating slot (N-1) % DK2M_SLOT_COUNT under the frozen
    // seqlock: seq+1 (odd = mid-write) -> memcpy payloads -> stamp frame
    // metadata + zero timings -> seq+2 (even = complete) -> latest_slot ->
    // latest_frame, all release-ordered. Fresh slots are zeroed; odd slot
    // sequence observed at entry means a torn/stale slot = BadSlot.
const auto publishFrame = [&](std::uint32_t frameNumber, const DK2MCameraSetCommand& cam) noexcept -> bool {
    return publishCompletePacket(header, clear, cam, inlineData, inlineBytes, commandCount, width, height, frameNumber, report);
};

    // ---- Bounded CPU ack wait. consumer_frame means CPU copy ONLY, not GPU
    // done. Ack == current frame; ack > current frame = AckAhead. Absolute
    // overall deadline is always enforced and outranks the per-wait deadline.
const auto waitCpuAck = [&](std::uint32_t frameNumber, Clock::time_point ackDeadline) noexcept -> bool {
    return waitForCpuAck(header, frameNumber, overallDeadline, ackDeadline, report);
};

    // ---- Input + camera tick, run AFTER the previous frame's ack and the
    // bounded ~60Hz sleep. Existing helper semantics only: session-quadstable
    // snapshot via readStableInput, suppress-first host/session baseline,
    // held-key motion on identical even sequences, signed wrap-aware wheel and
    // staleness — all inside stepCamera against the FITTED constant base.
    // Snapshot failure or session churn keeps the CURRENT camera (no reset to
    // fitted). The stack snapshot never outlives this call.
    const auto stepInputAndCamera = [&]() noexcept -> bool {
        const std::uint32_t sessionBefore =
            __atomic_load_n(&header.consumer_session, __ATOMIC_ACQUIRE);
        DK2MInputState snapshot;
        const bool inputStable = readStableInput(header, snapshot);
        const std::uint32_t sessionAfter =
            __atomic_load_n(&header.consumer_session, __ATOMIC_ACQUIRE);

        if (!inputStable || sessionBefore != sessionAfter) {
            return true; // skip input processing, keep current camera
        }

        DK2MCameraSetCommand beforeCompose = composed; // diff basis
        if (!stepCamera(snapshot, sessionAfter, msSinceEntry(),
                        fitted, state, composed)) {
            return fail(PublishFailure::InputCamera);
        }

        // Accepted-step accounting: inputs/lastInputSequence/input-ack ONLY
        // after the actual accepted step.
        ++report.inputs;
        report.lastInputSequence = snapshot.sequence;
        __atomic_store_n(&header.input_ack_sequence, snapshot.sequence,
                         __ATOMIC_RELEASE);

        if (std::memcmp(beforeCompose.view_proj, composed.view_proj,
                        sizeof composed.view_proj) != 0) {
            ++report.cameraChanges;
        }
        return true;
    };

    // ---- Frame 1: publish immediately with the base (fitted) camera into
    // slot 0, then require the real CPU ack before anything else (the test
    // consumer writes synthetic input + the CPU copy ack; the baseline input
    // seq 2 — host actual pid, ACTIVE, keys NONE, wheel 1000 — arrives
    // BEFORE this ack, so frame 2 must base).
    if (!publishFrame(1u, composed)) {
        return false; // report.failure already set (BadSlot path)
    }
    if (!waitCpuAck(1u, firstAckDeadline)) {
        return false; // AckTimeout / TimeLimit / AckAhead recorded
    }

    // Live-publication window opens on the FIRST ack.
    const Clock::time_point activeEnd = Clock::now() + std::chrono::milliseconds(1800);

    // ---- Live loop: every iteration acks the PREVIOUS publication first
    // (including the final packet), then ~60Hz delay, input, camera, next
    // complete packet through the rotating 3 slots. Do not mutate
    // consumer_frame / consumer_session / host input here.
    std::uint32_t nextFrame = 2u;
    for (;;) {
        if (overallExpired()) {
            return fail(PublishFailure::TimeLimit);
        }

        // Termination: window closed or frame cap reached. Succeed only with
        // >=2 frames and the LAST published frame CPU-acked (loop invariant:
        // every published frame was acked before the next was published).
        if (report.frames >= 2u &&
            (report.frames >= kMaxFrames || Clock::now() >= activeEnd)) {
            if (report.lastAckFrame == report.frames) {
                report.failure = PublishFailure::None;
                return true;
            }
            // Not normal-success with an unacked last frame: ack it bounded.
            const Clock::time_point tailDeadline =
                std::min(activeEnd, overallDeadline);
            if (!waitCpuAck(report.frames, tailDeadline)) {
                return false;
            }
            report.failure = PublishFailure::None;
            return true;
        }

        // Bounded ~60Hz period after the previous ack, before acquiring new
        // input / publishing the next frame. No catch-up burst.
        std::this_thread::sleep_for(std::chrono::microseconds(kPeriodUs));
        if (overallExpired()) {
            return fail(PublishFailure::TimeLimit);
        }

        if (!stepInputAndCamera()) {
            return false; // InputCamera failure recorded
        }

        if (!publishFrame(nextFrame, composed)) {
            return false; // BadSlot failure recorded
        }

        const Clock::time_point ackDeadline = std::min(
            Clock::now() + std::chrono::milliseconds(750), overallDeadline);
        if (!waitCpuAck(nextFrame, ackDeadline)) {
            return false; // AckTimeout / TimeLimit / AckAhead recorded
        }
        ++nextFrame;
    }
}

} // namespace native_live_preview
