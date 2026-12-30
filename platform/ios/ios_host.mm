// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The iPhone and iPad host's own pieces beside SDL's (ios_host.h).
#include "ios_host.h"
#include "ios_touch.h"
#include "galaxy/picked_files.h"

#import <AVFAudio/AVFAudio.h>
#import <UIKit/UIKit.h>
#import <objc/runtime.h>
#import <UniformTypeIdentifiers/UniformTypeIdentifiers.h>

#include <SDL3/SDL.h>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <memory>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

namespace galaxy::ios {

namespace {

constexpr const char* kTabletOrientations = "LandscapeLeft LandscapeRight Portrait PortraitUpsideDown";
constexpr const char* kPhoneOrientations = "LandscapeLeft LandscapeRight Portrait";

SDL_Window* g_window = nullptr;
std::atomic<float> g_edr_headroom{1.0f};  // edr_headroom
std::atomic<void (*)()> g_audio_reset{nullptr};  // set_audio_reset_hook; run on the main thread
std::atomic<float> g_output_latency{-1.0f};  // output_latency_frames, in seconds; below 0: not read yet
bool g_resume_pending = false;  // an interruption ended without the system's leave to resume (main thread)

// The output's delay (outputLatency + IOBufferDuration), read now and kept for output_latency_frames.
float read_output_latency() noexcept {
    @autoreleasepool {
        AVAudioSession* const session = AVAudioSession.sharedInstance;
        const double latency = session.outputLatency;
        const double buffer = session.IOBufferDuration;
        const float seconds = static_cast<float>(std::clamp(latency + buffer, 0.0, 0.5));
        const float before = g_output_latency.exchange(seconds, std::memory_order_acq_rel);
        if (before < 0.0f || std::abs(before - seconds) > 0.0005f) {
            std::fprintf(stderr, "[sound] iOS session %.0f Hz, IO buffer %.1f ms, output latency %.1f ms\n", session.sampleRate,
                         buffer * 1000.0, latency * 1000.0);
        }
        return seconds;
    }
}

// The session active again and the sound made again (after an interruption): SDL's own resume can fail while the
// session is still inactive, and a stream made again starts clean.
void take_session_back(const char* why) {
    @autoreleasepool {
        NSError* failure = nil;
        if (![AVAudioSession.sharedInstance setActive:YES error:&failure]) {
            std::fprintf(stderr, "[sound] session not taken back (%s): %s\n", why, failure.localizedDescription.UTF8String);
            return;
        }
    }
    g_resume_pending = false;
    std::fprintf(stderr, "[sound] session taken back (%s)\n", why);
    if (void (*const reset)() = g_audio_reset.load(std::memory_order_acquire); reset != nullptr) {
        reset();
    }
    (void)read_output_latency();
}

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

// `url` copied into the app's tmp folder (tmp/<into>/<a new id>/<its name>), read inside a coordinated read (a file
// provider's item is brought down first and not written meanwhile) and inside the security-scoped access the system lent
// with it, which ends here. nil: not copied (logged). Off the main thread: a folder may be large.
NSURL* coordinated_copy(NSURL* url, NSString* into) {
    const BOOL scoped = [url startAccessingSecurityScopedResource];
    NSFileManager* const files = NSFileManager.defaultManager;
    NSURL* const folder = [[[NSURL fileURLWithPath:NSTemporaryDirectory()] URLByAppendingPathComponent:into isDirectory:YES]
        URLByAppendingPathComponent:NSUUID.UUID.UUIDString
                        isDirectory:YES];
    __block NSURL* copy = nil;
    __block NSString* why = nil;
    NSError* made = nil;
    NSError* coordination = nil;
    if ([files createDirectoryAtURL:folder withIntermediateDirectories:YES attributes:nil error:&made]) {
        NSFileCoordinator* const coordinator = [[NSFileCoordinator alloc] initWithFilePresenter:nil];
        [coordinator coordinateReadingItemAtURL:url
                                        options:NSFileCoordinatorReadingWithoutChanges
                                          error:&coordination
                                     byAccessor:^(NSURL* reading) {
                                       NSURL* const target = [folder URLByAppendingPathComponent:url.lastPathComponent];
                                       NSError* failure = nil;
                                       if ([files copyItemAtURL:reading toURL:target error:&failure]) {
                                           copy = target;
                                       } else {
                                           why = failure.localizedDescription;
                                       }
                                     }];
    } else {
        why = made.localizedDescription;
    }
    if (scoped) {
        [url stopAccessingSecurityScopedResource];
    }
    if (copy == nil) {
        if (why == nil) {
            why = coordination != nil ? coordination.localizedDescription : @"not read";
        }
        std::fprintf(stderr, "[ios] %s could not be read: %s\n", url.lastPathComponent.UTF8String, why.UTF8String);
    }
    return copy;
}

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
    std::function<void(galaxy::PickedFiles)> done = std::move(self.picked);
    NSArray<NSURL*>* const given = urls != nil ? urls : @[];
    const BOOL folder = self.folder;
    dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
      // Files come as the picker's own copies in the app's tmp folder, which need no access. A folder is opened where
      // it lies: it is copied here inside its lent access, which then ends (a start without its stop holds the
      // system's resources for the run), and the import reads the copy.
      std::vector<std::filesystem::path> chosen;
      unsigned failed = 0u;
      for (NSURL* url in given) {
          NSURL* const readable = folder ? coordinated_copy(url, @"picked-folders") : url;
          if (readable != nil && readable.fileSystemRepresentation != nullptr) {
              chosen.emplace_back(readable.fileSystemRepresentation);
          } else {
              ++failed;  // the menu says so (picked_files.h)
          }
      }
      if (folder && !chosen.empty()) {
          std::fprintf(stderr, "[ios] picked folder copied for the import\n");
      }
      galaxy::PickedFiles answer(std::move(chosen));
      answer.failed = failed;
      done(std::move(answer));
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

// A file the system lent with `url`, handed to `give` (on the main thread) as a copy in the app's tmp folder, made off
// the main thread inside a coordinated read and the lent access (coordinated_copy). Not lent (inside the container, or
// not a file: a nebula:// link): `url` as it came, at once. Not readable: `url` as it came, after the try.
void with_lent_copy(NSURL* url, void (^give)(NSURL*)) {
    if (url == nil || !url.isFileURL || ![url startAccessingSecurityScopedResource]) {
        give(url);
        return;
    }
    [url stopAccessingSecurityScopedResource];
    dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
      NSURL* const copy = coordinated_copy(url, @"opened-files");
      if (copy != nil) {
          std::fprintf(stderr, "[ios] %s opened from another app goes to the importer\n", url.lastPathComponent.UTF8String);
      }
      dispatch_async(dispatch_get_main_queue(), ^{
        give(copy != nil ? copy : url);
      });
    });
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

namespace {

std::mutex g_imports_mutex;
std::vector<std::filesystem::path> g_imports_ready;  // under g_imports_mutex
// Each copy handed to the importer, and the mod it was made from in Documents/Imported: kept there until the import took
// it (galaxy::imported_file), so a failed or refused import loses nothing the player put in the Files folder.
std::vector<std::pair<std::filesystem::path, std::filesystem::path>> g_imports_kept;  // under g_imports_mutex
bool g_imports_watched = false;  // main thread

// The import's end for a file handed over (on the import's thread): a mod the import took is in the mods folder, so its
// copy in Imported and the handed copy go; one it did not take stays in Imported.
void files_folder_import_ended(const std::filesystem::path& handed, bool imported) {
    std::filesystem::path kept;
    {
        std::lock_guard<std::mutex> lock(g_imports_mutex);
        const auto it = std::find_if(g_imports_kept.begin(), g_imports_kept.end(), [&](const auto& one) { return one.first == handed; });
        if (it == g_imports_kept.end()) {
            return;  // not one of the Files folder's
        }
        kept = it->second;
        g_imports_kept.erase(it);
    }
    if (!imported) {
        std::fprintf(stderr, "[ios] %s was not imported: kept in Imported\n", kept.filename().c_str());
        return;
    }
    std::error_code error;
    std::filesystem::remove_all(kept, error);
    std::error_code staged;
    std::filesystem::remove_all(handed, staged);
    if (error) {
        std::fprintf(stderr, "[ios] %s imported; its copy in Imported stays (%s)\n", kept.filename().c_str(), error.message().c_str());
    } else {
        std::fprintf(stderr, "[ios] %s imported: its copy in Imported removed\n", kept.filename().c_str());
    }
}

// One look in the Files folder (files_folder_imports): each mod there is moved into Documents/Imported first, so that a
// later look never takes it twice, and the moved one is copied (an APFS clone) into the app's tmp folder for the
// importer. A mod that cannot be moved stays where it is and is not taken. Each pair: the copy, and the mod in Imported.
std::vector<std::pair<std::filesystem::path, std::filesystem::path>> take_files_folder() {
    namespace fs = std::filesystem;
    std::vector<std::pair<fs::path, fs::path>> out;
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
        static const char* const kEndings[] = {".luma", ".lumas", ".zip", ".7z", ".rar"};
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
            fs::path kept = imported / entry.filename();
            for (int n = 2; fs::exists(kept, error); ++n) {
                kept = imported / (entry.stem().string() + " " + std::to_string(n) + entry.extension().string());
            }
            std::error_code moved;
            fs::rename(entry, kept, moved);
            if (moved) {
                std::fprintf(stderr, "[ios] %s stays in the Files folder: not moved into Imported (%s)\n", entry.filename().c_str(),
                             moved.message().c_str());
                continue;
            }
            const fs::path copy = staging / entry.filename();
            fs::remove_all(copy, error);
            // A clone on APFS: no second copy of the bytes.
            NSError* failure = nil;
            if (![files copyItemAtPath:@(kept.c_str()) toPath:@(copy.c_str()) error:&failure]) {
                std::fprintf(stderr, "[ios] %s from the Files folder could not be read (kept in Imported): %s\n",
                             entry.filename().c_str(), failure.localizedDescription.UTF8String);
                continue;
            }
            std::fprintf(stderr, "[ios] %s from the Files folder goes to the importer\n", entry.filename().c_str());
            out.emplace_back(copy, kept);
        }
    }
    return out;
}

// A look in the Files folder off the main thread (a mod may be large), its finds kept for the next pump.
void look_in_files_folder() {
    static dispatch_queue_t s_queue = dispatch_queue_create("nebula.files-folder", DISPATCH_QUEUE_SERIAL);
    dispatch_async(s_queue, ^{
      std::vector<std::pair<std::filesystem::path, std::filesystem::path>> found = take_files_folder();
      if (found.empty()) {
          return;
      }
      std::lock_guard<std::mutex> lock(g_imports_mutex);
      for (auto& one : found) {
          g_imports_ready.push_back(one.first);
          g_imports_kept.push_back(std::move(one));
      }
    });
}

}  // namespace

std::vector<std::filesystem::path> files_folder_imports() {
    // A look at the first pump, and again each time the app comes back to the front: the player may have put a mod in
    // the Files folder meanwhile.
    if (!g_imports_watched) {
        g_imports_watched = true;
        galaxy::set_imported_file_hook(&files_folder_import_ended);
        look_in_files_folder();
        [NSNotificationCenter.defaultCenter addObserverForName:UIApplicationWillEnterForegroundNotification
                                                        object:nil
                                                         queue:NSOperationQueue.mainQueue
                                                    usingBlock:^(NSNotification*) {
                                                      look_in_files_folder();
                                                    }];
    }
    std::vector<std::filesystem::path> out;
    std::lock_guard<std::mutex> lock(g_imports_mutex);
    out.swap(g_imports_ready);
    return out;
}

void set_audio_session(void (*headphones_out)()) noexcept {
    SDL_SetHint(SDL_HINT_AUDIO_CATEGORY, "AVAudioSessionCategorySoloAmbient");
    // SDL's buffer for 48 kHz would be 1024 frames (21 ms); 512 is the 10 ms the session's IO buffer is asked for.
    SDL_SetHint(SDL_HINT_AUDIO_DEVICE_SAMPLE_FRAMES, "512");
    @autoreleasepool {
        AVAudioSession* const session = AVAudioSession.sharedInstance;
        NSError* failure = nil;
        if (![session setPreferredSampleRate:48000.0 error:&failure]) {
            std::fprintf(stderr, "[sound] 48 kHz not taken: %s\n", failure.localizedDescription.UTF8String);
        }
        failure = nil;
        if (![session setPreferredIOBufferDuration:0.010 error:&failure]) {
            std::fprintf(stderr, "[sound] 10 ms IO buffer not taken: %s\n", failure.localizedDescription.UTF8String);
        }
        [NSNotificationCenter.defaultCenter
            addObserverForName:AVAudioSessionRouteChangeNotification
                        object:nil
                         queue:NSOperationQueue.mainQueue
                    usingBlock:^(NSNotification* note) {
                      (void)read_output_latency();  // another output, another delay (Bluetooth: far longer)
                      const NSUInteger reason = [note.userInfo[AVAudioSessionRouteChangeReasonKey] unsignedIntegerValue];
                      if (reason != AVAudioSessionRouteChangeReasonOldDeviceUnavailable || headphones_out == nullptr) {
                          return;
                      }
                      std::fprintf(stderr, "[ios] the sound's output is gone (headphones out): the game stops at its HOME Menu\n");
                      headphones_out();
                    }];
        // A call, an alarm, Siri: the game stops at its HOME Menu as for headphones taken out (SDL pauses the sound).
        // The background's own interruption (the app suspended) is not one: the background stops the game itself. At
        // the end the session is taken back at once with the system's leave, else when the app is next active.
        [NSNotificationCenter.defaultCenter
            addObserverForName:AVAudioSessionInterruptionNotification
                        object:nil
                         queue:NSOperationQueue.mainQueue
                    usingBlock:^(NSNotification* note) {
                      const NSUInteger type = [note.userInfo[AVAudioSessionInterruptionTypeKey] unsignedIntegerValue];
                      if (type == AVAudioSessionInterruptionTypeBegan) {
                          const NSUInteger reason = [note.userInfo[AVAudioSessionInterruptionReasonKey] unsignedIntegerValue];
                          const bool suspended = reason == AVAudioSessionInterruptionReasonAppWasSuspended;
                          std::fprintf(stderr, "[sound] interruption began%s\n", suspended ? " (app suspended)" : "");
                          if (!suspended && headphones_out != nullptr) {
                              headphones_out();
                          }
                          return;
                      }
                      const NSUInteger options = [note.userInfo[AVAudioSessionInterruptionOptionKey] unsignedIntegerValue];
                      if ((options & AVAudioSessionInterruptionOptionShouldResume) != 0u) {
                          take_session_back("interruption ended");
                      } else {
                          g_resume_pending = true;
                          std::fprintf(stderr, "[sound] interruption ended; the session comes back when the app is active\n");
                      }
                    }];
        [NSNotificationCenter.defaultCenter addObserverForName:UIApplicationDidBecomeActiveNotification
                                                        object:nil
                                                         queue:NSOperationQueue.mainQueue
                                                    usingBlock:^(NSNotification*) {
                                                      if (g_resume_pending) {
                                                          take_session_back("app active");
                                                      }
                                                    }];
        [NSNotificationCenter.defaultCenter addObserverForName:AVAudioSessionMediaServicesWereResetNotification
                                                        object:nil
                                                         queue:NSOperationQueue.mainQueue
                                                    usingBlock:^(NSNotification*) {
                                                      std::fprintf(stderr, "[sound] the system's media services restarted\n");
                                                      if (void (*const reset)() = g_audio_reset.load(std::memory_order_acquire);
                                                          reset != nullptr) {
                                                          reset();
                                                      }
                                                      (void)read_output_latency();
                                                    }];
    }
}

std::uint32_t output_latency_frames(std::uint32_t rate) noexcept {
    float seconds = g_output_latency.load(std::memory_order_acquire);
    if (seconds < 0.0f) {
        seconds = read_output_latency();
    }
    return static_cast<std::uint32_t>(seconds * static_cast<float>(rate) + 0.5f);
}

void release_audio_session() noexcept {
    @autoreleasepool {
        NSError* failure = nil;
        if ([AVAudioSession.sharedInstance setActive:NO
                                         withOptions:AVAudioSessionSetActiveOptionNotifyOthersOnDeactivation
                                               error:&failure]) {
            std::fprintf(stderr, "[sound] session released\n");
        } else {
            std::fprintf(stderr, "[sound] session not released: %s\n", failure.localizedDescription.UTF8String);
        }
    }
}

void set_audio_reset_hook(void (*reset)()) noexcept {
    g_audio_reset.store(reset, std::memory_order_release);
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
        // SDL's handling only queues a drop of the path, so it may come a moment later, once the copy is made.
        if (with_source) {
            replacement = ^(id self_, NSURL* url, NSString* source) {
              with_lent_copy(url, ^(NSURL* given) {
                reinterpret_cast<void (*)(id, SEL, NSURL*, NSString*)>(original)(self_, selector, given, source);
              });
            };
        } else {
            replacement = ^(id self_, NSURL* url) {
              with_lent_copy(url, ^(NSURL* given) {
                reinterpret_cast<void (*)(id, SEL, NSURL*)>(original)(self_, selector, given);
              });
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
        } else if (what == "audio-reset") {
            // The media services' restart as the sound sees it (the hook; Settings > Developer can restart them for real).
            after(at, ^{
              std::fprintf(stderr, "[ios] test step: media services reset\n");
              if (void (*const reset)() = g_audio_reset.load(std::memory_order_acquire); reset != nullptr) {
                  reset();
              }
            });
        } else if (what.rfind("pick-folder-copy=", 0) == 0) {
            // A folder copied as a picked one is (coordinated_copy), from a path the test put in the app's container.
            const std::string path = what.substr(17);
            after(at, ^{
              dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
                NSURL* const copy = coordinated_copy([NSURL fileURLWithPath:@(path.c_str()) isDirectory:YES], @"picked-folders");
                std::fprintf(stderr, "[ios] test step: folder copy %s\n", copy != nil ? copy.fileSystemRepresentation : "failed");
              });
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
        // The game's window is on the device's own screen: SDL may have taken an external display's scene, which was
        // connected before it (svc.display, display_backend_ios.mm).
        if (window.windowScene != nil &&
            ![window.windowScene.session.role isEqualToString:UIWindowSceneSessionRoleApplication]) {
            for (UIScene* scene in UIApplication.sharedApplication.connectedScenes) {
                if ([scene isKindOfClass:UIWindowScene.class] &&
                    [scene.session.role isEqualToString:UIWindowSceneSessionRoleApplication]) {
                    window.windowScene = (UIWindowScene*)scene;
                    window.frame = window.windowScene.coordinateSpace.bounds;
                    break;
                }
            }
        }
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
