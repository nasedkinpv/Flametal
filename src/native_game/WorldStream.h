#pragma once
#include "BodyPick.h"
// dk2_game::World -> bridge commands for things that are not terrain.
// Terrain itself is drawn by the render layer's backdrop from the World's
// tiles. Until creature and object meshes are bound (next chunk), entities
// are owner-tinted boxes at their positions: honest placeholders, not art.
#include "CreatureModels.h"
#include "../native_frontend/NativeRenderConfig.h"
#include "dk2_game/RoomFurniture.h"
#include "dk2_game/Systems.h"
#include "dk2_game/World.h"
#include "dk2_render/FrameProtocol.h"
#include "dk2_render/NativeLighting.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <functional>
#include <unordered_map>
#include <cstring>
#include <vector>

namespace native_game {

inline constexpr std::uint32_t kMarkerTexture = 95000u;  // 2x2 white

// Player colours (ARGB) used for owner tints; 0 = neutral grey.
inline std::uint32_t ownerColor(dk2::game::PlayerId owner) {
    static const std::uint32_t colors[] = {0xFFA0A0A0u, 0xFFFFF0C0u, 0xFFA0A0A0u, 0xFFE03020u, 0xFF3060E0u,
                                           0xFF30C040u, 0xFFE0D030u, 0xFFC040C0u};
    return colors[owner < 8 ? owner : 0];
}

// Which ArtResource of an acting object's record shows its state (chickens:
// walk 0x20, peck "Chicken-Eat" 0x1c4, picked by a creature "Chicken-Scared" 0x218).
// Drawn with the "unique_" textures: a unique creature (its record's flag) or a mercenary (0x4879B5, 0x48E0F5).
inline bool uniqueLook(const dk2::data::Definition& d) {
    using namespace dk2::game::creature_flag;
    return d.raw.size() >= kFlagsAt + 4 && (dk2::data::le32(d.raw.data() + kFlagsAt) & kUnique) != 0;
}
inline bool uniqueLook(const dk2::data::Definition& d, const dk2::game::Creature& c) { return c.mercenary || uniqueLook(d); }

inline std::size_t objectArt(const dk2::game::Object& o) {
    if (o.state != dk2::game::Object::State::Peck) return CreatureModels::kObjectMesh;
    return o.reserved ? 0x218 : 0x1c4;
}

class WorldStream {
public:
    // Texture uploads may be prepended to the packet after build().
    std::size_t pickPrefix = 0;
    DK2MCameraSetCommand pickCamera{};
    // The camera to cull by (the last composed frame's): a creature with nothing of it near the view
    // is not built. Unset (all zero) on the first frame: everything is built.
    DK2MCameraSetCommand viewCamera{};
    std::vector<picking::BodySpan> pickBodies;
    // Rebuilds `out` with a marker texture upload and one box draw per entity.
    // Real creature models when available (else owner-tinted boxes).
    void setModels(CreatureModels* models, const dk2::data::GameDefinitions* defs) { models_ = models; defs_ = defs; }
    void setNeedAnimation(std::function<int(std::uint16_t)> slotOf) { needAnimation_ = std::move(slotOf); }
    // A mod's clip for a creature at a need (its rule's animationName): mesh and fps; none: empty mesh.
    // `centred`: drawn from its tile's centre (a need's `centre`: the centrepiece stands there and is
    // in the way, so the creature stops at the tile's edge; the clip is made about the centrepiece).
    // `key`: the need's clip name - a creature drawn by a skinned model plays its own animation of that name when
    // it has one (else `mesh`, a mod's KMF clip for its kind; neither: its rule's animation slot).
    struct Clip { std::string mesh; int fps = 20; bool centred = false; std::string key; };
    void setNeedClip(std::function<Clip(std::uint16_t creature, std::uint16_t rule)> clipOf) { needClip_ = std::move(clipOf); }
    // How a kind of creature is drawn (a mod's tint and scale_percent keys); unset: as its art is.
    // Its light: CreatureStats' light fields (the record's, or a mod's `light_*` keys).
    struct Look {
        std::uint32_t tint = 0xFFFFFFFFu;
        float scale = 1.0f;
        std::int32_t lightColor = 0, lightRadius = 0, lightHeight = 0, lightFlags = 0, lightStrengthPercent = 100;
    };
    void setLook(std::function<Look(std::uint16_t creature)> lookOf) { look_ = std::move(lookOf); }
    // How the light a creature carries is shown (config [glow], the `glow` mod; NATIVE PRESENTATION): by `glowOf`
    // (null for a creature: its light alone, as without the mod) the light rides a point of its body
    // (CreatureModels::bodyPoint), the body glows there (PointLight::glowEmissive), it flickers in its own way,
    // may cast shadows, and sprites() gives its halo and the sparks it sheds. Unset: none of it.
    using Glow = native_render_config::GlowCreature;
    void setGlow(std::function<const Glow*(std::uint16_t creature)> glowOf, float halo = 1.0f, float motes = 1.0f, bool shadows = true) {
        glowOf_ = std::move(glowOf);
        glowHalo_ = halo;
        glowMotes_ = motes;
        glowShadows_ = shadows;
    }
    // A glow's sprite: a soft round light added over the picture, facing the eye.
    struct GlowSprite { float x, y, z, radius, rgb[3], alpha; };  // z: tiles up from the floor
    const std::vector<GlowSprite>& sprites() const { return sprites_; }
    // How far down a creature is drawn where it stands (a room's wade_percent: waist-deep in a pool), tiles.
    void setWade(std::function<float(const dk2::game::Creature&)> wadeOf) { wade_ = std::move(wadeOf); }
    Look look(std::uint16_t creature) const { return look_ ? look_(creature) : Look{}; }
    void setRules(const dk2::game::TerrainRules* rules) { rules_ = rules; }
    // When set, every drawn creature and object adds its triangles here (shadow casters).
    void setCasters(std::vector<Silhouette>* casters) { casters_ = casters; }
    // Pictures (SessionHost::standIns): a creature's model stood at a place, facing a way, in a move, from
    // a moment of it - drawn with the world's creatures and lit as they are, no part of the world.
    struct StandIn { std::uint16_t definition = 0; float x = 0, y = 0, z = 0, heading = 0; AnimSlot slot = AnimSlot::Idle; double phase = 0;
                     float circle = 0; double period = 0;  // going round its place: the circle's radius (tiles) and the seconds of a round (0: it stands)
                     bool hold = false; };                  // still, at that moment of its move
    void setStandIns(std::vector<StandIn> standIns) { standIns_ = std::move(standIns); }
    // The host poses models itself: creatures and things go out as clips (CreatureModels::setInstanced) -
    // those that give no silhouette; with the game's own shadows on, every one is posed here.
    void setInstanced(bool on) { instanced_ = on; }
    // When set, things on tiles it rejects are not drawn (fog of war, FogOfWar.h).
    void setSeen(std::function<bool(std::int32_t tile)> seen) { seen_ = std::move(seen); }
    // The keeper watching: hidden (invisible) traps of others are not drawn.
    void setViewer(dk2::game::PlayerId viewer) { viewer_ = viewer; }
    // A creature not drawn: the one the keeper possesses (its eyes are the camera).
    // A tile's gold capacity (Treasury, Dungeon Heart ring), for the heaps.
    void setGoldCapacity(std::function<std::int32_t(std::int32_t)> cap) { goldCapacity_ = std::move(cap); }
    void setHiddenCreature(dk2::game::EntityId id) { hiddenCreature_ = id; }  // the possessed body (creature or chicken)

    // alpha: fraction of the next simulation tick elapsed (0 = last tick's state);
    // seconds: animation clock.
    // Whether a creature at x, y (tiles) may show: the box 1.5 tiles round it, from the floor to 2.5
    // above, not wholly outside one side of the view (the test of MapRenderer's tileInView).
    bool nearView(float x, float y) const {
        const float* m = viewCamera.view_proj;
        int outside[5] = {};
        for (int c = 0; c < 8; ++c) {
            const float v[3] = {x + ((c & 1) ? 1.5f : -1.5f), y + ((c & 2) ? 1.5f : -1.5f), (c & 4) ? -3.5f : -0.5f};
            float clip[4];
            for (int i = 0; i < 4; ++i) clip[i] = m[i] * v[0] + m[4 + i] * v[1] + m[8 + i] * v[2] + m[12 + i];
            outside[0] += clip[0] < -clip[3];
            outside[1] += clip[0] > clip[3];
            outside[2] += clip[1] < -clip[3];
            outside[3] += clip[1] > clip[3];
            outside[4] += clip[3] <= 0.0f;
        }
        for (const int o : outside)
            if (o == 8) return false;
        return true;
    }

    void build(const dk2::game::World& world, double alpha, double seconds, std::vector<std::uint8_t>& out,
               std::uint32_t& commands) {
        out.clear();
        pickBodies.clear();
        lights_.clear();
        sprites_.clear();
        glowJobs_.clear();
        if (trails_.size() > 2 * (world.creatures.size() + standIns_.size()) + 64) trails_.clear();
        culling = std::any_of(std::begin(viewCamera.view_proj), std::end(viewCamera.view_proj), [](float f) { return f != 0.0f; });
        pickPrefix = 0;
        commands = 0;
        const double worldSeconds = (double(world.tick) + alpha) / dk2::game::kTicksPerSecond;  // devices turn on the world's clock
        if (casters_) casters_->clear();
        struct Instanced {  // while this stream is built
            CreatureModels* models;
            ~Instanced() { if (models) models->setInstanced(false); }
        } instancedScope{models_};
        if (models_) models_->setInstanced(instanced_);
        DK2MTextureUpdateCommand up{};
        up.header.type = DK2M_COMMAND_TEXTURE_UPDATE;
        up.header.size = sizeof up + 16;
        up.texture_id = kMarkerTexture;
        up.width = 2; up.height = 2; up.row_pitch = 8; up.data_size = 16;
        put(out, up);
        out.insert(out.end(), 16, 0xFF);
        ++commands;
        const auto hidden = [&](std::int32_t x, std::int32_t y) {  // world units
            return seen_ && !seen_((y / dk2::game::kTile) * world.width + x / dk2::game::kTile);
        };
        prune(turns_, world.creatures.size());
        if (dazes_.size() > world.creatures.size() + 64) dazes_.clear();
        prune(objects_, world.objects.size());
        prune(bodies_, world.bodies.size());
        prune(shots_, world.shots.size());
        // The skinned models among them posed together on the engine's workers after the loop (CreatureModels
        // deferSkins): their pickable boxes taken then too.
        if (models_) models_->deferSkins(&out, casters_);
        const std::size_t firstBody = pickBodies.size();
        for (const dk2::game::Creature& c : world.creatures) {
            if (c.id == hiddenCreature_) continue;
            if (hidden(c.position.x, c.position.y)) continue;
            const auto begin = out.size();
            const dk2::game::Fixed3 p{
                static_cast<std::int32_t>(c.previous.x + (c.position.x - c.previous.x) * alpha),
                static_cast<std::int32_t>(c.previous.y + (c.position.y - c.previous.y) * alpha),
                static_cast<std::int32_t>(c.previous.z + (c.position.z - c.previous.z) * alpha)};
            const dk2::data::Definition* def = defs_ ? defs_->creatures().find(c.definition) : nullptr;
            float wx = p.x / float(dk2::game::kTile), wy = p.y / float(dk2::game::kTile);
            // Carried by a worker: held up in front of it.
            float wz = -1.0f - p.z / float(dk2::game::kTile) - (c.carriedBy != 0 ? 0.35f : 0.0f) + (wade_ && c.carriedBy == 0 ? wade_(c) : 0.0f);
            float heading = between(turns_, c.id, world.tick, {0, 0, 0, c.motion.heading}, alpha).heading, spin = c.captive.spin, roll = c.captive.roll, tilt = c.captive.tilt;
            if (Mount m; ownWheel(world, c, m)) { wx = m.x; wy = m.y; wz = -1.0f - m.z; heading = m.heading; spin = m.spin; roll = m.roll; tilt = m.tilt; }
            else if (onOwnBed(world, c, m)) { wx = m.x; wy = m.y; heading = m.heading; }
            const bool entering = entering_.id != 0 && c.id == entering_.id && models_ != nullptr && def != nullptr && models_->duration(*def, AnimSlot::Entrance) > 0;
            if (entering) { wx = entering_.x; wy = entering_.y; wz = -1.0f; heading = 1.5707963f; }
            const Look carried = look(c.definition);
            const Glow* const glow = carried.lightRadius > 0 && glowOf_ ? glowOf_(c.definition) : nullptr;
            if (glow == nullptr) carryLight(carried, c.owner, c.id, wx, wy, wz, seconds);  // lights reach past the view's edge
            if (culling && !nearView(wx, wy)) {  // off screen (its shadow too: a margin)
                if (glow) carryGlow(*glow, carried, c.owner, c.id, wx, wy, wz, heading, nullptr);
                continue;
            }
            // Each creature runs its clip from its own phase so a group does not move in lockstep.
            AnimSlot slot = animationFor(world, c, world.tick);
            if (traceId_ != 0 && (c.id == traceId_ || traceId_ == kTraceAll))  // DK2_TRACE_RENDER=<id> or all: a frame a line
                std::fprintf(stderr, "TRACE_RENDER id=%u t=%.5f tick=%llu alpha=%.4f x=%.5f y=%.5f heading=%.5f sim_heading=%.5f slot=%d\n",
                             unsigned(c.id), seconds, static_cast<unsigned long long>(world.tick), alpha, wx, wy, heading, c.motion.heading, int(slot));
            if (c.job.kind == dk2::game::JobKind::Need && needAnimation_ && c.motion.activity != dk2::game::Activity::Walking)
                slot = AnimSlot(needAnimation_(c.job.object));  // at the room of a mod's need: its rule's animation
            const bool down = slot == AnimSlot::Die;  // the fall plays once from when it went down
            const bool casting = slot == AnimSlot::Cast;  // ... and a cast once from when it was decided (held at its end)
            double dazedAt = 0;
            const bool dazed = slot == AnimSlot::Stunned && !c.frozen(world.tick) && def != nullptr && daze(world, c, *def, alpha, slot, dazedAt);
            const bool staged = (c.job.kind == dk2::game::JobKind::StompChicken && c.job.nextWork != 0) ||
                                (c.job.kind == dk2::game::JobKind::ReaperVictory && slot != AnimSlot::Move);
            double phase = down ? (double(world.tick - c.life.downSince) + alpha) / double(dk2::game::kTicksPerSecond)
                                : seconds + (c.id % 17) * 0.37;
            if (casting) {
                const std::uint64_t from = dk2::game::turnsToTicks(c.fight.lastCastTurn[std::size_t(c.fight.castSlot) % 3]);
                phase = (double(world.tick - std::min(world.tick, from)) + alpha) / double(dk2::game::kTicksPerSecond);
            }
            if ((slot == AnimSlot::Move || slot == AnimSlot::Run || slot == AnimSlot::Drunk) && !down && def != nullptr && models_ != nullptr)
                phase = stride(world, c, *def, slot, seconds);
            if (staged) {
                const double duration = slot == AnimSlot::ReaperGemIntro || slot == AnimSlot::ReaperGemPickUp ? 2.0 : 1.0;
                const auto remaining = c.job.nextWork - std::min(c.job.nextWork, world.tick);
                phase = std::max(0.0, duration - (double(remaining) - alpha) / double(dk2::game::kTicksPerSecond));
            }
            if (dazed) phase = dazedAt;
            if (entering) { slot = AnimSlot::Entrance; phase = entering_.seconds; }
            // With nothing to do it stands still between its idle animations (0x4776C0). NATIVE POLICY: the
            // still pose is idle 1's first frame (the original's standing animation, its slot 39, is not
            // identified); an idle animation runs from its start (Wander.cpp kFidgetSeconds).
            if (c.job.kind == dk2::game::JobKind::None && c.owner >= dk2::game::kFirstKeeper && !c.hero && (slot == AnimSlot::Idle || slot == AnimSlot::Idle2)) {
                const auto fidget = c.motion.fidget;
                const bool playing = (fidget == dk2::game::CreatureMotion::Idle1 || fidget == dk2::game::CreatureMotion::Idle2 ||
                                      fidget == dk2::game::CreatureMotion::Settle) && c.motion.idleUntil > world.tick;
                const double span = fidget == dk2::game::CreatureMotion::Settle ? 12.5 : 3.0;  // 50 turns of idle 1 replayed, or one idle
                phase = playing ? std::max(0.0, span - (double(c.motion.idleUntil - world.tick) - alpha) / double(dk2::game::kTicksPerSecond)) : 0.0;
            }
            Silhouette* caster = casters_ ? &casters_->emplace_back() : nullptr;
            if (caster) caster->floorZ = -1.0f;
            // In an electric chair switched on (every 6 s for 3 s, 0x499300): one of the global
            // Electrocute1-6 in its place.
            const std::uint64_t onChair = world.tick - std::min(world.tick, c.captive.since);
            if (c.captive.place == dk2::game::Creature::Captivity::Place::Torture && c.captive.device == 61 && onChair >= 6 * dk2::game::kTicksPerSecond &&
                onChair % (6 * dk2::game::kTicksPerSecond) < 3 * dk2::game::kTicksPerSecond && models_ != nullptr &&
                models_->emitAnimated("Electrocute" + std::to_string(1 + (c.id + onChair / (6 * dk2::game::kTicksPerSecond)) % 6), phase, wx, wy, wz,
                                      c.motion.heading, out, commands)) {
                if (glow) carryGlow(*glow, carried, c.owner, c.id, wx, wy, wz, heading, nullptr);
                if (out.size()>begin) pickBodies.push_back({c.id, begin, out.size(), {}, {}});  // its box after finishSkins
                continue;
            }
            const Look drawn = look(c.definition);
            if (c.job.kind == dk2::game::JobKind::Need && needClip_ && models_ != nullptr && c.motion.activity != dk2::game::Activity::Walking)
                if (const Clip clip = needClip_(c.definition, c.job.object); (!clip.mesh.empty() || !clip.key.empty()) && atCentrepiece(world, c, clip)) {
                    const double at = seconds + (c.id % 7) * 0.37;
                    const float cx = clip.centred ? std::floor(wx) + 0.5f : wx, cy = clip.centred ? std::floor(wy) + 0.5f : wy;
                    const float facing = clip.centred ? 0.0f : heading;
                    models_->setActor(std::uint64_t(c.id) + 1, worldSeconds);  // blended from its last move, as below
                    const bool own = def != nullptr && !clip.key.empty() &&
                                     models_->emitModelClip(*def, clip.key, at, cx, cy, wz, facing, drawn.tint, out, commands, caster, drawn.scale);
                    models_->setActor(0, worldSeconds);
                    if (own || (!clip.mesh.empty() && models_->emitClip(clip.mesh, clip.fps, at, cx, cy, wz, facing, drawn.tint, out, commands,
                                                                        caster, drawn.scale))) {
                        if (glow) carryGlow(*glow, carried, c.owner, c.id, cx, cy, wz, facing, own ? def : nullptr);  // (a mod's mesh clip: another mesh)
                        if (out.size() > begin) pickBodies.push_back({c.id, begin, out.size(), {}, {}});  // its box after finishSkins
                        continue;
                    }
                    // NATIVE POLICY: one at the centrepiece with no clip made about it (no model's clip of that
                    // name, no mesh for its kind) plays the need's animation beside it, not inside it: half a
                    // tile from the tile's centre (a stage is 0.44 across from its centre), facing it, on a side
                    // of its own (by its id). Only drawn so - the simulation keeps it on the tile.
                    if (clip.centred) {
                        const float side = float(c.id % 8) * 0.7853982f + 0.3926991f;
                        wx = cx + 0.5f * std::cos(side);
                        wy = cy + 0.5f * std::sin(side);
                        heading = side + 3.1415927f;
                    }
                }
            if (models_ != nullptr) models_->setActor(std::uint64_t(c.id) + 1, worldSeconds);  // carried from its last move into this one
            const bool modelled = models_ != nullptr && def != nullptr &&
                                  models_->emit(*def, slot, phase, wx, wy, wz, heading + float(worldSeconds) * spin, drawn.tint, out, commands,
                                                !down && !staged && !casting && !dazed && !entering, caster, float(worldSeconds) * roll, tilt, uniqueLook(*def, c), drawn.scale);
            if (!modelled) box(out, commands, p, c.hero ? 0.22f : 0.18f, c.hero ? 0.6f : 0.45f, ownerColor(c.owner));
            if (glow) carryGlow(*glow, carried, c.owner, c.id, wx, wy, wz, heading + float(worldSeconds) * spin, modelled ? def : nullptr);
            if (models_ != nullptr) models_->setActor(0, worldSeconds);
            if (out.size()>begin) pickBodies.push_back({c.id, begin, out.size(), {}, {}});  // its box after finishSkins
        }
        for (std::size_t n = 0; n < standIns_.size(); ++n) {  // pictures: drawn as a creature of the world is, with its light
            const StandIn& s = standIns_[n];
            const dk2::data::Definition* def = defs_ && models_ ? defs_->creatures().find(s.definition) : nullptr;
            if (def == nullptr) continue;
            const std::uint32_t id = 0x7F000000u + std::uint32_t(n);
            const float wz = -1.0f - s.z;
            const Look drawn = look(s.definition);
            float x = s.x, y = s.y, heading = s.heading;
            if (s.period > 0) {  // round its place, facing the way it goes
                const double turn = (seconds + s.phase) / s.period * 6.283185307179586;
                x += s.circle * float(std::cos(turn));
                y += s.circle * float(std::sin(turn));
                heading = float(turn) + (s.circle >= 0 ? 1.5707963f : -1.5707963f);
            }
            const Glow* const glow = drawn.lightRadius > 0 && glowOf_ ? glowOf_(s.definition) : nullptr;
            if (glow == nullptr) carryLight(drawn, viewer_, id, x, y, wz, seconds);
            Silhouette* caster = casters_ ? &casters_->emplace_back() : nullptr;
            if (caster) caster->floorZ = -1.0f;
            models_->setActor(std::uint64_t(id) + 1, worldSeconds);
            const bool modelled = models_->emit(*def, s.slot, s.hold ? s.phase : seconds + s.phase, x, y, wz, heading, drawn.tint, out, commands, true, caster, 0, 0, false, drawn.scale);
            models_->setActor(0, worldSeconds);
            if (glow) carryGlow(*glow, drawn, viewer_, id, x, y, wz, heading, modelled ? def : nullptr);
        }
        if (models_) models_->finishSkins();
        for (GlowJob& job : glowJobs_) {  // the glows, now that the skinned models' matrices are in the stream
            if (job.skin && models_ != nullptr && models_->skinPoint(out, job.point)) std::memcpy(job.at, job.point.xyz, sizeof job.at);
            else if (job.skin && std::getenv("DK2_GLOW_TRACE")) std::fprintf(stderr, "NATIVE_GLOW skin point lost id=%u at=%zu\n", job.id, job.point.skinAt);
            shine(job, seconds);
        }
        for (std::size_t b = firstBody; b < pickBodies.size(); ++b)
            pickBodies[b] = picking::bounds(pickBodies[b].id, out, pickBodies[b].begin, pickBodies[b].end);
        // Doors (across their corridor) and traps; blueprints are pale.
        constexpr std::uint32_t kBlueprintTint = 0x8080C0FFu;
        const auto solid = [&](int x, int y) { return !world.inside(x, y) || world.tile(x, y).terrain == 0 || rules_ == nullptr ||
                                                      (*rules_)[world.tile(x, y).terrain].solid; };
        for (const dk2::game::Door& d : world.doors) {
            if (seen_ && !seen_(d.y * world.width + d.x)) continue;
            if (d.hidden && d.owner != viewer_) continue;  // an unfound secret door (NATIVE: the gap shows, the original draws a wall)
            const dk2::data::Definition* def = defs_ ? defs_->bank(dk2::data::DefinitionKind::Doors).find(d.definition) : nullptr;
            // Its leaves span from wall to wall: walls west and east, along x (the mesh's own axis); else along y.
            const float heading = solid(d.x - 1, d.y) && solid(d.x + 1, d.y) ? 0.0f : 1.5707963f;
            // Its open animation from its opening, its close one from its shutting (shut from the start: that
            // one's end); doors without them (secret, barricades) have their mesh.
            const double since = (double(world.tick - std::min(world.tick, d.openChangedAt)) + alpha) / dk2::game::kTicksPerSecond;
            if (traceId_ != 0) trace("door", d.id, seconds, world, alpha, {d.x + 0.5f, d.y + 0.5f}, d.x + 0.5f, d.y + 0.5f, 0, since,
                                     double(world.tick - std::min(world.tick, d.openChangedAt)) / dk2::game::kTicksPerSecond);
            if (models_ && def) {
                models_->emitObject(*def, since, d.x + 0.5f, d.y + 0.5f, -1.0f, heading + CreatureModels::kFacing, out, commands,
                                    d.open ? CreatureModels::kActiveArt : CreatureModels::kCloseArt, nullptr,
                                    d.blueprint ? kBlueprintTint : 0xFFFFFFFFu, 0, 0, d.openChangedAt == 0 && !d.open ? 1.0f : -1.0f, true);
                // 0x4A60FF creates the door's key at its pose; 0x4A617C
                // deletes it on unlock. Derive that display object directly
                // from the existing lock, not a second pickable lever.
                if (d.locked && !d.blueprint)
                    if (const auto* key = defs_->objects().find(dk2::game::DoorRule::from(*def).keyObject))
                        models_->emitObject(*key, seconds, d.x + 0.5f, d.y + 0.5f, -1.0f,
                                            heading + CreatureModels::kFacing, out, commands);
            }
        }
        for (const dk2::game::Trap& t : world.traps) {
            if ((seen_ && !seen_(t.y * world.width + t.x)) || (t.hidden && t.owner != viewer_)) continue;
            const dk2::data::Definition* def = defs_ ? defs_->bank(dk2::data::DefinitionKind::Traps).find(t.definition) : nullptr;
            // Its firing animation once from its shot, else its mesh.
            const double since = (double(world.tick - std::min(world.tick, t.firedAt)) + alpha) / dk2::game::kTicksPerSecond;
            if (traceId_ != 0) trace("trap", t.id, seconds, world, alpha, {t.x + 0.5f, t.y + 0.5f}, t.x + 0.5f, t.y + 0.5f, t.heading, since,
                                     double(world.tick - std::min(world.tick, t.firedAt)) / dk2::game::kTicksPerSecond);
            const bool firing = models_ && def && t.firedAt != 0 && since < models_->duration(*def, CreatureModels::kActiveArt);
            if (models_ && def)
                models_->emitObject(*def, firing ? since : seconds, t.x + 0.5f, t.y + 0.5f, -1.0f, t.heading + CreatureModels::kFacing, out, commands,
                                    firing ? CreatureModels::kActiveArt : CreatureModels::kObjectMesh, nullptr,
                                    t.blueprint ? kBlueprintTint : 0xFFFFFFFFu, 0, 0, -1.0f, firing);
        }
        // Flying shots with a mesh (Shots.kwd ArtResource at 0x20: the Arrow),
        // turned along their flight; sprite ones (Fireball's FB0) are drawn by
        // Effects::shots, the rest show by their effects only.
        shotsAt_.clear();
        const std::vector<std::uint64_t> keys = shotKeys(world);
        for (std::size_t i = 0; i < world.shots.size(); ++i) {
            const dk2::game::World::Shot& sh = world.shots[i];
            const float heading = (sh.dx != 0 || sh.dy != 0) ? std::atan2(float(sh.dy), float(sh.dx)) : 0.0f;
            const float sx = sh.at.x / float(dk2::game::kTile), sy = sh.at.y / float(dk2::game::kTile);
            const Pose at = between(shots_, keys[i], world.tick, {sx, sy, sh.at.z / float(dk2::game::kTile), heading}, alpha, 4.0f);
            shotsAt_.insert(shotsAt_.end(), {at.x, at.y, at.z});
            if (traceId_ != 0) trace("shot", keys[i], seconds, world, alpha, at, sx, sy, heading);
            if (hidden(sh.at.x, sh.at.y) || models_ == nullptr || defs_ == nullptr) continue;
            const dk2::data::Definition* def = defs_->bank(dk2::data::DefinitionKind::Shots).find(sh.shot);
            if (def == nullptr) continue;
            models_->emitObject(*def, seconds, at.x, at.y, -1.0f - at.z, at.heading + CreatureModels::kFacing, out, commands);
        }
        // Bodies: the last frame of their creature's death.
        for (const dk2::game::Body& b : world.bodies) {
            if (hidden(b.position.x, b.position.y)) continue;
            const dk2::data::Definition* def = defs_ ? defs_->creatures().find(b.creature) : nullptr;
            if (models_ == nullptr || def == nullptr) continue;
            const float bx = b.position.x / float(dk2::game::kTile), by = b.position.y / float(dk2::game::kTile);
            const Pose at = between(bodies_, b.id, world.tick, {bx, by}, alpha);  // dragged by a worker
            if (traceId_ != 0) trace("body", b.id, seconds, world, alpha, at, bx, by, 0);
            Silhouette* caster = casters_ ? &casters_->emplace_back() : nullptr;
            models_->emit(*def, AnimSlot::Die, 1e6, at.x, at.y, -1.0f - (b.carriedBy != 0 ? 0.35f : 0.0f), 0.0f,
                          look(b.creature).tint, out, commands, false, caster, 0, 0, uniqueLook(*def), look(b.creature).scale);
        }
        for (const dk2::game::Object& o : world.objects) {
            if (o.id == hiddenCreature_ || hidden(o.position.x, o.position.y)) continue;  // a possessed chicken: its eyes
            const dk2::data::Definition* def = defs_ ? defs_->objects().find(o.definition) : nullptr;
            if (def && def->raw.size() >= CreatureModels::kObjectMesh + 64 &&
                (def->name == "Destructor" || def->name == "Dungeon Heart Obstacle") &&
                dk2::data::fixedString(def->raw.data() + CreatureModels::kObjectMesh, 64).empty())
                continue;  // stock logical objects have no art; never show the debug gold box
            const Pose at = objectPose(world, o, alpha);  // a chicken walking, gold falling, a crate carried
            if (traceId_ != 0) trace("object", o.id, seconds, world, alpha, at, o.position.x / float(dk2::game::kTile),
                                     o.position.y / float(dk2::game::kTile), o.heading);
            Silhouette* caster = casters_ ? &casters_->emplace_back() : nullptr;
            if (caster) caster->floorZ = -1.0f;
            if (models_ == nullptr || def == nullptr ||
                !models_->emitObject(*def, seconds + (o.id % 13) * 0.29, at.x, at.y, -1.0f - at.z, at.heading, out, commands, objectArt(o), caster))
                box(out, commands, o.position, 0.12f, 0.2f, 0xFFE0C040u);
        }
        // Gold stored on Treasury and Dungeon Heart tiles (Treasure_cpp
        // 4F3C60 / fun_4F4440): object 3 at the tile centre, turned at random,
        // its mesh by how full the tile is - under a third Gold Urn1, under
        // two thirds Gold Urn2, else Gold Chest. NATIVE POLICY: the turn is a
        // hash of the tile (the original rolls it once).
        if (models_ != nullptr && defs_ != nullptr && goldCapacity_)
            if (const dk2::data::Definition* heap = defs_->objects().find(3))
                for (std::size_t t = 0; t < world.tiles.size(); ++t) {
                    const std::int32_t gold = world.tiles[t].gold, cap = gold > 0 ? goldCapacity_(std::int32_t(t)) : 0;
                    if (gold <= 0 || cap <= 0 || (seen_ && !seen_(std::int32_t(t)))) continue;
                    constexpr std::size_t kChest = CreatureModels::kObjectMesh, kUrn1 = kChest + 84 * 5, kUrn2 = kChest + 84 * 6;
                    const std::size_t art = gold * 3 < cap ? kUrn1 : gold * 3 < 2 * cap ? kUrn2 : kChest;
                    const int x = int(t) % world.width, y = int(t) / world.width;
                    Silhouette* caster = casters_ ? &casters_->emplace_back() : nullptr;  // urns and chests cast too
                    if (caster) caster->floorZ = -1.0f;
                    models_->emitObject(*heap, 0.0, x + 0.5f, y + 0.5f, -1.0f, float((t * 2654435761u) % 628) / 100.0f, out, commands, art,
                                        caster);
                }
    }

    // UI overlays, drawn after all world geometry and outside the lighting
    // pass: amber caps on tiles `viewer` ordered dug, a white cap on the
    // hovered tile (hoverX < 0: none) at height hoverZ (wire units).
    // `flash`: tiles a script asks to point out (FLASH_ACTION_POINT), pulsing green.
    // `selection`: the area being dragged out, in `selectionColor`.
    void overlays(const dk2::game::World& world, dk2::game::PlayerId viewer, int hoverX, int hoverY, float hoverZ,
                  std::uint32_t hoverColor, const std::vector<std::int32_t>& flash, const std::vector<bool>& flashSolid, double seconds,
                  const std::vector<std::int32_t>& selection, std::uint32_t selectionColor,
                  std::vector<std::uint8_t>& out, std::uint32_t& commands) {
        out.clear();
        commands = 0;
        if (!selection.empty()) {
            std::vector<std::int32_t> top, floor;
            for (const std::int32_t t : selection) ((*rules_)[world.tiles[t].terrain].solid ? top : floor).push_back(t);
            quads(world, top, -2.06f, selectionColor, out, commands);
            quads(world, floor, -1.06f, selectionColor, out, commands);
        }
        if (!flash.empty()) {
            const auto alpha = static_cast<std::uint32_t>(0x30 + 0x50 * (0.5 + 0.5 * std::sin(seconds * 6.0)));
            std::vector<std::int32_t> top, floor;
            for (std::size_t i = 0; i < flash.size(); ++i) (flashSolid[i] ? top : floor).push_back(flash[i]);
            quads(world, top, -2.05f, alpha << 24 | 0x40FF60u, out, commands);
            quads(world, floor, -1.05f, alpha << 24 | 0x40FF60u, out, commands);
        }
        std::vector<std::int32_t> tagged;
        for (std::int32_t t = 0; t < static_cast<std::int32_t>(world.tiles.size()); ++t)
            if (world.tiles[t].tagged & (1u << viewer)) tagged.push_back(t);
        quads(world, tagged, -2.03f, 0x58FFA020u, out, commands);
        if (world.inside(hoverX, hoverY))
            quads(world, {hoverY * world.width + hoverX}, hoverZ - 0.04f, hoverColor, out, commands);
    }

    // The lights the creatures drawn by the last build() carry, where they were drawn.
    const std::vector<dk2::render::PointLight>& lights() const { return lights_; }

private:
    // Its light rides with it (0x4873F6: light manager +0xA0 at strength 0x80, the creature's keeper passed for
    // flag 0x80). Flags as OpenKeeper's LightFlag; 0x800 / 0x1000 / 0x2000 add a full channel as a room torch's
    // flags do. NATIVE POLICY: the x, y offset is not used (every shipped one is 0); flicker and pulse are ours.
    void carryLight(const Look& l, dk2::game::PlayerId owner, dk2::game::EntityId id, float wx, float wy, float wz, double seconds) {
        if (l.lightRadius <= 0) return;
        float rgb[3] = {float((l.lightColor >> 16) & 0xFF), float((l.lightColor >> 8) & 0xFF), float(l.lightColor & 0xFF)};
        for (int k = 0; k < 3; ++k) if (l.lightFlags & (0x800 << k)) rgb[k] += 255;
        if (l.lightFlags & 0x80) {
            const std::uint32_t tint = ownerColor(owner);
            for (int k = 0; k < 3; ++k) rgb[k] *= float((tint >> (16 - 8 * k)) & 0xFFu) / 255.0f;
        }
        if (rgb[0] + rgb[1] + rgb[2] <= 0) return;
        float strength = l.lightStrengthPercent / 100.0f;  // the original's 0x80 / 128, a mod's percent
        const float steady = strength;  // what draws choose it by: its flicker and pulse are no reason to choose again
        if (l.lightFlags & 0x2) strength *= 0.75f + 0.25f * float((id * 2654435761u + std::uint32_t(seconds * 12)) % 1000u) / 1000.0f;
        if (l.lightFlags & 0x4) strength *= 0.75f + 0.25f * float(std::sin(seconds * 6.283));
        dk2::render::PointLight light;
        light.x = wx;
        light.y = wy;
        // NATIVE POLICY: at least half a tile above its feet (the Imp's lantern height). The Firefly's
        // light has none (Creatures.kwd 0xD9C = 0): at its feet it lay in the floor's plane, lit only a
        // hard spot under it and nothing round it.
        light.z = wz - float(std::max(l.lightHeight, 2048)) / float(dk2::game::kTile);
        light.r = std::min(rgb[0], 300.0f) / 255.0f;
        light.g = std::min(rgb[1], 300.0f) / 255.0f;
        light.b = std::min(rgb[2], 300.0f) / 255.0f;
        light.radius = std::min(l.lightRadius / float(dk2::game::kTile), 3.9f);
        light.intensity = strength;
        light.steady = steady;
        lights_.push_back(light);
    }

    // --- A carried light shown as its bearer's glow (setGlow; config [glow]). NATIVE PRESENTATION: nothing of it is the
    // original's but the light's record (colour, radius, flags), and nothing of it is the world's: it is made from the
    // frame's clock and the creature's id alone.
    struct GlowJob {
        const Glow* glow;
        Look look;
        dk2::game::PlayerId owner;
        std::uint32_t id;
        float x, y;        // where its bearer's model stands
        float at[3];       // the light, world space
        bool skin = false; // `at` comes from its skinned model's matrices (point)
        CreatureModels::BodyPoint point;
    };
    // The glow of a creature drawn at x, y, z facing `heading`: on the point of its body the config names when its
    // model was drawn by emit() (`drawnAs`: its definition; null - off screen, another mesh - by its place and heading).
    void carryGlow(const Glow& glow, const Look& look, dk2::game::PlayerId owner, dk2::game::EntityId id, float x, float y, float z, float heading,
                   const dk2::data::Definition* drawnAs) {
        GlowJob job{&glow, look, owner, std::uint32_t(id), x, y, {0, 0, 0}, false, {}};
        const float a = heading - CreatureModels::kFacing, c = std::cos(a), s = std::sin(a);  // as CreatureModels turns a model
        job.at[0] = x + (c * -glow.at[0] - s * glow.at[1]) * look.scale;  // (a model's left is its +x)
        job.at[1] = y + (s * -glow.at[0] + c * glow.at[1]) * look.scale;
        job.at[2] = z - glow.at[2] * look.scale;
        if (drawnAs != nullptr && glow.attached && models_ != nullptr && models_->bodyPoint(*drawnAs, glow.at, job.point)) {
            if (job.point.skinAt != ~std::size_t(0)) job.skin = true;
            else std::memcpy(job.at, job.point.xyz, sizeof job.at);
        }
        glowJobs_.push_back(job);
    }
    static float hash01(std::uint32_t v) {
        v ^= v >> 16; v *= 0x7FEB352Du; v ^= v >> 15; v *= 0x846CA68Bu; v ^= v >> 16;
        return float(v & 0xFFFFFFu) / float(0x1000000);
    }
    // How bright it is now, about 1: a flame's restless flutter, a slow breath, a steady shine with a glint now and then.
    static float flicker(const Glow& glow, std::int32_t lightFlags, std::uint32_t id, double seconds) {
        const std::string& style = glow.flicker;
        const float phase = 6.2831853f * hash01(id * 2654435761u + 17u);
        const double t = seconds * double(glow.rate);
        if (style == "flame" || (style.empty() && (lightFlags & 0x2))) {
            const float n = 0.5f * float(std::sin(t * 9.1 + phase)) + 0.3f * float(std::sin(t * 14.7 + 1.7 * phase)) + 0.2f * float(std::sin(t * 23.3 + 2.3 * phase));
            return 1.0f - glow.depth * 0.24f * (0.5f + 0.5f * n);
        }
        if (style == "pulse" || (style.empty() && (lightFlags & 0x4))) {
            const float s = 0.5f + 0.5f * float(std::sin(t * 2.8 + phase));
            return 1.0f - glow.depth * 0.42f * (1.0f - s * s * (3.0f - 2.0f * s));
        }
        if (style == "twinkle") {
            const float glint = std::pow(std::max(0.0f, float(std::sin(t * 1.3 + 2.0 * phase))), 24.0f);
            return 1.0f - glow.depth * 0.12f * (0.5f + 0.5f * float(std::sin(t * 3.1 + phase))) + glow.depth * 0.3f * glint;
        }
        return 1.0f;
    }
    // Where it has been (its glow's place a frame), for the sparks it leaves behind.
    struct Trail {
        static constexpr std::size_t kSamples = 64;
        double t[kSamples] = {};
        float p[kSamples][3] = {};
        std::size_t head = 0, count = 0;
        void add(double now, const float at[3]) {
            if (count != 0) {
                const std::size_t last = (head + kSamples - 1) % kSamples;
                if (now < t[last]) count = 0, head = 0;        // the clock went back (a load): begin again
                else if (now - t[last] < 1.0 / 24.0) return;   // often enough
            }
            t[head] = now;
            std::memcpy(p[head], at, sizeof p[head]);
            head = (head + 1) % kSamples;
            count = std::min(count + 1, kSamples);
        }
        void at(double when, float out[3]) const {  // An empty trail leaves the caller's position unchanged.
            for (std::size_t n = 0; n < count; ++n) {  // from the newest back
                const std::size_t i = (head + kSamples - 1 - n) % kSamples;
                if (t[i] > when && n + 1 < count) continue;
                if (n == 0 || t[i] > when) { std::memcpy(out, p[i], 3 * sizeof(float)); return; }
                const std::size_t j = (i + 1) % kSamples;  // the one after it
                const float k = t[j] > t[i] ? float((when - t[i]) / (t[j] - t[i])) : 0.0f;
                for (int c = 0; c < 3; ++c) out[c] = p[i][c] + (p[j][c] - p[i][c]) * k;
                return;
            }
        }
    };
    void shine(const GlowJob& job, double seconds) {
        const Glow& glow = *job.glow;
        const Look& l = job.look;
        float rgb[3];
        if (!lightColour(l, job.owner, rgb)) return;
        const float f = flicker(glow, l.lightFlags, job.id, seconds);
        float at[3] = {job.at[0], job.at[1], std::min(job.at[2], -1.04f)};  // never under the floor
        const bool flame = glow.flicker == "flame" || (glow.flicker.empty() && (l.lightFlags & 0x2));
        if (flame) {  // a flame's light does not stand still: what it throws on the walls stirs
            const float phase = 6.2831853f * hash01(job.id * 40503u + 5u);
            at[0] += 0.012f * glow.depth * float(std::sin(seconds * 13.1 * glow.rate + phase));
            at[1] += 0.012f * glow.depth * float(std::sin(seconds * 11.3 * glow.rate + 2.1 * phase));
        }
        dk2::render::PointLight light;
        light.x = at[0], light.y = at[1], light.z = at[2];
        light.r = std::min(rgb[0], 300.0f) / 255.0f;
        light.g = std::min(rgb[1], 300.0f) / 255.0f;
        light.b = std::min(rgb[2], 300.0f) / 255.0f;
        light.radius = std::min(l.lightRadius / float(dk2::game::kTile), 3.9f);
        light.steady = l.lightStrengthPercent / 100.0f;
        light.intensity = light.steady * f;
        light.shadow = glowShadows_ && glow.shadows;
        light.glowReach = std::max(glow.reach * l.scale, 0.02f);  // (never 0: it is its bearer's glow, not a light on it)
        light.glowEmissive = glow.emissive * f;
        light.bearerX = job.x, light.bearerY = job.y;
        lights_.push_back(light);
        // The halo and the bright point in it, in the light's colour at its fullest (its own, if the config gives one).
        float hue[3] = {light.r, light.g, light.b};
        if (glow.color[0] >= 0.0f) std::memcpy(hue, glow.color, sizeof hue);
        const float peak = std::max({hue[0], hue[1], hue[2], 1e-3f});
        for (float& h : hue) h /= peak;
        const float up = -1.0f - at[2];
        const float halo = glow.halo * l.scale, core = (glow.core < 0.0f ? glow.halo / 3.0f : glow.core) * l.scale;
        const float bright = glow.brightness * glowHalo_ * f;
        if (halo > 0.0f && bright > 0.0f) sprites_.push_back({at[0], at[1], up, halo, {hue[0], hue[1], hue[2]}, std::min(0.5f * bright, 1.0f)});
        if (core > 0.0f && bright > 0.0f)
            sprites_.push_back({at[0], at[1], up, core, {0.5f + 0.5f * hue[0], 0.5f + 0.5f * hue[1], 0.5f + 0.5f * hue[2]}, std::min(0.9f * bright, 1.0f)});
        // The sparks it sheds: each lives `mote_life` seconds from where the glow was when it left it, drifting up or
        // down, wandering a little and going out; as many alive as are shed in that time, one after another.
        const float rate = glow.motes * glowMotes_;
        if (rate <= 0.0f || glow.moteLife <= 0.0f) return;
        Trail& trail = trails_[job.id];
        trail.add(seconds, at);
        const int alive = std::min(int(std::ceil(rate * glow.moteLife)), 48);
        const double life = double(glow.moteLife), offset = double(hash01(job.id * 7919u + 3u)) * life;
        for (int k = 0; k < alive; ++k) {
            const double clock = seconds + offset + life * double(k) / double(alive);
            const double born = std::floor(clock / life);
            const float age = float(clock - born * life);
            const std::uint32_t seed = job.id * 2246822519u + std::uint32_t(k) * 3266489917u + std::uint32_t(std::int64_t(born)) * 668265263u;
            float p[3] = {at[0], at[1], at[2]};
            trail.at(seconds - double(age), p);
            const float turn = 6.2831853f * hash01(seed), lift = 2.0f * hash01(seed + 1u) - 1.0f, out = glow.moteSpread * l.scale * std::cbrt(hash01(seed + 2u));
            const float flat = std::sqrt(std::max(0.0f, 1.0f - lift * lift));
            const float wander = 0.035f * l.scale;
            p[0] += out * flat * std::cos(turn) + wander * std::sin(age * 2.3f + 6.2831853f * hash01(seed + 3u));
            p[1] += out * flat * std::sin(turn) + wander * std::sin(age * 1.9f + 6.2831853f * hash01(seed + 4u));
            p[2] -= out * lift + glow.moteRise * (0.6f + 0.8f * hash01(seed + 5u)) * age;
            const float k01 = age / glow.moteLife;
            const float fade = std::min(k01 / 0.08f, 1.0f) * (1.0f - k01) * (1.0f - k01);
            const float glint = 0.65f + 0.35f * std::sin(age * 15.0f + 6.2831853f * hash01(seed + 6u));
            const float size = glow.moteSize * l.scale * (0.6f + 0.8f * hash01(seed + 7u));
            if (p[2] > -1.02f) continue;  // into the floor
            sprites_.push_back({p[0], p[1], -1.0f - p[2], size, {0.4f + 0.6f * hue[0], 0.4f + 0.6f * hue[1], 0.4f + 0.6f * hue[2]},
                                std::clamp(fade * glint * glow.brightness * glowHalo_, 0.0f, 1.0f)});
        }
    }
    // A carried light's colour (0..255 a channel, perhaps more): its record's, its flags' whole channels added, its
    // keeper's colour. False: none.
    static bool lightColour(const Look& l, dk2::game::PlayerId owner, float rgb[3]) {
        rgb[0] = float((l.lightColor >> 16) & 0xFF), rgb[1] = float((l.lightColor >> 8) & 0xFF), rgb[2] = float(l.lightColor & 0xFF);
        for (int k = 0; k < 3; ++k) if (l.lightFlags & (0x800 << k)) rgb[k] += 255;
        if (l.lightFlags & 0x80) {
            const std::uint32_t tint = ownerColor(owner);
            for (int k = 0; k < 3; ++k) rgb[k] *= float((tint >> (16 - 8 * k)) & 0xFFu) / 255.0f;
        }
        return rgb[0] + rgb[1] + rgb[2] > 0;
    }

    static bool partying(const dk2::game::World& world, const dk2::game::Creature& c, std::uint64_t now) {
        const int x = c.position.x / dk2::game::kTile, y = c.position.y / dk2::game::kTile;
        if (!world.inside(x, y)) return false;
        const std::int32_t ri = world.tile(x, y).roomIndex;
        return ri >= 0 && world.rooms[std::size_t(ri)].discoUntil > now;
    }
    // A walk or run clip goes by the way gone, not the clock (0x48C2C2 -> 0x4B41E0): each turn it moves on
    // fps / frames x v / dist of a cycle - v the length of the creature's velocity (max + min / 2), dist the
    // clip's own speed (its ArtResource +76, 4096 a tile: the Mistress's walk 573, the Knight's 3686) - at most
    // one cycle a turn. So a Mistress at level 1 strides five times her clip's pace, one slowing or turning
    // on the spot slows her feet with her. A clip without a dist runs by the clock.
public:
    // Seconds of its clip a walk plays in a second at `v` (4096 a tile, a second): v / dist, at most a
    // cycle (`length` seconds) a turn.
    static double strideRate(double v, double dist, double length) {
        constexpr double kTurnsPerSecond = 4;  // [0x6F2590]
        return dist > 0 && length > 0 ? std::min(v / dist, kTurnsPerSecond * length) : 1.0;
    }

private:
    double stride(const dk2::game::World& world, const dk2::game::Creature& c, const dk2::data::Definition& def, AnimSlot slot, double seconds) {
        constexpr std::size_t kArt = 0x20, kArtBytes = 84;
        const std::size_t art = kArt + std::size_t(slot) * kArtBytes;
        double rate = 1.0;
        if (def.raw.size() >= art + kArtBytes) {
            const double dist = dk2::data::le16(def.raw.data() + art + 76), length = models_->duration(def, art);
            if (dist > 0 && length > 0) {
                const double ax = std::abs(double(c.position.x - c.previous.x)), ay = std::abs(double(c.position.y - c.previous.y));
                const double v = (std::max(ax, ay) + std::min(ax, ay) / 2) * dk2::game::kTicksPerSecond;  // a second's way
                rate = strideRate(v, dist, length);
            }
        }
        if (strides_.size() > 2 * world.creatures.size() + 64) strides_.clear();  // the gone ones
        Stride& s = strides_[c.id];
        if (s.at < 0) s.phase = (c.id % 17) * 0.37;  // each from its own phase, so a group is not in step
        else s.phase += std::clamp(seconds - s.at, 0.0, 0.25) * rate;
        s.at = seconds;
        return s.phase;
    }
    // A need's clip made about the centrepiece (`centre`) is played there only - the pole's dancer; the others at
    // the room play its animation.
    static bool atCentrepiece(const dk2::game::World& w, const dk2::game::Creature& c, const Clip& clip) {
        if (!clip.centred) return true;
        if (c.job.tile < 0 || std::size_t(c.job.tile) >= w.tiles.size()) return false;
        const std::int32_t ri = w.tiles[std::size_t(c.job.tile)].roomIndex;
        return ri >= 0 && ri < std::int32_t(w.rooms.size()) && dk2::game::roomplace::ritualTile(w, w.rooms[std::size_t(ri)]) == c.job.tile;
    }
    // On its own torture wheel (job 7 with no prisoner to whip: a Mistress's pleasure, state 131) a creature is drawn
    // lying on the wheel as one set there by the hand is (Hand.cpp mountDevice, 0x484110 / 0x484CE0: a flat wheel's
    // centre 0x200 up, laid back and turning with it; a wall wheel 0x1C2 out from the wall and 0x800 up, rolling with
    // it). NATIVE POLICY: only drawn so - the simulation keeps it standing on the tile.
    // The wheel under it turns on the same clock (MapRenderer::emitFixtures: the world's tick, which the fog's view
    // of the world carries too, FogOfWar::view).
    struct Mount { float x = 0, y = 0, z = 0, heading = 0, spin = 0, roll = 0, tilt = 0; };
    bool ownWheel(const dk2::game::World& w, const dk2::game::Creature& c, Mount& m) const {
        using dk2::game::kTile;
        if (c.job.kind != dk2::game::JobKind::Torture || c.job.atSpot || c.captive.place != dk2::game::Creature::Captivity::Place::None ||
            c.motion.activity == dk2::game::Activity::Walking || c.carriedBy != 0 || c.job.tile < 0 || rules_ == nullptr || defs_ == nullptr)
            return false;
        const int tx = c.job.tile % w.width, ty = c.job.tile / w.width;
        if (c.position.x / kTile != tx || c.position.y / kTile != ty) return false;
        const std::int32_t ri = w.tiles[std::size_t(c.job.tile)].roomIndex;
        if (ri < 0 || ri >= std::int32_t(w.rooms.size())) return false;
        const dk2::game::Room& r = w.rooms[std::size_t(ri)];
        const dk2::data::Definition* def = defs_->rooms().find(r.definition);
        if (def == nullptr) return false;
        for (const dk2::game::RoomObject& o : dk2::game::roomObjects(w, *rules_, *def, r)) {
            if (o.tile != c.job.tile || o.object != 8) continue;  // a wheel (a chair is for prisoners)
            const float cx = tx + 0.5f, cy = ty + 0.5f;
            if (o.wall) {
                const float dx = cx - o.x, dy = cy - o.y, len = std::max(std::hypot(dx, dy), 1e-3f);
                m.x = o.x + dx / len * (0x1C2 / float(kTile));
                m.y = o.y + dy / len * (0x1C2 / float(kTile));
                m.z = 0.5f;
                m.heading = std::atan2(dy, dx);
            } else {
                m.x = cx; m.y = cy;
                m.z = 0.125f;
                m.heading = o.yaw + 1.5707963f;  // creature models face a quarter round from objects
            }
            m.spin = o.spin; m.roll = o.roll; m.tilt = o.tilt[0];
            return true;
        }
        return false;
    }
public:
    // The creature a scene introduces (camera paths 50-66), `seconds` into it: drawn coming out of the portal at
    // `x`, `y` (its Entrance move, which these paths are filmed about), then standing there till the scene is
    // over. NATIVE POLICY: only drawn so - the simulation has it on its way already, and the scene's end cuts to it.
    struct Entering { dk2::game::EntityId id = 0; float x = 0, y = 0; double seconds = 0; };
    void setEntering(const Entering& e) { entering_ = e; }

private:
    Entering entering_;
    // Stunned: it falls on its back, lies there and gets up in time for the stun's end, `at` seconds into the
    // move `slot`. NATIVE POLICY: the original stuns between the fall and the getting up, so its creature is down
    // for longer; here both are within the stun, faster where it is short (a Goblin's second). Struck again
    // while it lies it stays down. One held in a whirlwind (a cyclone's 5 ticks, over and over) only spins.
    bool daze(const dk2::game::World& w, const dk2::game::Creature& c, const dk2::data::Definition& def, double alpha, AnimSlot& slot, double& at) {
        using dk2::game::kTicksPerSecond;
        if (models_ == nullptr || defs_ == nullptr) return false;
        for (const dk2::game::World::Shot& s : w.shots) {
            const dk2::data::Definition* shot = defs_->bank(dk2::data::DefinitionKind::Shots).find(s.shot);
            constexpr std::size_t kProcess = 0xC7;
            constexpr std::uint8_t kCyclone = 0x11;
            if (shot == nullptr || shot->raw.size() <= kProcess || shot->raw[kProcess] != kCyclone) continue;
            if (std::hypot(double(c.position.x - s.at.x), double(c.position.y - s.at.y)) <= (std::max(s.data1, 1) + 1.0) * dk2::game::kTile) return false;
        }
        const double fall = models_->duration(def, AnimSlot::FallBack), rise = models_->duration(def, AnimSlot::GetUp);
        if (fall <= 0 || rise <= 0) return false;
        Daze& d = dazes_[c.id];
        if (d.since != c.life.stunnedSince) d = {c.life.stunnedSince, d.lying && w.tick <= d.seen + 2, w.tick, d.lying};
        d.seen = w.tick;
        const double length = double(c.life.stunnedUntil - c.life.stunnedSince) / kTicksPerSecond;
        const double t = (double(w.tick - c.life.stunnedSince) + alpha) / kTicksPerSecond, left = length - t;
        const double speed = std::max(1.0, ((d.wasDown ? 0 : fall) + rise) / std::max(length, 0.05));
        const bool falling = !d.wasDown && t * speed < fall, rising = !falling && left * speed < rise;
        d.lying = !falling && !rising;
        slot = rising ? AnimSlot::GetUp : AnimSlot::FallBack;
        at = falling ? t * speed : rising ? rise - left * speed : 1e6;
        return true;
    }
    // Asleep in its lair: drawn on its bed, as the bed faces (creature models a quarter round from objects) - the
    // original draws its own "in bed" art there (Creatures.kwd slot 12, which the Mistress's names as her bed's), while
    // the walk to it may end at the bed's edge. NATIVE POLICY: only drawn so.
    static bool onOwnBed(const dk2::game::World& w, const dk2::game::Creature& c, Mount& m) {
        using dk2::game::kTile;
        if (c.job.kind != dk2::game::JobKind::Sleep || c.motion.activity == dk2::game::Activity::Walking || c.life.lairTile < 0 ||
            c.carriedBy != 0 || (c.position.y / kTile) * w.width + c.position.x / kTile != c.life.lairTile)
            return false;
        for (const dk2::game::Object& o : w.objects)
            if (o.belongsTo == c.id && (o.position.y / kTile) * w.width + o.position.x / kTile == c.life.lairTile) {
                m.x = o.position.x / float(kTile); m.y = o.position.y / float(kTile);
                m.heading = o.heading + 1.5707963f;
                return true;
            }
        return false;
    }
    static AnimSlot animationFor(const dk2::game::World& world, const dk2::game::Creature& c, std::uint64_t now) {
        if (c.life.unconsciousUntil != 0 && c.life.health < 1) return AnimSlot::Die;  // knocked out
        if (c.frozen(now)) return AnimSlot::Stunned;
        // Dazed (dropped off its rooms, struck by lightning; 0x46f194): draw() makes a fall, lying and getting up of it.
        if (c.stunned(now)) return AnimSlot::Stunned;
        if (c.captive.place == dk2::game::Creature::Captivity::Place::Torture)  // on the wheel (action 36) or the chair (37)
            return c.captive.device == 61 ? AnimSlot::ElectricChair : AnimSlot::Tortured;
        if (c.job.kind == dk2::game::JobKind::ReaperVictory) {
            switch (static_cast<dk2::game::ReaperVictoryPhase>(c.job.object)) {
            case dk2::game::ReaperVictoryPhase::Intro: return AnimSlot::ReaperGemIntro;
            case dk2::game::ReaperVictoryPhase::Roar: return AnimSlot::ReaperRoar;
            case dk2::game::ReaperVictoryPhase::Walk: return AnimSlot::Move;
            case dk2::game::ReaperVictoryPhase::TakeGem: return AnimSlot::ReaperGemPickUp;
            }
        }
        if (c.job.kind == dk2::game::JobKind::StompChicken && c.job.nextWork != 0) return AnimSlot::ReaperStomp;
        // A spell on its way (action 0x10, 0x498870): its casting move (slot 6; Melee where it has none).
        if (c.job.kind == dk2::game::JobKind::Fight && c.fight.castSlot >= 0) return AnimSlot::Cast;
        if (c.job.kind == dk2::game::JobKind::Fight && c.motion.activity != dk2::game::Activity::Walking) return AnimSlot::Melee;
        if (c.job.kind == dk2::game::JobKind::Gamble && c.motion.activity != dk2::game::Activity::Walking && partying(world, c, now))
            return AnimSlot::Dance;  // a jackpot's party (states 0x98 / 0x99)
        if (c.motion.activity == dk2::game::Activity::Walking)
            return c.job.kind == dk2::game::JobKind::ReportDanger ? AnimSlot::Run : c.life.drunkUntil > now ? AnimSlot::Drunk : AnimSlot::Move;
        switch (c.job.kind) {
        case dk2::game::JobKind::TollBell: return AnimSlot::Melee; // action 0x50
        case dk2::game::JobKind::CryptDance: return AnimSlot::Dance; // action 0x4C
        case dk2::game::JobKind::Celebrate: return AnimSlot::Happy;
        case dk2::game::JobKind::Cheer: return c.job.atSpot ? AnimSlot::Happy : AnimSlot::Idle;
        case dk2::game::JobKind::Dig: return AnimSlot::Melee;
        case dk2::game::JobKind::Claim:
        case dk2::game::JobKind::ConvertRoom:
        case dk2::game::JobKind::AttackFloor: return AnimSlot::Eat;  // Imp slot 13 is ClaimFloor
        case dk2::game::JobKind::Reinforce:
        case dk2::game::JobKind::RepairWall: return AnimSlot::Sleep;  // Imp slot 12 is Claim1(Land) (state table +0x14)
        case dk2::game::JobKind::Sleep: return AnimSlot::Sleep;
        case dk2::game::JobKind::Train: return AnimSlot::Melee;  // swings at the training post
        case dk2::game::JobKind::Research: return AnimSlot::Research;  // action 0x1D at a bookcase
        case dk2::game::JobKind::Manufacture: return AnimSlot::Manufacture;  // action 0x20 at an anvil, bench or bucket
        case dk2::game::JobKind::Pray: return AnimSlot::Pray;
        case dk2::game::JobKind::Gamble:  // table play, action 0x41 (slot 14); a drink at the barrels (68)
            return c.job.object == 68 && c.job.atSpot ? AnimSlot::Drink : AnimSlot::Research;
        case dk2::game::JobKind::Torture: return c.job.atSpot ? AnimSlot::Whip : AnimSlot::Tortured;  // whips a prisoner (128) or lies on her wheel (131)
        case dk2::game::JobKind::Eat: return c.life.actionTicksLeft > 0 ? AnimSlot::Eat : AnimSlot::Idle;
        case dk2::game::JobKind::None:  // nothing to do: idle 1 or idle 2 once (0x4776C0), still between
            return c.motion.fidget == dk2::game::CreatureMotion::Idle2 ? AnimSlot::Idle2 : AnimSlot::Idle;
        default: return AnimSlot::Idle;
        }
    }

    std::vector<dk2::render::PointLight> lights_;
    CreatureModels* models_ = nullptr;
    std::function<Look(std::uint16_t)> look_;
    std::function<float(const dk2::game::Creature&)> wade_;
    // Each creature's walk clip, run by the way it goes (below): its phase and when it was last drawn.
    struct Stride { double phase = 0, at = -1; };
    std::unordered_map<dk2::game::EntityId, Stride> strides_;
    struct Daze { std::uint64_t since = 0; bool wasDown = false; std::uint64_t seen = 0; bool lying = false; };
    std::unordered_map<dk2::game::EntityId, Daze> dazes_;
public:
    // What the simulation moves on its ticks (20 a second) drawn between its last two, by the fraction of the
    // next one gone (alpha), as a creature's place is (Creature::previous): a creature's heading, and an object's,
    // a body's and a shot's place, which keep no previous one in the World. Drawn as they stood, they stepped
    // every third frame at 60 a second. Render side only (NATIVE PRESENTATION): nothing here reaches the World,
    // its snapshots or hashes. A thing seen the first time stands where it is; after several ticks in one frame
    // (a hitch) it goes on from where it was drawn; one that moved more than `jump` tiles in a tick (dropped from
    // the hand, put elsewhere) is drawn there at once. The heading goes the shorter way round.
    struct Pose { float x = 0, y = 0, z = 0, heading = 0; };
    struct Between { std::uint64_t tick = 0; Pose from, to; };
    using Betweens = std::unordered_map<std::uint64_t, Between>;
    static Pose between(Betweens& m, std::uint64_t key, std::uint64_t tick, const Pose& now, double alpha, float jump = 1.5f) {
        auto [it, fresh] = m.try_emplace(key);
        Between& b = it->second;
        if (fresh || tick < b.tick) b = {tick, now, now};
        else if (tick > b.tick) { b.from = b.to; b.to = now; b.tick = tick; }
        else b.to = now;  // the same tick: set again (turned to face, carried)
        if (std::abs(b.to.x - b.from.x) + std::abs(b.to.y - b.from.y) > jump) b.from = b.to;
        const float a = float(std::clamp(alpha, 0.0, 1.0));
        const auto mix = [a](float f, float t) { return f + (t - f) * a; };
        return {mix(b.from.x, b.to.x), mix(b.from.y, b.to.y), mix(b.from.z, b.to.z),
                float(double(b.from.heading) + std::remainder(double(b.to.heading) - double(b.from.heading), 6.283185307179586) * a)};
    }
    static void prune(Betweens& m, std::size_t live) { if (m.size() > 2 * live + 64) m.clear(); }  // the gone ones
    // An object where it is drawn this frame (tiles; z up from the floor), its heading; for the possessed chicken's eyes.
    Pose objectPose(const dk2::game::World& world, const dk2::game::Object& o, double alpha) {
        return between(objects_, o.id, world.tick, {o.position.x / float(dk2::game::kTile), o.position.y / float(dk2::game::kTile),
                                                   o.position.z / float(dk2::game::kTile), o.heading}, alpha);
    }
    // Where each of world.shots was drawn by the last build: x, y, z a shot (tiles; z up from the floor), in its
    // order - Effects draws the sprite ones there.
    const std::vector<float>& shotsAt() const { return shotsAt_; }

private:
    Betweens turns_, objects_, bodies_, shots_;
    std::vector<float> shotsAt_;
    // A shot by what it is - its caster, kind, owner and the tick it was made (its age counts its ticks) - and
    // which of the same it is in the list (a burst): shots carry no id.
    std::vector<std::uint64_t> shotKeys(const dk2::game::World& world) const {
        std::vector<std::uint64_t> keys;
        std::unordered_map<std::uint64_t, std::uint32_t> seen;
        for (const dk2::game::World::Shot& sh : world.shots) {
            std::uint64_t k = sh.caster;
            for (const std::uint64_t v : {std::uint64_t(sh.shot), std::uint64_t(sh.owner), world.tick - sh.age}) k = k * 0x100000001B3ull ^ v;
            keys.push_back(k * 0x100000001B3ull ^ seen[k]++);
        }
        return keys;
    }
    void trace(const char* kind, std::uint64_t id, double seconds, const dk2::game::World& world, double alpha, const Pose& drawn,
               float simX, float simY, float simHeading, double since = -1, double sinceTick = -1) const {
        if (traceId_ != kTraceAll && traceId_ != id) return;
        std::fprintf(stderr, "TRACE_RENDER kind=%s id=%llu t=%.5f tick=%llu alpha=%.4f x=%.5f y=%.5f z=%.5f heading=%.5f sim_x=%.5f sim_y=%.5f sim_heading=%.5f since=%.5f since_tick=%.5f\n",
                     kind, static_cast<unsigned long long>(id), seconds, static_cast<unsigned long long>(world.tick), alpha, drawn.x, drawn.y,
                     drawn.z, drawn.heading, simX, simY, simHeading, since, sinceTick);
    }
    static constexpr dk2::game::EntityId kTraceAll = dk2::game::EntityId(~0ull);
    const dk2::game::EntityId traceId_ = [] {
        const char* v = std::getenv("DK2_TRACE_RENDER");
        if (v == nullptr) return dk2::game::EntityId(0);
        return std::string(v) == "all" ? kTraceAll : dk2::game::EntityId(std::strtoull(v, nullptr, 10));
    }();
    std::function<int(std::uint16_t)> needAnimation_;
    std::function<Clip(std::uint16_t, std::uint16_t)> needClip_;
    bool culling = false;  // a need rule's animation slot (Balance::needs), set by the session
    const dk2::game::TerrainRules* rules_ = nullptr;
    std::vector<Silhouette>* casters_ = nullptr;
    std::vector<StandIn> standIns_;
    std::function<const Glow*(std::uint16_t)> glowOf_;
    float glowHalo_ = 1.0f, glowMotes_ = 1.0f;
    bool glowShadows_ = true;
    std::vector<GlowJob> glowJobs_;
    std::vector<GlowSprite> sprites_;
    std::unordered_map<std::uint32_t, Trail> trails_;
    bool instanced_ = false;
    std::function<bool(std::int32_t)> seen_;
    dk2::game::PlayerId viewer_ = dk2::game::kFirstKeeper;
    dk2::game::EntityId hiddenCreature_ = 0;
    std::function<std::int32_t(std::int32_t)> goldCapacity_;
    const dk2::data::GameDefinitions* defs_ = nullptr;

    // One translucent quad per tile at height z (one draw, depth-tested, no depth write).
    static void quads(const dk2::game::World& world, const std::vector<std::int32_t>& tiles, float z,
                      std::uint32_t tint, std::vector<std::uint8_t>& out, std::uint32_t& commands) {
        if (tiles.empty() || tiles.size() > 16000) return;
        DK2MDrawMeshInlineCommand draw{};
        draw.header.type = DK2M_COMMAND_DRAW_MESH_INLINE;
        draw.texture_id = kMarkerTexture;
        draw.flags = (1u << 1) | (1u << 5);  // alpha blend, Z test without write
        draw.tint = tint;
        draw.vertex_count = static_cast<std::uint32_t>(tiles.size() * 4);
        draw.index_count = static_cast<std::uint32_t>(tiles.size() * 6);
        const std::size_t indexBytes = draw.index_count * 2u, pad = (4 - indexBytes % 4) % 4;
        draw.header.size = static_cast<std::uint32_t>(sizeof draw + draw.vertex_count * sizeof(DK2MMeshVertex) + indexBytes + pad);
        put(out, draw);
        for (const std::int32_t t : tiles) {
            const float x = float(t % world.width), y = float(t / world.width);
            const float v[4][2] = {{x, y}, {x + 1, y}, {x + 1, y + 1}, {x, y + 1}};
            for (const auto& p : v) put(out, DK2MMeshVertex{p[0], p[1], z, 0, 0, -1, 0, 0, 0xFFFFFFFFu});
        }
        for (std::size_t q = 0; q < tiles.size(); ++q) {
            const std::uint16_t b = static_cast<std::uint16_t>(q * 4);
            const std::uint16_t idx[6] = {b, std::uint16_t(b + 1), std::uint16_t(b + 2), b, std::uint16_t(b + 2), std::uint16_t(b + 3)};
            put(out, idx);
        }
        out.insert(out.end(), pad, 0);
        ++commands;
    }

    template <class T> static void put(std::vector<std::uint8_t>& out, const T& v) {
        const auto* b = reinterpret_cast<const std::uint8_t*>(&v);
        out.insert(out.end(), b, b + sizeof v);
    }

    static void box(std::vector<std::uint8_t>& out, std::uint32_t& commands, const dk2::game::Fixed3& p,
                    float half, float height, std::uint32_t tint) {
        const float cx = p.x / float(dk2::game::kTile), cy = p.y / float(dk2::game::kTile);
        const float z0 = -1.0f - p.z / float(dk2::game::kTile), z1 = z0 - height;  // up is -z
        const float x0 = cx - half, x1 = cx + half, y0 = cy - half, y1 = cy + half;
        struct Face { float v[4][3]; float n[3]; };
        const Face faces[5] = {
            {{{x0, y0, z1}, {x1, y0, z1}, {x1, y1, z1}, {x0, y1, z1}}, {0, 0, -1}},
            {{{x0, y0, z0}, {x1, y0, z0}, {x1, y0, z1}, {x0, y0, z1}}, {0, -1, 0}},
            {{{x1, y0, z0}, {x1, y1, z0}, {x1, y1, z1}, {x1, y0, z1}}, {1, 0, 0}},
            {{{x1, y1, z0}, {x0, y1, z0}, {x0, y1, z1}, {x1, y1, z1}}, {0, 1, 0}},
            {{{x0, y1, z0}, {x0, y0, z0}, {x0, y0, z1}, {x0, y1, z1}}, {-1, 0, 0}},
        };
        DK2MDrawMeshInlineCommand draw{};
        draw.header.type = DK2M_COMMAND_DRAW_MESH_INLINE;
        draw.texture_id = kMarkerTexture;
        draw.flags = (1u << 5) | (1u << 6);  // Z enable + write
        draw.tint = tint;
        draw.vertex_count = 20;
        draw.index_count = 30;
        draw.header.size = static_cast<std::uint32_t>(sizeof draw + 20 * sizeof(DK2MMeshVertex) + 30 * 2 + 0);
        put(out, draw);
        static const float uv[4][2] = {{0, 0}, {1, 0}, {1, 1}, {0, 1}};
        for (const Face& f : faces)
            for (int k = 0; k < 4; ++k)
                put(out, DK2MMeshVertex{f.v[k][0], f.v[k][1], f.v[k][2], f.n[0], f.n[1], f.n[2], uv[k][0], uv[k][1],
                                        0xFFFFFFFFu});
        for (std::uint16_t q = 0; q < 5; ++q) {
            const std::uint16_t b = static_cast<std::uint16_t>(q * 4);
            const std::uint16_t idx[6] = {b, std::uint16_t(b + 1), std::uint16_t(b + 2), b, std::uint16_t(b + 2),
                                          std::uint16_t(b + 3)};
            put(out, idx);
        }
        ++commands;
    }
};

}  // namespace native_game
