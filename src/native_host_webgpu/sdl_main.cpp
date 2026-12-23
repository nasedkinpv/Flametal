// The player on Linux and Windows (and, for development, macOS): an SDL3 window, its input gathered
// into the state GameSession reads, the same Player (HostPlayer.h: arguments, level menu, mods,
// GameSession) the Metal shell drives, drawn by the WebGPU host core (WebGpuCore.cpp).
// plans/portability.md.
#include "HostPlayer.h"
#include "GameFolder.h"
#include "UserPaths.h"

#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>
#if defined(__EMSCRIPTEN__)
#include <emscripten/emscripten.h>
#endif
#if !defined(__EMSCRIPTEN__) && !defined(_WIN32)
#include "WindowIcon.inc"  // src/icon/window: the icon's pictures (tools/icon/make_icons.py from dk2.icon)
#include "lodepng.h"
#endif

#include <algorithm>
#include <cmath>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

using native_host::Player;

namespace {

// SDL scancodes (USB HID positions) as the DirectInput scan codes the game reads its keys by.
std::uint8_t scanCode(SDL_Scancode code) {
    static const std::uint8_t kLetters[26] = {0x1E, 0x30, 0x2E, 0x20, 0x12, 0x21, 0x22, 0x23, 0x17, 0x24, 0x25, 0x26, 0x32,
                                              0x31, 0x18, 0x19, 0x10, 0x13, 0x1F, 0x14, 0x16, 0x2F, 0x11, 0x2D, 0x15, 0x2C};
    if (code >= SDL_SCANCODE_A && code <= SDL_SCANCODE_Z) return kLetters[code - SDL_SCANCODE_A];
    if (code >= SDL_SCANCODE_1 && code <= SDL_SCANCODE_0) return std::uint8_t(0x02 + (code - SDL_SCANCODE_1));
    if (code >= SDL_SCANCODE_F1 && code <= SDL_SCANCODE_F10) return std::uint8_t(0x3B + (code - SDL_SCANCODE_F1));
    static const struct { SDL_Scancode sdl; std::uint8_t dik; } kKeys[] = {
        {SDL_SCANCODE_ESCAPE, 0x01}, {SDL_SCANCODE_MINUS, 0x0C}, {SDL_SCANCODE_EQUALS, 0x0D}, {SDL_SCANCODE_BACKSPACE, 0x0E},
        {SDL_SCANCODE_TAB, 0x0F}, {SDL_SCANCODE_LEFTBRACKET, 0x1A}, {SDL_SCANCODE_RIGHTBRACKET, 0x1B}, {SDL_SCANCODE_RETURN, 0x1C},
        {SDL_SCANCODE_LCTRL, 0x1D}, {SDL_SCANCODE_SEMICOLON, 0x27}, {SDL_SCANCODE_APOSTROPHE, 0x28}, {SDL_SCANCODE_GRAVE, 0x29},
        {SDL_SCANCODE_LSHIFT, 0x2A}, {SDL_SCANCODE_BACKSLASH, 0x2B}, {SDL_SCANCODE_COMMA, 0x33}, {SDL_SCANCODE_PERIOD, 0x34},
        {SDL_SCANCODE_SLASH, 0x35}, {SDL_SCANCODE_RSHIFT, 0x36}, {SDL_SCANCODE_KP_MULTIPLY, 0x37}, {SDL_SCANCODE_LALT, 0x38},
        {SDL_SCANCODE_SPACE, 0x39}, {SDL_SCANCODE_CAPSLOCK, 0x3A}, {SDL_SCANCODE_NUMLOCKCLEAR, 0x45}, {SDL_SCANCODE_SCROLLLOCK, 0x46},
        {SDL_SCANCODE_KP_7, 0x47}, {SDL_SCANCODE_KP_8, 0x48}, {SDL_SCANCODE_KP_9, 0x49}, {SDL_SCANCODE_KP_MINUS, 0x4A},
        {SDL_SCANCODE_KP_4, 0x4B}, {SDL_SCANCODE_KP_5, 0x4C}, {SDL_SCANCODE_KP_6, 0x4D}, {SDL_SCANCODE_KP_PLUS, 0x4E},
        {SDL_SCANCODE_KP_1, 0x4F}, {SDL_SCANCODE_KP_2, 0x50}, {SDL_SCANCODE_KP_3, 0x51}, {SDL_SCANCODE_KP_0, 0x52},
        {SDL_SCANCODE_KP_PERIOD, 0x53}, {SDL_SCANCODE_F11, 0x57}, {SDL_SCANCODE_F12, 0x58}, {SDL_SCANCODE_KP_ENTER, 0x9C},
        {SDL_SCANCODE_RCTRL, 0x9D}, {SDL_SCANCODE_KP_DIVIDE, 0xB5}, {SDL_SCANCODE_RALT, 0xB8}, {SDL_SCANCODE_HOME, 0xC7},
        {SDL_SCANCODE_UP, 0xC8}, {SDL_SCANCODE_PAGEUP, 0xC9}, {SDL_SCANCODE_LEFT, 0xCB}, {SDL_SCANCODE_RIGHT, 0xCD},
        {SDL_SCANCODE_END, 0xCF}, {SDL_SCANCODE_DOWN, 0xD0}, {SDL_SCANCODE_PAGEDOWN, 0xD1}, {SDL_SCANCODE_INSERT, 0xD2},
        {SDL_SCANCODE_DELETE, 0xD3}, {SDL_SCANCODE_LGUI, 0xDB}, {SDL_SCANCODE_RGUI, 0xDC},
    };
    for (const auto& k : kKeys)
        if (k.sdl == code) return k.dik;
    return 0;
}

// The window's own icon, where a window carries one: X11 (_NET_WM_ICON), a Wayland compositor with
// xdg-toplevel-icon-v1 (the others take the icon of the desktop entry named by the app id:
// tools/native/desktop-entry.sh), the Dock on a Mac. The smallest picture is the icon at 100 %, the
// larger ones what SDL takes on denser screens - but for X11, where SDL (3.4) hands over the first
// picture alone: there the 128-pixel one, which panels and switchers scale down. Not on Windows (SDL
// gives the window the program's icon resource, flametal.rc, at the size each place asks for) nor
// in a page (its links).
void setWindowIcon(SDL_Window* window) {
#if !defined(__EMSCRIPTEN__) && !defined(_WIN32)
    const char* driver = SDL_GetCurrentVideoDriver();
    const bool one = driver != nullptr && std::strcmp(driver, "x11") == 0;
    SDL_Surface* icon = nullptr;
    for (const auto& file : kWindowIcons) {
        std::vector<unsigned char> rgba;
        unsigned w = 0, h = 0;
        if (lodepng::decode(rgba, w, h, file.png, file.size) != 0 || (one && w != 128)) continue;
        SDL_Surface* borrowed = SDL_CreateSurfaceFrom(int(w), int(h), SDL_PIXELFORMAT_RGBA32, rgba.data(), int(w * 4));
        SDL_Surface* image = borrowed != nullptr ? SDL_DuplicateSurface(borrowed) : nullptr;
        SDL_DestroySurface(borrowed);
        if (image == nullptr) continue;
        if (icon == nullptr) {
            icon = image;
        } else {
            SDL_AddSurfaceAlternateImage(icon, image);
            SDL_DestroySurface(image);  // the icon holds it now
        }
    }
    if (icon != nullptr) SDL_SetWindowIcon(window, icon);  // may fail (plain Wayland): the desktop entry's icon then
    SDL_DestroySurface(icon);
#else
    (void)window;
#endif
}

// Where the player's HD pack lives when it has one: in the player's data folder (UserPaths.h).
std::string defaultPack() { return native_game::userDataDir() + "/resource-pack/textures"; }

// The first start (or --choose-game): the system's own dialogs ask for the player's copy of the game
// - a message, then the folder picker (the desktop portal on Linux, the shell's on Windows) - until
// a folder holds it or the player gives up (empty).
std::string askGameFolder() {
#if defined(__EMSCRIPTEN__)
    return {};  // the page asks (web/shell.html) and names the folder with --game
#else
    if (!SDL_Init(SDL_INIT_VIDEO)) return {};
    std::string note;
    for (;;) {
        const std::string text =
            note + "Flametal is a new engine for Dungeon Keeper 2. It plays from the original game's files, which are not included.\n\n"
                   "Choose the folder your copy is installed in (GOG, Steam, the CD or an EA install): the one with a Data folder inside.\n\n"
                   "The files are only read, never changed, and the folder is remembered.";
        const SDL_MessageBoxButtonData buttons[] = {
            {SDL_MESSAGEBOX_BUTTON_RETURNKEY_DEFAULT, 1, "Choose Folder..."},
            {SDL_MESSAGEBOX_BUTTON_ESCAPEKEY_DEFAULT, 0, "Quit"},
        };
        const SDL_MessageBoxData box{SDL_MESSAGEBOX_INFORMATION, nullptr, "Flametal needs your copy of Dungeon Keeper 2", text.c_str(), 2, buttons, nullptr};
        int pressed = 0;
        if (!SDL_ShowMessageBox(&box, &pressed) || pressed != 1) return {};
        struct Pick { bool done = false, failed = false; std::string path; } pick;
        const char* home = std::getenv("HOME");
#if defined(_WIN32)
        home = std::getenv("USERPROFILE");
#endif
        SDL_ShowOpenFolderDialog(
            [](void* user, const char* const* list, int) {
                auto* p = static_cast<Pick*>(user);
                if (list == nullptr) p->failed = true;
                else if (list[0] != nullptr) p->path = list[0];
                p->done = true;
            },
            &pick, nullptr, home, false);
        while (!pick.done) {  // the dialog answers through the event loop
            SDL_Event e;
            if (SDL_WaitEventTimeout(&e, 50) && e.type == SDL_EVENT_QUIT) return {};  // Ctrl-C, SIGTERM
        }
        if (pick.failed) {
            const std::string why = std::string("No folder picker here (") + SDL_GetError() + ").\n\nStart the game with --game \"<your Dungeon Keeper 2 folder>\".";
            SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "Flametal needs your copy of Dungeon Keeper 2", why.c_str(), nullptr);
            return {};
        }
        if (pick.path.empty()) continue;  // cancelled: the question again, Quit is there
        const std::string found = native_game::gameFolderAt(pick.path);
        if (!found.empty()) return found;
        note = "That folder has no Dungeon Keeper 2 in it:\n" + pick.path + "\n\n";
    }
#endif
}

class Input {
public:
    // host_pid: any nonzero id of this host (the world camera ignores keys and the wheel from a host
    // that names none - with 0 there, WASD and zooming did nothing in this shell).
    Input() { state_ = {}; state_.host_pid = 1; }
    void setActive(bool active) {
        if (active) {
            state_.flags |= DK2M_INPUT_ACTIVE;
        } else {  // nothing stays held behind another window
            state_.flags &= ~std::uint32_t(DK2M_INPUT_ACTIVE | DK2M_INPUT_CURSOR_VALID);
            state_.buttons = 0;
            std::memset(state_.keys, 0, sizeof state_.keys);
        }
    }
    void pointer(float x, float y, int w, int h) {
        const bool inside = (state_.flags & DK2M_INPUT_ACTIVE) != 0 && w > 0 && h > 0 && x >= 0 && y >= 0 && x < w && y < h;
        if (inside) {
            state_.cursor_x = x / float(w);
            state_.cursor_y = y / float(h);  // from the top, as the Metal shell gives it
            state_.flags |= DK2M_INPUT_CURSOR_VALID;
        } else {
            state_.flags &= ~std::uint32_t(DK2M_INPUT_CURSOR_VALID);
        }
    }
    void button(std::uint16_t button, bool pressed) {
        const std::uint32_t mask = 1u << button;  // a click shorter than a frame still lands, as an event too
        if (((state_.buttons & mask) != 0) == pressed) return;
        state_.buttons ^= mask;
        state_.events[state_.event_write++ % DK2M_INPUT_EVENT_CAPACITY] = {DK2M_INPUT_EVENT_BUTTON, button, pressed ? 1 : 0};
    }
    void key(SDL_Scancode code, bool pressed) {
        const std::uint8_t dik = scanCode(code);
        if (dik == 0 || (state_.flags & DK2M_INPUT_ACTIVE) == 0) return;
        const std::uint8_t mask = std::uint8_t(1u << (dik & 7));
        if (((state_.keys[dik >> 3] & mask) != 0) == pressed) return;
        if (pressed) state_.keys[dik >> 3] |= mask;
        else state_.keys[dik >> 3] &= std::uint8_t(~mask);
        // As an event too: a key down and up again within a frame is still pressed in a menu.
        state_.events[state_.event_write++ % DK2M_INPUT_EVENT_CAPACITY] = {DK2M_INPUT_EVENT_KEY, dik, pressed ? 1 : 0};
    }
    // SDL's wheel: a notch is 1, up and right positive.
    void wheel(float x, float y) {
        state_.wheel_y += std::uint32_t(std::clamp<long>(std::lround(y * 120.0f), -120, 120));  // the camera's: a notch is 120
        // The interface's lists (DK2M_INPUT_EVENT_SCROLL). A wheel sends whole notches. A touchpad sends
        // parts of one, which SDL made from the distance the system measured: Wayland's axis value / 10
        // (SDL_waylandevents.c WAYLAND_WHEEL_AXIS_UNIT), Cocoa's points x 0.1, the browser's pixels / 100 -
        // so that distance is had back and the list moves as far as the fingers did. (All of it went in as
        // notches before: a touchpad's 5 pixels were half a notch.)
#if defined(__EMSCRIPTEN__)
        // The browser's pixels, a touchpad's and a wheel's alike (Chrome: 100 or so a notch); no one
        // event moves a list more than a notch of ours (MouseGestures::kNotch).
        scroll(DK2M_SCROLL_POINTS_Y, std::clamp(-y * 100.0f, -48.0f, 48.0f));
        scroll(DK2M_SCROLL_POINTS_X, std::clamp(x * 100.0f, -48.0f, 48.0f));
#elif defined(_WIN32)
        // Windows: a precision touchpad sends parts of a notch (of WHEEL_DELTA), meant as that part of
        // a notch's way.
        scroll(DK2M_SCROLL_NOTCHES_Y, -y);
        scroll(DK2M_SCROLL_NOTCHES_X, x);
#else
        const auto whole = [](float v) { return v == std::round(v); };
        scroll(whole(y) ? DK2M_SCROLL_NOTCHES_Y : DK2M_SCROLL_POINTS_Y, whole(y) ? -y : -y * 10.0f);
        scroll(whole(x) ? DK2M_SCROLL_NOTCHES_X : DK2M_SCROLL_POINTS_X, whole(x) ? x : x * 10.0f);
#endif
    }
    void scroll(std::uint16_t code, float amount) {
        if (const long value = std::lround(amount * 64.0f); value != 0)
            state_.events[state_.event_write++ % DK2M_INPUT_EVENT_CAPACITY] = {DK2M_INPUT_EVENT_SCROLL, code, std::int32_t(std::clamp<long>(value, -64 * 4096, 64 * 4096))};
    }
    const DK2MInputState& frame() {
        state_.sequence += 2;  // even: a complete state
        ++state_.heartbeat;
        return state_;
    }

private:
    DK2MInputState state_;
};

}  // namespace

// A failure that ends the game: on stderr, and in a message box too when a player started it (from a
// launcher there is no terminal to read it in).
int fail(const std::string& message, [[maybe_unused]] bool show = true) {
    std::fprintf(stderr, "native_play: %s\n", message.c_str());
#if !defined(__EMSCRIPTEN__)
    if (show) SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "Dungeon Keeper II", message.c_str(), nullptr);
#endif
    return 2;
}

// The window's loop: events in, one frame out; false when it ends.
struct Loop {
    std::unique_ptr<Player> player;
    SDL_Window* window;
    Input input;
    bool fullscreen;
    std::string error;

    bool step() {
        bool running = true;
        SDL_Event e;
        while (SDL_PollEvent(&e)) {
            int w = 0, h = 0;
            SDL_GetWindowSize(window, &w, &h);
            switch (e.type) {
                case SDL_EVENT_QUIT:
                case SDL_EVENT_WINDOW_CLOSE_REQUESTED: running = false; break;
                case SDL_EVENT_WINDOW_FOCUS_GAINED: input.setActive(true); break;
                case SDL_EVENT_WINDOW_FOCUS_LOST: input.setActive(false); break;
                case SDL_EVENT_MOUSE_MOTION: input.pointer(e.motion.x, e.motion.y, w, h); break;
                case SDL_EVENT_WINDOW_MOUSE_LEAVE: input.pointer(-1, -1, w, h); break;
                case SDL_EVENT_MOUSE_BUTTON_DOWN:
                case SDL_EVENT_MOUSE_BUTTON_UP:
                    input.pointer(e.button.x, e.button.y, w, h);
                    if (e.button.button == SDL_BUTTON_LEFT || e.button.button == SDL_BUTTON_RIGHT)
                        input.button(std::uint16_t(e.button.button == SDL_BUTTON_LEFT ? 0 : 1), e.type == SDL_EVENT_MOUSE_BUTTON_DOWN);
                    break;
                case SDL_EVENT_MOUSE_WHEEL: input.wheel(e.wheel.x, e.wheel.y); break;
                case SDL_EVENT_KEY_DOWN:
                    if (!e.key.repeat && (e.key.scancode == SDL_SCANCODE_F11 || (e.key.scancode == SDL_SCANCODE_RETURN && (e.key.mod & SDL_KMOD_ALT)))) {
                        fullscreen = !fullscreen;
                        SDL_SetWindowFullscreen(window, fullscreen);
                        break;  // not the game's key
                    }
                    if (!e.key.repeat) input.key(e.key.scancode, true);
                    break;
                case SDL_EVENT_KEY_UP:
                    if (!e.key.repeat) input.key(e.key.scancode, false);
                    break;
                default: break;
            }
        }
        int w = 0, h = 0, pw = 0, ph = 0;
        SDL_GetWindowSize(window, &w, &h);
        SDL_GetWindowSizeInPixels(window, &pw, &ph);
        player->resize(std::uint32_t(w), std::uint32_t(h));
        player->core->resize(std::uint32_t(pw), std::uint32_t(ph));
        player->pixels(std::uint32_t(ph));
        if (!player->frame(input.frame(), error)) {
            if (!error.empty()) fail(error);
            running = false;
        }
        return running;
    }
    int end() {
        player->report();
        player.reset();
        SDL_DestroyWindow(window);
        SDL_Quit();
        return error.empty() ? 0 : 2;
    }
};

int main(int argc, char** argv) {
    // Who the windows belong to, before SDL starts: the Wayland app id and the X11 class, by which a
    // desktop finds dev.native.flametal.desktop and its icon for the window (tools/native/desktop-entry.sh).
    SDL_SetAppMetadata("Dungeon Keeper II", nullptr, "dev.native.flametal");
    // The shell's own: --fullscreen (F11 or Alt+Enter switch it while playing); the rest the Player's.
    bool fullscreen = false;
    std::vector<char*> rest;
    for (int i = 0; i < argc; ++i)
        if (std::strcmp(argv[i], "--fullscreen") == 0) fullscreen = true;
        else rest.push_back(argv[i]);
    argc = int(rest.size());
    argv = rest.data();
    native_host::PlayerArguments args;
    args.host.resourcePack = defaultPack();
    std::string error;
    if (!args.parse(argc, argv, error)) {
        std::fprintf(stderr, "native_play: %s\n", error.c_str());
        return 2;
    }
#if !defined(__EMSCRIPTEN__)
    if (const char* base = SDL_GetBasePath()) args.shippedIn(base);  // a release: config/ and mods/ beside the program
#endif
    if (!native_host::findGame(args, [&] { return args.capturePath.empty() ? askGameFolder() : std::string(); })) {
        std::fprintf(stderr, "native_play: no Dungeon Keeper 2 folder (--game DIR)\n");
        return 2;
    }
    auto player = std::make_unique<Player>(std::move(args));
    if (!player->start(error)) return fail(error, player->arguments().capturePath.empty());  // before any window
    const native_host::PlayerArguments& a = player->arguments();
    if (!a.capturePath.empty()) {  // a capture (checks, CI): no window, the frames drawn offscreen until the one written
        player->core = native_host::HostCore::create(nullptr, a.host, error);
        if (!player->core) {
            std::fprintf(stderr, "native_play: %s\n", error.c_str());
            return 2;
        }
        Input input;
        input.setActive(true);
        // No window, so no SDL to turn Ctrl-C or a kill into a quit: taken here, so the run ends as any other
        // (a network game says it leaves, the statistics are printed).
        static volatile std::sig_atomic_t stop = 0;
        std::signal(SIGINT, [](int) { stop = 1; });
        std::signal(SIGTERM, [](int) { stop = 1; });
        while (stop == 0) {
            player->resize(a.viewW, a.viewH);
            player->core->resize(a.viewW * 2, a.viewH * 2);  // a Retina-sized frame, as the Mac's captures
            player->pixels(a.viewH * 2);
            if (!player->frame(input.frame(), error)) break;
        }
        player->report();
        player.reset();
        if (!error.empty()) std::fprintf(stderr, "native_play: %s\n", error.c_str());
        return error.empty() ? 0 : 2;
    }
    if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_EVENTS)) return fail(std::string("SDL: ") + SDL_GetError());
    SDL_Window* window = SDL_CreateWindow("Dungeon Keeper II", int(a.viewW), int(a.viewH), SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY);
    if (window == nullptr) return fail(std::string("window: ") + SDL_GetError());
    SDL_SetWindowMinimumSize(window, 640, 480);
    setWindowIcon(window);
    if (fullscreen) SDL_SetWindowFullscreen(window, true);  // the desktop's mode: no mode change, no blackout
    SDL_HideCursor();  // the game draws its own hand
    player->core = native_host::HostCore::create(window, a.host, error);
    if (!player->core) return fail(error + "\n\nThe game draws with Vulkan, Direct3D 12 or Metal through WebGPU: a current graphics driver is needed.");
    // The loop's state outlives main in the browser (the page calls step() each animation frame).
    auto* loop = new Loop{std::move(player), window, Input{}, fullscreen, {}};
    loop->input.setActive(true);
#if defined(__EMSCRIPTEN__)
    emscripten_set_main_loop_arg([](void* l) {
        if (!static_cast<Loop*>(l)->step()) {
            emscripten_cancel_main_loop();
            static_cast<Loop*>(l)->end();
        }
    }, loop, 0, false);
    return 0;
#else
    while (loop->step()) {}
    const int code = loop->end();
    delete loop;
    return code;
#endif
}
