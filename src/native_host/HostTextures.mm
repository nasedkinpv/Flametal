#import "HostTextures.h"

#import <CoreGraphics/CoreGraphics.h>
#import <ImageIO/ImageIO.h>

#include "dk2_data/DataFiles.h"
#include "dk2_render/Relief.h"
#include "dk2_render/ReliefMaps.h"

#include <algorithm>
#include <cctype>
#include <compression.h>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <cstdlib>
#include <dirent.h>
#include <fnmatch.h>
#include <sys/time.h>
#include <unistd.h>
#include <cstring>
#include <mutex>
#include <utility>

namespace native_host {
namespace {

constexpr std::size_t kMaxReplacementSide = 2048;  // a larger image is drawn down to it

// A texture with its mip chain (a 2x2 box, rounded): surfaces seen at a slant
// shimmer without one, and the GPU's own mip generation is not a box.
id<MTLTexture> newTexture(id<MTLDevice> device, std::size_t width, std::size_t height, const std::uint8_t* bgra, std::size_t pitch) {
    MTLTextureDescriptor* d = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatBGRA8Unorm
                                                                                 width:width
                                                                                height:height
                                                                             mipmapped:YES];
    id<MTLTexture> texture = [device newTextureWithDescriptor:d];
    [texture replaceRegion:MTLRegionMake2D(0, 0, width, height) mipmapLevel:0 withBytes:bgra bytesPerRow:pitch];
    std::vector<std::uint8_t> level, next;
    for (NSUInteger mip = 1; mip < texture.mipmapLevelCount; ++mip) {
        const std::size_t w = std::max<std::size_t>(width / 2, 1), h = std::max<std::size_t>(height / 2, 1);
        next.resize(w * h * 4);
        for (std::size_t y = 0; y < h; ++y) {
            const std::uint8_t* r0 = bgra + std::min(y * 2, height - 1) * pitch;
            const std::uint8_t* r1 = bgra + std::min(y * 2 + 1, height - 1) * pitch;
            std::uint8_t* out = next.data() + y * w * 4;
            for (std::size_t x = 0; x < w; ++x) {
                const std::size_t x0 = std::min(x * 2, width - 1) * 4, x1 = std::min(x * 2 + 1, width - 1) * 4;
                for (int c = 0; c < 4; ++c) out[x * 4 + c] = std::uint8_t((r0[x0 + c] + r0[x1 + c] + r1[x0 + c] + r1[x1 + c] + 2) / 4);
            }
        }
        [texture replaceRegion:MTLRegionMake2D(0, 0, w, h) mipmapLevel:mip withBytes:next.data() bytesPerRow:w * 4];
        level.swap(next);
        bgra = level.data();
        pitch = w * 4;
        width = w;
        height = h;
    }
    return texture;
}

using dk2::render::edgesMeet;  // dk2_render/ReliefMaps.h
using dk2::render::fnv;

// The pack names its files as the game's texture dump does.
std::string fileName(const std::string& name) {
    std::string out = name.empty() ? "unnamed" : name;
    for (char& c : out)
        if (static_cast<unsigned char>(c) < 0x20 || std::strchr("\\/:*?\"<>|", c) != nullptr) c = '_';
    return out + ".png";
}

// A PNG as straight-alpha BGRA.
// Made relief maps kept between runs (the system's caches, LZFSE): keyed by what they are made from -
// the picture's bytes or its pack file's - and the generator's version. A run then neither decodes the
// pack's picture again nor remakes the map.
// A map not used for 30 days (a pack since changed, a texture no level draws) is let go when the cache is
// first opened in a run; a map read is touched, so the used ones stay.
std::string reliefCachePath(std::uint64_t key) {
    static const std::string dir = [] {
        NSString* caches = NSSearchPathForDirectoriesInDomains(NSCachesDirectory, NSUserDomainMask, YES).firstObject;
        NSString* d = [caches stringByAppendingPathComponent:@"flametal-relief"];
        NSFileManager* files = NSFileManager.defaultManager;
        [files createDirectoryAtPath:d withIntermediateDirectories:YES attributes:nil error:nil];
        NSDate* stale = [NSDate dateWithTimeIntervalSinceNow:-30 * 24 * 3600.0];
        for (NSString* name in [files contentsOfDirectoryAtPath:d error:nil]) {
            NSString* path = [d stringByAppendingPathComponent:name];
            NSDate* touched = [files attributesOfItemAtPath:path error:nil].fileModificationDate;
            if (touched != nil && [touched compare:stale] == NSOrderedAscending) [files removeItemAtPath:path error:nil];
        }
        return std::string(d.UTF8String);
    }();
    char name[32];
    std::snprintf(name, sizeof name, "/%016llx.rlf", static_cast<unsigned long long>(key));
    return dir + name;
}
struct CacheHeader { char magic[4]; std::uint32_t width, height, packed; };
bool readCachedRelief(std::uint64_t key, std::vector<std::uint8_t>& map, std::size_t& w, std::size_t& h) {
    std::ifstream f(reliefCachePath(key), std::ios::binary);
    const std::vector<std::uint8_t> bytes((std::istreambuf_iterator<char>(f)), {});
    CacheHeader head{};
    if (bytes.size() < sizeof head) return false;
    std::memcpy(&head, bytes.data(), sizeof head);
    if (std::memcmp(head.magic, "DKRL", 4) != 0 || head.packed != bytes.size() - sizeof head || head.width == 0 || head.height == 0) return false;
    map.resize(std::size_t(head.width) * head.height * 4);
    if (compression_decode_buffer(map.data(), map.size(), bytes.data() + sizeof head, head.packed, nullptr, COMPRESSION_LZFSE) != map.size())
        return false;
    w = head.width, h = head.height;
    utimes(reliefCachePath(key).c_str(), nullptr);  // used: kept
    return true;
}
void writeCachedRelief(std::uint64_t key, const std::vector<std::uint8_t>& map, std::size_t w, std::size_t h) {
    std::vector<std::uint8_t> packed(map.size() + 4096);
    const std::size_t n = compression_encode_buffer(packed.data(), packed.size(), map.data(), map.size(), nullptr, COMPRESSION_LZFSE);
    if (n == 0) return;
    const CacheHeader head{{'D', 'K', 'R', 'L'}, std::uint32_t(w), std::uint32_t(h), std::uint32_t(n)};
    const std::string path = reliefCachePath(key), temp = path + ".part" + std::to_string(reinterpret_cast<std::uintptr_t>(&head));
    {
        std::ofstream f(temp, std::ios::binary);
        f.write(reinterpret_cast<const char*>(&head), sizeof head);
        f.write(reinterpret_cast<const char*>(packed.data()), std::streamsize(n));
        if (!f) { std::remove(temp.c_str()); return; }
    }
    std::rename(temp.c_str(), path.c_str());  // whole or not at all
}

bool decode(const std::string& path, std::vector<std::uint8_t>& bgra, std::size_t& width, std::size_t& height) {
    NSURL* url = [NSURL fileURLWithPath:@(path.c_str())];
    CGImageSourceRef source = CGImageSourceCreateWithURL((__bridge CFURLRef)url, nullptr);
    CGImageRef image = source != nullptr ? CGImageSourceCreateImageAtIndex(source, 0, nullptr) : nullptr;
    if (source != nullptr) CFRelease(source);
    if (image == nullptr) return false;
    width = CGImageGetWidth(image);
    height = CGImageGetHeight(image);
    while (width > kMaxReplacementSide || height > kMaxReplacementSide) {
        width = std::max<std::size_t>(width / 2, 1);
        height = std::max<std::size_t>(height / 2, 1);
    }
    bgra.assign(width * height * 4, 0);
    CGColorSpaceRef space = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
    CGContextRef context = CGBitmapContextCreate(bgra.data(), width, height, 8, width * 4, space,
                                                 static_cast<CGBitmapInfo>(kCGImageAlphaPremultipliedFirst) | kCGBitmapByteOrder32Little);
    if (context != nullptr) CGContextDrawImage(context, CGRectMake(0, 0, width, height), image);
    CGColorSpaceRelease(space);
    CGImageRelease(image);
    if (context == nullptr) return false;
    CGContextRelease(context);
    for (std::size_t i = 0; i < bgra.size(); i += 4) {  // the pipelines blend straight alpha
        const unsigned a = bgra[i + 3];
        if (a == 0 || a == 255) continue;
        for (int c = 0; c < 3; ++c) bgra[i + c] = std::uint8_t(std::min(255u, bgra[i + c] * 255u / a));
    }
    // Filtering and the mip chain average fully transparent texels (black)
    // into the visible edge: give each the colour of its visible neighbours,
    // a few rings deep.
    const auto clear = [&](std::size_t i) { return bgra[i + 3] == 0 && (bgra[i] | bgra[i + 1] | bgra[i + 2]) == 0; };
    std::vector<std::uint8_t> next;
    for (int ring = 0; ring < 4; ++ring) {
        next = bgra;
        bool changed = false;
        for (std::size_t y = 0; y < height; ++y)
            for (std::size_t x = 0; x < width; ++x) {
                const std::size_t i = (y * width + x) * 4;
                if (!clear(i)) continue;
                unsigned sum[3] = {0, 0, 0}, n = 0;
                for (std::size_t ny = y - (y > 0); ny <= std::min(y + 1, height - 1); ++ny)
                    for (std::size_t nx = x - (x > 0); nx <= std::min(x + 1, width - 1); ++nx) {
                        const std::size_t j = (ny * width + nx) * 4;
                        if (clear(j)) continue;
                        for (int c = 0; c < 3; ++c) sum[c] += bgra[j + c];
                        ++n;
                    }
                if (n == 0) continue;
                for (int c = 0; c < 3; ++c) next[i + c] = std::uint8_t(std::max(1u, sum[c] / n));
                changed = true;
            }
        if (!changed) break;
        bgra.swap(next);
    }
    return true;
}

}  // namespace

struct Textures::Loads {
    dispatch_group_t group = dispatch_group_create();
    std::mutex mutex;
    struct Done {
        std::string name;
        id<MTLTexture> texture;  // nil: the pack has no such image
        bool repeats;
        bool relief = false;     // a relief map, not a replacement
    };
    std::vector<Done> done;
};

namespace {
using dk2::data::lower;
}  // namespace

Textures::Textures(id<MTLDevice> device, std::vector<std::string> packs)
    : device_(device), packs_(std::move(packs)), loads_(std::make_shared<Loads>()) {
    for (const std::string& pack : packs_) {
        std::unordered_map<std::string, std::string>& files = files_.emplace_back();
        if (DIR* dir = opendir(pack.c_str())) {
            while (const dirent* e = readdir(dir)) files.emplace(lower(e->d_name), pack + "/" + e->d_name);
            closedir(dir);
        }
    }
}

void Textures::beginFrame() {
    announced_ = false;
    land();
}

void Textures::land() {
    std::vector<Loads::Done> done;
    {
        const std::lock_guard<std::mutex> lock(loads_->mutex);
        done.swap(loads_->done);
    }
    if (!done.empty()) ++epoch;
    for (const Loads::Done& d : done) {
        if (d.relief) {
            const auto it = reliefs_.find(d.name);
            if (it == reliefs_.end() || d.texture == nil) {  // dropped meanwhile (setRelief), or none made
                if (d.texture != nil) retired.push_back(d.texture);
                continue;
            }
            it->second.texture = d.texture;
            fresh.push_back(d.texture);
            continue;
        }
        Replacement& replacement = replacements_[d.name];
        replacement.loading = false;
        if (d.texture == nil) continue;
        replacement.texture = d.texture;
        replacement.repeats = d.repeats;
        fresh.push_back(d.texture);
        for (auto& entry : textures_)
            if (entry.second.name == d.name) {
                entry.second.replacement = d.texture;
                entry.second.replacementRepeats = d.repeats;
            }
    }
}

void Textures::upload(const DK2MTextureUpdateCommand& update, const std::uint8_t* pixels) {
    // Always a new texture: frames in flight still read the last one.
    Texture& texture = textures_[update.texture_id];
    ++epoch;
    if (texture.plain != nil) retired.push_back(texture.plain);
    texture.plain = newTexture(device_, update.width, update.height, pixels, update.row_pitch);
    texture.plainRepeats = edgesMeet(pixels, update.width, update.height, update.row_pitch);
    if (texture.plain != nil) fresh.push_back(texture.plain);
}

void Textures::setName(Texture& texture, const std::string& name) {
    const id<MTLTexture> hadReplacement = texture.replacement;
    if (texture.name != name) ++epoch;
    texture.name = name;
    texture.replacement = nil;
    if (name.empty()) { if (hadReplacement != nil) ++epoch; return; }
    requestRelief(name, texture.plain);
    const auto [it, added] = replacements_.try_emplace(name);
    texture.replacement = it->second.texture;
    texture.replacementRepeats = it->second.repeats;
    if (texture.replacement != hadReplacement) ++epoch;
    if (!added) return;  // asked for before
    it->second.loading = true;
    // Decoded on another thread; the block keeps its own copies (a captured
    // reference would still point at the caller's string).
    std::string path;
    const std::string file = lower(fileName(name));
    for (const auto& files : files_)
        if (const auto found = files.find(file); found != files.end()) { path = found->second; break; }
    const std::string key = name;
    const std::shared_ptr<Loads> loads = loads_;
    id<MTLDevice> device = device_;
    dispatch_group_async(loads->group, dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
        std::vector<std::uint8_t> bgra;
        std::size_t width = 0, height = 0;
        id<MTLTexture> loaded = decode(path, bgra, width, height) ? newTexture(device, width, height, bgra.data(), width * 4) : nil;
        const bool tiles = loaded != nil && edgesMeet(bgra.data(), width, height, width * 4);
        const std::lock_guard<std::mutex> lock(loads->mutex);
        loads->done.push_back({key, loaded, tiles});
    });
}

void Textures::name(const DK2MPageAtlasMapCommand& map) {
    if (packs_.empty() && !relief_.on()) return;
    if (!announced_) {  // the game names all its textures at once: the last names end here
        announced_ = true;
        for (auto& entry : textures_) setName(entry.second, {});
    }
    setName(textures_[map.textureId], std::string(map.name, strnlen(map.name, sizeof map.name)));
}

void Textures::endFrame() {
    if (!announced_) return;
    // Replacements no texture is named for any more (the last level's).
    for (auto it = replacements_.begin(); it != replacements_.end();) {
        const bool used = it->second.loading || std::any_of(textures_.begin(), textures_.end(), [&](const auto& entry) {
            return entry.second.name == it->first;
        });
        if (used) { ++it; continue; }
        if (it->second.texture != nil) retired.push_back(it->second.texture);
        ++epoch;
        it = replacements_.erase(it);
    }
    for (auto it = reliefs_.begin(); it != reliefs_.end();) {
        const bool used = std::any_of(textures_.begin(), textures_.end(), [&](const auto& entry) { return entry.second.name == it->first; });
        if (used) { ++it; continue; }
        if (it->second.texture != nil) retired.push_back(it->second.texture);
        ++epoch;
        it = reliefs_.erase(it);
    }
}

// A relief map: a pack's own <name>_n.png (DirectX's convention: green towards the picture's
// bottom), else made from the pack's replacement, else from the game's picture - on another thread.
void Textures::requestRelief(const std::string& name, id<MTLTexture> plain) {
    if (!relief_.on() || name.empty() || reliefs_.count(name)) return;
    const std::optional<dk2::render::ReliefParams> params = relief_.lookup(lower(name));
    if (!params) return;
    ++epoch;
    reliefs_[name] = {nil, *params};
    std::string own, glossy, replacement;
    const std::string ownFile = lower(fileName(name + "_n")), glossFile = lower(fileName(name + "_s")), file = lower(fileName(name));
    for (const auto& files : files_) {
        if (own.empty()) if (const auto f = files.find(ownFile); f != files.end()) own = f->second;
        if (glossy.empty()) if (const auto f = files.find(glossFile); f != files.end()) glossy = f->second;
        if (replacement.empty()) if (const auto f = files.find(file); f != files.end()) replacement = f->second;
    }
    std::vector<std::uint8_t> pixels;  // the game's, read now (the texture is the CPU's copy: shared or managed)
    std::size_t width = 0, height = 0;
    if (plain != nil) {
        width = plain.width;
        height = plain.height;
        pixels.resize(width * height * 4);
        [plain getBytes:pixels.data() bytesPerRow:width * 4 fromRegion:MTLRegionMake2D(0, 0, width, height) mipmapLevel:0];
    }
    const std::shared_ptr<Loads> loads = loads_;
    id<MTLDevice> device = device_;
    const std::string key = name;
    dispatch_group_async(loads->group, dispatch_get_global_queue(QOS_CLASS_UTILITY, 0), ^{
        const dk2::render::ReliefSources sources{own, glossy, replacement, pixels, width, height};
        const dk2::render::ReliefCache cache{readCachedRelief, writeCachedRelief};
        std::size_t w = 0, h = 0;
        const std::vector<std::uint8_t> map = dk2::render::buildReliefMap(sources, decode, &cache, w, h);
        id<MTLTexture> made = map.empty() ? nil : newTexture(device, w, h, map.data(), w * 4);
        const std::lock_guard<std::mutex> lock(loads->mutex);
        loads->done.push_back({key, made, false, true});
    });
}

void Textures::setRelief(const dk2::render::ReliefConfig& config) {
    if (config == relief_) return;
    relief_ = config;
    ++epoch;
    for (auto& entry : reliefs_)
        if (entry.second.texture != nil) retired.push_back(entry.second.texture);
    reliefs_.clear();
    for (auto& entry : textures_) requestRelief(entry.second.name, entry.second.plain);
}

const Textures::Relief* Textures::findRelief(std::uint32_t wireId) const {
    const auto it = textures_.find(wireId);
    if (it == textures_.end() || it->second.name.empty()) return nullptr;
    const auto r = reliefs_.find(it->second.name);
    return r == reliefs_.end() ? nullptr : &r->second;
}

bool Textures::repeats(std::uint32_t wireId) const {
    const auto it = textures_.find(wireId);
    if (it == textures_.end()) return false;
    return it->second.replacement != nil ? it->second.replacementRepeats : it->second.plainRepeats;
}

id<MTLTexture> Textures::find(std::uint32_t wireId) const {
    const auto it = textures_.find(wireId);
    if (it == textures_.end()) return nil;
    return it->second.replacement != nil ? it->second.replacement : it->second.plain;
}

void Textures::waitForPack() {
    dispatch_group_wait(loads_->group, DISPATCH_TIME_FOREVER);
    land();
}

}  // namespace native_host
