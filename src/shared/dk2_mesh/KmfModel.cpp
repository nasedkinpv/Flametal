#include "dk2_mesh/KmfModel.h"

#include "dk2_mesh/StaticKmfParser.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace dk2::native_mesh {
namespace {

float asFloat(std::uint32_t w) { float f; std::memcpy(&f, &w, 4); return f; }
std::uint32_t asWord(float f) { std::uint32_t w; std::memcpy(&w, &f, 4); return w; }

bool cstring(detail::Reader& r, std::string& out) {
    const std::size_t from = r.at;
    if (!r.string()) return false;
    out.assign(reinterpret_cast<const char*>(r.data + from), r.at - from - 1);
    return true;
}

// Chunks are written with their size patched in when they close.
struct Writer {
    std::vector<std::uint8_t>& b;
    void word(std::uint32_t v) { for (int k = 0; k < 4; ++k) b.push_back(std::uint8_t(v >> (8 * k))); }
    void half(std::uint32_t v) { b.push_back(std::uint8_t(v)); b.push_back(std::uint8_t(v >> 8)); }
    void text(const std::string& s) { b.insert(b.end(), s.begin(), s.end()); b.push_back(0); }
    std::size_t open(const char* tag) { const std::size_t at = b.size(); word(detail::tag(tag)); word(0); return at; }
    void close(std::size_t at) {
        const std::uint32_t size = std::uint32_t(b.size() - at);
        for (int k = 0; k < 4; ++k) b[at + 4 + std::size_t(k)] = std::uint8_t(size >> (8 * k));
    }
};

// The MATL chunk, as both kinds hold it.
bool readMaterials(detail::Reader& root, std::vector<KmfMaterial>& out, std::string& error) {
    auto matl = root.chunk("MATL");
    const std::uint32_t materials = matl.word();
    for (std::uint32_t i = 0; i < materials && matl.good; ++i) {
        auto rec = matl.chunk("MAT2");
        KmfMaterial m;
        std::uint32_t textures = 0;
        if (!cstring(rec, m.name) || (textures = rec.word(), !rec.good) || textures > rec.remaining()) { error = "bad material"; return false; }
        for (std::uint32_t t = 0; t < textures; ++t) {
            std::string name;
            if (!cstring(rec, name)) { error = "bad material texture"; return false; }
            m.textures.push_back(name);
        }
        m.flags = rec.word();
        m.floatWords = {rec.word(), rec.word()};
        if (!cstring(rec, m.environment) || !rec.done()) { error = "bad material tail"; return false; }
        out.push_back(std::move(m));
    }
    if (!matl.done()) { error = "bad materials"; return false; }
    return true;
}

void writeMaterials(Writer& w, const std::vector<KmfMaterial>& materials) {
    const std::size_t matl = w.open("MATL");
    w.word(std::uint32_t(materials.size()));
    for (const KmfMaterial& mat : materials) {
        const std::size_t rec = w.open("MAT2");
        w.text(mat.name);
        w.word(std::uint32_t(mat.textures.size()));
        for (const std::string& t : mat.textures) w.text(t);
        w.word(mat.flags);
        w.word(mat.floatWords[0]);
        w.word(mat.floatWords[1]);
        w.text(mat.environment);
        w.close(rec);
    }
    w.close(matl);
}

}  // namespace

bool readStaticKmf(const std::uint8_t* data, std::size_t size, KmfStaticModel& out, std::string& error) {
    out = KmfStaticModel{};
    detail::Reader root{data, 0, size};
    if (root.word() != detail::tag("KMSH") || root.word() != size || root.word() != 17) { error = "not a KMSH 17 file"; return false; }
    auto head = root.chunk("HEAD");
    if (head.word() != 1) { error = "not a static mesh (kind 1)"; return false; }
    out.headWord = head.word();
    if (!readMaterials(root, out.materials, error)) return false;
    auto mesh = root.chunk("MESH");
    auto mh = mesh.chunk("HEAD");
    if (!cstring(mh, out.name)) { error = "bad mesh head"; return false; }
    const std::uint32_t surfaces = mh.word(), points = mh.word();
    for (float& p : out.position) p = asFloat(mh.word());
    out.scale = asFloat(mh.word());
    if (mh.word() != 16 || !mh.done()) { error = "not 16 levels of detail"; return false; }
    auto ctrl = mesh.chunk("CTRL");
    const std::uint32_t controls = ctrl.word();
    for (std::uint32_t i = 0; i < controls && ctrl.good; ++i) out.controls.push_back({ctrl.word(), ctrl.word()});
    auto sprs = mesh.chunk("SPRS");
    std::vector<detail::SurfaceHead> heads;
    for (std::uint32_t i = 0; i < surfaces && sprs.good; ++i) {
        auto sh = sprs.chunk("SPHD");
        heads.push_back(detail::readSurfaceHead(sh));
    }
    for (std::uint32_t i = 0; i < surfaces && sprs.good; ++i) {
        auto pay = sprs.chunk("SPRS");
        KmfSurface s;
        s.material = pay.word();
        s.factorWord = heads[i].surfaceFactorWord;
        for (std::size_t lod = 0; lod < 16; ++lod)
            for (std::uint32_t k = 0; k < heads[i].triangleCounts[lod] * 3 && pay.good; ++k) s.lods[lod].push_back(pay.byte());
        for (std::uint32_t k = 0; k < heads[i].extendedVertexCount && pay.good; ++k) {
            KmfVertex v;
            v.point = std::uint16_t(pay.shortWord());
            const std::uint32_t uv = pay.word();
            v.u = std::uint16_t(uv & 0xFFFF);
            v.v = std::uint16_t(uv >> 16);
            for (float& n : v.normal) n = asFloat(pay.word());
            s.vertices.push_back(v);
        }
        if (!pay.done()) { error = "bad surface"; return false; }
        out.surfaces.push_back(std::move(s));
    }
    auto geom = mesh.chunk("GEOM");
    for (std::uint32_t i = 0; i < points && geom.good; ++i) out.points.push_back({asFloat(geom.word()), asFloat(geom.word()), asFloat(geom.word())});
    if (!geom.done() || !sprs.done() || !mesh.done() || !root.done() || !root.good) { error = "bad framing"; return false; }
    return true;
}

bool writeStaticKmf(const KmfStaticModel& m, std::vector<std::uint8_t>& out, std::string& error) {
    if (m.materials.empty() || m.materials.size() > 16) { error = "1..16 materials"; return false; }
    if (m.surfaces.empty() || m.points.empty() || m.points.size() > 0xFFFF) { error = "surfaces and 1..65535 points needed"; return false; }
    for (const KmfSurface& s : m.surfaces) {
        if (s.material >= m.materials.size() || s.vertices.empty() || s.vertices.size() > 256) { error = "a surface has a material and 1..256 vertices"; return false; }
        for (const KmfVertex& v : s.vertices) if (v.point >= m.points.size()) { error = "a vertex's point is out of range"; return false; }
        for (const auto& lod : s.lods) {
            if (lod.size() % 3 != 0) { error = "triangles are index triples"; return false; }
            for (const std::uint8_t i : lod) if (i >= s.vertices.size()) { error = "an index is out of range"; return false; }
        }
    }
    out.clear();
    Writer w{out};
    w.word(detail::tag("KMSH"));
    w.word(0);  // the file's size, below
    w.word(17);
    const std::size_t head = w.open("HEAD");
    w.word(1);
    w.word(m.headWord);
    w.close(head);
    writeMaterials(w, m.materials);
    const std::size_t mesh = w.open("MESH");
    const std::size_t mh = w.open("HEAD");
    w.text(m.name);
    w.word(std::uint32_t(m.surfaces.size()));
    w.word(std::uint32_t(m.points.size()));
    for (const float p : m.position) w.word(asWord(p));
    w.word(asWord(m.scale));
    w.word(16);
    w.close(mh);
    const std::size_t ctrl = w.open("CTRL");
    w.word(std::uint32_t(m.controls.size()));
    for (const auto& c : m.controls) { w.word(c[0]); w.word(c[1]); }
    w.close(ctrl);
    const std::size_t sprs = w.open("SPRS");
    for (const KmfSurface& s : m.surfaces) {
        const std::size_t sh = w.open("SPHD");
        for (const auto& lod : s.lods) w.word(std::uint32_t(lod.size() / 3));
        w.word(std::uint32_t(s.vertices.size()));
        w.word(s.factorWord);
        w.close(sh);
    }
    for (const KmfSurface& s : m.surfaces) {
        const std::size_t pay = w.open("SPRS");
        w.word(s.material);
        for (const auto& lod : s.lods) out.insert(out.end(), lod.begin(), lod.end());
        for (const KmfVertex& v : s.vertices) {
            w.half(v.point);
            w.word(std::uint32_t(v.u) | std::uint32_t(v.v) << 16);
            for (const float n : v.normal) w.word(asWord(n));
        }
        w.close(pay);
    }
    w.close(sprs);
    const std::size_t geom = w.open("GEOM");
    for (const auto& p : m.points) for (const float c : p) w.word(asWord(c));
    w.close(geom);
    w.close(mesh);
    const std::uint32_t size = std::uint32_t(out.size());
    for (int k = 0; k < 4; ++k) out[4 + std::size_t(k)] = std::uint8_t(size >> (8 * k));
    return true;
}

bool readAnimatedKmf(const std::uint8_t* data, std::size_t size, KmfAnimatedModel& out, std::string& error) {
    out = KmfAnimatedModel{};
    detail::Reader root{data, 0, size};
    if (root.word() != detail::tag("KMSH") || root.word() != size || root.word() != 17) { error = "not a KMSH 17 file"; return false; }
    auto head = root.chunk("HEAD");
    if (head.word() != 2) { error = "not an animated mesh (kind 2)"; return false; }
    out.headWord = head.word();
    if (!readMaterials(root, out.materials, error)) return false;
    auto anim = root.chunk("ANIM");
    auto ah = anim.chunk("HEAD");
    if (!cstring(ah, out.name)) { error = "bad anim head"; return false; }
    const std::uint32_t surfaces = ah.word();
    out.frames = ah.word();
    out.points = ah.word();
    const std::uint32_t keys = ah.word();
    out.loopWord = ah.word();
    for (float& p : out.position) p = asFloat(ah.word());
    out.scale = asFloat(ah.word());
    out.extent = asFloat(ah.word());
    if (ah.word() != 16 || !ah.done()) { error = "not 16 levels of detail"; return false; }
    if (anim.remaining() >= 8 && detail::Reader{anim}.word() == detail::tag("CTRL")) {
        auto ctrl = anim.chunk("CTRL");
        const std::uint32_t controls = ctrl.word();
        for (std::uint32_t i = 0; i < controls && ctrl.good; ++i) out.controls.push_back({ctrl.word(), ctrl.word()});
        if (!ctrl.done()) { error = "bad controls"; return false; }
        out.hasControls = true;
    }
    auto sprs = anim.chunk("SPRS");
    std::vector<detail::SurfaceHead> heads;
    for (std::uint32_t i = 0; i < surfaces && sprs.good; ++i) {
        auto sh = sprs.chunk("SPHD");
        heads.push_back(detail::readSurfaceHead(sh));
        if (!sh.done()) { error = "bad surface head"; return false; }
    }
    for (std::uint32_t i = 0; i < surfaces && sprs.good; ++i) {
        auto pay = sprs.chunk("SPRS");
        KmfSurface s;
        s.material = pay.word();
        s.factorWord = heads[i].surfaceFactorWord;
        auto poly = pay.chunk("POLY");
        for (std::size_t lod = 0; lod < 16; ++lod)
            for (std::uint32_t k = 0; k < heads[i].triangleCounts[lod] * 3 && poly.good; ++k) s.lods[lod].push_back(poly.byte());
        auto vert = pay.chunk("VERT");
        for (std::uint32_t k = 0; k < heads[i].extendedVertexCount && vert.good; ++k) {  // UV, normal, point: not the static order
            KmfVertex v;
            const std::uint32_t uv = vert.word();
            v.u = std::uint16_t(uv & 0xFFFF);
            v.v = std::uint16_t(uv >> 16);
            for (float& n : v.normal) n = asFloat(vert.word());
            v.point = std::uint16_t(vert.shortWord());
            s.vertices.push_back(v);
        }
        if (!poly.done() || !vert.done() || !pay.done()) { error = "bad surface"; return false; }
        out.surfaces.push_back(std::move(s));
    }
    const std::size_t blocks = out.frames ? (out.frames - 1) / 128 + 1 : 0;
    auto itab = sprs.chunk("ITAB");
    for (std::size_t i = 0; i < blocks * out.points && itab.good; ++i) out.blockKeys.push_back(itab.word());
    auto geom = sprs.chunk("GEOM");
    for (std::uint32_t i = 0; i < keys && geom.good; ++i) {
        KmfAnimKey k;
        k.packed = geom.word();
        k.frame = geom.byte();
        out.keys.push_back(k);
    }
    auto vgeo = sprs.chunk("VGEO");
    for (std::size_t i = 0; i < std::size_t(out.frames) * out.points && vgeo.good; ++i) out.frameKeys.push_back(vgeo.byte());
    if (!itab.done() || !geom.done() || !vgeo.done() || !sprs.done() || !anim.done() || !root.done() || !root.good) {
        error = "bad framing";
        return false;
    }
    return true;
}

bool writeAnimatedKmf(const KmfAnimatedModel& m, std::vector<std::uint8_t>& out, std::string& error) {
    if (m.materials.empty() || m.materials.size() > 16) { error = "1..16 materials"; return false; }
    if (m.surfaces.empty() || m.points == 0 || m.points > 0xFFFF || m.frames < 2) { error = "surfaces, 1..65535 points and 2 frames needed"; return false; }
    for (const KmfSurface& s : m.surfaces) {
        if (s.material >= m.materials.size() || s.vertices.empty() || s.vertices.size() > 256) { error = "a surface has a material and 1..256 vertices"; return false; }
        for (const KmfVertex& v : s.vertices) if (v.point >= m.points) { error = "a vertex's point is out of range"; return false; }
        for (const auto& lod : s.lods) {
            if (lod.size() % 3 != 0) { error = "triangles are index triples"; return false; }
            for (const std::uint8_t i : lod) if (i >= s.vertices.size()) { error = "an index is out of range"; return false; }
        }
    }
    if (m.blockKeys.size() != ((m.frames - 1) / 128 + 1) * std::size_t(m.points) || m.frameKeys.size() != std::size_t(m.frames) * m.points ||
        m.keys.empty()) {
        error = "the key tables do not match the frames and points";
        return false;
    }
    for (const std::uint32_t k : m.blockKeys) if (k >= m.keys.size()) { error = "a block's first key is out of range"; return false; }
    out.clear();
    Writer w{out};
    w.word(detail::tag("KMSH"));
    w.word(0);  // the file's size, below
    w.word(17);
    const std::size_t head = w.open("HEAD");
    w.word(2);
    w.word(m.headWord);
    w.close(head);
    writeMaterials(w, m.materials);
    const std::size_t anim = w.open("ANIM");
    const std::size_t ah = w.open("HEAD");
    w.text(m.name);
    w.word(std::uint32_t(m.surfaces.size()));
    w.word(m.frames);
    w.word(m.points);
    w.word(std::uint32_t(m.keys.size()));
    w.word(m.loopWord);
    for (const float p : m.position) w.word(asWord(p));
    w.word(asWord(m.scale));
    w.word(asWord(m.extent));
    w.word(16);
    w.close(ah);
    if (m.hasControls) {
        const std::size_t ctrl = w.open("CTRL");
        w.word(std::uint32_t(m.controls.size()));
        for (const auto& c : m.controls) { w.word(c[0]); w.word(c[1]); }
        w.close(ctrl);
    }
    const std::size_t sprs = w.open("SPRS");
    for (const KmfSurface& s : m.surfaces) {
        const std::size_t sh = w.open("SPHD");
        for (const auto& lod : s.lods) w.word(std::uint32_t(lod.size() / 3));
        w.word(std::uint32_t(s.vertices.size()));
        w.word(s.factorWord);
        w.close(sh);
    }
    for (const KmfSurface& s : m.surfaces) {
        const std::size_t pay = w.open("SPRS");
        w.word(s.material);
        const std::size_t poly = w.open("POLY");
        for (const auto& lod : s.lods) out.insert(out.end(), lod.begin(), lod.end());
        w.close(poly);
        const std::size_t vert = w.open("VERT");
        for (const KmfVertex& v : s.vertices) {
            w.word(std::uint32_t(v.u) | std::uint32_t(v.v) << 16);
            for (const float n : v.normal) w.word(asWord(n));
            w.half(v.point);
        }
        w.close(vert);
        w.close(pay);
    }
    const std::size_t itab = w.open("ITAB");
    for (const std::uint32_t k : m.blockKeys) w.word(k);
    w.close(itab);
    const std::size_t geom = w.open("GEOM");
    for (const KmfAnimKey& k : m.keys) { w.word(k.packed); out.push_back(k.frame); }
    w.close(geom);
    const std::size_t vgeo = w.open("VGEO");
    out.insert(out.end(), m.frameKeys.begin(), m.frameKeys.end());
    w.close(vgeo);
    w.close(sprs);
    w.close(anim);
    const std::uint32_t size = std::uint32_t(out.size());
    for (int k = 0; k < 4; ++k) out[4 + std::size_t(k)] = std::uint8_t(size >> (8 * k));
    return true;
}

namespace {

std::array<int, 3> fields(std::uint32_t packed) {
    return {int(packed >> 20 & 0x3FF) - 512, int(packed >> 10 & 0x3FF) - 512, int(packed & 0x3FF) - 512};
}

// A key's position, in the decoder's arithmetic (AnimatedKmfFrame.cpp evalVtx): the extent times
// 0x3B004020 (512/511 x 2^-9 as a binary32) per axis - the x and y factors differ from it by powers
// of two only, so one step gives the same bits.
std::array<float, 3> keyPosition(const KmfAnimatedModel& m, std::uint32_t packed) {
    const float step = float(double(m.extent) * double(asFloat(0x3B004020u)));
    const auto f = fields(packed);
    return {float(double(f[0]) * double(step)), float(double(f[1]) * double(step)), float(double(f[2]) * double(step))};
}

}  // namespace

bool animatedKmfPositions(const KmfAnimatedModel& m, KmfFramePositions& out, std::string& error) {
    if (m.frames < 2) { error = "an animation has at least 2 frames"; return false; }
    out.assign(m.frames, std::vector<std::array<float, 3>>(m.points));
    const std::size_t blocks = (m.frames - 1) / 128 + 1;
    if (m.blockKeys.size() != blocks * m.points || m.frameKeys.size() != std::size_t(m.frames) * m.points) {
        error = "the key tables do not match the frames and points";
        return false;
    }
    for (std::uint32_t fi = 0; fi < m.frames; ++fi) {
        const std::size_t block = fi >> 7;
        const std::uint32_t local = fi - std::uint32_t(block) * 128;
        for (std::uint32_t p = 0; p < m.points; ++p) {
            const std::size_t k = std::size_t(m.blockKeys[block * m.points + p]) + m.frameKeys[std::size_t(p) * m.frames + fi];
            if (k >= m.keys.size()) { error = "a frame's key is out of range"; return false; }
            const KmfAnimKey& k0 = m.keys[k];
            const auto p0 = keyPosition(m, k0.packed);
            if (k0.frame == local) { out[fi][p] = p0; continue; }  // the last stored frame has no key after it
            if (k + 1 >= m.keys.size() || k0.frame > local || m.keys[k + 1].frame <= local) { error = "a frame is not between its keys"; return false; }
            const KmfAnimKey& k1 = m.keys[k + 1];
            const auto p1 = keyPosition(m, k1.packed);
            const double alpha = double(float(1.0 / double(k1.frame - k0.frame))) * (double(fi) - double(block * 128 + k0.frame));
            for (int c = 0; c < 3; ++c) out[fi][p][std::size_t(c)] = float((double(p1[std::size_t(c)]) - double(p0[std::size_t(c)])) * alpha + double(p0[std::size_t(c)]));
        }
    }
    return true;
}

bool animatedKmfFromPositions(const KmfAnimatedModel& base, const KmfFramePositions& positions, KmfAnimatedModel& out, std::string& error) {
    if (positions.size() < 2) { error = "an animation needs at least 2 frames"; return false; }
    for (const auto& frame : positions)
        if (frame.size() != base.points) { error = "every frame needs the base's " + std::to_string(base.points) + " points"; return false; }
    out = base;
    out.frames = std::uint32_t(positions.size());
    out.keys.clear();
    out.blockKeys.clear();
    out.frameKeys.assign(std::size_t(out.frames) * out.points, 0);
    // The extent is the largest coordinate, so the fields use the whole -511..511 (as the game's files do).
    float extent = 0;
    for (const auto& frame : positions)
        for (const auto& p : frame)
            for (const float c : p) {
                if (!std::isfinite(c)) { error = "a position is not finite"; return false; }
                extent = std::max(extent, std::fabs(c));
            }
    out.extent = extent > 0 ? extent : 1.0f;
    const double perUnit = 511.0 / double(out.extent);
    std::vector<std::array<int, 3>> q(positions.size());     // one point's fields over the frames
    std::vector<std::array<double, 3>> r(positions.size());  // ... and its positions in field units, unrounded
    const std::size_t blocks = (out.frames - 1) / 128 + 1;
    out.blockKeys.resize(blocks * out.points);
    for (std::size_t block = 0; block < blocks; ++block) {
        // A block holds keys at frames 0..128 of its own: its last key is the next block's first.
        const std::uint32_t first = std::uint32_t(block) * 128, last = std::min(out.frames - 1, first + 128);
        for (std::uint32_t p = 0; p < out.points; ++p) {
            for (std::uint32_t fi = first; fi <= last; ++fi)
                for (std::size_t c = 0; c < 3; ++c) {
                    r[fi][c] = double(positions[fi][p][c]) * perUnit;
                    q[fi][c] = std::clamp(int(std::lround(r[fi][c])), -511, 511);
                }
            out.blockKeys[block * out.points + p] = std::uint32_t(out.keys.size());
            const std::size_t startKey = out.keys.size();
            const auto addKey = [&](std::uint32_t fi) {
                const auto& f = q[fi];
                out.keys.push_back({std::uint32_t(f[0] + 512) << 20 | std::uint32_t(f[1] + 512) << 10 | std::uint32_t(f[2] + 512),
                                    std::uint8_t(fi - first)});
            };
            // Greedy: a key's segment runs as far as the frames in it stay within half a step of the
            // straight line between its (rounded) ends - so every frame decodes within half a step.
            addKey(first);
            std::uint32_t from = first;
            while (from < last) {
                std::uint32_t to = from + 1;
                for (std::uint32_t next = from + 2; next <= last; ++next) {
                    bool straight = true;
                    for (std::uint32_t fi = from + 1; fi < next && straight; ++fi) {
                        const double a = double(fi - from) / double(next - from);
                        for (std::size_t c = 0; c < 3; ++c)
                            if (std::fabs(q[from][c] + (q[next][c] - q[from][c]) * a - r[fi][c]) > 0.5) straight = false;
                    }
                    if (!straight) break;
                    to = next;
                }
                for (std::uint32_t fi = from; fi < to; ++fi)
                    out.frameKeys[std::size_t(p) * out.frames + fi] = std::uint8_t(out.keys.size() - 1 - startKey);
                addKey(to);
                from = to;
            }
            if (last == out.frames - 1)  // the last stored frame points at its own key
                out.frameKeys[std::size_t(p) * out.frames + last] = std::uint8_t(out.keys.size() - 1 - startKey);
        }
    }
    return true;
}

}  // namespace dk2::native_mesh
