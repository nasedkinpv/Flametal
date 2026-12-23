#pragma once
// The host core's textures: what the game uploads (TEXTURE_UPDATE, by wire
// id) and, over a named one, its high-resolution replacement from a resource
// pack - a directory of <texture name>.png (PAGE_ATLAS_MAP carries the names).
// Pack images are decoded off the frame's
// thread and take over once ready. One thread, like the core.
#import <Metal/Metal.h>

#include "HostCore.h"
#include "dk2_render/Relief.h"

#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

namespace native_host {

class Textures {
public:
    // `packs`: directories of replacements, the first that has a texture's
    // wins; none: no replacements.
    Textures(id<MTLDevice> device, std::vector<std::string> packs);

    // A frame's commands, in stream order between begin and end.
    void beginFrame();
    void upload(const DK2MTextureUpdateCommand& update, const std::uint8_t* pixels);
    void name(const DK2MPageAtlasMapCommand& map);
    void endFrame();

    id<MTLTexture> find(std::uint32_t wireId) const;  // nil when the id was never uploaded
    // Whether the texture find() gives repeats without a step at its edges (a liquid's is then
    // drawn as it is; one that does not is cross-faded over its seams, HostShaders.metal).
    bool repeats(std::uint32_t wireId) const;
    // Relief: the textures the config names get a normal map - a pack's <name>_n.png, or made from the
    // picture drawn (dk2_render/Relief.h) - its gloss mask from a pack's <name>_s.png if there is one,
    // and the config's values for them. Off: none. Applies to the named ones now.
    void setRelief(const dk2::render::ReliefConfig& config);
    struct Relief {
        id<MTLTexture> texture;  // nil: being made
        dk2::render::ReliefParams params;
    };
    const Relief* findRelief(std::uint32_t wireId) const;  // nullptr, or no texture: none (yet)
    void waitForPack();                               // every requested replacement has been decoded (a capture)

    // For the core to take: textures made since it last did (they are not
    // resident yet), and the ones they replaced, which frames in flight may
    // still read.
    std::vector<id<MTLTexture>> fresh, retired;
    // Counts the changes of what find(), findRelief() and repeats() answer: what was made ready by them (a kept
    // draw's textures and relief) is made again when it differs.
    std::uint64_t epoch = 1;

private:
    struct Texture {
        id<MTLTexture> plain, replacement;
        bool plainRepeats = false, replacementRepeats = false;
        std::string name;
    };
    struct Replacement {
        id<MTLTexture> texture;  // nil: not decoded yet, or the pack has none
        bool repeats = false;    // (see repeats())
        bool loading = false;
    };
    struct Loads;  // decoded images on their way back to this thread

    void setName(Texture& texture, const std::string& name);
    void requestRelief(const std::string& name, id<MTLTexture> plain);
    void land();  // decoded replacements take over

    id<MTLDevice> device_;
    std::vector<std::string> packs_;
    // Each pack's files by lower-case name: the game's records and the pack's files differ in case
    // (gui\creatures\evil\warlock-bg, GUI_Creatures_Evil_warlock-bg.png), and an iPad's file system
    // tells case apart where a Mac's does not.
    std::vector<std::unordered_map<std::string, std::string>> files_;
    std::unordered_map<std::uint32_t, Texture> textures_;  // by wire id
    std::unordered_map<std::string, Replacement> replacements_;  // by name
    dk2::render::ReliefConfig relief_;
    std::unordered_map<std::string, Relief> reliefs_;  // by name
    std::shared_ptr<Loads> loads_;
    bool announced_ = false;  // this frame named its textures
};

}  // namespace native_host
