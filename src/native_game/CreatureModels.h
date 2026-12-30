#pragma once
#include "dk2_data/DataFiles.h"
// Models for the native game: an ArtResource (84 bytes: name[64], settings,
// type at +80: 5 static mesh, 6 animated mesh) -> <name>.kmf in Meshes.WAD ->
// materials, textures (engine cache, by name) and frames -> inline draws at a
// position and heading. Creatures pick an animation slot of their record;
// objects use their mesh resource (Objects.kwd +0x20).
//
// Decoded frames are cached per (animation, whole frame); textures are emitted
// once into a command block the caller prepends (the upload filter keeps the
// host from receiving them again). Everything is keyed by names from the data,
// so model packs and mods replace models without code changes.
#include "dk2_data/Definitions.h"
#include "dk2_data/TextureCache.h"
#include "dk2_game/World.h"
#include "GltfModel.h"
#include "ModelClips.h"  // AnimSlot, and the clip names each move takes

#include <cstdint>
#include <array>
#include <map>
#include <set>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

namespace dk2::ui { class Ui; }

namespace dk2::native_mesh { struct OwnedStaticKmfResource; }

namespace native_game {


// World-space triangles of one drawn model (a shadow caster) and the floor
// it stands on (z, up is -z).
// Glows (added materials) are left out. A material with cut-outs (wings, coins, bars, cobwebs)
// casts by its texture: `cuts` names those runs of `triangles`, `uv` goes with `xyz`.
struct Silhouette {
    struct Cut { std::uint32_t first, count, texture; };  // triangles[first .. first + count), the texture's wire id
    // Where its vertices lie in the stream they were emitted into (byte offset of the first
    // DK2MMeshVertex, the index of that vertex in `xyz`, how many): a shadow falling on the model
    // is written into them (DK2M_DRAW_MESH_VERTEX_SHADE).
    struct Span { std::size_t at; std::uint32_t first, count; };
    std::vector<Span> spans;
    // A model the host poses (DK2M_COMMAND_DRAW_CLIP): where its commands lie in that stream. It has no
    // vertices there to darken one by one: a shadow falling on it darkens it whole, through their tint.
    std::vector<std::size_t> clips;
    std::vector<float> xyz, uv;
    std::vector<std::uint32_t> triangles;
    std::vector<Cut> cuts;
    // A posed model whose outline is not collected (CreatureModels::setOutlines(false): the host
    // draws its shadow's mask from the vertices it posed): the box its casting points lie in.
    float lo[3] = {1e9f, 1e9f, 1e9f}, hi[3] = {-1e9f, -1e9f, -1e9f};
    float floorZ = -1.0f;
    bool skinned = false;  // a mod's skinned model (its outline for the shadows: points, CreatureModels::poseOutline)
};

struct ModelTexture {
    std::uint32_t wireId = 0;
    std::uint16_t width = 0, height = 0;
    std::string name;
    std::size_t pixels=0, pitch=0; // base mip in textureCommands_, for cut-out picking
};

class CreatureModels {
public:
    static constexpr float kFacing = 1.5707963f;  // creature/object model forward axis vs heading 0 (set by eye)

    CreatureModels();
    ~CreatureModels();
    CreatureModels(const CreatureModels&) = delete;
    CreatureModels& operator=(const CreatureModels&) = delete;

    // wad: Meshes.WAD bytes (kept); textures: engine cache index + data (kept).
    // Meshes a mod ships as Data/Meshes/<Name>.kmf replace Meshes.WAD's (null: the WAD only).
    void setFiles(const dk2::data::DataFiles* files) { files_ = files; }
    bool init(std::vector<std::uint8_t> wad, std::vector<std::uint8_t> textureIndex,
              std::vector<std::uint8_t> textureData, std::string& error);

    // Appends the creature's draws (false: no model for it, draw a placeholder).
    bool emit(const dk2::data::Definition& creature, AnimSlot slot, double seconds, float x, float y, float z,
              float heading, std::uint32_t tint, std::vector<std::uint8_t>& out, std::uint32_t& commands,
              bool loop = true,  // false: play once and hold the last frame (a fall)
              Silhouette* silhouette = nullptr,  // also collect the drawn triangles (shadows)
              float roll = 0,    // radians about its own forward axis (a victim on a wall wheel)
              float pitch = 0,   // radians about its own side axis, before the roll (laid on a flat wheel)
              bool unique = false,   // drawn with its "unique_" textures (a unique creature, a mercenary)
              float scale = 1.0f);   // its size (a mod's creature: scale_percent)
    // A static mesh by Meshes.WAD member name (without .kmf), e.g. a room or
    // terrain piece, turned by `yaw` radians about its own origin (no model
    // facing offset); false when it cannot be loaded.
    bool emitMesh(const std::string& name, float x, float y, float z, float yaw, std::vector<std::uint8_t>& out,
                  std::uint32_t& commands, float scale = 1.0f);
    bool emitHudMesh(dk2::ui::Ui& ui, const std::string& name, float x, float y, float scale, float spin, std::uint32_t frontTexture);
    // Same for an object's mesh resource, or another ArtResource of its record
    // at byte offset `art` (Objects.kwd: 0x20 mesh, chickens 0x1c4 eat, 0x218
    // scared; Doors.kwd and Traps.kwd records also keep their mesh at 0x20).
    static constexpr std::size_t kObjectMesh = 0x20;
    // Doors and traps (Doors/Traps.kwd): their open / firing animation and their close animation.
    static constexpr std::size_t kActiveArt = 0x20 + 4 * 84, kCloseArt = 0x20 + 5 * 84;
    // An animated mesh by Meshes.WAD member name, looping (the electric chair's Electrocute1-6).
    bool emitAnimated(const std::string& name, double seconds, float x, float y, float z, float heading,
                      std::vector<std::uint8_t>& out, std::uint32_t& commands);
    // Seconds the record's art at `art` takes to play once, 0 when it has none.
    double duration(const dk2::data::Definition& record, std::size_t art);
    double duration(const dk2::data::Definition& creature, AnimSlot slot);  // a creature's move
    bool emitObject(const dk2::data::Definition& object, double seconds, float x, float y, float z, float heading,
                    std::vector<std::uint8_t>& out, std::uint32_t& commands, std::size_t art = kObjectMesh,
                    Silhouette* silhouette = nullptr, std::uint32_t tint = 0xFFFFFFFFu, float tiltX = 0, float tiltY = 0,
                    float fraction = -1,  // >= 0: held at that point of its animation
                    bool once = false);   // played once from seconds 0, then held

    // A mod's renamed art (`to` prefix) that falls back to the original (`from`
    // prefix) where the mod ships no mesh of its own.
    void addArtFallback(std::string to, std::string from) { artFallbacks_.emplace_back(std::move(to), std::move(from)); }
    // A creature drawn by a mod's skinned model (GltfModel.h): Data/Models/<model>.glb, its clips taken
    // for the game's moves by their names (slotClips in CreatureModels.cpp: idle, walk, run, melee, die,
    // happy, angry, sleep, eat ... - a move with no clip of its own takes a near one, at last idle).
    // A model that cannot be read leaves the creature its own art (told once on stderr).
    void setModel(std::uint16_t creature, std::string model) { creatureModels_[creature] = std::move(model); }
    // Wire id of an engine texture by name (loaded on first use; 0 if missing).
    std::uint32_t textureId(const std::string& name) { return texture(name); }
    // Folders of the mods' own pictures (their textures/, later ones first): a name the game's
    // cache does not hold - a new creature's portrait, a new room's icon - is read from there,
    // as "<name>.png" with '\\' and other characters a file name cannot hold as '_' (the names
    // a resource pack uses).
    void setImageDirs(std::vector<std::string> dirs) { imageDirs_ = std::move(dirs); }
    // Whether a texture is a mod's own picture - a name the game does not have, read from those folders: an
    // icon or a card that is the picture alone, where the game's has its frame painted in. A mod's (or a
    // pack's) picture under one of the game's own names stands in for the game's and is laid out as it is.
    bool modPicture(std::uint32_t texture) const;
    // A creature's own skinned model's animation of this name (any case), looping - a need's `clip` key played by
    // a creature that has a model (mods/README.md "A skinned model"); false when it has no model or no such clip.
    bool emitModelClip(const dk2::data::Definition& creature, const std::string& name, double seconds, float x, float y, float z,
                       float heading, std::uint32_t tint, std::vector<std::uint8_t>& out, std::uint32_t& commands,
                       Silhouette* silhouette = nullptr, float scale = 1.0f);
    // A creature's clip by mesh name (a mod's, Data/Meshes/<name>.kmf), played at `fps`, looping.
    bool emitClip(const std::string& name, int fps, double seconds, float x, float y, float z, float heading, std::uint32_t tint,
                  std::vector<std::uint8_t>& out, std::uint32_t& commands, Silhouette* silhouette = nullptr, float scale = 1.0f);
    // A texture the app makes (BGRA8, width x height), sent with the game's
    // textures under `name`; its wire id (the same name again returns it).
    std::uint32_t addTexture(const std::string& name, std::uint16_t width, std::uint16_t height,
                             const std::vector<std::uint8_t>& bgra);

    // A place on a creature's body, for what rides on it (the light it carries: WorldStream carryLight, config
    // [glow]). `ref` is where that is in the model's own space as the creature stands idle - tiles to its right,
    // forward and up from its feet: the point of its model nearest that, in the first frame of its idle move, is
    // followed through whatever move it is in (a creature's moves number their points alike). Asked after emit()
    // drew the creature: true with the point's place in the world in `xyz` - or, for a skinned model, with
    // `skinAt`, its commands' place in the stream: its matrices may not be there yet (deferSkins), so skinPoint()
    // gives the place after finishSkins(). False: nothing to follow (no model; one posed here vertex by vertex) -
    // the caller sets it by the model's place and heading.
    struct BodyPoint {
        float xyz[3] = {0, 0, 0};
        std::size_t skinAt = ~std::size_t(0);
        std::uint32_t vertex = 0;
    };
    bool bodyPoint(const dk2::data::Definition& creature, const float ref[3], BodyPoint& out);
    bool skinPoint(const std::vector<std::uint8_t>& stream, BodyPoint& point) const;

    // Models posed by the GPU (FrameProtocol.h DK2M_COMMAND_DRAW_CLIP): while on, a model drawn
    // without a silhouette goes out as a few small commands - which clip, which frames, where -
    // and its clip is registered the first time it is drawn (clipCommands). Off: every vertex is
    // posed here and sent, as a host that cannot pose needs it. A clip whose frames do not share
    // their vertices' normals, UVs and triangles is always posed here.
    void setInstanced(bool on) { instanced_ = on; clipBudget_ = kClipMsAFrame; }
    // A mod's skinned model (GltfModel.h) goes to the host as its bind pose once and its bone matrices a
    // creature a frame (DK2M_INPUT_POSES_SKINS); off, and the host poses: as clips baked from it.
    // (No host posing: skinned here either way.)
    void setSkinned(bool on) { skinned_ = on; }
    // Off: a posed model's Silhouette gets its commands and its box only, not its triangles (the
    // host draws the shadow masks; poseClip() gives the triangles of the few that are asked for).
    void setOutlines(bool on) { outlines_ = on; }
    // Skinned models drawn into `out` between these two are posed together, on the engine's workers, at
    // finishSkins(): their commands are written at once with room for their matrices and boxes, filled in
    // there - the same bytes as one at a time, in the same order (`casters`: where their silhouettes are,
    // for their boxes). Nothing may read those commands' matrices or boxes before finishSkins().
    void deferSkins(std::vector<std::uint8_t>* out, std::vector<Silhouette>* casters);
    void finishSkins();
    // Whose model the next emit() draws, and the world's clock: a creature that changes its move is
    // carried from the pose it was in to the new move over kMoveBlend seconds, instead of a cut
    // (NATIVE POLICY: the original cuts). Only for models the host
    // poses, between two clips of one model: as many points, the same triangles over their numbers
    // (a creature's moves are: checked on Level10's creatures). 0: nobody (things, a creature drawn outside the world).
    void setActor(std::uint64_t who, double now);
    static constexpr double kMoveBlend = 0.2;
    // CLIP_REGISTER commands for every clip drawn by the GPU so far (a new host is sent them all).
    const std::vector<std::uint8_t>& clipCommands() const { return clipCommands_; }
    std::uint32_t clipCommandCount() const { return clipCommandCount_; }
    // One DK2MDrawClipCommand's surface posed here, appended as the inline draw it stands for
    // (picking a creature under the pointer; a host that cannot pose). False: not a known clip.
    bool poseClip(const std::uint8_t* drawClip, std::vector<std::uint8_t>& out);
    // A DRAW_CLIP's outline for the game's shadows (OriginalShadows: does a shadow fall on whoever stands
    // there?), world space. A game's clip: its surface posed in full (poseClip), its points to `xyz` and its
    // triangles (over all of `xyz`) to `triangles`. A skinned model: the whole model, from its first surface (the
    // one that brings the matrices; the rest add nothing), as points alone to `dots` - its vertices thinned on a
    // grid of 1/32 of its height, one a cell and bone (a few cm apart, closer than a mask's texel, so they fill
    // its silhouette): its shadow's question, asked of its every triangle, took 50 ms a frame with 50 in view.
    // Safe on the engine's workers (one model's at a time each).
    bool poseOutline(const std::uint8_t* drawClip, std::vector<float>& xyz, std::vector<std::uint32_t>& triangles, std::vector<float>& dots);

    // TEXTURE_UPDATE commands for every texture loaded so far.
    const std::vector<std::uint8_t>& textureCommands() const { return textureCommands_; }
    std::uint32_t textureCommandCount() const { return textureCommandCount_; }
    const std::vector<ModelTexture>& textures() const { return textures_; }
    double pickAlpha(std::uint32_t id,double u,double v) const;

private:
    struct Animation;
    Animation* load(const std::uint8_t* art);  // an 84-byte ArtResource
    Animation* loadMember(const std::string& name, bool animated, bool unlit = false);
    bool emitArt(Animation* anim, double seconds, float x, float y, float z, float heading, std::uint32_t tint,
                 std::vector<std::uint8_t>& out, std::uint32_t& commands, bool loop = true, float yawOffset = kFacing,
                 Silhouette* silhouette = nullptr, float scale = 1.0f, float tiltX = 0, float tiltY = 0, float fraction = -1);
    std::uint32_t texture(const std::string& name);
    std::uint32_t surfaceMap(const std::string& model, const GltfModel& gltf, const GltfModel::Surface& surface);
    bool registerClip(Animation* anim);
    bool emitInstance(Animation* anim, std::uint32_t frameA, std::uint32_t frameB, float blend, const float world[12], std::uint32_t tint,
                      std::vector<std::uint8_t>& out, std::uint32_t& commands, Silhouette* silhouette, Animation* from = nullptr,
                      std::uint32_t fromFrame = 0, float fromWeight = 0);
    bool emitSkin(Animation* anim, double seconds, const float world[12], std::uint32_t tint, std::vector<std::uint8_t>& out, std::uint32_t& commands,
                  Silhouette* silhouette, Animation* from, std::uint32_t fromFrame, float fromWeight);
    void outline(const Animation* anim, const std::vector<float>& points, Silhouette* silhouette) const;
    const dk2::native_mesh::OwnedStaticKmfResource* frameOf(Animation* anim, std::uint32_t frame);

    std::vector<std::uint8_t> wad_, textureIndexBytes_, textureData_;
    std::vector<std::pair<std::string, std::string>> artFallbacks_;
    const dk2::data::DataFiles* files_ = nullptr;
    dk2::data::TextureCache cache_;
    std::vector<std::string> imageDirs_;
    std::string meshName(const std::string& name) const;
    bool modImage(const std::string& name, std::vector<std::uint8_t>& bgra, unsigned& width, unsigned& height) const;
    std::string modFile(const std::string& name) const;  // the mods' picture of that name, "" none
    std::set<std::uint32_t> modPictures_;                // the textures read from them
    std::map<std::string, std::unique_ptr<Animation>> animations_;  // by resource name; null = unavailable
    struct Shape;   // a glTF model's vertices, triangles and surfaces: its clips share them
    // height: its bind pose's top. variants: a move's clips by its name - "dance" and "dance.boom", "dance.bass" ...
    // (a name with a dot is a variant of the name before it), each list in the file's order.
    struct Model {
        std::vector<std::unique_ptr<Animation>> clips; std::map<std::string, std::size_t> byName; float height = 0;
        std::map<std::string, std::vector<std::size_t>> variants;
    };
    std::map<std::string, std::unique_ptr<Model>> models_;  // by file name; null: cannot be read
    std::map<std::uint16_t, std::string> creatureModels_;
    Model* model(const std::string& name);
    Animation* modelClip(Model& model, AnimSlot slot, double& seconds);
    // A move's clip by name: one of its variants for this actor and this stretch of time (`seconds` made the time
    // into that stretch), else the clip of that very name; null: none.
    Animation* variantClip(Model& model, const std::string& name, double& seconds) const;
    static constexpr double kVariantSeconds = 10.0;  // how long one of a move's variants plays before another
    std::map<std::string, std::uint32_t> textureIds_;
    bool uniqueBank_ = false;  // the creature being emitted takes the "unique_" texture row
    std::vector<std::uint8_t> textureCommands_;
    std::uint32_t textureCommandCount_ = 0;
    std::vector<ModelTexture> textures_;
    bool instanced_ = false, outlines_ = true, skinned_ = false;
    std::mutex outlineLock_;        // poseOutline of a game's clip (poseClip): one at a time
    std::vector<float> posedRows_;  // poseClip: the matrices the last skinned draw brought (a creature's later surfaces take them)
    // A clip's frames are decoded a few a frame before it is registered (the model is posed here
    // meanwhile): a long one all at once was a hitch on its first use (254 frames: 39 ms on an M4).
    struct Move { Animation* anim = nullptr; std::uint32_t frame = 0; Animation* from = nullptr; std::uint32_t fromFrame = 0; double changed = 0, seen = 0; };
    std::unordered_map<std::uint64_t, Move> moves_;  // each actor's move, and the one it left
    std::uint64_t actor_ = 0;
    double actorNow_ = 0, movesSwept_ = 0;
    // By the clock, not a count: 16 frames a frame took half a minute to bring in a whole level's
    // clips (a view of all Level10: its models posed here all that while, their shadow masks drawn here too).
    static constexpr double kClipMsAFrame = 3.0;
    double clipBudget_ = kClipMsAFrame;
    std::vector<std::uint8_t> clipCommands_;
    std::uint32_t clipCommandCount_ = 0;
    std::vector<Animation*> clips_;  // by clip id - 1
    struct SkinJob {  // a skinned model drawn while deferSkins: posed at finishSkins
        Animation* anim; double seconds; float world[12]; Animation* from; std::uint32_t fromFrame; float fromWeight;
        std::size_t at, end;  // its commands in the deferred stream
        std::ptrdiff_t caster;  // its silhouette in the deferred casters, or -1
    };
    std::vector<SkinJob> skinJobs_;
    // The model the last emitArt() gave the host to pose (anim null: none, or posed here), for bodyPoint().
    struct Drawn { Animation* anim = nullptr; std::uint32_t frame = 0, next = 0; float blend = 0; float world[12] = {}; std::size_t skinAt = ~std::size_t(0); };
    Drawn drawn_;
    std::map<std::pair<std::uint16_t, std::array<float, 3>>, std::uint32_t> bodyPoints_;  // a creature's point by its `ref`
    std::vector<std::uint8_t>* deferOut_ = nullptr;
    std::vector<Silhouette>* deferCasters_ = nullptr;
    // A skin's matrices (GltfModel::palette, carried from the move it left) and its box in the world.
    void poseSkin(const Animation* anim, double seconds, const float world[12], const Animation* from, std::uint32_t fromFrame, float fromWeight,
                  std::vector<float>& rows, float lo[3], float hi[3]) const;
};

}  // namespace native_game
