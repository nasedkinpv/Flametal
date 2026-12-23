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
// NATIVE POLICY (the original's particle motion is not traced): bursts every
// quarter second, gravity mass x 2.5 tiles/s^2; mesh elements and effect
// lights are not drawn yet.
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
    void take(std::vector<dk2::game::World::VisualEffect>& effects);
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
        // An effect's own sprite (its ArtResource): tinted by the owner (art
        // flag 0x2), standing on its point (0x40), and the effect's scale
        // flag 0x20: min to max over half its life, then down to nothing.
        bool ownerTint = false, standing = false, pulse = false;
    };
    struct Effect {
        Motion m;
        std::uint16_t next = 0;
        std::vector<std::uint16_t> generate;
        float originRange = 0;  // tiles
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
        float x, y, z, life, age, nextBurst;
    };
    void spawn(std::uint16_t id, float x, float y, float z, int depth, dk2::game::PlayerId owner = 0);
    bool resolve(Element& e);  // its frames' textures, on first use
    void particle(std::uint16_t element, float x, float y, float z);
    float uniform(float a, float b) { return a + (b - a) * std::uniform_real_distribution<float>(0, 1)(rng_); }

    std::map<std::uint16_t, Effect> effects_;
    std::map<std::uint16_t, Element> elements_;
    std::map<std::uint16_t, Element> ownArt_;  // effects' own sprites, by effect id
    std::map<std::uint16_t, Element> shotArt_;  // shots' sprites, by Shots.kwd id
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
