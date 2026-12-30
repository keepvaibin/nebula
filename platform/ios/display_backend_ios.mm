// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// svc.display on an iPhone or iPad (galaxy/render/display_outputs.h): an external display's picture, a view with a
// CAMetalLayer on the scene of role windowExternalDisplayNonInteractive. No windows of its own and no touches there.
// Until a mod opens the screen no window is attached to that scene, so the system goes on mirroring. iOS 16 to 26
// connect the scene by the Info.plist's manifest; from iOS 27 it connects once an accessory is registered on the game's
// view controller, which is done at a mod's open and undone at its close. UIKit is the main thread's: a call from
// another thread queues its work there and returns.
#include "galaxy/render/display_apple_shape.h"
#include "galaxy/render/display_outputs.h"
#include "luma_display.h"

#import <QuartzCore/CAMetalLayer.h>
#import <UIKit/UIKit.h>

#include <array>
#include <cstring>
#include <mutex>
#include <vector>

namespace shape = ::galaxy::display::apple;
using galaxy::display::outputs;

@interface NebulaOutputView : UIView {
@public
    std::uint32_t _output;
    std::uint64_t _serial;
}
@end

namespace {

struct Record {
    bool open = false;
    bool lost = false;  // the app is in the background, or the display went
    std::uint64_t serial = 0u;
    std::uint64_t screen = 0u;
    UIWindow* window = nil;
    NebulaOutputView* view = nil;
};

// The main thread's.
std::array<Record, galaxy::display::kOutputs> g_records{};
UIWindowScene* g_scene = nil;  // the external display's, while one is connected
id g_registration = nil;       // iOS 27's accessory registration

std::mutex g_screens_mutex;
std::vector<NebulaOutputScreen> g_screens;  // as last read, for a question from another thread

// The device's screen is 1; another keeps its number while it stays connected.
[[nodiscard]] std::uint64_t id_of(UIScreen* screen) {
    if (screen == UIScreen.mainScreen) {
        return 1u;
    }
    const void* const address = (__bridge const void*)screen;
    return shape::screen_id(reinterpret_cast<const std::uint8_t*>(&address), sizeof(address));
}

[[nodiscard]] NebulaOutputScreen facts_of(UIScreen* screen) {
    NebulaOutputScreen out{};
    const bool own = screen == UIScreen.mainScreen;
    out.id = id_of(screen);
    out.dpi_scale = static_cast<float>(screen.nativeScale);
    const CGSize points = screen.bounds.size;
    out.width = static_cast<std::uint32_t>(std::lround(points.width * screen.nativeScale));
    out.height = static_cast<std::uint32_t>(std::lround(points.height * screen.nativeScale));
    out.hz = static_cast<float>(screen.maximumFramesPerSecond);
    out.orientation = shape::orientation(out.width, out.height, 0.0);
    const UIEdgeInsets safe = screen.overscanCompensationInsets;
    out.safe[0] = static_cast<float>(safe.left * screen.nativeScale);
    out.safe[1] = static_cast<float>(safe.top * screen.nativeScale);
    out.safe[2] = static_cast<float>(safe.right * screen.nativeScale);
    out.safe[3] = static_cast<float>(safe.bottom * screen.nativeScale);
    out.primary = own ? 1u : 0u;
    out.touch = own ? 1u : 0u;
    std::strncpy(out.name, own ? "This screen" : "External display", sizeof(out.name) - 1u);
    return out;
}

// Every screen read again, the device's first. Main thread.
void read_screens() {
    std::vector<NebulaOutputScreen> now;
    now.push_back(facts_of(UIScreen.mainScreen));
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
    // Also the screens no scene is connected for (a mirrored one before a mod opens it, from iOS 27).
    for (UIScreen* screen in UIScreen.screens) {
        if (screen != UIScreen.mainScreen) {
            now.push_back(facts_of(screen));
        }
    }
#pragma clang diagnostic pop
    {
        const std::lock_guard<std::mutex> lock(g_screens_mutex);
        g_screens = now;
    }
    outputs().screens_changed(std::move(now));
}

void say_ready(std::uint32_t output) {
    Record& record = g_records[output];
    CAMetalLayer* const layer = (CAMetalLayer*)record.view.layer;
    const CGSize points = record.view.bounds.size;
    const shape::Size size = shape::pixels_of({points.width, points.height}, record.view.contentScaleFactor);
    layer.contentsScale = record.view.contentScaleFactor;
    outputs().surface_ready(output, record.serial, {(__bridge void*)layer, size.width, size.height},
                            facts_of(record.window.windowScene.screen));
}

// The output's window on the external scene, once there is one. Main thread.
void show(std::uint32_t output) {
    Record& record = g_records[output];
    if (!record.open || record.window != nil || g_scene == nil || id_of(g_scene.screen) != record.screen) {
        return;
    }
    UIScreen* const screen = g_scene.screen;
    UIWindow* const window = [[UIWindow alloc] initWithWindowScene:g_scene];
    UIViewController* const controller = [[UIViewController alloc] init];
    NebulaOutputView* const view = [[NebulaOutputView alloc] initWithFrame:window.bounds];
    view->_output = output;
    view->_serial = record.serial;
    view.contentScaleFactor = screen.nativeScale;
    view.autoresizingMask = UIViewAutoresizingFlexibleWidth | UIViewAutoresizingFlexibleHeight;
    controller.view = view;
    window.rootViewController = controller;
    window.hidden = NO;  // never key: the game's window keeps the keys and the controllers
    record.window = window;
    record.view = view;
    record.lost = false;
    [view layoutIfNeeded];
    say_ready(output);
}

void hide(Record& record) {
    record.window.hidden = YES;
    record.window.rootViewController = nil;
    record.window.windowScene = nil;  // nothing of the app's is on the display: it mirrors again
    record.window = nil;
    record.view = nil;
}

[[nodiscard]] UIViewController* game_controller() {
    for (UIScene* scene in UIApplication.sharedApplication.connectedScenes) {
        if ([scene isKindOfClass:UIWindowScene.class] &&
            [scene.session.role isEqualToString:UIWindowSceneSessionRoleApplication]) {
            for (UIWindow* window in ((UIWindowScene*)scene).windows) {
                if (!window.hidden && window.rootViewController != nil) {
                    return window.rootViewController;
                }
            }
        }
    }
    return nil;
}

// From iOS 27 the system connects the external scene only to an app that asks for it.
void ask_for_scene(bool wanted);

// The app went out of sight or came back: the surfaces with it.
void app_in_background(bool background) {
    for (std::uint32_t i = 0u; i < galaxy::display::kOutputs; ++i) {
        Record& record = g_records[i];
        if (!record.open || record.window == nil || record.lost == background) {
            continue;
        }
        record.lost = background;
        if (background) {
            outputs().surface_lost(i, record.serial, 200u);  // the render thread's last picture for it first
        } else {
            say_ready(i);
        }
    }
}

void watch_once() {
    static std::once_flag once;
    std::call_once(once, [] {
        dispatch_async(dispatch_get_main_queue(), ^{
            NSNotificationCenter* const center = NSNotificationCenter.defaultCenter;
            // The older notices: a screen that mirrors has no scene yet to tell of it.
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
            for (NSNotificationName name in @[ UIScreenDidConnectNotification, UIScreenDidDisconnectNotification,
                                               UIScreenModeDidChangeNotification ]) {
                [center addObserverForName:name object:nil queue:NSOperationQueue.mainQueue usingBlock:^(NSNotification*) {
                    read_screens();
                }];
            }
#pragma clang diagnostic pop
            [center addObserverForName:UIApplicationDidEnterBackgroundNotification
                                object:nil
                                 queue:NSOperationQueue.mainQueue
                            usingBlock:^(NSNotification*) {
                                app_in_background(true);
                            }];
            [center addObserverForName:UIApplicationWillEnterForegroundNotification
                                object:nil
                                 queue:NSOperationQueue.mainQueue
                            usingBlock:^(NSNotification*) {
                                app_in_background(false);
                            }];
            read_screens();
        });
    });
}

}  // namespace

@implementation NebulaOutputView
+ (Class)layerClass {
    return CAMetalLayer.class;
}
- (void)layoutSubviews {
    [super layoutSubviews];
    const CGSize points = self.bounds.size;
    const shape::Size size = shape::pixels_of({points.width, points.height}, self.contentScaleFactor);
    outputs().resized(_output, _serial, size.width, size.height);
}
@end

// The Info.plist's scene delegate for the external display's role.
@interface NebulaExternalSceneDelegate : UIResponder <UIWindowSceneDelegate>
@end

@implementation NebulaExternalSceneDelegate
- (void)scene:(UIScene*)scene
    willConnectToSession:(UISceneSession*)session
                 options:(UISceneConnectionOptions*)connectionOptions {
    if (![scene isKindOfClass:UIWindowScene.class]) {
        return;
    }
    g_scene = (UIWindowScene*)scene;
    for (std::uint32_t i = 0u; i < galaxy::display::kOutputs; ++i) {
        show(i);
    }
}
- (void)sceneDidDisconnect:(UIScene*)scene {
    if (scene != g_scene) {
        return;
    }
    g_scene = nil;
    for (std::uint32_t i = 0u; i < galaxy::display::kOutputs; ++i) {
        Record& record = g_records[i];
        if (record.open && record.window != nil) {
            outputs().surface_lost(i, record.serial, 200u);
            hide(record);
        }
    }
}
@end

namespace {

void ask_for_scene(bool wanted) {
#if defined(__IPHONE_27_0)
    if (@available(iOS 27.0, *)) {
        UIViewController* const controller = game_controller();
        if (wanted && g_registration == nil && controller != nil) {
            UISceneConfiguration* const configuration = [UISceneConfiguration
                configurationWithName:@"Nebula External Display"
                          sessionRole:UIWindowSceneSessionRoleExternalDisplayNonInteractive];
            configuration.delegateClass = NebulaExternalSceneDelegate.class;
            g_registration = [controller
                registerSceneAccessory:[UISceneAccessory externalNonInteractiveSceneAccessoryWithConfiguration:configuration]];
        } else if (!wanted && g_registration != nil) {
            [controller unregisterSceneAccessory:(UISceneAccessoryRegistration*)g_registration];
            g_registration = nil;
        }
    }
#else
    static_cast<void>(wanted);
#endif
}

class IosBackend final : public galaxy::display::Backend {
public:
    std::vector<NebulaOutputScreen> screens(bool watch) override {
        if (watch) {
            watch_once();
        }
        if (NSThread.isMainThread) {
            read_screens();
        }
        // Empty from another thread before the main thread's first look: each screen then arrives as connected.
        const std::lock_guard<std::mutex> lock(g_screens_mutex);
        return g_screens;
    }
    [[nodiscard]] bool has_windows() const noexcept override { return false; }
    void open(std::uint32_t output, std::uint64_t serial, const NebulaOutputDesc&, const NebulaOutputScreen& screen) override {
        const std::uint64_t id = screen.id;
        dispatch_async(dispatch_get_main_queue(), ^{
            Record& record = g_records[output];
            record = Record{true, false, serial, id, nil, nil};
            ask_for_scene(true);
            show(output);
            // No scene for it (the system connects none): the open ends.
            dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 5 * NSEC_PER_SEC), dispatch_get_main_queue(), ^{
                const Record& now = g_records[output];
                if (now.open && now.serial == serial && now.window == nil && g_scene == nil) {
                    outputs().failed(output, serial);
                }
            });
        });
    }
    void change(std::uint32_t, std::uint64_t, const NebulaOutputDesc&) override {}  // windows alone change
    void destroy(std::uint32_t output, std::uint64_t serial) override {
        dispatch_async(dispatch_get_main_queue(), ^{
            Record& record = g_records[output];
            if (!record.open || record.serial != serial) {
                return;
            }
            if (record.window != nil) {
                hide(record);
            }
            record = Record{};
            for (const Record& other : g_records) {
                if (other.open) {
                    return;
                }
            }
            ask_for_scene(false);
        });
    }
};

}  // namespace

namespace galaxy::display {

Backend* system_backend() {
    static IosBackend backend;
    return &backend;
}

}  // namespace galaxy::display
