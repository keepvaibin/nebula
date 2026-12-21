// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The host on Apple's systems, outside SDL (apple_host.h).
#include "apple_host.h"

#include "galaxy/game_module.h"
#include "galaxy/perf_hint.h"

#import <Foundation/Foundation.h>
#include <TargetConditionals.h>
#if TARGET_OS_OSX
#import <CoreAudio/CoreAudio.h>
#endif

#include <fcntl.h>
#include <unistd.h>

#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace galaxy::apple {

namespace {

// The game's data (game.pak, 4.2 GB, made again from the disc at any time) is kept out of iCloud and iTunes backups and
// out of Time Machine (NSURLIsExcludedFromBackupKey on its folder): a backup of a phone holds only what cannot be made
// again (App Store Review Guideline 2.23). The saves beside it are backed up.
void exclude_from_backup(const std::filesystem::path& folder) {
    std::error_code error;
    std::filesystem::create_directories(folder, error);
    @autoreleasepool {
        NSURL* const url = [NSURL fileURLWithPath:@(folder.c_str()) isDirectory:YES];
        NSError* failure = nil;
        if ([url setResourceValue:@YES forKey:NSURLIsExcludedFromBackupKey error:&failure]) {
            std::fprintf(stderr, "[host] game data excluded from backup\n");
        } else {
            std::fprintf(stderr, "[host] game data not excluded from backup: %s\n", failure.localizedDescription.UTF8String);
        }
    }
}

// The system's thermal state (NSProcessInfo.thermalState) as the frame arbiter's headroom (perf_hint.h; 1 is where the
// device throttles, 0.9 lowers the rate, under 0.75 lets it rise): nominal 0.5, fair 0.8 (Apple: "slightly elevated",
// where light throttling begins), serious 0.95 ("reduce usage"), critical 1.0. Read at start and on each change; the
// notification comes on any thread and only stores.
constexpr double kLightHeadroom = 0.8;

double headroom_of(NSProcessInfoThermalState state) {
    switch (state) {
    case NSProcessInfoThermalStateNominal:
        return 0.5;
    case NSProcessInfoThermalStateFair:
        return kLightHeadroom;
    case NSProcessInfoThermalStateSerious:
        return 0.95;
    case NSProcessInfoThermalStateCritical:
        return 1.0;
    }
    return 0.0;
}

const char* name_of(NSProcessInfoThermalState state) {
    switch (state) {
    case NSProcessInfoThermalStateNominal:
        return "nominal";
    case NSProcessInfoThermalStateFair:
        return "fair";
    case NSProcessInfoThermalStateSerious:
        return "serious";
    case NSProcessInfoThermalStateCritical:
        return "critical";
    }
    return "unknown";
}

void give_thermal_state() {
    const NSProcessInfoThermalState state = NSProcessInfo.processInfo.thermalState;
    const double headroom = headroom_of(state);
    galaxy::host::set_thermal_headroom(headroom, kLightHeadroom);
    std::fprintf(stderr, "[host] thermal state %s: headroom %.2f\n", name_of(state), headroom);
}

void watch_thermal_state() {
    static std::atomic<bool> watching{false};
    if (watching.exchange(true)) {
        return;
    }
    give_thermal_state();
    [NSNotificationCenter.defaultCenter addObserverForName:NSProcessInfoThermalStateDidChangeNotification
                                                    object:nil
                                                     queue:nil
                                                usingBlock:^(NSNotification*) {
                                                  give_thermal_state();
                                                }];
}

namespace fs = std::filesystem;

// The arguments main reads, kept for the process's life.
std::vector<std::string> g_argument_text;
std::vector<char*> g_arguments;

fs::path path_of(NSString* text) {
    return text != nil ? fs::path(text.fileSystemRepresentation) : fs::path{};
}

// The data folder as platform_paths.h names it without --data: the user's Library on a Mac, the app's container on an
// iPhone or iPad (NSHomeDirectory there).
fs::path default_data_folder() {
    NSArray<NSString*>* const folders =
        NSSearchPathForDirectoriesInDomains(NSApplicationSupportDirectory, NSUserDomainMask, YES);
    if (folders.count == 0u) {
        return {};
    }
    return path_of(folders.firstObject) / "Nebula";
}

// The game module in the app: Contents/Frameworks on a Mac, Frameworks on an iPhone or iPad, else beside the program
// (a build folder). An app with no mod support holds the plain module only; module_in_app still names a path in Frameworks
// for it (game_module.h), where the host takes the plain file beside it.
fs::path default_module() {
    NSBundle* const bundle = NSBundle.mainBundle;
    const fs::path program = path_of(bundle.executablePath);
    return galaxy::game_module::module_in_app(path_of(bundle.privateFrameworksPath),
                                              program.empty() ? fs::path{} : program.parent_path());
}

// The output to <data>/logs/game.log (the run before: game.previous.log) when no terminal, pipe or file takes it: an
// app started from the Finder or the home screen writes to nothing anyone reads.
void redirect_output(const fs::path& data) {
    if (isatty(STDERR_FILENO) != 0 || data.empty()) {
        return;
    }
#if TARGET_OS_OSX
    // A shell or a test that sent the output to a pipe or a file keeps it; launchd gives an app /dev/null.
    char target[1024]{};
    if (fcntl(STDERR_FILENO, F_GETPATH, target) != 0 || std::strcmp(target, "/dev/null") != 0) {
        return;
    }
#endif
    std::error_code error;
    const fs::path logs = data / "logs";
    fs::create_directories(logs, error);
    fs::rename(logs / "game.log", logs / "game.previous.log", error);
    const std::string log = (logs / "game.log").string();
    if (std::freopen(log.c_str(), "w", stdout) != nullptr) {
        dup2(fileno(stdout), STDERR_FILENO);
        setvbuf(stdout, nullptr, _IOLBF, 0);
        setvbuf(stderr, nullptr, _IONBF, 0);
    }
}

// The system's first language as LANG ("fr_CA.UTF-8", "zh_Hant_HK.UTF-8"), which the game's language follows (runtime_settings.cpp): an app
// has no locale variables of its own.
void name_language() {
    if (std::getenv("LC_ALL") != nullptr || std::getenv("LANG") != nullptr) {
        return;
    }
    NSString* const language = NSLocale.preferredLanguages.firstObject;
    if (language == nil) {
        return;
    }
    NSLocale* const locale = [NSLocale localeWithLocaleIdentifier:language];
    NSString* const code = locale.languageCode;
    if (code == nil) {
        return;
    }
    NSString* const region = locale.countryCode ?: NSLocale.currentLocale.countryCode;
    // The script too where the language names one: "zh-Hant" on a device set to the United States is Traditional Chinese.
    NSString* const script = locale.scriptCode;
    NSString* const written = script != nil ? [NSString stringWithFormat:@"%@_%@", code, script] : code;
    NSString* const lang = region != nil ? [NSString stringWithFormat:@"%@_%@.UTF-8", written, region]
                                         : [NSString stringWithFormat:@"%@.UTF-8", written];
    setenv("LANG", lang.UTF8String, 0);
}

std::atomic<bool> g_audio_answers{true};
std::atomic<bool> g_audio_checked{false};

#if TARGET_OS_OSX
// A Mac's audio system can stop answering (a driver that hangs in the kernel): every program that asks it for its
// devices then waits for ever, and so would the game at its start. Asked here first, on a thread of its own: without an
// answer in two seconds this run has no sound device (SDL's dummy driver) and says so. An SDL_AUDIO_DRIVER already
// chosen stays.
void check_audio_answers() {
    g_audio_checked.store(true, std::memory_order_relaxed);
    if (std::getenv("SDL_AUDIO_DRIVER") != nullptr) {
        return;
    }
    const dispatch_semaphore_t answered = dispatch_semaphore_create(0);
    [NSThread detachNewThreadWithBlock:^{
        const AudioObjectPropertyAddress devices{kAudioHardwarePropertyDevices, kAudioObjectPropertyScopeGlobal,
                                                 kAudioObjectPropertyElementMain};
        UInt32 size = 0;
        (void)AudioObjectGetPropertyDataSize(kAudioObjectSystemObject, &devices, 0, nullptr, &size);
        dispatch_semaphore_signal(answered);
    }];
    if (dispatch_semaphore_wait(answered, dispatch_time(DISPATCH_TIME_NOW, 2 * NSEC_PER_SEC)) != 0) {
        std::fprintf(stderr, "[audio] the system's audio does not answer: this run has no sound (restarting the Mac "
                             "brings it back)\n");
        setenv("SDL_AUDIO_DRIVER", "dummy", 1);
        g_audio_answers.store(false, std::memory_order_relaxed);
    }
}
#endif

}  // namespace

void launch_arguments(int& argc, char**& argv) {
    @autoreleasepool {
        fs::path data;
        bool has_data = false, has_pak = false, has_saves = false, has_module = false;
        g_argument_text.clear();
        for (int i = 0; i < argc; ++i) {
            // The Finder's own argument (-psn_...) and the debugger's (-NSDocumentRevisionsDebugMode YES) are not the game's.
            const std::string_view argument = argv[i];
            if (i > 0 && argument.starts_with("-psn_")) {
                continue;
            }
            if (i > 0 && argument.starts_with("-NS") && i + 1 < argc) {
                ++i;
                continue;
            }
            if (i + 1 < argc) {
                has_data = has_data || argument == "--data";
                has_pak = has_pak || argument == "--pak";
                has_saves = has_saves || argument == "--saves";
                has_module = has_module || argument == "--module";
                if (argument == "--data") {
                    data = argv[i + 1];
                }
            }
            g_argument_text.emplace_back(argument);
        }
        if (!has_data) {
            data = default_data_folder();
            if (!data.empty()) {
                g_argument_text.insert(g_argument_text.end(), {"--data", data.string()});
            }
        }
        if (!data.empty()) {
            std::error_code error;
            fs::create_directories(data, error);
            if (!has_pak) {
                g_argument_text.insert(g_argument_text.end(), {"--pak", (data / "game" / "game.pak").string()});
            }
            if (!has_saves) {
                fs::create_directories(data / "saves", error);
                g_argument_text.insert(g_argument_text.end(), {"--saves", (data / "saves").string()});
            }
        }
        if (!has_module) {
            if (const fs::path module = default_module(); !module.empty()) {
                g_argument_text.insert(g_argument_text.end(), {"--module", module.string()});
            }
        }
        redirect_output(data);
        if (!data.empty()) {
            exclude_from_backup(data / "game");  // after the log has its file: the line is in it
        }
        name_language();
        watch_thermal_state();
#if TARGET_OS_OSX
        check_audio_answers();
#endif
        g_arguments.clear();
        for (std::string& text : g_argument_text) {
            g_arguments.push_back(text.data());
        }
        g_arguments.push_back(nullptr);
        argc = static_cast<int>(g_argument_text.size());
        argv = g_arguments.data();
    }
}

bool audio_answers() noexcept {
    return g_audio_answers.load(std::memory_order_relaxed);
}

}  // namespace galaxy::apple
