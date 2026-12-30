#include "Hud.h"
#include "HudStyle.h"
#include "MinimapView.h"
#include "dk2_ui/Widgets.h"

#include "dk2_game/Defences.h"
#include "dk2_game/Rules.h"
#include "dk2_game/Spells.h"
#include "dk2_game/systems/CreaturesSystems.h"
#include "dk2_render/FrameProtocol.h"
#include "CreatureModels.h"
#include "dk2_archive/WadResource.h"

#include <lodepng.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <set>

namespace native_game {
namespace {

using dk2::ui::Rect;
using dk2::ui::rgba;
using namespace hud_style;

using dk2::data::readAll;

constexpr int kMapScale = 3;                       // minimap pixels a tile
constexpr std::uint32_t kMinimapTexture = 98001u;  // above the shadow masks (Shadows.h)

template <class T> void put(std::vector<std::uint8_t>& out, const T& v) {
    const auto* p = reinterpret_cast<const std::uint8_t*>(&v);
    out.insert(out.end(), p, p + sizeof v);
}

}  // namespace

// Two entries of an archive (here a copy in memory) under one name are refused by the lookup as ambiguous
// (FrontEnd.WAD: Cancel.png, the menus' cross and the parchment's): the later ones' names are struck out.
static void firstOfEachName(std::vector<std::uint8_t>& wad) {
    const auto word = [&](std::size_t at) { std::uint32_t v = 0; std::memcpy(&v, wad.data() + at, 4); return std::size_t(v); };
    constexpr std::size_t kCount = 0x48, kEntries = 0x58, kEntry = 40;
    if (wad.size() < kEntries) return;
    std::set<std::string> seen;
    for (std::size_t i = 0, n = word(kCount); i < n && kEntries + (i + 1) * kEntry <= wad.size(); ++i) {
        const std::size_t name = word(kEntries + i * kEntry + 4), length = word(kEntries + i * kEntry + 8);
        if (length == 0 || name > wad.size() || length > wad.size() - name) return;
        if (!seen.insert(std::string(wad.begin() + std::ptrdiff_t(name), wad.begin() + std::ptrdiff_t(name + length))).second) wad[name] = '?';
    }
}

bool Hud::init(const dk2::data::DataFiles& files, CreatureModels& models, dk2::ui::Ui& ui, std::string& error) {
    models_ = &models;
    files_ = &files;
    const std::vector<std::uint8_t> mb = readAll(text("MBToUni.dat")), str = readAll(text("Text.str"));
    if (!text_.parse(mb.data(), mb.size(), str.data(), str.size())) { error = "unreadable " + text("Text.str"); return false; }
    const std::vector<std::uint8_t> speech = readAll(text("Speech.str"));
    speech_.parse(mb.data(), mb.size(), speech.data(), speech.size());
    for (const int size : {10, 14, 20, 28, 36}) {
        const std::vector<std::uint8_t> bytes = readAll(text("FONT_INGAME" + std::to_string(size) + ".bf4"));
        dk2::data::Font font;
        if (!font.parse(bytes.data(), bytes.size())) { error = "unreadable font FONT_INGAME" + std::to_string(size); return false; }
        std::vector<std::uint8_t> bgra;
        std::uint16_t w = 0, h = 0;
        dk2::ui::FontFace face = dk2::ui::FontFace::pack(font, bgra, w, h);
        face.texture = models.addTexture("ui font " + std::to_string(size), w, h, bgra);
        ui.addFont(std::move(face));
    }
    {
        static const char* kIcons[3] = {"info", "creature", "fight"};
        for (int i = 0; i < 3; ++i)
            for (int f = 0; f < 3; ++f)
                eventIcons_[i][f] = models.textureId(std::string("gui\\tabs\\messages\\mt-") + kIcons[i] + "-0" + std::to_string(f));
        gotoIcon_ = models.textureId("gui\\tabs\\messages\\mt-goto-00");
        exitIcon_ = models.textureId("gui\\tabs\\messages\\mt-exit-00");
        for (int f = 0; f < 4; ++f) {
            fightIcons_[f] = models.textureId("gui\\icons\\a-fight-0" + std::to_string(f));
            alarmIcons_[f] = models.textureId("gui\\icons\\a-alarm-0" + std::to_string(f));
        }
        ctaIcons_[0] = models.textureId("gui\\spells\\call_to_arms-kill");
        ctaIcons_[1] = models.textureId("gui\\spells\\call_to_arms-kill-2");
    }
    // The panels' slate is made here, not the game's gui\Windows\Panel-BG: that picture is one row of the
    // original's panel (light at its top, dark at its foot, and an HD pack's does not even meet itself
    // across), so laid as tiles it showed bands and seams. This one repeats without a seam at any size.
    stoneTexture() = models.addTexture("ui slate", 256, 256, dk2::ui::Ui::slate(256, rgba(37, 34, 36)));  // drawn tinted 150/255: the slate's colour on the screen
    dk2::ui::Theme::stone() = stoneTexture();  // the menus' panels, of the same slate
    if (const char* f = std::getenv("DK2_HUD_FLASH")) std::sscanf(f, "%d:%d", &flash_.type, &flash_.id);  // a button flashing from the start, as a script's FLASH_BUTTON (captures): 1:<room id>, 5:<spell id>
    if (const char* open = std::getenv("DK2_HUD_TAB")) tab_ = open;  // the tab open at the start (captures): creatures, rooms, spells, workshop, a mod's
    goldIcon_ = models.textureId("Icon-Gold");
    for (int d = 0; d < 10; ++d) digitIcons_[d] = models.textureId("gui\\icons\\i-" + std::to_string(d));
    digitIcons_[10] = models.textureId("gui\\icons\\i-colon");
    digitIcons_[11] = models.textureId("gui\\icons\\i--");
    manaIcon_ = models.textureId("gui\\icons\\info\\Mana");
    viewSwitch_ = models.textureId("gui\\tabs\\t-creature_panel");
    indicators_.init(models);
    sellIcon_ = models.textureId("gui\\tabs\\T-Sell");
    objectiveIcon_ = models.textureId("gui\\tabs\\messages\\mt-objective-00");
    // The front end's art (Data/FrontEnd.WAD: the backdrops, the logo, the levels' shots) by its
    // file name, for the screens that ask (Ui::needPictures); the archive is read while they load.
    ui.loadPictures = [files = &files, models = &models](const std::vector<std::string>& names) {
        std::vector<dk2::ui::Ui::Picture> out(names.size());
        std::vector<std::uint8_t> wad = readAll(files->path("Data/FrontEnd.WAD"));
        firstOfEachName(wad);
        // A folder's first entry carries the folder's name, the rest only their own.
        static const char* kFolders[] = {"", "2d-BG\\", "Obj_Shots\\", "Buttons\\", "BG_Tiles\\", "TitleScreen\\", "Mov_Shots\\"};
        for (std::size_t i = 0; i < names.size(); ++i) {
            if (names[i].rfind("map:", 0) == 0) {  // a map's own picture, as the original's map screen has it: 24-bit, its rows from the bottom
                const std::vector<std::uint8_t> bmp = readAll(files->path("Data/editor/maps/Thumbnails/" + names[i].substr(4) + "144.bmp"));
                if (bmp.size() < 54 || bmp[0] != 'B' || bmp[1] != 'M') continue;
                const std::size_t from = dk2::data::le32(bmp.data() + 10), w = dk2::data::le32(bmp.data() + 18), h = dk2::data::le32(bmp.data() + 22);
                const std::size_t stride = (w * 3 + 3) / 4 * 4;
                if (w == 0 || h == 0 || w > 1024 || h > 1024 || dk2::data::le16(bmp.data() + 28) != 24 || dk2::data::le32(bmp.data() + 30) != 0 ||
                    from > bmp.size() || bmp.size() - from < stride * h) continue;
                std::vector<std::uint8_t> bgra(w * h * 4, 0xFF);
                for (std::size_t y = 0; y < h; ++y)
                    for (std::size_t x = 0; x < w; ++x) std::memcpy(&bgra[(y * w + x) * 4], &bmp[from + (h - 1 - y) * stride + x * 3], 3);
                out[i] = {models->addTexture("front end " + names[i], std::uint16_t(w), std::uint16_t(h), bgra), float(w), float(h)};
                continue;
            }
            for (const char* folder : kFolders) {
                const std::string name = folder + names[i];
                const auto r = dk2::native_archive::acquireWadResource(wad.data(), wad.size(), name.c_str(), name.size(), 16u << 20);
                if (r.status != dk2::native_archive::WadResourceStatus::Acquired) continue;
                unsigned char* rgba = nullptr;
                unsigned w = 0, h = 0;
                if (lodepng_decode32(&rgba, &w, &h, r.resource.bytes.data(), r.resource.bytes.size()) != 0) break;
                std::vector<std::uint8_t> bgra(rgba, rgba + std::size_t(w) * h * 4);
                std::free(rgba);
                for (std::size_t p = 0; p < bgra.size(); p += 4) std::swap(bgra[p], bgra[p + 2]);
                if (w > 0 && h > 0 && w <= 4096 && h <= 4096)
                    out[i] = {models->addTexture("front end " + names[i], std::uint16_t(w), std::uint16_t(h), bgra), float(w), float(h)};
                break;
            }
        }
        return out;
    };
    return true;
}

std::string Hud::levelTitle(const dk2::data::DataFiles& files, const std::string& level) {
    std::string name = level;
    for (char& c : name) c = char(std::toupper(static_cast<unsigned char>(c)));
    struct Set { const char* prefix; const char* file; const char* shown; };
    static constexpr Set kSets[] = {{"LEVEL", "LEVEL", "Level "}, {"SECRET", "LEVELS", "Secret Level "}, {"MPD", "LEVELMPD", "My Pet Dungeon "}};
    for (const Set& set : kSets) {
        const std::size_t n = std::strlen(set.prefix);
        if (name.compare(0, n, set.prefix) != 0 || name.size() == n || !std::isdigit(static_cast<unsigned char>(name[n]))) continue;
        const std::string dir = "Data/Text/Default/", number = name.substr(n);
        const std::vector<std::uint8_t> mb = readAll(files.path(dir + "MBToUni.dat")),
                                        str = readAll(files.path(dir + set.file + number + "_BRIEFING.str"));
        dk2::data::StringTable briefing;
        if (!briefing.parse(mb.data(), mb.size(), str.data(), str.size()) || briefing[1].empty()) return {};
        std::string shown = number;
        for (char& c : shown) c = char(std::tolower(static_cast<unsigned char>(c)));
        return set.shown + shown + " - " + briefing[1];
    }
    return {};
}

std::vector<std::string> Hud::briefing(const dk2::data::DataFiles& files, const std::string& level) {
    std::string name = level;
    for (char& c : name) c = char(std::toupper(static_cast<unsigned char>(c)));
    if (name.rfind("MPD", 0) == 0) name = "LEVEL" + name;
    else if (name.rfind("SECRET", 0) == 0) name = "LEVELS" + name.substr(6);  // Secret1's is LEVELS1_BRIEFING.str
    const std::string dir = "Data/Text/Default/";
    const std::vector<std::uint8_t> mb = readAll(files.path(dir + "MBToUni.dat")), str = readAll(files.path(dir + name + "_BRIEFING.str"));
    dk2::data::StringTable table;
    std::vector<std::string> out;
    if (str.empty() || !table.parse(mb.data(), mb.size(), str.data(), str.size())) return out;
    for (std::size_t i = 0; i < table.size(); ++i) out.push_back(table[std::uint32_t(i)]);
    return out;
}

void Hud::loadLevelText(const std::string& level) {
    std::string name = level;
    for (char& c : name) c = char(std::toupper(static_cast<unsigned char>(c)));
    // My Pet Dungeon levels share MYPETDUNGEON.str, and keep their objectives in LEVELMPDn_BRIEFING.str.
    const bool pet = name.rfind("MPD", 0) == 0;
    const std::vector<std::uint8_t> mb = readAll(text("MBToUni.dat")), str = readAll(text(pet ? std::string("MYPETDUNGEON.str") : name + ".str"));
    if (!levelText_.parse(mb.data(), mb.size(), str.data(), str.size()))
        std::fprintf(stderr, "NATIVE_HUD no level text %s.str\n", name.c_str());
    // Secret1's is LEVELS1_BRIEFING.str.
    const std::string briefed = pet ? "LEVEL" + name : name.rfind("SECRET", 0) == 0 ? "LEVELS" + name.substr(6) : name;
    const std::vector<std::uint8_t> brief = readAll(text(briefed + "_BRIEFING.str"));
    if (!briefing_.parse(mb.data(), mb.size(), brief.data(), brief.size()))
        std::fprintf(stderr, "NATIVE_HUD no briefing %s_BRIEFING.str\n", briefed.c_str());
}

// g_interfaceCursorArr (0x68F638, 0x34 a record): name, frames, frame
// width and height, hotspot x and y in the art's pixels, frames a second.
// The original draws the art scaled by the screen over 640x480.
namespace {

// The hand's art made fit to draw large. The original's strips are 640x480-era pictures whose
// transparent texels are pure green: filtered, that green came out as a fringe round the hand, and
// stretched three and more times its texels were a blur. So each frame is enlarged `scale` times
// (Catmull-Rom on premultiplied colour: no green enters, and no frame bleeds into the next), its
// edge drawn tight again, and every transparent texel given its opaque neighbours' colour, so
// whatever filter the host draws with finds only the hand's own colours at its edge.
std::vector<std::uint8_t> refineHand(const std::vector<std::uint8_t>& bgra, int w, int frameH, int frames, int scale) {
    const int W = w * scale, FH = frameH * scale;
    std::vector<std::uint8_t> out(std::size_t(W) * FH * frames * 4, 0);
    const auto weight = [](float t, float k[4]) {  // Catmull-Rom
        k[0] = ((-t + 2) * t - 1) * t / 2;
        k[1] = ((3 * t - 5) * t * t + 2) / 2;
        k[2] = ((-3 * t + 4) * t + 1) * t / 2;
        k[3] = (t - 1) * t * t / 2;
    };
    std::vector<float> src(std::size_t(w) * frameH * 4), mid(std::size_t(W) * frameH * 4);
    for (int f = 0; f < frames; ++f) {
        for (int i = 0; i < w * frameH; ++i) {  // premultiplied
            const std::uint8_t* p = &bgra[(std::size_t(f) * frameH * w + std::size_t(i)) * 4];
            const float a = p[3] / 255.0f;
            for (int c = 0; c < 3; ++c) src[std::size_t(i) * 4 + c] = p[c] / 255.0f * a;
            src[std::size_t(i) * 4 + 3] = a;
        }
        for (int y = 0; y < frameH; ++y)  // across
            for (int X = 0; X < W; ++X) {
                const float sx = (float(X) + 0.5f) / float(scale) - 0.5f;
                const int x0 = int(std::floor(sx));
                float k[4];
                weight(sx - float(x0), k);
                float v[4] = {0, 0, 0, 0};
                for (int t = 0; t < 4; ++t) {
                    const int x = std::clamp(x0 - 1 + t, 0, w - 1);
                    for (int c = 0; c < 4; ++c) v[c] += src[(std::size_t(y) * w + x) * 4 + c] * k[t];
                }
                for (int c = 0; c < 4; ++c) mid[(std::size_t(y) * W + X) * 4 + c] = v[c];
            }
        for (int Y = 0; Y < FH; ++Y) {  // down
            const float sy = (float(Y) + 0.5f) / float(scale) - 0.5f;
            const int y0 = int(std::floor(sy));
            float k[4];
            weight(sy - float(y0), k);
            for (int X = 0; X < W; ++X) {
                float v[4] = {0, 0, 0, 0};
                for (int t = 0; t < 4; ++t) {
                    const int y = std::clamp(y0 - 1 + t, 0, frameH - 1);
                    for (int c = 0; c < 4; ++c) v[c] += mid[(std::size_t(y) * W + X) * 4 + c] * k[t];
                }
                // The edge, spread over `scale` texels by the enlarging, drawn in about one and a half again.
                const float a = std::clamp(v[3], 0.0f, 1.0f), tight = scale > 1 ? std::clamp((a - 0.5f) * 2.0f + 0.5f, 0.0f, 1.0f) : a;
                std::uint8_t* p = &out[((std::size_t(f) * FH + Y) * W + X) * 4];
                if (a > 1.0f / 255 && tight > 0)
                    for (int c = 0; c < 3; ++c) p[c] = std::uint8_t(std::clamp(v[c] / a, 0.0f, 1.0f) * 255.0f + 0.5f);
                p[3] = std::uint8_t(tight * 255.0f + 0.5f);
            }
        }
        // The hand's colour out into the transparent texels beside it, two texels deep.
        std::uint8_t* frame = &out[std::size_t(f) * FH * W * 4];
        std::vector<std::uint8_t> has(std::size_t(W) * FH);  // texels whose colour is the hand's
        for (std::size_t i = 0; i < has.size(); ++i) has[i] = frame[i * 4 + 3] != 0;
        for (int pass = 0; pass < 2; ++pass) {
            std::vector<std::size_t> found;
            for (int y = 0; y < FH; ++y)
                for (int x = 0; x < W; ++x) {
                    const std::size_t i = std::size_t(y) * W + x;
                    if (has[i]) continue;
                    int n = 0, sum[3] = {0, 0, 0};
                    for (int dy = -1; dy <= 1; ++dy)
                        for (int dx = -1; dx <= 1; ++dx) {
                            const int nx = x + dx, ny = y + dy;
                            if (nx < 0 || ny < 0 || nx >= W || ny >= FH || has[std::size_t(ny) * W + nx] != 1) continue;
                            for (int c = 0; c < 3; ++c) sum[c] += frame[(std::size_t(ny) * W + nx) * 4 + c];
                            ++n;
                        }
                    if (n == 0) continue;
                    for (int c = 0; c < 3; ++c) frame[i * 4 + std::size_t(c)] = std::uint8_t(sum[c] / n);
                    found.push_back(i);
                    has[i] = 2;  // not a source for its neighbours within this pass
                }
            for (const std::size_t i : found) has[i] = 1;
        }
    }
    return out;
}

}  // namespace

void Hud::loadCursors() {
    const std::string path = files_->path("Data/Sprite.WAD");
    struct Art { Hand hand; const char* name; int frames, w, h, hotX, hotY, fps; };
    static constexpr Art kArt[] = {
        {Hand::Point, "Point.png", 41, 82, 53, 2, 17, 30},          {Hand::Idle, "Idle.png", 1, 83, 39, 2, 4, 1},
        {Hand::PickAxe, "PickAxeHold.png", 1, 84, 86, 4, 51, 1},    {Hand::PickAxeTag, "PickAxeTag.png", 1, 88, 65, 7, 30, 1},
        {Hand::HoldThing, "HoldThing.png", 1, 74, 70, 8, 42, 1},    {Hand::DropThing, "DropThing.png", 14, 88, 103, 2, 64, 30},
        {Hand::HoldGold, "HoldGold.png", 1, 63, 43, -18, 7, 1},     {Hand::DropGold, "DropGold.png", 16, 87, 95, 5, 59, 30},
        {Hand::Slap, "Slap.png", 15, 126, 99, 2, 64, 30},           {Hand::SpellCast, "SpellCast.png", 12, 87, 104, 1, 65, 30},
        {Hand::Possess, "SpellPossess.png", 6, 64, 64, 32, 32, 15},
    };
    const std::vector<std::uint8_t> wad = readAll(path);
    int loaded = 0, finer = 0;
    for (const Art& a : kArt) {
        // A mod's or a pack's own hand first - Data/Cursors/<name>, the same strip of frames drawn
        // any whole number of times finer, or its first frame alone (the hand then holds still: a
        // redrawn hand seldom has every frame of the pointing one) - else the game's (Data/Sprite.WAD).
        std::vector<std::uint8_t> png = readAll(files_->path(std::string("Data/Cursors/") + a.name));
        const bool own = !png.empty();
        if (!own) {
            auto r = dk2::native_archive::acquireWadResource(wad.data(), wad.size(), a.name, std::strlen(a.name), 16u << 20);
            if (r.status != dk2::native_archive::WadResourceStatus::Acquired) continue;
            png = std::move(r.resource.bytes);
        }
        unsigned char* rgba = nullptr;
        unsigned w = 0, h = 0;
        if (lodepng_decode32(&rgba, &w, &h, png.data(), png.size()) != 0) continue;
        std::vector<std::uint8_t> bgra(rgba, rgba + std::size_t(w) * h * 4);
        std::free(rgba);
        for (std::size_t i = 0; i < bgra.size(); i += 4) std::swap(bgra[i], bgra[i + 2]);
        // The game's colour key: one of its strips (the possession ring) has no alpha at all - its
        // background is opaque pure green, which the original keys out (it was drawn as a green square).
        if (!own)
            for (std::size_t i = 0; i < bgra.size(); i += 4)
                if (bgra[i] == 0 && bgra[i + 1] == 255 && bgra[i + 2] == 0) bgra[i + 3] = 0;
        // Texels a pixel of the art: 1 for the game's; a finer picture must be the strip's shape exactly.
        const int texels = own ? int(w) / a.w : 1;
        const bool still = own && texels >= 1 && int(h) == a.h * texels && a.frames > 1 && a.hand == Hand::Point;
        const int frames = still ? 1 : a.frames;
        if (own && (texels < 1 || int(w) != a.w * texels || int(h) < frames * a.h * texels || w > 8192 || h > 8192)) continue;
        if (int(h) < frames * a.h * texels) continue;
        if (own) {
            ++finer;
        } else if (int(w) != a.w) {
            continue;
        }
        // NATIVE POLICY: the table's hot spots (2,17 on an animated pointing hand,
        // 4,51 on the pick) do not sit on the finger or pick as we draw the art,
        // so clicks landed beside what was pointed at. For the pointing and
        // digging hands the hot spot is the art's own tip: its leftmost opaque
        // column (they all point left), at that column's middle - the first
        // frame's, for every frame: a tip per frame made the hand jump about the
        // pointer as its fingers moved; one tip lets it sway round it, as the original's.
        std::vector<std::pair<float, float>> tips;
        if (a.hand == Hand::Point || a.hand == Hand::Idle || a.hand == Hand::PickAxe || a.hand == Hand::PickAxeTag)
            for (int f = 0; f < frames; ++f) {
                int left = a.w * texels;
                float sumY = 0, n = 0;
                for (int y = 0; y < a.h * texels; ++y)
                    for (int x = 0; x < int(w); ++x)
                        if (bgra[(std::size_t(f * a.h * texels + y) * w + std::size_t(x)) * 4 + 3] > 128) {
                            if (x < left - 1) { left = x; sumY = 0; n = 0; }
                            if (x <= left + 1) { sumY += float(y); ++n; }
                            break;
                        }
                tips.push_back(n > 0 ? std::pair{float(left) / float(texels), sumY / n / float(texels)} : std::pair{float(a.hotX), float(a.hotY)});
            }
        for (auto& tip : tips) tip = tips.front();
        // The game's art three times as fine (a frame's 82 pixels to the 246 a Retina screen draws
        // them over); a finer picture only cleaned at its edge. The tallest strip stays under the
        // 8192 texels every host's textures may be.
        const int scale = own ? 1 : 3;
        bgra.resize(std::size_t(w) * std::size_t(frames * a.h * texels) * 4);
        const std::vector<std::uint8_t> fine = refineHand(bgra, int(w), a.h * texels, frames, scale);
        const int texelsW = int(w) * scale, texelsH = frames * a.h * texels * scale;
        cursors_[int(a.hand)] = {models_->addTexture(std::string("cursor ") + a.name, std::uint16_t(texelsW), std::uint16_t(texelsH), fine),
                                 frames, a.w, a.h, a.hotX, a.hotY, a.fps, std::move(tips), texelsW, texelsH};
        ++loaded;
    }
    std::fprintf(stderr, "NATIVE_HUD cursors %d of %zu%s\n", loaded, std::size(kArt), finer ? " (a mod's own among them)" : "");
}

void Hud::cursor(dk2::ui::Ui& ui, const Input& in) {
    if (!in.showCursor || ui.pointer().x < 0) return;
    Hand hand = in.hand;
    int frame = 0;
    if (oneShot_ != Hand::Count) {
        const Cursor& c = cursors_[int(oneShot_)];
        const int f = int((in.seconds - oneShotFrom_) * c.fps);
        if (f < c.frames) { hand = oneShot_; frame = std::max(f, 0); } else oneShot_ = Hand::Count;
    } else if (cursors_[int(hand)].frames > 1 && (hand == Hand::Point || hand == Hand::Possess)) {
        frame = int(in.seconds * cursors_[int(hand)].fps) % cursors_[int(hand)].frames;
    }
    drawHand(ui, hand, frame);
    heldTag(ui, in);
}

// Beside the hand, what it holds: a small picture of each kind with how many, and gold's amount.
// NATIVE POLICY: ours; over the interface the creature in the fingers is hidden behind the panel.
void Hud::heldTag(dk2::ui::Ui& ui, const Input& in) {
    const dk2::game::Player* me = in.world.player(in.keeper);
    if (me == nullptr || (me->hand.empty() && me->heldObjects.empty())) return;
    struct Held { std::uint32_t icon = 0; int count = 0; std::uint16_t kind = 0; };
    std::vector<Held> held;
    const auto icon = [&](const dk2::data::Definition* d, std::size_t at) {
        return d != nullptr && d->raw.size() >= at + 64 ? models_->textureId(dk2::data::fixedString(d->raw.data() + at, 64)) : 0u;
    };
    for (auto c = me->hand.rbegin(); c != me->hand.rend(); ++c) {  // the last picked up first: the next to go down
        const auto same = std::find_if(held.begin(), held.end(), [&](const Held& h) { return h.kind == c->definition; });
        if (same != held.end()) { ++same->count; continue; }
        held.push_back({icon(in.defs.creatures().find(c->definition), kCreatureIcon), 1, c->definition});
    }
    std::int64_t gold = 0;
    int food = 0;
    for (const dk2::game::Object& o : me->heldObjects) {
        if (o.gold > 0) gold += o.gold;
        else ++food;
    }
    constexpr float kSide = 32, kSmall = 18;
    struct Cell { std::uint32_t icon; std::string words; bool framed; };
    std::vector<Cell> cells;
    if (gold > 0) cells.push_back({goldIcon_, std::to_string(gold), false});
    if (food > 0) cells.push_back({icon(in.defs.rooms().find(in.sim.balance().hatcheryRoom), 32), std::to_string(food), true});
    for (const Held& h : held) cells.push_back({h.icon, std::to_string(h.count), true});
    float width = kPad;
    for (const Cell& c : cells) width += kSide + 4 + ui.textWidth(c.words, kSmall) + kPad + 2;
    // Under the hand and to its right, clear of what hangs from the fingers; kept on the screen.
    const float k = handScale(ui);
    const dk2::ui::Vec2 at = ui.pointer(), size = ui.canvas();
    Rect box{at.x + 34 * k, at.y + 34 * k, width, kSide + 2 * kPad};
    box.x = std::clamp(box.x, 0.0f, std::max(0.0f, size.x - box.w - kMargin));
    if (box.y + box.h > size.y - kMargin) box.y = std::max(0.0f, at.y - 48 * k - box.h);
    plate(ui, box);
    float x = box.x + kPad;
    for (const Cell& c : cells) {
        const Rect picture{x, box.y + kPad, kSide, kSide};
        if (c.framed) framed(ui, picture, c.icon, !models_->modPicture(c.icon));
        else ui.image(picture, c.icon);
        x += kSide + 4;
        ui.text({x, box.y + (box.h - kSmall) / 2}, c.words, kSmall, c.framed ? ink::textLit : ink::number);
        x += ui.textWidth(c.words, kSmall) + kPad + 2;
    }
}

void Hud::pointer(dk2::ui::Ui& ui, double seconds) {
    if (ui.pointer().x < 0) return;
    const Cursor& c = cursors_[int(Hand::Point)];
    drawHand(ui, Hand::Point, c.frames > 1 ? int(seconds * c.fps) % c.frames : 0);
}

// Points a pixel of the hand's art. The original draws it the screen's height over 480 times its
// size; here that, taken to a whole number of frame pixels a pixel of the art (a half under two),
// so the art's texels fall on the frame's - three to one on a Retina window of 800 points, two on
// a 1080-line screen - and the hand keeps its place on the screen: about a ninth of its width.
float Hud::handScale(const dk2::ui::Ui& ui) {
    const float grid = ui.scale() * ui.textDensity(), pixels = ui.canvas().y / 480.0f * grid;
    return std::max(1.0f, pixels >= 2 ? std::round(pixels) : std::round(pixels * 2.0f) / 2.0f) / grid;
}

void Hud::drawHand(dk2::ui::Ui& ui, Hand hand, int frame) {
    const Cursor& c = cursors_[int(hand)];
    if (c.texture == 0) return;
    const float k = handScale(ui);
    const dk2::ui::Vec2 at = ui.pointer();
    const auto [hotX, hotY] = frame < int(c.tips.size()) ? c.tips[std::size_t(frame)] : std::pair{float(c.hotX), float(c.hotY)};
    // On the frame's own pixels, and half a texel inside the frame's picture: no row of the next frame's is drawn.
    const float grid = ui.scale() * ui.textDensity();
    const float x = std::round((at.x - hotX * k) * grid) / grid, y = std::round((at.y - hotY * k) * grid) / grid;
    const float tw = float(std::max(c.texelsW, 1)), th = float(std::max(c.texelsH, 1)), fh = th / float(c.frames);
    ui.image({x, y, c.width * k, c.height * k}, c.texture, {0.5f / tw, (float(frame) * fh + 0.5f) / th, 1 - 1 / tw, (fh - 1) / th});
}

// The objective button (top right) opens the level's briefing: its title and
// land, the objective, the hints, and the objective the script set last.
void Hud::objectives(dk2::ui::Ui& ui) {
    const Rect safe = ui.safeArea();
    const Rect button{safe.x + safe.w - kMargin - 44, safe.y + safe.h - kMargin - 88, 44, 88};
    if (ui.press(button).tapped) {
        briefingOpen_ = !briefingOpen_;
        infoOpen_ = false;  // the two stand in one place
    }
    ui.image(button, objectiveIcon_, {0, 0, 1, 1}, briefingOpen_ ? rgba(255, 230, 160) : rgba(255, 255, 255));
    if (!briefingOpen_ || briefing_.size() == 0) return;
    const float width = std::min(520.0f, safe.w - 2 * kMargin - 60);
    std::vector<std::pair<std::string, std::uint32_t>> lines;  // text, colour
    const auto add = [&](const std::string& text, float size, std::uint32_t colour) {
        for (const std::string& l : ui.wrap(text, size, width - 24)) lines.push_back({l, colour});
    };
    const std::string heading = briefing_[0].empty() ? briefing_[1] : briefing_[0] + "  -  " + briefing_[1];  // the mission (a secret level has none), the land
    add(briefing_[2], kText, ink::text);
    for (std::size_t i = 3; i < briefing_.size(); ++i)
        if (!briefing_[i].empty()) add("- " + briefing_[i], kText, ink::dim);
    if (!objective_.empty()) add(objective_, kText, ink::accent);
    // Over the dock, beside the buttons: never across the dock's items.
    const Metrics m = Metrics::of(ui.canvas());
    const float height = 20 + 14 + 22 + float(lines.size()) * (kText + 6) + 14;
    const float bottom = std::min(button.y + button.h, safe.y + safe.h - m.margin - m.dockHeight() - m.gap);
    const Rect box{button.x - width - kPad, bottom - height, width, height};
    ui.press(box);
    plate(ui, box);
    ui.text({box.x + 16, box.y + 14}, heading, 20, ink::accent);
    {  // a line under the heading, the same to both ends
        const Rect line{box.x + 16, box.y + 14 + 20 + 8, box.w - 32, 1};
        ui.gradientAcross({line.x, line.y, line.w / 2, 1}, ink::alpha(ink::accent, 0), ink::accent);
        ui.gradientAcross({line.x + line.w / 2, line.y, line.w / 2, 1}, ink::accent, ink::alpha(ink::accent, 0));
    }
    for (std::size_t i = 0; i < lines.size(); ++i)
        ui.text({box.x + 16, box.y + 56 + float(i) * (kText + 6)}, lines[i].first, kText, lines[i].second);
}

void Hud::drawMinimap(const Input& in) {
    const dk2::game::World& w = in.world;
    if (minimapTick_ != ~0ull && w.tick < minimapTick_ + dk2::game::kTicksPerSecond / 4) return;
    minimapTick_ = w.tick;
    const int W = w.width * kMapScale, H = w.height * kMapScale;
    minimapPixels_.assign(std::size_t(W) * H * 4, 0);
    const auto plot = [&](int x, int y, int size, Colour c) {
        for (int py = y; py < y + size && py < H; ++py)
            for (int px = x; px < x + size && px < W; ++px) {
                std::uint8_t* p = &minimapPixels_[(std::size_t(py) * W + px) * 4];
                p[0] = c.b; p[1] = c.g; p[2] = c.r; p[3] = 255;
            }
    };
    const auto seen = [&](std::int32_t t) { return seen_ ? seen_(t) : w.exploredBy(t, in.keeper); };
    for (int y = 0; y < w.height; ++y)
        for (int x = 0; x < w.width; ++x) {
            const std::int32_t t = y * w.width + x;
            const dk2::game::Tile& tile = w.tiles[std::size_t(t)];
            const dk2::game::TerrainRule& r = in.sim.rules()[tile.terrain];
            Colour c{8, 7, 6};
            if (seen(t)) {
                if (r.solid) c = r.goldValue > 0 ? Colour{190, 160, 40} : r.owned ? shade(owner(tile.owner), 0.55f)
                               : r.fixedHealth ? Colour{28, 24, 20} : Colour{86, 62, 40};
                else if (r.lava()) c = {220, 80, 20};  // by the terrain's own flags (water's record has a damage value too)
                else if (r.water()) c = {40, 70, 140};
                else if (r.room) c = owner(tile.owner);
                else c = r.owned ? shade(owner(tile.owner), 0.4f) : Colour{58, 44, 30};
            }
            plot(x * kMapScale, y * kMapScale, kMapScale, c);
        }
    for (const dk2::game::Creature& c : w.creatures) {
        const int x = c.position.x / dk2::game::kTile, y = c.position.y / dk2::game::kTile;
        if (c.life.health <= 0 || !w.inside(x, y) || (c.owner != in.keeper && !seen(y * w.width + x))) continue;
        plot(x * kMapScale + 1, y * kMapScale + 1, kMapScale - 1, shade(owner(c.owner), 1.3f));
    }
    DK2MTextureUpdateCommand up{};
    up.header.type = DK2M_COMMAND_TEXTURE_UPDATE;
    up.header.size = std::uint32_t(sizeof up + minimapPixels_.size());
    up.texture_id = kMinimapTexture;
    up.width = std::uint32_t(W);
    up.height = std::uint32_t(H);
    up.row_pitch = std::uint32_t(W) * 4;
    up.data_size = std::uint32_t(minimapPixels_.size());
    minimapCommand_.clear();
    put(minimapCommand_, up);
    minimapCommand_.insert(minimapCommand_.end(), minimapPixels_.begin(), minimapPixels_.end());
}

// The minimap shows the level fitted in `r`; a tap or drag on it moves the camera there.
void Hud::minimap(dk2::ui::Ui& ui, const Input& in, Rect r, Action& action) {
    const dk2::game::World& w = in.world;
    // The map in the same steel rail as the items beside it, on black.
    Frame rail;
    rail.unit = Metrics::of(ui.canvas()).cell / 64;
    const Rect in_ = frameBar(ui, r, rail);
    const float k = std::min(in_.w / w.width, in_.h / w.height);
    const Rect map{in_.x + (in_.w - w.width * k) / 2, in_.y + (in_.h - w.height * k) / 2, w.width * k, w.height * k};
    ui.image(map, kMinimapTexture);
    if (in.ground) {  // what the camera sees of it
        std::array<dk2::ui::Vec2, 4> corners = *in.ground;
        for (dk2::ui::Vec2& c : corners) c = {map.x + c.x * k, map.y + c.y * k};
        drawOutline(ui, corners, map, rgba(255, 255, 255), 1.5f);
    }
    ui.press(r);
    for (const dk2::ui::Gesture& g : ui.gestures()) {
        using T = dk2::ui::Gesture::Type;
        if ((g.type == T::Tap || g.type == T::DragBegan || g.type == T::DragMoved) && map.contains(g.at)) {
            action.focus = true;
            action.focusX = (g.at.x - map.x) / k;
            action.focusY = (g.at.y - map.y) / k;
        }
    }
}

float Hud::digits(dk2::ui::Ui& ui, dk2::ui::Vec2 at, const std::string& number, float height, std::uint32_t colour) {
    const float step = height * kDigitStep;
    for (std::size_t i = 0; i < number.size(); ++i) {
        const char c = number[i];
        const int k = c >= '0' && c <= '9' ? c - '0' : c == ':' ? 10 : c == '-' ? 11 : -1;
        const dk2::ui::Vec2 p{at.x + float(i) * step, at.y};
        if (k >= 0 && digitIcons_[k] != 0) ui.image({p.x, p.y, height, height}, digitIcons_[k], {0, 0, 1, 1}, colour);
        else label(ui, {p.x + height * 0.2f, p.y + height * 0.1f}, std::string(1, c), height * 0.8f, colour);
    }
    return digitsWidth(number, height);
}

void Hud::setFingers(bool on) { fingers() = on; }

void Hud::applyConfig(const HudConfig& config) {
    registry_.apply(config);
    Palette& colours = palette();
    for (std::size_t i = 0; i < config.players.size() && i + 1 < colours.players.size(); ++i)
        colours.players[i + 1] = {config.players[i][0], config.players[i][1], config.players[i][2]};
    if (config.rainbowNeutral >= 0) colours.rainbowNeutral = config.rainbowNeutral != 0;
}

Hud::Action Hud::frame(dk2::ui::Ui& ui, const Input& in, Tool& tool) {
    Action action;
    const dk2::game::Player* p = in.world.player(in.keeper);
    if (p == nullptr) return action;
    collect(in);
    drawMinimap(in);
    // Under everything else of the interface.
    indicators_.draw(ui, {in.world, in.sim, in.defs, in.keeper, in.pointed, in.hoverTile, in.seconds, in.alpha, &seen_, in.indicators, in.possessing},
                     in.viewProj);
    const bool cinema = in.cinema && in.outcome == Input::Outcome::None;
    if (cinema) {  // the scene's bars, under its messages: what the mentor says reads on the lower one
        const dk2::ui::Vec2 c = ui.canvas();
        ui.fill({0, 0, c.x, c.y * 0.12f}, rgba(0, 0, 0));
        ui.fill({0, c.y * 0.88f, c.x, c.y * 0.12f}, rgba(0, 0, 0));
    }
    messages(ui, in);
    subtitle(ui, in);
    if (cinema) {
        // Under the bars the dock would show cut in half: nothing but the scene's messages, and
        // how to get on with it. The whole screen takes the tap.
        const dk2::ui::Vec2 c = ui.canvas();
        action.skipCinema = ui.press({0, 0, c.x, c.y}).tapped;
        const std::string hint = in.touch ? "Tap to play" : "Click to play";
        ui.text({c.x - kMargin - ui.textWidth(hint, 14), c.y * 0.88f - 14 - kMargin}, hint, 14, rgba(236, 224, 198, 170));
        cursor(ui, in);
        return action;
    }
    creatureCard(ui, in);
    tileCard(ui, in);
    if (in.possessing) {
        possessionBar(ui, in, action);
        outcome(ui, in, action);
        return action;
    }
    panel(ui, in, tool, p, action);
    objectives(ui);
    playerInfo(ui, in);
    outcome(ui, in, action);
    cursor(ui, in);  // over everything
    return action;
}

// Possessed: its name, level and health over its abilities - its blow and the spells its level has
// (CreatureSpells.kwd icon at 0x74), dark while recharging, numbered as their keys - and a way out.
// NATIVE POLICY: our layout (the original's possession panel is not decoded).
void Hud::possessionBar(dk2::ui::Ui& ui, const Input& in, Action& action) {
    const dk2::game::Player* me = in.world.player(in.keeper);
    const dk2::game::Creature* c = nullptr;
    for (const dk2::game::Creature& o : in.world.creatures) if (me && o.id == me->possessing) c = &o;
    const Rect safe = ui.safeArea();
    if (c != nullptr) {
        const dk2::game::CreatureStats& s = in.sim.stats(c->definition, c->level);
        struct Ability { std::uint32_t icon; int slot; float recharge; };
        std::vector<Ability> abilities{{models_->textureId("gui\\Icons\\melee"), -1, 0}};
        const std::uint32_t ticksPerTurn = std::max<std::uint32_t>(in.sim.balance().workPeriodTicks, 1);
        const std::uint64_t turn = in.world.tick / ticksPerTurn;
        for (int k = 0; k < 3; ++k) {
            const auto rule = in.sim.balance().creatureSpells.find(std::uint8_t(s.spells[k].spell));
            if (s.spells[k].spell == 0 || s.spells[k].minLevel > c->level || rule == in.sim.balance().creatureSpells.end()) continue;
            const dk2::data::Definition* d = in.defs.bank(dk2::data::DefinitionKind::CreatureSpells).find(std::uint16_t(s.spells[k].spell));
            const std::uint32_t icon = d && d->raw.size() >= 0x74 + 64 ? models_->textureId(dk2::data::fixedString(d->raw.data() + 0x74, 64)) : 0;
            const std::int64_t full = std::int64_t(rule->second.rechargeX4096) * 4 >> 12, last = std::int64_t(c->fight.lastCastTurn[k]);
            const float left = last == 0 || full <= 0 ? 0.0f : std::clamp(float(last + full - std::int64_t(turn)) / float(full), 0.0f, 1.0f);
            abilities.push_back({icon, k, left});
        }
        // Facing a prison with prisoners: its jail break (0x4059E4, NUM 0), the Prison's own icon.
        if (dk2::game::prisonAhead(in.world, in.sim.balance(), *c) >= 0) {
            const dk2::data::Definition* prison = in.defs.rooms().find(in.sim.balance().prisonRoom);
            abilities.push_back({prison && prison->raw.size() >= 32 + 64 ? models_->textureId(dk2::data::fixedString(prison->raw.data() + 32, 64)) : 0, -2, 0});
        }
        constexpr float kAbility = 64;
        const float width = float(abilities.size()) * (kAbility + kPad) - kPad;
        const float x0 = safe.x + (safe.w - width) / 2, y0 = safe.y + safe.h - kMargin - kAbility;
        for (std::size_t i = 0; i < abilities.size(); ++i) {
            const Ability& a = abilities[i];
            const Rect r{x0 + float(i) * (kAbility + kPad), y0, kAbility, kAbility};
            const dk2::ui::Ui::Press press = ui.press(r);
            Frame look;
            look.hot = press.hovered;
            const Rect window = framed(ui, r, a.icon, !models_->modPicture(a.icon), look);  // the game's icons: their frame painted in
            if (a.recharge > 0) ui.fill({window.x, window.y, window.w, window.h * a.recharge}, ink::veil);
            const std::string key = a.slot == -2 ? "0" : a.slot < 0 ? "" : std::to_string(a.slot + 1);
            if (!key.empty()) label(ui, {window.x + 2, window.y}, key, kText, ink::textLit);
            if (press.tapped) {
                if (a.slot == -2) action.jailBreak = true;
                else if (a.slot < 0) action.strike = true;
                else action.castSlot = a.slot;
            }
        }
        // Its name, level and health above.
        const dk2::data::Definition* d = in.defs.creatures().find(c->definition);
        const std::string name = (d ? text_[creatureNameText(*d)] : std::string()) + "  level " + std::to_string(c->level);
        const float share = std::clamp(float(c->life.health) / float(std::max(s.hp, 1)), 0.0f, 1.0f);
        ui.text({safe.x + (safe.w - ui.textWidth(name, kText)) / 2, y0 - kText - 22}, name, kText, ink::textLit);
        const Rect bar{safe.x + (safe.w - 220) / 2, y0 - 14, 220, 8};
        healthBar(ui, bar, share);
    }
    // Out of the body (a right click or Esc too), beside the pause button's place.
    const Rect out{safe.x + safe.w - 64 - 8 - 96, safe.y + 8, 96, 44};
    const dk2::ui::Ui::Press p = ui.press(out);
    plate(ui, out, p.hovered);
    ui.text({out.x + (out.w - ui.textWidth("Leave", 20)) / 2, out.y + 12}, "Leave", 20, ink::textLit);
    if (p.tapped) action.leaveBody = true;
    if (in.showCursor) {
        const std::string hint = "W/S walk, A/D turn, Q/E step aside, click to strike, 1-3 spells, right click or Esc to leave";
        ui.text({safe.x + (safe.w - ui.textWidth(hint, kText)) / 2, safe.y + kMargin}, hint, kText, rgba(230, 220, 200, 200));
    }
}

void writeUi(const dk2::ui::DrawList& list, std::vector<std::uint8_t>& out, std::uint32_t& commands) {
    for (const dk2::ui::Batch& b : list.batches()) {
        const std::size_t indexBytes = (b.indexCount * sizeof(std::uint16_t) + 3) & ~std::size_t(3);
        DK2MDrawUiCommand cmd{};
        cmd.header.type = DK2M_COMMAND_DRAW_UI;
        cmd.header.size = std::uint32_t(sizeof cmd + b.vertexCount * sizeof(DK2MUiVertex) + indexBytes);
        cmd.texture_id = b.texture;
        cmd.vertex_count = b.vertexCount;
        cmd.index_count = b.indexCount;
        if (b.clip.w > 0) {
            cmd.clip_x = std::uint16_t(std::max(b.clip.x, 0.0f));
            cmd.clip_y = std::uint16_t(std::max(b.clip.y, 0.0f));
            cmd.clip_w = std::uint16_t(b.clip.w);
            cmd.clip_h = std::uint16_t(b.clip.h);
        }
        put(out, cmd);
        static_assert(sizeof(dk2::ui::Vertex) == sizeof(DK2MUiVertex), "ui vertex layout");
        const auto* v = reinterpret_cast<const std::uint8_t*>(list.vertices().data() + b.firstVertex);
        out.insert(out.end(), v, v + b.vertexCount * sizeof(DK2MUiVertex));
        const auto* i = reinterpret_cast<const std::uint8_t*>(list.indices().data() + b.firstIndex);
        out.insert(out.end(), i, i + b.indexCount * sizeof(std::uint16_t));
        out.resize(out.size() + indexBytes - b.indexCount * sizeof(std::uint16_t), 0);
        ++commands;
    }
}

}  // namespace native_game
