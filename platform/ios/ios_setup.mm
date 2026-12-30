// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The first start on an iPhone or iPad, as on a Mac (platform/apple/setup_apple.mm): the game needs the player's own copy
// of the disc, once. With no game.pak where the game reads it, Nebula looks in its own folder in the Files app
// (Documents, shared by UIFileSharingEnabled) first: a game.pak there is moved into place, a disc image there is set up
// from where it lies. With neither, a screen asks for the disc image through the system's document picker. The importer
// (crates/nebula-import, linked into the app: its C functions) checks it and builds game.pak; nothing of the disc image
// is changed, and nothing is fetched from anywhere.
#include "ios_host.h"

#import <UIKit/UIKit.h>
#import <UniformTypeIdentifiers/UniformTypeIdentifiers.h>
#import <objc/runtime.h>

#include "galaxy/asset_store.h"
#include "galaxy/disc_hash_file.h"
#include "galaxy/host_text.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <memory>
#include <pthread.h>
#include <string>
#include <system_error>
#include <thread>
#include <vector>

// crates/nebula-import/src/c_api.rs.
extern "C" {
std::uint64_t nebula_import_room_needed();
char* nebula_import_identify(const char* input);
char* nebula_import_build(const char* input, const char* output, bool (*progress)(std::uint64_t, std::uint64_t, void*),
                          void* context);
void nebula_import_free(char* text);
}

namespace fs = std::filesystem;

namespace {

std::atomic<bool> g_cancel{false};
std::atomic<std::uint64_t> g_done{0};
std::atomic<std::uint64_t> g_total{0};

// The quick action "Reset to touch controls": chosen to start the app (the scene's connection options), or while it runs.
NSString* const kTouchQuickAction = @"dev.nebula.galaxy.touch-controls";
std::atomic<bool> g_touch_at_start{false};
std::atomic<void (*)()> g_use_touch{nullptr};

// runtime_settings.ini with input_mode=phone: the line replaced where it is, or added; every other line kept (the
// launcher's TouchControls.withTouch on Android).
void settings_with_touch(const fs::path& file) {
    std::string text;
    if (std::ifstream in(file, std::ios::binary); in) {
        std::ostringstream all;
        all << in.rdbuf();
        text = all.str();
    }
    std::string out;
    bool found = false;
    std::istringstream lines(text);
    for (std::string line; std::getline(lines, line);) {
        const std::size_t start = line.find_first_not_of(" \t");
        const std::size_t equals = line.find('=');
        if (start != std::string::npos && equals != std::string::npos && equals > start) {
            std::string name = line.substr(start, equals - start);
            name.erase(name.find_last_not_of(" \t") + 1);
            if (name == "input_mode") {
                line = "input_mode=phone";
                found = true;
            }
        }
        out += line + "\n";
    }
    if (!found) out += "input_mode=phone\n";
    std::error_code error;
    fs::create_directories(file.parent_path(), error);
    const fs::path next = file.string() + ".new";
    {
        std::ofstream write(next, std::ios::binary | std::ios::trunc);
        write << out;
        if (!write) {
            std::fprintf(stderr, "[setup] the touch controls quick action could not write %s\n", next.c_str());
            return;
        }
    }
    fs::rename(next, file, error);
    std::fprintf(stderr, "[setup] quick action: the game starts with the touch controls%s\n", error ? " (not written)" : "");
}

bool import_progress(std::uint64_t done, std::uint64_t total, void*) {
    g_done.store(done, std::memory_order_relaxed);
    g_total.store(total, std::memory_order_relaxed);
    return !g_cancel.load(std::memory_order_relaxed);
}

NSString* said(std::string_view english) {
    const std::string_view text = galaxy::host_text(english);
    return [[NSString alloc] initWithBytes:text.data() length:text.size() encoding:NSUTF8StringEncoding];
}

// The disc images the importer reads (nod's formats; crates/nebula-import identify_input), by their names' ends.
bool is_disc_image(const fs::path& path) {
    std::string extension = path.extension().string();
    std::transform(extension.begin(), extension.end(), extension.begin(), [](unsigned char c) { return std::tolower(c); });
    for (const char* known : {".iso", ".wbfs", ".rvz", ".wia", ".ciso", ".gcz", ".nfs"}) {
        if (extension == known) {
            return true;
        }
    }
    return false;
}

fs::path documents_folder() {
    NSArray<NSString*>* const folders = NSSearchPathForDirectoriesInDomains(NSDocumentDirectory, NSUserDomainMask, YES);
    return folders.count != 0u ? fs::path(folders.firstObject.fileSystemRepresentation) : fs::path{};
}

// The game's data, its own size and some to spare: an empty string when the device has room for it, else the words.
// An earlier game.pak the new one takes the place of is removed first where there is room for one only: the game cannot use it, or
// setup would not be open.
std::string room_for_the_game(const fs::path& folder, const fs::path& earlier) {
    const double needed = static_cast<double>(nebula_import_room_needed());
    @autoreleasepool {
        NSURL* const url = [NSURL fileURLWithPath:@(folder.c_str()) isDirectory:YES];
        NSNumber* free = nil;
        if (![url getResourceValue:&free forKey:NSURLVolumeAvailableCapacityForImportantUsageKey error:nil] || free == nil) {
            return {};
        }
        if (free.doubleValue >= needed) {
            return {};
        }
        std::error_code error;
        const std::uintmax_t size = fs::file_size(earlier, error);
        if (!error && free.doubleValue + static_cast<double>(size) >= needed && fs::remove(earlier, error)) {
            std::fprintf(stderr, "[setup] the earlier game.pak was removed first: there is room for one\n");
            return {};
        }
        std::string words(galaxy::host_text("Nebula needs {0} GB free on this device to set up the game; {1} GB is free."));
        const double amounts[] = {needed / 1e9, free.doubleValue / 1e9};
        for (int i = 0; i < 2; ++i) {
            const char token[4] = {'{', static_cast<char>('0' + i), '}', '\0'};
            char amount[32];
            std::snprintf(amount, sizeof(amount), "%.1f", amounts[i]);
            if (const std::size_t at = words.find(token); at != std::string::npos) words.replace(at, 3u, amount);
        }
        return words;
    }
}

// The import of `input` into `output`, on the calling thread: the empty string, or what went wrong in the player's
// words (setup_apple.mm importFrom, the same steps).
std::string build_game_data(const std::string& input, const std::string& output) {
    const auto began = std::chrono::steady_clock::now();
    const auto seconds = [began] { return std::chrono::duration<double>(std::chrono::steady_clock::now() - began).count(); };
    std::string failure;
    bool supported = false;
    if (char* const identity = nebula_import_identify(input.c_str()); identity != nullptr) {
        @autoreleasepool {
            NSData* const json = [NSData dataWithBytes:identity length:std::strlen(identity)];
            NSDictionary* const fields = [NSJSONSerialization JSONObjectWithData:json options:0 error:nil];
            if ([fields isKindOfClass:NSDictionary.class]) {
                supported = [fields[@"supported"] boolValue];
                if (!supported && [fields[@"message"] isKindOfClass:NSString.class]) {
                    failure = [(NSString*)fields[@"message"] UTF8String];
                }
            }
        }
        nebula_import_free(identity);
    }
    if (!supported && failure.empty()) {
        failure = galaxy::host_text("This disc image cannot be used");
    }
    std::fprintf(stderr, "[setup] disc image checked in %.1f s: %s\n", seconds(), supported ? "supported" : failure.c_str());
    if (!supported) {
        return failure;
    }
    std::error_code error;
    const fs::path place(output);
    fs::create_directories(place.parent_path(), error);
    const fs::path partial = place.string() + ".partial";
    fs::remove(partial, error);
    failure = room_for_the_game(place.parent_path(), place);
    if (!failure.empty()) {
        return failure;
    }
    char* const refused = nebula_import_build(input.c_str(), partial.c_str(), &import_progress, nullptr);
    std::fprintf(stderr, "[setup] game.pak built in %.1f s%s\n", seconds(), refused != nullptr ? " (refused)" : "");
    if (refused != nullptr) {
        failure = g_cancel.load(std::memory_order_relaxed) ? std::string(galaxy::host_text("Stopped.")) : std::string(refused);
        nebula_import_free(refused);
        fs::remove(partial, error);
        galaxy::remove_disc_hash(partial);
        return failure;
    }
    fs::rename(partial, place, error);
    if (error) {
        return std::string(galaxy::host_text("The game's data could not be saved."));
    }
    galaxy::move_disc_hash(partial, place);
    if (!galaxy::ios::game_data_opens(output)) {
        fs::remove(place, error);
        galaxy::remove_disc_hash(place);
        return std::string(galaxy::host_text("The game's data could not be read back from this device. Try again."));
    }
    return {};
}

}  // namespace

// The setup screen: a title, what to do, a bar while the importer works, and the button for the document picker.
// SDL's scene delegate (SDLUIKitSceneDelegate) knows nothing of quick actions: its scene connection is wrapped to see
// the one that started the app, and the scene's quick action call is added for one chosen while it runs.
@interface NebulaQuickActions : NSObject
@end

@implementation NebulaQuickActions

+ (void)load {
    Class const scene = NSClassFromString(@"SDLUIKitSceneDelegate");
    if (scene == nil) {
        return;
    }
    const SEL connect = @selector(scene:willConnectToSession:options:);
    if (Method const method = class_getInstanceMethod(scene, connect); method != nullptr) {
        using Connect = void (*)(id, SEL, UIScene*, UISceneSession*, UISceneConnectionOptions*);
        const Connect original = reinterpret_cast<Connect>(method_getImplementation(method));
        method_setImplementation(method, imp_implementationWithBlock(^(id delegate, UIScene* s, UISceneSession* session,
                                                                       UISceneConnectionOptions* options) {
                                   if ([options.shortcutItem.type isEqualToString:kTouchQuickAction]) {
                                       g_touch_at_start.store(true, std::memory_order_relaxed);
                                   }
                                   original(delegate, connect, s, session, options);
                                 }));
    }
    class_addMethod(scene, @selector(windowScene:performActionForShortcutItem:completionHandler:),
                    imp_implementationWithBlock(^(id, UIWindowScene*, UIApplicationShortcutItem* item, void (^done)(BOOL)) {
                      const bool ours = [item.type isEqualToString:kTouchQuickAction];
                      if (ours) {
                          std::fprintf(stderr, "[setup] quick action: the touch controls asked for\n");
                          if (void (*const use)() = g_use_touch.load(std::memory_order_acquire); use != nullptr) use();
                      }
                      if (done != nil) done(ours ? YES : NO);
                    }),
                    "v@:@@@?");
}

@end

@interface NebulaIosSetup : UIViewController <UIDocumentPickerDelegate>
@property(nonatomic) UILabel* words;
@property(nonatomic) UILabel* detail;
@property(nonatomic) UIProgressView* bar;
@property(nonatomic) UIButton* choose;
@property(nonatomic) UIButton* cancel;
@property(nonatomic) NSTimer* timer;
@property(nonatomic) BOOL working;
@property(nonatomic) BOOL finished;
@property(nonatomic) BOOL again;
@property(nonatomic) std::string pak;
@property(nonatomic) std::string waiting;  // a disc image found in the Files folder, set up as the screen shows
@end

@implementation NebulaIosSetup

- (void)viewDidLoad {
    [super viewDidLoad];
    self.view.backgroundColor = UIColor.systemBackgroundColor;
    UILabel* const title = [[UILabel alloc] init];
    title.text = said("Set up Nebula");
    title.font = [UIFont preferredFontForTextStyle:UIFontTextStyleTitle1];
    title.adjustsFontForContentSizeCategory = YES;
    title.numberOfLines = 0;
    title.accessibilityTraits = UIAccessibilityTraitHeader;
    _words = [[UILabel alloc] init];
    _words.numberOfLines = 0;
    _words.font = [UIFont preferredFontForTextStyle:UIFontTextStyleBody];
    _words.adjustsFontForContentSizeCategory = YES;
    _words.text = self.again
                      ? said("Nebula's copy of the game is from an earlier version or is damaged. Choose your Super Mario Galaxy disc image to set it up again.")
                      : said("Choose your Super Mario Galaxy disc image, or put it in Nebula's folder in the Files app and open Nebula again. This is done once.");
    _detail = [[UILabel alloc] init];
    _detail.numberOfLines = 0;
    _detail.font = [UIFont preferredFontForTextStyle:UIFontTextStyleFootnote];
    _detail.textColor = UIColor.secondaryLabelColor;
    _bar = [[UIProgressView alloc] initWithProgressViewStyle:UIProgressViewStyleDefault];
    _bar.hidden = YES;
    UIButtonConfiguration* const filled = [UIButtonConfiguration filledButtonConfiguration];
    filled.title = said("Choose disc image…");
    _choose = [UIButton buttonWithConfiguration:filled primaryAction:nil];
    [_choose addTarget:self action:@selector(chooseImage:) forControlEvents:UIControlEventPrimaryActionTriggered];
    UIButtonConfiguration* const plain = [UIButtonConfiguration grayButtonConfiguration];
    plain.title = said("Cancel");
    _cancel = [UIButton buttonWithConfiguration:plain primaryAction:nil];
    [_cancel addTarget:self action:@selector(stop:) forControlEvents:UIControlEventPrimaryActionTriggered];
    _cancel.hidden = YES;
    UIStackView* const buttons = [[UIStackView alloc] initWithArrangedSubviews:@[ _cancel, _choose ]];
    buttons.axis = UILayoutConstraintAxisHorizontal;
    buttons.spacing = 12.0;
    UIStackView* const column = [[UIStackView alloc] initWithArrangedSubviews:@[ title, _words, _detail, _bar, buttons ]];
    column.axis = UILayoutConstraintAxisVertical;
    column.alignment = UIStackViewAlignmentLeading;
    column.spacing = 16.0;
    column.translatesAutoresizingMaskIntoConstraints = NO;
    [self.view addSubview:column];
    UILayoutGuide* const readable = self.view.readableContentGuide;
    [NSLayoutConstraint activateConstraints:@[
        [column.leadingAnchor constraintEqualToAnchor:readable.leadingAnchor],
        [column.trailingAnchor constraintEqualToAnchor:readable.trailingAnchor],
        [column.centerYAnchor constraintEqualToAnchor:self.view.safeAreaLayoutGuide.centerYAnchor],
        [_bar.widthAnchor constraintEqualToAnchor:column.widthAnchor],
        [_words.widthAnchor constraintEqualToAnchor:column.widthAnchor],
        [_detail.widthAnchor constraintEqualToAnchor:column.widthAnchor],
    ]];
}

- (void)viewDidAppear:(BOOL)animated {
    [super viewDidAppear:animated];
    if (!self.waiting.empty()) {
        const std::string input = self.waiting;
        self.waiting.clear();
        [self importFrom:input scoped:nil];
    }
}

- (void)chooseImage:(id)sender {
    // Read where it lies (asCopy NO): a 4 GB image is not copied into the app first.
    NSArray<UTType*>* const types = @[ UTTypeData, UTTypeDiskImage, UTTypeFolder ];
    UIDocumentPickerViewController* const picker = [[UIDocumentPickerViewController alloc] initForOpeningContentTypes:types
                                                                                                                asCopy:NO];
    picker.delegate = self;
    picker.allowsMultipleSelection = NO;
    [self presentViewController:picker animated:YES completion:nil];
}

- (void)documentPicker:(UIDocumentPickerViewController*)controller didPickDocumentsAtURLs:(NSArray<NSURL*>*)urls {
    NSURL* const url = urls.firstObject;
    if (url == nil || url.fileSystemRepresentation == nullptr) {
        return;
    }
    // A file outside the app's container is the player's to lend: it is read while the import runs.
    const BOOL scoped = [url startAccessingSecurityScopedResource];
    [self importFrom:std::string(url.fileSystemRepresentation) scoped:scoped ? url : nil];
}

- (void)stop:(id)sender {
    g_cancel.store(true, std::memory_order_relaxed);
    self.detail.text = said("Stopping…");
    self.cancel.enabled = NO;
}

- (void)importFrom:(std::string)input scoped:(NSURL*)scoped {
    self.working = YES;
    self.choose.enabled = NO;
    self.cancel.hidden = NO;
    self.cancel.enabled = YES;
    self.bar.hidden = NO;
    self.bar.progress = 0.0f;
    self.words.text = said("Checking…");
    self.detail.text = @(fs::path(input).filename().c_str());
    g_cancel.store(false, std::memory_order_relaxed);
    g_done.store(0, std::memory_order_relaxed);
    g_total.store(0, std::memory_order_relaxed);
    self.timer = [NSTimer scheduledTimerWithTimeInterval:0.1 target:self selector:@selector(tick:) userInfo:nil repeats:YES];
    // The screen stays on while the player waits for it.
    UIApplication.sharedApplication.idleTimerDisabled = YES;
    const std::string output = self.pak;
    std::fprintf(stderr, "[setup] setting up from %s\n", input.c_str());
    // The import goes on for the time the system gives an app that leaves the screen (a background task). When that
    // runs out it stops as STOP stops it and its .partial is cleared: the system never suspends it in the middle of a
    // write. The task ends with the import, on the main thread, whichever comes first.
    UIApplication* const app = UIApplication.sharedApplication;
    auto task = std::make_shared<UIBackgroundTaskIdentifier>(UIBackgroundTaskInvalid);
    const auto end_task = [app, task] {
        if (*task != UIBackgroundTaskInvalid) {
            [app endBackgroundTask:*task];
            *task = UIBackgroundTaskInvalid;
        }
    };
    *task = [app beginBackgroundTaskWithName:@"Nebula disc import"
                           expirationHandler:^{
                             std::fprintf(stderr, "[setup] the background time ran out: the import stops\n");
                             g_cancel.store(true, std::memory_order_relaxed);
                             end_task();
                           }];
    id const away = [NSNotificationCenter.defaultCenter addObserverForName:UIApplicationDidEnterBackgroundNotification
                                                                    object:nil
                                                                     queue:NSOperationQueue.mainQueue
                                                                usingBlock:^(NSNotification*) {
                                                                  std::fprintf(stderr, "[setup] background task granted %.0f s\n",
                                                                               app.backgroundTimeRemaining);
                                                                }];
    std::thread([self, input, output, scoped, end_task, away] {
        pthread_set_qos_class_self_np(QOS_CLASS_USER_INITIATED, 0);
        dispatch_async(dispatch_get_main_queue(), ^{
          if (self.working) self.words.text = said("Setting up…");
        });
        const std::string failure = build_game_data(input, output);
        dispatch_async(dispatch_get_main_queue(), ^{
          [scoped stopAccessingSecurityScopedResource];
          [NSNotificationCenter.defaultCenter removeObserver:away];
          [self finishedWith:failure];
          end_task();
        });
    }).detach();
}

- (void)tick:(NSTimer*)timer {
    const std::uint64_t total = g_total.load(std::memory_order_relaxed);
    if (total != 0u) {
        self.bar.progress =
            static_cast<float>(static_cast<double>(g_done.load(std::memory_order_relaxed)) / static_cast<double>(total));
    }
}

- (void)finishedWith:(std::string)failure {
    [self.timer invalidate];
    self.timer = nil;
    self.working = NO;
    UIApplication.sharedApplication.idleTimerDisabled = NO;
    if (failure.empty()) {
        self.finished = YES;
        return;
    }
    std::fprintf(stderr, "[setup] not set up: %s\n", failure.c_str());
    self.bar.hidden = YES;
    self.cancel.hidden = YES;
    self.choose.enabled = YES;
    self.words.text = @(failure.c_str());
}

@end

namespace galaxy::ios {

bool game_data_opens(const std::string& pak) {
    galaxy::assets::AssetStore store;
    if (!store.open(pak)) {
        return false;
    }
    // The releases the game plays (host_main.cpp open_pak).
    const std::string_view id = store.game_id();
    return id == "RMGE01" || id == "RMGP01" || id == "RMGJ01" || id == "RMGK01";
}

void set_touch_quick_action(void (*use_touch)()) noexcept { g_use_touch.store(use_touch, std::memory_order_release); }

bool ensure_game_data(int argc, char** argv) {
    std::string pak;
    std::string data;
    for (int i = 1; i + 1 < argc; ++i) {
        if (std::strcmp(argv[i], "--pak") == 0) {
            pak = argv[i + 1];
        } else if (std::strcmp(argv[i], "--data") == 0) {
            data = argv[i + 1];
        }
    }
    // The app started from the quick action: before the game reads its settings (runtime_settings.cpp, in --data).
    if (g_touch_at_start.exchange(false, std::memory_order_relaxed) && !data.empty()) {
        settings_with_touch(fs::path(data) / "runtime_settings.ini");
    }
    if (pak.empty()) {
        return true;
    }
    std::error_code error;
    bool present = fs::exists(pak, error);
    if (present && game_data_opens(pak)) {
        return true;
    }
    // Nebula's folder in the Files app: a game.pak made elsewhere (by a Mac's Nebula, or nebula-import) is moved into
    // place; the first disc image there is set up from.
    std::string found_image;
    if (const fs::path documents = documents_folder(); !documents.empty()) {
        std::vector<fs::path> entries;
        for (const fs::path& folder : {documents, documents / "Inbox"}) {
            for (auto it = fs::directory_iterator(folder, error); !error && it != fs::directory_iterator(); it.increment(error)) {
                entries.push_back(it->path());
            }
            error.clear();
        }
        std::sort(entries.begin(), entries.end());
        for (const fs::path& entry : entries) {
            if (!fs::is_regular_file(entry, error)) {
                continue;
            }
            if (entry.extension() == ".pak" && game_data_opens(entry.string())) {
                fs::create_directories(fs::path(pak).parent_path(), error);
                fs::rename(entry, pak, error);
                std::fprintf(stderr, "[setup] %s from the Files folder %s\n", entry.filename().c_str(),
                             error ? "could not be moved into place" : "moved into place as the game's data");
                if (!error && game_data_opens(pak)) {
                    return true;
                }
            } else if (found_image.empty() && is_disc_image(entry)) {
                found_image = entry.string();
            }
        }
    }
    if (present) {
        std::fprintf(stderr, "[setup] %s is not a game.pak this version of Nebula reads\n", pak.c_str());
    }
    // A run with no screen has nobody to ask (host_main.cpp run_start_check, the module check).
    for (int i = 1; i < argc; ++i) {
        if (std::strcmp(argv[i], "--seconds") == 0 || std::strcmp(argv[i], "--start-check") == 0 ||
            std::strcmp(argv[i], "--module-check") == 0) {
            return true;
        }
    }
    @autoreleasepool {
        UIWindowScene* scene = nil;
        // SDL calls the game's main once the scene is connected (SDLUIKitSceneDelegate): it is there, or comes soon.
        for (int tries = 0; scene == nil && tries < 200; ++tries) {
            for (UIScene* candidate in UIApplication.sharedApplication.connectedScenes) {
                // The device's own screen: an external display's scene is a mod's picture alone (svc.display).
                if ([candidate isKindOfClass:UIWindowScene.class] &&
                    [candidate.session.role isEqualToString:UIWindowSceneSessionRoleApplication]) {
                    scene = (UIWindowScene*)candidate;
                }
            }
            if (scene == nil) {
                [NSRunLoop.currentRunLoop runMode:NSDefaultRunLoopMode beforeDate:[NSDate dateWithTimeIntervalSinceNow:0.05]];
            }
        }
        if (scene == nil) {
            std::fprintf(stderr, "[setup] no window scene to ask the player in\n");
            return false;
        }
        NebulaIosSetup* const setup = [[NebulaIosSetup alloc] init];
        setup.pak = pak;
        setup.again = present;
        setup.waiting = found_image;
        UIWindow* const window = [[UIWindow alloc] initWithWindowScene:scene];
        window.windowLevel = UIWindowLevelNormal + 2.0;  // above SDL's launch screen
        window.rootViewController = setup;
        window.hidden = NO;
        [window makeKeyAndVisible];
        std::fprintf(stderr, "[setup] asking for the disc image%s\n", found_image.empty() ? "" : " (one is in the Files folder)");
        while (!setup.finished) {
            [NSRunLoop.currentRunLoop runMode:NSDefaultRunLoopMode beforeDate:[NSDate dateWithTimeIntervalSinceNow:0.05]];
        }
        window.hidden = YES;
        std::fprintf(stderr, "[setup] game.pak made from the player's disc image\n");
        return true;
    }
}

}  // namespace galaxy::ios
