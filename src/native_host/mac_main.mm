// native_play: the native game in one process on macOS. The player
// (HostPlayer.h: its arguments, the level menu, GameSession) plays, the host
// core (HostCore.h) draws its frames in this window, and the window's mouse
// and keys go back in as the game's input state (DK2MInputState). One
// thread: each display refresh reads the input, steps the game and submits
// the frame. Everything of AppKit is in this file.
// Camera: WASD/arrows move, Q/E turn, wheel or +/- zoom, R reset.
#import <AppKit/AppKit.h>
#import <QuartzCore/QuartzCore.h>

#include "HostPlayer.h"

#include <algorithm>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <string>
#include <unistd.h>

using native_host::Player;

namespace {

// NSEvent key codes (hardware positions) as the DirectInput scan codes the
// game reads its keys by.
std::uint8_t scanCode(unsigned short keyCode) {
    static const struct { std::uint8_t mac, dik; } kKeys[] = {
        {53, 0x01}, {18, 0x02}, {19, 0x03}, {20, 0x04}, {21, 0x05}, {23, 0x06}, {22, 0x07}, {26, 0x08}, {28, 0x09}, {25, 0x0A},
        {29, 0x0B}, {27, 0x0C}, {24, 0x0D}, {51, 0x0E}, {48, 0x0F}, {12, 0x10}, {13, 0x11}, {14, 0x12}, {15, 0x13}, {17, 0x14},
        {16, 0x15}, {32, 0x16}, {34, 0x17}, {31, 0x18}, {35, 0x19}, {33, 0x1A}, {30, 0x1B}, {36, 0x1C}, {59, 0x1D}, {0, 0x1E},
        {1, 0x1F},  {2, 0x20},  {3, 0x21},  {5, 0x22},  {4, 0x23},  {38, 0x24}, {40, 0x25}, {37, 0x26}, {41, 0x27}, {39, 0x28},
        {50, 0x29}, {56, 0x2A}, {42, 0x2B}, {6, 0x2C},  {7, 0x2D},  {8, 0x2E},  {9, 0x2F},  {11, 0x30}, {45, 0x31}, {46, 0x32},
        {43, 0x33}, {47, 0x34}, {44, 0x35}, {60, 0x36}, {67, 0x37}, {58, 0x38}, {49, 0x39}, {57, 0x3A}, {122, 0x3B}, {120, 0x3C},
        {99, 0x3D}, {118, 0x3E}, {96, 0x3F}, {97, 0x40}, {98, 0x41}, {100, 0x42}, {101, 0x43}, {109, 0x44}, {71, 0x45}, {89, 0x47},
        {91, 0x48}, {92, 0x49}, {78, 0x4A}, {86, 0x4B}, {87, 0x4C}, {88, 0x4D}, {69, 0x4E}, {83, 0x4F}, {84, 0x50}, {85, 0x51},
        {82, 0x52}, {65, 0x53}, {103, 0x57}, {111, 0x58}, {76, 0x9C}, {62, 0x9D}, {75, 0xB5}, {61, 0xB8}, {115, 0xC7}, {126, 0xC8},
        {116, 0xC9}, {123, 0xCB}, {124, 0xCD}, {119, 0xCF}, {125, 0xD0}, {121, 0xD1}, {114, 0xD2}, {117, 0xD3}, {55, 0xDB}, {54, 0xDC},
    };
    for (const auto& k : kKeys)
        if (k.mac == keyCode) return k.dik;
    return 0;
}

NSEventModifierFlags modifierOf(unsigned short keyCode) {
    switch (keyCode) {
        case 56: case 60: return NSEventModifierFlagShift;
        case 59: case 62: return NSEventModifierFlagControl;
        case 58: case 61: return NSEventModifierFlagOption;
        case 54: case 55: return NSEventModifierFlagCommand;
        default: return 0;
    }
}

}  // namespace

// The game's view: a CAMetalLayer over all of it (the game composes for
// whatever size and shape the window has), and the mouse and keys over it
// gathered into the input state GameSession reads.
@interface PlayView : NSView
@property(nonatomic, readonly) CAMetalLayer* metalLayer;
- (void)setActive:(BOOL)active;       // the window has the keys
- (const DK2MInputState&)frameInput;  // the state for the next frame
@end

@implementation PlayView {
    CAMetalLayer* _metalLayer;
    NSTrackingArea* _tracking;
    DK2MInputState _input;
}

- (instancetype)initWithFrame:(NSRect)frame {
    self = [super initWithFrame:frame];
    if (self == nil) return nil;
    self.wantsLayer = YES;
    self.layer.backgroundColor = CGColorGetConstantColor(kCGColorBlack);
    _metalLayer = [CAMetalLayer layer];
    _metalLayer.opaque = YES;
    [self.layer addSublayer:_metalLayer];
    _input = {};
    _input.host_pid = std::uint32_t(getpid());
    return self;
}

- (CAMetalLayer*)metalLayer { return _metalLayer; }
- (BOOL)acceptsFirstResponder { return YES; }
- (BOOL)acceptsFirstMouse:(NSEvent*)event { (void)event; return YES; }

- (void)layout {
    [super layout];
    [CATransaction begin];
    [CATransaction setDisableActions:YES];
    _metalLayer.frame = self.bounds;
    _metalLayer.contentsScale = self.window.backingScaleFactor;
    [CATransaction commit];
    [self.window invalidateCursorRectsForView:self];
}

- (void)viewDidChangeBackingProperties {
    [super viewDidChangeBackingProperties];
    self.needsLayout = YES;
}

- (void)resetCursorRects {  // the game draws its own hand
    static NSCursor* blank = [[NSCursor alloc] initWithImage:[[NSImage alloc] initWithSize:NSMakeSize(1, 1)] hotSpot:NSZeroPoint];
    [self addCursorRect:_metalLayer.frame cursor:blank];
}

- (void)updateTrackingAreas {
    [super updateTrackingAreas];
    if (_tracking != nil) [self removeTrackingArea:_tracking];
    _tracking = [[NSTrackingArea alloc] initWithRect:NSZeroRect
                                             options:NSTrackingMouseEnteredAndExited | NSTrackingMouseMoved | NSTrackingActiveInKeyWindow |
                                                     NSTrackingInVisibleRect | NSTrackingEnabledDuringMouseDrag
                                               owner:self
                                            userInfo:nil];
    [self addTrackingArea:_tracking];
}

- (void)setActive:(BOOL)active {
    if (active) {
        _input.flags |= DK2M_INPUT_ACTIVE;
    } else {  // nothing stays held behind another window
        _input.flags &= ~std::uint32_t(DK2M_INPUT_ACTIVE | DK2M_INPUT_CURSOR_VALID);
        _input.buttons = 0;
        std::memset(_input.keys, 0, sizeof _input.keys);
    }
}

- (const DK2MInputState&)frameInput {
    _input.sequence += 2;  // even: a complete state
    ++_input.heartbeat;    // the host is alive
    return _input;
}

// The cursor in 0..1 of the game's view, y from the top; NO outside it.
- (BOOL)pointer:(NSEvent*)event {
    const NSPoint point = [self convertPoint:event.locationInWindow fromView:nil];
    const CGRect frame = _metalLayer.frame;
    const BOOL valid = (_input.flags & DK2M_INPUT_ACTIVE) != 0 && !CGRectIsEmpty(frame) && NSMouseInRect(point, frame, self.isFlipped);  // (a pointer against the screen's top is on its upper line)
    if (valid) {
        _input.cursor_x = float((point.x - CGRectGetMinX(frame)) / CGRectGetWidth(frame));
        _input.cursor_y = float(1.0 - (point.y - CGRectGetMinY(frame)) / CGRectGetHeight(frame));
        _input.flags |= DK2M_INPUT_CURSOR_VALID;
    } else {
        _input.flags &= ~std::uint32_t(DK2M_INPUT_CURSOR_VALID);
    }
    return valid;
}

// Buttons also go in as events: a click shorter than a frame still lands.
- (void)button:(std::uint16_t)button pressed:(BOOL)pressed {
    const std::uint32_t mask = 1u << button;
    if (((_input.buttons & mask) != 0) == bool(pressed)) return;
    _input.buttons ^= mask;
    _input.events[_input.event_write++ % DK2M_INPUT_EVENT_CAPACITY] = {DK2M_INPUT_EVENT_BUTTON, button, pressed ? 1 : 0};
}

- (void)key:(unsigned short)keyCode pressed:(BOOL)pressed {
    const std::uint8_t dik = scanCode(keyCode);
    if (dik == 0 || (_input.flags & DK2M_INPUT_ACTIVE) == 0) return;
    const std::uint8_t mask = std::uint8_t(1u << (dik & 7));
    if (((_input.keys[dik >> 3] & mask) != 0) == bool(pressed)) return;  // (the system's own repeats of a held key)
    if (pressed) _input.keys[dik >> 3] |= mask;
    else _input.keys[dik >> 3] &= std::uint8_t(~mask);
    // As an event too: a key down and up again within a frame is still pressed in a menu.
    _input.events[_input.event_write++ % DK2M_INPUT_EVENT_CAPACITY] = {DK2M_INPUT_EVENT_KEY, dik, pressed ? 1 : 0};
}

- (void)mouseMoved:(NSEvent*)event { [self pointer:event]; }
- (void)mouseDragged:(NSEvent*)event { [self pointer:event]; }
- (void)rightMouseDragged:(NSEvent*)event { [self pointer:event]; }
- (void)mouseExited:(NSEvent*)event { [self pointer:event]; }
- (void)mouseDown:(NSEvent*)event {
    [self setActive:YES];  // the click that brings the window forward counts
    if ([self pointer:event]) [self button:0 pressed:YES];
}
- (void)mouseUp:(NSEvent*)event {
    [self pointer:event];
    [self button:0 pressed:NO];
}
- (void)rightMouseDown:(NSEvent*)event {
    [self setActive:YES];
    if ([self pointer:event]) [self button:1 pressed:YES];
}
- (void)rightMouseUp:(NSEvent*)event {
    [self pointer:event];
    [self button:1 pressed:NO];
}
- (void)scrollWheel:(NSEvent*)event {
    if (![self pointer:event]) return;
    const double scale = event.hasPreciseScrollingDeltas ? 10.0 : 120.0;  // a wheel notch is 120, as on Windows
    _input.wheel_y += std::uint32_t(std::clamp<long>(lrint(event.scrollingDeltaY * scale), -120, 120));  // the camera's
    // The interface's lists (DK2M_INPUT_EVENT_SCROLL). A touchpad or a Magic Mouse gives the distance
    // in points, with the system's own speed-up and the glide after the fingers lift: the list moves
    // exactly that far. A wheel gives lines, a tenth of one for a slow notch and many for a fast spin:
    // every event is at least a whole notch (as SDL has it on the other host). The "natural" setting
    // is in the sign already; Shift turns a wheel sideways (the system does it).
    const auto notches = [](double lines) { return lines > 0 ? std::ceil(lines) : std::floor(lines); };
    const bool precise = event.hasPreciseScrollingDeltas;
    [self scroll:(precise ? DK2M_SCROLL_POINTS_Y : DK2M_SCROLL_NOTCHES_Y) by:-(precise ? event.scrollingDeltaY : notches(event.scrollingDeltaY))];
    [self scroll:(precise ? DK2M_SCROLL_POINTS_X : DK2M_SCROLL_NOTCHES_X) by:-(precise ? event.scrollingDeltaX : notches(event.scrollingDeltaX))];
}
- (void)scroll:(std::uint16_t)code by:(double)amount {
    if (const long value = lrint(amount * 64); value != 0)
        _input.events[_input.event_write++ % DK2M_INPUT_EVENT_CAPACITY] = {DK2M_INPUT_EVENT_SCROLL, code, std::int32_t(std::clamp<long>(value, -64 * 4096, 64 * 4096))};
}
- (void)keyDown:(NSEvent*)event { [self key:event.keyCode pressed:YES]; }
- (void)keyUp:(NSEvent*)event { [self key:event.keyCode pressed:NO]; }
- (void)flagsChanged:(NSEvent*)event {
    if (const NSEventModifierFlags mask = modifierOf(event.keyCode)) [self key:event.keyCode pressed:(event.modifierFlags & mask) != 0];
}

@end

@interface PlayApp : NSObject <NSApplicationDelegate, NSWindowDelegate>
- (instancetype)initWithPlayer:(std::unique_ptr<Player>)player;
@end

@implementation PlayApp {
    std::unique_ptr<Player> _player;
    NSWindow* _window;
    PlayView* _view;
    CADisplayLink* _link;
    NSTimer* _fast;  // vertical sync off: frames as fast as they go (the display link would hold them to its rate)
    dispatch_source_t _signals[2];
}

- (instancetype)initWithPlayer:(std::unique_ptr<Player>)player {
    self = [super init];
    if (self != nil) _player = std::move(player);
    return self;
}

- (void)applicationDidFinishLaunching:(NSNotification*)notification {
    (void)notification;
    NSMenu* bar = [[NSMenu alloc] init];
    NSMenu* menu = [[NSMenu alloc] init];
    [menu addItemWithTitle:@"Full Screen" action:@selector(toggleFullScreen:) keyEquivalent:@"f"].keyEquivalentModifierMask =
        NSEventModifierFlagCommand | NSEventModifierFlagControl;
    [menu addItemWithTitle:@"Quit" action:@selector(terminate:) keyEquivalent:@"q"];
    [bar addItemWithTitle:@"" action:nil keyEquivalent:@""].submenu = menu;
    NSApp.mainMenu = bar;

    // The Dock icon: beside the executable until the game is a bundle.
    if (NSImage* icon = [[NSImage alloc] initWithContentsOfURL:[NSBundle.mainBundle.executableURL.URLByDeletingLastPathComponent
                                                                   URLByAppendingPathComponent:@"AppIcon.icns"]])
        NSApp.applicationIconImage = icon;

    const native_host::PlayerArguments& args = _player->arguments();
    const NSRect content = NSMakeRect(0, 0, args.viewW, args.viewH);
    _window = [[NSWindow alloc] initWithContentRect:content
                                          styleMask:NSWindowStyleMaskTitled | NSWindowStyleMaskClosable | NSWindowStyleMaskMiniaturizable |
                                                    NSWindowStyleMaskResizable
                                            backing:NSBackingStoreBuffered
                                              defer:NO];
    _window.title = @"Dungeon Keeper II";
    _window.delegate = self;
    _window.contentMinSize = NSMakeSize(640, 480);
    _window.collectionBehavior = NSWindowCollectionBehaviorFullScreenPrimary;
    _window.acceptsMouseMovedEvents = YES;
    _view = [[PlayView alloc] initWithFrame:content];
    _window.contentView = _view;

    [_window center];
    // Traced shadows are judged by the frame period: on a slow display the
    // period alone must not look like a frame over budget.
    native_host::HostOptions options = args.host;
    if (options.rtBudgetMs == native_host::HostOptions().rtBudgetMs)
        options.rtBudgetMs = std::max(options.rtBudgetMs, 1250.0 / std::max<double>(_window.screen.maximumFramesPerSecond, 1));
    std::string error;
    _player->core = native_host::HostCore::create((__bridge void*)_view.metalLayer, options, error);
    if (!_player->core) return [self quit:error];
    [_window makeKeyAndOrderFront:nil];
    [_window makeFirstResponder:_view];
    [NSApp activateIgnoringOtherApps:YES];
    [_view setActive:YES];
    _link = [_view displayLinkWithTarget:self selector:@selector(tick:)];
    [_link addToRunLoop:NSRunLoop.mainRunLoop forMode:NSRunLoopCommonModes];
    // Ctrl-C or kill: the same way out as closing the window.
    const int numbers[2] = {SIGINT, SIGTERM};
    for (int i = 0; i < 2; ++i) {
        signal(numbers[i], SIG_IGN);
        _signals[i] = dispatch_source_create(DISPATCH_SOURCE_TYPE_SIGNAL, numbers[i], 0, dispatch_get_main_queue());
        dispatch_source_set_event_handler(_signals[i], ^{ [NSApp terminate:nil]; });
        dispatch_resume(_signals[i]);
    }
}

- (void)tick:(id)sender {
    (void)sender;
    if (!_player) return;
    // The setting can change in play (Options): the display link or the fast timer, whichever it asks.
    const bool synced = _player->core->vsync();
    if (synced == (_fast != nil)) {
        _link.paused = !synced;
        if (synced) {
            [_fast invalidate];
            _fast = nil;
        } else {
            _fast = [NSTimer timerWithTimeInterval:0.0 target:self selector:@selector(tick:) userInfo:nil repeats:YES];
            [NSRunLoop.mainRunLoop addTimer:_fast forMode:NSRunLoopCommonModes];
        }
    }
    const CGSize points = _view.bounds.size;
    const CGSize pixels = [_view convertSizeToBacking:points];
    _player->resize(std::uint32_t(points.width + 0.5), std::uint32_t(points.height + 0.5));
    _player->core->resize(std::uint32_t(pixels.width + 0.5), std::uint32_t(pixels.height + 0.5));
    _player->pixels(std::uint32_t(pixels.height + 0.5));
    std::string error;
    if (!_player->frame([_view frameInput], error)) [self quit:error];
}

// The level and the core end here, before the process does.
- (void)end {
    [_link invalidate];
    _link = nil;
    [_fast invalidate];
    _fast = nil;
    if (_player) _player->report();
    _player.reset();
}

- (void)quit:(const std::string&)error {
    if (!error.empty()) std::fprintf(stderr, "native_play: %s\n", error.c_str());
    [self end];
    exit(error.empty() ? 0 : 2);
}

- (void)applicationWillTerminate:(NSNotification*)notification {
    (void)notification;
    [self end];
}

- (BOOL)applicationShouldTerminateAfterLastWindowClosed:(NSApplication*)sender {
    (void)sender;
    return YES;
}

- (void)windowDidBecomeKey:(NSNotification*)notification {
    (void)notification;
    [_view setActive:YES];
}

- (void)windowDidResignKey:(NSNotification*)notification {
    (void)notification;
    [_view setActive:NO];
}

@end

// The first start (or --choose-game): an alert, then the open panel, until a folder holds the game
// or the player quits (empty).
static std::string askGameFolder() {
    NSApplication* app = NSApplication.sharedApplication;
    app.activationPolicy = NSApplicationActivationPolicyRegular;
    // The app's own icon on the Dock and in the alert: a bundle's is there already (its layered icon, which a
    // picture set here would replace); beside the program unbundled.
    NSImage* icon = [[NSImage alloc] initWithContentsOfURL:[NSBundle.mainBundle.executableURL.URLByDeletingLastPathComponent
                                                               URLByAppendingPathComponent:@"AppIcon.icns"]];
    if (icon != nil) app.applicationIconImage = icon;
    [app activateIgnoringOtherApps:YES];
    NSString* note = @"";
    for (;;) {
        NSAlert* alert = [[NSAlert alloc] init];
        if (icon != nil) alert.icon = icon;
        alert.messageText = note.length ? @"That folder has no Dungeon Keeper 2 in it" : @"Flametal needs your copy of Dungeon Keeper 2";
        alert.informativeText = [note stringByAppendingString:
            @"Flametal is a new engine for Dungeon Keeper 2. It plays from the original game's files, which are not included.\n\n"
             "Choose the folder your copy is installed in (GOG, Steam, the CD or an EA install): the one with a Data folder inside.\n\n"
             "The files are only read, never changed, and the folder is remembered."];
        [alert addButtonWithTitle:@"Choose Folder…"];
        [alert addButtonWithTitle:@"Quit"];
        if ([alert runModal] != NSAlertFirstButtonReturn) return {};
        NSOpenPanel* panel = [NSOpenPanel openPanel];
        panel.canChooseDirectories = YES;
        panel.canChooseFiles = NO;
        panel.allowsMultipleSelection = NO;
        panel.treatsFilePackagesAsDirectories = YES;  // a copy inside a wrapper app or a bottle
        panel.title = @"Dungeon Keeper 2";
        panel.message = @"Choose the Dungeon Keeper 2 folder: the one with a Data folder inside.";
        panel.prompt = @"Use This Folder";
        if ([panel runModal] != NSModalResponseOK || panel.URL == nil) continue;  // cancelled: the question again
        const std::string found = native_game::gameFolderAt(panel.URL.path.UTF8String);
        if (!found.empty()) return found;
        note = [NSString stringWithFormat:@"%@\n\n", panel.URL.path];
    }
}

int main(int argc, char** argv) {
    @autoreleasepool {
        native_host::PlayerArguments args;
        NSString* pack = [NSHomeDirectory() stringByAppendingPathComponent:@"Library/Application Support/Dungeon Keeper II/resource-pack/textures"];
        BOOL directory = NO;  // the user's resource pack, when there is one
        if ([NSFileManager.defaultManager fileExistsAtPath:pack isDirectory:&directory] && directory) args.host.resourcePack = pack.UTF8String;
        std::string error;
        if (!args.parse(argc, argv, error)) {
            std::fprintf(stderr, "native_play: %s\n", error.c_str());
            return 2;
        }
        args.shippedIn(NSBundle.mainBundle.resourcePath.UTF8String);  // the app's Resources (beside the program unbundled)
        if (!native_host::findGame(args, [&] { return args.capturePath.empty() ? askGameFolder() : std::string(); })) {
            std::fprintf(stderr, "native_play: no Dungeon Keeper 2 folder (--game DIR)\n");
            return 2;
        }
        if (args.hud) setenv("MTL_HUD_ENABLED", "1", 1);  // read when Metal makes the device
        auto player = std::make_unique<Player>(std::move(args));
        if (!player->start(error)) {  // before any window: a bad level is a plain error
            std::fprintf(stderr, "native_play: %s\n", error.c_str());
            return 2;
        }
        NSApplication* app = NSApplication.sharedApplication;
        app.activationPolicy = NSApplicationActivationPolicyRegular;  // not a bundle: ask for the Dock and the menu
        PlayApp* delegate = [[PlayApp alloc] initWithPlayer:std::move(player)];
        app.delegate = delegate;
        [app run];
    }
    return 0;
}
