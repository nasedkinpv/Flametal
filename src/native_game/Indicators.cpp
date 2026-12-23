#include "Indicators.h"

#include "CreatureModels.h"
#include "HudStyle.h"
#include "dk2_game/Defences.h"

#include <algorithm>
#include <cmath>

namespace native_game {

using dk2::ui::Rect;
using dk2::ui::Vec2;
using namespace hud_style;

namespace {

constexpr float kWorldSize = 0.25f;   // a flower is a quarter of a tile across in the world (sprite scale 0x400)
// NATIVE POLICY: never smaller on the screen than can be read or touched, nor huge close up (the
// original's shrinks with distance without end).
constexpr float kMinPoints = 26, kMaxPoints = 48;
// NATIVE POLICY: the original shows a calm creature of the keeper's only under the pointer, and a
// touch screen has none. Close up they all show: fading in as a tile grows from 52 to 64 points on
// the screen (a creature then about a flower's size; the view's own start is some 46, so a first
// step in brings them), each by its own distance.
constexpr float kCloseFrom = 52, kCloseFull = 64;
constexpr double kStep = 1.0 / 3.0;   // the ball's and the colours' beat: 333 ms (0x14D)
constexpr double kLinger = 0.75;      // seconds an indicator stays up after a hover or a health change

using J = dk2::game::JobKind;

// What overrides a creature's work on its ball (0x597270), "" nothing.
const char* special(const dk2::game::Creature& c, std::uint64_t now, bool fearless) {
    if (c.down(now)) return "SJ-Unconscious";
    if (c.stunned(now)) return "SJ-Stunned";
    if (c.job.kind == J::Leave) return "SJ-Leaving";
    if (c.job.kind == J::Flee && !fearless) return "ST-Fear";  // [inf: the original compares its fear with its threshold; ours flees past it]
    return "";
}

// Its work as a ball (0x596FC0; a worker's by its chore, the tables at 0x597210), "" none: the level stays.
const char* work(const dk2::game::Creature& c, bool worker) {
    using P = dk2::game::Creature::Captivity::Place;
    if (c.captive.place == P::Torture) return "SJ-Torture";
    if (worker) switch (c.job.kind) {
        case J::Dig: return "SJ-Dig";
        case J::Claim: case J::ConvertRoom: case J::AttackFloor: return "SJ-Claim";
        case J::Reinforce: return "SJ-Reinforce";
        case J::Deposit: case J::CollectGold: return "SJ-Take_Gold";
        case J::FetchCrate: case J::DeliverCrate: return "SJ-Take_Crate";
        case J::FetchObject: case J::DeliverObject: return "SJ-Library";
        case J::FetchBody: case J::DeliverBody: return "SJ-Graveyard";
        case J::FetchCaptive: case J::DeliverCaptive: return "SJ-Prison";
        default: return "";
        }
    switch (c.job.kind) {
    case J::Research: return "SJ-Library";
    case J::Manufacture: return "SJ-Workshop";
    case J::Eat: return "SJ-Hungry";
    case J::Sleep: return "SJ-Rest";
    case J::Sulk: return "SM-Sad";
    case J::Guard: return "SJ-Guarding";
    case J::Pray: return "SJ-Temple";
    case J::Train: return "SJ-Training";
    case J::Torture: return "SJ-Torture";
    case J::Gamble: return "SJ-Casino";
    case J::CollectPay: return "SJ-PayDay";
    default: return "";
    }
}

// Why it is unhappy: its greatest anger's picture (reason[] at +0x118, in the anger values' order).
const char* reason(const dk2::game::Creature& c) {
    static const char* kReasons[] = {"SJ-Mistreat", "SJ-Hungry", "SJ-Rest", "SJ-Busy", "SJ-PayDay", "SJ-Mistreat"};
    const auto& a = c.life.anger;
    return kReasons[std::min<std::size_t>(std::size_t(std::max_element(a.begin(), a.end()) - a.begin()), 5)];
}

// A part of a square picture as a pie: from angle `a0` to `a1` (turns, clockwise from the top).
void pie(dk2::ui::Ui& ui, Rect r, std::uint32_t texture, float a0, float a1, std::uint32_t colour) {
    if (a1 <= a0) return;
    const Vec2 c = r.centre();
    const auto at = [&](float turn) {
        const float a = turn * 6.2831853f, dx = std::sin(a), dy = -std::cos(a);
        const float k = 0.5f / std::max(std::abs(dx), std::abs(dy));  // out to the square's edge
        return dk2::ui::Vertex{c.x + dx * k * r.w, c.y + dy * k * r.h, 0.5f + dx * k, 0.5f + dy * k, colour};
    };
    const int steps = std::max(1, int(std::ceil((a1 - a0) * 24)));
    for (int s = 0; s < steps; ++s)
        ui.triangle({{{c.x, c.y, 0.5f, 0.5f, colour}, at(a0 + (a1 - a0) * float(s) / float(steps)), at(a0 + (a1 - a0) * float(s + 1) / float(steps))}}, texture);
}

}  // namespace

Indicators::Indicators() {
    addSource("creatures", [](const Indicators& self, const Context& ctx, std::vector<Indicator>& out) { self.creatures(ctx, out); });
    addSource("defences", [](const Indicators& self, const Context& ctx, std::vector<Indicator>& out) { self.defences(ctx, out); });
}

void Indicators::init(CreatureModels& models) {
    models_ = &models;
    for (int i = 0; i < 6; ++i) petals_[i] = picture("H-0" + std::to_string(i));
    for (int i = 0; i < 10; ++i) levels_[i] = picture(std::string("SL-") + (i < 9 ? "0" : "") + std::to_string(i + 1));
    moods_[0] = picture("SM-Happy");
    moods_[1] = picture("SM-Sad");
    moods_[2] = picture("SM-Angry");
}

std::uint32_t Indicators::texture(const std::string& name) const { return models_ != nullptr && !name.empty() ? models_->textureId(name) : 0u; }
std::uint32_t Indicators::picture(const std::string& name) const { return name.empty() ? 0u : texture("GUI\\moods\\" + name); }

void Indicators::addSource(const std::string& key, Source source) {
    const auto it = std::find_if(sources_.begin(), sources_.end(), [&](const auto& s) { return s.first == key; });
    if (it != sources_.end()) sources_.erase(it);
    if (source) sources_.emplace_back(key, std::move(source));
}

bool Indicators::touched(const Context& ctx, dk2::game::EntityId id, std::int32_t health, bool pointed, bool& flash) const {
    const auto [it, fresh] = memory_.try_emplace(id, Memory{health, 0, 0});
    Memory& m = it->second;
    if (pointed) m.shownUntil = std::max(m.shownUntil, ctx.seconds + kLinger);
    if (!fresh && m.health != health) m.shownUntil = m.flashUntil = ctx.seconds + kLinger;
    m.health = health;
    flash = ctx.seconds < m.flashUntil;
    const auto forced = forced_.find(id);
    return ctx.seconds < m.shownUntil || (forced != forced_.end() && ctx.world.tick <= forced->second);
}

// A creature's flower (0x48E830 when; 0x596EB0 the ring; 0x596410, 0x596590 the ball).
// Not ported (the game has none of them yet): the keeper's right-click Imprison mark, a disguised
// creature's colours, the imp's mana countdown.
void Indicators::creatures(const Context& ctx, std::vector<Indicator>& out) const {
    const dk2::game::World& w = ctx.world;
    const dk2::game::Player* me = w.player(ctx.keeper);
    for (const dk2::game::Creature& c : w.creatures) {
        const bool down = c.down(w.tick);
        if (c.life.health <= 0 && !down) continue;
        if (c.carriedBy != 0 || (me != nullptr && c.id == me->possessing)) continue;
        const int tx = c.position.x / dk2::game::kTile, ty = c.position.y / dk2::game::kTile;
        if (!w.inside(tx, ty) || (ctx.seen != nullptr && *ctx.seen && !(*ctx.seen)(ty * w.width + tx))) continue;
        if (c.owner != ctx.keeper && w.tick < c.effects.invisibleUntil) continue;
        const dk2::game::CreatureStats& s = ctx.sim.stats(c.definition, c.level);
        if (c.owner == ctx.keeper && (s.flags & 0x4000u) != 0) continue;  // the keeper's own Horned Reaper never
        const bool worker = (s.flags & 1u) != 0;
        const int mood = std::min(c.life.mood(s.unhappyPercent), 2);
        const bool low = c.life.health * 6 < s.hp;
        bool flash = false;
        const bool recent = touched(ctx, c.id, c.life.health, c.id == ctx.pointed, flash);
        // Always: the dying, another side's, those in a battle, the unhappy, the badly hurt.
        const bool always = down || c.owner != ctx.keeper || c.inCombat() || mood > 0 || low;
        Indicator i;
        i.closeOnly = ctx.show != Show::Always && !always && !recent;
        const double a = ctx.alpha;
        i.x = float((c.previous.x + (c.position.x - c.previous.x) * a) / dk2::game::kTile);
        i.y = float((c.previous.y + (c.position.y - c.previous.y) * a) / dk2::game::kTile);
        // Over its head, a little higher a level (+0x600 / 10 of a tile's 4096).
        i.z = -1.0f - float(c.position.z + s.height) / dk2::game::kTile - float(c.level) * 0.0375f;
        i.owner = c.owner;
        if (w.tick < c.effects.turncoatUntil) i.alternate = c.effects.turncoatFrom;
        i.health = float(c.life.health) / float(std::max(s.hp, 1));
        i.dying = down;
        i.pulse = low || flash;
        i.id = c.id;
        // The ball takes turns, a third of a second each: its level, then what overrides it, or its
        // work - or, unhappy, its mood and why. A hero's with nothing special is its level alone.
        std::uint32_t turns[3] = {levelBall(c.level), 0, 0};
        int count = 1;
        // A hero the script made an objective (0x597270): what is to be done with it, under its mark.
        static const char* kObjective[] = {"", "SJ-Fighting", "SJ-Prison", "SJ-Torture"};
        std::uint8_t objective = 0;
        if (c.owner == dk2::game::kGoodPlayer)
            for (const auto& mark : w.script.objectiveMarks) if (mark.creature == c.id) objective = std::max<std::uint8_t>(mark.kind, 1);
        if (objective != 0) {
            if (const std::uint32_t todo = picture(kObjective[std::min<std::size_t>(objective, 3)]); todo != 0) turns[count++] = todo;
            i.overlay = picture("Objective");
            i.z -= 128.0f / dk2::game::kTile;
        } else if (const std::uint32_t over = picture(special(c, w.tick, (s.flags & 0x40000u) != 0)); over != 0) turns[count++] = over;
        else if (c.owner == dk2::game::kGoodPlayer) {}
        else if (mood > 0 && !worker) { turns[count++] = moodBall(mood); turns[count++] = picture(reason(c)); }
        else if (const std::uint32_t job = picture(work(c, worker)); job != 0) turns[count++] = job;
        const int turn = int((std::uint64_t(ctx.seconds / kStep) + c.id) % std::uint64_t(count));
        i.ball = turns[turn] != 0 ? turns[turn] : turns[0];
        // The level ball fills with experience towards the next (0x5966B0, 0x48EA40).
        if (turn == 0) i.fill = c.level >= 10 || s.expForNextLevel <= 0 ? 1.0f : std::clamp(float(c.life.experience) / float(s.expForNextLevel), 0.0f, 1.0f);
        out.push_back(std::move(i));
    }
    if (memory_.size() > 4096) memory_.clear();  // ponytail: the dead are forgotten in one sweep
}

// Doors (0x4A6E10) and traps (0x4AA050): another side's always, the keeper's own while pointed at or
// as their health changes. The ring their health, the ball their record's own picture (ArtResource
// at 0x11C: SD-Wooden .., ST-Boulder ..). Their side's colour, steady.
void Indicators::defences(const Context& ctx, std::vector<Indicator>& out) const {
    constexpr std::size_t kFlowerIcon = 0x11C, kDoorHeight = 0x218, kTrapHeight = 0x1C4;
    const dk2::game::World& w = ctx.world;
    const auto add = [&](dk2::game::EntityId id, const dk2::data::Definition* d, dk2::game::PlayerId owner, int x, int y, std::int32_t health,
                         std::int32_t most, std::size_t heightAt, float lift) {
        if (d == nullptr || (ctx.seen != nullptr && *ctx.seen && !(*ctx.seen)(y * w.width + x))) return;
        bool flash = false;
        const bool recent = touched(ctx, id, health, ctx.pointedTile == y * w.width + x, flash);
        if (ctx.show != Show::Always && owner == ctx.keeper && !recent) return;
        Indicator i;
        i.x = float(x) + 0.5f;
        i.y = float(y) + 0.5f;
        const float height = heightAt + 4 <= d->raw.size() ? float(dk2::data::les32(d->raw.data() + heightAt)) / dk2::game::kTile : 1.0f;
        i.z = -1.0f - height - lift;
        i.owner = owner;
        i.shimmer = false;
        i.health = float(health) / float(std::max(most, 1));
        i.ball = kFlowerIcon + 64 <= d->raw.size() ? texture(dk2::data::fixedString(d->raw.data() + kFlowerIcon, 64)) : 0u;
        i.id = id;
        out.push_back(std::move(i));
    };
    for (const dk2::game::Door& door : w.doors) {
        if (door.blueprint || (door.hidden && door.owner != ctx.keeper)) continue;
        const dk2::data::Definition* d = ctx.defs.doors().find(door.definition);
        if (d != nullptr) add(door.id, d, door.owner, door.x, door.y, door.health, dk2::game::DoorRule::from(*d).health, kDoorHeight, door.open ? 1.037f : 0.5f);
    }
    for (const dk2::game::Trap& trap : w.traps) {
        if (trap.blueprint || (trap.hidden && trap.owner != ctx.keeper)) continue;
        const dk2::data::Definition* d = ctx.defs.traps().find(trap.definition);
        if (d == nullptr) continue;
        const dk2::game::TrapRule rule = dk2::game::TrapRule::from(*d);
        if ((rule.flags & 0x20u) != 0 || trap.definition == 16) continue;  // the unseen kinds and the Jack In The Box have none
        add(trap.id, d, trap.owner, trap.x, trap.y, trap.health, rule.health, kTrapHeight, 0.125f);
    }
}

const std::vector<Indicator>& Indicators::collect(const Context& ctx) {
    frame_.clear();
    if (ctx.show != Show::Off)
        for (const auto& [key, source] : sources_) source(*this, ctx, frame_);
    return frame_;
}

void Indicators::draw(dk2::ui::Ui& ui, const Context& ctx, const float* m) {
    if (m == nullptr || ctx.show == Show::Off) return;
    if (ctx.aimed) {  // whatever the rule says of it (the original shows the thing under the crosshair)
        Context all = ctx;
        all.show = Show::Always;
        collect(all);
    } else collect(ctx);
    struct Placed { const Indicator* i; float sx, sy, depth, size, alpha; };
    std::vector<Placed> placed;
    const Vec2 canvas = ui.canvas();
    for (const Indicator& i : frame_) {
        const auto project = [&](float z, float& sx, float& sy) {
            const double cx = double(m[0]) * i.x + double(m[4]) * i.y + double(m[8]) * z + double(m[12]);
            const double cy = double(m[1]) * i.x + double(m[5]) * i.y + double(m[9]) * z + double(m[13]);
            const double cw = double(m[3]) * i.x + double(m[7]) * i.y + double(m[11]) * z + double(m[15]);
            if (!(cw > 1e-4)) return 0.0;  // behind the eye
            sx = float((cx / cw + 1.0) * 0.5) * canvas.x;
            sy = float((1.0 - cy / cw) * 0.5) * canvas.y;
            return cw;
        };
        float sx = 0, sy = 0, tx = 0, ty = 0;
        const double depth = project(i.z, sx, sy);
        if (depth <= 0 || sx < -40 || sy < -40 || sx > canvas.x + 40 || sy > canvas.y + 40) continue;
        // As big as a thing of the world its size looks from here, within what stays readable.
        const float span = project(i.z - kWorldSize, tx, ty) > 0 ? std::abs(ty - sy) : 0.0f;
        const float tile = span / kWorldSize;  // points a tile there
        const float alpha = i.closeOnly && !ctx.aimed ? std::clamp((tile - kCloseFrom) / (kCloseFull - kCloseFrom), 0.0f, 1.0f) : 1.0f;
        if (alpha <= 0) continue;
        placed.push_back({&i, sx, sy, float(depth), std::clamp(span, kMinPoints, kMaxPoints) * i.scale, alpha});
    }
    if (ctx.aimed && !placed.empty()) {
        // NATIVE POLICY: "under the crosshair" is the one nearest the middle, within a tenth of the
        // screen's height; full size (the original halves it).
        const auto off = [&](const Placed& p) { return std::hypot(p.sx - canvas.x / 2, p.sy - p.size / 2 - canvas.y / 2); };
        const Placed nearest = *std::min_element(placed.begin(), placed.end(), [&](const Placed& a, const Placed& b) { return off(a) < off(b); });
        placed.clear();
        if (off(nearest) < canvas.y * 0.1f) placed.push_back(nearest);
    }
    std::sort(placed.begin(), placed.end(), [](const Placed& a, const Placed& b) { return a.depth > b.depth; });  // the nearest on top
    // The colours' beat (0x5956E0): a triangle wave a third of a second long.
    const double beat = ctx.seconds / kStep - std::floor(ctx.seconds / kStep);
    const float wave = float(beat < 0.5 ? beat * 2 : 2 - beat * 2);
    for (const Placed& p : placed) {
        const Indicator& i = *p.i;
        const float size = p.size;
        const bool other = i.alternate != 0 && (std::uint64_t(ctx.seconds / kStep) & 1u) != 0;
        Colour side = flowerColour(other ? i.alternate : i.owner, i.shimmer ? ctx.seconds : -1);
        if (i.pulse && !(i.shimmer && i.owner == dk2::game::kNeutralPlayer)) side = shade(side, wave);
        const std::uint8_t a = std::uint8_t(p.alpha * 255.0f);
        const std::uint32_t bright = colour32(side, a), dull = colour32(shade(side, 0.5f), a);
        const Rect r{p.sx - size / 2, p.sy - size, size, size};  // standing on the point (the original's is centred on it, and smaller)
        if (i.health >= 0) {
            const int petals = ringFrame(i.health, i.dying);
            if (petals_[petals] != 0) ui.image(r, petals_[petals], {0, 0, 1, 1}, bright);
        }
        if (i.ball != 0) {
            if (i.fill < 0 || i.fill >= 1) ui.image(r, i.ball, {0, 0, 1, 1}, bright);
            else {
                pie(ui, r, i.ball, 0, i.fill, bright);
                pie(ui, r, i.ball, i.fill, 1, dull);
            }
        }
        if (i.overlay != 0) ui.image({r.x - size / 2, r.y - size / 2, size * 2, size * 2}, i.overlay, {0, 0, 1, 1}, bright);
        float bx = r.x + size;
        for (const std::uint32_t badge : i.badges) {
            const float b = size * 0.5f;
            if (badge != 0) ui.image({bx, r.y + (size - b) / 2, b, b}, badge, {0, 0, 1, 1}, bright);
            bx += b + 2;
        }
    }
}

}  // namespace native_game
