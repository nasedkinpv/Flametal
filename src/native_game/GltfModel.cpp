#include "GltfModel.h"

#include <lodepng.h>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <utility>

namespace native_game {
namespace {

// --- JSON, as much of it as a glTF file is -------------------------------------------------------
struct Json {
    enum Kind { Null, Bool, Number, String, Array, Object } kind = Null;
    double number = 0;
    std::string text;
    std::vector<Json> items;
    std::vector<std::pair<std::string, Json>> fields;

    const Json* get(const char* key) const {
        for (const auto& [name, value] : fields)
            if (name == key) return &value;
        return nullptr;
    }
    const Json& at(const char* key) const {
        static const Json none;
        const Json* found = get(key);
        return found != nullptr ? *found : none;
    }
    const Json& at(std::size_t i) const {
        static const Json none;
        return i < items.size() ? items[i] : none;
    }
    double num(double otherwise = 0) const { return kind == Number ? number : otherwise; }
    int integer(int otherwise = -1) const { return kind == Number ? int(number) : otherwise; }
};

struct JsonReader {
    const char* p;
    const char* end;
    int depth = 0;
    bool ok = true;

    void space() {
        while (p < end && (*p == ' ' || *p == '\n' || *p == '\r' || *p == '\t')) ++p;
    }
    bool take(char c) {
        space();
        if (p < end && *p == c) { ++p; return true; }
        return false;
    }
    std::string string() {
        std::string out;
        if (!take('"')) { ok = false; return out; }
        while (p < end && *p != '"') {
            if (*p != '\\') { out.push_back(*p++); continue; }
            if (++p >= end) break;
            const char c = *p++;
            if (c == 'n') out.push_back('\n');
            else if (c == 't') out.push_back('\t');
            else if (c == 'u') {  // names here are plain; a code point past them becomes '?'
                unsigned code = 0;
                for (int i = 0; i < 4 && p < end; ++i, ++p) code = code * 16 + unsigned(std::strtol(std::string(1, *p).c_str(), nullptr, 16));
                out.push_back(code < 128 ? char(code) : '?');
            } else out.push_back(c);
        }
        if (p >= end) ok = false;
        else ++p;
        return out;
    }
    Json value() {
        Json v;
        space();
        if (!ok || p >= end || ++depth > 64) { ok = false; return v; }
        if (*p == '{') {
            ++p;
            v.kind = Json::Object;
            if (!take('}')) {
                do {
                    std::string key = string();
                    if (!take(':')) ok = false;
                    v.fields.emplace_back(std::move(key), value());
                } while (ok && take(','));
                if (ok && !take('}')) ok = false;
            }
        } else if (*p == '[') {
            ++p;
            v.kind = Json::Array;
            if (!take(']')) {
                do v.items.push_back(value());
                while (ok && take(','));
                if (ok && !take(']')) ok = false;
            }
        } else if (*p == '"') {
            v.kind = Json::String;
            v.text = string();
        } else if (end - p >= 4 && std::strncmp(p, "true", 4) == 0) {
            v.kind = Json::Bool; v.number = 1; p += 4;
        } else if (end - p >= 5 && std::strncmp(p, "false", 5) == 0) {
            v.kind = Json::Bool; p += 5;
        } else if (end - p >= 4 && std::strncmp(p, "null", 4) == 0) {
            p += 4;
        } else {
            const char* from = p;
            while (p < end && (std::strchr("+-.eE", *p) != nullptr || (*p >= '0' && *p <= '9'))) ++p;
            if (p == from) { ok = false; return v; }
            v.kind = Json::Number;
            v.number = std::strtod(std::string(from, p).c_str(), nullptr);
        }
        --depth;
        return v;
    }
};

// --- small matrices: column-major 4x4, as glTF writes them ---------------------------------------
using Mat = std::array<float, 16>;
Mat identity() { return {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1}; }
Mat mul(const Mat& a, const Mat& b) {
    Mat m{};
    for (int c = 0; c < 4; ++c)
        for (int r = 0; r < 4; ++r)
            for (int k = 0; k < 4; ++k) m[std::size_t(c * 4 + r)] += a[std::size_t(k * 4 + r)] * b[std::size_t(c * 4 + k)];
    return m;
}
struct Pose { float t[3] = {0, 0, 0}, r[4] = {0, 0, 0, 1}, s[3] = {1, 1, 1}; };
Mat matrixOf(const Pose& p) {
    const float x = p.r[0], y = p.r[1], z = p.r[2], w = p.r[3];
    Mat m = identity();
    m[0] = (1 - 2 * (y * y + z * z)) * p.s[0]; m[1] = (2 * (x * y + z * w)) * p.s[0]; m[2] = (2 * (x * z - y * w)) * p.s[0];
    m[4] = (2 * (x * y - z * w)) * p.s[1]; m[5] = (1 - 2 * (x * x + z * z)) * p.s[1]; m[6] = (2 * (y * z + x * w)) * p.s[1];
    m[8] = (2 * (x * z + y * w)) * p.s[2]; m[9] = (2 * (y * z - x * w)) * p.s[2]; m[10] = (1 - 2 * (x * x + y * y)) * p.s[2];
    m[12] = p.t[0]; m[13] = p.t[1]; m[14] = p.t[2];
    return m;
}

using Node = GltfModel::Node;
using Channel = GltfModel::Channel;
Pose asPose(const GltfModel::NodePose& n) {
    Pose p;
    std::memcpy(p.t, n.t, sizeof p.t);
    std::memcpy(p.r, n.r, sizeof p.r);
    std::memcpy(p.s, n.s, sizeof p.s);
    return p;
}

// Tangents from the UVs, for a mesh whose file has none (Lengyel's way: each triangle's direction of
// +u and of the picture's top - glTF's v grows downwards - added at its corners, then made square to
// the normal). Matches the MikkTSpace tangents a modeller's tools write within a degree or two (the
// Midnight Sentinel's, checked) - the frame its normal map was baked in.
void makeTangents(GltfModel::Vertex* v, std::size_t count, const std::uint16_t* indices, std::size_t indexCount) {
    std::vector<float> along(count * 3, 0.0f), up(count * 3, 0.0f);
    for (std::size_t t = 0; t + 2 < indexCount; t += 3) {
        const GltfModel::Vertex &a = v[indices[t]], &b = v[indices[t + 1]], &c = v[indices[t + 2]];
        const float e1[3] = {b.position[0] - a.position[0], b.position[1] - a.position[1], b.position[2] - a.position[2]};
        const float e2[3] = {c.position[0] - a.position[0], c.position[1] - a.position[1], c.position[2] - a.position[2]};
        const float du1 = b.uv[0] - a.uv[0], dv1 = b.uv[1] - a.uv[1], du2 = c.uv[0] - a.uv[0], dv2 = c.uv[1] - a.uv[1];
        const float det = du1 * dv2 - du2 * dv1;
        if (std::abs(det) < 1e-12f) continue;
        const float r = 1.0f / det;
        for (int k = 0; k < 3; ++k) {
            const float s = (e1[k] * dv2 - e2[k] * dv1) * r, top = -(e2[k] * du1 - e1[k] * du2) * r;
            for (int corner = 0; corner < 3; ++corner) {
                along[std::size_t(indices[t + std::size_t(corner)]) * 3 + std::size_t(k)] += s;
                up[std::size_t(indices[t + std::size_t(corner)]) * 3 + std::size_t(k)] += top;
            }
        }
    }
    for (std::size_t i = 0; i < count; ++i) {
        const float* n = v[i].normal;
        float* t = &along[i * 3];
        const float d = n[0] * t[0] + n[1] * t[1] + n[2] * t[2];
        float x = t[0] - n[0] * d, y = t[1] - n[1] * d, z = t[2] - n[2] * d;
        const float size = std::sqrt(x * x + y * y + z * z);
        if (!(size > 1e-12f)) continue;  // no UVs to go by: none (the host takes the triangle's own frame)
        x /= size, y /= size, z /= size;
        const float* b = &up[i * 3];
        const float side = (n[1] * z - n[2] * y) * b[0] + (n[2] * x - n[0] * z) * b[1] + (n[0] * y - n[1] * x) * b[2];
        v[i].tangent[0] = x, v[i].tangent[1] = y, v[i].tangent[2] = z, v[i].tangent[3] = side < 0 ? -1.0f : 1.0f;
    }
}

}  // namespace

void GltfModel::pose(std::size_t clip, double seconds, bool loop, Pose& out) const {
    out.resize(nodes.size());
    for (std::size_t n = 0; n < nodes.size(); ++n) out[n] = nodes[n].rest;
    if (clip >= channels.size()) return;
    const float length = clips[clip].seconds;
    float t = float(std::max(seconds, 0.0));
    if (length > 0) t = loop ? float(std::fmod(std::max(seconds, 0.0), double(length))) : std::min(t, length);
    for (const Channel& c : channels[clip]) {
        std::size_t next = 0;
        while (next < c.times.size() && c.times[next] <= t) ++next;
        const std::size_t before = next == 0 ? 0 : next - 1, after = std::min(next, c.times.size() - 1);
        const float span = c.times[after] - c.times[before];
        const float f = c.step || span <= 0 ? 0.0f : std::clamp((t - c.times[before]) / span, 0.0f, 1.0f);
        const float* x = &c.values[before * std::size_t(c.width)];
        const float* y = &c.values[after * std::size_t(c.width)];
        NodePose& node = out[std::size_t(c.node)];
        float* into = c.path == 0 ? node.t : c.path == 1 ? node.r : node.s;
        if (c.path == 1) {  // the shorter way round, then to length 1
            const float dot = x[0] * y[0] + x[1] * y[1] + x[2] * y[2] + x[3] * y[3];
            float size = 0;
            for (int k = 0; k < 4; ++k) { into[k] = x[k] + ((dot < 0 ? -y[k] : y[k]) - x[k]) * f; size += into[k] * into[k]; }
            size = std::sqrt(size);
            for (int k = 0; k < 4 && size > 0; ++k) into[k] /= size;
        } else {
            for (int k = 0; k < 3; ++k) into[k] = x[k] + (y[k] - x[k]) * f;
        }
    }
}

void GltfModel::blend(Pose& into, const Pose& other, float weight) {
    if (weight <= 0 || other.size() != into.size()) return;
    weight = std::min(weight, 1.0f);
    for (std::size_t n = 0; n < into.size(); ++n) {
        NodePose& a = into[n];
        const NodePose& b = other[n];
        for (int k = 0; k < 3; ++k) {
            a.t[k] += (b.t[k] - a.t[k]) * weight;
            a.s[k] += (b.s[k] - a.s[k]) * weight;
        }
        const float dot = a.r[0] * b.r[0] + a.r[1] * b.r[1] + a.r[2] * b.r[2] + a.r[3] * b.r[3];
        float size = 0;
        for (int k = 0; k < 4; ++k) { a.r[k] += ((dot < 0 ? -b.r[k] : b.r[k]) - a.r[k]) * weight; size += a.r[k] * a.r[k]; }
        size = std::sqrt(size);
        for (int k = 0; k < 4 && size > 0; ++k) a.r[k] /= size;
    }
}

void GltfModel::palette(const Pose& pose, std::vector<float>& rows) const {
    // Each node's place in the model: its holders' first (a node's holder may come after it in the file).
    std::vector<Mat> placed(nodes.size());
    std::vector<std::uint8_t> done(nodes.size(), 0);
    const auto local = [&](std::size_t n) { return nodes[n].fixed ? Mat(nodes[n].matrix) : matrixOf(asPose(n < pose.size() ? pose[n] : nodes[n].rest)); };
    for (std::size_t n = 0; n < nodes.size(); ++n) {
        int chain[64];
        int depth = 0;
        for (int at = int(n); at >= 0 && !done[std::size_t(at)] && depth < 64; at = nodes[std::size_t(at)].parent) chain[depth++] = at;
        while (depth > 0) {
            const std::size_t at = std::size_t(chain[--depth]);
            const int parent = nodes[at].parent;
            placed[at] = parent >= 0 && done[std::size_t(parent)] ? mul(placed[std::size_t(parent)], local(at)) : local(at);
            done[at] = 1;
        }
    }
    rows.resize(palettes.size() * 12);
    for (std::size_t j = 0; j < palettes.size(); ++j) {
        const Mat m = mul(placed[std::size_t(palettes[j].node)], Mat(palettes[j].inverseBind));
        // glTF's +y up, +z forward into the game's (up is -z, forward +y): its rows x, z, -y.
        float* r = &rows[j * 12];
        for (int c = 0; c < 4; ++c) {
            r[c] = m[std::size_t(c * 4)];
            r[4 + c] = m[std::size_t(c * 4 + 2)];
            r[8 + c] = -m[std::size_t(c * 4 + 1)];
        }
    }
}

void GltfModel::skin(const float* rows, std::uint32_t first, std::uint32_t count, float* xyz, float* normals) const {
    for (std::uint32_t i = 0; i < count && first + i < vertices.size(); ++i) {
        const Vertex& v = vertices[first + i];
        float p[3] = {0, 0, 0}, n[3] = {0, 0, 0};
        for (int k = 0; k < 4; ++k) {
            const float w = v.weights[k];
            if (w <= 0) continue;
            const float* m = rows + std::size_t(v.joints[k]) * 12;
            for (int r = 0; r < 3; ++r) {
                p[r] += w * (m[4 * r] * v.position[0] + m[4 * r + 1] * v.position[1] + m[4 * r + 2] * v.position[2] + m[4 * r + 3]);
                n[r] += w * (m[4 * r] * v.normal[0] + m[4 * r + 1] * v.normal[1] + m[4 * r + 2] * v.normal[2]);
            }
        }
        std::memcpy(xyz + std::size_t(i) * 3, p, sizeof p);
        if (normals != nullptr) {
            const float size = std::sqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
            if (size > 0) { n[0] /= size; n[1] /= size; n[2] /= size; } else n[2] = -1;
            std::memcpy(normals + std::size_t(i) * 3, n, sizeof n);
        }
    }
}

void GltfModel::bounds(const float* rows, float lo[3], float hi[3]) const {
    for (int k = 0; k < 3; ++k) { lo[k] = 1e30f; hi[k] = -1e30f; }
    for (std::size_t j = 0; j < jointBox.size(); ++j) {
        const std::array<float, 6>& box = jointBox[j];
        if (box[0] > box[3]) continue;
        const float* m = rows + j * 12;
        for (int corner = 0; corner < 8; ++corner) {
            const float p[3] = {box[std::size_t(corner & 1 ? 3 : 0)], box[std::size_t(corner & 2 ? 4 : 1)], box[std::size_t(corner & 4 ? 5 : 2)]};
            for (int r = 0; r < 3; ++r) {
                const float v = m[4 * r] * p[0] + m[4 * r + 1] * p[1] + m[4 * r + 2] * p[2] + m[4 * r + 3];
                lo[r] = std::min(lo[r], v);
                hi[r] = std::max(hi[r], v);
            }
        }
    }
    if (lo[0] > hi[0])
        for (int k = 0; k < 3; ++k) lo[k] = hi[k] = 0;
}

void GltfModel::bake(std::size_t clip, float framesASecond, Baked& out) const {
    out = Baked{};
    const float seconds = clip < clips.size() ? clips[clip].seconds : 0;
    out.frames = std::uint32_t(std::clamp(std::lround(double(seconds) * double(framesASecond)), 1L, 4096L));
    out.points.resize(std::size_t(out.frames) * vertices.size() * 3);
    out.normals.resize(vertices.size() * 3);
    Pose posed;
    std::vector<float> rows;
    for (std::uint32_t frame = 0; frame < out.frames; ++frame) {
        pose(clip, double(frame) / double(framesASecond), false, posed);
        palette(posed, rows);
        float* points = out.points.data() + std::size_t(frame) * vertices.size() * 3;
        skin(rows.data(), 0, std::uint32_t(vertices.size()), points, frame == 0 ? out.normals.data() : nullptr);
        std::array<float, 6> box = {1e30f, 1e30f, 1e30f, -1e30f, -1e30f, -1e30f};
        for (std::size_t i = 0; i < vertices.size() * 3; ++i) {
            box[i % 3] = std::min(box[i % 3], points[i]);
            box[3 + i % 3] = std::max(box[3 + i % 3], points[i]);
        }
        out.boxes.push_back(box);
    }
}

bool loadGltf(const std::vector<std::uint8_t>& glb, GltfModel& out, std::string& error) {
    out = GltfModel{};
    const auto fail = [&](const char* why) { error = why; return false; };
    const auto u32 = [&](std::size_t at) { std::uint32_t v = 0; std::memcpy(&v, glb.data() + at, 4); return v; };
    if (glb.size() < 20 || u32(0) != 0x46546C67u) return fail("not a .glb file (glTF binary)");
    if (u32(4) != 2) return fail("not glTF 2.0");
    const std::uint8_t* jsonAt = nullptr;
    const std::uint8_t* binAt = nullptr;
    std::size_t jsonSize = 0, binSize = 0;
    for (std::size_t at = 12; at + 8 <= glb.size();) {
        const std::size_t size = u32(at);
        const std::uint32_t kind = u32(at + 4);
        if (size > glb.size() - at - 8) return fail("a chunk runs past the file");
        if (kind == 0x4E4F534Au && jsonAt == nullptr) { jsonAt = glb.data() + at + 8; jsonSize = size; }
        if (kind == 0x004E4942u && binAt == nullptr) { binAt = glb.data() + at + 8; binSize = size; }
        at += 8 + ((size + 3) & ~std::size_t(3));
    }
    if (jsonAt == nullptr) return fail("no JSON in it");
    JsonReader reader{reinterpret_cast<const char*>(jsonAt), reinterpret_cast<const char*>(jsonAt) + jsonSize};
    const Json root = reader.value();
    if (!reader.ok || root.kind != Json::Object) return fail("its JSON cannot be read");

    // An accessor's elements as floats, `width` a piece (normalised integers as glTF says).
    const auto read = [&](int accessor, int width, std::vector<float>& values) {
        values.clear();
        if (accessor < 0) return false;
        const Json& a = root.at("accessors").at(std::size_t(accessor));
        const Json& view = root.at("bufferViews").at(std::size_t(a.at("bufferView").integer()));
        if (a.kind != Json::Object || view.kind != Json::Object || a.get("sparse") != nullptr || view.at("buffer").integer(0) != 0 || binAt == nullptr) return false;
        const std::string& type = a.at("type").text;
        const int has = type == "SCALAR" ? 1 : type == "VEC2" ? 2 : type == "VEC3" ? 3 : type == "VEC4" ? 4 : type == "MAT4" ? 16 : 0;
        const int component = a.at("componentType").integer();
        const std::size_t bytes = component == 5126 || component == 5125 ? 4 : component == 5123 || component == 5122 ? 2 : component == 5121 || component == 5120 ? 1 : 0;
        const std::size_t count = std::size_t(std::max(a.at("count").integer(0), 0));
        if (has != width || bytes == 0) return false;
        const std::size_t stride = view.get("byteStride") != nullptr ? std::size_t(view.at("byteStride").integer(0)) : bytes * std::size_t(width);
        const std::size_t first = std::size_t(view.at("byteOffset").num(0)) + std::size_t(a.at("byteOffset").num(0));
        if (count != 0 && (stride < bytes * std::size_t(width) || first > binSize || (count - 1) * stride + bytes * std::size_t(width) > binSize - first)) return false;
        const bool normalised = a.at("normalized").kind == Json::Bool && a.at("normalized").number != 0;
        values.resize(count * std::size_t(width));
        for (std::size_t i = 0; i < count; ++i)
            for (int k = 0; k < width; ++k) {
                const std::uint8_t* p = binAt + first + i * stride + std::size_t(k) * bytes;
                float v = 0;
                if (component == 5126) std::memcpy(&v, p, 4);
                else if (component == 5125) { std::uint32_t x; std::memcpy(&x, p, 4); v = float(x); }
                else if (component == 5123) { std::uint16_t x; std::memcpy(&x, p, 2); v = normalised ? float(x) / 65535.0f : float(x); }
                else if (component == 5122) { std::int16_t x; std::memcpy(&x, p, 2); v = normalised ? std::max(float(x) / 32767.0f, -1.0f) : float(x); }
                else if (component == 5121) v = normalised ? float(*p) / 255.0f : float(*p);
                else v = normalised ? std::max(float(std::int8_t(*p)) / 127.0f, -1.0f) : float(std::int8_t(*p));
                values[i * std::size_t(width) + std::size_t(k)] = v;
            }
        return true;
    };

    // The nodes, with who holds each, and what each carries.
    const std::size_t nodeCount = root.at("nodes").items.size();
    out.nodes.resize(nodeCount);
    std::vector<int> meshOf(nodeCount, -1), skinOf(nodeCount, -1);
    for (std::size_t i = 0; i < nodeCount; ++i) {
        const Json& n = root.at("nodes").at(i);
        Node& node = out.nodes[i];
        meshOf[i] = n.at("mesh").integer();
        skinOf[i] = n.at("skin").integer();
        node.matrix = identity();
        if (const Json* m = n.get("matrix"); m != nullptr && m->items.size() == 16) {
            node.fixed = true;
            for (std::size_t k = 0; k < 16; ++k) node.matrix[k] = float(m->items[k].num());
        }
        const auto part = [&](const char* key, float* into, std::size_t width) {
            if (const Json* v = n.get(key); v != nullptr && v->items.size() == width)
                for (std::size_t k = 0; k < width; ++k) into[k] = float(v->items[k].num());
        };
        part("translation", node.rest.t, 3);
        part("rotation", node.rest.r, 4);
        part("scale", node.rest.s, 3);
        for (const Json& child : n.at("children").items)
            if (child.integer() >= 0 && std::size_t(child.integer()) < nodeCount && std::size_t(child.integer()) != i) out.nodes[std::size_t(child.integer())].parent = int(i);
    }

    // The palette: every skin's joints, then each node that carries a mesh without one (it moves its mesh whole).
    const std::size_t skinCount = root.at("skins").items.size();
    std::vector<std::size_t> skinFirst(skinCount, 0), skinJoints(skinCount, 0);
    std::vector<float> values, extra;
    for (std::size_t i = 0; i < skinCount; ++i) {
        const Json& s = root.at("skins").at(i);
        skinFirst[i] = out.palettes.size();
        skinJoints[i] = s.at("joints").items.size();
        const bool has = s.get("inverseBindMatrices") != nullptr;
        if (has && (!read(s.at("inverseBindMatrices").integer(), 16, values) || values.size() < skinJoints[i] * 16)) return fail("a skin's inverse bind matrices cannot be read");
        for (std::size_t j = 0; j < skinJoints[i]; ++j) {
            const int node = s.at("joints").at(j).integer();
            if (node < 0 || std::size_t(node) >= nodeCount) return fail("a skin names a joint the file has not");
            GltfModel::Joint joint;
            joint.node = node;
            joint.inverseBind = identity();
            if (has) std::memcpy(joint.inverseBind.data(), &values[j * 16], sizeof joint.inverseBind);
            out.palettes.push_back(joint);
        }
    }
    std::vector<int> rigid(nodeCount, -1);  // a mesh node's own palette entry

    // The pictures a material may name.
    std::vector<int> imageOf(root.at("images").items.size(), -1);
    const auto image = [&](int index) {
        if (index < 0 || std::size_t(index) >= imageOf.size()) return -1;
        if (imageOf[std::size_t(index)] != -1) return imageOf[std::size_t(index)];
        imageOf[std::size_t(index)] = -2;  // tried
        const Json& im = root.at("images").at(std::size_t(index));
        const Json& view = root.at("bufferViews").at(std::size_t(im.at("bufferView").integer()));
        const std::size_t at = std::size_t(view.at("byteOffset").num(0)), size = std::size_t(view.at("byteLength").num(0));
        if (view.kind != Json::Object || binAt == nullptr || at > binSize || size > binSize - at) return -2;
        std::vector<std::uint8_t> rgba;
        GltfModel::Image made;
        if (lodepng::decode(rgba, made.width, made.height, binAt + at, size) != 0 || made.width == 0 || made.height == 0) return -2;
        made.name = im.at("name").text;
        made.bgra.resize(rgba.size());
        for (std::size_t i = 0; i + 3 < rgba.size(); i += 4) {
            made.bgra[i] = rgba[i + 2]; made.bgra[i + 1] = rgba[i + 1]; made.bgra[i + 2] = rgba[i]; made.bgra[i + 3] = rgba[i + 3];
        }
        out.images.push_back(std::move(made));
        return imageOf[std::size_t(index)] = int(out.images.size()) - 1;
    };

    // The meshes, by the nodes that carry them: every triangle primitive a surface.
    for (std::size_t n = 0; n < nodeCount; ++n) {
        if (meshOf[n] < 0) continue;
        const int skin = skinOf[n] >= 0 && std::size_t(skinOf[n]) < skinCount && skinJoints[std::size_t(skinOf[n])] != 0 ? skinOf[n] : -1;
        for (const Json& prim : root.at("meshes").at(std::size_t(meshOf[n])).at("primitives").items) {
            if (prim.at("mode").integer(4) != 4) continue;  // triangles only
            const Json& attributes = prim.at("attributes");
            if (!read(attributes.at("POSITION").integer(), 3, values) || values.empty()) return fail("a mesh has no readable POSITION");
            const std::size_t count = values.size() / 3;
            if (count > 65535 || out.vertices.size() + count > 65535) return fail("more than 65535 vertices in the model");
            GltfModel::Surface surface;
            surface.firstVertex = std::uint32_t(out.vertices.size());
            surface.vertexCount = std::uint32_t(count);
            out.vertices.resize(out.vertices.size() + count);
            GltfModel::Vertex* v = out.vertices.data() + surface.firstVertex;
            for (std::size_t i = 0; i < count; ++i) {
                v[i] = GltfModel::Vertex{{values[i * 3], values[i * 3 + 1], values[i * 3 + 2]}, {0, 1, 0}, {0, 0}, {0, 0, 0, 0}, {0, 0, 0, 0}, {0, 0, 0, 0}, 1.0f};
            }
            if (read(attributes.at("NORMAL").integer(), 3, values) && values.size() == count * 3)
                for (std::size_t i = 0; i < count; ++i) std::memcpy(v[i].normal, &values[i * 3], 3 * sizeof(float));
            if (read(attributes.at("TEXCOORD_0").integer(), 2, values) && values.size() == count * 2)
                for (std::size_t i = 0; i < count; ++i) std::memcpy(v[i].uv, &values[i * 2], 2 * sizeof(float));
            if (read(attributes.at("_OCCLUSION").integer(), 1, values) && values.size() == count)
                for (std::size_t i = 0; i < count; ++i) v[i].occlusion = std::clamp(values[i], 0.0f, 1.0f);
            const bool tangents = read(attributes.at("TANGENT").integer(), 4, values) && values.size() == count * 4;
            if (tangents)
                for (std::size_t i = 0; i < count; ++i) std::memcpy(v[i].tangent, &values[i * 4], 4 * sizeof(float));
            bool weighted = false;
            if (skin >= 0 && read(attributes.at("JOINTS_0").integer(), 4, values) && values.size() == count * 4 &&
                read(attributes.at("WEIGHTS_0").integer(), 4, extra) && extra.size() == count * 4) {
                if (skinFirst[std::size_t(skin)] + skinJoints[std::size_t(skin)] > 256) return fail("more than 256 joints in the model");
                weighted = true;
                for (std::size_t i = 0; i < count; ++i) {
                    float sum = 0;
                    for (int k = 0; k < 4; ++k) {
                        const float joint = std::clamp(values[i * 4 + std::size_t(k)], 0.0f, float(skinJoints[std::size_t(skin)] - 1));
                        v[i].joints[k] = std::uint8_t(skinFirst[std::size_t(skin)] + std::size_t(joint));
                        v[i].weights[k] = std::max(extra[i * 4 + std::size_t(k)], 0.0f);
                        sum += v[i].weights[k];
                    }
                    if (sum > 0) for (float& w : v[i].weights) w /= sum;
                    else v[i].weights[0] = 1;
                }
            }
            if (!weighted) {  // moved whole by its node
                if (rigid[n] < 0) {
                    if (out.palettes.size() >= 256) return fail("more than 256 joints in the model");
                    rigid[n] = int(out.palettes.size());
                    out.palettes.push_back({int(n), identity()});
                }
                for (std::size_t i = 0; i < count; ++i) {
                    v[i].joints[0] = std::uint8_t(rigid[n]);
                    v[i].weights[0] = 1;
                }
            }
            surface.firstIndex = std::uint32_t(out.indices.size());
            if (prim.get("indices") != nullptr) {
                if (!read(prim.at("indices").integer(), 1, values)) return fail("a mesh's indices cannot be read");
                for (const float i : values) {
                    if (i < 0 || std::size_t(i) >= count) return fail("a mesh's index is past its vertices");
                    out.indices.push_back(std::uint16_t(i));
                }
            } else {
                for (std::size_t i = 0; i < count; ++i) out.indices.push_back(std::uint16_t(i));
            }
            surface.indexCount = std::uint32_t(out.indices.size() - surface.firstIndex);
            surface.indexCount -= surface.indexCount % 3;
            out.indices.resize(surface.firstIndex + surface.indexCount);
            if (!tangents) makeTangents(v, count, out.indices.data() + surface.firstIndex, surface.indexCount);
            if (const Json& material = root.at("materials").at(std::size_t(prim.at("material").integer())); material.kind == Json::Object) {
                const int texture = material.at("pbrMetallicRoughness").at("baseColorTexture").at("index").integer();
                surface.image = std::max(image(root.at("textures").at(std::size_t(texture)).at("source").integer()), -1);
                if (const Json* factor = material.at("pbrMetallicRoughness").get("baseColorFactor"); factor != nullptr && factor->items.size() == 4) {
                    const auto byte = [&](std::size_t k) { return std::uint32_t(std::lround(std::clamp(factor->items[k].num(), 0.0, 1.0) * 255.0)); };
                    surface.colour = byte(3) << 24 | byte(0) << 16 | byte(1) << 8 | byte(2);
                }
                // Its surface maps, on the first UVs (a second set is not read).
                const auto picture = [&](const Json& info) {
                    if (info.kind != Json::Object || info.at("texCoord").integer(0) != 0) return -1;
                    return std::max(image(root.at("textures").at(std::size_t(info.at("index").integer())).at("source").integer()), -1);
                };
                const Json& pbr = material.at("pbrMetallicRoughness");
                surface.normalImage = picture(material.at("normalTexture"));
                surface.normalScale = float(material.at("normalTexture").at("scale").num(1.0));
                surface.metalRoughImage = picture(pbr.at("metallicRoughnessTexture"));
                surface.occlusionImage = picture(material.at("occlusionTexture"));
                surface.occlusion = float(std::clamp(material.at("occlusionTexture").at("strength").num(1.0), 0.0, 1.0));
                surface.roughness = float(std::clamp(pbr.at("roughnessFactor").num(1.0), 0.0, 1.0));
                surface.metallic = float(std::clamp(pbr.at("metallicFactor").num(1.0), 0.0, 1.0));
                surface.blend = material.at("alphaMode").text == "BLEND";
                surface.cutout = material.at("alphaMode").text == "MASK";
                surface.doubleSided = material.at("doubleSided").kind == Json::Bool && material.at("doubleSided").number != 0;
            }
            if (surface.indexCount != 0) out.surfaces.push_back(surface);
        }
    }
    if (out.surfaces.empty()) return fail("no triangle mesh in it");
    if (out.palettes.size() > 256) return fail("more than 256 joints in the model");
    out.joints = out.palettes.size();
    out.jointBox.assign(out.joints, {1e30f, 1e30f, 1e30f, -1e30f, -1e30f, -1e30f});
    for (const GltfModel::Vertex& v : out.vertices)
        for (int k = 0; k < 4; ++k)
            if (v.weights[k] > 0)
                for (std::size_t a = 0; a < 3; ++a) {
                    std::array<float, 6>& box = out.jointBox[v.joints[k]];
                    box[a] = std::min(box[a], v.position[a]);
                    box[3 + a] = std::max(box[3 + a], v.position[a]);
                }

    // The clips: each animation's channels.
    for (const Json& a : root.at("animations").items) {
        GltfModel::Clip clip;
        clip.name = a.at("name").text;
        std::vector<Channel> made;
        for (const Json& c : a.at("channels").items) {
            const Json& sampler = a.at("samplers").at(std::size_t(c.at("sampler").integer()));
            const std::string& path = c.at("target").at("path").text;
            Channel channel;
            channel.node = c.at("target").at("node").integer();
            channel.path = path == "translation" ? 0 : path == "rotation" ? 1 : path == "scale" ? 2 : -1;
            channel.width = channel.path == 1 ? 4 : 3;
            if (channel.node < 0 || std::size_t(channel.node) >= nodeCount || channel.path < 0 || !read(sampler.at("input").integer(), 1, channel.times) || channel.times.empty() ||
                !read(sampler.at("output").integer(), channel.width, channel.values))
                continue;
            const std::string& how = sampler.at("interpolation").text;
            channel.step = how == "STEP";
            if (how == "CUBICSPLINE") {  // its keys alone (in-tangent, value, out-tangent a key): read as LINEAR
                std::vector<float> keys;
                for (std::size_t k = 0; k < channel.times.size() && (k * 3 + 2) * std::size_t(channel.width) <= channel.values.size(); ++k)
                    keys.insert(keys.end(), channel.values.begin() + std::ptrdiff_t((k * 3 + 1) * std::size_t(channel.width)),
                                channel.values.begin() + std::ptrdiff_t((k * 3 + 2) * std::size_t(channel.width)));
                channel.values = std::move(keys);
            }
            if (channel.values.size() < channel.times.size() * std::size_t(channel.width)) continue;
            clip.seconds = std::max(clip.seconds, channel.times.back());
            made.push_back(std::move(channel));
        }
        out.clips.push_back(std::move(clip));
        out.channels.push_back(std::move(made));
    }
    if (out.clips.empty()) {
        out.clips.push_back({"rest", 0});
        out.channels.emplace_back();
    }
    return true;
}

}  // namespace native_game
