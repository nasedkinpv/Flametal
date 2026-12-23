#include "ui/PauseMenu.h"

#include <algorithm>
#include <cstdio>

namespace native_game::ui {
namespace {

namespace w = dk2::ui;
using Result = w::Screen::Result;

// A centred panel of a width, as tall as `rows` rows need.
w::Rect centred(w::Ui& ui, const w::Theme& t, float width, int rows) {
    const w::Vec2 c = ui.canvas();
    const float wd = std::min(width, c.x - 32), h = t.pad * 2 + t.title + t.gap * 2 + 2 + float(rows) * (t.row + t.gap) - t.gap;
    return {(c.x - wd) / 2, std::max(16.0f, (c.y - h) / 2), wd, std::min(h, c.y - 32)};
}

// Asks, then does `act` on yes.
class Confirm : public w::Screen {
public:
    Confirm(std::string title, std::string text, std::function<void()> act)
        : title_(std::move(title)), text_(std::move(text)), act_(std::move(act)) {}
    Result frame(w::Ui& ui, const w::Theme& t, bool back) override {
        if (back) return Result::back();
        switch (w::confirm(ui, t, title_, text_)) {
        case w::Answer::Yes: act_(); return Result::close();
        case w::Answer::No: return Result::back();
        default: return Result::stay();
        }
    }

private:
    std::string title_, text_;
    std::function<void()> act_;
};

class LoadScreen : public w::Screen {
public:
    explicit LoadScreen(GameActions a) : a_(std::move(a)), saves_(a_.saves ? a_.saves() : std::vector<SaveEntry>{}) {}
    Result frame(w::Ui& ui, const w::Theme& theme, bool back) override {
        if (back) return Result::back();
        const w::Vec2 c = ui.canvas();
        w::Theme t = theme;  // where there is room, words as large as the other menus'
        if (c.x >= 900 && c.y >= 600) {
            t.text = std::max(t.text, 17.0f);
            t.title = std::max(t.title, w::type::title);
            t.row = std::max(t.row, 40.0f);
        }
        w::shade(ui, t);
        // As tall as its saves need (at least four rows), up to the screen's height.
        const float needed = float(std::max<std::size_t>(saves_.size(), 4)) * (t.row + t.gap);
        const float height = std::min(c.y - 40, t.pad * 2 + t.title + t.gap * 2 + 2 + needed + t.gap + t.row + t.gap);
        const float width = std::min(760.0f, c.x - 32);
        const w::Rect box{(c.x - width) / 2, (c.y - height) / 2, width, height};
        w::Column col(w::panel(ui, t, box, "Load a game"), t.gap);
        if (saves_.empty())
            w::label(ui, t, {col.area.x + 6, col.y, col.area.w, t.row}, "No saved games yet. Save from the pause menu (Esc) in a level.", t.dim);
        const w::Rect view = col.next(box.y + box.h - t.pad - col.y - t.row - t.gap);
        w::ScrollView list(ui, view, w::Ui::id("saves"));
        w::Column rows(list.content(), t.gap);
        Result out;
        for (std::size_t i = 0; i < saves_.size(); ++i) {
            const SaveEntry& s = saves_[i];
            const w::Rect r = rows.next(t.row);
            if (!list.visible(r)) continue;
            // A row a save: its name, then its level, how long it was played and when it was saved, small;
            // the row is pressed to load it, Delete stands at its end.
            const std::vector<w::Rect> cells = w::row(r, {6, 1.2f}, t.gap);
            char text[160];
            std::snprintf(text, sizeof text, "%s, %.0f min  -  %s", s.level.c_str(), s.gameMinutes, s.when.c_str());
            ui.focusRow(w::Ui::id(s.path));  // this row's controls (its Delete too) are its own, wherever the list stands
            ui.focus(cells[0], w::Ui::id("save"));
            const w::Ui::Press pr = ui.press(cells[0]);
            ui.fill(cells[0], w::palette::alpha(t.well, 150));
            if (pr.hovered) w::rowGlow(ui, t, cells[0], true);
            w::Theme small = t;
            small.text = std::max(w::type::caption, t.text - 3);
            const float detail = ui.textWidth(text, small.text);
            w::label(ui, t, {cells[0].x + 12, cells[0].y, cells[0].w - detail - 36, cells[0].h}, s.name, pr.hovered ? t.inkHot : t.ink);
            w::label(ui, small, {cells[0].x + cells[0].w - detail - 12, cells[0].y, detail, cells[0].h}, text, t.dim);
            if (pr.tapped) {
                if (s.differentRules) {
                    out = Result::push(std::make_unique<Confirm>("Different game rules",
                        s.legacyReplay ? "This old save replays under new rules and can load differently. Continue?"
                                       : "The saved position will load, but new rules may change what happens next. Continue?",
                        [load = a_.load, path = s.path] { load(path); }));
                } else {
                    a_.load(s.path);
                    out = Result::close();
                }
            }
            if (w::button(ui, t, cells[1], "Delete")) {
                const std::string path = s.path;
                GameActions& a = a_;
                out = Result::push(std::make_unique<Confirm>("Delete this save?", s.name + " cannot be brought back.", [&a, path] {
                    if (a.remove) a.remove(path);
                }));
                saves_.erase(saves_.begin() + std::ptrdiff_t(i));  // gone from the list whatever the answer: it asks again next time
                break;
            }
        }
        ui.focusRow(0);
        list.end(rows.used());
        if (w::button(ui, t, col.next(t.row), "Back")) return Result::back();
        return out;
    }

private:
    GameActions a_;
    std::vector<SaveEntry> saves_;
};

class Pause : public w::Screen {
public:
    explicit Pause(GameActions a) : a_(std::move(a)) {}
    Result frame(w::Ui& ui, const w::Theme& theme, bool back) override {
        if (back) return Result::close();
        w::Theme t = theme;  // a short menu: its words as large as the level menu's
        t.text = std::max(t.text, w::type::lead);
        t.row = std::max(t.row, 40.0f);
        w::shade(ui, t);
        w::Column col(w::panel(ui, t, centred(ui, t, 340, a_.canQuitToMenu ? 7 : 6), "Paused"), t.gap);
        if (w::primaryButton(ui, t, col.next(t.row), "Resume")) return Result::close();
        if (w::button(ui, t, col.next(t.row), message_.empty() ? "Save game" : message_)) {
            std::string error;
            message_ = a_.save && a_.save(error) ? "Saved" : "Could not save: " + error;
        }
        if (w::button(ui, t, col.next(t.row), "Load game")) return Result::push(std::make_unique<LoadScreen>(a_));
        if (w::button(ui, t, col.next(t.row), "Options", bool(a_.options))) return Result::push(a_.options());
        if (w::button(ui, t, col.next(t.row), "Restart level"))
            return Result::push(std::make_unique<Confirm>("Restart this level?", "The game as it stands is lost unless saved.", a_.restart));
        if (a_.canQuitToMenu && w::button(ui, t, col.next(t.row), "Quit to menu"))
            return Result::push(std::make_unique<Confirm>("Quit to the menu?", "The game as it stands is lost unless saved.", a_.quitToMenu));
        if (w::button(ui, t, col.next(t.row), "Quit game"))
            return Result::push(std::make_unique<Confirm>("Quit the game?", "The game as it stands is lost unless saved.", a_.quit));
        return Result::stay();
    }

private:
    GameActions a_;
    std::string message_;
};

}  // namespace

std::unique_ptr<w::Screen> pauseMenu(GameActions actions) { return std::make_unique<Pause>(std::move(actions)); }
std::unique_ptr<w::Screen> loadScreen(GameActions actions) { return std::make_unique<LoadScreen>(std::move(actions)); }

}  // namespace native_game::ui
