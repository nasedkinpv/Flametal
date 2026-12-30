#include "Menu.h"
#include "dk2_data/DataFiles.h"

#include "dk2_game/ComputerKeeperPresets.h"
#include "dk2_ui/Widgets.h"

#include <algorithm>
#include <random>
#include <tuple>
#include <cctype>
#include <cstdio>
#include <cstdlib>

namespace native_game {
namespace {

using dk2::ui::Rect;
using dk2::ui::rgba;
namespace palette = dk2::ui::palette;
namespace type = dk2::ui::type;

using dk2::data::lower;

bool startsWith(const std::string& s, const char* prefix) { return lower(s).rfind(prefix, 0) == 0; }

// "level11A" -> (11, "a"): campaign levels in play order, not alphabetically.
std::pair<int, std::string> numbered(const std::string& name, std::size_t skip) {
    std::size_t i = skip;
    while (i < name.size() && std::isdigit(static_cast<unsigned char>(name[i]))) ++i;
    return {std::atoi(name.substr(skip, i - skip).c_str()), lower(name.substr(i))};
}

// A canvas too narrow for the two columns (a phone, a small window) keeps the kinds as tabs over the list.
bool narrow(const Rect& safe) { return safe.w < 760; }

dk2::ui::Theme theme(const Rect& safe) {
    dk2::ui::Theme t;
    if (narrow(safe)) return t;
    t.title = type::title;
    t.row = 36;
    return t;
}

const char* kKinds[] = {"Campaign", "Secret Levels", "My Pet Dungeon", "Skirmish", "Custom Maps"};
const char* kBackdrop = "BackdropMain.png";
const char* kLogo = "Logo.png";
const char* kCancel = "Cancel.png";  // the map's way back, a cross; pointed at, the lit one
const char* kCancelLit = "Cancel-Over.png";
const char* kConfirm = "Confirm.png";  // the briefing's tick
const char* kConfirmLit = "Confirm-Over.png";

// The briefing's second picture: Level3-1.png beside Level3-0.png (the campaign's levels alone have one).
std::string subShot(const std::string& shot) { return shot.substr(0, shot.size() - 5) + "1.png"; }

// A picture from the game's own buttons, lit when pointed at.
bool plate(dk2::ui::Ui& ui, const Rect& r, const char* plain, const char* lit, const char* fallback, float text) {
    const dk2::ui::Ui::Press p = ui.press(r);
    const dk2::ui::Ui::Picture art = ui.picture(p.hovered ? lit : plain);
    if (art.texture != 0) ui.image(r, art.texture);
    else ui.text({r.x + 14, r.y + 12}, fallback, text, p.hovered ? palette::emberLit : palette::bone);
    return p.tapped;
}

// Words in the middle of `x`, a glow round them (the original's titles).
void glowing(dk2::ui::Ui& ui, float x, const std::string& s, float y, float height, std::uint32_t ink, std::uint32_t glow) {
    const dk2::ui::Vec2 at{x - ui.textWidth(s, height) / 2, y};
    for (int ring = 3; ring >= 1; --ring)
        for (int k = 0; k < 8; ++k) {
            const float a = float(k) * 0.7853982f, r = float(ring) * height / 22;
            ui.text({at.x + std::cos(a) * r, at.y + std::sin(a) * r}, s, height, palette::alpha(glow, std::uint8_t(34)));
        }
    ui.text(at, s, height, ink);
}

// A word of the original's menus: pressed itself, no plate; lit when pointed at.
bool link(dk2::ui::Ui& ui, float x, float y, const std::string& s, float height) {
    const float wd = ui.textWidth(s, height);
    const Rect r{x - wd / 2 - 10, y - 6, wd + 20, height + 12};
    ui.focus(r, dk2::ui::Ui::id(s, 0x11d));
    const dk2::ui::Ui::Press p = ui.press(r);
    if (p.hovered) glowing(ui, x, s, y, height, rgba(255, 214, 110), rgba(255, 140, 0));
    else {
        ui.text({x - wd / 2 + 1.5f, y + 1.5f}, s, height, rgba(0, 0, 0, 200));
        ui.text({x - wd / 2, y}, s, height, palette::boneLit);
    }
    return p.tapped;
}

// A value in a table's cell, changed by a click (the next) or a right click (the one before); its two arrows say so.
void turn(dk2::ui::Ui& ui, const Rect& r, const std::string& s, int& value, int count, float height, std::uint32_t ink) {
    const dk2::ui::Ui::Press p = ui.press(r);
    const float y = r.y + (r.h - height) / 2;
    const std::uint32_t arrow = p.hovered ? rgba(255, 214, 110) : palette::alpha(palette::bone, 120);
    if (p.hovered) ui.fill(r, rgba(255, 160, 60, 50));
    ui.text({r.x + 8, y}, "<", height, arrow);
    ui.text({r.x + r.w - 8 - ui.textWidth(">", height), y}, ">", height, arrow);
    ui.text({r.x + (r.w - ui.textWidth(s, height)) / 2, y}, s, height, ink);
    const bool back = p.secondary || (p.tapped && ui.pointer().x < r.x + 26);
    if (back) value = (value + count - 1) % count;
    else if (p.tapped) value = (value + 1) % count;
}

}  // namespace


Menu::Kind Menu::kindOf(const std::string& level) {
    // The game's own sets are numbered - level11a, secret3, mpd6; a player's map that only begins
    // with such a word ("Secrets.", "Level Playing Field") is a map like any other.
    const auto set = [&](const char* prefix) {
        const std::size_t n = std::char_traits<char>::length(prefix);
        return startsWith(level, prefix) && level.size() > n && std::isdigit(static_cast<unsigned char>(level[n]));
    };
    if (set("level")) return Kind::Campaign;
    if (set("secret")) return Kind::Secret;
    if (set("mpd")) return Kind::PetDungeon;
    if (startsWith(level, "whynots")) return Kind::Custom;
    return Kind::Skirmish;
}

Menu::Menu(std::vector<std::string> levels, std::function<std::string(const std::string&)> title,
           std::function<bool(const std::string&)> open, std::function<bool(const std::string&)> won)
    : open_(std::move(open)), won_(std::move(won)) {
    for (const std::string& l : levels)
        if (lower(l) != "frontend3dlevel") {
            levels_[int(kindOf(l))].push_back(l);
            titles_[l] = title ? title(l) : l;
        }
    static const char* kSets[] = {"Level", "Secret", "MPD"};        // the shots' names: Level11a-0.png, Secret1-0.png, MPD1-0.png
    static const char* kPlain[] = {"Level ", "Secret Level ", "My Pet Dungeon "};  // a level the game's text has no title for
    for (int k = 0; k < int(Kind::Count); ++k) {
        const std::size_t skip = k == int(Kind::Campaign) ? 5 : k == int(Kind::Secret) ? 6 : k == int(Kind::PetDungeon) ? 3 : 0;
        std::sort(levels_[k].begin(), levels_[k].end(), [&](const std::string& a, const std::string& b) {
            return skip ? numbered(a, skip) < numbered(b, skip) : lower(a) < lower(b);
        });
        for (const std::string& l : levels_[k]) {
            Entry e;
            const std::string& t = titles_[l];
            e.name = t;
            if (!skip) {
                // A map goes by its file's name (a remake of a campaign level still carries that level's
                // title text); a pack's prefix, the same on every one of its maps, is left off.
                e.name = l;
                if (k == int(Kind::Custom)) e.name = l.substr(std::min<std::size_t>(l.size(), 7));
                std::replace(e.name.begin(), e.name.end(), '_', ' ');
                e.name.erase(0, e.name.find_first_not_of(' '));
                if (e.name.empty()) e.name = l;
            } else {
                // The number is the file's - 11a, 11b, 11c - since the text gives the three ways into
                // Sparklydell one title; the name is what follows the title's dash.
                const auto [n, letter] = numbered(l, skip);
                e.number = std::to_string(n) + letter;
                e.shot = std::string(kSets[k]) + e.number + "-0.png";
                const std::size_t dash = t.find(" - ");
                if (dash != std::string::npos) e.name = t.substr(dash + 3);
                else if (lower(t) == lower(l)) e.name = kPlain[k] + e.number;
            }
            entries_[l] = std::move(e);
        }
        if (!skip)  // by the name shown
            std::stable_sort(levels_[k].begin(), levels_[k].end(), [&](const std::string& a, const std::string& b) {
                return lower(entries_[a].name) < lower(entries_[b].name);
            });
    }
}

// The front end's own hall behind everything (the Ui's backdrop, so Options and Load stand on it
// too); plain dark without it.
void Menu::backdrop(dk2::ui::Ui& ui) {
    if (overScene) {  // the hall is the backdrop: the canvas only takes the pointer, so nothing reaches the hall's floor
        ui.press({0, 0, ui.canvas().x, ui.canvas().y});
        return;
    }
    if (!dk2::ui::backdrop(ui)) ui.fill({0, 0, ui.canvas().x, ui.canvas().y}, palette::black);
}

// Joining a game for two: the host's address on keys of the screen's own (a pad or a phone has no
// keyboard up; a mouse clicks them), then Join. The port is the menu's (NetGame.h kNetPort) unless
// one is put after a colon.
std::optional<Menu::Choice> Menu::join(dk2::ui::Ui& ui) {
    namespace w = dk2::ui;
    const Rect safe = ui.safeArea();
    w::Theme t = theme(safe);
    if (!narrow(safe)) t.text = type::lead;  // the keys' figures, large
    const float width = std::min(420.0f, safe.w - 32),
                height = std::min(safe.h - 32, t.pad * 2 + t.title + t.gap * 2 + 2 + (t.row + 4 + 8) * 6 - 8);
    backdrop(ui);
    const Rect inner = w::panel(ui, t, {safe.x + (safe.w - width) / 2, safe.y + (safe.h - height) / 2, width, height}, "Join a game");
    w::Column col(inner, 8);
    w::field(ui, t, col.next(t.row + 4), joinAddress, "Address: 192.168.1.20");
    static const char* const kKeys[] = {"1", "2", "3", "4", "5", "6", "7", "8", "9", ".", "0", ":"};
    for (int line = 0; line < 4; ++line) {
        const std::vector<Rect> keys = w::row(col.next(t.row + 4), {1, 1, 1}, t.gap);
        for (int k = 0; k < 3; ++k)
            if (w::button(ui, t, keys[std::size_t(k)], kKeys[line * 3 + k]) && joinAddress.size() < 40) joinAddress += kKeys[line * 3 + k];
    }
    const std::vector<Rect> buttons = w::row(col.next(t.row + 4), {1, 1, 1.4f}, t.gap);
    if (w::button(ui, t, buttons[0], "Back") || ui.pressed(w::NavKey::Back)) joinOpen_ = false;
    if (w::button(ui, t, buttons[1], "Delete") && !joinAddress.empty()) joinAddress.pop_back();
    if (w::primaryButton(ui, t, buttons[2], "Join", !joinAddress.empty())) {
        Choice c;
        c.netJoin = joinAddress;
        joinOpen_ = false;
        return c;
    }
    return std::nullopt;
}

Menu::Choice Menu::setupChoice(bool host) const {
    static const std::int32_t kGoldValues[] = {0, 10000, 25000, 50000, 100000};
    Choice c;
    c.level = setupLevel_;
    c.skirmish = true;
    c.aiLevel = aiLevel_;
    for (std::size_t i = 1; i < setupKeepers_.size(); ++i) c.aiLevels.push_back({int(i) + 3, setupAi_[i]});
    for (int team = 1; team <= 4; ++team) {
        std::string ids;
        for (std::size_t i = 0; i < setupTeam_.size(); ++i)
            if (setupTeam_[i] == team) ids += (ids.empty() ? "" : "+") + std::to_string(int(i) + 3);
        if (ids.find('+') != std::string::npos) c.teams += (c.teams.empty() ? "" : ",") + ids;
    }
    for (std::size_t i = 0; i < setupFaction_.size(); ++i)
        if (setupFaction_[i] > 0 && setupFaction_[i] <= int(setupFactions_.size()))
            c.factions.push_back({int(i) + 3, setupFactions_[std::size_t(setupFaction_[i] - 1)].first});
    c.startGold = kGoldValues[std::clamp(setupGold_, 0, 4)];
    c.seed = std::uint64_t(setupSeed_);
    c.netHost = host;
    return c;
}

// The skirmish set-up (the original's skirmish screen, our widgets): a row a keeper - you, then the
// computers, each its difficulty - each keeper's side (a mod's faction, if any), its team (alone, or 1-4: the same number allied), the
// starting gold, the seed; Start or Back.
std::optional<Menu::Choice> Menu::setup(dk2::ui::Ui& ui) {
    namespace w = dk2::ui;
    const Rect safe = ui.safeArea();
    if (overScene && !narrow(safe)) return lobby(ui);
    w::Theme t = theme(safe);
    if (!narrow(safe)) t.text = 20;
    const float kRow = t.row;
    // As tall as its rows, in the middle of the screen.
    const float width = std::min(720.0f, safe.w - 32);
    const float height = std::min(safe.h - 32, t.pad * 2 + t.title + t.gap * 2 + 2 + float(setupKeepers_.size() + 2) * (kRow + 8) +
                                                   kRow / 2 + kRow + 4);
    const Rect box{safe.x + (safe.w - width) / 2, safe.y + (safe.h - height) / 2, width, height};
    backdrop(ui);
    const Rect inner = w::panel(ui, t, box, entries_[setupLevel_].name);
    w::Column col(inner, 8);
    std::vector<std::string> levels;
    for (int k = 0; k < int(dk2::game::AiLevel::Count); ++k) levels.push_back(dk2::game::aiLevelName(dk2::game::AiLevel(k)));
    static const std::vector<std::string> kTeams = {"Alone", "Team 1", "Team 2", "Team 3", "Team 4"};
    std::vector<std::string> sides = {"Keeper"};  // the mods' factions after the plain keeper
    for (const auto& [name, title] : setupFactions_) sides.push_back(title);
    const bool side = sides.size() > 1;
    const float name = side ? 0.42f : 0.55f, team = side ? 0.24f : 0.42f;
    for (std::size_t i = 0; i < setupKeepers_.size(); ++i) {
        const Rect row = col.next(kRow);
        if (i == 0) w::label(ui, t, {row.x + 6, row.y, row.w * name - 6, row.h}, setupKeepers_[i] + " - you", t.accentLit);
        else w::choice(ui, t, {row.x, row.y, row.w * name, row.h}, setupKeepers_[i], setupAi_[i], levels);
        if (side) w::choice(ui, t, {row.x + row.w * (name + 0.02f), row.y, row.w * (0.96f - name - team), row.h}, "", setupFaction_[i], sides);
        w::choice(ui, t, {row.x + row.w * (1 - team), row.y, row.w * team, row.h}, "", setupTeam_[i], kTeams);
    }
    static const std::vector<std::string> kGold = {"The map's", "10000", "25000", "50000", "100000"};
    w::choice(ui, t, col.next(kRow), "Starting gold", setupGold_, kGold);
    static const std::vector<std::string> kSeeds = {"Any", "1", "2", "3", "4", "5", "6", "7", "8", "9"};
    w::choice(ui, t, col.next(kRow), "Seed", setupSeed_, kSeeds);
    w::rule(ui, t, col.next(kRow / 2 - 8));
    std::optional<Choice> chosen;
    const std::vector<Rect> buttons = w::row(col.next(kRow + 4), {1, 2, 1.4f, 1.4f}, t.gap);
    // "Host for two": the same game with the first computer keeper's seat kept for a player who joins.
    const bool start = w::primaryButton(ui, t, buttons[1], "Start"), host = w::button(ui, t, buttons[2], "Host a game");
    if (w::button(ui, t, buttons[3], "Join a game")) { joinOpen_ = true; setupLevel_.clear(); return std::nullopt; }
    if (start || host) {
        chosen = setupChoice(host);
        setupLevel_.clear();
    }
    if (w::button(ui, t, buttons[0], "Back") || ui.pressed(w::NavKey::Back)) setupLevel_.clear();
    return chosen;
}

const Menu::MapFacts& Menu::facts(const std::string& level) {
    const auto known = facts_.find(level);
    if (known != facts_.end()) return known->second;
    MapFacts f;
    if (keepers) f.players = int(keepers(level).size());
    if (mapSize) std::tie(f.width, f.height) = mapSize(level);
    return facts_[level] = f;
}

// A map's name on its bar, how many may play, its picture; `foot` is where that ends.
void Menu::mapCard(dk2::ui::Ui& ui, Rect r, float y, const std::string& level, float& foot) {
    const float middle = r.x + r.w / 2;
    const std::string& name = entries_[level].name;
    ui.fill({r.x, y, r.w, 44}, rgba(255, 85, 0, 120));
    ui.text({middle - ui.textWidth(name, 26) / 2, y + 9}, name, 26, palette::boneLit);
    const std::string most = (word ? word(1492, "Max Players") : "Max Players") + std::string(" : ") + std::to_string(facts(level).players);
    ui.text({middle - ui.textWidth(most, 22) / 2, y + 56}, most, 22, palette::boneLit);
    const float side = std::min(r.w * 0.8f, 230.0f);
    const Rect at{middle - side / 2, y + 90, side, side};
    const dk2::ui::Ui::Picture art = ui.picture("map:" + level);
    ui.fill({at.x - 3, at.y - 3, side + 6, side + 6}, rgba(0, 0, 0));
    if (art.texture != 0) ui.image(at, art.texture);
    else ui.text({middle - ui.textWidth("No picture", 18) / 2, at.y + side / 2 - 9}, "No picture", 18, palette::faint);
    foot = at.y + side + 3;
}

// The original's Skirmish screen: the players on the left, each in their keeper's colour - you, then the computers by
// their difficulty, changed with a click - and the map on the right with its picture; the tick begins. Not here: "Kick
// Player" and "Add Computer Player" (every seat of a map is played). Host and Join stand in their place.
std::optional<Menu::Choice> Menu::lobby(dk2::ui::Ui& ui) {
    if (flying && flying()) return std::nullopt;
    if (!choosing_.empty()) { mapChooser(ui); return std::nullopt; }
    const auto say = [&](std::uint32_t id, const char* plain) { return word ? word(id, plain) : std::string(plain); };
    const Rect safe = ui.safeArea();
    backdrop(ui);
    const float width = std::min(safe.w - 48, safe.h * 1.3f), left = safe.x + (safe.w - width) / 2;
    const float mapW = width * 0.32f, tableW = width - mapW - 36, top = safe.y + safe.h * 0.045f;
    glowing(ui, safe.x + safe.w / 2, tab_ == Kind::Custom ? "Custom Map" : "Skirmish", top, 52, rgba(255, 128, 32), rgba(255, 96, 0));

    float y = top + 84;
    const Rect card{left + width - mapW, y, mapW, 0};
    float words = 0;
    mapCard(ui, card, y, setupLevel_, words);
    words += 18;
    const float middle = card.x + mapW / 2;
    if (link(ui, middle, words, say(1495, "Change map"), 24)) choosing_ = setupLevel_;
    const std::vector<std::string>& maps = levels_[int(tab_)];
    if (link(ui, middle, words + 40, say(1496, "Random map"), 24) && maps.size() > 1) {
        static std::minstd_rand roll{std::random_device{}()};
        const std::size_t now = std::size_t(std::find(maps.begin(), maps.end(), setupLevel_) - maps.begin());
        openSetup(maps[(now + 1 + roll() % (maps.size() - 1)) % maps.size()]);
    }
    if (link(ui, middle, words + 80, say(2803, "Game Settings"), 24)) settingsOpen_ = !settingsOpen_;

    // The table: the name (a computer's is its difficulty), its side where the mods have any, its allies, a tick.
    const bool sides = !setupFactions_.empty();
    const float tickW = 56, allyW = tableW * 0.24f, sideW = sides ? tableW * 0.24f : 0, nameW = tableW - tickW - allyW - sideW;
    constexpr float kRow = 36, kText = 21;
    const float at[] = {left, left + nameW, left + nameW + sideW, left + nameW + sideW + allyW};
    const auto heading = [&](float x, float wd, const std::string& s) {
        if (wd <= 0) return;
        ui.fill({x, y, wd - 3, kRow}, rgba(110, 110, 110, 130));
        ui.text({x + (wd - 3 - ui.textWidth(s, kText)) / 2, y + (kRow - kText) / 2}, s, kText, palette::boneLit);
    };
    heading(at[0], nameW, say(1688, "Player Name"));
    heading(at[1], sideW, "Side");
    heading(at[2], allyW, say(263, "Allies"));
    heading(at[3], tickW, "");
    const dk2::ui::Ui::Picture tick = ui.picture(kConfirm);
    y += kRow + 3;
    static constexpr std::uint8_t kSeat[][3] = {{255, 84, 60}, {110, 130, 255}, {90, 220, 100}, {245, 225, 90}};
    static const std::vector<std::string> kTeams = {"None", "Team 1", "Team 2", "Team 3", "Team 4"};
    for (std::size_t i = 0; i < setupKeepers_.size(); ++i, y += kRow + 2) {
        const auto& c = kSeat[i % 4];
        const std::uint32_t ink = rgba(c[0], c[1], c[2]);
        ui.fill({at[0], y, nameW - 3, kRow}, i == 0 ? rgba(255, 85, 0, 110) : rgba(0, 0, 0, 130));
        if (i == 0) {
            const std::string you = "Player (you)";
            ui.text({at[0] + (nameW - 3 - ui.textWidth(you, kText)) / 2, y + (kRow - kText) / 2}, you, kText, ink);
        } else {
            turn(ui, {at[0], y, nameW - 3, kRow}, std::string(dk2::game::aiLevelName(dk2::game::AiLevel(setupAi_[i]))) + " " + say(2121, "Keeper"),
                 setupAi_[i], int(dk2::game::AiLevel::Count), kText, ink);
        }
        if (sides) {
            ui.fill({at[1], y, sideW - 3, kRow}, rgba(0, 0, 0, 130));
            const int f = setupFaction_[i];
            turn(ui, {at[1], y, sideW - 3, kRow}, f > 0 ? setupFactions_[std::size_t(f - 1)].second : say(2121, "Keeper"), setupFaction_[i],
                 int(setupFactions_.size()) + 1, 17, palette::boneLit);
        }
        ui.fill({at[2], y, allyW - 3, kRow}, rgba(0, 117, 36, 110));
        turn(ui, {at[2], y, allyW - 3, kRow}, kTeams[std::size_t(setupTeam_[i])], setupTeam_[i], int(kTeams.size()), 17, palette::boneLit);
        ui.fill({at[3], y, tickW - 3, kRow}, rgba(0, 117, 36, 110));
        if (i > 0 && tick.texture != 0) ui.image({at[3] + (tickW - 3 - 26) / 2, y + 5, 26, 26}, tick.texture);  // a computer is always ready
    }
    y += 10;
    if (settingsOpen_) {
        static const std::vector<std::string> kGold = {"The map's", "10000", "25000", "50000", "100000"};
        static const std::vector<std::string> kSeeds = {"Any", "1", "2", "3", "4", "5", "6", "7", "8", "9"};
        const auto row = [&](const std::string& s, int& value, const std::vector<std::string>& values) {
            ui.fill({left, y, tableW - 3, kRow}, rgba(0, 0, 0, 130));
            ui.text({left + 14, y + (kRow - kText) / 2}, s, kText, palette::boneLit);
            turn(ui, {left + tableW * 0.5f, y, tableW * 0.5f - 3, kRow}, values[std::size_t(value)], value, int(values.size()), kText, palette::boneLit);
            y += kRow + 2;
        };
        row("Starting gold", setupGold_, kGold);
        row("Chance (seed)", setupSeed_, kSeeds);
        y += 8;
    }
    std::optional<Choice> chosen;
    if (link(ui, left + tableW * 0.25f, y + 12, "Host a game", 24)) chosen = setupChoice(true);
    if (link(ui, left + tableW * 0.72f, y + 12, "Join a game", 24)) { joinOpen_ = true; setupLevel_.clear(); return std::nullopt; }

    const Rect yes{left + width - 52, safe.y + safe.h - 72, 52, 52}, no{yes.x - 60, yes.y, 52, 52};
    if (plate(ui, no, kCancel, kCancelLit, "X", 28) || ui.pressed(dk2::ui::NavKey::Back) > 0) {
        setupLevel_.clear();
        if (tab_ == Kind::Skirmish) home_ = true;  // (a custom map: back to their list)
        return std::nullopt;
    }
    if (plate(ui, yes, kConfirm, kConfirmLit, "OK", 28)) chosen = setupChoice(false);
    if (chosen) setupLevel_.clear();
    return chosen;
}

// The original's Map Select: the maps, how many play on each and its size; the picked one's picture beside them.
void Menu::mapChooser(dk2::ui::Ui& ui) {
    const auto say = [&](std::uint32_t id, const char* plain) { return word ? word(id, plain) : std::string(plain); };
    const Rect safe = ui.safeArea();
    backdrop(ui);
    const float width = std::min(safe.w - 48, safe.h * 1.3f), left = safe.x + (safe.w - width) / 2;
    const float mapW = width * 0.32f, tableW = width - mapW - 36, top = safe.y + safe.h * 0.045f;
    glowing(ui, safe.x + safe.w / 2, say(2800, "Map Select"), top, 52, rgba(255, 128, 32), rgba(255, 96, 0));
    float y = top + 84, foot = 0;
    const Rect yes{left + width - 52, safe.y + safe.h - 72, 52, 52}, no{yes.x - 60, yes.y, 52, 52};
    constexpr float kRow = 34, kText = 21;
    const float nameW = tableW * 0.54f, playW = tableW * 0.2f, sizeW = tableW - nameW - playW;
    const auto cells = [&](const Rect& r, const std::string& a, const std::string& b, const std::string& c, std::uint32_t ink) {
        const float ty = r.y + (r.h - kText) / 2;
        ui.text({r.x + 14, ty}, a, kText, ink);
        ui.text({r.x + nameW + (playW - ui.textWidth(b, kText)) / 2, ty}, b, kText, ink);
        ui.text({r.x + nameW + playW + (sizeW - 14 - ui.textWidth(c, kText)) / 2, ty}, c, kText, ink);
    };
    const Rect head{left, y, tableW, kRow + 2};
    ui.fill(head, rgba(110, 110, 110, 130));
    cells(head, say(1544, "Map Name"), say(2960, "Players"), say(1545, "Size"), palette::boneLit);
    y += kRow + 5;
    const Rect view{left, y, tableW, yes.y - 16 - y};
    ui.fill(view, rgba(0, 0, 0, 130));
    dk2::ui::ScrollView scroll(ui, view, dk2::ui::Ui::id("maps", std::uint64_t(tab_)));
    dk2::ui::Column rows(scroll.content(), 2);
    for (const std::string& level : levels_[int(tab_)]) {
        const Rect r = rows.next(kRow);
        if (!scroll.visible(r)) continue;
        const bool whole = r.y >= view.y - 1 && r.y + r.h <= view.y + view.h + 1;
        ui.focus(r, dk2::ui::Ui::id(level, 0x3a9));
        const dk2::ui::Ui::Press p = whole ? ui.press(r) : dk2::ui::Ui::Press{};
        if (level == choosing_) ui.fill(r, rgba(255, 85, 0, 130));
        else if (p.hovered) ui.fill(r, rgba(255, 160, 60, 50));
        const MapFacts& f = facts(level);
        cells(r, entries_[level].name, std::to_string(f.players), std::to_string(f.width) + " x " + std::to_string(f.height),
              level == choosing_ || p.hovered ? palette::boneLit : palette::bone);
        if (p.tapped) choosing_ = level;
    }
    scroll.end(rows.used());
    mapCard(ui, {left + width - mapW, 0, mapW, 0}, top + 84, choosing_, foot);
    if (plate(ui, no, kCancel, kCancelLit, "X", 28) || ui.pressed(dk2::ui::NavKey::Back) > 0) { choosing_.clear(); return; }
    if (plate(ui, yes, kConfirm, kConfirmLit, "OK", 28)) {
        if (choosing_ != setupLevel_) openSetup(choosing_);
        choosing_.clear();
    }
}

void Menu::openSetup(const std::string& level) {
    setupLevel_ = lastMap_ = level;
    setupKeepers_ = keepers ? keepers(level) : std::vector<std::string>{};
    if (setupKeepers_.empty()) setupKeepers_ = {"Keeper 1"};
    setupAi_.assign(setupKeepers_.size(), aiLevel_);
    setupTeam_.assign(setupKeepers_.size(), 0);
    setupFaction_.assign(setupKeepers_.size(), 0);
    setupFactions_ = factions ? factions() : decltype(setupFactions_){};
}

bool Menu::showKind(const std::string& name) {
    static const char* kNames[] = {"campaign", "secret", "pet", "skirmish", "custom"};
    for (int k = 0; k < int(Kind::Count); ++k)
        if (lower(name) == kNames[k]) { tab_ = Kind(k); home_ = false; return true; }
    return false;
}

bool Menu::showSetup(const std::string& level) {
    for (const Kind k : {Kind::Skirmish, Kind::Custom})
        for (const std::string& l : levels_[int(k)])
            if (lower(l) == lower(level)) { tab_ = k; home_ = false; openSetup(l); return true; }
    return false;
}

// The chosen kind's levels: a row each - its number, its name, where the campaign stands with it.
std::optional<Menu::Choice> Menu::list(dk2::ui::Ui& ui, Rect view, float text, float rowHeight) {
    namespace w = dk2::ui;
    w::Theme t;
    t.text = text;
    const bool skirmish = tab_ == Kind::Skirmish || tab_ == Kind::Custom;
    const std::vector<std::string>& levels = levels_[int(tab_)];
    if (levels.empty()) {
        w::Theme small;
        small.text = type::body;
        w::label(ui, small, {view.x + 6, view.y, view.w - 6, rowHeight},
                 tab_ == Kind::Custom ? "No custom maps: put a map's files in a mod's Data/editor/maps." : "Nothing here.", small.dim);
        return std::nullopt;
    }
    float numberWidth = 0;  // the numbers' column, as wide as the widest
    for (const std::string& level : levels) numberWidth = std::max(numberWidth, ui.textWidth(entries_[level].number, text));
    if (numberWidth > 0) numberWidth += 26;
    w::ScrollView scroll(ui, view, w::Ui::id("levels", std::uint64_t(tab_)));
    w::Column rows(scroll.content(), 2);
    std::optional<Choice> chosen;
    for (const std::string& level : levels) {
        const Rect r = rows.next(rowHeight);
        if (!scroll.visible(r)) continue;
        const Entry& e = entries_[level];
        const bool locked = (tab_ == Kind::Campaign || tab_ == Kind::Secret) && open_ && !open_(level);
        const bool done = tab_ == Kind::Campaign && won_ && won_(level);
        const bool whole = r.y >= view.y - 1 && r.y + r.h <= view.y + view.h + 1;  // only whole rows take taps
        ui.focus(r, w::Ui::id(level, 0x1e7e1));  // walked to with the arrows: lit as under the pointer, its shot up, Enter plays it
        const w::Ui::Press pr = whole ? ui.press(r) : w::Ui::Press{};
        const bool hot = pr.hovered && !locked;
        if (pr.hovered) shown_ = level;
        if (hot) w::rowGlow(ui, t, r, true);
        else if (level == shown_ && !e.shot.empty()) w::rowGlow(ui, t, r, false);  // the one whose shot is up
        const std::uint32_t ink = locked ? palette::faint : hot ? t.inkHot : t.ink;
        const float y = r.y + (r.h - text) / 2;
        if (numberWidth > 0)
            ui.text({r.x + numberWidth - 14 - ui.textWidth(e.number, text), y}, e.number, text, locked ? palette::faint : t.accentLit);
        ui.text({r.x + numberWidth + (numberWidth > 0 ? 0.0f : 12.0f), y}, e.name, text, ink);
        if (done || locked) {  // on the right: a won level's mark, a locked one's word
            const std::string mark = done ? "Conquered" : "Locked";
            const float small = type::body;
            ui.text({r.x + r.w - 12 - ui.textWidth(mark, small), r.y + (r.h - small) / 2}, mark, small,
                    done ? palette::won : palette::faint);
        }
        if (!pr.tapped || locked) continue;
        if (skirmish && keepers) {  // the set-up first
            openSetup(level);
        } else {
            Choice c;
            c.level = level;
            c.skirmish = skirmish;
            c.aiLevel = aiLevel_;
            chosen = c;
        }
    }
    scroll.end(rows.used());
    return chosen;
}

void Menu::loadArt(dk2::ui::Ui& ui) {
    if (artLoaded_) return;
    artLoaded_ = true;
    std::vector<std::string> pictures = {kBackdrop, kLogo, kCancel, kCancelLit, kConfirm, kConfirmLit};
    for (const auto& [level, e] : entries_)
        if (!e.shot.empty()) {
            pictures.push_back(e.shot);
            if (kindOf(level) == Kind::Campaign) pictures.push_back(subShot(e.shot));
        } else {
            pictures.push_back("map:" + level);
        }
    pictures.insert(pictures.end(), moviePictures.begin(), moviePictures.end());
    ui.needPictures(pictures);
    if (!overScene) ui.setBackdrop(kBackdrop);
}

std::optional<Menu::Choice> Menu::frame(dk2::ui::Ui& ui) {
    namespace w = dk2::ui;
    loadArt(ui);
    if (!netStatus.empty()) {  // a game for two being arranged: only that
        const Rect safe = ui.safeArea();
        w::Theme t = theme(safe);
        if (!narrow(safe)) t.text = 17;
        const float width = std::min(640.0f, safe.w - 32), height = t.pad * 2 + t.title + t.gap * 2 + 2 + t.row * 2.5f + 8 + 8 + 4;
        backdrop(ui);
        const Rect inner = w::panel(ui, t, {safe.x + (safe.w - width) / 2, safe.y + (safe.h - height) / 2, width, height}, "A game over the network");
        w::Column col(inner, 8);
        {  // what is awaited, broken to the panel's width
            const std::vector<std::string> lines = ui.wrap(netStatus, t.text, inner.w - 12);
            const w::Rect r = col.next(t.row * 1.5f);
            float y = r.y + std::max(0.0f, (r.h - float(lines.size()) * (t.text + 4)) / 2);
            for (const std::string& l : lines) {
                ui.text({r.x + 6, y}, l, t.text, t.ink);
                y += t.text + 4;
            }
        }
        const std::vector<Rect> buttons = w::row(col.next(t.row + 4), netAction.empty() ? std::vector<float>{1} : std::vector<float>{1, 2}, t.gap);
        if (w::button(ui, t, buttons[0], "Back") || ui.pressed(w::NavKey::Back)) netCancelled = true;
        if (!netAction.empty() && w::primaryButton(ui, t, buttons[1], netAction)) netActed = true;
        return std::nullopt;
    }
    if (joinOpen_) return join(ui);
    if (briefing_) return missionBriefing(ui);
    if (!setupLevel_.empty()) return setup(ui);
    const Rect safe = ui.safeArea();
    w::Theme t = theme(safe);
    backdrop(ui);
    const bool skirmish = tab_ == Kind::Skirmish || tab_ == Kind::Custom;
    std::vector<std::string> difficulty;  // the skirmish presets' names
    for (int k = 0; k < int(dk2::game::AiLevel::Count); ++k) difficulty.push_back(dk2::game::aiLevelName(dk2::game::AiLevel(k)));
    const w::Ui::Picture logo = ui.picture(kLogo);

    if (narrow(safe)) home_ = false;  // its panel shows the levels always
    if (narrow(safe)) {  // one column: the logo, the kinds as tabs, the list, the two buttons
        static const std::vector<std::string> kTabs = {"Campaign", "Secret", "Pet", "Skirmish", "Custom"};
        // Over the hall the panel takes the screen's lower part: the hall and its map show above it.
        const float top = overScene ? safe.h * 0.42f : 8.0f;
        const Rect box{safe.x + 8, safe.y + top, safe.w - 16, safe.h - top - 8};
        w::Theme plain = t;
        const Rect inner = w::panel(ui, plain, box, logo.texture ? "" : "Dungeon Keeper II");
        w::Column col(inner, t.gap);
        if (logo.texture) {
            const float h = std::min(64.0f, (overScene ? safe.h : inner.h) * 0.14f), wd = h * logo.w / logo.h;
            if (overScene) ui.image({safe.x + (safe.w - wd) / 2, safe.y + 10, wd, h}, logo.texture);  // over the hall, not in the panel
            else ui.image({inner.x + (inner.w - wd) / 2, col.next(h).y, wd, h}, logo.texture);
        }
        int tab = int(tab_);
        if (w::tabs(ui, t, col.next(t.row + 4), tab, kTabs)) tab_ = Kind(tab);
        if (skirmish) w::choice(ui, t, col.next(t.row), "Computer keepers", aiLevel_, difficulty);
        std::vector<std::pair<const char*, const std::function<void()>*>> foot;  // the buttons there are, in a row
        const std::function<void()> load = [&] { loadForTwo = false; onLoad(); }, hostSaved = [&] { loadForTwo = true; onLoad(); };
        if (onLoad) foot.push_back({"Load", &load});
        if (onLoad) foot.push_back({"Host save", &hostSaved});  // a saved game for two: the same list
        if (onMovies) foot.push_back({"Movies", &onMovies});
        if (onOptions) foot.push_back({"Options", &onOptions});
        if (onQuit) foot.push_back({"Quit", &onQuit});
        const float footer = foot.empty() ? 0 : t.row + 4 + t.gap;
        const std::optional<Choice> chosen = list(ui, col.next(inner.y + inner.h - col.y - footer), 14, t.row);
        if (!foot.empty()) {
            const std::vector<Rect> b = w::row(col.next(t.row + 4), std::vector<float>(foot.size(), 1.0f), t.gap);
            for (std::size_t i = 0; i < foot.size(); ++i)
                if (w::button(ui, t, b[i], foot[i].first)) (*foot[i].second)();
        }
        return chosen;
    }

    // Two columns in the middle of the screen: the logo over the kinds, the shot and the two
    // buttons on the left; the chosen kind's panel on the right.
    // Over the hall the two columns stand at the screen's sides - the kinds on the left, the levels'
    // panel a narrow one on the right - and the hall, with the map on its table, shows between them.
    const float width = overScene ? safe.w - 48 : std::min(safe.w - 48, 1060.0f), height = std::min(safe.h - 40, 780.0f);
    const Rect area{safe.x + (safe.w - width) / 2, safe.y + (safe.h - height) / 2, width, height};
    const float left = overScene ? std::clamp(safe.w * 0.2f, 220.0f, 280.0f) : std::clamp(width * 0.29f, 230.0f, 300.0f), gutter = 28;
    if (overScene && ui.pressed(w::NavKey::Back) > 0) home_ = true;  // Esc: back from the table (or a bay) to the hall's entry
    if (overScene && mapSpot && mapLand && tab_ == Kind::Campaign && !home()) return brief(map(ui, t, area));
    pointed_.clear();
    if (overScene && keepers && tab_ == Kind::Skirmish && !home() && !levels_[int(tab_)].empty()) {  // the original's skirmish screen at once, a map on it
        const std::vector<std::string>& maps = levels_[int(tab_)];
        const auto have = [&](const std::string& l) { return std::find(maps.begin(), maps.end(), l) != maps.end(); };
        openSetup(have(lastMap_) ? lastMap_ : have("No Mans Land") ? "No Mans Land" : maps.front());  // (the original's first)
        return lobby(ui);
    }
    w::Column col({area.x, area.y, left, area.h}, 4);
    const bool low = area.h < 660;  // a short canvas (a 1080-line screen's window): a smaller logo, closer rows
    if (logo.texture) {
        const float wd = low ? left * 0.8f : left, h = wd * logo.h / logo.w;
        ui.image({area.x + (left - wd) / 2, col.next(h).y, wd, h}, logo.texture);
    } else {
        ui.text({area.x + 14, col.next(t.title + 16).y + 8}, "Dungeon Keeper II", t.title, t.accentLit);
    }
    col.next(6);
    w::Theme nav = t;
    nav.text = type::lead;
    // Q and E: the kind before, the kind after (of those there are).
    for (int turn = ui.pressed(w::NavKey::TabRight) - ui.pressed(w::NavKey::TabLeft), k = int(tab_); turn != 0;) {
        k = (k + (turn > 0 ? 1 : int(Kind::Count) - 1)) % int(Kind::Count);
        if (k == int(tab_)) break;
        if (levels_[k].empty() && k != int(Kind::Custom)) continue;
        tab_ = Kind(k);
        home_ = false;
        turn += turn > 0 ? -1 : 1;
    }
    for (int k = 0; k < int(Kind::Count); ++k) {
        if (levels_[k].empty() && k != int(Kind::Custom)) continue;  // a set the game's folder lacks
        if (w::option(ui, nav, col.next(low ? 36 : 40), kKinds[k], !home() && int(tab_) == k)) {  // a plate each, the open one lit
            tab_ = Kind(k);
            home_ = false;
        }
        col.next(0);
    }
    const float buttons = float(2 * int(bool(onLoad)) + int(bool(onMovies)) + int(bool(onOptions)) + int(bool(onQuit))) * (t.row + 4 + 8);
    if (!home()) {  // the shot of the level last pointed at (the campaign's first open one before any), where there is room
        const std::vector<std::string>& levels = levels_[int(tab_)];
        if (std::find(levels.begin(), levels.end(), shown_) == levels.end()) {
            shown_.clear();
            for (const std::string& l : levels)
                if (shown_.empty() || (open_ && open_(l) && !(won_ && won_(l)))) {
                    const bool first = shown_.empty();
                    shown_ = l;
                    if (!first) break;
                }
        }
        const w::Ui::Picture shot = shown_.empty() ? w::Ui::Picture{} : ui.picture(entries_[shown_].shot);
        const float room = area.y + area.h - buttons - col.y - 16;
        if (shot.texture != 0) {
            const float wd = std::min(left - 8, (room - 30) * shot.w / shot.h), h = wd * shot.h / shot.w;
            if (wd >= 130) {
                const Rect r{area.x + (left - wd) / 2, col.y + 14, wd, h};
                ui.fill({r.x - 3, r.y - 3, r.w + 6, r.h + 6}, rgba(0, 0, 0));
                ui.image(r, shot.texture);
                ui.bevel({r.x - 3, r.y - 3, r.w + 6, r.h + 6}, 0, 2.5f, {palette::steelLip.litOut, palette::steelLip.litIn},
                         {palette::steelLip.darkOut, palette::steelLip.darkIn}, {1, -1});
                const Entry& e = entries_[shown_];
                const std::string caption = e.number.empty() ? e.name : e.number + "  -  " + e.name;
                dk2::ui::Theme note = t;
                note.text = type::body;
                ui.text({r.x + (r.w - ui.textWidth(caption, note.text)) / 2 + 1, r.y + r.h + 11}, caption, note.text, rgba(0, 0, 0, 200));
                ui.text({r.x + (r.w - ui.textWidth(caption, note.text)) / 2, r.y + r.h + 10}, caption, note.text, t.ink);
            }
        }
    }
    {  // the buttons at the column's foot
        float y = area.y + area.h - buttons + 8;
        if (onLoad) {
            if (w::button(ui, nav, {area.x, y, left, t.row + 4}, "Load a game")) { loadForTwo = false; onLoad(); }
            y += t.row + 4 + 8;
            if (w::button(ui, nav, {area.x, y, left, t.row + 4}, "Host a saved game")) { loadForTwo = true; onLoad(); }  // the same list: the one picked is hosted for two
            y += t.row + 4 + 8;
        }
        if (onMovies) {
            if (w::button(ui, nav, {area.x, y, left, t.row + 4}, moviesTitle)) onMovies();
            y += t.row + 4 + 8;
        }
        if (onOptions) {
            if (w::button(ui, nav, {area.x, y, left, t.row + 4}, "Options and mods")) onOptions();
            y += t.row + 4 + 8;
        }
        if (onQuit && w::button(ui, nav, {area.x, y, left, t.row + 4}, "Quit")) onQuit();
    }
    if (home()) return std::nullopt;

    const float panelW = overScene ? std::clamp(safe.w * 0.3f, 340.0f, 440.0f) : area.w - left - gutter;
    const Rect box{area.x + area.w - panelW, area.y, panelW, area.h};
    const Rect inner = w::panel(ui, t, box, kKinds[int(tab_)]);
    {  // beside the heading: how many levels or maps there are
        const std::vector<std::string>& levels = levels_[int(tab_)];
        int won = 0;
        for (const std::string& l : levels) won += tab_ == Kind::Campaign && won_ && won_(l) ? 1 : 0;
        const std::string note = tab_ == Kind::Campaign ? std::to_string(won) + " of " + std::to_string(levels.size()) + " conquered"
                                                        : std::to_string(levels.size()) + (skirmish ? " maps" : " levels");
        ui.text({inner.x + inner.w - ui.textWidth(note, type::body), box.y + t.pad + t.title - 16}, note, type::body, t.ink);
    }
    w::Column body(inner, t.gap);
    if (skirmish) {
        w::choice(ui, nav, body.next(t.row), overScene ? "Computers" : "Computer keepers", aiLevel_, difficulty);
        body.next(0);
    }
    return brief(list(ui, body.next(inner.y + inner.h - body.y), 20, 36));
}

std::optional<Menu::Choice> Menu::brief(std::optional<Choice> chosen) {
    if (!chosen || chosen->skirmish || !overScene || !briefing || !chosen->netJoin.empty() || kindOf(chosen->level) > Kind::PetDungeon) return chosen;
    briefingText_ = briefing(chosen->level);
    if (briefingText_.size() < 3) return chosen;
    briefing_ = std::move(chosen);
    narrating_ = false;
    pointed_.clear();
    return std::nullopt;
}

// The original's Mission Briefing (OpenKeeper's notes of its layout): the title, the mission and its land; the
// main objective and the sub objectives, each a bar and its text beside the level's picture; a cross back to
// where the level was picked, a tick into it.
std::optional<Menu::Choice> Menu::missionBriefing(dk2::ui::Ui& ui) {
    namespace w = dk2::ui;
    if (flying && flying()) return std::nullopt;
    const std::string level = briefing_->level;
    if (!narrating_ && narrate) narrate(level, true);
    narrating_ = true;
    const Rect safe = ui.safeArea();
    backdrop(ui);
    const float width = std::min(safe.w - 48, safe.h * 1.25f), left = safe.x + (safe.w - width) / 2;
    const float middle = safe.x + safe.w / 2;
    const std::string& mission = briefingText_[0];
    glowing(ui, middle, briefingTitle, safe.y + safe.h * 0.045f, 52, rgba(255, 128, 32), rgba(255, 96, 0));
    glowing(ui, middle, mission.empty() ? briefingText_[1] : "\"" + mission + "\"  -  " + briefingText_[1], safe.y + safe.h * 0.045f + 64, 30, rgba(230, 200, 140), rgba(120, 70, 0));

    const float pictureW = width * 0.23f, textX = left + pictureW + 18, textW = left + width - textX;
    constexpr float kBar = 34, kLine = 28, kWords = 22;
    const float foot = safe.y + safe.h - 20 - 52;
    float y = safe.y + safe.h * 0.045f + 64 + 30 + 34;
    const Entry& e = entries_[level];
    const auto part = [&](const std::string& heading, const std::vector<std::string>& lines, const std::string& shot, float least) {
        const w::Ui::Picture art = shot.empty() ? w::Ui::Picture{} : ui.picture(shot);
        float h = std::max(least, kBar + 10 + float(lines.size()) * kLine + 10);
        if (art.texture != 0) {
            const float ph = pictureW * art.h / art.w;
            const Rect r{left + 4, y + 3, pictureW - 8, ph - 6};
            ui.fill({r.x - 3, r.y - 3, r.w + 6, r.h + 6}, rgba(0, 0, 0));
            ui.image(r, art.texture);
            ui.bevel({r.x - 3, r.y - 3, r.w + 6, r.h + 6}, 0, 2.5f, {palette::steelLip.litOut, palette::steelLip.litIn},
                     {palette::steelLip.darkOut, palette::steelLip.darkIn}, {1, -1});
            h = std::max(h, ph);
        }
        ui.fill({textX, y, textW, kBar}, rgba(255, 85, 0, 120));
        ui.text({textX + 12, y + 5}, heading, 24, rgba(255, 190, 110));
        ui.fill({textX, y + kBar + 4, textW, h - kBar - 4}, rgba(0, 0, 0, 120));
        float line = y + kBar + 12;
        for (const std::string& l : lines) { ui.text({textX + 12, line}, l, kWords, palette::boneLit); line += kLine; }
        y += h + 24;
    };
    const float least = std::min(150.0f, (foot - y) / 2 - 24);
    part(mainObjective, ui.wrap(briefingText_[2], kWords, textW - 24), e.shot, least);
    std::vector<std::string> subs;
    for (std::size_t i = 3; i < briefingText_.size(); ++i) {
        if (briefingText_[i].empty()) continue;
        bool first = true;
        for (const std::string& l : ui.wrap(briefingText_[i], kWords, textW - 24 - 20)) { subs.push_back((first ? "-  " : "    ") + l); first = false; }
    }
    if (!subs.empty()) part(subObjective, subs, kindOf(level) == Kind::Campaign ? subShot(e.shot) : std::string(), least);

    const Rect tick{left + width - 52, foot, 52, 52}, cross{tick.x - 60, foot, 52, 52};
    const bool leave = plate(ui, cross, kCancel, kCancelLit, "X", 28) || ui.pressed(w::NavKey::Back) > 0;
    const bool start = plate(ui, tick, kConfirm, kConfirmLit, "OK", 28) || ui.pressed(w::NavKey::Activate) > 0;
    if (!leave && !start) return std::nullopt;
    if (narrate) narrate(level, false);
    std::optional<Choice> chosen = std::exchange(briefing_, std::nullopt);
    if (leave) return std::nullopt;
    chosen->briefed = true;
    return chosen;
}

// The campaign on the hall's table, as the original has it: the map alone, a cross to leave it. The land
// under the pointer rises (the session draws it) and shows its name; a tap plays it. NATIVE POLICY: the name
// and the list of levels, folded to a button beside the cross (unfolded it covers the map's right side).
std::optional<Menu::Choice> Menu::map(dk2::ui::Ui& ui, const dk2::ui::Theme& t, dk2::ui::Rect area) {
    namespace w = dk2::ui;
    w::Theme nav = t;
    nav.text = type::lead;
    std::optional<Choice> chosen;
    float right = area.x + area.w;  // of the map's own part of the screen
    if (listOpen_) {
        const float panelW = std::clamp(ui.safeArea().w * 0.3f, 340.0f, 440.0f);
        const Rect box{right - panelW, area.y, panelW, area.h};
        const Rect inner = w::panel(ui, t, box, kKinds[int(Kind::Campaign)]);
        const std::vector<std::string>& levels = levels_[int(Kind::Campaign)];
        int won = 0;
        for (const std::string& l : levels) won += won_ && won_(l) ? 1 : 0;
        const std::string note = std::to_string(won) + " of " + std::to_string(levels.size()) + " conquered";
        ui.text({inner.x + inner.w - ui.textWidth(note, type::body), box.y + t.pad + t.title - 16}, note, type::body, t.ink);
        w::Column body(inner, t.gap);
        chosen = list(ui, body.next(inner.y + inner.h - body.y - t.row - 4 - t.gap), 20, 36);
        if (w::button(ui, nav, body.next(t.row + 4), "Hide list")) listOpen_ = false;
        right = box.x - 12;
    }
    const Rect cross{right - 52, area.y + area.h - 52, 52, 52}, fold{cross.x - 12 - 140, cross.y + (52 - t.row - 4) / 2, 140, t.row + 4};
    if (plate(ui, cross, kCancel, kCancelLit, "X", t.title)) home_ = true;
    if (!listOpen_ && w::button(ui, nav, fold, "Level list")) listOpen_ = true;

    const Rect table{0, 0, right, ui.canvas().y};
    const w::Ui::Press p = ui.press(table);
    const w::Vec2 pointer = ui.pointer();
    const bool free = table.contains(pointer) && !cross.contains(pointer) && (listOpen_ || !fold.contains(pointer));
    const std::string land = free ? mapLand(pointer) : std::string();
    std::string pointed;
    for (const Kind kind : {Kind::Campaign, Kind::Secret})
        for (const std::string& level : levels_[int(kind)])
            if (!land.empty() && lower(level) == land) pointed = level;
    pointed_.clear();
    w::Vec2 at{};
    if (pointed.empty() || chosen || !mapSpot(pointed, at)) return chosen;
    const bool locked = open_ && !open_(pointed), won = won_ && won_(pointed);
    if (!locked) pointed_ = lower(pointed);
    if (kindOf(pointed) == Kind::Campaign) shown_ = pointed;
    const Entry& e = entries_[pointed];
    const std::string label = e.number + "  " + e.name + (locked ? "  -  locked" : won ? "  -  conquered" : "");
    const float tw = ui.textWidth(label, 20) + 24;
    const Rect tip{std::clamp(at.x - tw / 2, area.x, right - tw), std::max(8.0f, std::min(at.y, pointer.y) - 52), tw, 32};
    ui.fill(tip, palette::slate);
    ui.bevel(tip, 0, 1.5f, {palette::steelLip.litOut, palette::steelLip.litIn}, {palette::steelLip.darkOut, palette::steelLip.darkIn}, {1, -1});
    ui.text({tip.x + 12, tip.y + 6}, label, 20, locked ? t.dim : t.inkHot);
    if (p.tapped && !locked) {
        Choice c;
        c.level = pointed;
        c.aiLevel = aiLevel_;
        chosen = c;
    }
    return chosen;
}

}  // namespace native_game
