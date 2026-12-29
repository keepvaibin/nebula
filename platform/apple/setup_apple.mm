// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The first start on a Mac: the game needs the player's own copy of the disc, once. With
// no game.pak where the game reads it, a small window asks for the disc image, has the importer (crates/nebula-import,
// linked into the app: its C functions) check it and build game.pak from it, and shows how far that is. Nothing of
// the disc image is changed, and nothing is fetched from anywhere.
#import <AppKit/AppKit.h>

#include "apple_host.h"
#include "galaxy/asset_store.h"
#include "galaxy/disc_hash_file.h"
#include "galaxy/host_text.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <pthread.h>
#include <string>
#include <system_error>
#include <thread>

// crates/nebula-import/src/c_api.rs.
extern "C" {
std::uint64_t nebula_import_room_needed();
char* nebula_import_identify(const char* input);
char* nebula_import_build(const char* input, const char* output, bool (*progress)(std::uint64_t, std::uint64_t, void*),
                          void* context);
void nebula_import_free(char* text);
}

namespace {

std::atomic<bool> g_cancel{false};
std::atomic<std::uint64_t> g_done{0};
std::atomic<std::uint64_t> g_total{0};

bool import_progress(std::uint64_t done, std::uint64_t total, void*) {
    g_done.store(done, std::memory_order_relaxed);
    g_total.store(total, std::memory_order_relaxed);
    return !g_cancel.load(std::memory_order_relaxed);
}

enum : NSInteger { kSetupDone = 1, kSetupQuit = 2 };

// A host text in the player's language (galaxy/host_text.h), for AppKit.
NSString* said(std::string_view english) {
    const std::string_view text = galaxy::host_text(english);
    return [[NSString alloc] initWithBytes:text.data() length:text.size() encoding:NSUTF8StringEncoding];
}

// The game's data, its own size and some to spare: an empty string when the drive has room for it, else the words.
// An earlier game.pak the new one takes the place of is removed first where there is room for one only: the game cannot use it, or
// setup would not be open.
std::string room_for_the_game(const std::filesystem::path& folder, const std::filesystem::path& earlier) {
    const double needed = static_cast<double>(nebula_import_room_needed());
    @autoreleasepool {
        NSURL* const url = [NSURL fileURLWithPath:@(folder.c_str()) isDirectory:YES];
        NSNumber* free = nil;
        if (![url getResourceValue:&free forKey:NSURLVolumeAvailableCapacityForImportantUsageKey error:nil] || free == nil) {
            return {};  // not known: the import itself says if it runs out
        }
        if (free.doubleValue >= needed) {
            return {};
        }
        std::error_code error;
        const std::uintmax_t size = std::filesystem::file_size(earlier, error);
        if (!error && free.doubleValue + static_cast<double>(size) >= needed && std::filesystem::remove(earlier, error)) {
            std::fprintf(stderr, "[setup] the earlier game.pak was removed first: there is room for one\n");
            return {};
        }
        std::string words(galaxy::host_text("Nebula needs {0} GB free on this Mac to set up the game; {1} GB is free."));
        const double amounts[] = {needed / 1e9, free.doubleValue / 1e9};
        for (int i = 0; i < 2; ++i) {
            char token[4] = {'{', static_cast<char>('0' + i), '}', '\0'};
            char amount[32];
            std::snprintf(amount, sizeof(amount), "%.1f", amounts[i]);
            if (const std::size_t at = words.find(token); at != std::string::npos) words.replace(at, 3u, amount);
        }
        return words;
    }
}

}  // namespace

@interface NebulaSetup : NSObject <NSWindowDelegate>
@property(nonatomic) NSWindow* window;
@property(nonatomic) NSTextField* words;
@property(nonatomic) NSProgressIndicator* bar;
@property(nonatomic) NSButton* choose;
@property(nonatomic) NSButton* leave;
@property(nonatomic) NSTimer* timer;
@property(nonatomic) BOOL working;
@property(nonatomic) std::string pak;
@end

@implementation NebulaSetup

- (instancetype)initWithPak:(const std::string&)pak again:(BOOL)again {
    self = [super init];
    if (self == nil) {
        return nil;
    }
    _pak = pak;
    const NSRect frame = NSMakeRect(0, 0, 520, 230);
    _window = [[NSWindow alloc] initWithContentRect:frame
                                          styleMask:NSWindowStyleMaskTitled | NSWindowStyleMaskClosable
                                            backing:NSBackingStoreBuffered
                                              defer:NO];
    _window.title = @"Nebula";
    _window.releasedWhenClosed = NO;
    _window.restorable = NO;
    _window.delegate = self;
    NSView* const content = _window.contentView;
    // Placed by their alignment rects (what is drawn, without a control's own margins), so that the text, the bar and
    // the buttons' edges line up: Apple's 20 points from the window's edges, 12 between buttons, 8 between lines.
    const CGFloat width = frame.size.width;
    const CGFloat height = frame.size.height;
    const CGFloat margin = 20.0;
    const auto place = [](NSView* view, CGFloat x, CGFloat y, CGFloat w, CGFloat h) {
        view.frame = [view frameForAlignmentRect:NSMakeRect(x, y, w, h)];
    };
    _choose = [NSButton buttonWithTitle:said("Choose disc image…") target:self action:@selector(chooseImage:)];
    _choose.keyEquivalent = @"\r";
    _leave = [NSButton buttonWithTitle:said("Quit") target:self action:@selector(leave:)];
    const NSSize choose = _choose.intrinsicContentSize;
    const NSSize leave = _leave.intrinsicContentSize;
    const CGFloat chooseWidth = std::max<CGFloat>(choose.width, 96.0);
    const CGFloat leaveWidth = std::max<CGFloat>(leave.width, 96.0);
    place(_choose, width - margin - chooseWidth, margin, chooseWidth, choose.height);
    place(_leave, width - margin - chooseWidth - 12.0 - leaveWidth, margin, leaveWidth, leave.height);
    [content addSubview:_choose];
    [content addSubview:_leave];
    _bar = [[NSProgressIndicator alloc] initWithFrame:NSZeroRect];
    _bar.style = NSProgressIndicatorStyleBar;
    _bar.indeterminate = NO;
    _bar.minValue = 0.0;
    _bar.maxValue = 1.0;
    _bar.hidden = YES;
    const CGFloat barY = margin + choose.height + margin;
    place(_bar, margin, barY, width - margin * 2.0, std::max<CGFloat>(_bar.intrinsicContentSize.height, 6.0));
    [content addSubview:_bar];
    NSTextField* const title = [NSTextField labelWithString:said("Set up Nebula")];
    title.font = [NSFont boldSystemFontOfSize:17];
    const CGFloat titleHeight = title.intrinsicContentSize.height;
    place(title, margin, height - margin - titleHeight, width - margin * 2.0, titleHeight);
    [content addSubview:title];
    _words = [NSTextField
        wrappingLabelWithString:again ? said("Nebula's copy of the game is from an earlier version or is damaged. Choose your Super Mario Galaxy disc image to set it up again.")
                                      : said("Choose your Super Mario Galaxy disc image. This is done once.")];
    const CGFloat wordsTop = height - margin - titleHeight - 8.0;
    const CGFloat wordsBottom = barY + [_bar alignmentRectForFrame:_bar.frame].size.height + 12.0;
    place(_words, margin, wordsBottom, width - margin * 2.0, wordsTop - wordsBottom);
    [content addSubview:_words];
    [_window center];
    return self;
}

- (void)say:(NSString*)text {
    self.words.stringValue = text;
}

- (void)leave:(id)sender {
    if (self.working) {
        // The importer stops at its next step; the window goes on showing until it has.
        g_cancel.store(true, std::memory_order_relaxed);
        [self say:said("Stopping…")];
        self.leave.enabled = NO;
        return;
    }
    [NSApp stopModalWithCode:kSetupQuit];
}

- (BOOL)windowShouldClose:(NSWindow*)sender {
    [self leave:sender];
    return NO;
}

- (void)chooseImage:(id)sender {
    NSOpenPanel* const panel = [NSOpenPanel openPanel];
    panel.canChooseFiles = YES;
    panel.canChooseDirectories = YES;  // a folder the disc was extracted to
    panel.allowsMultipleSelection = NO;
    panel.message = said("Choose your Super Mario Galaxy disc image");
    [panel beginSheetModalForWindow:self.window
                  completionHandler:^(NSModalResponse result) {
                      if (result == NSModalResponseOK && panel.URL.fileSystemRepresentation != nullptr) {
                          [self importFrom:std::string(panel.URL.fileSystemRepresentation)];
                      }
                  }];
}

- (void)importFrom:(std::string)input {
    self.working = YES;
    self.choose.enabled = NO;
    self.leave.title = said("Cancel");
    self.bar.hidden = NO;
    self.bar.doubleValue = 0.0;
    [self say:said("Checking…")];
    g_cancel.store(false, std::memory_order_relaxed);
    g_done.store(0, std::memory_order_relaxed);
    g_total.store(0, std::memory_order_relaxed);
    self.timer = [NSTimer timerWithTimeInterval:0.1 target:self selector:@selector(tick:) userInfo:nil repeats:YES];
    [NSRunLoop.currentRunLoop addTimer:self.timer forMode:NSRunLoopCommonModes];
    const std::string output = self.pak;
    // The player asked for it and waits for it: macOS neither slows the app (App Nap, as it does an app whose window
    // is behind others) nor lets the Mac sleep until it is done.
    id const activity = [NSProcessInfo.processInfo beginActivityWithOptions:NSActivityUserInitiated
                                                                     reason:@"Setting up the game from the disc image"];
    std::thread([self, input, output, activity] {
        pthread_set_qos_class_self_np(QOS_CLASS_USER_INITIATED, 0);
        const auto began = std::chrono::steady_clock::now();
        const auto seconds = [began] {
            return std::chrono::duration<double>(std::chrono::steady_clock::now() - began).count();
        };
        std::string failure;
        // What the image is first: a wrong disc is said in the importer's own words before anything is written.
        char* const identity = nebula_import_identify(input.c_str());
        bool supported = false;
        if (identity != nullptr) {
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
        std::fprintf(stderr, "[setup] disc image checked in %.1f s\n", seconds());
        if (supported) {
            dispatch_async(dispatch_get_main_queue(), ^{
                [self say:said("Setting up…")];
            });
            // Built beside its place and moved there whole: a stopped import leaves no half of a game.pak. What an
            // import that never finished (the Mac turned off) left is cleared first.
            std::error_code error;
            const std::filesystem::path place(output);
            std::filesystem::create_directories(place.parent_path(), error);
            const std::filesystem::path partial = place.string() + ".partial";
            std::filesystem::remove(partial, error);
            std::filesystem::remove(place.parent_path() / ("." + partial.filename().string() + ".importing"), error);
            failure = room_for_the_game(place.parent_path(), place);
        }
        if (supported && failure.empty()) {
            std::error_code error;
            const std::filesystem::path place(output);
            const std::filesystem::path partial = place.string() + ".partial";
            char* const refused = nebula_import_build(input.c_str(), partial.c_str(), &import_progress, nullptr);
            std::fprintf(stderr, "[setup] game.pak built in %.1f s\n", seconds());
            if (refused != nullptr) {
                failure = g_cancel.load(std::memory_order_relaxed) ? std::string(galaxy::host_text("Stopped.")) : std::string(refused);
                nebula_import_free(refused);
                std::filesystem::remove(partial, error);
                galaxy::remove_disc_hash(partial);
            } else {
                std::filesystem::rename(partial, place, error);
                if (!error) galaxy::move_disc_hash(partial, place);
                if (error) {
                    failure = galaxy::host_text("The game's data could not be saved.");
                } else if (!galaxy::apple::game_data_opens(output)) {
                    // Read back as the game reads it: what was written is what the game will find.
                    std::filesystem::remove(place, error);
                    galaxy::remove_disc_hash(place);
                    failure = galaxy::host_text("The game's data could not be read back from this Mac's drive. Try again.");
                }
            }
        }
        dispatch_async(dispatch_get_main_queue(), ^{
            [NSProcessInfo.processInfo endActivity:activity];
            [self finished:failure];
        });
    }).detach();
}

- (void)tick:(NSTimer*)timer {
    const std::uint64_t total = g_total.load(std::memory_order_relaxed);
    if (total != 0u) {
        self.bar.doubleValue = static_cast<double>(g_done.load(std::memory_order_relaxed)) / static_cast<double>(total);
    }
}

- (void)finished:(std::string)failure {
    [self.timer invalidate];
    self.timer = nil;
    self.working = NO;
    if (failure.empty()) {
        [NSApp stopModalWithCode:kSetupDone];
        return;
    }
    self.bar.hidden = YES;
    self.choose.enabled = YES;
    self.leave.enabled = YES;
    self.leave.title = said("Quit");
    [self say:@(failure.c_str())];
}

@end

namespace galaxy::apple {

bool game_data_opens(const std::string& pak) {
    galaxy::assets::AssetStore store;
    if (!store.open(pak)) {
        return false;
    }
    // The releases the game plays (host_main.cpp open_pak).
    const std::string_view id = store.game_id();
    return id == "RMGE01" || id == "RMGP01" || id == "RMGJ01" || id == "RMGK01";
}

bool ensure_game_data(int argc, char** argv) {
    // The command-line tools that read no game data: the mods tools (host_main.cpp run_mods_tool) and LumaCore's
    // describers. They answer on stdout and end; a setup window would hold them for ever.
    if (argc >= 2) {
        const std::string first = argv[1];
        if (first == "--import-mod" || first == "--list-mods" || first == "--remove-mod" || first == "--luma-describe" ||
            first == "--luma-services") {
            return true;
        }
    }
    std::string pak;
    for (int i = 1; i + 1 < argc; ++i) {
        if (std::string(argv[i]) == "--pak") {
            pak = argv[i + 1];
        }
    }
    std::error_code error;
    if (pak.empty()) {
        return true;
    }
    // A game.pak the game can open is the game's; one of an earlier store version (an update changed what the
    // importer writes) or a damaged one is set up again from the disc image, as the game cannot use it.
    const bool present = std::filesystem::exists(pak, error);
    if (present && game_data_opens(pak)) {
        return true;
    }
    if (present) {
        std::fprintf(stderr, "[setup] %s is not a game.pak this version of Nebula reads\n", pak.c_str());
    }
    // A run with no screen has nobody to ask; a start check (host_main.cpp run_start_check) and a module check need no game data.
    for (int i = 1; i < argc; ++i) {
        if (std::string(argv[i]) == "--seconds" || std::string(argv[i]) == "--start-check" ||
            std::string(argv[i]) == "--module-check") {
            return true;
        }
    }
    @autoreleasepool {
        start_app();  // the app as the game has it, its delegate first
        NebulaSetup* const setup = [[NebulaSetup alloc] initWithPak:pak again:present];
        [setup.window makeKeyAndOrderFront:nil];
        [NSApp activateIgnoringOtherApps:YES];
        const NSModalResponse answer = [NSApp runModalForWindow:setup.window];
        [setup.window orderOut:nil];
        std::fprintf(stderr, "[setup] %s\n", answer == kSetupDone ? "game.pak made from the player's disc image" : "left without setting up");
        return answer == kSetupDone;
    }
}

}  // namespace galaxy::apple
