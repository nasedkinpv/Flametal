#include "UnlockScene.h"
#include "Campaign.h"
#include "Hud.h"
#include "dk2_data/DataFiles.h"
#include "dk2_data/Level.h"
#include "dk2_data/Text.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <utility>

namespace native_game {
namespace {

using dk2::ui::rgba;
constexpr double kPi = 3.14159265358979;
constexpr double kGap = 0.5;  // black after the last one

// The numbers run through the rooms, traps, doors and spells by the alphabet. These are the ones the campaign's
// levels give: what each level's .kwd names is, for every one of them, what the next level newly has to build.
struct Numbered { std::uint8_t number; Unlock unlock; };
constexpr Numbered kUnlocks[] = {
    {1, {"Alarm Trap", "GUI\\Traps\\alarm", 1369}},         {2, {"Barricade", "GUI\\Doors\\barricade", 1366}},
    {3, {"Boulder Trap", "GUI\\Traps\\boulder", 1377}},     {4, {"Braced Door", "GUI\\Doors\\braced", 1373}},
    {5, {"Stone Bridge", "GUI\\Rooms\\Bridge_Stone", 1370}}, {6, {"Wooden Bridge", "GUI\\Rooms\\Bridge_Wooden", 1360}},
    {8, {"Casino", "GUI\\Rooms\\casino", 1371}},            {12, {"Library", "GUI\\Rooms\\dark_library", 1350}},
    {14, {"Fear Trap", "GUI\\Traps\\fear", 1363}},          {15, {"Fireburst Trap", "GUI\\Traps\\fireburst", 1390}},
    {16, {"Freeze Trap", "GUI\\Traps\\freeze", 1381}},      {17, {"Gas Trap", "GUI\\Traps\\gas", 1372}},
    {18, {"Graveyard", "GUI\\Rooms\\graveyard", 1379}},     {19, {"Guard Room", "GUI\\Rooms\\guard_room", 1358}},
    {20, {"Guard Post", "GUI\\Traps\\Guard_Post", 1362}},    {25, {"Lightning Trap", "GUI\\Traps\\lightning", 1386}},
    {26, {"Magic Door", "GUI\\Doors\\magic_door", 1383}},   {27, {"Combat Pit", "GUI\\Rooms\\pit", 1384}},
    {29, {"Prison", "GUI\\Rooms\\prison", 1361}},           {32, {"Secret Door", "GUI\\Doors\\secret_door", 1387}},
    {33, {"Sentry Trap", "GUI\\Traps\\sentry", 1356}},      {35, {"Spike Trap", "GUI\\Traps\\spike", 1375}},
    {36, {"Steel Door", "GUI\\Doors\\steel_door", 1378}},   {39, {"Temple", "GUI\\Rooms\\temple", 1388}},
    {41, {"Torture Chamber", "GUI\\Rooms\\torture", 1364}}, {42, {"Training Room", "GUI\\Rooms\\training", 1351}},
    {43, {"Treasury", "GUI\\Rooms\\Treasury", 1354}},       {44, {"Trigger Trap", "GUI\\Traps\\trigger", 1376}},
    {47, {"Wooden Door", "GUI\\Doors\\wood_door", 1357}},   {48, {"Workshop", "GUI\\Rooms\\workshop", 1355}},
};

}  // namespace

const Unlock* unlockOf(std::uint8_t number) {
    for (const Numbered& u : kUnlocks) if (u.number == number) return &u.unlock;
    return nullptr;
}

std::vector<Unlock> unlocksOf(const dk2::data::DataFiles& files, const std::string& level) {
    std::vector<Unlock> out;
    dk2::data::LevelData data;
    std::string ignored;
    if (campaignNumber(level) == 0 || !data.load(files, level, ignored)) return out;
    constexpr std::size_t kAt = 0x63B3;
    for (std::size_t i = 0; i < 4 && kAt + i < data.info.size(); ++i)
        if (const Unlock* u = unlockOf(data.info[kAt + i])) out.push_back(*u);
    return out;
}

std::unique_ptr<UnlockScene> UnlockScene::open(const dk2::data::DataFiles& files, const std::string& level, Sounds& sounds, const Settings* settings, std::string& error) {
    std::unique_ptr<UnlockScene> s(new UnlockScene(sounds, settings));
    s->level_ = level;
    s->unlocks_ = unlocksOf(files, level);
    if (s->unlocks_.empty()) { error = level + " gives nothing new"; return nullptr; }
    if (!s->models_.init(dk2::data::readAll(files.path("Data/Meshes.WAD")), dk2::data::readAll(files.path("DK2TextureCache/EngineTextures.dir")),
                         dk2::data::readAll(files.path("DK2TextureCache/EngineTextures.dat")), error) ||
        !s->hud_.init(files, s->models_, s->ui_, error)) return nullptr;
    for (const Unlock& u : s->unlocks_) s->textures_.push_back(s->models_.textureId(u.picture));
    const std::vector<std::uint8_t> mb = dk2::data::readAll(files.path("Data/Text/Default/MBToUni.dat")), str = dk2::data::readAll(files.path("Data/Text/Default/Text.str"));
    dk2::data::StringTable text;
    if (text.parse(mb.data(), mb.size(), str.data(), str.size()) && text.size() > 1643) s->foot_ = text[1643];  // Press SPACE to proceed
    return s;
}

// The block, `side` points wide and a fifth as deep, `t` seconds after it set out from (x, y): it turns once
// head over heels and once about its own face, and grows from nothing, all evenly, and then stands.
void UnlockScene::block(std::uint32_t texture, double t, float x, float y, float side) {
    const double part = std::min(t / kTumble, 1.0), turn = 2 * kPi * (part - 1), size = std::min(part * 1.12, 1.0) * side;
    if (size < 1) return;
    using V = std::array<double, 3>;  // right, up, towards the eye
    const double ca = std::cos(turn), sa = std::sin(turn);
    const auto place = [&](V p) {
        p = {p[0] * ca + p[1] * sa, p[1] * ca - p[0] * sa, p[2]};           // about its face
        return V{p[0], p[1] * ca - p[2] * sa, p[1] * sa + p[2] * ca};       // head over heels
    };
    constexpr double kDeep = 0.1, kEye = 4.0;
    // The front's own plane is the screen's once it stands, so that it is drawn exactly `side` wide then.
    const auto project = [&](const V& p) { const double k = size * (kEye - kDeep) / (kEye - p[2]); return dk2::ui::Vec2{float(x + p[0] * k), float(y - p[1] * k)}; };
    struct Face { V normal, u, v; double w, h, off; int kind; };  // kind: 0 the front, 1 the back, 2 a side
    const Face faces[6] = {
        {{0, 0, 1}, {1, 0, 0}, {0, 1, 0}, 1, 1, kDeep, 0},   {{0, 0, -1}, {-1, 0, 0}, {0, 1, 0}, 1, 1, kDeep, 1},
        {{0, 1, 0}, {1, 0, 0}, {0, 0, -1}, 1, 2 * kDeep, 0.5, 2}, {{0, -1, 0}, {1, 0, 0}, {0, 0, 1}, 1, 2 * kDeep, 0.5, 2},
        {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}, 1, 2 * kDeep, 0.5, 2},  {{-1, 0, 0}, {0, -1, 0}, {0, 0, 1}, 1, 2 * kDeep, 0.5, 2}};
    const auto shade = [](double grey, double light) {
        const auto c = [&](double tint) { return std::uint8_t(std::clamp(grey * light * tint, 0.0, 255.0)); };
        return rgba(c(0.96), c(1.0), c(1.02));
    };
    for (const Face& f : faces) {
        const auto at = [&](double a, double b) {  // a to the right and b up on the face, -1/2..1/2
            V p;
            for (int i = 0; i < 3; ++i) p[std::size_t(i)] = f.normal[std::size_t(i)] * f.off + f.u[std::size_t(i)] * a * f.w + f.v[std::size_t(i)] * b * f.h;
            return place(p);
        };
        const V n = place(f.normal), mid = at(0, 0);
        if (n[0] * (0 - mid[0]) + n[1] * (0 - mid[1]) + n[2] * (kEye - mid[2]) <= 0) continue;  // it faces away
        const double light = 0.62 + 0.38 * std::max(0.0, n[2] * 0.8 + n[1] * 0.6);
        const auto piece = [&](double a0, double b0, double a1, double b1, std::uint32_t tex, std::uint32_t colour) {
            const auto corner = [&](double a, double b) {
                const dk2::ui::Vec2 p = project(at(a, b));
                return dk2::ui::Vertex{p.x, p.y, float(a + 0.5), float(0.5 - b), colour};
            };
            const dk2::ui::Vertex q[4] = {corner(a0, b1), corner(a1, b1), corner(a1, b0), corner(a0, b0)};
            ui_.triangle({q[0], q[1], q[2]}, tex);
            ui_.triangle({q[0], q[2], q[3]}, tex);
        };
        if (f.kind == 0 && texture != 0) {
            constexpr int kCells = 8;  // (each piece's picture is laid flat: enough of them and it bends with the block)
            for (int i = 0; i < kCells; ++i)
                for (int j = 0; j < kCells; ++j)
                    piece(double(i) / kCells - 0.5, double(j) / kCells - 0.5, double(i + 1) / kCells - 0.5, double(j + 1) / kCells - 0.5, texture, shade(255, part >= 1 ? 1.0 : light));
        } else if (f.kind == 2) {  // a grey edge, its middle the lighter
            piece(-0.5, -0.5, 0.5, 0.5, 0, shade(120, light));
            piece(-0.5, -0.5, 0.5, -0.28, 0, shade(88, light));
            piece(-0.5, 0.28, 0.5, 0.5, 0, shade(88, light));
        } else {  // the back: a rim, and four dark panes
            piece(-0.5, -0.5, 0.5, 0.5, 0, shade(70, light));
            piece(-0.42, -0.42, 0.42, 0.42, 0, shade(48, light));
            for (int i = 0; i < 2; ++i)
                for (int j = 0; j < 2; ++j) piece(i ? 0.012 : -0.41, j ? 0.012 : -0.41, i ? 0.41 : -0.012, j ? 0.41 : -0.012, 0, shade(26, light));
        }
    }
}

// The sparks it sheds on its way: each leaves an edge at a moment of its own, drifts outward and is gone within
// a quarter of a second; the last of them, shed as it comes to rest, burn red.
void UnlockScene::sparks(double t, std::uint32_t seed, float x, float y, float side) {
    std::uint32_t r = seed * 2654435761u + 12345u;
    const auto next = [&] { r = r * 1664525u + 1013904223u; return double(r >> 8) / double(1u << 24); };
    for (int i = 0; i < 150; ++i) {
        const double born = 0.03 + next() * (kTumble + 0.02), way = next() * 2 * kPi, reach = 0.42 + next() * 0.3, life = 0.12 + next() * 0.2, drift = 0.1 + next() * 0.5, big = 0.5 + next();
        const double age = t - born;
        if (age < 0 || age > life) continue;
        const double grown = std::min(born / kTumble * 1.12, 1.0) * side, out = grown * (reach + drift * age);
        const double flat = 0.35 + 0.65 * std::abs(std::cos(2 * kPi * born / kTumble));  // as flat as the block then stood
        const float s = float(std::max(1.0, side * 0.011 * big)), px = float(x + std::cos(way) * out), py = float(y + std::sin(way) * out * flat);
        const std::uint8_t a = std::uint8_t(230 * (1 - age / life));
        ui_.fill({px - s / 2, py - s / 2, s, s}, born > kTumble - 0.04 ? rgba(210, 70, 50, a) : rgba(110, 235, 200, a));
    }
}

bool UnlockScene::frame(const DK2MInputState& input, double now, std::uint32_t viewW, std::uint32_t viewH, float density, GameSession::Frame& out) {
    const bool begin = std::exchange(ready_, true);  // (the frame it was loaded in is black: the loading is not its time)
    if (begin && shown_ < 0) {
        shown_ = 0;
        began_ = now;
        press_.begin(input, now);
        std::fprintf(stderr, "NATIVE_UNLOCKS %s: %zu\n", level_.c_str(), unlocks_.size());
    }
    if (shown_ >= 0 && press_.pressed(input, now)) press_.end();
    const int count = int(unlocks_.size());
    if (shown_ >= 0 && shown_ < count && !press_.ended()) {
        const bool last = shown_ + 1 == count;
        const double t = now - began_;
        if (named_ && said_ != 0 && spokenAt_ < 0 && (sounds_.spokenDone() >= said_ || t > kLongest)) spokenAt_ = now;
        // As in the original the next comes as the narrator ends; unheard, each has its time.
        if (said_ != 0 ? spokenAt_ >= 0 && now - spokenAt_ >= kPause : t >= (last ? kLast : kEach)) {
            ++shown_;
            began_ = now;
            named_ = false;
            said_ = 0;
            spokenAt_ = -1;
        }
    }
    if (shown_ >= count && now - began_ >= kGap) press_.end();
    if (press_.over(input, now)) {
        sounds_.clearSpeech();
        return false;
    }

    const float scale = interfaceScale(viewH, settings_);
    ui_.setTextDensity(density);
    ui_.begin({float(viewW) / scale, float(viewH) / scale}, scale, {}, {});
    if (shown_ >= 0 && !press_.ended()) {
        const dk2::ui::Vec2 c = ui_.canvas();
        if (shown_ < count) {
            const double t = now - began_;
            const Unlock& u = unlocks_[std::size_t(shown_)];
            const float side = std::min(c.y * 0.4f, c.x * 0.6f), x = c.x / 2, y = c.y * 0.415f;
            block(textures_[std::size_t(shown_)], t, x, y, side);
            sparks(t, std::uint32_t(shown_ + 1), x, y, side);
            if (!named_ && t >= kTumble) {
                named_ = true;
                said_ = sounds_.advisor(std::uint32_t(u.line));
                std::fprintf(stderr, "NATIVE_UNLOCK %s\n", u.name);
            }
        }
        constexpr float kFoot = 17;
        ui_.text({(c.x - ui_.textWidth(foot_, kFoot)) / 2, c.y * 0.955f - kFoot / 2}, foot_, kFoot, rgba(230, 230, 230));
    }
    ui_.end();
    sounds_.updateSpeech();

    bytes_.clear();
    std::uint32_t commands = 0;
    if (!std::exchange(sent_, true)) {  // once: the core keeps them
        bytes_ = models_.textureCommands();
        commands = models_.textureCommandCount();
    }
    writeUi(ui_.draw(), bytes_, commands);
    emptyFrame(viewW, viewH, out);
    out.bytes = bytes_.data();
    out.size = bytes_.size();
    out.commands = commands;
    return true;
}

}  // namespace native_game
