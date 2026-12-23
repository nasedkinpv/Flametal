#pragma once

#include "../native_frontend/NativeInteractiveSelection.h"
#include <algorithm>
#include <limits>

namespace native_game::picking {

struct Vec {
    double x, y, z;
};
inline Vec operator-(Vec a, Vec b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
inline Vec cross(Vec a, Vec b) { return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; }
inline double dot(Vec a, Vec b) { return a.x * b.x + a.y * b.y + a.z * b.z; }

// Parameter t is in tile heights: 0 at the block tops, 1 at the floor.
// minT excludes points behind the perspective eye (a tall model can have t < 0).
struct Ray {
    Vec origin, dir;
    double minT;
};
inline bool ray(const DK2MCameraSetCommand& camera, float u, float v, Ray& r) {
    double x, y, fx, fy;
    if (!native_interactive_selection::pickPlane(camera, u, v, -2, x, y) || !native_interactive_selection::pickFloor(camera, u, v, fx, fy))
        return false;
    r.origin = {x, y, -2};
    r.dir = {fx - x, fy - y, 1};
    const auto* m = camera.view_proj;
    const double dw = dot(r.dir, {m[3], m[7], m[11]});
    if (!(dw > 0)) return false;
    r.minT = -(dot(r.origin, {m[3], m[7], m[11]}) + m[15]) / dw;
    return true;
}

struct TileHit {
    int x = -1, y = -1;
    double t = std::numeric_limits<double>::infinity();
    bool block = false;
};
// Amanatides & Woo, restricted to the finite slab between roofs and floor.
// At a corner, enter the diagonal cell; a zero-width edge touch is not a face.
template <class Solid> TileHit terrain(const Ray& r, int width, int height, Solid solid) {
    // Clip before converting to tile indices (the camera can pan off the map).
    double enter = 0, exit = 1;
    const auto clip = [&](double p, double d, int extent) {
        if (d == 0) return p >= 0 && p < extent;
        double a = -p / d, b = (extent - p) / d;
        if (a > b) std::swap(a, b);
        enter = std::max(enter, a);
        exit = std::min(exit, b);
        return enter <= exit;
    };
    if (width <= 0 || height <= 0 || !clip(r.origin.x, r.dir.x, width) || !clip(r.origin.y, r.dir.y, height)) return {};
    const double fx = r.origin.x + r.dir.x, fy = r.origin.y + r.dir.y;
    int x = std::clamp(int(std::floor(r.origin.x + enter * r.dir.x)), 0, width - 1);
    int y = std::clamp(int(std::floor(r.origin.y + enter * r.dir.y)), 0, height - 1);
    const int sx = (r.dir.x > 0) - (r.dir.x < 0), sy = (r.dir.y > 0) - (r.dir.y < 0);
    const double inf = std::numeric_limits<double>::infinity();
    const double dx = sx ? 1 / std::abs(r.dir.x) : inf, dy = sy ? 1 / std::abs(r.dir.y) : inf;
    double nx = sx ? (x + (sx > 0) - r.origin.x) / r.dir.x : inf;
    double ny = sy ? (y + (sy > 0) - r.origin.y) / r.dir.y : inf;
    for (double t = enter; t < exit;) {
        const double next = std::min(nx, ny);
        if (next > t && x >= 0 && y >= 0 && x < width && y < height && solid(x, y)) return {x, y, t, true};
        if (next >= exit) break;
        if (nx <= next) {
            x += sx;
            nx += dx;
        }
        if (ny <= next) {
            y += sy;
            ny += dy;
        }
        t = next;
    }
    if (fx < 0 || fy < 0 || fx >= width || fy >= height) return {};
    return {int(std::floor(fx)), int(std::floor(fy)), 1, false};
}

// Möller–Trumbore; barycentrics also locate the sampled material UV.
inline bool triangle(const Ray& ray, Vec a, Vec b, Vec c, double limit, double& t, double& u, double& v, bool twoSided) {
    const Vec e = b - a, f = c - a, p = cross(ray.dir, f), s = ray.origin - a;
    const double det = dot(e, p);
    // Clockwise front faces in this negative-Z-up world (top face normal +Z).
    if (twoSided ? std::abs(det) < 1e-12 : det >= -1e-12) return false;
    u = dot(s, p) / det;
    if (u < 0 || u > 1) return false;
    const Vec q = cross(s, e);
    v = dot(ray.dir, q) / det;
    t = dot(f, q) / det;
    return v >= 0 && u + v <= 1 && t > ray.minT && t < limit;
}
} // namespace native_game::picking
