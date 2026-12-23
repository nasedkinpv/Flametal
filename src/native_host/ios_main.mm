// The native game on iPadOS: the same player (HostPlayer.h: the level menu,
// GameSession) and host core (HostCore.h, Metal 4) as native_play on the
// Mac, in a UIKit scene. A CADisplayLink runs a frame each refresh; fingers
// go to the player as touches. Everything of UIKit is in this file.
//
// The game's data is the player's own copy of Dungeon Keeper 2: a folder
// picked in Files on the first start (kept by a security-scoped bookmark), or
// "Dungeon Keeper 2" copied into the app's Documents (the Finder or Files).
// HD textures in Documents/resource-pack/textures.
#import <UIKit/UIKit.h>
#import <QuartzCore/CAMetalLayer.h>
#import <UniformTypeIdentifiers/UniformTypeIdentifiers.h>

#include "HostCore.h"
#include "GameFolder.h"
#include "HostPlayer.h"

#include <memory>
#include <unistd.h>
#include <string>

@interface DK2View : UIView
@end
@implementation DK2View
+ (Class)layerClass { return [CAMetalLayer class]; }
@end

@interface DK2Controller : UIViewController <UIDocumentPickerDelegate>
@end

static NSString* const kGameFolderKey = @"gameFolderBookmark";

@implementation DK2Controller {
    std::unique_ptr<native_host::Player> _player;
    CADisplayLink* _link;
    DK2View* _view;
    DK2MInputState _input;
    NSURL* _gameURL;      // the folder picked in Files, held open while the game reads it
    UIView* _welcome;     // the first start's screen
    UILabel* _welcomeNote;
}

- (void)loadView {
    _view = [[DK2View alloc] init];
    _view.multipleTouchEnabled = YES;
    _view.backgroundColor = UIColor.blackColor;
    self.view = _view;
}

- (BOOL)prefersStatusBarHidden { return YES; }
- (BOOL)prefersHomeIndicatorAutoHidden { return YES; }

- (void)say:(NSString*)text {  // a plain message where the game would be
    UILabel* label = [[UILabel alloc] initWithFrame:CGRectInset(self.view.bounds, 40, 40)];
    label.text = text;
    label.textColor = UIColor.whiteColor;
    label.numberOfLines = 0;
    label.textAlignment = NSTextAlignmentCenter;
    label.autoresizingMask = UIViewAutoresizingFlexibleWidth | UIViewAutoresizingFlexibleHeight;
    [self.view addSubview:label];
}

- (NSString*)documents { return NSSearchPathForDirectoriesInDomains(NSDocumentDirectory, NSUserDomainMask, YES).firstObject; }

- (void)viewDidAppear:(BOOL)animated {
    [super viewDidAppear:animated];
    if (_player || _link || _welcome) return;
    std::string game = native_game::gameFolderAt([self.documents stringByAppendingPathComponent:@"Dungeon Keeper 2"].UTF8String);
    if (game.empty()) game = [self pickedFolder];
    if (game.empty()) { [self welcome:nil]; return; }
    [self startWithGame:game];
}

// The folder picked before, if its bookmark still opens and it still holds the game.
- (std::string)pickedFolder {
    NSUserDefaults* defaults = NSUserDefaults.standardUserDefaults;
    NSData* mark = [defaults dataForKey:kGameFolderKey];
    if (mark == nil) return {};
    BOOL stale = NO;
    NSURL* url = [NSURL URLByResolvingBookmarkData:mark options:0 relativeToURL:nil bookmarkDataIsStale:&stale error:nil];
    if (url == nil || ![url startAccessingSecurityScopedResource]) return {};
    const std::string game = native_game::gameFolderAt(url.path.UTF8String);
    if (game.empty()) { [url stopAccessingSecurityScopedResource]; return {}; }
    if (stale)
        if (NSData* fresh = [url bookmarkDataWithOptions:0 includingResourceValuesForKeys:nil relativeToURL:nil error:nil])
            [defaults setObject:fresh forKey:kGameFolderKey];
    _gameURL = url;
    return game;
}

// The first start: what the game needs and one button to give it; `note` says why a pick failed.
- (void)welcome:(NSString*)note {
    if (_welcome == nil) {
        // The game's own look (dk2_ui Widgets, the web page): a dark plate with a thin metal edge,
        // warm ink, one gold accent, squared buttons.
        UIColor* const ink = [UIColor colorWithRed:0.925 green:0.878 blue:0.776 alpha:1];
        UIColor* const dim = [UIColor colorWithRed:0.702 green:0.643 blue:0.533 alpha:1];
        UIColor* const faint = [UIColor colorWithRed:0.518 green:0.463 blue:0.373 alpha:1];
        UIColor* const accent = [UIColor colorWithRed:0.902 green:0.706 blue:0.314 alpha:1];
        UIColor* const edge = [UIColor colorWithRed:0.494 green:0.376 blue:0.212 alpha:1];
        UILabel* title = [[UILabel alloc] init];
        title.text = @"Dungeon Keeper II";
        title.font = [UIFont fontWithName:@"Georgia-Bold" size:40] ?: [UIFont systemFontOfSize:40 weight:UIFontWeightHeavy];
        title.textColor = [UIColor colorWithRed:0.949 green:0.773 blue:0.431 alpha:1];
        title.adjustsFontSizeToFitWidth = YES;
        UILabel* sub = [[UILabel alloc] init];
        sub.attributedText = [[NSAttributedString alloc] initWithString:@"FLAMETAL"
                                                             attributes:@{NSKernAttributeName: @4.0,
                                                                          NSFontAttributeName: [UIFont systemFontOfSize:12 weight:UIFontWeightMedium],
                                                                          NSForegroundColorAttributeName: faint}];
        UIView* rule = [[UIView alloc] init];
        rule.backgroundColor = edge;
        UILabel* body = [[UILabel alloc] init];
        body.text = @"Flametal is a new engine for Dungeon Keeper 2. It plays from the original game's files, which are not included.\n\n"
                     "Choose the folder of your copy (GOG, Steam, the CD or an EA install): the one with a Data folder inside. "
                     "The files are only read.";
        body.font = [UIFont fontWithName:@"Georgia" size:18] ?: [UIFont preferredFontForTextStyle:UIFontTextStyleBody];
        body.textColor = ink;
        body.numberOfLines = 0;
        body.textAlignment = NSTextAlignmentCenter;
        UIButtonConfiguration* look = [UIButtonConfiguration filledButtonConfiguration];
        look.title = @"Choose the Game's Folder";
        look.image = [UIImage systemImageNamed:@"folder.fill"];
        look.imagePadding = 10;
        look.buttonSize = UIButtonConfigurationSizeLarge;
        look.cornerStyle = UIButtonConfigurationCornerStyleFixed;
        look.baseForegroundColor = ink;
        look.baseBackgroundColor = [UIColor colorWithRed:0.227 green:0.165 blue:0.110 alpha:1];
        look.background.cornerRadius = 0;
        look.background.strokeColor = accent;
        look.background.strokeWidth = 1;
        look.contentInsets = NSDirectionalEdgeInsetsMake(16, 28, 16, 28);
        __weak DK2Controller* weak = self;
        UIButton* choose = [UIButton buttonWithConfiguration:look primaryAction:[UIAction actionWithHandler:^(UIAction*) { [weak choose]; }]];
        _welcomeNote = [[UILabel alloc] init];
        _welcomeNote.font = [UIFont preferredFontForTextStyle:UIFontTextStyleBody];
        _welcomeNote.textColor = [UIColor colorWithRed:0.941 green:0.627 blue:0.314 alpha:1];
        _welcomeNote.numberOfLines = 0;
        _welcomeNote.textAlignment = NSTextAlignmentCenter;
        UILabel* hint = [[UILabel alloc] init];
        hint.text = @"Keep it on the iPad (On My iPad, or a drive): a folder still in iCloud is read too slowly. "
                     "Or copy it into this app's folder in Files as \"Dungeon Keeper 2\".";
        hint.font = [UIFont preferredFontForTextStyle:UIFontTextStyleFootnote];
        hint.textColor = dim;
        hint.numberOfLines = 0;
        hint.textAlignment = NSTextAlignmentCenter;
        UIStackView* stack = [[UIStackView alloc] initWithArrangedSubviews:@[title, sub, rule, body, choose, _welcomeNote, hint]];
        stack.axis = UILayoutConstraintAxisVertical;
        stack.alignment = UIStackViewAlignmentCenter;
        stack.spacing = 22;
        [stack setCustomSpacing:6 afterView:title];
        [stack setCustomSpacing:28 afterView:body];
        stack.translatesAutoresizingMaskIntoConstraints = NO;
        UIView* card = [[UIView alloc] init];  // the plate the words stand on
        card.backgroundColor = [UIColor colorWithRed:0.078 green:0.055 blue:0.043 alpha:1];
        card.layer.borderColor = edge.CGColor;
        card.layer.borderWidth = 1;
        card.translatesAutoresizingMaskIntoConstraints = NO;
        [card addSubview:stack];
        self.view.backgroundColor = [UIColor colorWithRed:0.027 green:0.020 blue:0.016 alpha:1];
        _welcome = card;
        [self.view addSubview:card];
        [NSLayoutConstraint activateConstraints:@[
            [card.centerXAnchor constraintEqualToAnchor:self.view.centerXAnchor],
            [card.centerYAnchor constraintEqualToAnchor:self.view.centerYAnchor],
            [card.widthAnchor constraintLessThanOrEqualToConstant:660],
            [card.widthAnchor constraintLessThanOrEqualToAnchor:self.view.widthAnchor constant:-32],
            [stack.topAnchor constraintEqualToAnchor:card.topAnchor constant:36],
            [stack.bottomAnchor constraintEqualToAnchor:card.bottomAnchor constant:-30],
            [stack.leadingAnchor constraintEqualToAnchor:card.leadingAnchor constant:32],
            [stack.trailingAnchor constraintEqualToAnchor:card.trailingAnchor constant:-32],
            [rule.heightAnchor constraintEqualToConstant:1],
            [rule.widthAnchor constraintEqualToAnchor:stack.widthAnchor],
        ]];
    }
    _welcomeNote.text = note;
    _welcomeNote.hidden = note.length == 0;
}

- (void)choose {
    UIDocumentPickerViewController* picker = [[UIDocumentPickerViewController alloc] initForOpeningContentTypes:@[UTTypeFolder]];
    picker.delegate = self;
    picker.allowsMultipleSelection = NO;
    [self presentViewController:picker animated:YES completion:nil];
}

- (void)documentPicker:(UIDocumentPickerViewController*)controller didPickDocumentsAtURLs:(NSArray<NSURL*>*)urls {
    (void)controller;
    NSURL* url = urls.firstObject;
    if (url == nil || ![url startAccessingSecurityScopedResource]) { [self welcome:@"That folder could not be opened."]; return; }
    const std::string game = native_game::gameFolderAt(url.path.UTF8String);
    if (game.empty()) {
        [url stopAccessingSecurityScopedResource];
        [self welcome:[NSString stringWithFormat:@"There is no Dungeon Keeper 2 in \u201c%@\u201d.", url.lastPathComponent]];
        return;
    }
    if (NSData* mark = [url bookmarkDataWithOptions:0 includingResourceValuesForKeys:nil relativeToURL:nil error:nil])
        [NSUserDefaults.standardUserDefaults setObject:mark forKey:kGameFolderKey];
    [_gameURL stopAccessingSecurityScopedResource];
    _gameURL = url;
    [_welcome removeFromSuperview];
    _welcome = nil;
    [self startWithGame:game];
}

- (void)startWithGame:(const std::string&)game {
    NSString* documents = self.documents;
    native_host::PlayerArguments args;
    {  // launch arguments, as native_play takes them (tests: devicectl ... launch dev.native.dk2 --level Level3
       // --capture shot.png); a relative --capture lands in Documents. None: the level menu.
        NSArray<NSString*>* given = NSProcessInfo.processInfo.arguments;
        std::vector<std::string> words = {"DK2iPad", "--game", game};
        bool level = false;
        for (NSUInteger i = 1; i < given.count; ++i) {
            std::string w = given[i].UTF8String;
            if (w.size() > 1 && w[0] == '-' && w[1] != '-') { ++i; continue; }  // the system's own (-NSKey value): not ours
            if (w == "--") continue;  // devicectl's separator before the app's own
            if (i > 1 && words.back() == "--capture" && !w.empty() && w[0] != '/') w = std::string(documents.UTF8String) + "/" + w;
            level = level || w == "--level";
            words.push_back(w);
        }
        if (!level) { words.push_back("--menu"); words.push_back("--all-levels"); }
        std::vector<char*> argv;
        for (std::string& w : words) argv.push_back(w.data());
        std::string error;
        if (!args.parse(int(argv.size()), argv.data(), error)) {  // never a dead end: logged, then the plain menu
            std::fprintf(stderr, "DK2iPad: launch arguments ignored: %s\n", error.c_str());
            args = native_host::PlayerArguments{};
            args.game = game;
            args.menu = true;
            args.allLevels = true;
        }
    }
    if (NSString* config = [NSBundle.mainBundle pathForResource:@"native-render" ofType:@"toml"]) args.renderConfigs.push_back(config.UTF8String);
    args.modRoots.push_back([NSBundle.mainBundle.resourcePath stringByAppendingPathComponent:@"mods"].UTF8String);  // shipped
    args.modRoots.push_back([documents stringByAppendingPathComponent:@"Mods"].UTF8String);  // the player's, through Files
    NSString* pack = [documents stringByAppendingPathComponent:@"resource-pack/textures"];
    BOOL directory = NO;
    if (!args.forced.count("graphics.hd_textures"))  // --no-hd / --resource-pack win
        args.host.resourcePack = [NSFileManager.defaultManager fileExistsAtPath:pack isDirectory:&directory] && directory ? pack.UTF8String : "";
    const CGSize points = self.view.bounds.size;
    args.fingers = true;  // a tablet: the interface in its finger sizes from the first frame
    args.viewW = std::uint32_t(points.width + 0.5);
    args.viewH = std::uint32_t(points.height + 0.5);
    _player = std::make_unique<native_host::Player>(std::move(args));
    std::string error;
    if (!_player->start(error)) { [self say:[NSString stringWithUTF8String:error.c_str()]]; _player.reset(); return; }
    CAMetalLayer* layer = (CAMetalLayer*)_view.layer;
    layer.contentsScale = self.view.window.screen.scale;
    _player->core = native_host::HostCore::create((__bridge void*)layer, _player->arguments().host, error);
    if (!_player->core) { [self say:[NSString stringWithUTF8String:("Metal: " + error).c_str()]]; _player.reset(); return; }
    _input = {};
    _input.flags = DK2M_INPUT_ACTIVE;
    _input.host_pid = std::uint32_t(getpid());  // the world camera takes keys and the wheel only from a host that names itself
    _link = [CADisplayLink displayLinkWithTarget:self selector:@selector(tick:)];
    _link.preferredFrameRateRange = CAFrameRateRangeMake(60, 120, 120);
    [_link addToRunLoop:NSRunLoop.mainRunLoop forMode:NSRunLoopCommonModes];
    [NSNotificationCenter.defaultCenter addObserver:self selector:@selector(away) name:UISceneDidEnterBackgroundNotification object:nil];
    [NSNotificationCenter.defaultCenter addObserver:self selector:@selector(back) name:UISceneWillEnterForegroundNotification object:nil];
}

// Away (the home screen, another app): the game is saved and stops drawing;
// back, it goes on (a paused menu stays paused).
- (void)away { if (_player) _player->autosave(); _link.paused = YES; }
- (void)back { _link.paused = NO; }

- (void)tick:(CADisplayLink*)link {
    (void)link;
    if (!_player) return;
    const CGSize points = self.view.bounds.size;
    const CGFloat scale = self.view.window.screen.scale;
    ((CAMetalLayer*)_view.layer).contentsScale = scale;
    _player->resize(std::uint32_t(points.width + 0.5), std::uint32_t(points.height + 0.5));
    _player->core->resize(std::uint32_t(points.width * scale + 0.5), std::uint32_t(points.height * scale + 0.5));
    _player->pixels(std::uint32_t(points.height * scale + 0.5));
    _input.sequence += 2;
    ++_input.heartbeat;
    std::string error;
    if (!_player->frame(_input, error)) {  // quit from the menu, or a failure
        [_link invalidate];
        _link = nil;
        _player.reset();
        if (!error.empty()) [self say:[NSString stringWithUTF8String:error.c_str()]];
    }
}

- (void)touches:(NSSet<UITouch*>*)touches phase:(dk2::ui::Phase)phase {
    if (!_player) return;
    const CGSize size = self.view.bounds.size;
    for (UITouch* t in touches) {
        const CGPoint p = [t locationInView:self.view];
        const std::uint32_t id = std::uint32_t(reinterpret_cast<std::uintptr_t>((__bridge void*)t) >> 4);
        _player->touch(id, phase, float(p.x / size.width), float(p.y / size.height));
    }
}
- (void)touchesBegan:(NSSet<UITouch*>*)touches withEvent:(UIEvent*)event { (void)event; [self touches:touches phase:dk2::ui::Phase::Began]; }
- (void)touchesMoved:(NSSet<UITouch*>*)touches withEvent:(UIEvent*)event { (void)event; [self touches:touches phase:dk2::ui::Phase::Moved]; }
- (void)touchesEnded:(NSSet<UITouch*>*)touches withEvent:(UIEvent*)event { (void)event; [self touches:touches phase:dk2::ui::Phase::Ended]; }
- (void)touchesCancelled:(NSSet<UITouch*>*)touches withEvent:(UIEvent*)event { (void)event; [self touches:touches phase:dk2::ui::Phase::Cancelled]; }

@end

@interface DK2SceneDelegate : UIResponder <UIWindowSceneDelegate>
@property(strong, nonatomic) UIWindow* window;
@end

@implementation DK2SceneDelegate
- (void)scene:(UIScene*)scene willConnectToSession:(UISceneSession*)session options:(UISceneConnectionOptions*)options {
    (void)session;
    (void)options;
    self.window = [[UIWindow alloc] initWithWindowScene:(UIWindowScene*)scene];
    self.window.rootViewController = [[DK2Controller alloc] init];
    [self.window makeKeyAndVisible];
}
@end

@interface DK2AppDelegate : UIResponder <UIApplicationDelegate>
@end
@implementation DK2AppDelegate
- (UISceneConfiguration*)application:(UIApplication*)application
    configurationForConnectingSceneSession:(UISceneSession*)session
                                   options:(UISceneConnectionOptions*)options {
    (void)application;
    (void)options;
    UISceneConfiguration* c = [[UISceneConfiguration alloc] initWithName:@"Default" sessionRole:session.role];
    c.delegateClass = DK2SceneDelegate.class;
    return c;
}
@end

int main(int argc, char* argv[]) {
    @autoreleasepool {
        return UIApplicationMain(argc, argv, nil, NSStringFromClass(DK2AppDelegate.class));
    }
}
