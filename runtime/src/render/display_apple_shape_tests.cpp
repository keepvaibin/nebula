// What svc.display's Metal pictures and Apple windows work out without a screen (galaxy/render/display_apple_shape.h).
#include "galaxy/render/display_apple_shape.h"

#include <cmath>
#include <iostream>

using namespace galaxy::display::apple;

namespace {
int failures = 0;
void check(bool good, const char* what) {
    if (!good) {
        ++failures;
        std::cerr << "FAIL: " << what << '\n';
    }
}
bool near(double a, double b) { return std::abs(a - b) < 1e-4; }
}  // namespace

int main() {
    // Placement.
    check(fit_picture({1920, 1080}, {0, 0}) == Placed{0, 0, 1920, 1080}, "no shape fills the surface");
    check(fit_picture({1920, 1080}, {1280, 720}) == Placed{0, 0, 1920, 1080}, "one shape fills the surface");
    check(fit_picture({1920, 1080}, {640, 480}) == Placed{240, 0, 1440, 1080}, "bars at the sides");
    check(fit_picture({1024, 1366}, {16, 9}) == Placed{0, 395, 1024, 576}, "bars above and below");
    check(fit_picture({0, 100}, {16, 9}) == Placed{0, 0, 0, 100}, "no surface, no picture");
    check(fit_picture({100, 1}, {1, 100}).width == 1u, "a picture is at least a pixel");

    // Scale.
    check(scene_size({1280, 720}, 1.0f, 16384) == Size{1280, 720}, "scale one is the picture");
    check(scene_size({1280, 720}, 0.5f, 16384) == Size{640, 360}, "half");
    check(scene_size({1280, 720}, 2.0f, 16384) == Size{2560, 1440}, "twice");
    check(scene_size({1280, 720}, 0.0f, 16384) == Size{1280, 720}, "no scale asked is one");
    check(scene_size({1280, 720}, 99.0f, 16384) == scene_size({1280, 720}, LUMA_DISPLAY_SCALE_MOST, 16384), "the service's most");
    check(scene_size({3840, 2160}, 2.0f, 4096) == Size{4096, 2304}, "the device's most, in the picture's shape");
    check(scene_size({1, 1}, 0.25f, 16384) == Size{1, 1}, "never nothing");

    // Drawables.
    {
        DrawableGate gate;
        const std::uint64_t first = gate.take(0), second = gate.take(0);
        check(first != 0u && second != 0u && first != second, "two pictures at once");
        check(!gate.free(0) && gate.take(0) == 0u, "not a third");
        gate.presented(first);
        check(gate.free(0), "one shown, one free");
        const std::uint64_t third = gate.take(0);
        check(third != 0u && third != second, "another takes its place");
        gate.presented(first);
        check(gate.take(0) == 0u, "a picture is let go of once");
        gate.done(second, 1000);
        check(!gate.free(1000 + DrawableGate::kSilentMs - 1), "done is not yet shown");
        check(gate.free(1000 + DrawableGate::kSilentMs), "a system that never says frees it after a while");
        check(gate.free(1u << 30), "and it stays free");
        gate.presented(0);
        check(gate.take(1u << 30) != 0u && gate.take(1u << 30) == 0u, "a picture never done is never given up");
    }

    // Windows.
    {
        Points p = window_points({1280, 720}, 2.0, {1440, 900});
        check(p.width == 640 && p.height == 360, "points of a retina screen");
        check(pixels_of(p, 2.0) == Size{1280, 720}, "and back");
        p = window_points({3000, 1000}, 1.0, {1500, 900});
        check(p.width == 1500 && p.height == 500, "made smaller to the room's width");
        p = window_points({1000, 3000}, 1.0, {1500, 900});
        check(p.width == 300 && p.height == 900, "and to its height");
        p = window_points({800, 600}, 0.0, {0, 0});
        check(p.width == 800 && p.height == 600, "no scale, no room: as asked");
    }

    // Events.
    {
        const Place in = pointer_place(100, 50, {200, 200});
        check(near(in.x, 0.5) && near(in.y, 0.25) && in.inside, "a place inside");
        const Place out = pointer_place(-20, 220, {200, 200});
        check(near(out.x, -0.1) && near(out.y, 1.1) && !out.inside, "and outside");
        check(!pointer_place(1, 1, {0, 0}).inside, "no view");
        check(mouse_button(0) == LUMA_DISPLAY_BUTTON_PRIMARY && mouse_button(1) == LUMA_DISPLAY_BUTTON_SECONDARY &&
                  mouse_button(2) == LUMA_DISPLAY_BUTTON_MIDDLE && mouse_button(3) == LUMA_DISPLAY_BUTTON_BACK &&
                  mouse_button(4) == LUMA_DISPLAY_BUTTON_FORWARD && mouse_button(7) == 0u && mouse_button(-1) == 0u,
              "buttons");
        check(pen_buttons(1) == 0u && pen_buttons(2) == LUMA_DISPLAY_BUTTON_SECONDARY &&
                  pen_buttons(7) == (LUMA_DISPLAY_BUTTON_SECONDARY | LUMA_DISPLAY_BUTTON_MIDDLE),
              "the pen's side buttons, not its tip");
        const Wheel line = wheel_notches(1.0, 2.0, false);
        check(near(line.x, -1.0) && near(line.y, 2.0), "a wheel's lines, right and up more");
        check(near(wheel_notches(0.0, -5.0, true).y, -0.5), "a trackpad's points");
    }

    // Screens.
    check(orientation(1920, 1080, 0) == LUMA_DISPLAY_LANDSCAPE && orientation(1080, 1920, 90) == LUMA_DISPLAY_PORTRAIT &&
              orientation(1920, 1080, 180) == LUMA_DISPLAY_LANDSCAPE_FLIPPED &&
              orientation(1080, 1920, 270) == LUMA_DISPLAY_PORTRAIT_FLIPPED,
          "orientations");
    const std::uint8_t a[2] = {1, 2}, b[2] = {2, 1};
    check(screen_id(a, 2) == screen_id(a, 2) && screen_id(a, 2) != screen_id(b, 2) && screen_id(a, 0) != 0u, "screen ids");

    if (failures == 0) std::cout << "display apple shape: all pass\n";
    return failures == 0 ? 0 : 1;
}
