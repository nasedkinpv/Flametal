#include "Effects.h"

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
constexpr float kBurstSeconds = 0.25f, kGravity = 2.5f, kTicks = 20.0f;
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
        const float top = std::max({float(r[174]), float(r[175]), float(r[176])});
        for (int k = 0; k < 3; ++k) e.rgb[k] = top > 0 ? float(r[174 + k]) / top : 1.0f;
        e.fade = r[179];
        // The art: a sprite, its frames named <name><n> in the texture cache.
        const std::uint8_t type = r[kArt + 80];
        e.mesh = type == kArtMesh || type == kArtAnimatingMesh;
        if (!e.mesh && type != kArtAlpha && type != kArtAdditive && type != 1) continue;
        e.additive = type == kArtAdditive;
        const std::uint32_t artFlags = le32(r + kArt + 64);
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
        e.originRange = float(le16(r + 218)) / 4096.0f;
        e.lightZ = fixed(r + 116 + 8);  // Light: offset x, y, z, radius, flags, rgb
        e.lightRadius = fixed(r + 116 + 12);
        for (int k = 0; k < 3; ++k) e.lightRgb[k] = float(r[116 + 20 + k]) / 255.0f;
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
    return out;
}

void Effects::take(std::vector<dk2::game::World::VisualEffect>& effects) {
    for (const auto& v : effects)
        spawn(v.effect, v.at.x / float(dk2::game::kTile), v.at.y / float(dk2::game::kTile), v.at.z / float(dk2::game::kTile), 0, v.owner);
    effects.clear();
}

void Effects::spawn(std::uint16_t id, float x, float y, float z, int depth, dk2::game::PlayerId owner) {
    const auto it = effects_.find(id);
    if (it == effects_.end() || depth > 4 || emitters_.size() >= kMaxEmitters) return;
    const Effect& e = it->second;
    if (e.m.flags & kGenerateEffects)
        for (const std::uint16_t g : e.generate) spawn(g, x, y, z, depth + 1, owner);
    const float life = uniform(e.m.minHp, std::max(e.m.minHp, e.m.maxHp)) / kTicks;
    emitters_.push_back({&e, x, y, z, life, 0.0f, 0.0f});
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

void Effects::particle(std::uint16_t id, float x, float y, float z) {
    const auto it = elements_.find(id);
    if (it == elements_.end() || particles_.size() >= kMaxParticles) return;
    Element& e = it->second;
    if (!resolve(e)) return;
    const float angle = uniform(0, 6.2831853f), speed = uniform(e.m.minSpeedXy, std::max(e.m.minSpeedXy, e.m.maxSpeedXy));
    const float up = uniform(0, uniform(e.m.minSpeedYz, std::max(e.m.minSpeedYz, e.m.maxSpeedYz)));
    Particle p{&e, x, y, z, std::cos(angle) * speed, std::sin(angle) * speed, up,
               std::max(uniform(e.m.minHp, std::max(e.m.minHp, e.m.maxHp)) / kTicks, 0.05f), 0.0f, 0.0f, 0.0f,
               e.randomStart && !e.frames.empty() ? std::uint32_t(uniform(0, float(e.frames.size()))) : 0u,
               uniform(0, 6.2831853f), e.mesh ? uniform(-4.0f, 4.0f) : 0.0f};
    // A random start in [min, max]; shrinking or growing, it ends at start x ratio (0x435F20).
    p.scale0 = p.scale1 = uniform(e.m.minScale, std::max(e.m.minScale, e.m.maxScale));
    if (e.m.flags & (kShrink | kExpand)) p.scale1 = p.scale0 * e.m.scaleRatio;
    particles_.push_back(p);
}

void Effects::step(double seconds) {
    const float dt = float(std::clamp(seconds, 0.0, 0.1));
    for (std::size_t i = 0; i < emitters_.size(); ++i) {  // bursts while it lives (spawn may grow the list)
        Emitter& m = emitters_[i];
        const Effect& e = *m.e;
        while (m.nextBurst <= m.age && (e.m.flags & kGenerateElements) && !e.generate.empty()) {
            for (std::uint8_t k = 0; k < e.perTurn; ++k) {
                const float a = uniform(0, 6.2831853f), r = uniform(0, e.originRange);
                particle(e.generate[k % e.generate.size()], m.x + std::cos(a) * r, m.y + std::sin(a) * r, m.z);
            }
            m.nextBurst += kBurstSeconds;
        }
        emitters_[i].age += dt;
    }
    std::vector<Emitter> ended;
    emitters_.erase(std::remove_if(emitters_.begin(), emitters_.end(), [&](const Emitter& m) {
                        if (m.age < m.life) return false;
                        ended.push_back(m);
                        return true;
                    }),
                    emitters_.end());
    for (const Emitter& m : ended)
        if (m.e->next != 0) spawn(m.e->next, m.x, m.y, m.z, 1);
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
    for (const Particle& p : particles_) {
        const Element& e = *p.e;
        if (e.mesh) continue;  // emitMeshes
        const float t = std::clamp(p.age / p.life, 0.0f, 1.0f);
        const std::size_t frame = e.animated ? (p.frame0 + std::size_t(t * float(e.frames.size()))) % e.frames.size()
                                             : p.frame0 % e.frames.size();
        const float scale = e.pulse ? (t < 0.5f ? p.scale0 + (p.scale1 - p.scale0) * t * 2 : p.scale1 * (1.0f - t) * 2)
                                    : p.scale0 + (p.scale1 - p.scale0) * t;
        const float alpha = (e.m.flags & kFade) ? 1.0f - t * float(e.fade) / 100.0f : 1.0f;
        float rgb[3] = {e.rgb[0], e.rgb[1], e.rgb[2]};
        if (e.ownerTint && ownerColor) {
            const std::uint32_t c = ownerColor(p.owner);
            rgb[0] *= float((c >> 16) & 0xFF) / 255.0f; rgb[1] *= float((c >> 8) & 0xFF) / 255.0f; rgb[2] *= float(c & 0xFF) / 255.0f;
        }
        const float halfHeight = scale * e.height * 0.5f;
        out.push_back({p.x, p.y, e.standing ? p.z + halfHeight : p.z, scale * e.width * 0.5f, halfHeight, std::clamp(alpha, 0.0f, 1.0f),
                       {rgb[0], rgb[1], rgb[2]}, e.frames[frame], e.additive, e.standing});
    }
    return out;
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
    // order-free: additive (and classic all); standing sprites (a room's flames) apart: no floor softening
    std::map<std::tuple<std::uint32_t, bool, bool>, std::vector<DK2MMeshVertex>> batches;
    std::vector<const View*> blended;
    for (const View& p : views) {
        if (modern_ && !p.additive) blended.push_back(&p);
        else quad(p, batches[{p.texture, p.additive, p.standing}]);
    }
    for (auto& [key, vertices] : batches) runs.push_back({std::get<0>(key), std::get<1>(key), std::move(vertices), std::get<2>(key)});
    if (!blended.empty()) {  // back to front by view depth (clip w)
        const auto depth = [&](const View* p) { return m[3] * p->x + m[7] * p->y + m[11] * (-1.0f - p->z) + m[15]; };
        std::sort(blended.begin(), blended.end(), [&](const View* a, const View* b) { return depth(a) > depth(b); });
        for (const View* p : blended) {
            if (runs.empty() || runs.back().additive || runs.back().texture != p->texture) runs.push_back({p->texture, false, {}});
            quad(*p, runs.back().vertices);
        }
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
