// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// svc.display's windows on macOS (galaxy/render/display_outputs.h): the screens, a window or a borderless picture over a
// second screen, and their pointers. Every window belongs to the main thread; a call from another thread queues its work
// there and returns. Keys are not taken here: the host's pump gives the game every window's keys, and leaves the pointer
// of these windows to them. Nothing here runs before a mod's first display call.
#include "galaxy/launch_args.h"
#include "galaxy/render/display_apple_shape.h"
#include "galaxy/render/display_outputs.h"
#include "luma_display.h"

#import <AppKit/AppKit.h>
#import <QuartzCore/CAMetalLayer.h>

#include <algorithm>
#include <array>
#include <cstring>
#include <mutex>
#include <vector>

namespace shape = ::galaxy::display::apple;
using galaxy::display::outputs;

namespace {

[[nodiscard]] bool never_shown() noexcept { return galaxy::launch_args().started_hidden; }

[[nodiscard]] CGDirectDisplayID display_of(NSScreen* screen) {
    return static_cast<CGDirectDisplayID>([screen.deviceDescription[@"NSScreenNumber"] unsignedIntValue]);
}

[[nodiscard]] std::uint64_t id_of(CGDirectDisplayID display) {
    if (const CFUUIDRef uuid = CGDisplayCreateUUIDFromDisplayID(display)) {
        const CFUUIDBytes bytes = CFUUIDGetUUIDBytes(uuid);
        CFRelease(uuid);
        return shape::screen_id(reinterpret_cast<const std::uint8_t*>(&bytes), sizeof(bytes));
    }
    return shape::screen_id(reinterpret_cast<const std::uint8_t*>(&display), sizeof(display));
}

void name_screen(NebulaOutputScreen& out, const char* name) {
    std::memset(out.name, 0, sizeof(out.name));
    std::strncpy(out.name, name != nullptr ? name : "Display", sizeof(out.name) - 1u);
}

// The game's own window: the one whose view is the host's (host_window_apple.mm).
[[nodiscard]] NSWindow* game_window() {
    const Class view = NSClassFromString(@"NebulaView");
    for (NSWindow* window in NSApp.windows) {
        if (view != nil && [window.contentView isKindOfClass:view]) {
            return window;
        }
    }
    return nil;
}

// A screen as AppKit knows it. Main thread.
[[nodiscard]] NebulaOutputScreen facts_of(NSScreen* screen, NSScreen* games) {
    NebulaOutputScreen out{};
    const CGDirectDisplayID display = display_of(screen);
    const NSSize pixels = [screen convertRectToBacking:screen.frame].size;
    out.id = id_of(display);
    out.width = static_cast<std::uint32_t>(std::lround(pixels.width));
    out.height = static_cast<std::uint32_t>(std::lround(pixels.height));
    out.hz = static_cast<float>(screen.maximumFramesPerSecond);
    out.dpi_scale = static_cast<float>(screen.backingScaleFactor);
    out.orientation = shape::orientation(out.width, out.height, CGDisplayRotation(display));
    if (@available(macOS 12.0, *)) {
        const NSEdgeInsets safe = screen.safeAreaInsets;
        out.safe[0] = static_cast<float>(safe.left) * out.dpi_scale;
        out.safe[1] = static_cast<float>(safe.top) * out.dpi_scale;
        out.safe[2] = static_cast<float>(safe.right) * out.dpi_scale;
        out.safe[3] = static_cast<float>(safe.bottom) * out.dpi_scale;
    }
    out.primary = screen == games ? 1u : 0u;
    name_screen(out, screen.localizedName.UTF8String);
    return out;
}

[[nodiscard]] std::vector<NebulaOutputScreen> read_screens() {
    std::vector<NebulaOutputScreen> out;
    @autoreleasepool {
        NSScreen* games = game_window().screen;
        if (games == nil) {
            games = NSScreen.screens.firstObject;
        }
        for (NSScreen* screen in NSScreen.screens) {
            const NebulaOutputScreen facts = facts_of(screen, games);
            out.insert(facts.primary != 0u ? out.begin() : out.end(), facts);
        }
    }
    return out;
}

// The screens as Core Graphics answers any thread, for a first question from the game's: names and safe areas follow from
// the main thread (screens_changed).
[[nodiscard]] std::vector<NebulaOutputScreen> graphics_screens() {
    std::array<CGDirectDisplayID, 16> displays{};
    std::uint32_t count = 0u;
    std::vector<NebulaOutputScreen> out;
    if (CGGetActiveDisplayList(static_cast<std::uint32_t>(displays.size()), displays.data(), &count) != kCGErrorSuccess) {
        return out;
    }
    for (std::uint32_t i = 0u; i < count; ++i) {
        NebulaOutputScreen facts{};
        const CGRect bounds = CGDisplayBounds(displays[i]);
        double scale = 1.0;
        if (const CGDisplayModeRef mode = CGDisplayCopyDisplayMode(displays[i])) {
            if (CGDisplayModeGetWidth(mode) != 0u) {
                scale = static_cast<double>(CGDisplayModeGetPixelWidth(mode)) / static_cast<double>(CGDisplayModeGetWidth(mode));
            }
            facts.hz = static_cast<float>(CGDisplayModeGetRefreshRate(mode));
            CGDisplayModeRelease(mode);
        }
        facts.id = id_of(displays[i]);
        facts.width = static_cast<std::uint32_t>(std::lround(bounds.size.width * scale));
        facts.height = static_cast<std::uint32_t>(std::lround(bounds.size.height * scale));
        facts.dpi_scale = static_cast<float>(scale);
        facts.orientation = shape::orientation(facts.width, facts.height, CGDisplayRotation(displays[i]));
        facts.primary = CGDisplayIsMain(displays[i]) ? 1u : 0u;
        name_screen(facts, "Display");
        out.insert(facts.primary != 0u ? out.begin() : out.end(), facts);
    }
    return out;
}

[[nodiscard]] NSScreen* screen_named(std::uint64_t id) {
    for (NSScreen* screen in NSScreen.screens) {
        if (id_of(display_of(screen)) == id) {
            return screen;
        }
    }
    return nil;
}

}  // namespace

// ---- the view ----

@interface NebulaOutputView : NSView {
@public
    std::uint32_t _output;
    std::uint64_t _serial;
    BOOL _eraser;
}
@end

@implementation NebulaOutputView
- (instancetype)initWithFrame:(NSRect)frame {
    self = [super initWithFrame:frame];
    if (self != nil) {
        self.wantsLayer = YES;
        self.layerContentsRedrawPolicy = NSViewLayerContentsRedrawNever;
        [self addTrackingArea:[[NSTrackingArea alloc]
                                  initWithRect:NSZeroRect
                                       options:NSTrackingMouseEnteredAndExited | NSTrackingMouseMoved | NSTrackingActiveAlways |
                                               NSTrackingInVisibleRect | NSTrackingEnabledDuringMouseDrag
                                         owner:self
                                      userInfo:nil]];
    }
    return self;
}
- (CALayer*)makeBackingLayer {
    CAMetalLayer* const layer = [CAMetalLayer layer];
    layer.opaque = YES;
    layer.backgroundColor = CGColorGetConstantColor(kCGColorBlack);
    return layer;
}
- (BOOL)wantsUpdateLayer {
    return YES;
}
- (BOOL)acceptsFirstResponder {
    return YES;
}
- (BOOL)acceptsFirstMouse:(NSEvent*)event {
    return YES;
}
// The keys are the game's (the host's pump takes them): none is passed on to beep.
- (void)keyDown:(NSEvent*)event {
}
- (void)keyUp:(NSEvent*)event {
}

- (NebulaOutputEvent)pointerAt:(NSEvent*)event kind:(std::uint32_t)kind {
    const NSPoint at = [self convertPoint:event.locationInWindow fromView:nil];
    const NSSize size = self.bounds.size;
    const shape::Place place = shape::pointer_place(at.x, self.isFlipped ? at.y : size.height - at.y, {size.width, size.height});
    NebulaOutputEvent out{};
    out.kind = kind;
    out.x = place.x;
    out.y = place.y;
    out.flags = place.inside ? std::uint32_t{NEBULA_OUTPUT_POINTER_INSIDE} : 0u;
    return out;
}

// A press, a release or a move; a tablet's pen says so in the event's subtype.
- (void)pointer:(NSEvent*)event down:(BOOL)down up:(BOOL)up {
    const bool pen = event.subtype == NSEventSubtypeTabletPoint;
    if (pen) {
        const bool tip = event.buttonNumber == 0;
        const std::uint32_t kind = down && tip ? LUMA_DISPLAY_EVENT_PEN_DOWN
                                   : up && tip ? LUMA_DISPLAY_EVENT_PEN_UP
                                   : (event.buttonMask & NSEventButtonMaskPenTip) != 0u ? LUMA_DISPLAY_EVENT_PEN_MOVE
                                                                                         : NEBULA_OUTPUT_EVENT_PEN_HOVER;
        NebulaOutputEvent out = [self pointerAt:event kind:kind];
        out.pressure = event.pressure;
        out.buttons = shape::pen_buttons(static_cast<std::uint32_t>(event.buttonMask));
        out.flags |= kind != NEBULA_OUTPUT_EVENT_PEN_HOVER && kind != LUMA_DISPLAY_EVENT_PEN_UP
                         ? std::uint32_t{NEBULA_OUTPUT_POINTER_DOWN}
                         : 0u;
        out.flags |= _eraser ? std::uint32_t{NEBULA_OUTPUT_POINTER_ERASER} : 0u;
        outputs().pointer(_output, _serial, out);
        return;
    }
    const std::uint32_t kind = down ? LUMA_DISPLAY_EVENT_MOUSE_DOWN
                               : up ? LUMA_DISPLAY_EVENT_MOUSE_UP
                                    : NEBULA_OUTPUT_EVENT_MOUSE_MOVE;
    NebulaOutputEvent out = [self pointerAt:event kind:kind];
    if (down || up) {
        out.value = shape::mouse_button(static_cast<long>(event.buttonNumber));
        if (out.value == 0u) {
            return;
        }
    }
    outputs().pointer(_output, _serial, out);
}

- (void)mouseDown:(NSEvent*)event {
    [self pointer:event down:YES up:NO];
}
- (void)mouseUp:(NSEvent*)event {
    [self pointer:event down:NO up:YES];
}
- (void)rightMouseDown:(NSEvent*)event {
    [self pointer:event down:YES up:NO];
}
- (void)rightMouseUp:(NSEvent*)event {
    [self pointer:event down:NO up:YES];
}
- (void)otherMouseDown:(NSEvent*)event {
    [self pointer:event down:YES up:NO];
}
- (void)otherMouseUp:(NSEvent*)event {
    [self pointer:event down:NO up:YES];
}
- (void)mouseMoved:(NSEvent*)event {
    [self pointer:event down:NO up:NO];
}
- (void)mouseDragged:(NSEvent*)event {
    [self pointer:event down:NO up:NO];
}
- (void)rightMouseDragged:(NSEvent*)event {
    [self pointer:event down:NO up:NO];
}
- (void)otherMouseDragged:(NSEvent*)event {
    [self pointer:event down:NO up:NO];
}
- (void)mouseExited:(NSEvent*)event {
    NebulaOutputEvent out{};
    out.kind = NEBULA_OUTPUT_EVENT_MOUSE_MOVE;
    outputs().pointer(_output, _serial, out);
}
- (void)tabletPoint:(NSEvent*)event {
    // A pen held still changes its pressure without a mouse event.
    const bool down = (event.buttonMask & NSEventButtonMaskPenTip) != 0u;
    NebulaOutputEvent out = [self pointerAt:event kind:down ? LUMA_DISPLAY_EVENT_PEN_MOVE : NEBULA_OUTPUT_EVENT_PEN_HOVER];
    out.pressure = event.pressure;
    out.buttons = shape::pen_buttons(static_cast<std::uint32_t>(event.buttonMask));
    out.flags |= (down ? std::uint32_t{NEBULA_OUTPUT_POINTER_DOWN} : 0u) |
                 (_eraser ? std::uint32_t{NEBULA_OUTPUT_POINTER_ERASER} : 0u);
    outputs().pointer(_output, _serial, out);
}
- (void)tabletProximity:(NSEvent*)event {
    _eraser = event.enteringProximity && event.pointingDeviceType == NSPointingDeviceTypeEraser;
    if (!event.enteringProximity) {
        NebulaOutputEvent out{};
        out.kind = NEBULA_OUTPUT_EVENT_PEN_HOVER;  // out of reach
        outputs().pointer(_output, _serial, out);
    }
}
- (void)scrollWheel:(NSEvent*)event {
    NebulaOutputEvent out = [self pointerAt:event kind:LUMA_DISPLAY_EVENT_MOUSE_WHEEL];
    const shape::Wheel wheel =
        shape::wheel_notches(event.scrollingDeltaX, event.scrollingDeltaY, event.hasPreciseScrollingDeltas);
    out.wheel_x = wheel.x;
    out.wheel_y = wheel.y;
    outputs().pointer(_output, _serial, out);
}
@end

// ---- the window ----

@interface NebulaOutputWindow : NSWindow <NSWindowDelegate> {
@public
    std::uint32_t _output;
    std::uint64_t _serial;
    std::uint64_t _screenId;
    BOOL _secondary;
    BOOL _lost;  // its screen is gone
}
@end

@implementation NebulaOutputWindow
// Also where borderless: clicked, it takes the focus, and the keys still go to the game.
- (BOOL)canBecomeKeyWindow {
    return YES;
}
- (BOOL)canBecomeMainWindow {
    return NO;
}
- (CAMetalLayer*)metalLayer {
    return (CAMetalLayer*)self.contentView.layer;
}
- (shape::Size)picturePixels {
    const NSSize points = self.contentView.bounds.size;
    return shape::pixels_of({points.width, points.height}, never_shown() ? 1.0 : self.backingScaleFactor);
}
- (NebulaOutputScreen)screenFacts {
    NSScreen* games = game_window().screen;
    NSScreen* const on = self.screen ?: screen_named(_screenId) ?: NSScreen.screens.firstObject;
    return facts_of(on, games ?: NSScreen.screens.firstObject);
}
- (void)tellSize {
    const shape::Size size = [self picturePixels];
    [self metalLayer].contentsScale = never_shown() ? 1.0 : self.backingScaleFactor;
    outputs().resized(_output, _serial, size.width, size.height);
}
- (void)tellHidden {
    if (!never_shown()) {
        outputs().hidden(_output, _serial,
                         self.miniaturized || (self.occlusionState & NSWindowOcclusionStateVisible) == 0u);
    }
}
// The game's window keeps its keys while the focus moves between it and these (host_window_apple.mm asks which window has
// it): its delegate hears of the move.
- (void)tellGameWindow:(BOOL)has {
    NSWindow* const game = game_window();
    id<NSWindowDelegate> const delegate = game.delegate;
    const SEL said = has ? @selector(windowDidBecomeKey:) : @selector(windowDidResignKey:);
    if (game != nil && [delegate respondsToSelector:said]) {
        NSNotification* const note = [NSNotification
            notificationWithName:has ? NSWindowDidBecomeKeyNotification : NSWindowDidResignKeyNotification
                          object:game];
        if (has) {
            [delegate windowDidBecomeKey:note];
        } else {
            [delegate windowDidResignKey:note];
        }
    }
}
- (BOOL)windowShouldClose:(NSWindow*)sender {
    [self orderOut:nil];
    outputs().closed_by_player(_output, _serial);
    return NO;  // destroyed once the renderer let its surface go
}
- (void)windowDidResize:(NSNotification*)notification {
    [self tellSize];
}
- (void)windowDidChangeBackingProperties:(NSNotification*)notification {
    [self tellSize];
    outputs().moved(_output, _serial, [self screenFacts]);
}
- (void)windowDidChangeScreen:(NSNotification*)notification {
    if (self.screen != nil) {
        outputs().moved(_output, _serial, [self screenFacts]);
    }
}
- (void)windowDidMiniaturize:(NSNotification*)notification {
    [self tellHidden];
}
- (void)windowDidDeminiaturize:(NSNotification*)notification {
    [self tellHidden];
}
- (void)windowDidChangeOcclusionState:(NSNotification*)notification {
    [self tellHidden];
}
- (void)windowDidBecomeKey:(NSNotification*)notification {
    outputs().focus(_output, _serial, true);
    [self tellGameWindow:YES];
}
- (void)windowDidResignKey:(NSNotification*)notification {
    outputs().focus(_output, _serial, false);
    [self tellGameWindow:NO];
}
@end

namespace {

// ---- the windows, the main thread's ----

std::array<NebulaOutputWindow*, galaxy::display::kOutputs> g_windows{};

[[nodiscard]] NSWindowStyleMask style_of(const NebulaOutputDesc& desc) {
    const NSWindowStyleMask resizable = (desc.flags & NEBULA_OUTPUT_RESIZABLE) != 0u ? NSWindowStyleMaskResizable : 0u;
    return (desc.flags & NEBULA_OUTPUT_BORDERLESS) != 0u
               ? NSWindowStyleMaskBorderless | resizable
               : NSWindowStyleMaskTitled | NSWindowStyleMaskClosable | NSWindowStyleMaskMiniaturizable | resizable;
}

[[nodiscard]] NSString* title_of(const NebulaOutputDesc& desc) {
    NSString* const title = [[NSString alloc] initWithBytes:desc.title
                                                     length:strnlen(desc.title, sizeof(desc.title))
                                                   encoding:NSUTF8StringEncoding];
    return title.length != 0u ? title : @"Nebula";
}

// A window's content in points for the desc's picture on `screen`.
[[nodiscard]] NSSize content_of(const NebulaOutputDesc& desc, NSScreen* screen, NSWindowStyleMask style) {
    const NSRect room = [NSWindow contentRectForFrameRect:screen.visibleFrame styleMask:style];
    const shape::Points points = shape::window_points({desc.width, desc.height}, never_shown() ? 1.0 : screen.backingScaleFactor,
                                                      {room.size.width, room.size.height});
    return NSMakeSize(points.width, points.height);
}

void limit_size(NSWindow* window, double scale) {
    window.contentMinSize = NSMakeSize(std::ceil(LUMA_DISPLAY_SIDE_LEAST / scale), std::ceil(LUMA_DISPLAY_SIDE_LEAST / scale));
    window.contentMaxSize = NSMakeSize(LUMA_DISPLAY_SIDE_MOST / scale, LUMA_DISPLAY_SIDE_MOST / scale);
}

void say_ready(NebulaOutputWindow* window) {
    const shape::Size size = [window picturePixels];
    const NebulaOutputScreen screen = [window screenFacts];
    outputs().surface_ready(window->_output, window->_serial,
                            {(__bridge void*)[window metalLayer], size.width, size.height}, screen);
}

void make_window(std::uint32_t output, std::uint64_t serial, const NebulaOutputDesc& desc, std::uint64_t screen_id) {
    @autoreleasepool {
        NSScreen* const screen = screen_named(screen_id);
        if (screen == nil) {
            outputs().failed(output, serial);
            return;
        }
        const bool secondary = desc.kind == NEBULA_OUTPUT_SECONDARY;
        const NSWindowStyleMask style = secondary ? NSWindowStyleMaskBorderless : style_of(desc);
        const NSSize content = secondary ? screen.frame.size : content_of(desc, screen, style);
        const NSRect visible = screen.visibleFrame;
        const NSRect rect = secondary ? screen.frame
                                      : NSMakeRect(std::round(NSMidX(visible) - content.width / 2.0),
                                                   std::round(NSMidY(visible) - content.height / 2.0), content.width,
                                                   content.height);
        NebulaOutputWindow* const window = [[NebulaOutputWindow alloc] initWithContentRect:rect
                                                                                 styleMask:style
                                                                                   backing:NSBackingStoreBuffered
                                                                                     defer:NO];
        NebulaOutputView* const view = [[NebulaOutputView alloc] initWithFrame:NSMakeRect(0.0, 0.0, rect.size.width, rect.size.height)];
        if (window == nil || view == nil) {
            outputs().failed(output, serial);
            return;
        }
        window->_output = view->_output = output;
        window->_serial = view->_serial = serial;
        window->_screenId = screen_id;
        window->_secondary = secondary;
        window.releasedWhenClosed = NO;
        window.title = title_of(desc);
        window.contentView = view;
        window.acceptsMouseMovedEvents = YES;
        if (secondary) {
            // Over that screen's menu bar, in every Space, and no full-screen Space of its own: the game's screen keeps
            // its menu bar and Spaces as they are.
            window.level = NSMainMenuWindowLevel + 1;
            window.collectionBehavior = NSWindowCollectionBehaviorCanJoinAllSpaces | NSWindowCollectionBehaviorStationary |
                                        NSWindowCollectionBehaviorIgnoresCycle | NSWindowCollectionBehaviorFullScreenNone;
            window.hasShadow = NO;
            [window setFrame:screen.frame display:NO];
        } else {
            window.collectionBehavior = NSWindowCollectionBehaviorFullScreenNone;
            window.level = (desc.flags & NEBULA_OUTPUT_ON_TOP) != 0u ? NSFloatingWindowLevel : NSNormalWindowLevel;
            limit_size(window, never_shown() ? 1.0 : screen.backingScaleFactor);
        }
        [window metalLayer].contentsScale = never_shown() ? 1.0 : screen.backingScaleFactor;
        window.delegate = window;
        g_windows[output] = window;
        if (!never_shown()) {
            [window orderFront:nil];  // without the focus
        }
        say_ready(window);
    }
}

void change_window(std::uint32_t output, std::uint64_t serial, const NebulaOutputDesc& desc) {
    NebulaOutputWindow* const window = g_windows[output];
    if (window == nil || window->_serial != serial || window->_secondary) {
        return;
    }
    @autoreleasepool {
        window.styleMask = style_of(desc);
        window.title = title_of(desc);
        window.level = (desc.flags & NEBULA_OUTPUT_ON_TOP) != 0u ? NSFloatingWindowLevel : NSNormalWindowLevel;
        NSScreen* const screen = window.screen ?: screen_named(window->_screenId) ?: NSScreen.screens.firstObject;
        if (desc.width != 0u && desc.height != 0u) {
            [window setContentSize:content_of(desc, screen, window.styleMask)];
        }
        [window tellSize];
    }
}

void destroy_window(std::uint32_t output, std::uint64_t serial) {
    NebulaOutputWindow* const window = g_windows[output];
    if (window == nil || window->_serial != serial) {
        return;
    }
    @autoreleasepool {
        window.delegate = nil;
        [window orderOut:nil];
        [window close];
        g_windows[output] = nil;
    }
}

// A screen came, went or changed: a second screen's picture follows it.
void screens_moved() {
    @autoreleasepool {
        outputs().screens_changed(read_screens());
        for (NebulaOutputWindow* window : g_windows) {
            if (window == nil) {
                continue;
            }
            if (!window->_secondary) {
                if (window.screen != nil) {
                    outputs().moved(window->_output, window->_serial, [window screenFacts]);
                }
                continue;
            }
            NSScreen* const screen = screen_named(window->_screenId);
            if (screen == nil) {
                if (!window->_lost) {
                    window->_lost = YES;
                    [window orderOut:nil];
                    outputs().surface_lost(window->_output, window->_serial, 0u);
                }
                continue;
            }
            [window setFrame:screen.frame display:NO];
            if (window->_lost) {
                window->_lost = NO;
                if (!never_shown()) {
                    [window orderFront:nil];
                }
                say_ready(window);
            } else {
                [window tellSize];
                outputs().moved(window->_output, window->_serial, facts_of(screen, game_window().screen));
            }
        }
    }
}

class MacBackend final : public galaxy::display::Backend {
public:
    std::vector<NebulaOutputScreen> screens(bool watch) override {
        if (watch) {
            static std::once_flag once;
            std::call_once(once, [] {
                dispatch_async(dispatch_get_main_queue(), ^{
                    NSNotificationCenter* const center = NSNotificationCenter.defaultCenter;
                    for (NSNotificationName name in @[ NSApplicationDidChangeScreenParametersNotification,
                                                       NSWindowDidChangeScreenNotification ]) {
                        [center addObserverForName:name object:nil queue:nil usingBlock:^(NSNotification* note) {
                            // A window of the displays' own tells of itself (windowDidChangeScreen).
                            if (![note.object isKindOfClass:NebulaOutputWindow.class]) {
                                screens_moved();
                            }
                        }];
                    }
                    screens_moved();  // the names, and what changed meanwhile
                });
            });
        }
        return NSThread.isMainThread ? read_screens() : graphics_screens();
    }
    [[nodiscard]] bool has_windows() const noexcept override { return true; }
    void open(std::uint32_t output, std::uint64_t serial, const NebulaOutputDesc& desc,
              const NebulaOutputScreen& screen) override {
        const NebulaOutputDesc wanted = desc;
        const std::uint64_t id = screen.id;
        dispatch_async(dispatch_get_main_queue(), ^{
            make_window(output, serial, wanted, id);
        });
    }
    void change(std::uint32_t output, std::uint64_t serial, const NebulaOutputDesc& desc) override {
        const NebulaOutputDesc wanted = desc;
        dispatch_async(dispatch_get_main_queue(), ^{
            change_window(output, serial, wanted);
        });
    }
    void destroy(std::uint32_t output, std::uint64_t serial) override {
        dispatch_async(dispatch_get_main_queue(), ^{
            destroy_window(output, serial);
        });
    }
};

}  // namespace

namespace galaxy::display {

Backend* system_backend() {
    static MacBackend backend;
    return &backend;
}

}  // namespace galaxy::display
