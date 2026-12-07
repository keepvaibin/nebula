// SPDX-License-Identifier: GPL-3.0-only
// The on-screen controls on an iPhone or iPad (ios_touch.h), as Android's TouchControlsView lays them out, takes the
// fingers and arranges them; places are in points here (Android's dp), the window's pixels at the host.
#include "ios_touch.h"

#import <GameController/GameController.h>
#import <UIKit/UIKit.h>

#include <SDL3/SDL.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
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
        self.contentMode = UIViewContentModeRedraw;
        _feedback = [[UIImpactFeedbackGenerator alloc] initWithStyle:UIImpactFeedbackStyleLight];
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
    if (self.superview.subviews.lastObject != self) {
        [self.superview bringSubviewToFront:self];
    }
    [self layoutControls];
    [self setNeedsDisplay];
}

- (void)safeAreaInsetsDidChange {
    [super safeAreaInsetsDidChange];
    [self layoutControls];
    [self setNeedsDisplay];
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
    _scale = std::isnan(_layout.size) ? [self startingSize] : _layout.size;
    const CGFloat u = _scale;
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
        // 8 canvas units clear of the game's own buttons.
        const CGFloat aspect = width / height;
        const CGFloat unit = aspect < 4.0 / 3.0 ? width / 608.0 : height / 456.0;
        const CGFloat gap = 8.0 * unit;
        // The file card spans a screen narrower than 16:9 at the top: HOME goes under its foot.
        if (home.x - home.radius < width / 2.0 + 286.0 * unit) {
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
    [self setNeedsDisplay];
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
            [self setNeedsDisplay];
        }
        return;
    }
    _pointerScreen = menu;
    _cornerFoot = foot;
    [self placeHome];
    [self releaseAll];
    [self setNeedsDisplay];
}

- (void)configureSize:(unsigned)size opacity:(unsigned)opacity haptics:(bool)haptics {
    _layout.size = size == 0u ? NAN : std::max(kSizeMin, std::min(kSizeMax, static_cast<float>(size) / 100.0f));
    save_layout(_layoutKey, _layout);
    _opacity = std::max(0.2f, std::min(1.0f, static_cast<float>(opacity) / 100.0f));
    _haptics = haptics;
    [self layoutControls];
    [self reportSettings];
    [self setNeedsDisplay];
}

- (void)resetPlaces {
    std::fill(std::begin(_layout.x), std::end(_layout.x), NAN);
    std::fill(std::begin(_layout.y), std::end(_layout.y), NAN);
    save_layout(_layoutKey, _layout);
    [self layoutControls];
    [self setNeedsDisplay];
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
    [self setNeedsDisplay];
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
    [self setNeedsDisplay];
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
    [self setNeedsDisplay];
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
    NSNumber* const target = [_targets objectForKey:touch];
    if (target == nil) {
        return;
    }
    [_targets removeObjectForKey:touch];
    if (target.intValue == kTargetPointer) {
        [self pointer:2 touch:touch];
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
        [self setNeedsDisplay];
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
    [self setNeedsDisplay];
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
        [self setNeedsDisplay];
        return;
    }
    if (_dragTouch == nil) {
        [_targets setObject:@(kTargetPointer) forKey:touch];
        [self pointer:0 touch:touch];
    }
}

// ---- UIKit's touches -------------------------------------------------------------------------------------------------

- (void)touchesBegan:(NSSet<UITouch*>*)touches withEvent:(UIEvent*)event {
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
    [self touchesEnded:touches withEvent:event];
}

// ---- drawing (TouchControlsView.onDraw) ------------------------------------------------------------------------------

- (CGFloat)alpha:(CGFloat)value {
    return std::max<CGFloat>(0.0, std::min<CGFloat>(1.0, value * _opacity));
}

static UIColor* ink_color(bool dark, CGFloat alpha) {
    return dark ? [UIColor colorWithRed:0x0A / 255.0 green:0x0C / 255.0 blue:0x1C / 255.0 alpha:alpha] : [UIColor colorWithWhite:1.0 alpha:alpha];
}

- (void)drawButton:(const Button&)button held:(bool)held in:(CGContextRef)context {
    const CGFloat r = held ? button.radius * 0.94 : button.radius;
    const CGRect circle = CGRectMake(button.x - r, button.y - r, 2 * r, 2 * r);
    CGContextSetFillColorWithColor(context, ink_color(!held, [self alpha:held ? 0.42 : 0.38]).CGColor);
    CGContextFillEllipseInRect(context, circle);
    CGContextSetStrokeColorWithColor(context, ink_color(false, [self alpha:held ? 0.95 : 0.62]).CGColor);
    CGContextSetLineWidth(context, 1.6);
    CGContextStrokeEllipseInRect(context, circle);
    UIColor* const ink = ink_color(held, [self alpha:0.95]);
    if (button.spin) {
        [self drawSpinX:button.x y:button.y r:r * 0.5 ink:ink in:context];
    } else if (button.home) {
        [self drawHomeX:button.x y:button.y r:r * 0.48 ink:ink in:context];
    } else {
        NSString* const label = @(button.label);
        const CGFloat size = std::min<CGFloat>(20 * _scale, r * (label.length > 1u ? 0.7 : 0.95));
        NSDictionary* const attributes = @{
            NSFontAttributeName : [UIFont systemFontOfSize:size weight:UIFontWeightBold],
            NSForegroundColorAttributeName : ink,
        };
        const CGSize extent = [label sizeWithAttributes:attributes];
        [label drawAtPoint:CGPointMake(button.x - extent.width / 2.0, button.y - extent.height / 2.0) withAttributes:attributes];
    }
}

// Two arrows chasing round a circle: the shake that spins.
- (void)drawSpinX:(CGFloat)x y:(CGFloat)y r:(CGFloat)r ink:(UIColor*)ink in:(CGContextRef)context {
    CGContextSetStrokeColorWithColor(context, ink.CGColor);
    CGContextSetLineWidth(context, std::max<CGFloat>(2.0, r * 0.16));
    CGContextSetLineCap(context, kCGLineCapRound);
    CGContextSetLineJoin(context, kCGLineJoinRound);
    for (int k = 0; k < 2; ++k) {
        const double start = (k * 180.0 + 20.0) * M_PI / 180.0;
        const double end = start + 130.0 * M_PI / 180.0;
        CGContextBeginPath(context);
        CGContextAddArc(context, x, y, r, start, end, 0);
        CGContextStrokePath(context);
        const CGFloat ex = x + r * std::cos(end);
        const CGFloat ey = y + r * std::sin(end);
        const double tangent = end + M_PI / 2.0;
        const CGFloat head = r * 0.42;
        CGContextBeginPath(context);
        CGContextMoveToPoint(context, ex + head * std::cos(tangent + 2.6), ey + head * std::sin(tangent + 2.6));
        CGContextAddLineToPoint(context, ex, ey);
        CGContextAddLineToPoint(context, ex + head * std::cos(tangent - 2.6), ey + head * std::sin(tangent - 2.6));
        CGContextStrokePath(context);
    }
}

- (void)drawHomeX:(CGFloat)x y:(CGFloat)y r:(CGFloat)r ink:(UIColor*)ink in:(CGContextRef)context {
    const CGPoint points[] = {{x, y - r},
                              {x + r, y - r * 0.05},
                              {x + r * 0.68, y - r * 0.05},
                              {x + r * 0.68, y + r * 0.85},
                              {x + r * 0.18, y + r * 0.85},
                              {x + r * 0.18, y + r * 0.3},
                              {x - r * 0.18, y + r * 0.3},
                              {x - r * 0.18, y + r * 0.85},
                              {x - r * 0.68, y + r * 0.85},
                              {x - r * 0.68, y - r * 0.05},
                              {x - r, y - r * 0.05}};
    CGContextSetFillColorWithColor(context, ink.CGColor);
    CGContextBeginPath(context);
    CGContextAddLines(context, points, sizeof(points) / sizeof(points[0]));
    CGContextClosePath(context);
    CGContextFillPath(context);
}

- (void)drawDpadIn:(CGContextRef)context {
    const CGFloat arm = _dpadRadius * 0.38;
    const CGFloat r = _dpadRadius;
    const CGFloat x = _dpadX, y = _dpadY;
    const CGPoint points[] = {{x - arm, y - r}, {x + arm, y - r}, {x + arm, y - arm}, {x + r, y - arm},
                              {x + r, y + arm}, {x + arm, y + arm}, {x + arm, y + r}, {x - arm, y + r},
                              {x - arm, y + arm}, {x - r, y + arm}, {x - r, y - arm}, {x - arm, y - arm}};
    CGMutablePathRef const path = CGPathCreateMutable();
    CGPathAddLines(path, nullptr, points, sizeof(points) / sizeof(points[0]));
    CGPathCloseSubpath(path);
    CGContextSetFillColorWithColor(context, ink_color(true, [self alpha:0.38]).CGColor);
    CGContextAddPath(context, path);
    CGContextFillPath(context);
    CGContextSetStrokeColorWithColor(context, ink_color(false, [self alpha:0.62]).CGColor);
    CGContextSetLineWidth(context, 1.6);
    CGContextAddPath(context, path);
    CGContextStrokePath(context);
    CGPathRelease(path);
    // The held arms, lit.
    CGContextSetFillColorWithColor(context, ink_color(false, [self alpha:0.45]).CGColor);
    const CGFloat inner = arm * 0.82;
    if ((_held & kUp) != 0u) CGContextFillRect(context, CGRectMake(x - inner, y - r + 2, 2 * inner, r - 2 - arm));
    if ((_held & kDown) != 0u) CGContextFillRect(context, CGRectMake(x - inner, y + arm, 2 * inner, r - 2 - arm));
    if ((_held & kLeft) != 0u) CGContextFillRect(context, CGRectMake(x - r + 2, y - inner, r - 2 - arm, 2 * inner));
    if ((_held & kRight) != 0u) CGContextFillRect(context, CGRectMake(x + arm, y - inner, r - 2 - arm, 2 * inner));
}

- (void)drawStickIn:(CGContextRef)context {
    const bool held = _stickTouch != nil && !_arranging;
    const CGFloat bx = held ? _stickBaseX : _stickRestX;
    const CGFloat by = held ? _stickBaseY : _stickRestY;
    const CGRect rim = CGRectMake(bx - _stickRadius, by - _stickRadius, 2 * _stickRadius, 2 * _stickRadius);
    CGContextSetFillColorWithColor(context, ink_color(true, [self alpha:held ? 0.32 : 0.22]).CGColor);
    CGContextFillEllipseInRect(context, rim);
    CGContextSetStrokeColorWithColor(context, ink_color(false, [self alpha:held ? 0.7 : 0.4]).CGColor);
    CGContextSetLineWidth(context, 1.6);
    CGContextStrokeEllipseInRect(context, rim);
    // The knob under the thumb, kept inside the rim.
    CGFloat kx = bx, ky = by;
    if (held) {
        const CGFloat dx = _stickKnobX - bx;
        const CGFloat dy = _stickKnobY - by;
        const CGFloat length = std::hypot(dx, dy);
        const CGFloat k = length > _stickRadius ? _stickRadius / length : 1.0;
        kx = bx + dx * k;
        ky = by + dy * k;
    }
    const CGFloat knob = _stickRadius * 0.44;
    CGContextSetFillColorWithColor(context, ink_color(false, [self alpha:held ? 0.72 : 0.45]).CGColor);
    CGContextFillEllipseInRect(context, CGRectMake(kx - knob, ky - knob, 2 * knob, 2 * knob));
}

- (void)drawRect:(CGRect)rect {
    CGContextRef const context = UIGraphicsGetCurrentContext();
    if (context == nullptr) {
        return;
    }
    if (_arranging) {
        for (const Button& button : _buttons) {
            [self drawButton:button held:false in:context];
        }
        [self drawDpadIn:context];
        [self drawStickIn:context];
        if (_selected >= 0) {
            // The control last taken, ringed in white, as the game marks what it has chosen.
            const CGFloat x = [self itemX:_selected], y = [self itemY:_selected], r = [self itemRadius:_selected] + 6;
            const CGRect ring = CGRectMake(x - r, y - r, 2 * r, 2 * r);
            CGContextSetStrokeColorWithColor(context, [UIColor colorWithWhite:1.0 alpha:70.0 / 255.0].CGColor);
            CGContextSetLineWidth(context, 7);
            CGContextStrokeEllipseInRect(context, ring);
            CGContextSetStrokeColorWithColor(context, [UIColor colorWithWhite:1.0 alpha:(_dragTouch != nil ? 255.0 : 210.0) / 255.0].CGColor);
            CGContextSetLineWidth(context, 2.5);
            CGContextStrokeEllipseInRect(context, ring);
        }
        return;
    }
    if (!_shown) {
        return;
    }
    if (_pointerScreen) {
        [self drawButton:_buttons[kHomeButton] held:(_held & kHome) != 0u in:context];
        return;
    }
    for (const Button& button : _buttons) {
        [self drawButton:button held:(_held & button.bit) != 0u in:context];
    }
    [self drawDpadIn:context];
    [self drawStickIn:context];
}

@end

namespace galaxy::ios {

namespace {
NebulaTouchView* g_view = nil;  // main thread

void on_main(void (^work)(NebulaTouchView* view)) {
    dispatch_async(dispatch_get_main_queue(), ^{
      if (g_view != nil) work(g_view);
    });
}
}  // namespace

void touch_attach(void* sdl_window, const TouchHost& host) {
    SDL_Window* const window = static_cast<SDL_Window*>(sdl_window);
    UIWindow* const uikit = (__bridge UIWindow*)SDL_GetPointerProperty(SDL_GetWindowProperties(window),
                                                                       SDL_PROP_WINDOW_UIKIT_WINDOW_POINTER, nullptr);
    UIView* const root = uikit.rootViewController.view;
    if (root == nil || g_view != nil) {
        return;
    }
    NebulaTouchView* const view = [[NebulaTouchView alloc] initWithFrame:root.bounds];
    view.host = host;
    view.sdlWindow = window;
    view.autoresizingMask = UIViewAutoresizingFlexibleWidth | UIViewAutoresizingFlexibleHeight;
    [root addSubview:view];
    // The renderer adds SDL's Metal view to the same view after this (SDL_Metal_CreateView): the controls stay above it,
    // for the eye (the layer's order) and for the fingers (the subviews').
    view.layer.zPosition = 1000.0;
    dispatch_async(dispatch_get_main_queue(), ^{
      [view.superview bringSubviewToFront:view];
    });
    g_view = view;
    std::fprintf(stderr, "[ios] touch controls over the game's view\n");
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
