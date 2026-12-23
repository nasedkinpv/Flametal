#pragma once
#include "MapPick.h"
#include <vector>

namespace native_game::picking {
// Offsets into WorldStream's own most recently emitted meshes, never pointers
// into a growing vector. Only the bounds and ID are retained, not a mesh copy.
struct BodySpan {
    std::uint32_t id;
    std::size_t begin, end;
    Vec lo, hi;
};
template <class T> inline T read(const std::uint8_t* p) {
    T v;
    std::memcpy(&v, p, sizeof v);
    return v;
}
inline Vec pos(const DK2MMeshVertex& v) { return {v.px, v.py, v.pz}; }
inline BodySpan bounds(std::uint32_t id, const std::vector<std::uint8_t>& bytes, std::size_t begin, std::size_t end = std::numeric_limits<std::size_t>::max()) {
    const double inf = std::numeric_limits<double>::infinity();
    BodySpan b{id, begin, std::min(end, bytes.size()), {inf, inf, inf}, {-inf, -inf, -inf}};
    for (auto off = begin; off < b.end;) {
        if (read<DK2MCommandHeader>(bytes.data() + off).type == DK2M_COMMAND_DRAW_CLIP) {  // posed by the GPU: its own box
            const auto c = read<DK2MDrawClipCommand>(bytes.data() + off);
            b.lo = {std::min<double>(b.lo.x, c.lo[0]), std::min<double>(b.lo.y, c.lo[1]), std::min<double>(b.lo.z, c.lo[2])};
            b.hi = {std::max<double>(b.hi.x, c.hi[0]), std::max<double>(b.hi.y, c.hi[1]), std::max<double>(b.hi.z, c.hi[2])};
            off += c.header.size;
            continue;
        }
        const auto d = read<DK2MDrawMeshInlineCommand>(bytes.data() + off);
        const auto* verts = bytes.data() + off + sizeof d;
        for (unsigned i = 0; i < d.vertex_count; ++i) {
            const auto p = pos(read<DK2MMeshVertex>(verts + i * sizeof(DK2MMeshVertex)));
            b.lo = {std::min(b.lo.x, p.x), std::min(b.lo.y, p.y), std::min(b.lo.z, p.z)};
            b.hi = {std::max(b.hi.x, p.x), std::max(b.hi.y, p.y), std::max(b.hi.z, p.z)};
        }
        off += d.header.size;
    }
    return b;
}
inline bool overlaps(const Ray& r, const BodySpan& b, double limit) {
    double enter = r.minT, exit = limit;
    auto axis = [&](double origin, double dir, double lo, double hi) {
        if (dir == 0) return lo <= origin && origin <= hi;
        double a = (lo - origin) / dir, c = (hi - origin) / dir;
        if (a > c) std::swap(a, c);
        enter = std::max(enter, a);
        exit = std::min(exit, c);
        return enter <= exit;
    };
    return axis(r.origin.x, r.dir.x, b.lo.x, b.hi.x) && axis(r.origin.y, r.dir.y, b.lo.y, b.hi.y) && axis(r.origin.z, r.dir.z, b.lo.z, b.hi.z);
}
// `pose`: a draw posed by the GPU (DK2MDrawClipCommand) as the inline draw it stands for, appended
// to a scratch buffer (CreatureModels::poseClip) - only for the bodies the ray's box test lets through.
template <class Alpha, class Pose>
std::uint32_t body(const Ray& r, double limit, const std::vector<BodySpan>& bodies, const std::uint8_t* stream, Alpha alpha, Pose pose) {
    std::uint32_t id = 0;
    std::vector<std::uint8_t> posed;
    for (const auto& b : bodies) {
        if (!overlaps(r, b, limit)) continue;
        for (auto off = b.begin; off < b.end;) {
            const std::uint8_t* at = stream + off;
            if (read<DK2MCommandHeader>(at).size < sizeof(DK2MCommandHeader)) break;  // not a command: nothing to walk on by
            if (read<DK2MCommandHeader>(at).type == DK2M_COMMAND_DRAW_CLIP) {
                off += read<DK2MCommandHeader>(at).size;
                posed.clear();
                if (!pose(at, posed)) continue;
                at = posed.data();
            } else {
                off += read<DK2MCommandHeader>(at).size;
            }
            const auto d = read<DK2MDrawMeshInlineCommand>(at);
            const auto* verts = at + sizeof d;
            const auto* indices = verts + d.vertex_count * sizeof(DK2MMeshVertex);
            auto vertex = [&](unsigned i) {
                return read<DK2MMeshVertex>(verts + read<std::uint16_t>(indices + i * 2) * sizeof(DK2MMeshVertex));
            };
            for (unsigned i = 0; i + 2 < d.index_count; i += 3) {
                const auto a = vertex(i), v = vertex(i + 1), w = vertex(i + 2);
                double t, u, h;
                if (!triangle(r, pos(a), pos(v), pos(w), limit, t, u, h, d.flags & (DK2M_DRAW_MESH_ALPHA_BLEND | DK2M_DRAW_MESH_ADDITIVE)))
                    continue;
                if ((d.flags & DK2M_DRAW_MESH_ALPHA_TEST) &&
                    alpha(d.texture_id, a.u + u * (v.u - a.u) + h * (w.u - a.u), a.v + u * (v.v - a.v) + h * (w.v - a.v)) < 0.5)
                    continue;
                id = b.id;
                limit = t;
            }
        }
    }
    return id;
}
// A stream with inline draws only.
template <class Alpha>
std::uint32_t body(const Ray& r, double limit, const std::vector<BodySpan>& bodies, const std::uint8_t* stream, Alpha alpha) {
    return body(r, limit, bodies, stream, alpha, [](const std::uint8_t*, std::vector<std::uint8_t>&) { return false; });
}
} // namespace native_game::picking
