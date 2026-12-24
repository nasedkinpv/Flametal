#pragma once
// Visual effects (Effects.kwd / EffectElements.kwd): the simulation names an
// effect and a place (World::effects, the original's createEffect calls);
// this plays it - an effect emits its elements (sprites) in bursts while it
// lives, sets off its child and next effects, and each element flies with
// its record's speeds, mass, air friction and bounce, grows or shrinks,
// fades and animates its texture frames, drawn facing the camera.
// Record layouts as OpenKeeper reads them (facts only), checked against the
// shipped banks (Effect 246 bytes, EffectElement 182).
// A sprite is scale x width by scale x height, centred (CEngineSprite
// 0x57F1E0 / 0x57F3D0); an element starts at a random scale and, shrinking or
// growing, ends at that times its ratio (0x435F20).
// How many, where and how bright, as DKII.EXE v1.70 does it (read, not run):
// - Effects tick twenty times a second by the clock (CBridge 0x43BF42: 50 ms
//   steps). Each tick while its life lasts an effect (generation type 4,
//   0x4386F0: 339 of the 370) generates, once in (data[9] + 1) ticks,
//   elementsPerTurn times: one of its ids at random (flag 0x400), else every
//   one of them. Flag 0x80: elements; 0x40: effects, the same way.
// - Where: a random bearing, 23 x data[8] .. 23 x data[0] from the effect
//   (1/4096 tile), 16 x data[1] .. 16 x data[2] above it (0x435660).
// - An element's colour is its record's three bytes as they are (0x435F20 at
//   0x43631B; art type 1: white; art flag 0x2: its keeper's colour, no
//   channel under 0x30), each x 1/255 for the sprite (0x59C4CA..0x59C58C).
// - Fading (flag 0x8, 0x436430): once no more ticks are left than the largest
//   channel's value, each channel is scaled by (left - 1) / left a tick - to
//   black as it ends; and under life x (1 - fade% / 100) ticks left (never,
//   at the usual 100) the alpha is left / that.
// - Motion (0x4476E0, a tick): the mass comes off the speed up, the speed
//   loses airFriction x 16 of itself, then moves the thing; speeds are in
//   1/65536 tile a tick (so the record's x 1.25 tiles a second, and gravity
//   mass x 25 tiles/s^2). An element starts on a random bearing at a speed
//   between its two, and up at one between its two (0x435F20).
// NATIVE POLICY: the floor (stick or bounce by elasticity) and what an
// effect's own flight is aimed by (here a random bearing; the original is
// given one); flag 0x4000's count is not thinned by the detail level
// (0x69752C); a sprite takes no light (the original adds the point lights
// about to its colour, 0x57C080) - so a blended sprite (art type 2: smoke,
// feathers, whose bytes are near black and lit by those) keeps the old look,
// its colour's hue at full brightness and its alpha fading over its life.
// The effects' own lights are NativeLighting's; hit and death effects of an
// effect, the other generation types and the visibility test are not played.
// Two halves on purpose: take/step run the effects as the data says and
// leave plain particle state (particles()); emit is only the classic look of
// that state. A modern look (GPU particles, soft blending, effect lights)
// replaces emit, not the data or the rules.
#include "CreatureModels.h"
#include "dk2_data/Definitions.h"
#include "dk2_game/World.h"
#include "dk2_render/NativeLighting.h"
#include "dk2_render/FrameProtocol.h"

#include <cstdint>
#include <functional>
#include <map>
#include <random>
#include <string>
#include <vector>

namespace native_game {

class Effects {
public:
    void init(const dk2::data::GameDefinitions& defs, CreatureModels& models);
    // Plays the effects the simulation set off (and empties the list).
    void take(dk2::game::World& world);  // world.effects, emptied
    // How an owner's effects are tinted (art flag 0x2: the keeper's colour), ARGB.
    std::function<std::uint32_t(dk2::game::PlayerId)> ownerColor;
    void step(double seconds);
    // Effects the world shows without an event (presentation only): a
    // sleeper's snoring in its lair (Lair effect 2), a gold pile's or spell
    // book's sparkle (Objects.kwd 856), an armed trap's idle effect
    // (Traps.kwd 502); `seen` limits them to explored tiles.
    void ambient(const dk2::game::World& world, double seconds, const std::function<bool(std::int32_t)>& seen);
    // This frame's flying shots whose art is a sprite (Shots.kwd ArtResource
    // at 0x20, type 2/3: Fireball's FB0), drawn with the particles; `seen`
    // drops those in the fog; `at`: where each is drawn this frame, x, y, z a shot (WorldStream::shotsAt, between
    // its ticks).
    void shots(const dk2::game::World& world, const std::vector<float>& at, const std::function<bool(const dk2::game::Fixed3&)>& seen);
    // The lights of the effects playing (Effects.kwd Light at 116: offset,
    // radius, colour), fading out over the effect's life; the newest 16.
    std::vector<dk2::render::PointLight> lights() const;
    // Mesh elements (rocks, coins): drawn through the model loader.
    void emitMeshes(CreatureModels& models, std::vector<std::uint8_t>& out, std::uint32_t& commands) const;
    void emit(const DK2MCameraSetCommand& camera, std::vector<std::uint8_t>& out, std::uint32_t& commands) const;
    // The look emit draws: modern (soft, sorted; native-render.toml [effects]) or classic quads.
    void setModern(bool modern) { modern_ = modern; }
    // What a renderer draws: where each particle is and how it looks now.
    struct View { float x, y, z, halfWidth, halfHeight, alpha, rgb[3]; std::uint32_t texture; bool additive, standing = false; };
    std::vector<View> view() const;
    // Sprites that are not the effects' own, drawn with them this frame and the frames after until set again (the
    // glows of what carries a light: WorldStream::sprites).
    void setExtra(std::vector<View> views) { extra_ = std::move(views); }
    std::size_t particles() const { return particles_.size(); }

private:
    struct Motion {  // shared by effects and elements
        float mass = 0, airFriction = 0, elasticity = 0;
        float minSpeedXy = 0, maxSpeedXy = 0, minSpeedYz = 0, maxSpeedYz = 0, minScale = 0, maxScale = 0;
        float scaleRatio = 1;  // elements: where a shrinking or growing one ends, times its start (raw 152)
        std::uint32_t flags = 0;
        std::uint16_t minHp = 0, maxHp = 0;
    };
    struct Element {
        Motion m;
        std::string art;                    // texture name stem: frames are <art><n>
        std::uint32_t frameCount = 0;
        bool resolved = false;              // textures loaded on first use
        bool mesh = false;                  // ArtResource MESH / ANIMATING_MESH: `art` is a Meshes.WAD member
        std::vector<std::uint32_t> frames;  // texture wire ids
        bool additive = true, animated = false, randomStart = false;
        float width = 1, height = 1;
        std::uint16_t death = 0;
        float rgb[3] = {1, 1, 1};
        std::uint8_t fade = 0;
        std::uint8_t top = 0;  // the largest of its colour's bytes: the ticks its colour takes to go black (0x436430)
        bool keeperColour = false;  // an element's art flag 0x2: its keeper's colour instead, no channel under 0x30
        // An effect's own sprite (its ArtResource): tinted by the owner (art
        // flag 0x2), standing on its point (0x40), and the effect's scale
        // flag 0x20: min to max over half its life, then down to nothing.
        bool ownerTint = false, standing = false, pulse = false;
    };
    struct Effect {
        Motion m;
        std::uint16_t next = 0;
        std::vector<std::uint16_t> generate;
        float originRange = 0, innerRange = 0, lowest = 0, highest = 0;  // tiles: where its elements start (0x435660)
        std::uint16_t randomness = 0;  // generates once in this + 1 ticks
        float lightRadius = 0, lightZ = 0, lightRgb[3] = {0, 0, 0};
        std::uint8_t perTurn = 0;
        const Element* art = nullptr;  // its own sprite, if it has one (effect 20's flame)
    };
    struct Particle {
        const Element* e;
        float x, y, z, vx, vy, vz;  // tiles; z up from the floor
        float life, age, scale0, scale1;
        std::uint32_t frame0;
        float yaw, spin;
        dk2::game::PlayerId owner = 0;
    };
    struct Emitter {
        const Effect* e;
        float x, y, z, life, age;
        std::uint32_t ticks = 0;  // generated so far, one a twentieth of a second
        float vx = 0, vy = 0, vz = 0;
        dk2::game::PlayerId owner = 0;
    };
    void spawn(std::uint16_t id, float x, float y, float z, int depth, dk2::game::PlayerId owner = 0);
    void generate(std::size_t emitter);  // one tick's elements or effects
    bool resolve(Element& e);  // its frames' textures, on first use
    void particle(std::uint16_t element, float x, float y, float z, dk2::game::PlayerId owner = 0);
    float uniform(float a, float b) { return a + (b - a) * std::uniform_real_distribution<float>(0, 1)(rng_); }

    std::map<std::uint16_t, Effect> effects_;
    std::map<std::uint16_t, Element> elements_;
    std::map<std::uint16_t, Element> ownArt_;  // effects' own sprites, by effect id
    std::map<std::uint16_t, Element> shotArt_;  // shots' sprites, by Shots.kwd id
    // Lightning (Shots.kwd art type 7, a procedural mesh: the keeper's Thunderbolt is its kind 2, the creatures'
    // Lightning Shot kind 7). The original (0x5A01A0) draws kind 2 as one jagged line and kind 7 as three between
    // the shot and its caster - or, with none, a point a tile up - made again every frame by midpoint
    // displacement (0x5A0030 / 0x59F940: each half's middle moved by up to 0.094 of its length an axis, down to
    // 0.06 of a tile, with branches), as ribbons of the engine's "Lightning" texture. NATIVE POLICY here: the line
    // is a string of soft additive dots of ours, not ribbons; a spell's lightning acts at once in this
    // simulation and makes no shot, so its bolt is drawn when its strike's effect arrives (take): the keeper's
    // from kBoltSky above the floor down to it for kBoltSeconds, a creature's from the creature; a lightning shot
    // that is in the world (a trap's) is drawn from over it while it lasts; and a bolt lights what is about it.
    struct Bolt { float a[3], b[3]; float left; int strands; };
    std::vector<Bolt> bolts_;                    // the spells', timed
    std::map<std::uint64_t, Bolt> shotBolts_;    // a lightning shot's, by caster and kind; kept a moment after it
    std::map<std::uint8_t, int> boltShots_;      // Shots.kwd id -> lines
    std::map<std::uint16_t, int> boltEffects_;   // their hit effects
    std::uint32_t boltTexture_ = 0;
    std::uint64_t lastTake_ = 0;                 // the world's tick at the last take
    void boltViews(const Bolt& bolt, std::uint32_t seed, std::vector<View>& out) const;
    std::vector<View> shotViews_;               // this frame's
    std::vector<View> extra_;
    std::vector<Particle> particles_;
    std::vector<Emitter> emitters_;
    std::mt19937 rng_{1234};
    CreatureModels* models_ = nullptr;
    bool modern_ = true;
    // Ambient sources, from the records at init.
    std::map<std::uint16_t, std::uint16_t> objectIdle_, trapIdle_;
    std::uint16_t snore_ = 0;
    double ambientClock_ = 0, lastAmbient_ = 0;
};

}  // namespace native_game
