// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The on-screen controls on an iPhone or iPad (ios_touch.h), as Android's TouchControlsView lays them out, takes the
// fingers and arranges them; places are in points here (Android's dp), the window's pixels at the host.
#include "ios_touch.h"

#import <GameController/GameController.h>
#import <QuartzCore/QuartzCore.h>
#import <UIKit/UIKit.h>

#include <SDL3/SDL.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

namespace {

// As platform/sdl/sdl_host.h's TouchButton (and TouchControlsView's).
enum : std::uint32_t {
    kA = 1u, kB = 1u << 1, kZ = 1u << 2, kC = 1u << 3, kShake = 1u << 4, kMinus = 1u << 5, kPlus = 1u << 6,
    kHome = 1u << 7, kOne = 1u << 8, kTwo = 1u << 9, kUp = 1u << 10, kDown = 1u << 11, kLeft = 1u << 12, kRight = 1u << 13,
};

constexpr int kButtons = 10;
constexpr int kHomeButton = 6;
constexpr int kTwoButton = 9;
constexpr int kItemStick = 10;  // places in a saved layout: the buttons', then these
constexpr int kItemDpad = 11;
constexpr int kItems = 12;
constexpr int kTargetNone = -100;
constexpr int kTargetStick = -1;
constexpr int kTargetPointer = -2;
constexpr int kTargetDpad = -3;
constexpr float kStickDeadZone = 0.06f;
constexpr float kSizeMin = 0.4f;
constexpr float kSizeMax = 2.0f;
constexpr double kZQuickSlideS = 0.180;
constexpr float kZQuickSlideStick = 0.3f;

struct Button {
    std::uint32_t bit;
    const char* label;
    bool spin;
    bool home;
    CGFloat x = 0, y = 0, radius = 0;
};

// One shape of screen's arrangement (TouchLayouts.Layout): NaN, as the game lays it out.
struct Layout {
    float size = NAN;
    float x[kItems];
    float y[kItems];
    Layout() { clear(); }
    void clear() {
        size = NAN;
        std::fill(std::begin(x), std::end(x), NAN);
        std::fill(std::begin(y), std::end(y), NAN);
    }
    bool moved(int item) const { return !std::isnan(x[item]); }
};

// The screen's shape in steps of 16 points, so a window a few points different is the same shape (TouchLayouts.key).
NSString* layout_key(CGFloat width, CGFloat height) {
    const long w = std::lround(width / 16.0) * 16;
    const long h = std::lround(height / 16.0) * 16;
    return [NSString stringWithFormat:@"%ldx%ld", w, h];
}

// Kept as Android keeps it: "size;index,x,y;..." under the shape's key.
NSString* const kDefaultsDomain = @"touch_layouts";

Layout load_layout(NSString* key) {
    Layout layout;
    NSDictionary* const all = [NSUserDefaults.standardUserDefaults dictionaryForKey:kDefaultsDomain];
    NSString* const text = [all[key] isKindOfClass:NSString.class] ? all[key] : nil;
    if (text == nil) {
        return layout;
    }
    NSArray<NSString*>* const parts = [text componentsSeparatedByString:@";"];
    if (parts.count > 0u && parts[0].length > 0u) {
        layout.size = parts[0].floatValue;
    }
    for (NSUInteger i = 1; i < parts.count; ++i) {
        NSArray<NSString*>* const item = [parts[i] componentsSeparatedByString:@","];
        if (item.count >= 3u) {
            const int index = item[0].intValue;
            if (index >= 0 && index < kItems) {
                layout.x[index] = item[1].floatValue;
                layout.y[index] = item[2].floatValue;
            }
        }
    }
    return layout;
}

void save_layout(NSString* key, const Layout& layout) {
    if (key == nil) {
        return;
    }
    NSMutableString* const text = [NSMutableString string];
    if (!std::isnan(layout.size)) {
        [text appendFormat:@"%g", layout.size];
    }
    for (int i = 0; i < kItems; ++i) {
        if (layout.moved(i)) {
            [text appendFormat:@";%d,%g,%g", i, layout.x[i], layout.y[i]];
        }
    }
    NSMutableDictionary* const all =
        [[NSUserDefaults.standardUserDefaults dictionaryForKey:kDefaultsDomain] mutableCopy] ?: [NSMutableDictionary dictionary];
    all[key] = text;
    [NSUserDefaults.standardUserDefaults setObject:all forKey:kDefaultsDomain];
}

}  // namespace

@interface NebulaTouchView : UIView
@property(nonatomic) galaxy::ios::TouchHost host;
@property(nonatomic) SDL_Window* sdlWindow;  // not `window`: UIView's own
@end

@implementation NebulaTouchView {
    Button _buttons[kButtons];
    // What each finger landed on, by the touch: a button's index or a target. Fingers are keyed by their UITouch.
    NSMapTable<UITouch*, NSNumber*>* _targets;
    NSMapTable<UITouch*, NSNumber*>* _bits;  // the buttons each finger holds
    NSMapTable<UITouch*, NSNumber*>* _zLeft;
    NSMapTable<UITouch*, NSNumber*>* _zQuick;
    NSMapTable<UITouch*, NSNumber*>* _zDown;
    UITouch* _stickTouch;
    UITouch* _dragTouch;

    float _opacity;
    CGFloat _scale;
    bool _haptics;
    bool _shown;
    bool _pointerScreen;
    CGFloat _cornerFoot;  // the game's corner buttons' lowest edge (points; negative: none)
    CGFloat _homeX, _homeY;
    CGFloat _dpadX, _dpadY, _dpadRadius;
    CGFloat _stickRestX, _stickRestY, _stickRadius;
    CGFloat _stickBaseX, _stickBaseY, _stickKnobX, _stickKnobY;
    CGFloat _stickZoneRight, _stickZoneTop;
    bool _stickOnLeft;
    std::uint32_t _held;
    float _stickX, _stickY;

    Layout _layout;
    NSString* _layoutKey;
    bool _layoutLoaded;
    bool _arranging;
    int _selected;
    CGFloat _dragOffsetX, _dragOffsetY;
    float _arrangedX[kItems];
    float _arrangedY[kItems];
    UIImpactFeedbackGenerator* _feedback;

    // The drawing (buildLayers): the controls' container, each button's group (its circle and glyph: a label's text, the
    // Spin or HOME shape), the D-pad's cross and held arms, the stick's group (rim and knob), the arranging ring.
    CALayer* _root;
    CALayer* _buttonGroups[kButtons];
    CAShapeLayer* _buttonCircles[kButtons];
    CALayer* _buttonGlyphs[kButtons];
    CAShapeLayer* _dpad;
    CALayer* _dpadArms[4];
    CALayer* _stick;
    CAShapeLayer* _stickRim;
    CAShapeLayer* _stickKnob;
    CAShapeLayer* _ringOuter;
    CAShapeLayer* _ringInner;

    // What VoiceOver is told (accessibleRefresh): an element a control on screen, and what they were made from.
    NSArray<UIAccessibilityElement*>* _accessible;
    std::uint64_t _accessibleSignature;
}

- (instancetype)initWithFrame:(CGRect)frame {
    self = [super initWithFrame:frame];
    if (self != nil) {
        const Button made[kButtons] = {{kA, "A", false, false},     {kB, "B", false, false},  {kShake, "", true, false},
                                       {kZ, "Z", false, false},     {kC, "C", false, false},  {kMinus, "−", false, false},
                                       {kHome, "", false, true},    {kPlus, "+", false, false}, {kOne, "1", false, false},
                                       {kTwo, "2", false, false}};
        std::copy(std::begin(made), std::end(made), _buttons);
        _targets = [NSMapTable weakToStrongObjectsMapTable];
        _bits = [NSMapTable weakToStrongObjectsMapTable];
        _zLeft = [NSMapTable weakToStrongObjectsMapTable];
        _zQuick = [NSMapTable weakToStrongObjectsMapTable];
        _zDown = [NSMapTable weakToStrongObjectsMapTable];
        _opacity = 0.6f;
        _haptics = true;
        _shown = true;
        _cornerFoot = -1.0;
        _selected = -1;
        _stickOnLeft = true;
        self.opaque = NO;
        self.backgroundColor = UIColor.clearColor;
        self.multipleTouchEnabled = YES;
        _feedback = [[UIImpactFeedbackGenerator alloc] initWithStyle:UIImpactFeedbackStyleLight];
        [self buildLayers];
    }
    return self;
}

// The window's pixels a point is (the host's places are pixels).
- (CGFloat)pixelsPerPoint {
    int width = 0, height = 0;
    if (_sdlWindow != nullptr && SDL_GetWindowSizeInPixels(_sdlWindow, &width, &height) && self.bounds.size.width > 0) {
        return static_cast<CGFloat>(width) / self.bounds.size.width;
    }
    return self.contentScaleFactor;
}

- (void)layoutSubviews {
    [super layoutSubviews];
    [self layoutControls];
    [self applyState];
}

// In SDL's Metal view, the view controller's view from the window's first Metal layer on (touch_metal_view_made). Leaving
// the window while still the controls would mean SDL swapped its views again: logged, so it shows.
- (void)didMoveToWindow {
    [super didMoveToWindow];
    if (self.window != nil) {
        std::fprintf(stderr, "[ios] touch controls in the window (%gx%g points)\n", static_cast<double>(self.bounds.size.width),
                     static_cast<double>(self.bounds.size.height));
        [self layoutControls];
        [self applyState];
    } else if (self.superview == nil || self.superview.window == nil) {
        std::fprintf(stderr, "[ios] touch controls LEFT the window\n");
    }
}

- (void)safeAreaInsetsDidChange {
    [super safeAreaInsetsDidChange];
    [self layoutControls];
    [self applyState];
}

// ---- layout (TouchControlsView.layoutControls) -------------------------------------------------------------------

- (CGFloat)startingSize {
    const CGFloat shortest = std::min(self.bounds.size.width, self.bounds.size.height);
    return std::max<CGFloat>(0.55, std::min<CGFloat>(1.1, shortest / 400.0));
}

static void place(Button& button, CGFloat x, CGFloat y, CGFloat radius) {
    button.x = x;
    button.y = y;
    button.radius = radius;
}

static void place_on_arc(Button& button, const Button& centre, CGFloat reach, double degrees, CGFloat radius) {
    const double angle = degrees * M_PI / 180.0;
    place(button, centre.x + reach * std::cos(angle), centre.y - reach * std::sin(angle), radius);
}

static CGFloat on_screen(CGFloat at, CGFloat radius, CGFloat size) {
    return std::max(radius, std::min(size - radius, at));
}

// Every control at its own place for this screen, u points to the unit.
- (void)placeAtSize:(CGFloat)u {
    const CGFloat width = self.bounds.size.width;
    const CGFloat height = self.bounds.size.height;
    const UIEdgeInsets safe = self.safeAreaInsets;
    const CGFloat left = safe.left + 20;
    const CGFloat right = width - safe.right - 20;
    const CGFloat top = safe.top + 14;
    const CGFloat bottom = height - safe.bottom - 18;

    // The right thumb's arc: A at its centre, Spin, B and Z around it.
    const CGFloat ra = 40 * u;
    const CGFloat rs = 29 * u;
    Button& a = _buttons[0];
    a.radius = ra;
    a.x = right - ra;
    a.y = bottom - ra;
    const CGFloat reach = ra + rs + 14 * u;
    place_on_arc(_buttons[2], a, reach, 98, rs);   // Spin
    place_on_arc(_buttons[1], a, reach, 142, rs);  // B
    place_on_arc(_buttons[3], a, reach, 186, rs);  // Z
    // C above the arc, at the edge.
    Button& c = _buttons[4];
    c.radius = 24 * u;
    c.x = right - c.radius;
    c.y = a.y - reach - rs - 34 * u;

    // The small buttons: - HOME + at the top centre, 1 2 at the top right (a row lower where the screen is too narrow
    // for both).
    const CGFloat rm = 19 * u;
    const CGFloat cx = width / 2.0;
    const CGFloat row = top + rm;
    place(_buttons[5], cx - 3.0 * rm, row, rm);
    place(_buttons[6], cx, row, rm * 1.1);
    place(_buttons[7], cx + 3.0 * rm, row, rm);
    const CGFloat row12 = cx + 4.2 * rm > right - 4.4 * rm ? row + 2.8 * rm : row;
    place(_buttons[9], right - rm, row12, rm);
    place(_buttons[8], right - 3.4 * rm, row12, rm);

    // The stick at the bottom left; the D-pad at the top left, or on a tall screen (a phone upright) just above the
    // stick, where the thumb reaches it.
    _dpadRadius = 46 * u;
    _stickRadius = 62 * u;
    _stickRestX = left + _stickRadius + 10 * u;
    _stickRestY = bottom - _stickRadius;
    _dpadX = left + _dpadRadius;
    _dpadY = height > width ? _stickRestY - _stickRadius - _dpadRadius - 28 * u : top + _dpadRadius + 8 * u;
}

- (BOOL)placesOverlap {
    for (int i = 0; i < kItems; ++i) {
        for (int j = i + 1; j < kItems; ++j) {
            if (!_layout.moved(i) && !_layout.moved(j) &&
                std::hypot([self itemX:i] - [self itemX:j], [self itemY:i] - [self itemY:j]) < [self itemRadius:i] + [self itemRadius:j]) {
                return YES;
            }
        }
    }
    return NO;
}

- (void)layoutControls {
    const CGFloat width = self.bounds.size.width;
    const CGFloat height = self.bounds.size.height;
    if (width <= 0 || height <= 0) {
        return;
    }
    NSString* const key = layout_key(width, height);
    if (![key isEqualToString:_layoutKey]) {
        if (_arranging && _layoutKey != nil) {
            save_layout(_layoutKey, _layout);
        }
        _layoutKey = key;
        _layout = load_layout(key);
        _selected = -1;
        _layoutLoaded = true;
    } else {
        _layoutLoaded = false;
    }
    // The size asked for, or as near it as the controls at their own places stand clear of each other (two the player put
    // on each other are theirs): on a small phone the largest sizes had C over 2, or upright B and Z over the stick.
    _scale = std::isnan(_layout.size) ? [self startingSize] : _layout.size;
    [self placeAtSize:_scale];
    while (_scale > kSizeMin && [self placesOverlap]) {
        _scale = std::max<CGFloat>(kSizeMin, _scale - 0.02);
        [self placeAtSize:_scale];
    }
    const CGFloat u = _scale;
    _stickZoneRight = width * 0.46;
    _stickZoneTop = _dpadY + _dpadRadius + 12 * u;

    // Where the player put them for this shape of screen, on the screen however large they now are.
    for (int i = 0; i < kButtons; ++i) {
        if (_layout.moved(i)) {
            _buttons[i].x = on_screen(_layout.x[i] * width, _buttons[i].radius, width);
            _buttons[i].y = on_screen(_layout.y[i] * height, _buttons[i].radius, height);
        }
    }
    if (_layout.moved(kItemDpad)) {
        _dpadX = on_screen(_layout.x[kItemDpad] * width, _dpadRadius, width);
        _dpadY = on_screen(_layout.y[kItemDpad] * height, _dpadRadius, height);
    }
    if (_layout.moved(kItemStick)) {
        _stickRestX = on_screen(_layout.x[kItemStick] * width, _stickRadius, width);
        _stickRestY = on_screen(_layout.y[kItemStick] * height, _stickRadius, height);
    }
    _stickOnLeft = _stickRestX < width / 2.0;
    if (_layout.moved(kItemStick) || _layout.moved(kItemDpad)) {
        // The stick floats in the lower part of its side, above which the D-pad may sit.
        const bool dpadAbove = (_dpadX < width / 2.0) == _stickOnLeft && _dpadY < _stickRestY;
        _stickZoneTop = dpadAbove ? _dpadY + _dpadRadius + 12 * u : std::max<CGFloat>(0.0, _stickRestY - _stickRadius * 2.6);
    }
    _homeX = _buttons[kHomeButton].x;
    _homeY = _buttons[kHomeButton].y;
    [self placeHome];
    if (_layoutLoaded) {
        [self reportSettings];
    }
    [self rebuildShapes];
}

// HOME over the picture on a pointer screen: in the top corner, clear of the game's own buttons.
- (void)placeHome {
    Button& home = _buttons[kHomeButton];
    const bool corner = _pointerScreen && !_arranging;
    home.x = corner ? _buttons[kTwoButton].x : _homeX;
    home.y = corner ? _buttons[kTwoButton].y : _homeY;
    const CGFloat width = self.bounds.size.width;
    const CGFloat height = self.bounds.size.height;
    if (corner && width > 0 && height > 0) {
        // 8 canvas units clear of the game's own buttons. A unit of the layouts' square canvas (MR::getLayoutCanvasWidth):
        // narrower than 16:9 the canvas is 16:9's 810.67 units across the screen's width (it grows taller), from 16:9 up
        // it is 456 down the screen's height (it grows wider).
        const CGFloat aspect = width / height;
        const CGFloat unit = aspect < 16.0 / 9.0 ? width / (608.0 * 4.0 / 3.0) : height / 456.0;
        const CGFloat gap = 8.0 * unit;
        // The file card (FileInfo: 286 of the layout's authored units either side, each 4/3 of a canvas unit across, its
        // foot 110 under the canvas's top) spans a screen narrower than 16:9 at the top: HOME goes under its foot.
        if (home.x - home.radius < width / 2.0 + 286.0 * (4.0 / 3.0) * unit) {
            home.y = std::max(home.y, 110.0 * unit + gap + home.radius);
        }
        // The save select's Quit and Settings hold the top corners: HOME goes under them.
        if (_cornerFoot >= 0.0) {
            home.y = std::max(home.y, _cornerFoot + gap + home.radius);
        }
    }
}

- (void)reportSettings {
    if (_host.settings != nullptr) {
        _host.settings(std::isnan(_layout.size) ? 0u : static_cast<unsigned>(std::lround(_layout.size * 100.0f)),
                       static_cast<unsigned>(std::lround(_opacity * 100.0f)), _haptics);
    }
}

// ---- the host's calls ----------------------------------------------------------------------------------------------

- (void)releaseAll {
    for (UITouch* touch in [[_targets keyEnumerator] allObjects]) {
        if ([_targets objectForKey:touch].intValue != kTargetPointer) {
            [_targets removeObjectForKey:touch];
        }
    }
    [_bits removeAllObjects];
    _stickTouch = nil;
    [self publish:0 x:0.0f y:0.0f];
}

- (void)setShown:(bool)shown {
    if (_shown == shown) {
        return;
    }
    _shown = shown;
    if (!shown) {
        [self releaseAll];
    }
    [self applyState];
}

- (void)syncMenuContext {
    const bool menu = (_host.menu_context != nullptr && _host.menu_context()) || (_host.title_screen != nullptr && _host.title_screen());
    const CGFloat ppp = [self pixelsPerPoint];
    const float foot_px = menu && _host.corner_buttons_foot != nullptr ? _host.corner_buttons_foot() : -1.0f;
    const CGFloat foot = foot_px >= 0.0f ? foot_px / ppp : -1.0;
    if (menu == _pointerScreen) {
        if (std::fabs(foot - _cornerFoot) >= 0.5) {
            _cornerFoot = foot;
            [self placeHome];
            [self applyState];
        }
        return;
    }
    _pointerScreen = menu;
    _cornerFoot = foot;
    [self placeHome];
    [self releaseAll];
    [self applyState];
}

- (void)configureSize:(unsigned)size opacity:(unsigned)opacity haptics:(bool)haptics {
    _layout.size = size == 0u ? NAN : std::max(kSizeMin, std::min(kSizeMax, static_cast<float>(size) / 100.0f));
    save_layout(_layoutKey, _layout);
    _opacity = std::max(0.2f, std::min(1.0f, static_cast<float>(opacity) / 100.0f));
    _haptics = haptics;
    [self layoutControls];
    [self reportSettings];
    [self applyState];
}

- (void)resetPlaces {
    std::fill(std::begin(_layout.x), std::end(_layout.x), NAN);
    std::fill(std::begin(_layout.y), std::end(_layout.y), NAN);
    save_layout(_layoutKey, _layout);
    [self layoutControls];
    [self applyState];
}

- (void)startArranging {
    _arranging = true;
    _selected = -1;
    _dragTouch = nil;
    std::copy(std::begin(_layout.x), std::end(_layout.x), _arrangedX);
    std::copy(std::begin(_layout.y), std::end(_layout.y), _arrangedY);
    [_targets removeAllObjects];
    [_bits removeAllObjects];
    _stickTouch = nil;
    [self publish:0 x:0.0f y:0.0f];
    [self placeHome];
    [self applyState];
}

- (void)finishArranging:(bool)save {
    if (!_arranging) {
        return;
    }
    _arranging = false;
    _selected = -1;
    if (save) {
        save_layout(_layoutKey, _layout);
    } else {
        std::copy(std::begin(_arrangedX), std::end(_arrangedX), _layout.x);
        std::copy(std::begin(_arrangedY), std::end(_arrangedY), _layout.y);
        [self layoutControls];
    }
    [self placeHome];
    if (_host.arranging_done != nullptr) {
        _host.arranging_done();
    }
    [self applyState];
}

- (void)resetArranged {
    if (!_arranging) {
        return;
    }
    std::fill(std::begin(_layout.x), std::end(_layout.x), NAN);
    std::fill(std::begin(_layout.y), std::end(_layout.y), NAN);
    _selected = -1;
    _dragTouch = nil;
    [self layoutControls];
    [self applyState];
}

// ---- fingers (TouchControlsView.onTouchEvent) ----------------------------------------------------------------------

// A mouse's or a trackpad's click is no finger: SDL's view has it, as a mouse's button (Android's controls pass a mouse's
// presses on the same way).
- (UIView*)hitTest:(CGPoint)point withEvent:(UIEvent*)event {
    if (event != nil && event.buttonMask != 0) {
        return nil;
    }
    return [super hitTest:point withEvent:event];
}

- (void)pointer:(int)action touch:(UITouch*)touch {
    if (_host.pointer == nullptr) {
        return;
    }
    const CGPoint at = [touch locationInView:self];
    const CGFloat ppp = [self pixelsPerPoint];
    _host.pointer(action, static_cast<std::uint64_t>(reinterpret_cast<std::uintptr_t>((__bridge void*)touch)),
                  static_cast<float>(at.x * ppp), static_cast<float>(at.y * ppp));
}

- (int)buttonAtX:(CGFloat)x y:(CGFloat)y {
    int best = -1;
    CGFloat bestDistance = CGFLOAT_MAX;
    for (int i = 0; i < kButtons; ++i) {
        if (_pointerScreen && !_arranging && i != kHomeButton) {
            continue;
        }
        const Button& button = _buttons[i];
        const CGFloat distance = std::hypot(x - button.x, y - button.y);
        // A little beyond the drawn circle: thumbs land wide.
        if (distance <= button.radius * 1.25 && distance / button.radius < bestDistance) {
            best = i;
            bestDistance = distance / button.radius;
        }
    }
    return best;
}

// Eight directions: the arm under the finger, both arms on a diagonal.
- (std::uint32_t)dpadBitsX:(CGFloat)x y:(CGFloat)y {
    const CGFloat dx = x - _dpadX;
    const CGFloat dy = y - _dpadY;
    const CGFloat distance = std::hypot(dx, dy);
    if (distance < _dpadRadius * 0.22 || distance > _dpadRadius * 1.35) {
        return 0u;
    }
    double angle = std::atan2(-dy, dx) * 180.0 / M_PI;
    if (angle < 0) angle += 360.0;
    std::uint32_t bits = 0u;
    if (angle < 67.5 || angle >= 292.5) bits |= kRight;
    if (angle >= 22.5 && angle < 157.5) bits |= kUp;
    if (angle >= 112.5 && angle < 247.5) bits |= kLeft;
    if (angle >= 202.5 && angle < 337.5) bits |= kDown;
    return bits;
}

- (bool)inStickZoneX:(CGFloat)x y:(CGFloat)y {
    if (_host.menu_context != nullptr && _host.menu_context()) {
        return std::hypot(x - _stickRestX, y - _stickRestY) <= _stickRadius * 1.15;
    }
    const bool side = _stickOnLeft ? x < _stickZoneRight : x > self.bounds.size.width - _stickZoneRight;
    return side && y > _stickZoneTop;
}

- (void)down:(UITouch*)touch {
    const CGPoint at = [touch locationInView:self];
    const CGFloat x = at.x, y = at.y;
    int target = kTargetPointer;
    [self syncMenuContext];
    if (_shown) {
        const int button = [self buttonAtX:x y:y];
        const CGFloat ppp = [self pixelsPerPoint];
        if (button >= 0) {
            target = button;
        } else if (_pointerScreen) {
            target = kTargetPointer;
        } else if (_host.touch_target != nullptr && _host.touch_target(static_cast<float>(x * ppp), static_cast<float>(y * ppp))) {
            target = kTargetPointer;
        } else if ([self dpadBitsX:x y:y] != 0u || std::hypot(x - _dpadX, y - _dpadY) <= _dpadRadius * 1.2) {
            target = kTargetDpad;
        } else if (_stickTouch == nil && !(_host.title_screen != nullptr && _host.title_screen()) && [self inStickZoneX:x y:y]) {
            target = kTargetStick;
            _stickTouch = touch;
            // The stick centres under the thumb, kept whole on the screen.
            const UIEdgeInsets safe = self.safeAreaInsets;
            _stickBaseX = std::min(std::max(x, _stickRadius + safe.left + 8), self.bounds.size.width - _stickRadius - safe.right - 8);
            _stickBaseY = std::min(y, self.bounds.size.height - safe.bottom - _stickRadius - 8);
            _stickKnobX = x;
            _stickKnobY = y;
        }
    }
    [_targets setObject:@(target) forKey:touch];
    if (target == kTargetPointer) {
        [self pointer:0 touch:touch];
        return;
    }
    [_zLeft setObject:@NO forKey:touch];
    [_zDown setObject:@(touch.timestamp) forKey:touch];
    [self update:touch];
}

- (void)move:(UITouch*)touch {
    NSNumber* const target = [_targets objectForKey:touch];
    if (target == nil) {
        return;
    }
    if (target.intValue == kTargetPointer) {
        [self pointer:1 touch:touch];
        return;
    }
    [self update:touch];
}

- (void)up:(UITouch*)touch {
    [self up:touch cancelled:NO];
}

// A finger lifted, or taken back by the system (a call, a system gesture): a cancelled one on the picture is no tap
// (action 3, ios_touch_pointer).
- (void)up:(UITouch*)touch cancelled:(BOOL)cancelled {
    NSNumber* const target = [_targets objectForKey:touch];
    if (target == nil) {
        return;
    }
    [_targets removeObjectForKey:touch];
    if (target.intValue == kTargetPointer) {
        [self pointer:(cancelled ? 3 : 2) touch:touch];
        return;
    }
    [_bits removeObjectForKey:touch];
    if (target.intValue == kTargetStick) {
        _stickTouch = nil;
    }
    [self recompute];
}

// A control finger moved or landed: what it holds now.
- (void)update:(UITouch*)touch {
    const int target = [_targets objectForKey:touch].intValue;
    const CGPoint at = [touch locationInView:self];
    std::uint32_t bits = 0u;
    if (target == kTargetStick) {
        _stickKnobX = at.x;
        _stickKnobY = at.y;
    } else if (target == kTargetDpad) {
        bits = [self dpadBitsX:at.x y:at.y];
    } else {
        // A button finger slides: it holds the button it is over, if any.
        const int over = [self buttonAtX:at.x y:at.y];
        bits = over >= 0 ? _buttons[over].bit : 0u;
        if (target >= 0 && target < kButtons && _buttons[target].bit == kZ) {
            bits = [self slideFromZ:touch over:over bits:bits];
        }
    }
    [_bits setObject:@(bits) forKey:touch];
    [self recompute];
}

// Z held and A pressed is the long jump while Mario still runs: a quick slide with the stick pushed lets go of Z on
// the way and gives it back on the button it reaches; held on Z first, or standing still, the slide keeps Z.
- (std::uint32_t)slideFromZ:(UITouch*)touch over:(int)over bits:(std::uint32_t)overBits {
    if (over >= 0 && _buttons[over].bit == kZ) {
        [_zLeft setObject:@NO forKey:touch];
        return kZ;
    }
    if (![_zLeft objectForKey:touch].boolValue) {
        [_zLeft setObject:@YES forKey:touch];
        const double held = touch.timestamp - [_zDown objectForKey:touch].doubleValue;
        [_zQuick setObject:@(held <= kZQuickSlideS && std::hypot(_stickX, _stickY) > kZQuickSlideStick) forKey:touch];
    }
    return over >= 0 || ![_zQuick objectForKey:touch].boolValue ? overBits | kZ : 0u;
}

- (void)recompute {
    std::uint32_t bits = 0u;
    for (UITouch* touch in _bits) {
        bits |= [_bits objectForKey:touch].unsignedIntValue;
    }
    float sx = 0.0f, sy = 0.0f;
    if (_stickTouch != nil) {
        const CGFloat dx = (_stickKnobX - _stickBaseX) / _stickRadius;
        const CGFloat dy = (_stickBaseY - _stickKnobY) / _stickRadius;
        const CGFloat length = std::hypot(dx, dy);
        if (length > kStickDeadZone) {
            // A radial dead zone, the rest of the travel to the rim rescaled to 0..1.
            const CGFloat magnitude = (std::min<CGFloat>(length, 1.0) - kStickDeadZone) / (1.0 - kStickDeadZone);
            sx = static_cast<float>(dx / length * magnitude);
            sy = static_cast<float>(dy / length * magnitude);
        }
    }
    [self publish:bits x:sx y:sy];
}

- (void)publish:(std::uint32_t)bits x:(float)sx y:(float)sy {
    const std::uint32_t pressed = bits & ~_held;
    if (pressed != 0u && _haptics) {
        [_feedback impactOccurred];
    }
    if (bits != _held || sx != _stickX || sy != _stickY) {
        _held = bits;
        _stickX = sx;
        _stickY = sy;
        if (_host.controls != nullptr) {
            _host.controls(bits, sx, sy);
        }
        [self applyState];
    }
}

// A test run's thumb (touch_test_press): the controls held as a finger would hold them, drawn held.
- (void)testPress:(std::uint32_t)bits {
    [self publish:bits x:_stickX y:_stickY];
}

// A test run's finger on the picture, off the controls (touch_test_press "tap"): down and up at the top middle, where no
// screen of the game puts a button, as the pointer.
- (void)testTap:(bool)down {
    if (_host.pointer == nullptr) {
        return;
    }
    const CGFloat ppp = [self pixelsPerPoint];
    _host.pointer(down ? 0 : 2, 0x7E57u, static_cast<float>(self.bounds.size.width * 0.5 * ppp),
                  static_cast<float>(self.bounds.size.height * 0.2 * ppp));
}

// A test run's check that UIKit gives a finger at a control's centre to the controls (touch_test_press "hit-<control>"):
// the window's own hit test, as a real finger's delivery begins.
- (void)testHit:(std::uint32_t)bit name:(const char*)name {
    CGPoint at = CGPointMake(_stickRestX, _stickRestY);
    const CGFloat arm = _dpadRadius * 0.7;
    if (std::strcmp(name, "dpad") == 0) {
        at = CGPointMake(_dpadX, _dpadY);
    } else if (bit == kUp || bit == kDown || bit == kLeft || bit == kRight) {
        at = CGPointMake(_dpadX + (bit == kRight ? arm : bit == kLeft ? -arm : 0.0),
                         _dpadY + (bit == kDown ? arm : bit == kUp ? -arm : 0.0));
    } else {
        for (const Button& button : _buttons) {
            if (button.bit == bit) at = CGPointMake(button.x, button.y);
        }
    }
    UIView* const hit = self.window != nil ? [self.window hitTest:[self convertPoint:at toView:nil] withEvent:nil] : nil;
    std::fprintf(stderr, "[ios] test hit %s: %s\n", name,
                 hit != nil ? NSStringFromClass(hit.class).UTF8String : "nothing (the controls are in no window)");
}

// ---- arranging: one finger drags a control; a finger on none is the pointer on the game's window --------------------

- (int)itemAtX:(CGFloat)x y:(CGFloat)y {
    int best = -1;
    CGFloat bestDistance = CGFLOAT_MAX;
    for (int i = 0; i < kButtons; ++i) {
        const CGFloat distance = std::hypot(x - _buttons[i].x, y - _buttons[i].y) / (_buttons[i].radius * 1.25);
        if (distance <= 1.0 && distance < bestDistance) {
            best = i;
            bestDistance = distance;
        }
    }
    const CGFloat dpad = std::hypot(x - _dpadX, y - _dpadY) / (_dpadRadius * 1.1);
    if (dpad <= 1.0 && dpad < bestDistance) {
        best = kItemDpad;
        bestDistance = dpad;
    }
    const CGFloat stick = std::hypot(x - _stickRestX, y - _stickRestY) / _stickRadius;
    if (stick <= 1.0 && stick < bestDistance) {
        best = kItemStick;
    }
    return best;
}

- (CGFloat)itemX:(int)item {
    return item == kItemStick ? _stickRestX : item == kItemDpad ? _dpadX : _buttons[item].x;
}

- (CGFloat)itemY:(int)item {
    return item == kItemStick ? _stickRestY : item == kItemDpad ? _dpadY : _buttons[item].y;
}

- (CGFloat)itemRadius:(int)item {
    return item == kItemStick ? _stickRadius : item == kItemDpad ? _dpadRadius : _buttons[item].radius;
}

- (void)moveItem:(int)item x:(CGFloat)x y:(CGFloat)y {
    const CGFloat r = [self itemRadius:item];
    const CGFloat width = self.bounds.size.width, height = self.bounds.size.height;
    _layout.x[item] = static_cast<float>(std::max(r, std::min(width - r, x)) / width);
    _layout.y[item] = static_cast<float>(std::max(r, std::min(height - r, y)) / height);
    [self layoutControls];
    [self applyState];
}

- (void)arrangeDown:(UITouch*)touch {
    const CGPoint at = [touch locationInView:self];
    const int item = _dragTouch == nil ? [self itemAtX:at.x y:at.y] : -1;
    if (item >= 0) {
        _selected = item;
        _dragTouch = touch;
        _dragOffsetX = [self itemX:item] - at.x;
        _dragOffsetY = [self itemY:item] - at.y;
        if (_haptics) {
            [_feedback impactOccurred];
        }
        [self applyState];
        return;
    }
    if (_dragTouch == nil) {
        [_targets setObject:@(kTargetPointer) forKey:touch];
        [self pointer:0 touch:touch];
    }
}

// ---- UIKit's touches -------------------------------------------------------------------------------------------------

- (void)touchesBegan:(NSSet<UITouch*>*)touches withEvent:(UIEvent*)event {
    if (_haptics) {
        [_feedback prepare];  // the first impact without the engine's start-up
    }
    for (UITouch* touch in touches) {
        if (_arranging) {
            [self arrangeDown:touch];
        } else {
            [self down:touch];
        }
    }
}

- (void)touchesMoved:(NSSet<UITouch*>*)touches withEvent:(UIEvent*)event {
    for (UITouch* touch in touches) {
        if (_arranging && touch == _dragTouch) {
            const CGPoint at = [touch locationInView:self];
            [self moveItem:_selected x:at.x + _dragOffsetX y:at.y + _dragOffsetY];
        } else {
            [self move:touch];
        }
    }
}

- (void)touchesEnded:(NSSet<UITouch*>*)touches withEvent:(UIEvent*)event {
    for (UITouch* touch in touches) {
        if (touch == _dragTouch) {
            _dragTouch = nil;
        } else {
            [self up:touch];
        }
    }
}

- (void)touchesCancelled:(NSSet<UITouch*>*)touches withEvent:(UIEvent*)event {
    for (UITouch* touch in touches) {
        if (touch == _dragTouch) {
            _dragTouch = nil;
        } else {
            [self up:touch cancelled:YES];
        }
    }
}

// ---- drawing (TouchControlsView.onDraw): Core Animation layers -------------------------------------------------------
// The tree is made once (buildLayers); its shapes follow the layout (rebuildShapes, on a size, safe-area or layout
// change) and its colours, visibility and the knob follow the state (applyState). The render server composites them:
// nothing is painted on the main thread, which is the game's SDL thread.

- (CGFloat)alpha:(CGFloat)value {
    return std::max<CGFloat>(0.0, std::min<CGFloat>(1.0, value * _opacity));
}

static UIColor* ink_color(bool dark, CGFloat alpha) {
    return dark ? [UIColor colorWithRed:0x0A / 255.0 green:0x0C / 255.0 blue:0x1C / 255.0 alpha:alpha] : [UIColor colorWithWhite:1.0 alpha:alpha];
}

static CAShapeLayer* shape_layer(CALayer* parent) {
    CAShapeLayer* const layer = [CAShapeLayer layer];
    layer.fillColor = nil;
    layer.strokeColor = nil;
    [parent addSublayer:layer];
    return layer;
}

static UIBezierPath* circle_path(CGFloat x, CGFloat y, CGFloat r) {
    return [UIBezierPath bezierPathWithOvalInRect:CGRectMake(x - r, y - r, 2 * r, 2 * r)];
}

// Two arrows chasing round a circle: the shake that spins (about the origin).
static UIBezierPath* spin_path(CGFloat r) {
    UIBezierPath* const path = [UIBezierPath bezierPath];
    for (int k = 0; k < 2; ++k) {
        const double start = (k * 180.0 + 20.0) * M_PI / 180.0;
        const double end = start + 130.0 * M_PI / 180.0;
        [path moveToPoint:CGPointMake(r * std::cos(start), r * std::sin(start))];
        [path addArcWithCenter:CGPointZero radius:r startAngle:start endAngle:end clockwise:YES];
        const CGFloat ex = r * std::cos(end);
        const CGFloat ey = r * std::sin(end);
        const double tangent = end + M_PI / 2.0;
        const CGFloat head = r * 0.42;
        [path moveToPoint:CGPointMake(ex + head * std::cos(tangent + 2.6), ey + head * std::sin(tangent + 2.6))];
        [path addLineToPoint:CGPointMake(ex, ey)];
        [path addLineToPoint:CGPointMake(ex + head * std::cos(tangent - 2.6), ey + head * std::sin(tangent - 2.6))];
    }
    return path;
}

// A house (about the origin).
static UIBezierPath* home_path(CGFloat r) {
    const CGPoint points[] = {{0, -r},
                              {r, -r * 0.05},
                              {r * 0.68, -r * 0.05},
                              {r * 0.68, r * 0.85},
                              {r * 0.18, r * 0.85},
                              {r * 0.18, r * 0.3},
                              {-r * 0.18, r * 0.3},
                              {-r * 0.18, r * 0.85},
                              {-r * 0.68, r * 0.85},
                              {-r * 0.68, -r * 0.05},
                              {-r, -r * 0.05}};
    UIBezierPath* const path = [UIBezierPath bezierPath];
    [path moveToPoint:points[0]];
    for (std::size_t i = 1; i < sizeof(points) / sizeof(points[0]); ++i) {
        [path addLineToPoint:points[i]];
    }
    [path closePath];
    return path;
}

- (void)buildLayers {
    _root = [CALayer layer];
    [self.layer addSublayer:_root];
    // The D-pad and the stick under the buttons, as onDraw paints them after.
    _dpad = shape_layer(_root);
    _dpad.lineWidth = 1.6;
    for (CALayer* __strong& arm : _dpadArms) {
        arm = [CALayer layer];
        [_root addSublayer:arm];
    }
    _stick = [CALayer layer];
    [_root addSublayer:_stick];
    _stickRim = shape_layer(_stick);
    _stickRim.lineWidth = 1.6;
    _stickKnob = shape_layer(_stick);
    for (int i = 0; i < kButtons; ++i) {
        CALayer* const group = [CALayer layer];
        [_root addSublayer:group];
        _buttonGroups[i] = group;
        _buttonCircles[i] = shape_layer(group);
        _buttonCircles[i].lineWidth = 1.6;
        if (_buttons[i].spin || _buttons[i].home) {
            CAShapeLayer* const glyph = shape_layer(group);
            glyph.lineCap = kCALineCapRound;
            glyph.lineJoin = kCALineJoinRound;
            _buttonGlyphs[i] = glyph;
        } else {
            CATextLayer* const text = [CATextLayer layer];
            text.string = @(_buttons[i].label);
            text.alignmentMode = kCAAlignmentCenter;
            [group addSublayer:text];
            _buttonGlyphs[i] = text;
        }
    }
    _ringOuter = shape_layer(_root);
    _ringOuter.lineWidth = 7;
    _ringOuter.strokeColor = [UIColor colorWithWhite:1.0 alpha:70.0 / 255.0].CGColor;
    _ringInner = shape_layer(_root);
    _ringInner.lineWidth = 2.5;
}

// The shapes for the layout: each button's circle and glyph about its group's origin, the D-pad's cross and arms, the
// stick's rim and knob.
- (void)rebuildShapes {
    [CATransaction begin];
    [CATransaction setDisableActions:YES];
    _root.frame = self.bounds;
    const CGFloat scale = self.traitCollection.displayScale > 0.0 ? self.traitCollection.displayScale : 2.0;
    for (int i = 0; i < kButtons; ++i) {
        const Button& button = _buttons[i];
        const CGFloat r = button.radius;
        _buttonCircles[i].path = circle_path(0, 0, r).CGPath;
        if (button.spin) {
            CAShapeLayer* const glyph = ((CAShapeLayer*)_buttonGlyphs[i]);
            glyph.path = spin_path(r * 0.5).CGPath;
            glyph.lineWidth = std::max<CGFloat>(2.0, r * 0.5 * 0.16);
        } else if (button.home) {
            ((CAShapeLayer*)_buttonGlyphs[i]).path = home_path(r * 0.48).CGPath;
        } else {
            CATextLayer* const text = ((CATextLayer*)_buttonGlyphs[i]);
            NSString* const label = @(button.label);
            const CGFloat size = std::min<CGFloat>(20 * _scale, r * (label.length > 1u ? 0.7 : 0.95));
            UIFont* const font = [UIFont systemFontOfSize:size weight:UIFontWeightBold];
            text.font = (__bridge CFTypeRef)font;
            text.fontSize = size;
            text.contentsScale = scale;
            const CGSize extent = [label sizeWithAttributes:@{NSFontAttributeName : font}];
            text.bounds = CGRectMake(0, 0, std::ceil(extent.width), std::ceil(extent.height));
            text.position = CGPointZero;
        }
    }
    // The D-pad's cross.
    const CGFloat arm = _dpadRadius * 0.38;
    const CGFloat r = _dpadRadius;
    const CGFloat x = _dpadX, y = _dpadY;
    const CGPoint points[] = {{x - arm, y - r}, {x + arm, y - r}, {x + arm, y - arm}, {x + r, y - arm},
                              {x + r, y + arm}, {x + arm, y + arm}, {x + arm, y + r}, {x - arm, y + r},
                              {x - arm, y + arm}, {x - r, y + arm}, {x - r, y - arm}, {x - arm, y - arm}};
    UIBezierPath* const cross = [UIBezierPath bezierPath];
    [cross moveToPoint:points[0]];
    for (std::size_t i = 1; i < sizeof(points) / sizeof(points[0]); ++i) {
        [cross addLineToPoint:points[i]];
    }
    [cross closePath];
    _dpad.path = cross.CGPath;
    // The held arms (up, down, left, right), lit over it.
    const CGFloat inner = arm * 0.82;
    _dpadArms[0].frame = CGRectMake(x - inner, y - r + 2, 2 * inner, r - 2 - arm);
    _dpadArms[1].frame = CGRectMake(x - inner, y + arm, 2 * inner, r - 2 - arm);
    _dpadArms[2].frame = CGRectMake(x - r + 2, y - inner, r - 2 - arm, 2 * inner);
    _dpadArms[3].frame = CGRectMake(x + arm, y - inner, r - 2 - arm, 2 * inner);
    // The stick about its group's origin, the knob about its own.
    _stickRim.path = circle_path(0, 0, _stickRadius).CGPath;
    _stickKnob.path = circle_path(0, 0, _stickRadius * 0.44).CGPath;
    [CATransaction commit];
}

// The state drawn: what shows, what is held, the colours at the opacity, the stick's place and knob, the arranging ring.
- (void)applyState {
    [CATransaction begin];
    [CATransaction setDisableActions:YES];
    _root.hidden = !_arranging && !_shown;
    const bool every = _arranging || !_pointerScreen;
    for (int i = 0; i < kButtons; ++i) {
        const Button& button = _buttons[i];
        const bool held = !_arranging && (_held & button.bit) != 0u;
        CALayer* const group = _buttonGroups[i];
        group.hidden = !(every || i == kHomeButton);
        group.position = CGPointMake(button.x, button.y);
        group.transform = held ? CATransform3DMakeScale(0.94, 0.94, 1.0) : CATransform3DIdentity;
        _buttonCircles[i].fillColor = ink_color(!held, [self alpha:held ? 0.42 : 0.38]).CGColor;
        _buttonCircles[i].strokeColor = ink_color(false, [self alpha:held ? 0.95 : 0.62]).CGColor;
        // The colour object kept to the end of the scope: its CGColor is its own, gone with it (ARC may release an object
        // after its last use otherwise).
        UIColor* const ink __attribute__((objc_precise_lifetime)) = ink_color(held, [self alpha:0.95]);
        if (button.spin) {
            ((CAShapeLayer*)_buttonGlyphs[i]).strokeColor = ink.CGColor;
        } else if (button.home) {
            ((CAShapeLayer*)_buttonGlyphs[i]).fillColor = ink.CGColor;
        } else {
            ((CATextLayer*)_buttonGlyphs[i]).foregroundColor = ink.CGColor;
        }
    }
    // The D-pad.
    _dpad.hidden = !every;
    _dpad.fillColor = ink_color(true, [self alpha:0.38]).CGColor;
    _dpad.strokeColor = ink_color(false, [self alpha:0.62]).CGColor;
    const std::uint32_t arms[4] = {kUp, kDown, kLeft, kRight};
    UIColor* const lit __attribute__((objc_precise_lifetime)) = ink_color(false, [self alpha:0.45]);
    for (int k = 0; k < 4; ++k) {
        _dpadArms[k].backgroundColor = lit.CGColor;
        _dpadArms[k].hidden = !every || _arranging || (_held & arms[k]) == 0u;
    }
    // The stick: at rest, or under the thumb with the knob kept inside the rim.
    const bool held = _stickTouch != nil && !_arranging;
    const CGFloat bx = held ? _stickBaseX : _stickRestX;
    const CGFloat by = held ? _stickBaseY : _stickRestY;
    _stick.hidden = !every;
    _stick.position = CGPointMake(bx, by);
    _stickRim.fillColor = ink_color(true, [self alpha:held ? 0.32 : 0.22]).CGColor;
    _stickRim.strokeColor = ink_color(false, [self alpha:held ? 0.7 : 0.4]).CGColor;
    CGFloat kx = 0, ky = 0;
    if (held) {
        const CGFloat dx = _stickKnobX - bx;
        const CGFloat dy = _stickKnobY - by;
        const CGFloat length = std::hypot(dx, dy);
        const CGFloat k = length > _stickRadius ? _stickRadius / length : 1.0;
        kx = dx * k;
        ky = dy * k;
    }
    _stickKnob.position = CGPointMake(kx, ky);
    _stickKnob.fillColor = ink_color(false, [self alpha:held ? 0.72 : 0.45]).CGColor;
    // The control last taken while arranging, ringed in white, as the game marks what it has chosen.
    const bool ring = _arranging && _selected >= 0;
    _ringOuter.hidden = !ring;
    _ringInner.hidden = !ring;
    if (ring) {
        UIBezierPath* const path __attribute__((objc_precise_lifetime)) =
            circle_path([self itemX:_selected], [self itemY:_selected], [self itemRadius:_selected] + 6);
        _ringOuter.path = path.CGPath;
        _ringInner.path = path.CGPath;
        _ringInner.strokeColor = [UIColor colorWithWhite:1.0 alpha:(_dragTouch != nil ? 255.0 : 210.0) / 255.0].CGColor;
    }
    [CATransaction commit];
    [self accessibleRefresh];
}

// What VoiceOver is told (C-35). The controls are layers, so each one shown is an element of this view, by its place in
// a saved layout (the ten buttons, kItemStick, kItemDpad): its name in the player's language (Localizable.strings,
// tools/package_text.py --touch: the rows TalkBack reads on Android), its circle, and, while playing, direct
// interaction: VoiceOver hands a finger on it to the view as a touch, so the stick and the buttons play as they do
// without it. Arranging leaves them plain elements: VoiceOver's own gestures move between them.
- (bool)accessibleShown:(int)item {
    if (item < 0 || item >= kItems || (!_arranging && !_shown)) {
        return false;
    }
    return _arranging || !_pointerScreen || item == kHomeButton;
}

- (NSString*)accessibleName:(int)item {
    if (item == kItemStick) {
        return NSLocalizedString(@"TouchStick", nil);
    }
    if (item == kItemDpad) {
        return NSLocalizedString(@"TouchDpad", nil);
    }
    const Button& button = _buttons[item];
    switch (button.bit) {
    case kShake:
        return NSLocalizedString(@"TouchShake", nil);
    case kMinus:
        return NSLocalizedString(@"TouchMinus", nil);
    case kPlus:
        return NSLocalizedString(@"TouchPlus", nil);
    case kHome:
        return NSLocalizedString(@"TouchHome", nil);
    default:
        return [NSString stringWithFormat:NSLocalizedString(@"TouchButton", nil), @(button.label)];
    }
}

- (void)accessibleRefresh {
    std::uint64_t signature = _arranging ? 1u : 0u;
    for (int i = 0; i < kItems; ++i) {
        if ([self accessibleShown:i]) {
            signature = signature * 1000003u + static_cast<std::uint64_t>(i) * 7919u
                + static_cast<std::uint64_t>(std::lround([self itemX:i])) * 31u
                + static_cast<std::uint64_t>(std::lround([self itemY:i])) * 17u
                + static_cast<std::uint64_t>(std::lround([self itemRadius:i]));
        }
    }
    if (_accessible != nil && signature == _accessibleSignature) {
        return;
    }
    _accessibleSignature = signature;
    NSMutableArray<UIAccessibilityElement*>* elements = [NSMutableArray array];
    for (int i = 0; i < kItems; ++i) {
        if (![self accessibleShown:i]) {
            continue;
        }
        UIAccessibilityElement* const element = [[UIAccessibilityElement alloc] initWithAccessibilityContainer:self];
        const CGFloat x = [self itemX:i], y = [self itemY:i], drawn = [self itemRadius:i];
        // 44 points across at least, as the small buttons of the corners are drawn under it: a finger beside one takes it
        // already, to 1.25 of its radius.
        const CGFloat r = std::max(drawn, std::min<CGFloat>(22.0, drawn * 1.25));
        element.accessibilityLabel = [self accessibleName:i];
        element.accessibilityFrameInContainerSpace = CGRectMake(x - r, y - r, 2 * r, 2 * r);
        element.accessibilityTraits = (i < kButtons ? UIAccessibilityTraitButton : UIAccessibilityTraitNone)
            | (_arranging ? UIAccessibilityTraitNone : UIAccessibilityTraitAllowsDirectInteraction);
        [elements addObject:element];
    }
    _accessible = elements;
    if (UIAccessibilityIsVoiceOverRunning()) {
        UIAccessibilityPostNotification(UIAccessibilityLayoutChangedNotification, nil);
    }
}

- (BOOL)isAccessibilityElement {
    return NO;
}

- (NSArray*)accessibilityElements {
    if (_accessible == nil) {
        [self accessibleRefresh];
    }
    return _accessible;
}

@end

namespace galaxy::ios {

namespace {
NebulaTouchView* g_view = nil;  // main thread
UIView* __weak g_metal_view = nil;  // SDL's Metal view, should it come before the controls (main thread)

void on_main(void (^work)(NebulaTouchView* view)) {
    dispatch_async(dispatch_get_main_queue(), ^{
      if (g_view != nil) work(g_view);
    });
}
}  // namespace

// The controls are made here, and go into SDL's Metal view when it is made (touch_metal_view_made): SDL_Metal_CreateView
// makes that view the view controller's view and takes the first one out of the window, with anything in it.
void touch_attach(void* sdl_window, const TouchHost& host) {
    if (g_view != nil) {
        return;
    }
    SDL_Window* const window = static_cast<SDL_Window*>(sdl_window);
    UIWindow* const uikit = (__bridge UIWindow*)SDL_GetPointerProperty(SDL_GetWindowProperties(window),
                                                                       SDL_PROP_WINDOW_UIKIT_WINDOW_POINTER, nullptr);
    NebulaTouchView* const view = [[NebulaTouchView alloc] initWithFrame:uikit != nil ? uikit.bounds : CGRectZero];
    view.host = host;
    view.sdlWindow = window;
    view.autoresizingMask = UIViewAutoresizingFlexibleWidth | UIViewAutoresizingFlexibleHeight;
    g_view = view;
    if (UIView* const metal = g_metal_view; metal != nil) {
        view.frame = metal.bounds;
        [metal addSubview:view];
    }
    // Which controllers the system lists, as they come (SDL opens them as gamepads; the controls stand aside for one).
    static id s_observer = [NSNotificationCenter.defaultCenter
        addObserverForName:GCControllerDidConnectNotification
                    object:nil
                     queue:NSOperationQueue.mainQueue
                usingBlock:^(NSNotification* note) {
                  GCController* const controller = note.object;
                  std::fprintf(stderr, "[ios] controller \"%s\" (%s) connected: attached %d, extended gamepad %d\n",
                               controller.vendorName.UTF8String ?: "?", controller.productCategory.UTF8String ?: "?",
                               controller.attachedToDevice ? 1 : 0, controller.extendedGamepad != nil ? 1 : 0);
                }];
    (void)s_observer;
}

void touch_metal_view_made(void* metal_view) {
    UIView* const parent = (__bridge UIView*)metal_view;
    const auto add = ^{
      g_metal_view = parent;
      if (g_view != nil && parent != nil && g_view.superview != parent) {
          g_view.frame = parent.bounds;
          [parent addSubview:g_view];  // the last subview: over the picture, first to take the fingers
      }
    };
    if (NSThread.isMainThread) {
        add();
    } else {
        dispatch_async(dispatch_get_main_queue(), add);
    }
}

void touch_shown(bool shown) {
    on_main(^(NebulaTouchView* view) {
      [view setShown:shown];
    });
}

void touch_sync_menu_context() {
    on_main(^(NebulaTouchView* view) {
      [view syncMenuContext];
    });
}

void touch_configure(unsigned size_percent, unsigned opacity_percent, bool haptics) {
    on_main(^(NebulaTouchView* view) {
      [view configureSize:size_percent opacity:opacity_percent haptics:haptics];
    });
}

void touch_reset_places() {
    on_main(^(NebulaTouchView* view) {
      [view resetPlaces];
    });
}

void touch_start_arranging() {
    on_main(^(NebulaTouchView* view) {
      [view startArranging];
    });
}

void touch_finish_arranging(bool save) {
    on_main(^(NebulaTouchView* view) {
      [view finishArranging:save];
    });
}

void touch_reset_arranged() {
    on_main(^(NebulaTouchView* view) {
      [view resetArranged];
    });
}

bool touch_test_press(const std::string& name) {
    static constexpr std::pair<const char*, std::uint32_t> kNames[] = {
        {"a", kA},         {"b", kB},       {"z", kZ},       {"c", kC},     {"shake", kShake},
        {"minus", kMinus}, {"plus", kPlus}, {"home", kHome}, {"one", kOne}, {"two", kTwo},
        {"up", kUp},       {"down", kDown}, {"left", kLeft}, {"right", kRight}};
    // Hooks only for a test run (NEBULA_IOS_TEST_PAD): arranging shown, and what UIKit would give a real finger.
    const char* const test = std::getenv("NEBULA_IOS_TEST_PAD");
    if (test != nullptr && test[0] != '\0') {
        if (name == "arrange" || name == "arrange-done") {
            const bool start = name == "arrange";
            on_main(^(NebulaTouchView* view) {
              if (start) {
                  [view startArranging];
              } else {
                  [view finishArranging:false];
              }
            });
            std::fprintf(stderr, "[ios] test touch: %s\n", name.c_str());
            return true;
        }
        if (name.rfind("hit-", 0) == 0) {
            const std::string control = name.substr(4);
            std::uint32_t bit = 0u;
            for (const auto& [label, value] : kNames) {
                if (control == label) bit = value;
            }
            if (bit == 0u && control != "stick" && control != "dpad") {
                return false;
            }
            on_main(^(NebulaTouchView* view) {
              [view testHit:bit name:control.c_str()];
            });
            return true;
        }
    }
    if (name == "tap") {
        on_main(^(NebulaTouchView* view) {
          [view testTap:true];
        });
        dispatch_after(dispatch_time(DISPATCH_TIME_NOW, static_cast<int64_t>(0.1 * NSEC_PER_SEC)), dispatch_get_main_queue(), ^{
          if (g_view != nil) [g_view testTap:false];
        });
        std::fprintf(stderr, "[ios] test touch: a tap on the picture\n");
        return true;
    }
    for (const auto& [label, bit] : kNames) {
        if (name != label) continue;
        const std::uint32_t pressed = bit;
        on_main(^(NebulaTouchView* view) {
          [view testPress:pressed];
        });
        dispatch_after(dispatch_time(DISPATCH_TIME_NOW, static_cast<int64_t>(0.2 * NSEC_PER_SEC)), dispatch_get_main_queue(), ^{
          if (g_view != nil) [g_view testPress:0u];
        });
        std::fprintf(stderr, "[ios] test touch: %s on the on-screen controls\n", label);
        return true;
    }
    return false;
}

}  // namespace galaxy::ios
