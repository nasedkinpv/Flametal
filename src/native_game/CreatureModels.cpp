#include "CreatureModels.h"

#include "GltfModel.h"

#include "Stats.h"

#include <fstream>

#include "dk2_archive/WadResource.h"
#include "dk2_jobs/JobPool.h"
#include "dk2_mesh/AnimatedKmfFrame.h"
#include "dk2_mesh/KmfMaterialResource.h"
#include "dk2_mesh/StaticKmfResource.h"
#include "dk2_render/FrameProtocol.h"
#include "dk2_ui/Ui.h"

#include <lodepng.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <iterator>
#include <utility>
#include <cctype>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <cstdio>
#include <cstring>

namespace native_game {
namespace {

constexpr std::size_t kArtResources = 0x20;   // Creatures.kwd: 39 ArtResources from here
constexpr std::size_t kArtResourceBytes = 84; // name[64] + settings[20]
constexpr std::uint8_t kTypeMesh = 5;
constexpr std::uint8_t kTypeAnimatedMesh = 6;
constexpr std::uint32_t kTextureWireBase = 1000001u;  // open-ended (effects load hundreds of frames): above every fixed id (backdrop 90001.., marker 95000, shadow masks 97001.., minimap 98001)
constexpr std::size_t kMaxWadMember = 32u << 20;
constexpr std::size_t kMaxProjected = 64u << 20;
constexpr float kUvScale = 1.0f / 32768.0f;    // packed u16 UV, as the original (0x66FB58)

float bitsToFloat(std::uint32_t w) {
    float f;
    std::memcpy(&f, &w, sizeof f);
    return f;
}

// Two colours (0xAARRGGBB) multiplied, channel by channel.
std::uint32_t tinted(std::uint32_t a, std::uint32_t b) {
    if (b == 0xFFFFFFFFu) return a;
    std::uint32_t out = 0;
    for (int k = 0; k < 32; k += 8) out |= (((a >> k) & 0xFFu) * ((b >> k) & 0xFFu) + 127u) / 255u << k;
    return out;
}

template <class T> void put(std::vector<std::uint8_t>& out, const T& v) {
    const auto* b = reinterpret_cast<const std::uint8_t*>(&v);
    out.insert(out.end(), b, b + sizeof v);
}

}  // namespace

struct CreatureModels::Animation {
    std::vector<std::uint8_t> kmf;
    std::uint32_t frames = 0;  // usable whole frames (decoder needs frame < count - 1)
    double fps = 20;
    std::vector<std::uint32_t> materialTexture;  // wire id per material ordinal
    std::vector<std::string> materialNames;      // its texture's name
    std::vector<std::uint32_t> uniqueTexture;    // the "unique_" row, filled when first drawn so
    std::vector<std::uint32_t> materialFlags;    // DK2M draw flags per material ordinal
    std::map<std::uint32_t, dk2::native_mesh::OwnedStaticKmfResource> frameCache;
    // Posed by the GPU: its clip's id (0: not registered), whether it was tried, and its surfaces
    // as the clip has them - runs of its vertices and indices, a material each.
    struct ClipSurface { std::uint32_t firstVertex, vertexCount, firstIndex, indexCount, material; };
    std::uint32_t clipId = 0;
    bool clipTried = false;
    std::uint32_t clipDecoded = 0;  // frames decoded towards its registration
    std::uint32_t clipPoints = 0;   // points a frame
    std::vector<std::uint8_t> clipCasts;  // a point: whether a surface that casts (not a glow) has it
    std::uint64_t clipShape = 0;    // its triangles over the points' numbers: two clips of one model have the same
    std::vector<ClipSurface> clipSurfaces;
    std::vector<std::array<float, 6>> clipBounds;  // a frame's points' box in the model's space: lo, hi
    // A glTF model's clip (GltfModel.h): the model its clips share, and which of its clips this is.
    // Nothing of the game's formats is behind it. Skinned by its bones (emitSkin), or - for a host that
    // poses clips but does not skin - baked into points a frame the first time it is drawn so.
    std::shared_ptr<Shape> shape;
    std::size_t gltfClip = 0;
    std::vector<std::uint32_t> materialColour;  // a material's own colour (glTF baseColorFactor), 0xAARRGGBB: the tint is multiplied by it
    std::vector<float> bakedPoints;
    std::vector<DK2MClipVertex> bakedVertices;  // the shape's, with this clip's normals
};

struct CreatureModels::Shape {
    GltfModel gltf;
    std::vector<DK2MClipVertex> vertices;  // a vertex its own point; the bind pose's normals
    std::vector<float> tangents;           // with surface maps: a vertex's tangent and its bitangent's side (4 floats); else none
    std::vector<std::uint16_t> indices;
    std::vector<Animation::ClipSurface> surfaces;
    std::uint32_t skinId = 0;  // registered with the host as a skin: its clip id
    // Its outline for the shadows (poseOutline): the vertices kept. Made when first asked.
    std::vector<std::uint32_t> outlineVertices;
    bool outlined = false;
    void outline();
};

// Its points for the shadows (poseOutline): vertices on one cell of a grid 1/32 of the model's height, of one bone
// (the one weighing most), taken as one - the first.
void CreatureModels::Shape::outline() {
    outlined = true;
    const std::vector<GltfModel::Vertex>& v = gltf.vertices;
    if (v.empty()) return;
    float lo[3] = {1e30f, 1e30f, 1e30f}, hi[3] = {-1e30f, -1e30f, -1e30f};
    for (const GltfModel::Vertex& p : v)
        for (int k = 0; k < 3; ++k) lo[k] = std::min(lo[k], p.position[k]), hi[k] = std::max(hi[k], p.position[k]);
    const float cell = std::max(hi[1] - lo[1], 1e-3f) / 32.0f;
    std::unordered_map<std::uint64_t, bool> kept;  // grid cell and bone
    for (std::uint32_t i = 0; i < v.size(); ++i) {
        int bone = 0;
        for (int k = 1; k < 4; ++k) if (v[i].weights[k] > v[i].weights[bone]) bone = k;
        std::uint64_t key = v[i].joints[bone];
        for (int k = 0; k < 3; ++k) key = key * 4099u + std::uint64_t(std::max(0.0f, (v[i].position[k] - lo[k]) / cell));
        if (kept.emplace(key, true).second) outlineVertices.push_back(i);
    }
    if (std::getenv("DK2_STATS")) std::fprintf(stderr, "NATIVE_MODELS outline: %zu of %zu vertices\n", outlineVertices.size(), v.size());
}

namespace {
// A KMF material's draw flags from its descriptor (kmfMapLegacyDescriptorFlags):
// raw bit 4 (descriptor 0x20) is the "#ADD#" glows - strikes, arrows, beams -
// added; raw bit 1 (descriptor 0x1) a texture with cut-outs - wings, bars,
// chains, gates, cobwebs, the bookcase's frame - blended by its alpha, the
// cut-outs discarded so the rest hides what is behind it. Everything else is
// opaque. (Read as the engine's draw bits, 0x1 was ONE/ONE: a wooden frame
// glowed through.)
// Descriptor 0x200 (raw bit 6) is the engine's depth-sorted triangles (FrameProtocol DEPTH_SORT):
// drawn after the rest, far first - a translucent surface over others (a mod's bath water).
std::uint32_t drawFlagsOf(std::uint32_t descriptor) {
    const std::uint32_t sort = (descriptor & 0x200u) ? std::uint32_t(DK2M_DRAW_MESH_DEPTH_SORT) : 0u;
    if (descriptor & 0x20u) return DK2M_DRAW_MESH_ADDITIVE | DK2M_DRAW_MESH_Z_ENABLE | sort;
    if (descriptor & 0x1u) return DK2M_DRAW_MESH_ALPHA_BLEND | DK2M_DRAW_MESH_ALPHA_TEST | DK2M_DRAW_MESH_Z_ENABLE | DK2M_DRAW_MESH_Z_WRITE | sort;
    return DK2M_DRAW_MESH_Z_ENABLE | DK2M_DRAW_MESH_Z_WRITE | sort;
}
}  // namespace

CreatureModels::CreatureModels() = default;
CreatureModels::~CreatureModels() = default;

bool CreatureModels::init(std::vector<std::uint8_t> wad, std::vector<std::uint8_t> textureIndex,
                          std::vector<std::uint8_t> textureData, std::string& error) {
    wad_ = std::move(wad);
    textureIndexBytes_ = std::move(textureIndex);
    textureData_ = std::move(textureData);
    if (wad_.empty()) { error = "Meshes.WAD is empty or unreadable"; return false; }
    if (!cache_.parseIndex(textureIndexBytes_.data(), textureIndexBytes_.size())) { error = "bad EngineTextures.dir"; return false; }
    return true;
}

std::uint32_t CreatureModels::addTexture(const std::string& name, std::uint16_t width, std::uint16_t height,
                                         const std::vector<std::uint8_t>& bgra) {
    if (const auto it = textureIds_.find(name); it != textureIds_.end()) return it->second;
    const std::uint32_t id = kTextureWireBase + static_cast<std::uint32_t>(textures_.size());
    DK2MTextureUpdateCommand up{};
    up.header.type = DK2M_COMMAND_TEXTURE_UPDATE;
    up.header.size = static_cast<std::uint32_t>(sizeof up + bgra.size());
    up.texture_id = id;
    up.width = width;
    up.height = height;
    up.row_pitch = width * 4u;
    up.data_size = static_cast<std::uint32_t>(bgra.size());
    put(textureCommands_, up);
    textureCommands_.insert(textureCommands_.end(), bgra.begin(), bgra.end());
    ++textureCommandCount_;
    textures_.push_back({id, width, height, name, textureCommands_.size()-bgra.size(), up.row_pitch});
    return textureIds_[name] = id;
}

// A model surface's occlusion, roughness and metal as one picture (DK2MTextureMapsCommand.surface_texture_id):
// glTF's metallicRoughness (green, blue) with its occlusion in red - as it comes when the file packs them in one,
// put together here when it does not (the occlusion taken at the other's size). White where it has none of a
// kind: the factors alone, no occlusion. 0: neither.
std::uint32_t CreatureModels::surfaceMap(const std::string& model, const GltfModel& gltf, const GltfModel::Surface& surface) {
    const int mr = surface.metalRoughImage, ao = surface.occlusionImage;
    if (mr < 0 && ao < 0) return 0;
    const std::string as = "model " + model + " surface " + std::to_string(mr) + " " + std::to_string(ao);
    if (const auto known = textureIds_.find(as); known != textureIds_.end()) return known->second;
    const GltfModel::Image& base = gltf.images[std::size_t(mr >= 0 ? mr : ao)];
    if (base.width > 0xFFFFu || base.height > 0xFFFFu) return 0;
    std::vector<std::uint8_t> bgra(base.bgra.size(), 0xFF);
    for (std::size_t i = 0; i + 3 < bgra.size(); i += 4) {
        if (mr >= 0) { bgra[i] = base.bgra[i]; bgra[i + 1] = base.bgra[i + 1]; }  // blue metal, green roughness
        if (ao == mr) bgra[i + 2] = base.bgra[i + 2];                              // red occlusion: the same picture
    }
    if (ao >= 0 && ao != mr) {
        const GltfModel::Image& o = gltf.images[std::size_t(ao)];
        for (unsigned y = 0; y < base.height && o.width != 0 && o.height != 0; ++y)
            for (unsigned x = 0; x < base.width; ++x)
                bgra[(std::size_t(y) * base.width + x) * 4 + 2] =
                    o.bgra[(std::size_t(y * o.height / base.height) * o.width + x * o.width / base.width) * 4 + 2];
    }
    return addTexture(as, std::uint16_t(base.width), std::uint16_t(base.height), bgra);
}

std::uint32_t CreatureModels::texture(const std::string& name) {
    if (const auto it = textureIds_.find(name); it != textureIds_.end()) return it->second;
    dk2::native_texture::OwnedTqiaTexture tex;
    std::uint32_t id = 0;
    if (cache_.acquire(textureData_.data(), textureData_.size(), name, 0, tex)) {
        // A "&mask&" texture that carries no alpha of its own decodes with one middling value in every
        // texel (the front end's level arrows: plain yellow, alpha 128 throughout), which the alpha
        // test then cut into speckles: with nothing to mask by, it is opaque.
        if (name.find("&mask&") != std::string::npos && tex.pixels.size() >= 4 && tex.rowStrideBytes >= std::size_t(tex.width) * 4) {
            bool flat = true;
            for (std::size_t y = 0; y < tex.height && flat; ++y)
                for (std::size_t x = 0; x < tex.width; ++x)
                    if (tex.pixels[y * tex.rowStrideBytes + x * 4 + 3] != tex.pixels[3]) { flat = false; break; }
            if (flat && tex.pixels[3] != 0)
                for (std::size_t y = 0; y < tex.height; ++y)
                    for (std::size_t x = 0; x < tex.width; ++x) tex.pixels[y * tex.rowStrideBytes + x * 4 + 3] = 255;
        }
        id = kTextureWireBase + static_cast<std::uint32_t>(textures_.size());
        DK2MTextureUpdateCommand up{};
        up.header.type = DK2M_COMMAND_TEXTURE_UPDATE;
        up.header.size = static_cast<std::uint32_t>(sizeof up + tex.pixels.size());
        up.texture_id = id;
        up.width = tex.width;
        up.height = tex.height;
        up.row_pitch = static_cast<std::uint32_t>(tex.rowStrideBytes);
        up.data_size = static_cast<std::uint32_t>(tex.pixels.size());
        put(textureCommands_, up);
        textureCommands_.insert(textureCommands_.end(), tex.pixels.begin(), tex.pixels.end());
        ++textureCommandCount_;
        textures_.push_back({id, static_cast<std::uint16_t>(tex.width), static_cast<std::uint16_t>(tex.height), name,
                             textureCommands_.size()-tex.pixels.size(), up.row_pitch});
    } else {
        std::vector<std::uint8_t> bgra;
        unsigned w = 0, h = 0;
        if (modImage(name, bgra, w, h)) {  // a mod's own picture
            const std::uint32_t own = addTexture(name, std::uint16_t(w), std::uint16_t(h), bgra);
            modPictures_.insert(own);
            return own;
        }
        std::fprintf(stderr, "NATIVE_MODELS missing texture %s\n", name.c_str());
    }
    return textureIds_[name] = id;
}

std::string CreatureModels::modFile(const std::string& name) const {
    std::string file = name;
    for (char& ch : file)
        if (static_cast<unsigned char>(ch) < 0x20 || std::strchr("\\/:*?\"<>|", ch) != nullptr) ch = '_';
    const auto lower = [](std::string s) {
        for (char& ch : s) ch = char(std::tolower(static_cast<unsigned char>(ch)));
        return s;
    };
    const std::string wanted = lower(file + ".png");
    for (const std::string& dir : imageDirs_) {
        std::error_code ec;
        for (const auto& e : std::filesystem::directory_iterator(dir, ec))
            if (lower(e.path().filename().string()) == wanted) return e.path().string();
    }
    return {};
}

bool CreatureModels::modImage(const std::string& name, std::vector<std::uint8_t>& bgra, unsigned& width, unsigned& height) const {
    const std::string path = modFile(name);
    if (path.empty()) return false;
    std::vector<std::uint8_t> rgba;
    if (lodepng::decode(rgba, width, height, path) != 0 || width == 0 || height == 0 || width > 4096 || height > 4096) {
        std::fprintf(stderr, "NATIVE_MODELS unreadable %s\n", path.c_str());
        return false;
    }
    bgra.resize(rgba.size());
    for (std::size_t i = 0; i < rgba.size(); i += 4) {
        bgra[i] = rgba[i + 2];
        bgra[i + 1] = rgba[i + 1];
        bgra[i + 2] = rgba[i];
        bgra[i + 3] = rgba[i + 3];
    }
    return true;
}

bool CreatureModels::modPicture(std::uint32_t texture) const { return modPictures_.count(texture) != 0; }

double CreatureModels::pickAlpha(std::uint32_t id,double u,double v) const {
    if (id-kTextureWireBase>=textures_.size()) return 1;
    const auto& tex=textures_[id-kTextureWireBase];
    if (!tex.width || !tex.height) return 1;
    const double x=(u-std::floor(u))*tex.width-0.5,y=(v-std::floor(v))*tex.height-0.5;
    const int ix=int(std::floor(x)),iy=int(std::floor(y));
    const auto a=[&](int i,int j) {
        return textureCommands_[tex.pixels+(j+tex.height)%tex.height*tex.pitch+(i+tex.width)%tex.width*4+3]/255.;
    };
    const double fx=x-ix,fy=y-iy;
    return (1-fy)*((1-fx)*a(ix,iy)+fx*a(ix+1,iy))+fy*((1-fx)*a(ix,iy+1)+fx*a(ix+1,iy+1));
}

CreatureModels::Animation* CreatureModels::load(const std::uint8_t* art) {
    if (art[80] != kTypeAnimatedMesh && art[80] != kTypeMesh) return nullptr;
    const std::string name = dk2::data::fixedString(art, 64);
    if (name.empty()) return nullptr;
    Animation* anim = loadMember(meshName(name), art[80] == kTypeAnimatedMesh);
    if (anim != nullptr && art[80] == kTypeAnimatedMesh) {
        std::uint32_t fps = 0;
        std::memcpy(&fps, art + 72, 4);  // settings.anim.fps
        if (fps > 0 && fps < 1000) anim->fps = fps;
    }
    return anim;
}

CreatureModels::Animation* CreatureModels::loadMember(const std::string& name, bool animated, bool unlit) {
    const std::string key = unlit ? name + "#unlit" : name;
    if (const auto it = animations_.find(key); it != animations_.end()) return it->second.get();
    std::unique_ptr<Animation>& slotEntry = animations_[key];  // null until loaded successfully

    const std::string member = name + ".kmf";
    auto anim = std::make_unique<Animation>();
    if (files_ != nullptr && files_->modded("Data/Meshes/" + member)) {  // a mod's mesh replaces the WAD's
        std::ifstream f(files_->path("Data/Meshes/" + member), std::ios::binary);
        anim->kmf.assign(std::istreambuf_iterator<char>(f), {});
    } else {
        const auto wr = dk2::native_archive::acquireWadResource(wad_.data(), wad_.size(), member.c_str(), member.size(),
                                                                kMaxWadMember);
        if (wr.status != dk2::native_archive::WadResourceStatus::Acquired) {
            std::fprintf(stderr, "NATIVE_MODELS missing %s (status %u)\n", member.c_str(), unsigned(wr.status));
            return nullptr;
        }
        anim->kmf = wr.resource.bytes;
    }
    // What the file is, whatever it was asked as: a member drawn as a room's piece may be a clip
    // (the front end's gem holder and light beams), and a few plain pieces carry normals the strict
    // reading refuses (the campaign map's level 18): those are read as the unlit ones are.
    if (anim->kmf.size() >= 24) {
        std::uint32_t kind = 0;
        std::memcpy(&kind, anim->kmf.data() + 20, 4);
        if (kind == 2) animated = true;
    }
    auto mats = dk2::native_mesh::decodeKmfMaterialResource(anim->kmf.data(), anim->kmf.size(), 0u, 1u << 20, unlit);
    if (mats.status != dk2::native_mesh::KmfMaterialResourceStatus::Decoded && !unlit) {
        unlit = true;
        mats = dk2::native_mesh::decodeKmfMaterialResource(anim->kmf.data(), anim->kmf.size(), 0u, 1u << 20, unlit);
    }
    if (mats.status != dk2::native_mesh::KmfMaterialResourceStatus::Decoded) {
        std::fprintf(stderr, "NATIVE_MODELS bad materials in %s (status %u)\n", member.c_str(), unsigned(mats.status));
        return nullptr;
    }
    for (const auto& m : mats.resource.materials) {
        anim->materialTexture.push_back(m.textureNames.empty() ? 0u : texture(m.textureNames.front()));
        anim->materialNames.push_back(m.textureNames.empty() ? std::string() : m.textureNames.front());
        // A material on the game's water (Water0, its first frame: the torture trough's, a mod's pool)
        // is drawn by the liquid shader as the map's water is - translucent, after the rest.
        // NATIVE POLICY (the original animates the frames on the mesh).
        const bool water = !m.textureNames.empty() && m.textureNames.front() == "Water0";
        anim->materialFlags.push_back(water ? DK2M_DRAW_MESH_ALPHA_BLEND | DK2M_DRAW_MESH_LIQUID_WATER | DK2M_DRAW_MESH_Z_ENABLE |
                                                  DK2M_DRAW_MESH_DEPTH_SORT
                                            : drawFlagsOf(m.descriptorFlags));
    }
    if (!animated) {
        auto st = dk2::native_mesh::decodeStaticKmfResource(anim->kmf.data(), anim->kmf.size(), kMaxProjected, unlit);
        if (st.status != dk2::native_mesh::StaticKmfResourceStatus::Decoded) {
            std::fprintf(stderr, "NATIVE_MODELS cannot decode static %s (status %u)\n", member.c_str(), unsigned(st.status));
            return nullptr;
        }
        anim->frames = 1;
        anim->frameCache.emplace(0u, std::move(st.mesh));
        slotEntry = std::move(anim);
        return slotEntry.get();
    }
    dk2::native_mesh::AnimatedKmfFrameResult first;
    dk2::native_mesh::dk2NativeDecodeAnimatedKmfFrame(anim->kmf.data(), anim->kmf.size(), 0u, kMaxProjected, first);
    if (first.status != dk2::native_mesh::AnimatedKmfFrameStatus::Decoded || first.sourceFrameCount < 2) {
        std::fprintf(stderr, "NATIVE_MODELS cannot decode %s (status %u)\n", member.c_str(), unsigned(first.status));
        return nullptr;
    }
    anim->frames = first.sourceFrameCount - 1;
    anim->frameCache.emplace(0u, std::move(first.mesh));
    slotEntry = std::move(anim);
    return slotEntry.get();
}

bool CreatureModels::emit(const dk2::data::Definition& creature, AnimSlot slot, double seconds, float x, float y,
                          float z, float heading, std::uint32_t tint, std::vector<std::uint8_t>& out,
                          std::uint32_t& commands, bool loop, Silhouette* silhouette, float roll, float pitch, bool unique,
                          float scale) {
    const auto art = [&](AnimSlot s) {
        return creature.raw.data() + kArtResources + std::size_t(static_cast<int>(s)) * kArtResourceBytes;
    };
    // A mod's skinned model for it: its clip for the move, drawn as the game's own are.
    if (const auto named = creatureModels_.find(creature.id); named != creatureModels_.end())
        if (Model* m = model(named->second))
            if (Animation* clip = modelClip(*m, slot, seconds)) {
                // In the hand the game's own clips hang the body below its origin, the scruff. A model with no
                // `in_hand` (or `held`) clip is drawn standing: lowered by its height, so its head is at the
                // pinch and it does not stand up into the camera. NATIVE POLICY. (Up is -z.)
                if (slot == AnimSlot::InHand && clipNameFor(slot, [&](const char* n) { return m->byName.count(n) != 0; }) == nullptr)
                    z += m->height * scale;
                return emitArt(clip, seconds, x, y, z, heading, tint, out, commands, loop, kFacing, silhouette, scale, pitch, roll);
            }
    Animation* anim = load(art(slot));
    if (anim == nullptr && slot == AnimSlot::Dance) anim = load(art(AnimSlot::Happy));  // as 0x494880 falls back
    if (anim == nullptr && slot == AnimSlot::Cast) anim = load(art(AnimSlot::Melee));  // a caster without a casting move swings
    if (anim == nullptr && slot != AnimSlot::Idle) anim = load(art(AnimSlot::Idle));
    // The second texture row (render info +0xAC, 0x59A3C0 "unique_%s"): every material's "unique_" twin.
    // NATIVE POLICY: a material with no twin keeps its texture (the original draws it white).
    struct Bank { bool& on; ~Bank() { on = false; } } bank{uniqueBank_};
    uniqueBank_ = unique;
    if (unique && anim != nullptr && anim->uniqueTexture.empty())
        for (std::size_t i = 0; i < anim->materialNames.size(); ++i) {
            const std::string& name = anim->materialNames[i];
            const std::uint32_t twin = name.empty() || !cache_.contains("Unique_" + name, 0) ? 0u : texture("Unique_" + name);
            anim->uniqueTexture.push_back(twin != 0 ? twin : anim->materialTexture[i]);
        }
    // The model's forward is its +y: a roll about it is a tilt about y.
    return anim != nullptr && emitArt(anim, seconds, x, y, z, heading, tint, out, commands, loop, kFacing, silhouette, scale, pitch, roll);
}

bool CreatureModels::emitObject(const dk2::data::Definition& object, double seconds, float x, float y, float z,
                                float heading, std::vector<std::uint8_t>& out, std::uint32_t& commands, std::size_t art,
                                Silhouette* silhouette, std::uint32_t tint, float tiltX, float tiltY, float fraction, bool once) {
    if (object.raw.size() < art + kArtResourceBytes) return false;
    Animation* anim = load(object.raw.data() + art);
    if (anim == nullptr && art != kObjectMesh) anim = load(object.raw.data() + kObjectMesh);
    return anim != nullptr && emitArt(anim, seconds, x, y, z, heading, tint, out, commands, !once, kFacing, silhouette, 1.0f, tiltX, tiltY, fraction);
}

// A mod's model, read once (GltfModel.h): every clip an Animation, the model's skeleton, vertices and
// triangles shared between them, its pictures uploaded under names of their own.
CreatureModels::Model* CreatureModels::model(const std::string& name) {
    if (const auto it = models_.find(name); it != models_.end()) return it->second.get();
    std::unique_ptr<Model>& slot = models_[name];  // null until read
    const std::string relative = "Data/Models/" + name + (name.size() > 4 && name.compare(name.size() - 4, 4, ".glb") == 0 ? "" : ".glb");
    std::vector<std::uint8_t> bytes;
    if (files_ != nullptr) {
        std::ifstream f(files_->path(relative), std::ios::binary);
        bytes.assign(std::istreambuf_iterator<char>(f), {});
    }
    auto shape = std::make_shared<Shape>();
    GltfModel& gltf = shape->gltf;
    std::string error;
    constexpr float kFramesASecond = 20.0f;  // as the game's own clips play (a clip's time is counted in them)
    if (bytes.empty() || !loadGltf(bytes, gltf, error)) {
        std::fprintf(stderr, "NATIVE_MODELS model %s: %s\n", relative.c_str(), bytes.empty() ? "no such file in the game folder or a mod" : error.c_str());
        return nullptr;
    }
    std::vector<std::uint32_t> textures, flags, colours;
    const auto picture = [&](int image) -> std::uint32_t {  // a picture of the model uploaded once, its wire id (0: none)
        if (image < 0) return 0;
        const GltfModel::Image& im = gltf.images[std::size_t(image)];
        const std::string as = "model " + name + " " + std::to_string(image) + (im.name.empty() ? "" : " " + im.name);
        const auto known = textureIds_.find(as);
        return known != textureIds_.end() ? known->second
               : im.width <= 0xFFFFu && im.height <= 0xFFFFu ? addTexture(as, std::uint16_t(im.width), std::uint16_t(im.height), im.bgra) : 0u;
    };
    bool mapped = false;
    for (std::size_t i = 0; i < gltf.surfaces.size(); ++i) {
        const GltfModel::Surface& surface = gltf.surfaces[i];
        shape->surfaces.push_back({surface.firstVertex, surface.vertexCount, surface.firstIndex, surface.indexCount, std::uint32_t(i)});
        const std::uint32_t id = picture(surface.image);
        // Every surface of a model is lit per pixel (where the host does it): by its own maps when it brings
        // them (mods/README.md "What a model may bring"), else by its own normals alone.
        if (id != 0) {
            DK2MTextureMapsCommand maps{};
            maps.header.type = DK2M_COMMAND_TEXTURE_MAPS;
            maps.header.size = sizeof maps;
            maps.texture_id = id;
            maps.normal_texture_id = picture(surface.normalImage);
            maps.surface_texture_id = surfaceMap(name, gltf, surface);
            maps.normal_scale = surface.normalScale;
            maps.occlusion = surface.occlusionImage >= 0 ? surface.occlusion : 0.0f;
            maps.roughness = surface.roughness;
            maps.metallic = surface.metallic;
            maps.flags = surface.doubleSided ? DK2M_TEXTURE_MAPS_TWO_SIDED : 0u;
            put(textureCommands_, maps);
            ++textureCommandCount_;
            mapped = mapped || maps.normal_texture_id != 0;
        }
        textures.push_back(id);
        colours.push_back(surface.colour);
        flags.push_back(surface.blend ? DK2M_DRAW_MESH_ALPHA_BLEND | DK2M_DRAW_MESH_Z_ENABLE | DK2M_DRAW_MESH_DEPTH_SORT
                                      : surface.cutout ? DK2M_DRAW_MESH_ALPHA_BLEND | DK2M_DRAW_MESH_ALPHA_TEST | DK2M_DRAW_MESH_Z_ENABLE | DK2M_DRAW_MESH_Z_WRITE
                                                       : DK2M_DRAW_MESH_Z_ENABLE | DK2M_DRAW_MESH_Z_WRITE);
    }
    for (std::size_t i = 0; i < gltf.vertices.size(); ++i) {
        DK2MClipVertex v{};
        v.point = std::uint32_t(i);  // a vertex is its own point: nothing is welded
        v.nx = gltf.vertices[i].normal[0];  // the bind pose's, as the file has it: turned by the bones (a baked clip has its own)
        v.ny = gltf.vertices[i].normal[1];
        v.nz = gltf.vertices[i].normal[2];
        v.u = gltf.vertices[i].uv[0];
        v.v = gltf.vertices[i].uv[1];
        // A skin's colour before lighting is its occlusion (FrameProtocol.h v26): grey, white open (_OCCLUSION; else white).
        const std::uint32_t open = std::uint32_t(std::lround(std::clamp(gltf.vertices[i].occlusion, 0.0f, 1.0f) * 255.0f));
        v.base_color = 0xFF000000u | open << 16 | open << 8 | open;
        shape->vertices.push_back(v);
    }
    if (mapped)  // the normal maps' frame: turned with the normals by the host (DK2MClipRegisterCommand.tangent_count)
        for (const GltfModel::Vertex& v : gltf.vertices) shape->tangents.insert(shape->tangents.end(), v.tangent, v.tangent + 4);
    if (gltf.joints != 0) shape->outline();  // its points for the shadows, made now: posing them is then read-only (poseOutline)
    // glTF's triangles turn the other way from the game's: the second and third corner change places.
    shape->indices = gltf.indices;
    for (std::size_t i = 0; i + 2 < shape->indices.size(); i += 3) std::swap(shape->indices[i + 1], shape->indices[i + 2]);
    auto made = std::make_unique<Model>();
    for (const GltfModel::Vertex& v : gltf.vertices) made->height = std::max(made->height, v.position[1]);
    for (std::size_t c = 0; c < gltf.clips.size(); ++c) {
        const GltfModel::Clip& clip = gltf.clips[c];
        auto anim = std::make_unique<Animation>();
        anim->frames = std::uint32_t(std::clamp(std::lround(double(clip.seconds) * double(kFramesASecond)), 1L, 4096L));  // as GltfModel::bake counts them
        anim->fps = kFramesASecond;
        anim->gltfClip = c;
        anim->materialTexture = textures;
        anim->materialFlags = flags;
        anim->materialColour = colours;
        anim->materialNames.resize(textures.size());
        anim->shape = shape;
        anim->clipDecoded = anim->frames;  // nothing to decode: it is all here
        std::string key = clip.name;
        for (char& c : key) c = char(std::tolower(static_cast<unsigned char>(c)));
        made->byName.emplace(key, made->clips.size());
        made->variants[key.substr(0, key.find('.'))].push_back(made->clips.size());  // "dance.boom": a variant of "dance"
        made->clips.push_back(std::move(anim));
    }
    std::fprintf(stderr, "NATIVE_MODELS model %s: %zu vertices, %zu triangles, %zu bones, %zu clips\n", relative.c_str(), gltf.vertices.size(),
                 gltf.indices.size() / 3, gltf.joints, made->clips.size());
    slot = std::move(made);
    return slot.get();
}

// The clip a move is drawn with: modelClip, by the names of ModelClips.h.
// A move with several clips (variants, "dance.boom" ...) plays one of them for kVariantSeconds from its start, then
// another: which one, from the actor and that stretch of time - the same on every frame of it, a different one from
// creature to creature. Only the look: nothing of the game reads it. NATIVE (the original has one clip a move).
CreatureModels::Animation* CreatureModels::variantClip(Model& model, const std::string& name, double& seconds) const {
    const auto v = model.variants.find(name);
    if (v != model.variants.end() && v->second.size() > 1) {
        const double stretch = std::floor(std::max(0.0, seconds) / kVariantSeconds);
        std::uint64_t h = (actor_ + 1) * 0x9E3779B97F4A7C15ull ^ (std::uint64_t(stretch) + 0x632BE59BD9B4E019ull);
        h ^= h >> 29; h *= 0xBF58476D1CE4E5B9ull; h ^= h >> 32;
        seconds -= stretch * kVariantSeconds;
        return model.clips[v->second[h % v->second.size()]].get();
    }
    if (const auto it = model.byName.find(name); it != model.byName.end()) return model.clips[it->second].get();
    if (v != model.variants.end() && !v->second.empty()) return model.clips[v->second.front()].get();
    return nullptr;
}

CreatureModels::Animation* CreatureModels::modelClip(Model& model, AnimSlot slot, double& seconds) {
    // DK2_MODEL_CLIP=name: every skinned model in that clip, whatever its creature does - a modeller's look at one.
    static const char* const kShow = std::getenv("DK2_MODEL_CLIP");
    if (kShow != nullptr)
        if (Animation* a = variantClip(model, kShow, seconds)) return a;
    // The move's names (ModelClips.h: the contract), then "idle", then the first clip.
    if (const char* name = clipNameFor(slot, [&](const char* n) { return model.byName.count(n) != 0 || model.variants.count(n) != 0; }))
        return variantClip(model, name, seconds);
    if (const auto it = model.byName.find("idle"); it != model.byName.end()) return model.clips[it->second].get();
    return model.clips.empty() ? nullptr : model.clips.front().get();
}

bool CreatureModels::emitAnimated(const std::string& name, double seconds, float x, float y, float z, float heading,
                                  std::vector<std::uint8_t>& out, std::uint32_t& commands) {
    Animation* anim = loadMember(name, true);
    return anim != nullptr && emitArt(anim, seconds, x, y, z, heading, 0xFFFFFFFFu, out, commands, true, kFacing);
}

bool CreatureModels::emitModelClip(const dk2::data::Definition& creature, const std::string& name, double seconds, float x, float y,
                                   float z, float heading, std::uint32_t tint, std::vector<std::uint8_t>& out, std::uint32_t& commands,
                                   Silhouette* silhouette, float scale) {
    const auto named = creatureModels_.find(creature.id);
    if (named == creatureModels_.end()) return false;
    Model* m = model(named->second);
    if (m == nullptr) return false;
    std::string key = name;
    for (char& c : key) c = char(std::tolower(static_cast<unsigned char>(c)));
    Animation* clip = variantClip(*m, key, seconds);  // (a need's clip may have variants too: two pole dances)
    return clip != nullptr && emitArt(clip, seconds, x, y, z, heading, tint, out, commands, true, kFacing, silhouette, scale);
}

bool CreatureModels::emitClip(const std::string& name, int fps, double seconds, float x, float y, float z, float heading, std::uint32_t tint,
                              std::vector<std::uint8_t>& out, std::uint32_t& commands, Silhouette* silhouette, float scale) {
    Animation* anim = loadMember(meshName(name), true);
    if (anim == nullptr) return false;
    if (fps > 0) anim->fps = fps;
    return emitArt(anim, seconds, x, y, z, heading, tint, out, commands, true, kFacing, silhouette, scale);
}

double CreatureModels::duration(const dk2::data::Definition& record, std::size_t art) {
    if (record.raw.size() < art + kArtResourceBytes) return 0;
    const Animation* anim = load(record.raw.data() + art);
    return anim == nullptr || anim->fps <= 0 ? 0 : anim->frames / anim->fps;
}

double CreatureModels::duration(const dk2::data::Definition& creature, AnimSlot slot) {
    return duration(creature, kArtResources + std::size_t(slot) * kArtResourceBytes);
}

// A mod's own mesh under a renamed art (art_to...), else its base's (art_from...) when the mod
// ships none of that name.
std::string CreatureModels::meshName(const std::string& name) const {
    for (const auto& [to, from] : artFallbacks_)
        if (name.rfind(to, 0) == 0) {
            const bool shipped = files_ != nullptr && files_->modded("Data/Meshes/" + name + ".kmf");
            return shipped ? name : from + name.substr(to.size());
        }
    return name;
}

bool CreatureModels::emitMesh(const std::string& name, float x, float y, float z, float yaw,
                              std::vector<std::uint8_t>& out, std::uint32_t& commands, float scale) {
    Animation* anim = loadMember(meshName(name), false);
    return anim != nullptr && emitArt(anim, 0.0, x, y, z, yaw, 0xFFFFFFFFu, out, commands, false, 0.0f, nullptr, scale);
}

bool CreatureModels::emitHudMesh(dk2::ui::Ui& ui, const std::string& name, float x, float y, float scale, float spin,
                                 std::uint32_t frontTexture) {
    const Animation* a = loadMember(name, false, true);
    if (!a) return false;
    const auto& mesh = a->frameCache.at(0);
    struct Triangle { std::array<dk2::ui::Vertex, 3> vertices; float depth = 0; std::uint32_t texture = 0; };
    std::vector<Triangle> draw;
    const float c = std::cos(spin), s = std::sin(spin);
    for (const auto& surface : mesh.surfaces) {
        const auto& indices = surface.triangleIndices[0];
        const auto texture = surface.materialOrdinal == 1 && frontTexture != 0 ? frontTexture : a->materialTexture[surface.materialOrdinal];
        for (std::size_t i = 0; i + 2 < indices.size(); i += 3) {
            Triangle t;
            t.texture = texture;
            for (std::size_t k = 0; k < 3; ++k) {
                const auto& ev = surface.extendedVertexWords[indices[i+k]];
                const auto& g = mesh.geometryWords[ev[0]];
                const float gx = bitsToFloat(g[0]), gy = bitsToFloat(g[1]), gz = bitsToFloat(g[2]);
                t.vertices[k] = {x + (c * gx + s * gz) * scale, y - gy * scale,
                                 float(ev[4] & 0xffff) * kUvScale, float(ev[4] >> 16) * kUvScale, 0xFFFFFFFF};
                t.depth += c * gz - s * gx;
            }
            draw.push_back(t);
        }
    }
    // This unlit mesh is small and convex. Submit into the existing HUD
    // batches, farthest face first; it never intersects the world depth.
    std::stable_sort(draw.begin(), draw.end(), [](const auto& l, const auto& r) { return l.depth < r.depth; });
    for (const Triangle& t : draw) ui.triangle(t.vertices, t.texture);
    return !draw.empty();
}

// A frame of the animation, decoded once and kept; null when it cannot be.
const dk2::native_mesh::OwnedStaticKmfResource* CreatureModels::frameOf(Animation* anim, std::uint32_t frame) {
    auto it = anim->frameCache.find(frame);
    if (it == anim->frameCache.end()) {
        dk2::native_mesh::AnimatedKmfFrameResult r;
        const float f = static_cast<float>(frame);
        std::uint32_t word;
        std::memcpy(&word, &f, sizeof word);
        dk2::native_mesh::dk2NativeDecodeAnimatedKmfFrame(anim->kmf.data(), anim->kmf.size(), word, kMaxProjected, r);
        if (r.status != dk2::native_mesh::AnimatedKmfFrameStatus::Decoded) return nullptr;
        it = anim->frameCache.emplace(frame, std::move(r.mesh)).first;
    }
    return &it->second;
}

// The animation as a clip for the GPU: every frame's points, and - once, since the frames share
// them - the vertices and the triangles of its surfaces. Tried once; false (posed here from then
// on) when a frame cannot be decoded or the frames do not share those.
void CreatureModels::setActor(std::uint64_t who, double now) {
    actor_ = who;
    actorNow_ = now;
    if (std::abs(now - movesSwept_) < 5.0) return;  // those not drawn for a while (gone, or the clock went back: a load)
    movesSwept_ = now;
    for (auto it = moves_.begin(); it != moves_.end();) it = std::abs(now - it->second.seen) > 1.0 ? moves_.erase(it) : std::next(it);
}

bool CreatureModels::registerClip(Animation* anim) {
    if (anim->clipTried) return anim->clipId != 0;
    for (; anim->clipDecoded < anim->frames; ++anim->clipDecoded) {
        if (clipBudget_ <= 0.0) return false;  // more next frame
        const auto began = std::chrono::steady_clock::now();
        const bool decoded = frameOf(anim, anim->clipDecoded) != nullptr;
        clipBudget_ -= std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - began).count();
        if (!decoded) break;  // fails below, for good
    }
    anim->clipTried = true;
    // Posed here from now on, and why (DK2_STATS): each such model costs the CPU its vertices and, with the game's shadows, its mask.
    const auto no = [&](const char* why) {
        if (statsOn())
            for (const auto& [name, a] : animations_)
                if (a.get() == anim) std::fprintf(stderr, "NATIVE_CLIP_FALLBACK {\"model\":\"%s\",\"frames\":%u,\"why\":\"%s\"}\n", name.c_str(), anim->frames, why);
        return false;
    };
    std::size_t points = 0;
    std::vector<float> positions;
    std::vector<std::array<float, 6>> bounds;
    std::vector<DK2MClipVertex> vertices;
    std::vector<std::uint16_t> indices;
    std::vector<Animation::ClipSurface> surfaces;
    if (anim->shape != nullptr) {  // a glTF model's clip, for a host that does not skin: baked now
        if (anim->bakedPoints.empty()) {
            GltfModel::Baked baked;
            anim->shape->gltf.bake(anim->gltfClip, float(anim->fps), baked);
            anim->frames = baked.frames;
            anim->bakedPoints = std::move(baked.points);
            anim->clipBounds = std::move(baked.boxes);
            anim->bakedVertices = anim->shape->vertices;
            for (std::size_t i = 0; i < anim->bakedVertices.size() && i * 3 + 2 < baked.normals.size(); ++i) {
                anim->bakedVertices[i].nx = baked.normals[i * 3];
                anim->bakedVertices[i].ny = baked.normals[i * 3 + 1];
                anim->bakedVertices[i].nz = baked.normals[i * 3 + 2];
            }
            if (statsOn())
                std::fprintf(stderr, "NATIVE_MODELS baked a clip: %u frames, %.1f MB of points\n", anim->frames, double(anim->bakedPoints.size() * sizeof(float)) / 1048576.0);
        }
        points = anim->shape->vertices.size();
        if (points == 0 || points > 0xFFFFu || anim->frames == 0 || anim->bakedPoints.size() != std::size_t(anim->frames) * points * 3 ||
            anim->clipBounds.size() != anim->frames)
            return no("a model's clip is not whole");
        positions = anim->bakedPoints;
        bounds = anim->clipBounds;
        vertices = anim->bakedVertices;
        indices = anim->shape->indices;
        surfaces = anim->shape->surfaces;
    } else {
        const dk2::native_mesh::OwnedStaticKmfResource* first = frameOf(anim, 0);
        if (first == nullptr || first->geometryWords.empty() || anim->frames == 0) return no("no first frame");
        points = first->geometryWords.size();
        positions.reserve(std::size_t(anim->frames) * points * 3);
        for (std::uint32_t f = 0; f < anim->frames; ++f) {
            const dk2::native_mesh::OwnedStaticKmfResource* frame = frameOf(anim, f);
            if (frame == nullptr || frame->geometryWords.size() != points || frame->surfaces.size() != first->surfaces.size()) return no("a frame's points or surfaces differ in number");
            for (std::size_t i = 0; f != 0 && i < frame->surfaces.size(); ++i)
                if (frame->surfaces[i].materialOrdinal != first->surfaces[i].materialOrdinal ||
                    frame->surfaces[i].extendedVertexWords != first->surfaces[i].extendedVertexWords ||
                    frame->surfaces[i].triangleIndices[0] != first->surfaces[i].triangleIndices[0])
                    return no("a frame's vertices or triangles differ");
            std::array<float, 6> box = {1e30f, 1e30f, 1e30f, -1e30f, -1e30f, -1e30f};
            for (const auto& g : frame->geometryWords)
                for (int k = 0; k < 3; ++k) {
                    const float v = bitsToFloat(g[std::size_t(k)]);
                    if (!std::isfinite(v)) return no("a point is not a number");
                    positions.push_back(v);
                    box[std::size_t(k)] = std::min(box[std::size_t(k)], v);
                    box[std::size_t(3 + k)] = std::max(box[std::size_t(3 + k)], v);
                }
            bounds.push_back(box);
        }
        for (const auto& surface : first->surfaces) {
            const auto& triangles = surface.triangleIndices[0];
            if (triangles.empty() || surface.extendedVertexWords.empty()) continue;
            const std::uint32_t flags = surface.materialOrdinal < anim->materialFlags.size() ? anim->materialFlags[surface.materialOrdinal]
                                                                                             : DK2M_DRAW_MESH_Z_ENABLE | DK2M_DRAW_MESH_Z_WRITE;
            surfaces.push_back({std::uint32_t(vertices.size()), std::uint32_t(surface.extendedVertexWords.size()), std::uint32_t(indices.size()),
                                std::uint32_t(triangles.size()), surface.materialOrdinal});
            for (const auto& e : surface.extendedVertexWords) {
                DK2MClipVertex v{};
                v.point = e[0] < points ? e[0] : 0;
                v.nx = bitsToFloat(e[1]); v.ny = bitsToFloat(e[2]); v.nz = bitsToFloat(e[3]);
                v.u = static_cast<float>(e[4] & 0xFFFFu) * kUvScale;
                v.v = static_cast<float>(e[4] >> 16) * kUvScale;
                v.base_color = (flags & DK2M_DRAW_MESH_LIQUID_WATER) ? 0x74FFFFFFu : 0xFFFFFFFFu;  // as emitArt's vertices
                vertices.push_back(v);
            }
            for (const std::uint8_t i : triangles) indices.push_back(i);
        }
    }
    if (surfaces.empty()) return no("no surfaces");
    clips_.push_back(anim);
    anim->clipId = std::uint32_t(clips_.size());
    anim->clipSurfaces = std::move(surfaces);
    anim->clipPoints = std::uint32_t(points);
    anim->clipCasts.assign(points, 0);
    for (const Animation::ClipSurface& surface : anim->clipSurfaces) {
        const std::uint32_t flags = surface.material < anim->materialFlags.size() ? anim->materialFlags[surface.material] : 0u;
        for (std::uint32_t v = 0; v < surface.vertexCount && !(flags & DK2M_DRAW_MESH_ADDITIVE); ++v) anim->clipCasts[vertices[surface.firstVertex + v].point] = 1;
    }
    for (const Animation::ClipSurface& surface : anim->clipSurfaces)
        for (std::uint32_t t = 0; t + 2 < surface.indexCount; t += 3) {
            std::uint32_t q[3];
            for (std::uint32_t k = 0; k < 3; ++k) q[k] = vertices[surface.firstVertex + indices[surface.firstIndex + t + k]].point;
            std::sort(q, q + 3);
            anim->clipShape += (std::uint64_t(q[0]) * 1000003u + q[1]) * 1000003u + q[2];  // a sum: the triangles' order is a clip's own
        }
    anim->clipBounds = std::move(bounds);
    DK2MClipRegisterCommand reg{};
    reg.header.type = DK2M_COMMAND_CLIP_REGISTER;
    reg.clip_id = anim->clipId;
    reg.point_count = std::uint32_t(points);
    reg.frame_count = anim->frames;
    reg.vertex_count = std::uint32_t(vertices.size());
    reg.index_count = std::uint32_t(indices.size());
    const std::size_t indexBytes = indices.size() * 2u, pad = (4 - indexBytes % 4) % 4;
    reg.header.size = std::uint32_t(sizeof reg + positions.size() * sizeof(float) + vertices.size() * sizeof(DK2MClipVertex) + indexBytes + pad);
    const std::size_t at = clipCommands_.size();
    clipCommands_.resize(at + reg.header.size);
    std::uint8_t* w = clipCommands_.data() + at;
    std::memcpy(w, &reg, sizeof reg); w += sizeof reg;
    std::memcpy(w, positions.data(), positions.size() * sizeof(float)); w += positions.size() * sizeof(float);
    std::memcpy(w, vertices.data(), vertices.size() * sizeof(DK2MClipVertex)); w += vertices.size() * sizeof(DK2MClipVertex);
    std::memcpy(w, indices.data(), indexBytes);
    ++clipCommandCount_;
    return true;
}

// A glTF model's outline for the game's shadows, from its posed points (world space): the surfaces'
// vertices and triangles, the cut-out materials named.
void CreatureModels::outline(const Animation* anim, const std::vector<float>& points, Silhouette* silhouette) const {
    const Shape& shape = *anim->shape;
    for (const Animation::ClipSurface& surface : shape.surfaces) {
        const std::uint32_t flags = surface.material < anim->materialFlags.size() ? anim->materialFlags[surface.material] : 0u;
        if (flags & DK2M_DRAW_MESH_ADDITIVE) continue;
        const std::uint32_t base = std::uint32_t(silhouette->xyz.size() / 3);
        for (std::uint32_t v = 0; v < surface.vertexCount; ++v) {
            const DK2MClipVertex& vertex = shape.vertices[surface.firstVertex + v];
            silhouette->xyz.insert(silhouette->xyz.end(), points.begin() + std::ptrdiff_t(vertex.point) * 3, points.begin() + std::ptrdiff_t(vertex.point) * 3 + 3);
            silhouette->uv.push_back(vertex.u);
            silhouette->uv.push_back(vertex.v);
        }
        if (flags & DK2M_DRAW_MESH_ALPHA_TEST)
            silhouette->cuts.push_back({std::uint32_t(silhouette->triangles.size()), surface.indexCount,
                                        surface.material < anim->materialTexture.size() ? anim->materialTexture[surface.material] : 0u});
        for (std::uint32_t i = 0; i < surface.indexCount; ++i) silhouette->triangles.push_back(base + shape.indices[surface.firstIndex + i]);
    }
}

// A skinned model's surfaces as DRAW_CLIP commands with its bone matrices behind each: the clip's pose
// at `seconds`, carried from the move it left (`from` at its frame, `fromWeight` of it), as a palette
// (GltfModel::palette). The skin - the bind pose, each point's joints and weights - is registered the
// first time (into clipCommands). Its box: the joints' boxes through their matrices.
bool CreatureModels::emitSkin(Animation* anim, double seconds, const float world[12], std::uint32_t tint, std::vector<std::uint8_t>& out,
                              std::uint32_t& commands, Silhouette* silhouette, Animation* from, std::uint32_t fromFrame, float fromWeight) {
    Shape& shape = *anim->shape;
    const GltfModel& gltf = shape.gltf;
    if (gltf.joints == 0 || gltf.vertices.empty()) return false;
    if (shape.skinId == 0) {
        clips_.push_back(anim);  // (poseClip finds the model by any of its clips)
        shape.skinId = std::uint32_t(clips_.size());
        DK2MClipRegisterCommand reg{};
        reg.header.type = DK2M_COMMAND_CLIP_REGISTER;
        reg.clip_id = shape.skinId;
        reg.point_count = std::uint32_t(gltf.vertices.size());
        reg.frame_count = 1;
        reg.vertex_count = std::uint32_t(shape.vertices.size());
        reg.index_count = std::uint32_t(shape.indices.size());
        reg.joint_count = std::uint32_t(gltf.joints);
        reg.tangent_count = shape.tangents.size() == shape.vertices.size() * 4 ? std::uint32_t(shape.vertices.size()) : 0u;
        std::vector<float> floats;
        floats.reserve(gltf.vertices.size() * 11);
        for (const GltfModel::Vertex& v : gltf.vertices) floats.insert(floats.end(), v.position, v.position + 3);
        for (const GltfModel::Vertex& v : gltf.vertices) {
            for (const std::uint8_t j : v.joints) floats.push_back(float(j));
            floats.insert(floats.end(), v.weights, v.weights + 4);
        }
        const std::size_t indexBytes = shape.indices.size() * 2u, pad = (4 - indexBytes % 4) % 4;
        const std::size_t tangentBytes = std::size_t(reg.tangent_count) * 4 * sizeof(float);
        reg.header.size = std::uint32_t(sizeof reg + floats.size() * sizeof(float) + shape.vertices.size() * sizeof(DK2MClipVertex) + indexBytes + pad + tangentBytes);
        const std::size_t at = clipCommands_.size();
        clipCommands_.resize(at + reg.header.size);
        std::uint8_t* w = clipCommands_.data() + at;
        std::memcpy(w, &reg, sizeof reg); w += sizeof reg;
        std::memcpy(w, floats.data(), floats.size() * sizeof(float)); w += floats.size() * sizeof(float);
        std::memcpy(w, shape.vertices.data(), shape.vertices.size() * sizeof(DK2MClipVertex)); w += shape.vertices.size() * sizeof(DK2MClipVertex);
        std::memcpy(w, shape.indices.data(), indexBytes); w += indexBytes + pad;
        if (tangentBytes != 0) std::memcpy(w, shape.tangents.data(), tangentBytes);
        ++clipCommandCount_;
    }
    // Posed now, or - between deferSkins and finishSkins, when its outline is not wanted here - with the other
    // creatures', on the workers: its commands written now with room for the matrices and the box.
    const bool deferred = deferOut_ == &out && !(silhouette != nullptr && outlines_);
    std::vector<float> rows;
    float lo[3] = {0, 0, 0}, hi[3] = {0, 0, 0};
    if (deferred) rows.assign(std::size_t(gltf.joints) * 12, 0.0f);
    else poseSkin(anim, seconds, world, from, fromFrame, fromWeight, rows, lo, hi);
    const std::size_t begin = out.size();
    for (const Animation::ClipSurface& surface : shape.surfaces) {
        DK2MDrawClipCommand draw{};
        draw.header.type = DK2M_COMMAND_DRAW_CLIP;
        const bool first = &surface == &shape.surfaces.front();  // the creature's matrices come with its first surface
        draw.header.size = std::uint32_t(sizeof draw + (first ? rows.size() * sizeof(float) : 0));
        draw.clip_id = shape.skinId;
        draw.first_vertex = surface.firstVertex;
        draw.vertex_count = surface.vertexCount;
        draw.first_index = surface.firstIndex;
        draw.index_count = surface.indexCount;
        draw.texture_id = surface.material < anim->materialTexture.size() ? anim->materialTexture[surface.material] : 0u;
        draw.flags = surface.material < anim->materialFlags.size() ? anim->materialFlags[surface.material] : DK2M_DRAW_MESH_Z_ENABLE | DK2M_DRAW_MESH_Z_WRITE;
        draw.tint = tinted(tint, surface.material < anim->materialColour.size() ? anim->materialColour[surface.material] : 0xFFFFFFFFu);
        std::memcpy(draw.world, world, sizeof draw.world);
        draw.bone_count = std::uint32_t(gltf.joints);
        std::memcpy(draw.lo, lo, sizeof lo);
        std::memcpy(draw.hi, hi, sizeof hi);
        const std::size_t at = out.size();
        out.resize(at + draw.header.size);
        std::memcpy(out.data() + at, &draw, sizeof draw);
        if (first) std::memcpy(out.data() + at + sizeof draw, rows.data(), rows.size() * sizeof(float));
        ++commands;
        if (silhouette != nullptr) silhouette->clips.push_back(at);
    }
    if (deferred) {
        std::ptrdiff_t caster = -1;
        if (silhouette != nullptr && deferCasters_ != nullptr && silhouette >= deferCasters_->data() &&
            silhouette < deferCasters_->data() + deferCasters_->size())
            caster = silhouette - deferCasters_->data();
        SkinJob job{anim, seconds, {}, from, fromFrame, fromWeight, begin, out.size(), caster};
        std::memcpy(job.world, world, sizeof job.world);
        skinJobs_.push_back(job);
        if (silhouette != nullptr) silhouette->skinned = true;
        if (silhouette != nullptr && caster < 0) {  // not one of the deferred casters: its box now (none is: WorldStream)
            poseSkin(anim, seconds, world, from, fromFrame, fromWeight, rows, lo, hi);
            for (std::size_t r = 0; r < 3; ++r) silhouette->lo[r] = std::min(silhouette->lo[r], lo[r]), silhouette->hi[r] = std::max(silhouette->hi[r], hi[r]);
        }
        return true;
    }
    if (silhouette == nullptr) return true;
    silhouette->skinned = true;
    if (!outlines_) {  // the host draws the mask: the box is enough
        for (std::size_t r = 0; r < 3; ++r) {
            silhouette->lo[r] = std::min(silhouette->lo[r], lo[r]);
            silhouette->hi[r] = std::max(silhouette->hi[r], hi[r]);
        }
        return true;
    }
    std::vector<float> points(gltf.vertices.size() * 3);
    gltf.skin(rows.data(), 0, std::uint32_t(gltf.vertices.size()), points.data());
    for (std::size_t i = 0; i < gltf.vertices.size(); ++i) {
        const float p[3] = {points[i * 3], points[i * 3 + 1], points[i * 3 + 2]};
        for (int r = 0; r < 3; ++r) points[i * 3 + std::size_t(r)] = world[4 * r] * p[0] + world[4 * r + 1] * p[1] + world[4 * r + 2] * p[2] + world[4 * r + 3];
    }
    outline(anim, points, silhouette);
    return true;
}

void CreatureModels::poseSkin(const Animation* anim, double seconds, const float world[12], const Animation* from, std::uint32_t fromFrame,
                              float fromWeight, std::vector<float>& rows, float lo[3], float hi[3]) const {
    const GltfModel& gltf = anim->shape->gltf;
    GltfModel::Pose pose, was;
    gltf.pose(anim->gltfClip, seconds, false, pose);
    if (from != nullptr && from->shape == anim->shape && fromWeight > 0.0f) {
        gltf.pose(from->gltfClip, double(fromFrame) / from->fps, false, was);
        GltfModel::blend(pose, was, fromWeight);
    }
    gltf.palette(pose, rows);
    float mlo[3], mhi[3];
    for (int r = 0; r < 3; ++r) lo[r] = 1e30f, hi[r] = -1e30f;
    gltf.bounds(rows.data(), mlo, mhi);
    for (int corner = 0; corner < 8; ++corner) {
        const float p[3] = {corner & 1 ? mhi[0] : mlo[0], corner & 2 ? mhi[1] : mlo[1], corner & 4 ? mhi[2] : mlo[2]};
        for (int r = 0; r < 3; ++r) {
            const float v = world[4 * r] * p[0] + world[4 * r + 1] * p[1] + world[4 * r + 2] * p[2] + world[4 * r + 3];
            lo[r] = std::min(lo[r], v);
            hi[r] = std::max(hi[r], v);
        }
    }
}

bool CreatureModels::bodyPoint(const dk2::data::Definition& creature, const float ref[3], BodyPoint& out) {
    Animation* const anim = drawn_.anim;
    if (anim == nullptr) return false;
    const float local[3] = {-ref[0], ref[1], -ref[2]};  // the model's space: its left is +x, up is -z
    const auto key = std::make_pair(creature.id, std::array<float, 3>{ref[0], ref[1], ref[2]});
    auto found = bodyPoints_.find(key);
    if (found == bodyPoints_.end()) {  // which of its points: the nearest as it stands idle
        std::uint32_t best = ~0u;
        float nearest = 1e30f;
        const auto take = [&](std::uint32_t i, const float p[3]) {
            const float d = (p[0] - local[0]) * (p[0] - local[0]) + (p[1] - local[1]) * (p[1] - local[1]) + (p[2] - local[2]) * (p[2] - local[2]);
            if (d < nearest) nearest = d, best = i;
        };
        float lo[3] = {1e30f, 1e30f, 1e30f}, hi[3] = {-1e30f, -1e30f, -1e30f};
        if (anim->shape != nullptr) {
            const GltfModel& gltf = anim->shape->gltf;
            std::size_t clip = anim->gltfClip;
            for (std::size_t c = 0; c < gltf.clips.size(); ++c)
                if (gltf.clips[c].name == "idle") clip = c;
            GltfModel::Pose pose;
            gltf.pose(clip, 0.0, false, pose);
            std::vector<float> rows, xyz(gltf.vertices.size() * 3);
            gltf.palette(pose, rows);
            if (!gltf.vertices.empty()) gltf.skin(rows.data(), 0, std::uint32_t(gltf.vertices.size()), xyz.data());
            for (std::uint32_t i = 0; i < gltf.vertices.size(); ++i) {
                take(i, &xyz[3 * i]);
                for (int k = 0; k < 3; ++k) lo[k] = std::min(lo[k], xyz[3 * i + k]), hi[k] = std::max(hi[k], xyz[3 * i + k]);
            }
        } else {
            Animation* idle = creature.raw.size() >= kArtResources + (std::size_t(static_cast<int>(AnimSlot::Idle)) + 1) * kArtResourceBytes
                                  ? load(creature.raw.data() + kArtResources + std::size_t(static_cast<int>(AnimSlot::Idle)) * kArtResourceBytes) : nullptr;
            if (idle == nullptr || idle->shape != nullptr) idle = anim;
            if (const dk2::native_mesh::OwnedStaticKmfResource* f = frameOf(idle, 0))
                for (std::uint32_t i = 0; i < f->geometryWords.size(); ++i) {
                    const float p[3] = {bitsToFloat(f->geometryWords[i][0]), bitsToFloat(f->geometryWords[i][1]), bitsToFloat(f->geometryWords[i][2])};
                    take(i, p);
                    for (int k = 0; k < 3; ++k) lo[k] = std::min(lo[k], p[k]), hi[k] = std::max(hi[k], p[k]);
                }
        }
        // DK2_GLOW_TRACE: the model's box as it stands idle (right, forward, up) and the point taken - to place a glow by.
        static const bool kTrace = std::getenv("DK2_GLOW_TRACE") != nullptr;
        if (kTrace)
            std::fprintf(stderr, "NATIVE_GLOW %s: idle box right %.2f..%.2f forward %.2f..%.2f up %.2f..%.2f; at [%.2f, %.2f, %.2f] point %u, %.3f away\n",
                         creature.name.c_str(), -hi[0], -lo[0], lo[1], hi[1], -hi[2], -lo[2], ref[0], ref[1], ref[2], best, std::sqrt(nearest));
        found = bodyPoints_.emplace(key, best).first;
    }
    const std::uint32_t point = found->second;
    if (point == ~0u) return false;
    if (anim->shape != nullptr) {
        if (drawn_.skinAt == ~std::size_t(0) || point >= anim->shape->gltf.vertices.size()) return false;
        out.skinAt = drawn_.skinAt;
        out.vertex = point;
        return true;
    }
    const dk2::native_mesh::OwnedStaticKmfResource* a = frameOf(anim, drawn_.frame);
    const dk2::native_mesh::OwnedStaticKmfResource* b = frameOf(anim, drawn_.next);
    if (a == nullptr || point >= a->geometryWords.size()) return false;
    float p[3];
    for (int k = 0; k < 3; ++k) {
        const float pa = bitsToFloat(a->geometryWords[point][std::size_t(k)]);
        const float pb = b != nullptr && point < b->geometryWords.size() ? bitsToFloat(b->geometryWords[point][std::size_t(k)]) : pa;
        p[k] = pa + (pb - pa) * drawn_.blend;
    }
    const float* m = drawn_.world;
    for (int r = 0; r < 3; ++r) out.xyz[r] = m[4 * r] * p[0] + m[4 * r + 1] * p[1] + m[4 * r + 2] * p[2] + m[4 * r + 3];
    out.skinAt = ~std::size_t(0);
    return true;
}

bool CreatureModels::skinPoint(const std::vector<std::uint8_t>& stream, BodyPoint& point) const {
    DK2MDrawClipCommand draw;
    if (point.skinAt > stream.size() || stream.size() - point.skinAt < sizeof draw) return false;
    std::memcpy(&draw, stream.data() + point.skinAt, sizeof draw);
    if (draw.header.type != DK2M_COMMAND_DRAW_CLIP || draw.bone_count == 0 || draw.clip_id == 0 || draw.clip_id > clips_.size() ||
        draw.header.size < sizeof draw + std::size_t(draw.bone_count) * 12 * sizeof(float) || draw.header.size > stream.size() - point.skinAt)
        return false;
    const Animation* anim = clips_[draw.clip_id - 1];
    if (anim->shape == nullptr || point.vertex >= anim->shape->gltf.vertices.size() || draw.bone_count < anim->shape->gltf.joints) return false;
    std::vector<float> rows(std::size_t(draw.bone_count) * 12);
    std::memcpy(rows.data(), stream.data() + point.skinAt + sizeof draw, rows.size() * sizeof(float));
    float p[3];
    anim->shape->gltf.skin(rows.data(), point.vertex, 1, p);
    const float* m = draw.world;
    for (int r = 0; r < 3; ++r) point.xyz[r] = m[4 * r] * p[0] + m[4 * r + 1] * p[1] + m[4 * r + 2] * p[2] + m[4 * r + 3];
    return true;
}

void CreatureModels::deferSkins(std::vector<std::uint8_t>* out, std::vector<Silhouette>* casters) {
    deferOut_ = out;
    deferCasters_ = casters;
    skinJobs_.clear();
}

// The deferred skins posed on the engine's workers, each into its own commands (the bytes one at a time would
// have written), then their boxes into their silhouettes in the order they were drawn.
void CreatureModels::finishSkins() {
    std::vector<std::uint8_t>* const out = deferOut_;
    deferOut_ = nullptr;
    if (out == nullptr || skinJobs_.empty()) return;
    std::vector<std::array<float, 6>> boxes(skinJobs_.size());
    dk2::jobs::pool().forEach(skinJobs_.size(), 4, [&](std::size_t from, std::size_t to) {
        std::vector<float> rows;
        for (std::size_t j = from; j < to; ++j) {
            const SkinJob& job = skinJobs_[j];
            float* const box = boxes[j].data();
            poseSkin(job.anim, job.seconds, job.world, job.from, job.fromFrame, job.fromWeight, rows, box, box + 3);
            bool first = true;
            for (std::size_t off = job.at; off + sizeof(DK2MDrawClipCommand) <= job.end;) {
                DK2MDrawClipCommand draw;
                std::memcpy(&draw, out->data() + off, sizeof draw);
                std::memcpy(draw.lo, box, sizeof draw.lo);
                std::memcpy(draw.hi, box + 3, sizeof draw.hi);
                std::memcpy(out->data() + off, &draw, sizeof draw);
                if (first) std::memcpy(out->data() + off + sizeof draw, rows.data(), rows.size() * sizeof(float));  // its first surface brings them
                first = false;
                off += draw.header.size;
            }
        }
    });
    for (std::size_t j = 0; j < skinJobs_.size(); ++j) {
        const std::ptrdiff_t c = skinJobs_[j].caster;
        if (deferCasters_ == nullptr || c < 0 || std::size_t(c) >= deferCasters_->size()) continue;
        Silhouette& s = (*deferCasters_)[std::size_t(c)];
        for (std::size_t r = 0; r < 3; ++r) s.lo[r] = std::min(s.lo[r], boxes[j][r]), s.hi[r] = std::max(s.hi[r], boxes[j][r + 3]);
    }
    skinJobs_.clear();
    deferCasters_ = nullptr;
}

// A registered clip's surfaces as DRAW_CLIP commands: a material's texture, flags and tint as
// emitArt gives them, and the box the posed model lies in (the two frames' boxes through `world`).
bool CreatureModels::emitInstance(Animation* anim, std::uint32_t frameA, std::uint32_t frameB, float blend, const float world[12],
                                  std::uint32_t tint, std::vector<std::uint8_t>& out, std::uint32_t& commands, Silhouette* silhouette,
                                  Animation* from, std::uint32_t fromFrame, float fromWeight) {
    if (frameA >= anim->clipBounds.size() || frameB >= anim->clipBounds.size()) return false;
    if (from != nullptr && (fromWeight <= 0.0f || fromFrame >= from->clipBounds.size())) from = nullptr;
    std::array<float, 6> a = anim->clipBounds[frameA];
    const std::array<float, 6>& b = anim->clipBounds[frameB];
    if (from != nullptr)  // between two moves it lies within both poses' boxes
        for (std::size_t k = 0; k < 3; ++k) {
            a[k] = std::min(a[k], from->clipBounds[fromFrame][k]);
            a[3 + k] = std::max(a[3 + k], from->clipBounds[fromFrame][3 + k]);
        }
    float lo[3] = {1e30f, 1e30f, 1e30f}, hi[3] = {-1e30f, -1e30f, -1e30f};
    for (int corner = 0; corner < 8; ++corner) {
        float p[3];
        for (int k = 0; k < 3; ++k) {
            const std::size_t side = std::size_t((corner >> k) & 1 ? 3 + k : k);
            p[k] = (corner >> k) & 1 ? std::max(a[side], b[side]) : std::min(a[side], b[side]);
        }
        for (int r = 0; r < 3; ++r) {
            const float v = world[4 * r] * p[0] + world[4 * r + 1] * p[1] + world[4 * r + 2] * p[2] + world[4 * r + 3];
            lo[r] = std::min(lo[r], v);
            hi[r] = std::max(hi[r], v);
        }
    }
    const std::vector<std::uint32_t>& row = uniqueBank_ && !anim->uniqueTexture.empty() ? anim->uniqueTexture : anim->materialTexture;
    for (const Animation::ClipSurface& surface : anim->clipSurfaces) {
        DK2MDrawClipCommand draw{};
        draw.header.type = DK2M_COMMAND_DRAW_CLIP;
        draw.header.size = sizeof draw;
        draw.clip_id = anim->clipId;
        draw.first_vertex = surface.firstVertex;
        draw.vertex_count = surface.vertexCount;
        draw.first_index = surface.firstIndex;
        draw.index_count = surface.indexCount;
        draw.texture_id = surface.material < row.size() ? row[surface.material] : 0u;
        draw.flags = surface.material < anim->materialFlags.size() ? anim->materialFlags[surface.material]
                                                                   : DK2M_DRAW_MESH_Z_ENABLE | DK2M_DRAW_MESH_Z_WRITE;
        draw.tint = (draw.flags & DK2M_DRAW_MESH_LIQUID_WATER) ? 0xFF8CCCE8u : tint;
        if (surface.material < anim->materialColour.size()) draw.tint = tinted(draw.tint, anim->materialColour[surface.material]);
        std::memcpy(draw.world, world, sizeof draw.world);
        draw.frame_a = frameA;
        draw.frame_b = frameB;
        draw.blend = blend;
        if (from != nullptr) {
            draw.from_clip_id = from->clipId;
            draw.from_frame = fromFrame;
            draw.from_weight = fromWeight;
        }
        std::memcpy(draw.lo, lo, sizeof lo);
        std::memcpy(draw.hi, hi, sizeof hi);
        const std::size_t at = out.size();
        out.resize(at + sizeof draw);
        std::memcpy(out.data() + at, &draw, sizeof draw);
        ++commands;
        if (silhouette != nullptr && !(draw.flags & DK2M_DRAW_MESH_ADDITIVE)) silhouette->clips.push_back(at);  // a glow takes no shadow
    }
    if (silhouette == nullptr) return true;
    // The game's own shadows are drawn from the model's outline, here: its points alone are posed
    // (their place, and the UVs of the materials with cut-outs) - no vertices are sent or lit for it.
    if (anim->shape != nullptr) {  // a glTF model's: its baked points and the shape its clips share
        const Shape& shape = *anim->shape;
        const std::size_t count = shape.vertices.size();
        const float* pa = anim->bakedPoints.data() + std::size_t(frameA) * count * 3;
        const float* pb = anim->bakedPoints.data() + std::size_t(frameB) * count * 3;
        const float* pc = from != nullptr && from->shape != nullptr && from->shape->vertices.size() == count ? from->bakedPoints.data() + std::size_t(fromFrame) * count * 3 : nullptr;
        std::vector<float> points(count * 3);
        for (std::size_t i = 0; i < count; ++i) {
            float p[3];
            for (std::size_t k = 0; k < 3; ++k) {
                p[k] = pa[i * 3 + k] + (pb[i * 3 + k] - pa[i * 3 + k]) * blend;
                if (pc != nullptr) p[k] += (pc[i * 3 + k] - p[k]) * fromWeight;
            }
            for (int r = 0; r < 3; ++r) points[i * 3 + std::size_t(r)] = world[4 * r] * p[0] + world[4 * r + 1] * p[1] + world[4 * r + 2] * p[2] + world[4 * r + 3];
            if (!outlines_ && i < anim->clipCasts.size() && anim->clipCasts[i])
                for (std::size_t r = 0; r < 3; ++r) {
                    silhouette->lo[r] = std::min(silhouette->lo[r], points[i * 3 + r]);
                    silhouette->hi[r] = std::max(silhouette->hi[r], points[i * 3 + r]);
                }
        }
        if (outlines_) outline(anim, points, silhouette);
        return true;
    }
    const dk2::native_mesh::OwnedStaticKmfResource* fa = frameOf(anim, frameA);
    const dk2::native_mesh::OwnedStaticKmfResource* fb = frameOf(anim, frameB);
    const dk2::native_mesh::OwnedStaticKmfResource* fc = from != nullptr ? frameOf(from, fromFrame) : nullptr;
    if (fa == nullptr || fb == nullptr) return true;
    std::vector<float> points(fa->geometryWords.size() * 3);
    for (std::size_t i = 0; i < fa->geometryWords.size(); ++i) {
        float p[3];
        for (int k = 0; k < 3; ++k) {
            const float pa = bitsToFloat(fa->geometryWords[i][std::size_t(k)]);
            const float pb = i < fb->geometryWords.size() ? bitsToFloat(fb->geometryWords[i][std::size_t(k)]) : pa;
            p[k] = pa + (pb - pa) * blend;
            if (fc != nullptr && i < fc->geometryWords.size()) p[k] += (bitsToFloat(fc->geometryWords[i][std::size_t(k)]) - p[k]) * fromWeight;
        }
        for (int r = 0; r < 3; ++r) points[i * 3 + std::size_t(r)] = world[4 * r] * p[0] + world[4 * r + 1] * p[1] + world[4 * r + 2] * p[2] + world[4 * r + 3];
        if (!outlines_ && i < anim->clipCasts.size() && anim->clipCasts[i])
            for (std::size_t r = 0; r < 3; ++r) {
                silhouette->lo[r] = std::min(silhouette->lo[r], points[i * 3 + r]);
                silhouette->hi[r] = std::max(silhouette->hi[r], points[i * 3 + r]);
            }
    }
    if (!outlines_) return true;  // its box is enough: the host draws the mask
    for (const auto& surface : fa->surfaces) {
        const auto& triangles = surface.triangleIndices[0];
        if (triangles.empty() || surface.extendedVertexWords.empty()) continue;
        const std::uint32_t flags = surface.materialOrdinal < anim->materialFlags.size() ? anim->materialFlags[surface.materialOrdinal]
                                                                                         : DK2M_DRAW_MESH_Z_ENABLE | DK2M_DRAW_MESH_Z_WRITE;
        if (flags & DK2M_DRAW_MESH_ADDITIVE) continue;  // a glow casts nothing
        const std::uint32_t base = std::uint32_t(silhouette->xyz.size() / 3);
        for (const auto& e : surface.extendedVertexWords) {
            const std::size_t point = e[0] < fa->geometryWords.size() ? e[0] : 0;
            silhouette->xyz.insert(silhouette->xyz.end(), {points[point * 3], points[point * 3 + 1], points[point * 3 + 2]});
            silhouette->uv.insert(silhouette->uv.end(), {static_cast<float>(e[4] & 0xFFFFu) * kUvScale, static_cast<float>(e[4] >> 16) * kUvScale});
        }
        if (flags & DK2M_DRAW_MESH_ALPHA_TEST)
            silhouette->cuts.push_back({std::uint32_t(silhouette->triangles.size()), std::uint32_t(triangles.size()),
                                        surface.materialOrdinal < row.size() ? row[surface.materialOrdinal] : 0u});
        for (const std::uint8_t i : triangles) silhouette->triangles.push_back(base + i);
    }
    return true;
}

bool CreatureModels::poseOutline(const std::uint8_t* drawClip, std::vector<float>& xyz, std::vector<std::uint32_t>& triangles, std::vector<float>& dots) {
    DK2MDrawClipCommand clip;
    std::memcpy(&clip, drawClip, sizeof clip);
    if (clip.clip_id == 0 || clip.clip_id > clips_.size()) return false;
    Animation* anim = clips_[clip.clip_id - 1];
    if (anim->shape == nullptr || clip.bone_count == 0) {  // a game's clip (or a baked one): its surface in full
        const std::lock_guard<std::mutex> one(outlineLock_);  // poseClip decodes and keeps frames: one at a time
        std::vector<std::uint8_t> posed;
        if (!poseClip(drawClip, posed) || posed.size() < sizeof(DK2MDrawMeshInlineCommand)) return false;
        DK2MDrawMeshInlineCommand d;
        std::memcpy(&d, posed.data(), sizeof d);
        const std::uint32_t base = std::uint32_t(xyz.size() / 3);
        const std::uint8_t* vertices = posed.data() + sizeof d;
        for (std::uint32_t i = 0; i < d.vertex_count; ++i) {
            float q[3];
            std::memcpy(q, vertices + std::size_t(i) * sizeof(DK2MMeshVertex), sizeof q);
            xyz.insert(xyz.end(), q, q + 3);
        }
        const std::uint8_t* indices = vertices + std::size_t(d.vertex_count) * sizeof(DK2MMeshVertex);
        for (std::uint32_t i = 0; i + 2 < d.index_count; ++i) {
            std::uint16_t index;
            std::memcpy(&index, indices + std::size_t(i) * 2, sizeof index);
            triangles.push_back(base + index);
        }
        triangles.resize(triangles.size() - (triangles.size() % 3));
        return true;
    }
    const Shape& shape = *anim->shape;
    if (clip.bone_count < shape.gltf.joints || clip.header.size < sizeof clip + std::size_t(clip.bone_count) * 48) return true;  // not its first surface
    std::vector<float> rows(std::size_t(clip.bone_count) * 12);
    std::memcpy(rows.data(), drawClip + sizeof clip, rows.size() * sizeof(float));
    const float* m = clip.world;
    float p[3];
    for (const std::uint32_t i : shape.outlineVertices) {
        shape.gltf.skin(rows.data(), i, 1, p);
        dots.push_back(m[0] * p[0] + m[1] * p[1] + m[2] * p[2] + m[3]);
        dots.push_back(m[4] * p[0] + m[5] * p[1] + m[6] * p[2] + m[7]);
        dots.push_back(m[8] * p[0] + m[9] * p[1] + m[10] * p[2] + m[11]);
    }
    return true;
}

bool CreatureModels::poseClip(const std::uint8_t* drawClip, std::vector<std::uint8_t>& out) {
    DK2MDrawClipCommand clip;
    std::memcpy(&clip, drawClip, sizeof clip);
    if (clip.clip_id == 0 || clip.clip_id > clips_.size()) return false;
    Animation* anim = clips_[clip.clip_id - 1];
    if (anim->shape != nullptr) {  // a glTF model's surface, from its baked points
        const Shape& shape = *anim->shape;
        const std::size_t count = shape.vertices.size();
        if (clip.vertex_count == 0 || clip.vertex_count > count || clip.first_vertex > count - clip.vertex_count ||
            clip.index_count > shape.indices.size() || clip.first_index > shape.indices.size() - clip.index_count)
            return false;
        std::vector<float> local(std::size_t(clip.vertex_count) * 3), normals(std::size_t(clip.vertex_count) * 3);
        if (clip.bone_count != 0) {  // skinned: by the matrices behind the command
            if (clip.header.size >= sizeof clip + std::size_t(clip.bone_count) * 48) {  // its creature's matrices; else the last brought
                posedRows_.resize(std::size_t(clip.bone_count) * 12);
                std::memcpy(posedRows_.data(), drawClip + sizeof clip, posedRows_.size() * sizeof(float));
            }
            const std::vector<float>& rows = posedRows_;
            if (clip.bone_count < shape.gltf.joints || rows.size() < std::size_t(clip.bone_count) * 12) return false;
            shape.gltf.skin(rows.data(), clip.first_vertex, clip.vertex_count, local.data(), normals.data());
        } else {  // baked
            if (clip.frame_a >= anim->frames || clip.frame_b >= anim->frames || anim->bakedPoints.size() != std::size_t(anim->frames) * count * 3) return false;
            const float* pa = anim->bakedPoints.data() + std::size_t(clip.frame_a) * count * 3;
            const float* pb = anim->bakedPoints.data() + std::size_t(clip.frame_b) * count * 3;
            const float* pc = nullptr;
            if (clip.from_weight > 0.0f && clip.from_clip_id != 0 && clip.from_clip_id <= clips_.size())
                if (const Animation* was = clips_[clip.from_clip_id - 1];
                    was->shape == anim->shape && clip.from_frame < was->frames && was->bakedPoints.size() == std::size_t(was->frames) * count * 3)
                    pc = was->bakedPoints.data() + std::size_t(clip.from_frame) * count * 3;
            for (std::uint32_t i = 0; i < clip.vertex_count; ++i) {
                const DK2MClipVertex& vertex = anim->bakedVertices[clip.first_vertex + i];
                const std::size_t point = std::size_t(vertex.point) * 3;
                for (std::size_t k = 0; k < 3; ++k) {
                    float p = pa[point + k] + (pb[point + k] - pa[point + k]) * clip.blend;
                    if (pc != nullptr) p += (pc[point + k] - p) * std::min(clip.from_weight, 1.0f);
                    local[std::size_t(i) * 3 + k] = p;
                }
                normals[std::size_t(i) * 3] = vertex.nx; normals[std::size_t(i) * 3 + 1] = vertex.ny; normals[std::size_t(i) * 3 + 2] = vertex.nz;
            }
        }
        DK2MDrawMeshInlineCommand draw{};
        draw.header.type = DK2M_COMMAND_DRAW_MESH_INLINE;
        draw.texture_id = clip.texture_id;
        draw.flags = clip.flags;
        draw.tint = clip.tint;
        draw.vertex_count = clip.vertex_count;
        draw.index_count = clip.index_count;
        const std::size_t indexBytes = std::size_t(clip.index_count) * 2u, pad = (4 - indexBytes % 4) % 4;
        draw.header.size = std::uint32_t(sizeof draw + draw.vertex_count * sizeof(DK2MMeshVertex) + indexBytes + pad);
        const std::size_t at = out.size();
        out.resize(at + draw.header.size);
        std::uint8_t* w = out.data() + at;
        std::memcpy(w, &draw, sizeof draw); w += sizeof draw;
        const float* m = clip.world;
        for (std::uint32_t i = 0; i < clip.vertex_count; ++i) {
            const DK2MClipVertex& vertex = shape.vertices[clip.first_vertex + i];
            const float* p = &local[std::size_t(i) * 3];
            const float* n = &normals[std::size_t(i) * 3];
            DK2MMeshVertex v{};
            v.px = m[0] * p[0] + m[1] * p[1] + m[2] * p[2] + m[3];
            v.py = m[4] * p[0] + m[5] * p[1] + m[6] * p[2] + m[7];
            v.pz = m[8] * p[0] + m[9] * p[1] + m[10] * p[2] + m[11];
            v.nx = m[0] * n[0] + m[1] * n[1] + m[2] * n[2];
            v.ny = m[4] * n[0] + m[5] * n[1] + m[6] * n[2];
            v.nz = m[8] * n[0] + m[9] * n[1] + m[10] * n[2];
            const float length = std::sqrt(v.nx * v.nx + v.ny * v.ny + v.nz * v.nz);
            if (length > 1e-6f) { v.nx /= length; v.ny /= length; v.nz /= length; }
            v.u = vertex.u;
            v.v = vertex.v;
            v.base_color = vertex.base_color;
            std::memcpy(w, &v, sizeof v); w += sizeof v;
        }
        std::memcpy(w, shape.indices.data() + clip.first_index, indexBytes);
        return true;
    }
    const dk2::native_mesh::OwnedStaticKmfResource* a = frameOf(anim, clip.frame_a);
    const dk2::native_mesh::OwnedStaticKmfResource* b = frameOf(anim, clip.frame_b);
    if (a == nullptr || b == nullptr) return false;
    const dk2::native_mesh::OwnedStaticKmfResource* from = nullptr;  // between two moves, as the host poses it
    if (clip.from_weight > 0.0f && clip.from_clip_id != 0 && clip.from_clip_id <= clips_.size() &&
        clips_[clip.from_clip_id - 1]->clipPoints == anim->clipPoints)
        from = frameOf(clips_[clip.from_clip_id - 1], clip.from_frame);
    std::uint32_t firstVertex = 0;  // the clip numbers its vertices surface after surface, the empty ones left out
    for (const auto& surface : a->surfaces) {
        const auto& triangles = surface.triangleIndices[0];
        if (triangles.empty() || surface.extendedVertexWords.empty()) continue;
        const std::uint32_t mine = firstVertex;
        firstVertex += std::uint32_t(surface.extendedVertexWords.size());
        if (mine != clip.first_vertex) continue;
        DK2MDrawMeshInlineCommand draw{};
        draw.header.type = DK2M_COMMAND_DRAW_MESH_INLINE;
        draw.texture_id = clip.texture_id;
        draw.flags = clip.flags;
        draw.tint = clip.tint;
        draw.vertex_count = std::uint32_t(surface.extendedVertexWords.size());
        draw.index_count = std::uint32_t(triangles.size());
        const std::size_t indexBytes = triangles.size() * 2u, pad = (4 - indexBytes % 4) % 4;
        draw.header.size = std::uint32_t(sizeof draw + draw.vertex_count * sizeof(DK2MMeshVertex) + indexBytes + pad);
        const std::size_t at = out.size();
        out.resize(at + draw.header.size);
        std::uint8_t* w = out.data() + at;
        std::memcpy(w, &draw, sizeof draw); w += sizeof draw;
        const float* m = clip.world;
        for (const auto& e : surface.extendedVertexWords) {
            const std::size_t point = e[0] < a->geometryWords.size() ? e[0] : 0;
            float p[3], n[3] = {bitsToFloat(e[1]), bitsToFloat(e[2]), bitsToFloat(e[3])};
            for (int k = 0; k < 3; ++k) {
                const float pa = bitsToFloat(a->geometryWords[point][std::size_t(k)]);
                const float pb = point < b->geometryWords.size() ? bitsToFloat(b->geometryWords[point][std::size_t(k)]) : pa;
                p[k] = pa + (pb - pa) * clip.blend;
                if (from != nullptr && point < from->geometryWords.size())
                    p[k] += (bitsToFloat(from->geometryWords[point][std::size_t(k)]) - p[k]) * std::min(clip.from_weight, 1.0f);
            }
            DK2MMeshVertex v{};
            v.px = m[0] * p[0] + m[1] * p[1] + m[2] * p[2] + m[3];
            v.py = m[4] * p[0] + m[5] * p[1] + m[6] * p[2] + m[7];
            v.pz = m[8] * p[0] + m[9] * p[1] + m[10] * p[2] + m[11];
            v.nx = m[0] * n[0] + m[1] * n[1] + m[2] * n[2];
            v.ny = m[4] * n[0] + m[5] * n[1] + m[6] * n[2];
            v.nz = m[8] * n[0] + m[9] * n[1] + m[10] * n[2];
            const float length = std::sqrt(v.nx * v.nx + v.ny * v.ny + v.nz * v.nz);
            if (length > 1e-6f) { v.nx /= length; v.ny /= length; v.nz /= length; }
            v.u = static_cast<float>(e[4] & 0xFFFFu) * kUvScale;
            v.v = static_cast<float>(e[4] >> 16) * kUvScale;
            v.base_color = (draw.flags & DK2M_DRAW_MESH_LIQUID_WATER) ? 0x74FFFFFFu : 0xFFFFFFFFu;
            std::memcpy(w, &v, sizeof v); w += sizeof v;
        }
        for (const std::uint8_t i : triangles) {
            const std::uint16_t i16 = i;
            std::memcpy(w, &i16, sizeof i16); w += sizeof i16;
        }
        return true;
    }
    return false;
}

bool CreatureModels::emitArt(Animation* anim, double seconds, float x, float y, float z, float heading,
                             std::uint32_t tint, std::vector<std::uint8_t>& out, std::uint32_t& commands, bool loop,
                             float yawOffset, Silhouette* caster, float scale, float tiltX, float tiltY, float fraction) {
    const double played = std::max(0.0, seconds) * anim->fps;
    const auto whole = static_cast<std::uint32_t>(played);
    const std::uint32_t frame = fraction >= 0 ? std::uint32_t(std::lround(std::min(fraction, 1.0f) * float(anim->frames - 1)))
                                : loop ? whole % anim->frames : std::min(whole, anim->frames - 1);
    const float a = heading - yawOffset;
    const float c = std::cos(a), s = std::sin(a);
    // Tipped over first (render info +0x20 about the mesh's x, +0x24 about its y), then turned.
    const float cx = std::cos(tiltX), sx = std::sin(tiltX), cy = std::cos(tiltY), sy = std::sin(tiltY);
    const bool tipped = tiltX != 0 || tiltY != 0;
    const auto tip = [&](float& px, float& py, float& pz) {
        if (!tipped) return;
        const float y1 = cx * py - sx * pz, z1 = sx * py + cx * pz;
        const float x2 = cy * px + sy * z1, z2 = -sy * px + cy * z1;
        px = x2; py = y1; pz = z2;
    };
    const bool gltf = anim->shape != nullptr;  // a mod's skinned model
    const bool skin = gltf && (skinned_ || !instanced_);  // by its bones: the host's way, or here when no host poses
    drawn_.anim = nullptr;
    if (skin || (instanced_ && registerClip(anim))) {
        // Posed by the GPU: the same turn, tip, size and place as a matrix; between this frame and
        // the next as far as the clip has played into it (a clip held at a point has no next).
        float world[12];
        for (int k = 0; k < 3; ++k) {
            float e[3] = {k == 0 ? 1.0f : 0.0f, k == 1 ? 1.0f : 0.0f, k == 2 ? 1.0f : 0.0f};
            tip(e[0], e[1], e[2]);
            world[0 + k] = (c * e[0] - s * e[1]) * scale;
            world[4 + k] = (s * e[0] + c * e[1]) * scale;
            world[8 + k] = e[2] * scale;
        }
        world[3] = x; world[7] = y; world[11] = z;
        const bool blend = fraction < 0 && anim->frames > 1 && (loop || whole + 1 < anim->frames);
        const std::uint32_t next = !blend ? frame : loop ? (frame + 1) % anim->frames : std::min(frame + 1, anim->frames - 1);
        Animation* from = nullptr;
        std::uint32_t fromFrame = 0;
        float fromWeight = 0;
        if (const std::uint64_t who = std::exchange(actor_, 0); who != 0) {  // its body: the first model drawn for it
            Move& m = moves_[who];
            if (m.anim != anim) {
                const bool alike = m.anim == nullptr ? false
                                   : skin ? m.anim->shape == anim->shape  // two clips of one skeleton
                                          : m.anim->clipId != 0 && m.anim->clipPoints == anim->clipPoints && m.anim->clipShape == anim->clipShape;
                const bool carried = alike &&
                                     std::abs(actorNow_ - m.seen) < 0.25;  // drawn until now
                m.from = carried ? m.anim : nullptr;
                m.fromFrame = m.frame;
                m.changed = actorNow_;
                m.anim = anim;
            }
            m.frame = frame;
            m.seen = actorNow_;
            const double left = 1.0 - (actorNow_ - m.changed) / kMoveBlend;
            if (m.from != nullptr && left > 0.0 && left <= 1.0) {
                from = m.from;
                fromFrame = m.fromFrame;
                fromWeight = float(left * left * (3.0 - 2.0 * left));  // eased at both ends
            } else {
                m.from = nullptr;
            }
        }
        if (instanced_) {  // what bodyPoint() follows
            drawn_.anim = anim;
            drawn_.frame = frame;
            drawn_.next = next;
            drawn_.blend = blend ? float(played - double(whole)) : 0.0f;
            std::memcpy(drawn_.world, world, sizeof world);
            drawn_.skinAt = skin ? out.size() : ~std::size_t(0);
        }
        if (skin) {
            const double at = (double(frame) + (blend ? played - double(whole) : 0.0)) / anim->fps;  // its clip's time
            if (instanced_) return emitSkin(anim, at, world, tint, out, commands, caster, from, fromFrame, fromWeight);
            // No host to pose it (or DK2_CPU_MODELS): its surfaces skinned here, as picking poses one,
            // and sent as inline draws. NATIVE POLICY: it casts no shadow of the game's own this way.
            std::vector<std::uint8_t> posed;
            std::uint32_t surfaces = 0;
            if (!emitSkin(anim, at, world, tint, posed, surfaces, nullptr, from, fromFrame, fromWeight)) return false;
            for (std::size_t off = 0; off + sizeof(DK2MDrawClipCommand) <= posed.size();) {
                DK2MCommandHeader header;
                std::memcpy(&header, posed.data() + off, sizeof header);
                if (header.size < sizeof(DK2MDrawClipCommand) || header.size > posed.size() - off) break;
                if (poseClip(posed.data() + off, out)) ++commands;
                off += header.size;
            }
            return true;
        }
        return emitInstance(anim, frame, next, blend ? float(played - double(whole)) : 0.0f, world, tint, out, commands, caster, from, fromFrame,
                            fromWeight);
    }
    if (gltf) return false;
    const dk2::native_mesh::OwnedStaticKmfResource* decoded = frameOf(anim, frame);
    if (decoded == nullptr) return false;
    const dk2::native_mesh::OwnedStaticKmfResource& mesh = *decoded;
    for (const auto& surface : mesh.surfaces) {
        const auto& indices = surface.triangleIndices[0];
        if (indices.empty() || surface.extendedVertexWords.empty()) continue;
        DK2MDrawMeshInlineCommand draw{};
        draw.header.type = DK2M_COMMAND_DRAW_MESH_INLINE;
        const std::vector<std::uint32_t>& row = uniqueBank_ && !anim->uniqueTexture.empty() ? anim->uniqueTexture : anim->materialTexture;
        draw.texture_id = surface.materialOrdinal < row.size() ? row[surface.materialOrdinal] : 0u;
        draw.flags = surface.materialOrdinal < anim->materialFlags.size() ? anim->materialFlags[surface.materialOrdinal]
                                                                          : DK2M_DRAW_MESH_Z_ENABLE | DK2M_DRAW_MESH_Z_WRITE;
        // A model's water takes the clear blue the map's water has from its own light (config
        // [lighting.terrain_color] 4), whatever the room's light is. NATIVE POLICY.
        draw.tint = (draw.flags & DK2M_DRAW_MESH_LIQUID_WATER) ? 0xFF8CCCE8u : tint;
        draw.vertex_count = static_cast<std::uint32_t>(surface.extendedVertexWords.size());
        draw.index_count = static_cast<std::uint32_t>(indices.size());
        const std::size_t indexBytes = indices.size() * 2u, pad = (4 - indexBytes % 4) % 4;
        draw.header.size = static_cast<std::uint32_t>(sizeof draw + draw.vertex_count * sizeof(DK2MMeshVertex) +
                                                      indexBytes + pad);
        Silhouette* const silhouette = (draw.flags & DK2M_DRAW_MESH_ADDITIVE) ? nullptr : caster;  // a glow casts nothing
        if (silhouette) draw.flags |= DK2M_DRAW_MESH_VERTEX_SHADE;  // ... and takes no shadow; the rest may be darkened
        // The whole draw in one block (a vertex at a time grew and copied the frame, the most of a crowd's cost).
        const std::size_t at = out.size();
        out.resize(at + draw.header.size);
        std::uint8_t* w = out.data() + at;
        std::memcpy(w, &draw, sizeof draw);
        w += sizeof draw;
        const std::uint32_t silhouetteBase = silhouette ? static_cast<std::uint32_t>(silhouette->xyz.size() / 3) : 0;
        float* sxyz = nullptr;
        float* suv = nullptr;
        if (silhouette) {
            silhouette->spans.push_back({at + sizeof draw, silhouetteBase, draw.vertex_count});
            silhouette->xyz.resize(silhouette->xyz.size() + 3 * std::size_t(draw.vertex_count));
            silhouette->uv.resize(silhouette->uv.size() + 2 * std::size_t(draw.vertex_count));
            sxyz = silhouette->xyz.data() + 3 * std::size_t(silhouetteBase);
            suv = silhouette->uv.data() + (silhouette->uv.size() - 2 * std::size_t(draw.vertex_count));
        }
        for (const auto& e : surface.extendedVertexWords) {
            const auto& g = mesh.geometryWords[e[0] < mesh.geometryWords.size() ? e[0] : 0];
            float gx = bitsToFloat(g[0]), gy = bitsToFloat(g[1]), gz = bitsToFloat(g[2]);
            float nx = bitsToFloat(e[1]), ny = bitsToFloat(e[2]), nz = bitsToFloat(e[3]);
            tip(gx, gy, gz);
            tip(nx, ny, nz);
            DK2MMeshVertex v{};
            v.px = (c * gx - s * gy) * scale + x;
            v.py = (s * gx + c * gy) * scale + y;
            v.pz = gz * scale + z;
            v.nx = c * nx - s * ny;
            v.ny = s * nx + c * ny;
            v.nz = nz;
            v.u = static_cast<float>(e[4] & 0xFFFFu) * kUvScale;
            v.v = static_cast<float>(e[4] >> 16) * kUvScale;
            // Water: its vertex alpha is how much it hides (the liquid shader's depth too): shallow.
            v.base_color = (draw.flags & DK2M_DRAW_MESH_LIQUID_WATER) ? 0x74FFFFFFu : 0xFFFFFFFFu;
            std::memcpy(w, &v, sizeof v);
            w += sizeof v;
            if (sxyz) {
                *sxyz++ = v.px; *sxyz++ = v.py; *sxyz++ = v.pz;
                *suv++ = v.u; *suv++ = v.v;
            }
        }
        for (const std::uint8_t i : indices) {
            const std::uint16_t i16 = i;
            std::memcpy(w, &i16, sizeof i16);
            w += sizeof i16;
        }
        if (silhouette) {
            if (draw.flags & DK2M_DRAW_MESH_ALPHA_TEST)
                silhouette->cuts.push_back({std::uint32_t(silhouette->triangles.size()), std::uint32_t(indices.size()), draw.texture_id});
            const std::size_t t0 = silhouette->triangles.size();
            silhouette->triangles.resize(t0 + indices.size());
            for (std::size_t k = 0; k < indices.size(); ++k) silhouette->triangles[t0 + k] = silhouetteBase + indices[k];
        }
        ++commands;  // the pad: zero from the resize
    }
    return true;
}

}  // namespace native_game
