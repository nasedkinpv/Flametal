#pragma once
// A stack of screens (a menu, its options, a confirm on top): the top one
// draws and takes the input each frame; what it returns pushes another,
// goes back, or closes the stack. Screens are the game's (native_game/ui);
// this is only the plumbing.
#include "dk2_ui/Widgets.h"

#include <memory>
#include <vector>

namespace dk2::ui {

class Screen {
public:
    virtual ~Screen() = default;
    struct Result {
        enum class Go : std::uint8_t { Stay, Push, Back, Replace, Close } go = Go::Stay;
        std::unique_ptr<Screen> next;  // Push / Replace
        static Result stay() { return {}; }
        static Result back() { return {Go::Back, nullptr}; }
        static Result close() { return {Go::Close, nullptr}; }
        static Result push(std::unique_ptr<Screen> s) { return {Go::Push, std::move(s)}; }
        static Result replace(std::unique_ptr<Screen> s) { return {Go::Replace, std::move(s)}; }
    };
    // One frame; `back` is the platform's back (Esc, a two-finger tap).
    virtual Result frame(Ui& ui, const Theme& theme, bool back) = 0;
};

class ScreenStack {
public:
    bool open() const { return !stack_.empty(); }
    void push(std::unique_ptr<Screen> s) { stack_.push_back(std::move(s)); }
    void clear() { stack_.clear(); }
    // Draws and runs the top screen; false once the stack has closed.
    bool frame(Ui& ui, const Theme& theme, bool back) {
        if (stack_.empty()) return false;
        Screen::Result r = stack_.back()->frame(ui, theme, back);
        using Go = Screen::Result::Go;
        switch (r.go) {
        case Go::Stay: break;
        case Go::Push: stack_.push_back(std::move(r.next)); break;
        case Go::Back: stack_.pop_back(); break;
        case Go::Replace: stack_.back() = std::move(r.next); break;
        case Go::Close: stack_.clear(); break;
        }
        return !stack_.empty();
    }

private:
    std::vector<std::unique_ptr<Screen>> stack_;
};

}  // namespace dk2::ui
