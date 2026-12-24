#include "Effects.h"

#include "dk2_game/Spells.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <string>
#include <tuple>

namespace native_game {
namespace {

using dk2::data::le16;
using dk2::data::le32;
using dk2::data::les32;

constexpr std::size_t kEffectBytes = 246, kElementBytes = 182, kArt = 32;
constexpr std::uint32_t kShrink = 0x2, kExpand = 0x4, kFade = 0x8, kDieWhenHitSolid = 0x1, kStick = 0x10;
constexpr std::uint32_t kGenerateEffects = 0x40, kGenerateElements = 0x80;
constexpr std::uint8_t kArtAlpha = 2, kArtAdditive = 3, kArtMesh = 5, kArtAnimatingMesh = 6;
constexpr std::uint32_t kArtAnimatingTexture = 0x4, kArtRandomStart = 0x20;
constexpr std::uint32_t kPickOne = 0x400;  // an effect: one of its ids at random a time, not each of them
// A speed is in 1/65536 of a tile a tick: the record's number (1/4096) added to a position kept sixteen times
// finer (0x4476E0), so x 20 / 16 tiles a second; each tick the mass comes off the speed up, the same way:
// x 400 / 16 tiles a second a second.
constexpr float kBoltSky = 2.5f, kBoltSeconds = 0.4f;  // NATIVE POLICY (Effects.h)
constexpr float kGravity = 25.0f, kSpeed = 1.25f, kTicks = 20.0f;
constexpr std::size_t kMaxParticles = 6000, kMaxEmitters = 400;

float fixed(const std::uint8_t* p) { return float(les32(p)) / 4096.0f; }
float fraction(const std::uint8_t* p) { return float(les32(p)) / 65536.0f; }

// mass, airFriction, elasticity, as both records lay them out from `at`.
void physics(const std::uint8_t* r, std::size_t at, float& mass, float& air, float& elastic) {
    mass = fixed(r + at);
    air = fraction(r + at + 4);
    elastic = fraction(r + at + 8);
}

}  // namespace

void Effects::init(const dk2::data::GameDefinitions& defs, CreatureModels& models) {
    models_ = &models;
    for (const dk2::data::Definition& d : defs.objects().all())
        if (d.raw.size() >= 858 && le16(d.raw.data() + 856) != 0) objectIdle_[d.id] = le16(d.raw.data() + 856);
    for (const dk2::data::Definition& d : defs.traps().all())
        if (d.raw.size() >= 504 && le16(d.raw.data() + 502) != 0) trapIdle_[d.id] = le16(d.raw.data() + 502);
    if (const dk2::data::Definition* lair = defs.rooms().findByName("Lair"); lair != nullptr && lair->raw.size() >= 904)
        snore_ = le16(lair->raw.data() + 902);  // Lair effect 2: Snorring z's
    for (const dk2::data::Definition& d : defs.bank(dk2::data::DefinitionKind::EffectElements).all()) {
        if (d.raw.size() < kElementBytes) continue;
        const std::uint8_t* r = d.raw.data();
        Element e;
        physics(r, 116, e.m.mass, e.m.airFriction, e.m.elasticity);
        e.m.minSpeedXy = fixed(r + 128); e.m.maxSpeedXy = fixed(r + 132);
        e.m.minSpeedYz = fixed(r + 136); e.m.maxSpeedYz = fixed(r + 140);
        e.m.minScale = fixed(r + 144); e.m.maxScale = fixed(r + 148);
        e.m.scaleRatio = fixed(r + 152);
        e.m.flags = le32(r + 156);
        e.m.minHp = le16(r + 162); e.m.maxHp = le16(r + 164);
        e.death = le16(r + 166);
        e.fade = r[179];
        // The art: a sprite, its frames named <name><n> in the texture cache.
        const std::uint8_t type = r[kArt + 80];
        e.mesh = type == kArtMesh || type == kArtAnimatingMesh;
        if (!e.mesh && type != kArtAlpha && type != kArtAdditive && type != 1) continue;
        e.additive = type == kArtAdditive;
        const std::uint32_t artFlags = le32(r + kArt + 64);
        // Its colour: the bytes as they are (0x43631B) - a dim steam is dim. A blended sprite's stay as they
        // were here, the hue at full brightness: its bytes count on the lights about, which no sprite takes yet
        // (Effects.h, NATIVE POLICY).
        e.top = std::max({r[174], r[175], r[176]});
        for (int k = 0; k < 3; ++k)
            e.rgb[k] = type == 1 ? 1.0f : e.additive ? float(r[174 + k]) / 255.0f : e.top > 0 ? float(r[174 + k]) / float(e.top) : 1.0f;
        e.keeperColour = type != 1 && (artFlags & 0x2u) != 0;
        e.width = fixed(r + kArt + 68);
        e.height = fixed(r + kArt + 72);
        const std::uint32_t frames = le32(r + kArt + 76);
        e.animated = (artFlags & kArtAnimatingTexture) != 0;
        e.randomStart = (artFlags & kArtRandomStart) != 0;
        e.standing = (artFlags & 0x40u) != 0;  // stands on its point, as any sprite resource (0x59C360)
        e.art.assign(reinterpret_cast<const char*>(r + kArt), strnlen(reinterpret_cast<const char*>(r + kArt), 64));
        e.frameCount = frames;
        if (e.art.empty()) continue;
        elements_[d.id] = std::move(e);
    }
    for (const dk2::data::Definition& d : defs.bank(dk2::data::DefinitionKind::Shots).all()) {
        if (d.raw.size() < kArt + 84) continue;
        const std::uint8_t* r = d.raw.data();
        const std::uint8_t type = r[kArt + 80];
        if (type == 7 && !(le32(r + kArt + 64) & 1u)) {  // lightning (Effects.h); art flag 1 (the gas cloud, the Deconstructor): none - a guess
            const int lines = le32(r + kArt + 68) == 7 ? 3 : 1;
            boltShots_[std::uint8_t(d.id)] = lines;
            if (d.raw.size() >= 188 && le16(r + 186) != 0) boltEffects_[le16(r + 186)] = 1;
        }
        if (type != kArtAlpha && type != kArtAdditive) continue;  // meshes: WorldStream
        Element a;
        a.art.assign(reinterpret_cast<const char*>(r + kArt), strnlen(reinterpret_cast<const char*>(r + kArt), 64));
        if (a.art.empty()) continue;
        a.additive = type == kArtAdditive;
        const std::uint32_t artFlags = le32(r + kArt + 64);
        a.width = fixed(r + kArt + 68);
        a.height = fixed(r + kArt + 72);
        a.frameCount = le32(r + kArt + 76);
        a.animated = (artFlags & kArtAnimatingTexture) != 0;
        shotArt_[d.id] = std::move(a);
    }
    for (const dk2::data::Definition& d : defs.bank(dk2::data::DefinitionKind::Effects).all()) {
        if (d.raw.size() < kEffectBytes) continue;
        const std::uint8_t* r = d.raw.data();
        Effect e;
        physics(r, 140, e.m.mass, e.m.airFriction, e.m.elasticity);
        e.m.minSpeedXy = fixed(r + 156); e.m.maxSpeedXy = fixed(r + 160);
        e.m.minSpeedYz = fixed(r + 164); e.m.maxSpeedYz = fixed(r + 168);
        e.m.minScale = fixed(r + 172); e.m.maxScale = fixed(r + 176);
        e.m.flags = le32(r + 180);
        e.m.minHp = le16(r + 186); e.m.maxHp = le16(r + 188);
        e.next = le16(r + 192);
        for (int k = 0; k < 8; ++k)
            if (const std::uint16_t g = le16(r + 202 + 2 * k)) e.generate.push_back(g);
        // Generation data, twelve words from 218: 0 outer and 8 inner origin range (x 23), 1 lower and 2 upper
        // height (x 16, signed), 9 randomness (0x4388A8..0x438921).
        e.originRange = float(le16(r + 218)) * 23.0f / 4096.0f;
        e.innerRange = float(le16(r + 218 + 16)) * 23.0f / 4096.0f;
        e.lowest = float(static_cast<std::int16_t>(le16(r + 218 + 2))) * 16.0f / 4096.0f;
        e.highest = float(static_cast<std::int16_t>(le16(r + 218 + 4))) * 16.0f / 4096.0f;
        e.randomness = le16(r + 218 + 18);
        e.lightZ = fixed(r + 116 + 8);  // Light: offset x, y, z, radius, flags, rgb
        e.lightRadius = fixed(r + 116 + 12);
        // A channel is nine bits: light flags 0x800 / 0x1000 / 0x2000 add 256 to red / green / blue (the format as
        // OpenKeeper's Light.java documents it) - the Fireball's (44, 150, 20) with 0x800 is (300, 150, 20), orange,
        // not green. NATIVE POLICY: the hue at full brightness; how bright is our intensity's job (lights()).
        {
            const std::uint32_t lightFlags = le32(r + 116 + 16);
            float v[3], top = 255.0f;
            for (int k = 0; k < 3; ++k) top = std::max(top, v[k] = float(r[116 + 20 + k]) + ((lightFlags >> (11 + k)) & 1u ? 256.0f : 0.0f));
            for (int k = 0; k < 3; ++k) e.lightRgb[k] = v[k] / top;
        }
        e.perTurn = r[243];
        // Its own sprite (the same ArtResource layout at 32 as an element's).
        const std::uint8_t type = r[kArt + 80];
        const std::string art(reinterpret_cast<const char*>(r + kArt), strnlen(reinterpret_cast<const char*>(r + kArt), 64));
        if ((type == kArtAlpha || type == kArtAdditive) && !art.empty()) {
            Element own;
            own.art = art;
            own.additive = type == kArtAdditive;
            const std::uint32_t artFlags = le32(r + kArt + 64);
            own.width = fixed(r + kArt + 68);
            own.height = fixed(r + kArt + 72);
            own.frameCount = le32(r + kArt + 76);
            own.animated = (artFlags & kArtAnimatingTexture) != 0;
            own.randomStart = (artFlags & kArtRandomStart) != 0;
            own.ownerTint = (artFlags & 0x2u) != 0;
            own.standing = (artFlags & 0x40u) != 0;
            own.m.minScale = e.m.minScale;
            own.m.maxScale = e.m.maxScale;
            own.m.flags = e.m.flags & (kShrink | kExpand);
            own.pulse = (e.m.flags & 0x20u) != 0;
            ownArt_[d.id] = std::move(own);
        }
        effects_[d.id] = std::move(e);
        if (const auto it = ownArt_.find(d.id); it != ownArt_.end()) effects_[d.id].art = &it->second;
    }
}

void Effects::emitMeshes(CreatureModels& models, std::vector<std::uint8_t>& out, std::uint32_t& commands) const {
    for (const Particle& p : particles_) {
        if (!p.e->mesh) continue;
        const float t = std::clamp(p.age / p.life, 0.0f, 1.0f);
        float scale = p.scale0 + (p.scale1 - p.scale0) * t;
        // Modern look: a mesh element shrinks away over its last quarter
        // instead of popping out (models carry no per-draw alpha here).
        if (modern_ && t > 0.75f) scale *= (1.0f - t) / 0.25f;
        if (scale <= 0.01f) continue;
        models.emitMesh(p.e->art, p.x, p.y, -1.0f - p.z, p.yaw, out, commands, scale);
    }
}

void Effects::ambient(const dk2::game::World& world, double seconds, const std::function<bool(std::int32_t)>& seen) {
    // A pass every 1.5 s; each source fires on its own share of passes.
    ambientClock_ = seconds;
    if (ambientClock_ - lastAmbient_ < 1.5) return;
    lastAmbient_ = ambientClock_;
    const auto tileOf = [&](const dk2::game::Fixed3& p) { return (p.y / dk2::game::kTile) * world.width + p.x / dk2::game::kTile; };
    const auto at = [](const dk2::game::Fixed3& p, float up) {
        return std::array<float, 3>{p.x / float(dk2::game::kTile), p.y / float(dk2::game::kTile), up};
    };
    for (const dk2::game::Object& o : world.objects) {
        const auto it = objectIdle_.find(o.definition);
        if (it == objectIdle_.end() || (seen && !seen(tileOf(o.position))) || uniform(0, 1) > 0.5f) continue;
        const auto p = at(o.position, 0.1f);
        spawn(it->second, p[0], p[1], p[2], 0);
    }
    for (const dk2::game::Trap& t : world.traps) {
        const auto it = trapIdle_.find(std::uint16_t(t.definition));
        if (it == trapIdle_.end() || t.blueprint || t.hidden || (seen && !seen(t.y * world.width + t.x))) continue;
        spawn(it->second, t.x + 0.5f, t.y + 0.5f, 0.1f, 0);
    }
    for (const dk2::game::Creature& c : world.creatures) {
        if (snore_ == 0 || c.job.kind != dk2::game::JobKind::Sleep || c.life.lairTile != tileOf(c.position) ||
            (seen && !seen(tileOf(c.position))) || uniform(0, 1) > 0.6f)
            continue;
        const auto p = at(c.position, 0.6f);
        spawn(snore_, p[0], p[1], p[2], 0);
    }
}

std::vector<dk2::render::PointLight> Effects::lights() const {
    std::vector<dk2::render::PointLight> out;
    for (auto it = emitters_.rbegin(); it != emitters_.rend() && out.size() < 16; ++it) {
        const Effect& e = *it->e;
        if (e.lightRadius <= 0 || e.lightRgb[0] + e.lightRgb[1] + e.lightRgb[2] <= 0) continue;
        dk2::render::PointLight l;
        l.x = it->x;
        l.y = it->y;
        l.z = -1.0f - it->z - e.lightZ;  // the render's floor is -1, up negative
        // Plain R, G, B as stored: the original reads light bytes channel by
        // channel with no swap or palette and weights them by 1/512
        // (terrain lights, 0x59e30c..0x59e338, fmul [0x6706e0]); the 1/512
        // is our intensity's job.
        l.r = e.lightRgb[0]; l.g = e.lightRgb[1]; l.b = e.lightRgb[2];
        l.radius = std::min(e.lightRadius, 3.9f);
        l.intensity = 0.9f * (1.0f - std::clamp(it->life > 0 ? it->age / it->life : 1.0f, 0.0f, 1.0f));  // NATIVE POLICY
        l.steady = 0.9f;  // chosen by its light at its start: fading, it stays with the same draws
        out.push_back(l);
    }
    // A bolt's flash, at its struck end: blue-white, bright while it lasts. NATIVE POLICY (Effects.h).
    const auto flash = [&](const Bolt& b, float life) {
        if (out.size() >= 20) return;
        dk2::render::PointLight l;
        l.x = b.b[0]; l.y = b.b[1]; l.z = -1.0f - b.b[2] - 1.2f;  // over the struck end: the floor about it faces it
        l.r = 0.6f; l.g = 0.85f; l.b = 1.0f;
        l.radius = 3.9f;
        l.intensity = 5.0f * std::clamp(b.left / life, 0.0f, 1.0f);
        l.steady = 5.0f;
        out.push_back(l);
    };
    for (const Bolt& b : bolts_) flash(b, kBoltSeconds);
    for (const auto& b : shotBolts_) flash(b.second, 0.15f);
    return out;
}

void Effects::take(dk2::game::World& world) {
    std::vector<dk2::game::World::VisualEffect>& effects = world.effects;
    const float tile = float(dk2::game::kTile);
    for (const auto& v : effects) {
        const float x = v.at.x / tile, y = v.at.y / tile, z = v.at.z / tile;
        spawn(v.effect, x, y, z, 0, v.owner);
        if (boltEffects_.count(v.effect) == 0 || bolts_.size() >= 16) continue;
        // A lightning's strike; its shot acted at once and is not in the world (Shots.cpp launchShot, Spells.cpp), so
        // whose it was is read back. The keeper's, cast since the last look: one line from above. Else a creature's:
        // the one struck here names who struck it - three lines from that one, if it stands off (a blow is no bolt).
        const dk2::game::Player* keeper = world.player(v.owner);
        bool keepers = false;
        if (keeper != nullptr)
            if (const auto cast = keeper->spells.find(dk2::game::spell::kThunderbolt); cast != keeper->spells.end())
                keepers = cast->second.lastCast != 0 && cast->second.lastCast + 1 >= lastTake_;
        Bolt bolt{{x, y, kBoltSky}, {x, y, z}, kBoltSeconds, 1};
        if (!keepers) {
            const dk2::game::Creature* by = nullptr;
            for (const dk2::game::Creature& c : world.creatures)
                if (c.fight.struckAt + 1 >= lastTake_ && c.fight.struckBy != 0 && std::hypot(c.position.x / tile - x, c.position.y / tile - y) < 0.3f)
                    for (const dk2::game::Creature& o : world.creatures)
                        if (o.id == c.fight.struckBy) by = &o;
            if (by == nullptr || std::hypot(by->position.x / tile - x, by->position.y / tile - y) < 1.5f) continue;
            bolt = {{by->position.x / tile, by->position.y / tile, by->position.z / tile + 0.6f}, {x, y, z}, kBoltSeconds * 0.5f, 3};
        }
        bolts_.push_back(bolt);
    }
    lastTake_ = world.tick;
    effects.clear();
}

void Effects::spawn(std::uint16_t id, float x, float y, float z, int depth, dk2::game::PlayerId owner) {
    const auto it = effects_.find(id);
    if (it == effects_.end() || depth > 4 || emitters_.size() >= kMaxEmitters) return;
    const Effect& e = it->second;
    const float life = uniform(e.m.minHp, std::max(e.m.minHp, e.m.maxHp)) / kTicks;
    Emitter m{&e, x, y, z, life, 0.0f};
    m.owner = owner;
    if (e.m.maxSpeedXy != 0 || e.m.minSpeedXy != 0 || e.m.maxSpeedYz != 0 || e.m.minSpeedYz != 0) {  // it flies (NATIVE POLICY: where to)
        const float angle = uniform(0, 6.2831853f), speed = kSpeed * uniform(e.m.minSpeedXy, std::max(e.m.minSpeedXy, e.m.maxSpeedXy));
        m.vx = std::cos(angle) * speed;
        m.vy = std::sin(angle) * speed;
        m.vz = kSpeed * uniform(e.m.minSpeedYz, std::max(e.m.minSpeedYz, e.m.maxSpeedYz));
    }
    emitters_.push_back(m);
    // Its own sprite stands where it was set off for its life (CEffect init 0x4347E0).
    if (e.art != nullptr && particles_.size() < kMaxParticles && resolve(const_cast<Element&>(*e.art)) && life > 0) {
        const Element& a = *e.art;
        Particle p{&a, x, y, z, 0, 0, 0, life, 0.0f, a.m.minScale, a.m.maxScale,
                   a.randomStart ? std::uint32_t(uniform(0, float(a.frames.size()))) : 0u, 0.0f, 0.0f, owner};
        if (a.m.flags & kShrink) std::swap(p.scale0, p.scale1);  // max to min over its life (0x4347E0); grow: min to max
        else if (!(a.m.flags & kExpand) && !a.pulse) p.scale0 = p.scale1 = uniform(a.m.minScale, std::max(a.m.minScale, a.m.maxScale));
        particles_.push_back(p);
    }
}

bool Effects::resolve(Element& e) {
    if (!e.resolved && !e.mesh) {
        e.resolved = true;
        for (std::uint32_t k = 0; k < std::max<std::uint32_t>(e.frameCount, 1) && k < 64; ++k)
            if (const std::uint32_t tex = models_->textureId(e.frameCount > 0 ? e.art + std::to_string(k) : e.art)) e.frames.push_back(tex);
    }
    return e.mesh || !e.frames.empty();
}

// One tick of an effect (0x4386F0): once in randomness + 1, elementsPerTurn times one of its ids or each of them,
// each from its own place round the effect.
void Effects::generate(std::size_t index) {
    const Effect& e = *emitters_[index].e;  // (spawn grows emitters_: nothing of it is held by reference)
    if (!(e.m.flags & (kGenerateElements | kGenerateEffects)) || e.generate.empty()) return;
    if (e.randomness != 0 && std::uniform_int_distribution<int>(0, e.randomness)(rng_) != 0) return;
    const auto one = [&](std::uint16_t id) {
        const Emitter m = emitters_[index];
        const float a = uniform(0, 6.2831853f), r = uniform(std::min(e.innerRange, e.originRange), std::max(e.innerRange, e.originRange));
        const float x = m.x + std::cos(a) * r, y = m.y + std::sin(a) * r, z = m.z + uniform(std::min(e.lowest, e.highest), std::max(e.lowest, e.highest));
        if (e.m.flags & kGenerateEffects) spawn(id, x, y, z, 1, m.owner);
        else particle(id, x, y, z, m.owner);
    };
    for (std::uint8_t k = 0; k < e.perTurn; ++k) {
        if (e.m.flags & kPickOne) one(e.generate[std::uniform_int_distribution<std::size_t>(0, e.generate.size() - 1)(rng_)]);
        else for (const std::uint16_t id : e.generate) one(id);
    }
}

void Effects::particle(std::uint16_t id, float x, float y, float z, dk2::game::PlayerId owner) {
    const auto it = elements_.find(id);
    if (it == elements_.end() || particles_.size() >= kMaxParticles) return;
    Element& e = it->second;
    if (!resolve(e)) return;
    // A random bearing; along it and up, a speed between its two (0x435F20: min + random(max - min + 1)).
    const float angle = uniform(0, 6.2831853f), speed = kSpeed * uniform(e.m.minSpeedXy, std::max(e.m.minSpeedXy, e.m.maxSpeedXy));
    const float up = kSpeed * uniform(e.m.minSpeedYz, std::max(e.m.minSpeedYz, e.m.maxSpeedYz));
    Particle p{&e, x, y, z, std::cos(angle) * speed, std::sin(angle) * speed, up,
               std::max(uniform(e.m.minHp, std::max(e.m.minHp, e.m.maxHp)) / kTicks, 0.05f), 0.0f, 0.0f, 0.0f,
               e.randomStart && !e.frames.empty() ? std::uint32_t(uniform(0, float(e.frames.size()))) : 0u,
               uniform(0, 6.2831853f), e.mesh ? uniform(-4.0f, 4.0f) : 0.0f, owner};
    // A random start in [min, max]; shrinking or growing, it ends at start x ratio (0x435F20).
    p.scale0 = p.scale1 = uniform(e.m.minScale, std::max(e.m.minScale, e.m.maxScale));
    if (e.m.flags & (kShrink | kExpand)) p.scale1 = p.scale0 * e.m.scaleRatio;
    particles_.push_back(p);
}

void Effects::step(double seconds) {
    const float dt = float(std::clamp(seconds, 0.0, 0.1));
    if (boltTexture_ == 0 && (!bolts_.empty() || !shotBolts_.empty())) {  // a soft white dot, made once
        constexpr int kSize = 32;
        std::vector<std::uint8_t> bgra(std::size_t(kSize) * kSize * 4, 255);
        for (int y = 0; y < kSize; ++y)
            for (int x = 0; x < kSize; ++x) {
                const float dx = (float(x) + 0.5f) / float(kSize) * 2.0f - 1.0f, dy = (float(y) + 0.5f) / float(kSize) * 2.0f - 1.0f;
                const float r2 = std::min(dx * dx + dy * dy, 1.0f);
                const float v = 0.6f * std::exp(-r2 * 10.0f) + 0.4f * (1.0f - r2) * (1.0f - r2) * (1.0f - r2);
                for (int k = 0; k < 3; ++k) bgra[(std::size_t(y) * kSize + x) * 4 + k] = std::uint8_t(std::clamp(v, 0.0f, 1.0f) * 255.0f + 0.5f);
            }
        boltTexture_ = models_->addTexture("native_bolt", kSize, kSize, bgra);
    }
    for (Bolt& b : bolts_) b.left -= dt;
    bolts_.erase(std::remove_if(bolts_.begin(), bolts_.end(), [](const Bolt& b) { return b.left <= 0; }), bolts_.end());
    for (auto it = shotBolts_.begin(); it != shotBolts_.end();) it = (it->second.left -= dt) <= 0 ? shotBolts_.erase(it) : std::next(it);
    for (std::size_t i = 0; i < emitters_.size(); ++i) {  // a tick a twentieth of a second while it lives (generate may grow the list)
        while (float(emitters_[i].ticks) / kTicks <= emitters_[i].age && float(emitters_[i].ticks) / kTicks < emitters_[i].life) {
            ++emitters_[i].ticks;
            generate(i);
        }
        Emitter& m = emitters_[i];
        if (m.vx != 0 || m.vy != 0 || m.vz != 0) {  // as its elements fly (below)
            m.vz -= m.e->m.mass * kGravity * dt;
            const float keep = std::pow(std::max(0.0f, 1.0f - 16.0f * m.e->m.airFriction), dt * kTicks);
            m.vx *= keep; m.vy *= keep; m.vz *= keep;
            m.x += m.vx * dt; m.y += m.vy * dt; m.z += m.vz * dt;
            if (m.z < 0) { m.z = 0; m.vx = m.vy = m.vz = 0; }
        }
        m.age += dt;
    }
    std::vector<Emitter> ended;
    emitters_.erase(std::remove_if(emitters_.begin(), emitters_.end(), [&](const Emitter& m) {
                        if (m.age < m.life) return false;
                        ended.push_back(m);
                        return true;
                    }),
                    emitters_.end());
    for (const Emitter& m : ended)
        if (m.e->next != 0) spawn(m.e->next, m.x, m.y, m.z, 1, m.owner);
    std::vector<Particle> born;
    for (Particle& p : particles_) {
        const Element& e = *p.e;
        p.vz -= e.m.mass * kGravity * dt;
        const float keep = std::pow(std::max(0.0f, 1.0f - 16.0f * e.m.airFriction), dt * kTicks);
        p.vx *= keep; p.vy *= keep; p.vz *= keep;
        p.x += p.vx * dt; p.y += p.vy * dt; p.z += p.vz * dt;
        p.yaw += p.spin * dt;
        if (p.z < 0) {  // the floor
            if (e.m.flags & kDieWhenHitSolid) p.age = p.life;
            p.z = 0;
            if (e.m.flags & kStick) p.vx = p.vy = p.vz = 0;
            else { p.vz = -p.vz * e.m.elasticity; p.vx *= e.m.elasticity; p.vy *= e.m.elasticity; }
        }
        p.age += dt;
        if (p.age >= p.life && e.death != 0 && elements_.count(e.death) && &elements_.at(e.death) != &e) born.push_back(p);
    }
    particles_.erase(std::remove_if(particles_.begin(), particles_.end(), [](const Particle& p) { return p.age >= p.life; }),
                     particles_.end());
    for (const Particle& p : born)
        for (const auto& [id, el] : elements_)
            if (&el == p.e) particle(el.death, p.x, p.y, p.z);
}

void Effects::shots(const dk2::game::World& world, const std::vector<float>& at, const std::function<bool(const dk2::game::Fixed3&)>& seen) {
    shotViews_.clear();
    for (std::size_t i = 0; i < world.shots.size() && 3 * i + 2 < at.size(); ++i) {
        const dk2::game::World::Shot& sh = world.shots[i];
        if (const auto lines = boltShots_.find(sh.shot); lines != boltShots_.end() && !(seen && !seen(sh.at))) {
            // From its caster's middle to the one it is for (or where it is); with neither, down from a tile over it.
            const auto middle = [&](dk2::game::EntityId id, float* p) {
                for (const dk2::game::Creature& c : world.creatures)
                    if (c.id == id && id != 0) {
                        p[0] = c.position.x / float(dk2::game::kTile); p[1] = c.position.y / float(dk2::game::kTile);
                        p[2] = c.position.z / float(dk2::game::kTile) + 0.5f;
                        return true;
                    }
                return false;
            };
            Bolt b{{at[3 * i], at[3 * i + 1], at[3 * i + 2] + 1.0f}, {at[3 * i], at[3 * i + 1], at[3 * i + 2]}, 0.15f, lines->second};
            middle(sh.caster, b.a);
            middle(sh.target, b.b);
            if (std::hypot(b.a[0] - b.b[0], b.a[1] - b.b[1], b.a[2] - b.b[2]) < 0.1f) b.a[2] += 1.0f;
            shotBolts_[sh.caster != 0 ? std::uint64_t(sh.caster) << 8 | sh.shot : std::uint64_t(sh.at.x / 64) << 40 | std::uint64_t(sh.at.y / 64) << 16 | 0x8000u | sh.shot] = b;
        }
        const auto it = shotArt_.find(sh.shot);
        if (it == shotArt_.end() || (seen && !seen(sh.at)) || !resolve(it->second)) continue;
        const Element& a = it->second;
        const std::size_t frame = a.animated ? std::size_t(ambientClock_ * kTicks) % a.frames.size() : 0;
        shotViews_.push_back({at[3 * i], at[3 * i + 1], at[3 * i + 2], a.width * 0.5f, a.height * 0.5f, 1.0f, {1, 1, 1}, a.frames[frame], a.additive});
    }
}

std::vector<Effects::View> Effects::view() const {
    std::vector<View> out = shotViews_;
    out.reserve(particles_.size() + shotViews_.size() + extra_.size());
    out.insert(out.end(), extra_.begin(), extra_.end());
    {  // the bolts: made again a twentieth of a second, as the original's every frame
        std::uint32_t n = std::uint32_t(ambientClock_ * kTicks) * 2654435761u;
        for (const Bolt& b : bolts_) boltViews(b, n += 977u, out);
        for (const auto& b : shotBolts_) boltViews(b.second, n += 977u, out);
    }
    for (const Particle& p : particles_) {
        const Element& e = *p.e;
        if (e.mesh) continue;  // emitMeshes
        const float t = std::clamp(p.age / p.life, 0.0f, 1.0f);
        const std::size_t frame = e.animated ? (p.frame0 + std::size_t(t * float(e.frames.size()))) % e.frames.size()
                                             : p.frame0 % e.frames.size();
        const float scale = e.pulse ? (t < 0.5f ? p.scale0 + (p.scale1 - p.scale0) * t * 2 : p.scale1 * (1.0f - t) * 2)
                                    : p.scale0 + (p.scale1 - p.scale0) * t;
        float alpha = 1.0f, rgb[3] = {e.rgb[0], e.rgb[1], e.rgb[2]};
        if (e.ownerTint && ownerColor) {
            const std::uint32_t c = ownerColor(p.owner);
            rgb[0] *= float((c >> 16) & 0xFF) / 255.0f; rgb[1] *= float((c >> 8) & 0xFF) / 255.0f; rgb[2] *= float(c & 0xFF) / 255.0f;
        }
        float top = float(e.top);
        if (e.keeperColour && ownerColor) {  // an element in its keeper's colour (0x436333)
            const std::uint32_t c = ownerColor(p.owner);
            const float keeper[3] = {float(std::max<std::uint32_t>((c >> 16) & 0xFF, 0x30)), float(std::max<std::uint32_t>((c >> 8) & 0xFF, 0x30)),
                                     float(std::max<std::uint32_t>(c & 0xFF, 0x30))};
            top = std::max({keeper[0], keeper[1], keeper[2]});
            for (int k = 0; k < 3; ++k) rgb[k] = e.additive ? keeper[k] / 255.0f : keeper[k] / top;
        }
        if ((e.m.flags & kFade) && e.additive) {
            // To black over its last `top` ticks, a channel's value a tick (0x436430); and, a fade under 100,
            // clear over the last (100 - fade) hundredths of its life.
            const float ticks = p.life * kTicks, left = (p.life - p.age) * kTicks;
            if (top > 0 && left < std::min(top, ticks)) for (float& c : rgb) c *= std::max(left, 0.0f) / std::min(top, ticks);
            const float from = ticks * (1.0f - float(e.fade) / 100.0f);
            if (from >= 1.0f && left < from) alpha = std::max(left, 0.0f) / from;
        } else if (e.m.flags & kFade) {
            alpha = 1.0f - t * float(e.fade) / 100.0f;  // a blended sprite: as before (Effects.h)
        }
        const float halfHeight = scale * e.height * 0.5f;
        out.push_back({p.x, p.y, e.standing ? p.z + halfHeight : p.z, scale * e.width * 0.5f, halfHeight, std::clamp(alpha, 0.0f, 1.0f),
                       {rgb[0], rgb[1], rgb[2]}, e.frames[frame], e.additive, e.standing});
    }
    return out;
}

void Effects::boltViews(const Bolt& bolt, std::uint32_t seed, std::vector<View>& out) const {
    if (boltTexture_ == 0) return;
    std::minstd_rand rng(seed | 1u);
    const auto jitter = [&](float amount) { return (float(rng() % 32768u) / 16384.0f - 1.0f) * amount; };
    struct P { float x, y, z; };
    const float fade = std::clamp(bolt.left / 0.12f, 0.0f, 1.0f);
    // A line: the middle of each half moved by up to 0.094 of its length an axis (0x59F940), down to short pieces;
    // then soft dots along it, overlapping. A side branch now and then, shorter and thinner.
    const std::function<void(P, P, int, float)> line = [&](P a, P b, int depth, float size) {
        const float length = std::hypot(b.x - a.x, b.y - a.y, b.z - a.z);
        if (depth < 6 && length > 0.12f) {
            const P m{(a.x + b.x) * 0.5f + jitter(0.094f * length), (a.y + b.y) * 0.5f + jitter(0.094f * length), (a.z + b.z) * 0.5f + jitter(0.094f * length)};
            line(a, m, depth + 1, size);
            line(m, b, depth + 1, size);
            if (depth >= 1 && depth <= 3 && size > 0.03f && rng() % 4u == 0)
                line(m, {m.x + jitter(0.45f * length), m.y + jitter(0.45f * length), m.z + jitter(0.3f * length) - 0.2f * length}, depth + 2, size * 0.6f);
            return;
        }
        const int steps = std::max(1, int(length / (size * 0.6f)));
        for (int k = 0; k < steps && out.size() < 6000; ++k) {
            const float t = float(k) / float(steps);
            const P p{a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t, a.z + (b.z - a.z) * t};
            out.push_back({p.x, p.y, p.z, size, size, fade, {0.85f, 0.95f, 1.0f}, boltTexture_, true, true});  // the line
            if (k % 3 == 0) out.push_back({p.x, p.y, p.z, size * 3.5f, size * 3.5f, fade * 0.22f, {0.45f, 0.7f, 1.0f}, boltTexture_, true, true});  // its glow
        }
    };
    for (int k = 0; k < bolt.strands; ++k) line({bolt.a[0], bolt.a[1], bolt.a[2]}, {bolt.b[0], bolt.b[1], bolt.b[2]}, 0, 0.035f);
}

// The particles as camera-facing quads. Classic: one draw per texture and
// blend, as the original's sprites. Modern ([effects] modern): the host
// rounds and floor-softens each sprite (SOFT_PARTICLE) and draws them after
// the opaque scene (DEPTH_SORT); blended sprites go back to front, runs of
// one texture sharing a draw.
void Effects::emit(const DK2MCameraSetCommand& camera, std::vector<std::uint8_t>& out, std::uint32_t& commands) const {
    if (particles_.empty() && shotViews_.empty() && extra_.empty()) return;
    const float* m = camera.view_proj;  // screen right and up in world space
    float right[3] = {m[0], m[4], m[8]}, up[3] = {m[1], m[5], m[9]};
    float away[3] = {m[3], m[7], m[11]};  // view depth (clip w) grows away from the camera
    for (float* v : {right, up, away}) {
        const float n = std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
        if (n > 0) for (int k = 0; k < 3; ++k) v[k] /= n;
    }
    // Modern look, soft against geometry without reading scene depth (the
    // depth attachment is MSAA and in the same pass): each sprite comes
    // towards the camera by its own radius, so a wall or model it overlaps no
    // longer cuts it along a hard line; its round edge does the rest.
    const auto pull = [&](const View& p) { return modern_ ? std::max(p.halfWidth, p.halfHeight) : 0.0f; };
    struct Run { std::uint32_t texture; bool additive; std::vector<DK2MMeshVertex> vertices; bool standing = false; };
    std::vector<Run> runs;
    const auto quad = [&](const View& p, std::vector<DK2MMeshVertex>& v) {
        const auto channel = [&](float c) { return std::uint32_t(std::clamp(c * (p.additive ? p.alpha : 1.0f), 0.0f, 1.0f) * 255.0f); };
        const std::uint32_t color = std::uint32_t(p.alpha * 255.0f) << 24 | channel(p.rgb[0]) << 16 | channel(p.rgb[1]) << 8 |
                                    channel(p.rgb[2]);
        const float cz = -1.0f - p.z;  // the render's floor is z = -1, up is negative
        static constexpr float kCorner[4][4] = {{-1, -1, 0, 1}, {1, -1, 1, 1}, {1, 1, 1, 0}, {-1, 1, 0, 0}};
        for (const auto& k : kCorner) {
            DK2MMeshVertex q{};
            const float toward = pull(p);
            q.px = p.x + (right[0] * k[0] * p.halfWidth + up[0] * k[1] * p.halfHeight) - away[0] * toward;
            q.py = p.y + (right[1] * k[0] * p.halfWidth + up[1] * k[1] * p.halfHeight) - away[1] * toward;
            q.pz = cz + (right[2] * k[0] * p.halfWidth + up[2] * k[1] * p.halfHeight) - away[2] * toward;
            q.nz = -1.0f;
            q.u = k[2];
            q.v = k[3];
            q.base_color = color;
            v.push_back(q);
        }
    };
    std::vector<View> views = view();
    const auto depth = [&](const View& p) { return m[3] * p.x + m[7] * p.y + m[11] * (-1.0f - p.z) + m[15]; };  // view depth (clip w)
    // Additive sprites are order-free among themselves (and classic: all): a draw a texture. Standing sprites (a
    // room's flames) apart: no floor softening.
    const bool mixed = modern_ && std::any_of(views.begin(), views.end(), [](const View& p) { return !p.additive; });
    if (!mixed) {
        std::map<std::tuple<std::uint32_t, bool, bool>, std::vector<DK2MMeshVertex>> batches;
        for (const View& p : views) quad(p, batches[{p.texture, p.additive, p.standing}]);
        for (auto& [key, vertices] : batches) runs.push_back({std::get<0>(key), std::get<1>(key), std::move(vertices), std::get<2>(key)});
    } else {
        // With blended sprites about (smoke in a fire), order matters between the two kinds: an explosion's smoke
        // drawn whole over its fire is a grey lid on it. The original draws a sprite a draw, far to near; here the
        // sprites go in slabs of a quarter tile of depth, far first, a draw a texture and kind in each - the hosts
        // order sorted draws by their centres, and two slabs' centres cannot cross. NATIVE POLICY (the slab).
        constexpr float kSlab = 0.25f;
        std::map<std::tuple<int, std::uint32_t, bool, bool>, std::vector<DK2MMeshVertex>> slabs;  // nearest slab first
        for (const View& p : views) quad(p, slabs[{int(std::floor(depth(p) / kSlab)), p.texture, p.additive, p.standing}]);
        for (auto it = slabs.rbegin(); it != slabs.rend(); ++it)
            runs.push_back({std::get<1>(it->first), std::get<2>(it->first), std::move(it->second), std::get<3>(it->first)});
    }
    const auto put = [&out](const void* p, std::size_t n) {
        const auto* b = static_cast<const std::uint8_t*>(p);
        out.insert(out.end(), b, b + n);
    };
    for (const Run& run : runs) {
        constexpr std::size_t kQuadsPerDraw = 65536 / 4;
        for (std::size_t first = 0; first < run.vertices.size(); first += 4 * kQuadsPerDraw) {
            const std::size_t quads = std::min(kQuadsPerDraw, (run.vertices.size() - first) / 4);
            DK2MDrawMeshInlineCommand draw{};
            draw.header.type = DK2M_COMMAND_DRAW_MESH_INLINE;
            draw.texture_id = run.texture;
            draw.flags = (run.additive ? DK2M_DRAW_MESH_ADDITIVE : DK2M_DRAW_MESH_ALPHA_BLEND) | DK2M_DRAW_MESH_Z_ENABLE;
            if (modern_) draw.flags |= (run.standing ? 0u : std::uint32_t(DK2M_DRAW_MESH_SOFT_PARTICLE)) | DK2M_DRAW_MESH_DEPTH_SORT;
            draw.tint = 0xFFFFFFFFu;
            draw.vertex_count = static_cast<std::uint32_t>(quads * 4);
            draw.index_count = static_cast<std::uint32_t>(quads * 6);
            const std::size_t indexBytes = draw.index_count * 2u, pad = (4 - indexBytes % 4) % 4;
            draw.header.size = static_cast<std::uint32_t>(sizeof draw + draw.vertex_count * sizeof(DK2MMeshVertex) + indexBytes + pad);
            put(&draw, sizeof draw);
            put(run.vertices.data() + first, draw.vertex_count * sizeof(DK2MMeshVertex));
            for (std::size_t q = 0; q < quads; ++q)
                for (const std::uint16_t i : {0, 1, 2, 0, 2, 3}) {
                    const std::uint16_t index = static_cast<std::uint16_t>(q * 4 + i);
                    put(&index, sizeof index);
                }
            out.insert(out.end(), pad, 0);
            ++commands;
        }
    }
}

}  // namespace native_game
