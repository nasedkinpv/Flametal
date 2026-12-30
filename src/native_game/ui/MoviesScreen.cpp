#include "ui/MoviesScreen.h"

#include <algorithm>

namespace native_game::ui {
namespace {

namespace w = dk2::ui;
using Result = w::Screen::Result;

constexpr const char* kLit = "M-Hilight.png";
constexpr const char* kUnavailable = "M-Unavailable-0.png";
constexpr float kShape = 56.0f / 72.0f;  // the pictures' own

class Movies : public w::Screen {
public:
    Movies(std::vector<MovieEntry> movies, MovieWords words, std::function<void(const std::string&)> play)
        : movies_(std::move(movies)), words_(std::move(words)), play_(std::move(play)) {}

    Result frame(w::Ui& ui, const w::Theme& theme, bool back) override {
        if (back) return Result::back();
        ui.needPictures(moviePictures(movies_));
        const w::Vec2 c = ui.canvas();
        w::Theme t = theme;  // where there is room, words as large as the other menus'
        if (c.x >= 900 && c.y >= 600) {
            t.text = std::max(t.text, 17.0f);
            t.title = std::max(t.title, w::type::title);
            t.row = std::max(t.row, 40.0f);
        }
        w::shade(ui, t);
        // Seven pictures a row where there is room, so that all of them show at once; fewer on a narrow screen.
        const float gap = 12, words = t.text + 10;
        const int count = int(movies_.size()), across = std::clamp(int((c.x - 32 - t.pad * 2) / 130), 2, 7), rows = (count + across - 1) / across;
        const float around = t.pad * 2 + t.title + t.gap * 3 + 2 + t.row;
        const float fits = ((c.y - 40 - around) / float(std::max(rows, 1)) - words - gap) / kShape;
        const float most = (c.x - 32 - t.pad * 2 - 16) / float(across) - gap, wide = std::min(most, std::clamp(fits, 100.0f, 150.0f)), high = wide * kShape;
        const float width = float(across) * (wide + gap) + 16 + t.pad * 2, height = std::min(c.y - 40, around + float(rows) * (high + words + gap));
        const w::Rect box{(c.x - width) / 2, (c.y - height) / 2, width, height};
        w::Column col(w::panel(ui, t, box, words_.title), t.gap);
        const w::Rect view = col.next(box.y + box.h - t.pad - col.y - t.row - t.gap);
        w::ScrollView list(ui, view, w::Ui::id("movies"));
        const w::Rect in = list.content();
        const float left = in.x + (in.w - float(across) * (wide + gap) + gap) / 2;
        std::string chosen;
        for (int i = 0; i < count; ++i) {
            const MovieEntry& e = movies_[std::size_t(i)];
            const w::Rect r{left + float(i % across) * (wide + gap), in.y + float(i / across) * (high + words + gap), wide, high};
            if (!list.visible({r.x, r.y, r.w, r.h + words})) continue;
            w::Ui::Press p;
            if (e.seen) {
                ui.focus(r, w::Ui::id("movie", std::uint64_t(i)));
                p = ui.press(r);
            }
            const w::Ui::Picture art = ui.picture(e.seen ? e.picture : std::string(kUnavailable)), lit = ui.picture(kLit);
            ui.fill(r, w::rgba(0, 0, 0));
            if (art.texture != 0) ui.image(r, art.texture);
            if (p.hovered && lit.texture != 0) ui.image(r, lit.texture);
            const std::string& title = e.seen ? e.title : words_.unavailable;
            const float size = e.seen ? t.text : std::min(t.text, 15.0f);
            ui.text({r.x + (r.w - ui.textWidth(title, size)) / 2, r.y + r.h + 3}, title, size, !e.seen ? t.dim : p.hovered ? t.inkHot : t.ink);
            if (p.tapped) chosen = e.movie;
        }
        list.end(float(rows) * (high + words + gap) - gap);
        const bool leave = w::button(ui, t, col.next(t.row), "Back");
        if (!chosen.empty()) play_(chosen);
        return leave ? Result::back() : Result::stay();
    }

private:
    std::vector<MovieEntry> movies_;
    MovieWords words_;
    std::function<void(const std::string&)> play_;
};

}  // namespace

std::vector<std::string> moviePictures(const std::vector<MovieEntry>& movies) {
    std::vector<std::string> names{kLit, kUnavailable};
    for (const MovieEntry& e : movies) names.push_back(e.picture);
    return names;
}

std::unique_ptr<w::Screen> moviesScreen(std::vector<MovieEntry> movies, MovieWords words, std::function<void(const std::string&)> play) {
    return std::make_unique<Movies>(std::move(movies), std::move(words), std::move(play));
}

}  // namespace native_game::ui
