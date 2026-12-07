// SPDX-License-Identifier: GPL-3.0-only
// The iPhone and iPad host's own pieces beside SDL's (ios_host.h).
#include "ios_host.h"
#include "ios_touch.h"

#import <AVFAudio/AVFAudio.h>
#import <UIKit/UIKit.h>
#import <objc/runtime.h>
#import <UniformTypeIdentifiers/UniformTypeIdentifiers.h>

#include <SDL3/SDL.h>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace galaxy::ios {

namespace {

constexpr const char* kTabletOrientations = "LandscapeLeft LandscapeRight Portrait PortraitUpsideDown";
constexpr const char* kPhoneOrientations = "LandscapeLeft LandscapeRight Portrait";

SDL_Window* g_window = nullptr;
std::atomic<float> g_edr_headroom{1.0f};  // edr_headroom

UIWindow* uikit_window() {
    if (g_window == nullptr) {
        return nil;
    }
    return (__bridge UIWindow*)SDL_GetPointerProperty(SDL_GetWindowProperties(g_window), SDL_PROP_WINDOW_UIKIT_WINDOW_POINTER,
                                                      nullptr);
}

// One orientation by its test name, as the hint and as UIKit's mask; false for a name that is none.
bool orientation_named(const std::string& name, const char*& hint, UIInterfaceOrientationMask& mask) {
    if (name == "portrait") {
        hint = "Portrait";
        mask = UIInterfaceOrientationMaskPortrait;
    } else if (name == "portrait-upside-down") {
        hint = "PortraitUpsideDown";
        mask = UIInterfaceOrientationMaskPortraitUpsideDown;
    } else if (name == "landscape-left") {
        hint = "LandscapeLeft";
        mask = UIInterfaceOrientationMaskLandscapeLeft;
    } else if (name == "landscape-right") {
        hint = "LandscapeRight";
        mask = UIInterfaceOrientationMaskLandscapeRight;
    } else {
        return false;
    }
    return true;
}

// The window turned to one orientation: the window may take only it (the hint SDL's view controller reads), and the
// scene is asked for it. The system turns the window as it would for the device turning. A test's own step: a player's
// window follows the device.
void turn_to(const std::string& name) {
    const char* hint = nullptr;
    UIInterfaceOrientationMask mask = 0;
    UIWindow* const window = uikit_window();
    if (!orientation_named(name, hint, mask) || window == nil || window.windowScene == nil) {
        std::fprintf(stderr, "[ios] orientation %s: not one this window can take\n", name.c_str());
        return;
    }
    SDL_SetHint(SDL_HINT_ORIENTATIONS, hint);
    [window.rootViewController setNeedsUpdateOfSupportedInterfaceOrientations];
    UIWindowSceneGeometryPreferencesIOS* const preferences =
        [[UIWindowSceneGeometryPreferencesIOS alloc] initWithInterfaceOrientations:mask];
    std::string turned = name;
    [window.windowScene requestGeometryUpdateWithPreferences:preferences
                                                errorHandler:^(NSError* error) {
                                                  std::fprintf(stderr, "[ios] orientation %s refused: %s\n", turned.c_str(),
                                                               error.localizedDescription.UTF8String);
                                                }];
    std::fprintf(stderr, "[ios] orientation %s asked\n", name.c_str());
}

// NEBULA_IOS_ORIENTATION="cycle:<seconds>": the four orientations in turn, each held that long (live rotation in play).
void cycle(int step, double seconds) {
    static const char* const kOrder[] = {"landscape-left", "portrait", "landscape-right", "portrait-upside-down"};
    turn_to(kOrder[step % 4]);
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, static_cast<int64_t>(seconds * NSEC_PER_SEC)), dispatch_get_main_queue(), ^{
      cycle(step + 1, seconds);
    });
}

// The view controller a picker shows over: the game window's own.
UIViewController* presenter() {
    UIWindow* const window = uikit_window();
    UIViewController* shown = window.rootViewController;
    while (shown.presentedViewController != nil) {
        shown = shown.presentedViewController;
    }
    return shown;
}

}  // namespace

}  // namespace galaxy::ios

// One picker's answer, kept alive by the set below until the picker closes.
@interface NebulaIosPick : NSObject <UIDocumentPickerDelegate>
@property(nonatomic) BOOL folder;
@property(nonatomic) BOOL exporting;
@property(nonatomic) std::function<void(galaxy::PickedFiles)> picked;
@property(nonatomic) std::function<void(int)> exported;
@end

namespace {
NSMutableSet<NebulaIosPick*>* g_open_picks = nil;  // main thread
}  // namespace

@implementation NebulaIosPick

- (void)answer:(NSArray<NSURL*>*)urls {
    [g_open_picks removeObject:self];
    if (self.exporting) {
        std::function<void(int)> done = std::move(self.exported);
        const int said = urls == nil ? 1 : 0;
        dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
          done(said);
        });
        return;
    }
    std::vector<std::filesystem::path> files;
    for (NSURL* url in urls) {
        // A copy in the app's own tmp folder needs no access; a folder where it lies is lent for the run (the import
        // copies it into the mods folder off this thread).
        if (self.folder) {
            (void)[url startAccessingSecurityScopedResource];
        }
        if (url.fileSystemRepresentation != nullptr) {
            files.emplace_back(url.fileSystemRepresentation);
        }
    }
    std::function<void(galaxy::PickedFiles)> done = std::move(self.picked);
    __block std::vector<std::filesystem::path> chosen = std::move(files);
    dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
      done(galaxy::PickedFiles(std::move(chosen)));
    });
}

- (void)documentPicker:(UIDocumentPickerViewController*)controller didPickDocumentsAtURLs:(NSArray<NSURL*>*)urls {
    [self answer:urls];
}

- (void)documentPickerWasCancelled:(UIDocumentPickerViewController*)controller {
    [self answer:nil];
}

@end

namespace {

// A file the system lent with `url`: copied while the access is open, and the copy's URL (the tmp folder needs none).
// Not lent (inside the container, or not a file: a nebula:// link) or not readable: `url` as it came.
NSURL* lent_copy(NSURL* url) {
    if (url == nil || !url.isFileURL) {
        return url;
    }
    const BOOL scoped = [url startAccessingSecurityScopedResource];
    if (!scoped) {
        return url;
    }
    NSURL* result = url;
    @try {
        NSFileManager* const files = NSFileManager.defaultManager;
        NSURL* const folder = [[NSURL fileURLWithPath:NSTemporaryDirectory()]
            URLByAppendingPathComponent:[@"opened-files/" stringByAppendingString:NSUUID.UUID.UUIDString]
                            isDirectory:YES];
        NSError* failure = nil;
        NSURL* const copy = [folder URLByAppendingPathComponent:url.lastPathComponent];
        if ([files createDirectoryAtURL:folder withIntermediateDirectories:YES attributes:nil error:&failure] &&
            [files copyItemAtURL:url toURL:copy error:&failure]) {
            std::fprintf(stderr, "[ios] %s opened from another app goes to the importer\n", url.lastPathComponent.UTF8String);
            result = copy;
        } else {
            std::fprintf(stderr, "[ios] %s opened from another app could not be read: %s\n", url.lastPathComponent.UTF8String,
                         failure.localizedDescription.UTF8String);
        }
    } @finally {
        [url stopAccessingSecurityScopedResource];
    }
    return result;
}

}  // namespace

namespace galaxy::ios {

void pick_documents(bool folder, bool many, std::function<void(galaxy::PickedFiles)> done) {
    auto shared = std::make_shared<std::function<void(galaxy::PickedFiles)>>(std::move(done));
    dispatch_async(dispatch_get_main_queue(), ^{
      UIViewController* const over = presenter();
      if (over == nil) {
          galaxy::PickedFiles none;
          none.no_picker = true;
          (*shared)(std::move(none));
          return;
      }
      // Any file: a .luma, a Mii or a save has no type the system knows. A folder is opened where it lies; files
      // are copied, so that the game reads them by path whatever provider they come from.
      NSArray<UTType*>* const types = folder ? @[ UTTypeFolder ] : @[ UTTypeItem ];
      UIDocumentPickerViewController* const picker = [[UIDocumentPickerViewController alloc] initForOpeningContentTypes:types
                                                                                                                  asCopy:!folder];
      picker.allowsMultipleSelection = many ? YES : NO;
      NebulaIosPick* const pick = [[NebulaIosPick alloc] init];
      pick.folder = folder ? YES : NO;
      pick.picked = std::move(*shared);
      picker.delegate = pick;
      if (g_open_picks == nil) {
          g_open_picks = [NSMutableSet set];
      }
      [g_open_picks addObject:pick];
      [over presentViewController:picker animated:YES completion:nil];
      std::fprintf(stderr, "[ios] document picker shown (%s)\n", folder ? "a folder" : many ? "files" : "a file");
    });
}

void export_copy(const std::filesystem::path& file, std::function<void(int)> done) {
    auto shared = std::make_shared<std::function<void(int)>>(std::move(done));
    const std::string path = file.string();
    dispatch_async(dispatch_get_main_queue(), ^{
      UIViewController* const over = presenter();
      if (over == nil) {
          (*shared)(2);
          return;
      }
      NSURL* const url = [NSURL fileURLWithPath:@(path.c_str())];
      UIDocumentPickerViewController* const picker = [[UIDocumentPickerViewController alloc] initForExportingURLs:@[ url ]
                                                                                                           asCopy:YES];
      NebulaIosPick* const pick = [[NebulaIosPick alloc] init];
      pick.exporting = YES;
      pick.exported = std::move(*shared);
      picker.delegate = pick;
      if (g_open_picks == nil) {
          g_open_picks = [NSMutableSet set];
      }
      [g_open_picks addObject:pick];
      [over presentViewController:picker animated:YES completion:nil];
    });
}

std::vector<std::filesystem::path> files_folder_imports() {
    namespace fs = std::filesystem;
    static bool taken = false;
    std::vector<fs::path> out;
    if (taken) {
        return out;
    }
    taken = true;
    @autoreleasepool {
        NSArray<NSString*>* const folders = NSSearchPathForDirectoriesInDomains(NSDocumentDirectory, NSUserDomainMask, YES);
        if (folders.count == 0u) {
            return out;
        }
        const fs::path documents(folders.firstObject.fileSystemRepresentation);
        const fs::path imported = documents / "Imported";
        const fs::path staging = fs::temp_directory_path() / "files-folder-imports";
        std::error_code error;
        // As the settings menu's picker offers them (host_window_sdl.cpp kMods).
        static const char* const kEndings[] = {".luma", ".zip", ".7z", ".rar", ".tar", ".tgz", ".gz",
                                               ".txz",  ".xz",  ".tbz2", ".bz2", ".tzst", ".zst"};
        std::vector<fs::path> found;
        for (auto it = fs::directory_iterator(documents, error); !error && it != fs::directory_iterator(); it.increment(error)) {
            const fs::path& entry = it->path();
            std::string ending = entry.extension().string();
            for (char& c : ending) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            bool mod = false;
            if (it->is_directory(error)) {
                mod = fs::is_regular_file(entry / "luma.json", error);
            } else if (it->is_regular_file(error)) {
                for (const char* known : kEndings) mod = mod || ending == known;
            }
            if (mod) found.push_back(entry);
        }
        std::sort(found.begin(), found.end());
        NSFileManager* const files = NSFileManager.defaultManager;
        for (const fs::path& entry : found) {
            fs::create_directories(imported, error);
            fs::create_directories(staging, error);
            const fs::path copy = staging / entry.filename();
            fs::remove_all(copy, error);
            // A clone on APFS: no second copy of the bytes.
            NSError* failure = nil;
            if (![files copyItemAtPath:@(entry.c_str()) toPath:@(copy.c_str()) error:&failure]) {
                std::fprintf(stderr, "[ios] %s in the Files folder could not be read: %s\n", entry.filename().c_str(),
                             failure.localizedDescription.UTF8String);
                continue;
            }
            fs::path kept = imported / entry.filename();
            for (int n = 2; fs::exists(kept, error); ++n) {
                kept = imported / (entry.stem().string() + " " + std::to_string(n) + entry.extension().string());
            }
            fs::rename(entry, kept, error);
            std::fprintf(stderr, "[ios] %s from the Files folder goes to the importer\n", entry.filename().c_str());
            out.push_back(copy);
        }
    }
    return out;
}

void set_audio_session(void (*headphones_out)()) noexcept {
    SDL_SetHint(SDL_HINT_AUDIO_CATEGORY, "AVAudioSessionCategorySoloAmbient");
    if (headphones_out == nullptr) {
        return;
    }
    @autoreleasepool {
        [NSNotificationCenter.defaultCenter
            addObserverForName:AVAudioSessionRouteChangeNotification
                        object:nil
                         queue:NSOperationQueue.mainQueue
                    usingBlock:^(NSNotification* note) {
                      const NSUInteger reason = [note.userInfo[AVAudioSessionRouteChangeReasonKey] unsignedIntegerValue];
                      if (reason != AVAudioSessionRouteChangeReasonOldDeviceUnavailable) {
                          return;
                      }
                      std::fprintf(stderr, "[ios] the sound's output is gone (headphones out): the game stops at its HOME Menu\n");
                      headphones_out();
                    }];
        [NSNotificationCenter.defaultCenter addObserverForName:AVAudioSessionInterruptionNotification
                                                        object:nil
                                                         queue:NSOperationQueue.mainQueue
                                                    usingBlock:^(NSNotification* note) {
                                                      const NSUInteger type =
                                                          [note.userInfo[AVAudioSessionInterruptionTypeKey] unsignedIntegerValue];
                                                      std::fprintf(stderr, "[ios] audio interruption %s\n",
                                                                   type == AVAudioSessionInterruptionTypeBegan ? "began" : "ended");
                                                    }];
    }
}

void watch_opened_files() noexcept {
    // SDL's UIKit delegate turns a file the system opened Nebula with (Open in Nebula, a share sheet, a launch URL) into
    // a drop of its path, and the access the system lent with the URL is lost with the URL. Both of its ways in
    // (the scene delegate's handleURL:, for launch and scene URLs; the app delegate's sendDropFileForURL:) get the URL first: a file lent
    // from outside the container is read inside startAccessingSecurityScopedResource / stopAccessingSecurityScopedResource,
    // copied to the app's tmp folder, and the copy goes on as the dropped file.
    struct Way {
        const char* delegate;
        SEL selector;
    };
    const Way ways[] = {{"SDLUIKitSceneDelegate", NSSelectorFromString(@"handleURL:")},
                        {"SDLUIKitDelegate", NSSelectorFromString(@"sendDropFileForURL:fromSourceApplication:")}};
    for (const Way& way : ways) {
        const SEL selector = way.selector;
        Class const delegate = NSClassFromString(@(way.delegate));
        Method const method = delegate == Nil ? nullptr : class_getInstanceMethod(delegate, selector);
        if (method == nullptr) {
            continue;
        }
        const IMP original = method_getImplementation(method);
        const bool with_source = method_getNumberOfArguments(method) == 4;
        id replacement;
        if (with_source) {
            replacement = ^(id self_, NSURL* url, NSString* source) {
              reinterpret_cast<void (*)(id, SEL, NSURL*, NSString*)>(original)(self_, selector, lent_copy(url), source);
            };
        } else {
            replacement = ^(id self_, NSURL* url) {
              reinterpret_cast<void (*)(id, SEL, NSURL*)>(original)(self_, selector, lent_copy(url));
            };
        }
        method_setImplementation(method, imp_implementationWithBlock(replacement));
    }
}

void set_orientations() noexcept {
    SDL_SetHint(SDL_HINT_ORIENTATIONS, SDL_IsTablet() ? kTabletOrientations : kPhoneOrientations);
    // The home indicator dims and a swipe from an edge goes to the game first; a second swipe goes to the system.
    SDL_SetHint(SDL_HINT_IOS_HIDE_HOME_INDICATOR, "2");
}

namespace {

// A test run's controller (NEBULA_IOS_TEST_PAD, steps "<seconds>:<what>" apart by commas, the seconds from the window):
// an SDL virtual gamepad connecting ("connect"), going ("remove"), or one of its buttons pressed for a fifth of a second
// (a, b, x, y, start, back, guide, up, down, left, right, lb, rb), as a controller in the player's hand comes, plays
// and goes; a Simulator has no controller of its own unless the Mac lends one. "touch-<control>" is a thumb on the
// on-screen controls instead (ios_touch.h touch_test_press).
void test_pad(const std::string& text) {
    static SDL_JoystickID s_id = 0;
    static SDL_Joystick* s_joystick = nullptr;
    const auto after = [](double seconds, dispatch_block_t work) {
        dispatch_after(dispatch_time(DISPATCH_TIME_NOW, static_cast<int64_t>(seconds * NSEC_PER_SEC)), dispatch_get_main_queue(), work);
    };
    static constexpr std::pair<const char*, SDL_GamepadButton> kButtons[] = {
        {"a", SDL_GAMEPAD_BUTTON_SOUTH},        {"b", SDL_GAMEPAD_BUTTON_EAST},
        {"x", SDL_GAMEPAD_BUTTON_WEST},         {"y", SDL_GAMEPAD_BUTTON_NORTH},
        {"start", SDL_GAMEPAD_BUTTON_START},    {"back", SDL_GAMEPAD_BUTTON_BACK},
        {"guide", SDL_GAMEPAD_BUTTON_GUIDE},    {"up", SDL_GAMEPAD_BUTTON_DPAD_UP},
        {"down", SDL_GAMEPAD_BUTTON_DPAD_DOWN}, {"left", SDL_GAMEPAD_BUTTON_DPAD_LEFT},
        {"right", SDL_GAMEPAD_BUTTON_DPAD_RIGHT}, {"lb", SDL_GAMEPAD_BUTTON_LEFT_SHOULDER},
        {"rb", SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER}};
    std::size_t from = 0;
    while (from < text.size()) {
        const std::size_t end = std::min(text.find(',', from), text.size());
        const std::string step = text.substr(from, end - from);
        from = end + 1;
        const std::size_t colon = step.find(':');
        const double at = std::atof(step.c_str());
        if (colon == std::string::npos || at <= 0.0) {
            continue;
        }
        const std::string what = step.substr(colon + 1);
        if (what.rfind("touch-", 0) == 0) {
            const std::string control = what.substr(6);
            after(at, ^{
              (void)touch_test_press(control);
            });
        } else if (what == "connect") {
            after(at, ^{
              if (s_joystick != nullptr) return;
              SDL_VirtualJoystickDesc desc;
              SDL_INIT_INTERFACE(&desc);
              desc.type = SDL_JOYSTICK_TYPE_GAMEPAD;
              desc.naxes = SDL_GAMEPAD_AXIS_COUNT;
              desc.nbuttons = SDL_GAMEPAD_BUTTON_COUNT;
              desc.name = "Nebula test controller";
              s_id = SDL_AttachVirtualJoystick(&desc);
              s_joystick = s_id != 0 ? SDL_OpenJoystick(s_id) : nullptr;
              std::fprintf(stderr, "[ios] test controller connected (%s)\n", s_joystick != nullptr ? "ok" : SDL_GetError());
            });
        } else if (what == "remove") {
            after(at, ^{
              if (s_joystick == nullptr) return;
              SDL_CloseJoystick(s_joystick);
              s_joystick = nullptr;
              SDL_DetachVirtualJoystick(s_id);
              std::fprintf(stderr, "[ios] test controller gone\n");
            });
        } else {
            for (const auto& [name, button] : kButtons) {
                if (what != name) continue;
                const SDL_GamepadButton pressed = button;
                const char* const label = name;
                after(at, ^{
                  if (s_joystick == nullptr) return;
                  SDL_SetJoystickVirtualButton(s_joystick, pressed, true);
                  std::fprintf(stderr, "[ios] test controller: %s\n", label);
                });
                after(at + 0.2, ^{
                  if (s_joystick != nullptr) SDL_SetJoystickVirtualButton(s_joystick, pressed, false);
                });
            }
        }
    }
}


}  // namespace

float edr_headroom() noexcept {
    return g_edr_headroom.load(std::memory_order_acquire);
}

void window_made(void* sdl_window) noexcept {
    g_window = static_cast<SDL_Window*>(sdl_window);
    @autoreleasepool {
        // The window's screen (potentialEDRHeadroom: iOS 16, the oldest this app runs on).
        UIWindow* const window = uikit_window();
        UIScreen* const screen = window != nil && window.windowScene != nil ? window.windowScene.screen : nil;
        const float headroom = screen != nil ? static_cast<float>(screen.potentialEDRHeadroom) : 1.0f;
        g_edr_headroom.store(std::max(headroom, 1.0f), std::memory_order_release);
        std::fprintf(stderr, "[display] EDR headroom %.2f\n", static_cast<double>(std::max(headroom, 1.0f)));
    }
    if (const char* const pad = std::getenv("NEBULA_IOS_TEST_PAD"); pad != nullptr && pad[0] != '\0') {
        test_pad(pad);
    }
    const char* const asked = std::getenv("NEBULA_IOS_ORIENTATION");
    if (asked == nullptr || asked[0] == '\0') {
        return;
    }
    const std::string text = asked;
    @autoreleasepool {
        if (text.rfind("cycle:", 0) == 0) {
            const double seconds = std::atof(text.c_str() + 6);
            cycle(0, seconds > 0.5 ? seconds : 5.0);
        } else {
            turn_to(text);
        }
    }
}

}  // namespace galaxy::ios
