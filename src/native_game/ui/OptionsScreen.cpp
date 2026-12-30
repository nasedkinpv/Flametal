#include "ui/OptionsScreen.h"
#include "UserPaths.h"

#include <algorithm>
#include <cstdio>

namespace native_game::ui {
namespace {

namespace w = dk2::ui;
using Result = w::Screen::Result;

const char* groupTitle(const std::string& g) {
    return g == "graphics" ? "Graphics" : g == "audio" ? "Sound" : g == "interface" ? "Interface" : g == "game" ? "Game" : g == "mods" ? "Mods" : "Other";
}

class Options : public w::Screen {
public:
    Options(Settings& s, std::function<void(const std::string&)> changed, std::vector<ModInfo> mods)
        : s_(s), changed_(std::move(changed)), mods_(std::move(mods)) {
        for (const SettingSpec& spec : settingSpecs())
            if (groups_.empty() || groups_.back() != spec.group()) groups_.push_back(spec.group());
        groups_.push_back("mods");  // empty too: it says where mods go
    }
    Result frame(w::Ui& ui, const w::Theme& theme, bool back) override {
        if (back) return Result::back();
        const w::Vec2 c = ui.canvas();
        // Where there is room (a monitor, a tablet on its side) its words are as large as the pause
        // menu's and the level menu's; a small window keeps the theme's.
        w::Theme t = theme;
        const bool roomy = c.x >= 900 && c.y >= 600;
        if (roomy) {
            t.text = std::max(t.text, 17.0f);
            t.title = std::max(t.title, w::type::title);
            t.row = std::max(t.row, 38.0f);
        }
        w::shade(ui, t);
        const float height = std::min(c.y - 40, roomy ? 720.0f : 640.0f);  // the same on every tab, whatever it holds
        const float width = std::min(roomy ? 780.0f : 660.0f, c.x - 32);
        const w::Rect box{(c.x - width) / 2, (c.y - height) / 2, width, height};
        w::Column col(w::panel(ui, t, box, "Options"), t.gap);
        std::vector<std::string> names;
        for (const std::string& g : groups_) names.push_back(groupTitle(g));
        w::tabs(ui, t, col.next(t.row + 4), tab_, names);
        const std::string& group = groups_[std::size_t(tab_)];
        w::Theme note = t;  // what a row is for, under the list: two lines of small words, never past the panel
        note.text = std::max(w::type::caption, t.text - 3);
        const float noteHeight = 2 * (note.text + 3);
        const float footer = t.row + t.gap + noteHeight + t.gap;
        const w::Rect view = col.next(box.y + box.h - t.pad - col.y - footer - t.gap);
        w::ScrollView list(ui, view, w::Ui::id("options", std::uint64_t(tab_)));
        w::Column rows(list.content(), t.gap);
        std::string help;
        if (group == "mods") {
            modRows(ui, t, list, rows, help);
            list.end(rows.used());
            notes(ui, note, col.next(noteHeight), help.empty() ? "Graphics switch at once; gameplay and content from the next new game." : help, !help.empty());
            if (w::button(ui, t, col.next(t.row), "Back")) return Result::back();
            return Result::stay();
        }
        for (const SettingSpec& spec : settingSpecs()) {
            if (spec.group() != group) continue;
            const w::Rect r = rows.next(t.row);
            if (!list.visible(r)) continue;
            std::string label = spec.label;
            if (spec.takes == SettingSpec::Takes::Restart) label += " *";
            if (spec.takes == SettingSpec::Takes::NextLevel) label += " +";
            float v = s_.get(spec.key);
            bool moved = false;
            switch (spec.kind) {
            case SettingSpec::Kind::Toggle: {
                bool on = v != 0;
                moved = w::toggle(ui, t, r, label, on);
                v = on ? 1 : 0;
                break;
            }
            case SettingSpec::Kind::Number: {
                char shown[24];
                const bool percent = spec.percent || (spec.max <= 1 && spec.step < 1);
                std::snprintf(shown, sizeof shown, percent ? "%.0f%%" : spec.step >= 1 ? "%.0f" : "%.2f", double(percent ? v * 100 : v));
                moved = w::slider(ui, t, r, label, v, spec.min, spec.max, spec.step, shown);
                break;
            }
            case SettingSpec::Kind::Choice: {
                int index = int(v);
                moved = w::choice(ui, t, r, label, index, spec.options);
                v = float(index);
                break;
            }
            }
            if (ui.press(r).hovered && !spec.help.empty()) help = spec.help;
            if (moved && s_.set(spec.key, v) && changed_) changed_(spec.key);
        }
        list.end(rows.used());
        notes(ui, note, col.next(noteHeight), help.empty() ? "* after a restart   + from the next level" : help, !help.empty());
        const std::vector<w::Rect> b = w::row(col.next(t.row), {1, 1}, t.gap);
        if (w::button(ui, t, b[0], "Defaults")) {
            s_.reset(group);
            for (const SettingSpec& spec : settingSpecs())
                if (spec.group() == group && changed_) changed_(spec.key);
        }
        if (w::button(ui, t, b[1], "Back")) return Result::back();
        return Result::stay();
    }

private:
    // Small words in `r`, broken to its width, as many lines as it holds (the last ends in dots if cut).
    static void notes(w::Ui& ui, const w::Theme& t, w::Rect r, const std::string& text, bool lit = false) {
        std::vector<std::string> lines = ui.wrap(text, t.text, r.w - 12);
        const std::size_t fit = std::max<std::size_t>(1, std::size_t(r.h / (t.text + 3)));
        if (lines.size() > fit) {
            lines.resize(fit);
            lines.back() += " ...";
        }
        float y = r.y;
        for (const std::string& l : lines) {
            ui.text({r.x + 6, y}, l, t.text, lit ? t.ink : t.dim);
            y += t.text + 3;
        }
    }
    // A mod a row: on/off with its kind, its description under it.
    // `help`: the pointed mod's description whole (its row holds a line of it).
    void modRows(w::Ui& ui, const w::Theme& t, w::ScrollView& list, w::Column& rows, std::string& help) {
        if (mods_.empty()) {
            w::label(ui, t, rows.next(t.row), "No mods found.", t.ink);
            w::label(ui, t, rows.next(t.text), "Put a mod's folder in Mods: the game's Documents on an iPad (the Files app),", t.dim);
#if defined(__APPLE__)
            w::label(ui, t, rows.next(t.text), "~/Library/Application Support/Dungeon Keeper II/Mods on a Mac.", t.dim);
#else
            w::label(ui, t, rows.next(t.text), userDataDir() + "/Mods elsewhere.", t.dim);
#endif
            return;
        }
        for (const ModInfo& m : mods_) {
            const w::Rect r = rows.next(t.row), under = rows.next(t.text);
            if (!list.visible(r) && !list.visible(under)) continue;
            const auto at = std::find(s_.mods.begin(), s_.mods.end(), m.name);
            bool on = at != s_.mods.end();
            if (w::toggle(ui, t, r, m.title + "  [" + modKindName(m.kind) + "]", on)) {
                if (on) s_.mods.push_back(m.name);
                else s_.mods.erase(at);
                if (changed_) changed_("mods");
            }
            std::string when = m.changesGame() ? "from the next new game" : m.textures && !m.render ? "after a restart" : "at once";
            std::string about = !m.problem.empty() ? "mod.toml: " + m.problem : m.description.empty() ? m.name : m.description;
            w::Theme small = t;
            small.text = std::max(w::type::caption, t.text - 3);
            const std::string tail = "  (" + when + ")";
            w::label(ui, small, {under.x + 6, under.y - 4, under.w - 6, under.h},
                     w::elide(ui, about, small.text, under.w - 12 - ui.textWidth(tail, small.text)) + tail, !m.problem.empty() ? w::palette::bad : t.dim);
            if (ui.press(r).hovered || ui.press(under).hovered) help = about;
        }
    }

    Settings& s_;
    std::function<void(const std::string&)> changed_;
    std::vector<ModInfo> mods_;
    std::vector<std::string> groups_;
    int tab_ = 0;
};

}  // namespace

std::unique_ptr<w::Screen> optionsScreen(Settings& settings, std::function<void(const std::string&)> changed, std::vector<ModInfo> mods) {
    return std::make_unique<Options>(settings, std::move(changed), std::move(mods));
}

}  // namespace native_game::ui
