// kmf_tool: KMF meshes for mods (src/shared/dk2_mesh/KmfModel.h).
//   kmf_tool roundtrip <game dir>                  every static and animated mesh of Meshes.WAD read
//                                                  and written back; the bytes must match (the
//                                                  writers' check); every animation also re-encoded
//                                                  from its decoded frames, within half a step
//   kmf_tool list <game dir> [prefix]              the WAD's meshes (animated ones marked)
//   kmf_tool info <game dir> <member>              a mesh's materials (textures, flags), surfaces;
//                                                  an animated one's frames, points, keys
//   kmf_tool to-obj <game dir> <member> <out.obj>  a game mesh as OBJ (its nearest detail level),
//                                                  for Blender; usemtl names are its textures
//   kmf_tool from-obj <in.obj> <out.kmf> [--like <game dir> <member>] [--flags <texture>=<n>]...
//                                                  an OBJ as a static KMF: each usemtl a material
//                                                  whose texture is that name (an EngineTextures
//                                                  name, or a mod's textures/<name>.png); --like
//                                                  takes material flags from a game mesh; --flags
//                                                  sets one material's (1: blended by its texture's
//                                                  alpha, cut-outs below half dropped; 64: drawn after
//                                                  the rest, far first - 65 for water over a floor)
//   kmf_tool anim-to-obj <game dir> <member> <out dir>
//                                                  an animated mesh as one OBJ per stored frame
//                                                  (<member>_NNNN.obj), the same topology in each
//   kmf_tool anim-from-obj <game dir> <base member or .kmf> <frames dir> <out.kmf> [--frames <n>]
//                                                  a new animation on the base's mesh: the v lines
//                                                  of the dir's OBJs (by name, one frame each, the
//                                                  base's points in its order); --frames resamples
// Coordinates are the game's, as they are (OBJ importers turn them; export back the same way).
// UVs are flipped in v (OBJ's v runs up). Faces with more than three corners are fanned.
#include "dk2_archive/WadResource.h"
#include "dk2_mesh/KmfModel.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <sstream>
#include <string>
#include <tuple>
#include <vector>

using namespace dk2::native_mesh;

namespace {

std::vector<std::uint8_t> readFile(const std::string& path) {
    std::ifstream f(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(f), {}};
}
std::uint32_t le32(const std::uint8_t* p) { return p[0] | p[1] << 8 | p[2] << 16 | std::uint32_t(p[3]) << 24; }

// Meshes.WAD's member names (DWFB: count at 72, 40-byte rows from 88, name offset and length at 4, 8).
std::vector<std::string> wadNames(const std::vector<std::uint8_t>& wad) {
    std::vector<std::string> out;
    if (wad.size() < 88) return out;
    const std::uint32_t count = le32(wad.data() + 72);
    for (std::uint32_t i = 0; i < count && 88 + 40 * std::size_t(i + 1) <= wad.size(); ++i) {
        const std::uint8_t* row = wad.data() + 88 + 40 * std::size_t(i);
        const std::uint32_t at = le32(row + 4), len = le32(row + 8);
        if (len >= 2 && std::size_t(at) + len <= wad.size()) out.emplace_back(reinterpret_cast<const char*>(wad.data() + at), len - 1);
    }
    return out;
}

std::vector<std::uint8_t> member(const std::vector<std::uint8_t>& wad, const std::string& name) {
    const auto r = dk2::native_archive::acquireWadResource(wad.data(), wad.size(), name.c_str(), name.size(), 64u << 20);
    return r.status == dk2::native_archive::WadResourceStatus::Acquired ? r.resource.bytes : std::vector<std::uint8_t>{};
}

std::vector<std::uint8_t> meshes(const std::string& game) { return readFile(game + "/Data/Meshes.WAD"); }

bool staticKind(const std::vector<std::uint8_t>& b) { return b.size() > 28 && std::memcmp(b.data(), "KMSH", 4) == 0 && le32(b.data() + 20) == 1; }
bool animatedKind(const std::vector<std::uint8_t>& b) { return b.size() > 28 && std::memcmp(b.data(), "KMSH", 4) == 0 && le32(b.data() + 20) == 2; }

std::string memberName(const std::string& name) { return name.size() > 4 && name.compare(name.size() - 4, 4, ".kmf") == 0 ? name : name + ".kmf"; }

// The largest distance, per axis, between two runs of frames of the same points.
double worstError(const KmfFramePositions& a, const KmfFramePositions& b) {
    double worst = 0;
    for (std::size_t f = 0; f < a.size() && f < b.size(); ++f)
        for (std::size_t p = 0; p < a[f].size() && p < b[f].size(); ++p)
            for (std::size_t c = 0; c < 3; ++c) worst = std::max(worst, std::fabs(double(a[f][p][c]) - double(b[f][p][c])));
    return worst;
}

// A mesh as OBJ: its points, then per surface its UVs, normals and nearest triangles.
void writeObj(std::ostream& o, const std::vector<std::array<float, 3>>& points, const std::vector<KmfSurface>& surfaces,
              const std::vector<KmfMaterial>& materials) {
    for (const auto& p : points) o << "v " << p[0] << ' ' << p[1] << ' ' << p[2] << '\n';
    std::size_t base = 1;
    for (std::size_t s = 0; s < surfaces.size(); ++s) {
        const KmfSurface& sf = surfaces[s];
        for (const KmfVertex& v : sf.vertices) o << "vt " << v.u / 32768.0 << ' ' << 1.0 - v.v / 32768.0 << '\n';
        for (const KmfVertex& v : sf.vertices) o << "vn " << v.normal[0] << ' ' << v.normal[1] << ' ' << v.normal[2] << '\n';
        const KmfMaterial& mat = materials[sf.material];
        o << "g surface" << s << "\nusemtl " << (mat.textures.empty() ? mat.name : mat.textures.front()) << '\n';
        for (std::size_t i = 0; i + 2 < sf.lods[0].size(); i += 3) {
            o << 'f';
            for (int k = 0; k < 3; ++k) {
                const std::size_t vi = sf.lods[0][i + std::size_t(k)];
                o << ' ' << sf.vertices[vi].point + 1 << '/' << base + vi << '/' << base + vi;
            }
            o << '\n';
        }
        base += sf.vertices.size();
    }
}

int roundtrip(const std::string& game) {
    const auto wad = meshes(game);
    int same = 0, differ = 0, unreadable = 0, animSame = 0, animDiffer = 0, animUnreadable = 0, encodeFailed = 0, other = 0;
    double worstSteps = 0;
    std::size_t keysBefore = 0, keysAfter = 0;
    for (const std::string& name : wadNames(wad)) {
        if (name.size() < 4 || name.compare(name.size() - 4, 4, ".kmf") != 0) continue;
        const auto bytes = member(wad, name);
        std::string error;
        std::vector<std::uint8_t> again;
        if (staticKind(bytes)) {
            KmfStaticModel m;
            if (!readStaticKmf(bytes.data(), bytes.size(), m, error) || !writeStaticKmf(m, again, error)) {
                if (++unreadable <= 5) std::printf("unreadable %s: %s\n", name.c_str(), error.c_str());
                continue;
            }
            if (again == bytes) ++same;
            else if (++differ <= 5) std::printf("differs %s (%zu vs %zu bytes)\n", name.c_str(), again.size(), bytes.size());
        } else if (animatedKind(bytes)) {
            KmfAnimatedModel m;
            if (!readAnimatedKmf(bytes.data(), bytes.size(), m, error) || !writeAnimatedKmf(m, again, error)) {
                if (++animUnreadable <= 5) std::printf("unreadable %s: %s\n", name.c_str(), error.c_str());
                continue;
            }
            if (again == bytes) ++animSame;
            else if (++animDiffer <= 5) std::printf("differs %s (%zu vs %zu bytes)\n", name.c_str(), again.size(), bytes.size());
            // The encoder's check: its frames, quantised into fresh tables, written and read, decode
            // to within half a step of the game's.
            KmfFramePositions frames, decoded;
            KmfAnimatedModel fresh, back;
            if (!animatedKmfPositions(m, frames, error) || !animatedKmfFromPositions(m, frames, fresh, error) || !writeAnimatedKmf(fresh, again, error) ||
                !readAnimatedKmf(again.data(), again.size(), back, error) || !animatedKmfPositions(back, decoded, error)) {
                if (++encodeFailed <= 5) std::printf("cannot re-encode %s: %s\n", name.c_str(), error.c_str());
                continue;
            }
            const double steps = worstError(frames, decoded) / (m.extent / 511.0);
            worstSteps = std::max(worstSteps, steps);
            keysBefore += m.keys.size();
            keysAfter += fresh.keys.size();
        } else {
            ++other;
        }
    }
    std::printf("kmf roundtrip: %d static meshes written back byte for byte, %d differ, %d unreadable\n", same, differ, unreadable);
    std::printf("kmf roundtrip: %d animated meshes written back byte for byte, %d differ, %d unreadable; %d other\n", animSame, animDiffer,
                animUnreadable, other);
    std::printf("kmf roundtrip: their frames re-encoded: %d failed, worst %.2f quantisation steps off, %zu keys (the game's %zu)\n", encodeFailed,
                worstSteps, keysAfter, keysBefore);
    return differ == 0 && unreadable == 0 && animDiffer == 0 && animUnreadable == 0 && encodeFailed == 0 && worstSteps <= 0.501 && same > 0 &&
                   animSame > 0
               ? 0
               : 1;
}

int toObj(const std::string& game, const std::string& name, const std::string& path) {
    const auto bytes = member(meshes(game), memberName(name));
    KmfStaticModel m;
    std::string error;
    if (!readStaticKmf(bytes.data(), bytes.size(), m, error)) { std::fprintf(stderr, "%s: %s\n", name.c_str(), error.c_str()); return 1; }
    std::ofstream o(path);
    o << "# " << name << " (kmf_tool to-obj): the game's coordinates; usemtl = texture\n";
    writeObj(o, m.points, m.surfaces, m.materials);
    std::printf("%s: %zu points, %zu surfaces -> %s\n", name.c_str(), m.points.size(), m.surfaces.size(), path.c_str());
    return 0;
}

int fromObj(const std::string& in, const std::string& out, const std::string& likeGame, const std::string& likeName,
            const std::map<std::string, std::uint32_t>& flagsOf) {
    std::ifstream f(in);
    if (!f) { std::fprintf(stderr, "cannot read %s\n", in.c_str()); return 1; }
    KmfStaticModel m;
    KmfMaterial look;  // material flags from --like, else plain
    if (!likeGame.empty()) {
        const auto bytes = member(meshes(likeGame), likeName.size() > 4 && likeName.compare(likeName.size() - 4, 4, ".kmf") == 0 ? likeName : likeName + ".kmf");
        KmfStaticModel like;
        std::string error;
        if (!readStaticKmf(bytes.data(), bytes.size(), like, error)) { std::fprintf(stderr, "--like %s: %s\n", likeName.c_str(), error.c_str()); return 1; }
        look = like.materials.front();
        m.headWord = like.headWord;
        m.surfaces.reserve(like.surfaces.size());
    }
    std::vector<std::array<float, 3>> vn;
    std::vector<std::array<float, 2>> vt;
    std::map<std::string, std::size_t> materialOf;
    // A surface per material, split at 256 vertices; corners shared by (point, uv, normal).
    struct Open { std::size_t surface; std::map<std::tuple<int, int, int>, std::uint8_t> corners; };
    std::map<std::string, Open> open;
    std::string current = "default";
    const auto surfaceFor = [&](const std::string& tex) -> Open& {
        if (!materialOf.count(tex)) {
            KmfMaterial mat = look;
            mat.name = tex;
            mat.textures = {tex};
            if (const auto f = flagsOf.find(tex); f != flagsOf.end()) mat.flags = f->second;
            materialOf[tex] = m.materials.size();
            m.materials.push_back(mat);
        }
        auto it = open.find(tex);
        if (it == open.end() || m.surfaces[it->second.surface].vertices.size() > 253) {
            KmfSurface s;
            s.material = std::uint32_t(materialOf[tex]);
            m.surfaces.push_back(s);
            open[tex] = Open{m.surfaces.size() - 1, {}};
        }
        return open[tex];
    };
    std::string line;
    int lineNo = 0;
    while (std::getline(f, line)) {
        ++lineNo;
        std::istringstream l(line);
        std::string kind;
        l >> kind;
        if (kind == "v") { std::array<float, 3> p{}; l >> p[0] >> p[1] >> p[2]; m.points.push_back(p); }
        else if (kind == "vt") { std::array<float, 2> t{}; l >> t[0] >> t[1]; vt.push_back(t); }
        else if (kind == "vn") { std::array<float, 3> n{}; l >> n[0] >> n[1] >> n[2]; vn.push_back(n); }
        else if (kind == "usemtl") {  // the rest of the line: texture names may hold spaces ("Temple Shaft")
            std::getline(l >> std::ws, current);
            while (!current.empty() && (current.back() == '\r' || current.back() == ' ')) current.pop_back();
        }
        else if (kind == "f") {
            std::vector<std::tuple<int, int, int>> corners;
            std::string c;
            while (l >> c) {
                int p = 0, t = 0, n = 0;
                const auto a = c.find('/'), b = a == std::string::npos ? a : c.find('/', a + 1);
                p = std::stoi(c.substr(0, a));
                if (a != std::string::npos && b != a + 1) t = std::stoi(c.substr(a + 1, b == std::string::npos ? std::string::npos : b - a - 1));
                if (b != std::string::npos) n = std::stoi(c.substr(b + 1));
                const auto fix = [](int i, std::size_t n) { return i < 0 ? int(n) + i + 1 : i; };  // OBJ's relative indices
                corners.emplace_back(fix(p, m.points.size()), fix(t, vt.size()), fix(n, vn.size()));
            }
            if (corners.size() < 3) continue;
            for (std::size_t k = 1; k + 1 < corners.size(); ++k) {  // a fan
                Open& o = surfaceFor(current);
                KmfSurface& s = m.surfaces[o.surface];
                for (const auto& corner : {corners[0], corners[k], corners[k + 1]}) {
                    auto it = o.corners.find(corner);
                    if (it == o.corners.end()) {
                        const auto [p, t, n] = corner;
                        if (p < 1 || std::size_t(p) > m.points.size()) { std::fprintf(stderr, "line %d: a face's point is out of range\n", lineNo); return 1; }
                        KmfVertex v;
                        v.point = std::uint16_t(p - 1);
                        if (t >= 1 && std::size_t(t) <= vt.size()) {
                            const auto wrap = [](float x) { x -= 2.0f * std::floor(x / 2.0f); return std::uint16_t(std::lround(x * 32768.0f) & 0xFFFF); };
                            v.u = wrap(vt[std::size_t(t - 1)][0]);
                            v.v = wrap(1.0f - vt[std::size_t(t - 1)][1]);
                        }
                        if (n >= 1 && std::size_t(n) <= vn.size()) v.normal = vn[std::size_t(n - 1)];
                        it = o.corners.emplace(corner, std::uint8_t(s.vertices.size())).first;
                        s.vertices.push_back(v);
                    }
                    s.lods[0].push_back(it->second);
                }
            }
        }
    }
    for (KmfSurface& s : m.surfaces)
        for (std::size_t lod = 1; lod < 16; ++lod) s.lods[lod] = s.lods[0];  // every distance draws it whole
    m.name = out.substr(out.find_last_of('/') + 1);
    if (m.name.size() > 4) m.name.resize(m.name.size() - 4);
    std::vector<std::uint8_t> bytes;
    std::string error;
    if (!writeStaticKmf(m, bytes, error)) { std::fprintf(stderr, "%s: %s\n", in.c_str(), error.c_str()); return 1; }
    KmfStaticModel check;
    if (!readStaticKmf(bytes.data(), bytes.size(), check, error)) { std::fprintf(stderr, "written but unreadable: %s\n", error.c_str()); return 1; }
    std::ofstream(out, std::ios::binary).write(reinterpret_cast<const char*>(bytes.data()), std::streamsize(bytes.size()));
    std::printf("%s: %zu points, %zu surfaces, %zu materials -> %s (%zu bytes)\n", in.c_str(), m.points.size(), m.surfaces.size(), m.materials.size(),
                out.c_str(), bytes.size());
    return 0;
}

// An animated mesh from the game (a member name) or from a file (a path to a .kmf that exists).
bool loadAnimated(const std::string& game, const std::string& name, KmfAnimatedModel& m, std::string& error) {
    const bool file = name.size() > 4 && name.compare(name.size() - 4, 4, ".kmf") == 0 && std::filesystem::is_regular_file(name);
    const auto bytes = file ? readFile(name) : member(meshes(game), memberName(name));
    return readAnimatedKmf(bytes.data(), bytes.size(), m, error);
}

int animToObj(const std::string& game, const std::string& name, const std::string& dir) {
    KmfAnimatedModel m;
    KmfFramePositions frames;
    std::string error;
    if (!loadAnimated(game, name, m, error) || !animatedKmfPositions(m, frames, error)) { std::fprintf(stderr, "%s: %s\n", name.c_str(), error.c_str()); return 1; }
    std::filesystem::create_directories(dir);
    std::string stem = memberName(name);
    stem = stem.substr(stem.find_last_of('/') + 1);
    stem.resize(stem.size() - 4);
    for (std::size_t f = 0; f < frames.size(); ++f) {
        char file[32];
        std::snprintf(file, sizeof file, "_%04zu.obj", f);
        std::ofstream o(dir + "/" + stem + file);
        o.precision(9);  // the positions as decoded, so anim-from-obj gets them back exactly
        o << "# " << stem << " frame " << f << " of " << frames.size() << " (kmf_tool anim-to-obj): the game's coordinates; usemtl = texture\n";
        if (f + 1 == frames.size()) o << "# the last stored frame: the game plays up to it, never on it (a loop's equals its first)\n";
        writeObj(o, frames[f], m.surfaces, m.materials);
    }
    std::printf("%s: %zu frames of %u points, %zu surfaces -> %s/%s_NNNN.obj\n", name.c_str(), frames.size(), m.points, m.surfaces.size(),
                dir.c_str(), stem.c_str());
    return 0;
}

int animFromObj(const std::string& game, const std::string& baseName, const std::string& dir, const std::string& out, std::uint32_t resample) {
    KmfAnimatedModel base;
    std::string error;
    if (!loadAnimated(game, baseName, base, error)) { std::fprintf(stderr, "%s: %s\n", baseName.c_str(), error.c_str()); return 1; }
    std::vector<std::string> files;
    for (const auto& e : std::filesystem::directory_iterator(dir))
        if (e.is_regular_file() && e.path().extension() == ".obj") files.push_back(e.path().string());
    std::sort(files.begin(), files.end());
    KmfFramePositions frames;
    for (const std::string& file : files) {  // only the positions: topology, UVs and normals are the base's
        std::ifstream f(file);
        std::vector<std::array<float, 3>> points;
        std::string line;
        while (std::getline(f, line)) {
            std::istringstream l(line);
            std::string kind;
            l >> kind;
            if (kind != "v") continue;
            std::array<float, 3> p{};
            l >> p[0] >> p[1] >> p[2];
            points.push_back(p);
        }
        if (points.size() != base.points) {
            std::fprintf(stderr, "%s: %zu points, the base has %u (keep the vertex order: no merging, no splitting)\n", file.c_str(), points.size(),
                         base.points);
            return 1;
        }
        frames.push_back(std::move(points));
    }
    if (resample >= 2 && frames.size() >= 2 && resample != frames.size()) {  // --frames: the same motion over another count, linearly
        KmfFramePositions to(resample, std::vector<std::array<float, 3>>(base.points));
        for (std::uint32_t f = 0; f < resample; ++f) {
            const double at = double(f) * double(frames.size() - 1) / double(resample - 1);
            const std::size_t a = std::min(std::size_t(at), frames.size() - 2);
            const double t = at - double(a);
            for (std::uint32_t p = 0; p < base.points; ++p)
                for (std::size_t c = 0; c < 3; ++c)
                    to[f][p][c] = float(double(frames[a][p][c]) * (1 - t) + double(frames[a + 1][p][c]) * t);
        }
        frames = std::move(to);
    }
    KmfAnimatedModel m, check;
    KmfFramePositions decoded;
    std::vector<std::uint8_t> bytes;
    if (!animatedKmfFromPositions(base, frames, m, error) || !writeAnimatedKmf(m, bytes, error) || !readAnimatedKmf(bytes.data(), bytes.size(), check, error) ||
        !animatedKmfPositions(check, decoded, error)) {
        std::fprintf(stderr, "%s: %s\n", dir.c_str(), error.c_str());
        return 1;
    }
    std::ofstream(out, std::ios::binary).write(reinterpret_cast<const char*>(bytes.data()), std::streamsize(bytes.size()));
    std::printf("%s: %zu frame OBJs -> %u frames, %zu keys, extent %g, worst error %g -> %s (%zu bytes)\n", dir.c_str(), files.size(), m.frames,
                m.keys.size(), m.extent, worstError(frames, decoded), out.c_str(), bytes.size());
    return 0;
}

int info(const std::string& game, const std::string& name) {
    const auto bytes = member(meshes(game), memberName(name));
    std::string error;
    std::vector<KmfMaterial> materials;
    std::vector<KmfSurface> surfaces;
    if (animatedKind(bytes)) {
        KmfAnimatedModel m;
        if (!readAnimatedKmf(bytes.data(), bytes.size(), m, error)) { std::fprintf(stderr, "%s: %s\n", name.c_str(), error.c_str()); return 1; }
        std::printf("%s: animated, %u stored frames (%u played), %u points, %zu keys, %zu surfaces, loop word %u, extent %g, position %g %g %g, "
                    "scale %g, %zu controls\n",
                    m.name.c_str(), m.frames, m.frames - 1, m.points, m.keys.size(), m.surfaces.size(), m.loopWord, m.extent, m.position[0],
                    m.position[1], m.position[2], m.scale, m.controls.size());
        std::printf("  frames per second: not in the mesh (Creatures.kwd's art resource sets it)\n");
        materials = m.materials;
        surfaces = m.surfaces;
    } else {
        KmfStaticModel m;
        if (!readStaticKmf(bytes.data(), bytes.size(), m, error)) { std::fprintf(stderr, "%s: %s\n", name.c_str(), error.c_str()); return 1; }
        std::printf("%s: %zu points, %zu surfaces, position %g %g %g, scale %g\n", m.name.c_str(), m.points.size(), m.surfaces.size(), m.position[0],
                    m.position[1], m.position[2], m.scale);
        materials = m.materials;
        surfaces = m.surfaces;
    }
    for (std::size_t i = 0; i < materials.size(); ++i) {
        const KmfMaterial& mat = materials[i];
        std::printf("  material %zu \"%s\" flags 0x%08x env \"%s\" textures:", i, mat.name.c_str(), mat.flags, mat.environment.c_str());
        for (const std::string& tex : mat.textures) std::printf(" %s", tex.c_str());
        std::printf("\n");
    }
    for (std::size_t i = 0; i < surfaces.size(); ++i)
        std::printf("  surface %zu: material %u, %zu vertices, %zu triangles near\n", i, surfaces[i].material, surfaces[i].vertices.size(),
                    surfaces[i].lods[0].size() / 3);
    return 0;
}

}  // namespace

int main(int argc, char** argv) {
    const std::string cmd = argc > 1 ? argv[1] : "";
    if (cmd == "roundtrip" && argc == 3) return roundtrip(argv[2]);
    if (cmd == "list" && argc >= 3) {
        const auto wad = meshes(argv[2]);
        for (const std::string& n : wadNames(wad))
            if (argc < 4 || n.rfind(argv[3], 0) == 0) std::printf("%s%s\n", n.c_str(), staticKind(member(wad, n)) ? "" : "  (animated)");
        return 0;
    }
    if (cmd == "info" && argc == 4) return info(argv[2], argv[3]);
    if (cmd == "to-obj" && argc == 5) return toObj(argv[2], argv[3], argv[4]);
    if (cmd == "from-obj" && argc >= 4) {
        std::string likeGame, likeName;
        std::map<std::string, std::uint32_t> flags;
        bool ok = true;
        for (int i = 4; i < argc && ok; ++i) {
            const std::string a = argv[i];
            if (a == "--like" && i + 2 < argc) { likeGame = argv[i + 1]; likeName = argv[i + 2]; i += 2; }
            else if (a == "--flags" && i + 1 < argc) {
                const std::string kv = argv[++i];
                const auto eq = kv.rfind('=');
                if (eq == std::string::npos) ok = false;
                else flags[kv.substr(0, eq)] = std::uint32_t(std::stoul(kv.substr(eq + 1), nullptr, 0));
            } else ok = false;
        }
        if (ok) return fromObj(argv[2], argv[3], likeGame, likeName, flags);
    }
    if (cmd == "anim-to-obj" && argc == 5) return animToObj(argv[2], argv[3], argv[4]);
    if (cmd == "anim-from-obj" && (argc == 6 || (argc == 8 && std::strcmp(argv[6], "--frames") == 0)))
        return animFromObj(argv[2], argv[3], argv[4], argv[5], argc == 8 ? std::uint32_t(std::stoul(argv[7])) : 0u);
    std::fprintf(stderr, "usage: kmf_tool roundtrip <game> | list <game> [prefix] | info <game> <member> | to-obj <game> <member> <out.obj> |\n"
                         "       from-obj <in.obj> <out.kmf> [--like <game> <member>] [--flags <texture>=<n>]... |\n"
                         "       anim-to-obj <game> <member> <out dir> | anim-from-obj <game> <base member or .kmf> <frames dir> <out.kmf> [--frames <n>]\n");
    return 2;
}
