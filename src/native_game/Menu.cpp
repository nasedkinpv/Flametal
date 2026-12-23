#include "Menu.h"
#include "dk2_data/DataFiles.h"

#include "dk2_game/ComputerKeeperPresets.h"
#include "dk2_ui/Widgets.h"

#include <algorithm>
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

// The skirmish set-up (the original's skirmish screen, our widgets): a row a keeper - you, then the
// computers, each its difficulty - each keeper's side (a mod's faction, if any), its team (alone, or 1-4: the same number allied), the
// starting gold, the seed; Start or Back.
std::optional<Menu::Choice> Menu::setup(dk2::ui::Ui& ui) {
    namespace w = dk2::ui;
    const Rect safe = ui.safeArea();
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
    static const std::int32_t kGoldValues[] = {0, 10000, 25000, 50000, 100000};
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
        chosen = c;
        setupLevel_.clear();
    }
    if (w::button(ui, t, buttons[0], "Back") || ui.pressed(w::NavKey::Back)) setupLevel_.clear();
    return chosen;
}

void Menu::openSetup(const std::string& level) {
    setupLevel_ = level;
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
        if (lower(name) == kNames[k]) { tab_ = Kind(k); return true; }
    return false;
}

bool Menu::showSetup(const std::string& level) {
    for (const Kind k : {Kind::Skirmish, Kind::Custom})
        for (const std::string& l : levels_[int(k)])
            if (lower(l) == lower(level)) { tab_ = k; openSetup(l); return true; }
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
    std::vector<std::string> pictures = {kBackdrop, kLogo};
    for (const auto& [level, e] : entries_)
        if (!e.shot.empty()) pictures.push_back(e.shot);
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
    if (!setupLevel_.empty()) return setup(ui);
    const Rect safe = ui.safeArea();
    w::Theme t = theme(safe);
    backdrop(ui);
    const bool skirmish = tab_ == Kind::Skirmish || tab_ == Kind::Custom;
    std::vector<std::string> difficulty;  // the skirmish presets' names
    for (int k = 0; k < int(dk2::game::AiLevel::Count); ++k) difficulty.push_back(dk2::game::aiLevelName(dk2::game::AiLevel(k)));
    const w::Ui::Picture logo = ui.picture(kLogo);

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
        turn += turn > 0 ? -1 : 1;
    }
    for (int k = 0; k < int(Kind::Count); ++k) {
        if (levels_[k].empty() && k != int(Kind::Custom)) continue;  // a set the game's folder lacks
        if (w::option(ui, nav, col.next(low ? 36 : 40), kKinds[k], int(tab_) == k)) tab_ = Kind(k);  // a plate each, the open one lit
        col.next(0);
    }
    const float buttons = float(2 * int(bool(onLoad)) + int(bool(onOptions)) + int(bool(onQuit))) * (t.row + 4 + 8);
    {  // the shot of the level last pointed at (the campaign's first open one before any), where there is room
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
    {  // the two buttons at the column's foot
        float y = area.y + area.h - buttons + 8;
        if (onLoad) {
            if (w::button(ui, nav, {area.x, y, left, t.row + 4}, "Load a game")) { loadForTwo = false; onLoad(); }
            y += t.row + 4 + 8;
            if (w::button(ui, nav, {area.x, y, left, t.row + 4}, "Host a saved game")) { loadForTwo = true; onLoad(); }  // the same list: the one picked is hosted for two
            y += t.row + 4 + 8;
        }
        if (onOptions) {
            if (w::button(ui, nav, {area.x, y, left, t.row + 4}, "Options and mods")) onOptions();
            y += t.row + 4 + 8;
        }
        if (onQuit && w::button(ui, nav, {area.x, y, left, t.row + 4}, "Quit")) onQuit();
    }

    const float panelW = overScene ? std::clamp(safe.w * 0.3f, 340.0f, 440.0f) : area.w - left - gutter;
    const Rect box{area.x + area.w - panelW, area.y, panelW, area.h};
    const Rect inner = w::panel(ui, t, box, kKinds[int(tab_)]);
    {  // beside the heading: how far the campaign has come, or how many maps there are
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
    std::optional<Choice> chosen = list(ui, body.next(inner.y + inner.h - body.y), 20, 36);
    // The campaign's levels on the hall's map: a mark over each land - gold where it may be played,
    // green where it is conquered, dark where it is locked; pointed at, its name (and its row lit, its
    // shot up); a tap plays it. NATIVE POLICY: the pointing and the green mark are ours; the arrows are the map's own.
    if (overScene && mapSpot && tab_ == Kind::Campaign && !chosen) {
        std::string pointed;
        w::Vec2 pointedAt{};
        for (const std::string& level : levels_[int(Kind::Campaign)]) {
            w::Vec2 at{};
            if (!mapSpot(level, at)) continue;
            if (at.x < area.x + left + 8 || at.x > box.x - 8) continue;  // under the columns
            const bool locked = open_ && !open_(level), won = won_ && won_(level);
            const Rect hit{at.x - 16, at.y - 16, 32, 32};
            const w::Ui::Press p = ui.press(hit);
            // The map's own arrows stand over a land that may be played (the hall draws them); a mark of
            // ours only over a conquered land, and under the pointer.
            if (!p.hovered && !won) continue;
            const float k = p.hovered && !locked ? 9.0f : 5.5f;
            const std::uint32_t colour = locked ? palette::faint : won ? palette::won : palette::emberLit;
            const auto diamond = [&](float r, std::uint32_t c) {
                const w::Vertex n{at.x, at.y - r, 0, 0, c}, e{at.x + r, at.y, 0, 0, c}, s2{at.x, at.y + r, 0, 0, c}, w2{at.x - r, at.y, 0, 0, c};
                ui.triangle({{n, e, s2}}, 0);
                ui.triangle({{n, s2, w2}}, 0);
            };
            if (p.hovered) { pointed = level; pointedAt = at; shown_ = level; }
            diamond(k + 2.5f, palette::alpha(palette::black, 220));
            diamond(k, colour);
            if (p.tapped && !locked) {
                Choice c;
                c.level = level;
                c.aiLevel = aiLevel_;
                chosen = c;
            }
        }
        if (!pointed.empty()) {
            const Entry& e = entries_[pointed];
            const bool locked = open_ && !open_(pointed);
            const std::string label = e.number + "  " + e.name + (locked ? "  -  locked" : won_ && won_(pointed) ? "  -  conquered" : "");
            const float tw = ui.textWidth(label, 20) + 24;
            const Rect tip{std::clamp(pointedAt.x - tw / 2, area.x + left + 8, box.x - 8 - tw), pointedAt.y - 52, tw, 32};
            ui.fill(tip, palette::slate);
            ui.bevel(tip, 0, 1.5f, {palette::steelLip.litOut, palette::steelLip.litIn}, {palette::steelLip.darkOut, palette::steelLip.darkIn}, {1, -1});
            ui.text({tip.x + 12, tip.y + 6}, label, 20, locked ? t.dim : t.inkHot);
        }
    }
    return chosen;
}

}  // namespace native_game
