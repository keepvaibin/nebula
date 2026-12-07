// SPDX-License-Identifier: GPL-3.0-only
// The iPhone and iPad host's own pieces beside SDL's (ios_host.h).
#include "ios_host.h"

#import <UIKit/UIKit.h>

#include <SDL3/SDL.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

namespace galaxy::ios {

namespace {

constexpr const char* kTabletOrientations = "LandscapeLeft LandscapeRight Portrait PortraitUpsideDown";
constexpr const char* kPhoneOrientations = "LandscapeLeft LandscapeRight Portrait";

SDL_Window* g_window = nullptr;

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

}  // namespace

void set_orientations() noexcept {
    SDL_SetHint(SDL_HINT_ORIENTATIONS, SDL_IsTablet() ? kTabletOrientations : kPhoneOrientations);
    // The home indicator dims and a swipe from an edge goes to the game first; a second swipe goes to the system.
    SDL_SetHint(SDL_HINT_IOS_HIDE_HOME_INDICATOR, "2");
}

void window_made(void* sdl_window) noexcept {
    g_window = static_cast<SDL_Window*>(sdl_window);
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
