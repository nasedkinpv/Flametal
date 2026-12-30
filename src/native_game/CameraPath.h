#pragma once
// The original's camera paths (Data/Paths.WAD, EnginePath<N>.KCS): a count, then a frame of
// fourteen floats a thirtieth of a second -
//   0-2   the eye, in tiles from the path's origin (an action point's centre), z negative up
//   3-5   the camera's right, 6-8 its down, 9-11 its forward (unit vectors; right x down = forward:
//         the classic x-right, y-down, z-forward camera)
//   12    the field of view in radians   13  not used here
// The developers' own list of the paths is in the archive (Engine Path Info.txt.txt): 0-3 a level's
// start, 50-66 the creatures' introductions, 100-101 the end of a level, 150 the heart's explosion,
// 201-222 the levels' entrances, 230-232 a turn about a point, and the 3D front end's - 250 its
// introduction, 274 the still view at its entry, 251/252 entry to the table and back, 253/254 the
// table to the first right and back, 256-258 the second right, 259-261 the first left, 262-264 the
// second left, 265/266 the credits' view, 267-270 My Pet Dungeon's table, 271-273 the first right.
// The axes were settled from the files themselves: with 9-11 as forward a level's opening path ends
// on the game's own view of the heart (some 50 degrees down), and 3-5 is exactly forward x up.
// INFERRED: field 12 as the horizontal field of view of the original's 4:3 screen (its range,
// 0.5 to 1.2, fits nothing else of a camera; the vertical one follows by the 4:3 shape).
#include "../native_frontend/NativeWorldCamera.h"

#include "dk2_archive/WadResource.h"

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

namespace native_game::camera_path {

struct Pose {
    double eye[3] = {0, 0, 0}, right[3] = {1, 0, 0}, down[3] = {0, 0, 1}, forward[3] = {0, 1, 0};
    double fov = 1.0;  // radians, horizontal on 4:3
};

// A path's heights are from the floor (as OpenKeeper has it: its sweeps start a floor's height up),
// which in this world's units is one above zero, up being negative.
inline constexpr double kFloor = -1.0;

inline std::size_t frames(const std::vector<float>& path) { return path.size() / 14; }

// A path's frames out of Paths.WAD's bytes (EnginePath<id>.KCS: the count, twelve bytes, the frames); empty without it.
inline std::vector<float> load(const std::vector<std::uint8_t>& wad, std::uint32_t id) {
    const std::string name = "EnginePath" + std::to_string(id) + ".KCS";
    if (wad.empty()) return {};
    const auto r = dk2::native_archive::acquireWadResource(wad.data(), wad.size(), name.c_str(), name.size(), 4u << 20);
    if (r.status != dk2::native_archive::WadResourceStatus::Acquired || r.resource.bytes.size() < 16) return {};
    const std::vector<std::uint8_t>& b = r.resource.bytes;
    std::uint32_t count = 0;
    std::memcpy(&count, b.data(), 4);
    if (count == 0 || b.size() < 16 + std::size_t(count) * 56) return {};
    std::vector<float> out(std::size_t(count) * 14);
    std::memcpy(out.data(), b.data() + 16, out.size() * 4);
    return out;
}

// The pose at `frame` (fractions between two frames), `originX`, `originY` added to the eye.
inline bool pose(const std::vector<float>& path, double frame, double originX, double originY, Pose& out) {
    const std::size_t n = frames(path);
    if (n == 0) return false;
    const double f = std::fmin(std::fmax(frame, 0.0), double(n - 1));
    const std::size_t a = std::size_t(f), b = a + 1 < n ? a + 1 : a;
    const double t = f - double(a);
    const float* p = path.data() + a * 14;
    const float* q = path.data() + b * 14;
    const auto mix = [&](int i) { return double(p[i]) + (double(q[i]) - double(p[i])) * t; };
    const auto unit = [](double* v) {
        const double l = std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
        if (!(l > 1e-9)) return false;
        for (int i = 0; i < 3; ++i) v[i] /= l;
        return true;
    };
    // The eye's x is the map's, as read (the other way about Level5's and Level14's openings fly off the map),
    // but the axes' x runs against it. Measured: as read, a "turn about a point" (230-234) turns about a place
    // ten tiles beside it and the creatures' introductions (50-66) look 11 to 95 degrees past the creature;
    // turned, the first stay within a tile of their point and the second mostly within 5 to 25 degrees. So
    // the original has them: level 1's opening keeps the heart in the middle, then Lord Antonius.
    out.eye[0] = originX + mix(0);
    out.eye[1] = mix(1) + originY;
    out.eye[2] = mix(2) + kFloor;
    for (int i = 0; i < 3; ++i) { out.right[i] = mix(3 + i); out.down[i] = mix(6 + i); out.forward[i] = mix(9 + i); }
    out.down[0] = -out.down[0];
    out.forward[0] = -out.forward[0];
    out.right[1] = -out.right[1];  // (and the picture is not mirrored: right stays right)
    out.right[2] = -out.right[2];
    out.fov = mix(12);
    return unit(out.right) && unit(out.down) && unit(out.forward) && std::isfinite(out.fov);
}

// The frame's camera for a view `width` x `height`: the pose's axes, its field of view kept as
// the original's vertical one (the picture then shows the same height of the scene on any shape).
inline bool compose(const Pose& p, std::uint32_t width, std::uint32_t height, DK2MCameraSetCommand& out) {
    DK2MCameraSetCommand c{};
    // The depth terms and header are the world camera's own; only the axes and the lens differ.
    if (!native_world_camera::composeLookAt(p.eye[0], p.eye[1], p.eye[2], p.eye[0] + 1.0, p.eye[1], p.eye[2] + 0.5, width, height, c)) return false;
    const double fov = std::fmin(std::fmax(p.fov, 0.2), 2.6);
    const double proj = 1.0 / (std::tan(fov * 0.5) * 0.75), projX = proj * double(height) / double(width);
    const double* r = p.right;
    const double* f = p.forward;
    const double u[3] = {-p.down[0], -p.down[1], -p.down[2]};
    const double dotR = r[0] * p.eye[0] + r[1] * p.eye[1] + r[2] * p.eye[2], dotU = u[0] * p.eye[0] + u[1] * p.eye[1] + u[2] * p.eye[2],
                 dotF = f[0] * p.eye[0] + f[1] * p.eye[1] + f[2] * p.eye[2];
    for (int i = 0; i < 3; ++i) {  // column-major: (row, column) at row + 4 * column
        c.view_proj[0 + 4 * i] = float(r[i] * projX);
        c.view_proj[1 + 4 * i] = float(u[i] * proj);
        c.view_proj[2 + 4 * i] = float(f[i]);
        c.view_proj[3 + 4 * i] = float(f[i]);
    }
    c.view_proj[12] = float(-dotR * projX);
    c.view_proj[13] = float(-dotU * proj);
    c.view_proj[14] = float(-dotF);
    c.view_proj[15] = float(-dotF);
    for (const float v : c.view_proj) if (!std::isfinite(v)) return false;
    out = c;
    return true;
}

}  // namespace native_game::camera_path
