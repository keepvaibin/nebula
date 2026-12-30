// The arithmetic of svc.display's windows on Windows (galaxy/render/display_windows_win32.h): places, styles, edges and
// what a window message is as an event. No window is made.
#include "galaxy/render/display_windows_win32.h"

#include <iostream>

namespace {

using namespace galaxy::display;

int failures = 0;
void check(bool good, const char* what) {
    if (!good) {
        ++failures;
        std::cerr << "FAIL: " << what << '\n';
    }
}

bool is(Size got, long width, long height) { return got.width == width && got.height == height; }

void sizes() {
    check(is(fit_picture({640, 360}, {1920, 1040}), 640, 360), "a picture with room keeps its size");
    check(is(fit_picture({3840, 2160}, {1920, 1040}), 1849, 1040), "too tall for the room: smaller in its own shape");
    check(is(fit_picture({3000, 500}, {1000, 1000}), 1000, 167), "too wide for the room");
    check(is(fit_picture({1, 100000}, {100000, 100000}), 64, 8192), "a window's least and most");
    check(is(fit_picture({640, 360}, {0, 0}), 64, 64), "no room at all: the least window");
}

void screens() {
    check(orientation_of(1920, 1080, 0u) == LUMA_DISPLAY_LANDSCAPE, "landscape");
    check(orientation_of(1080, 1920, 1u) == LUMA_DISPLAY_PORTRAIT, "turned a quarter");
    check(orientation_of(1920, 1080, 2u) == LUMA_DISPLAY_LANDSCAPE_FLIPPED, "upside down");
    check(orientation_of(1080, 1920, 3u) == LUMA_DISPLAY_PORTRAIT_FLIPPED, "turned the other way");
    check(orientation_of(1080, 1920, 0u) == LUMA_DISPLAY_PORTRAIT, "a panel that is tall as made");
    check(screen_id(L"\\\\?\\DISPLAY#ABC#1") == screen_id(L"\\\\?\\display#abc#1"), "an id does not follow the path's case");
    check(screen_id(L"\\\\.\\DISPLAY1") != screen_id(L"\\\\.\\DISPLAY2"), "two screens, two ids");
    check(screen_id(L"") != 0u, "never 0");
}

void styles() {
    const WindowStyle plain = window_style(NEBULA_OUTPUT_WINDOW, 0u, false, false);
    check((plain.style & WS_CAPTION) == WS_CAPTION && (plain.style & WS_THICKFRAME) == 0u, "a fixed window has no sizing frame");
    check((plain.extended & WS_EX_APPWINDOW) != 0u && (plain.extended & (WS_EX_TOPMOST | WS_EX_NOACTIVATE)) == 0u, "and is ordinary");
    check((window_style(NEBULA_OUTPUT_WINDOW, NEBULA_OUTPUT_RESIZABLE, false, false).style & WS_THICKFRAME) != 0u, "resizable");
    check((window_style(NEBULA_OUTPUT_WINDOW, NEBULA_OUTPUT_BORDERLESS | NEBULA_OUTPUT_RESIZABLE, false, false).style & WS_CAPTION) == 0u,
          "borderless has no title bar");
    check((window_style(NEBULA_OUTPUT_WINDOW, NEBULA_OUTPUT_ON_TOP, false, false).extended & WS_EX_TOPMOST) != 0u, "on top");
    check((window_style(NEBULA_OUTPUT_SECONDARY, 0u, false, false).style & (WS_CAPTION | WS_THICKFRAME)) == 0u,
          "a second screen is filled");
    const WindowStyle hidden = window_style(NEBULA_OUTPUT_WINDOW, NEBULA_OUTPUT_ON_TOP, true, false);
    check(hidden.extended == (WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE), "a hidden run's window is never seen or in front");
    check((window_style(NEBULA_OUTPUT_WINDOW, 0u, false, true).extended & WS_EX_NOACTIVATE) != 0u, "a no-focus run");
}

void edges() {
    const Size client{800, 600};
    check(edge_hit(2, 2, client, 6) == HTTOPLEFT && edge_hit(798, 598, client, 6) == HTBOTTOMRIGHT, "corners");
    check(edge_hit(400, 2, client, 6) == HTTOP && edge_hit(2, 300, client, 6) == HTLEFT, "edges");
    check(edge_hit(400, 300, client, 6) == HTCLIENT, "the middle is the display's");
}

void events() {
    const Place middle = place_of(400.0f, 150.0f, {800, 600});
    check(middle.x == 0.5f && middle.y == 0.25f && middle.inside, "a place in the picture");
    const Place past = place_of(-5.0f, 900.0f, {800, 600});
    check(past.x == 0.0f && past.y == 1.0f && !past.inside, "outside: held to the edge and said so");
    check(!place_of(1.0f, 1.0f, {0, 0}).inside, "no picture");

    check(button_of(WM_LBUTTONDOWN, 0).button == LUMA_DISPLAY_BUTTON_PRIMARY && button_of(WM_LBUTTONDOWN, 0).down, "left down");
    check(button_of(WM_RBUTTONUP, 0).button == LUMA_DISPLAY_BUTTON_SECONDARY && !button_of(WM_RBUTTONUP, 0).down, "right up");
    check(button_of(WM_MBUTTONDOWN, 0).button == LUMA_DISPLAY_BUTTON_MIDDLE, "middle");
    check(button_of(WM_XBUTTONDOWN, MAKEWPARAM(0, XBUTTON1)).button == LUMA_DISPLAY_BUTTON_BACK, "side button 1 is back");
    check(button_of(WM_XBUTTONUP, MAKEWPARAM(0, XBUTTON2)).button == LUMA_DISPLAY_BUTTON_FORWARD, "side button 2 is forward");
    check(button_of(WM_MOUSEMOVE, 0).button == 0u, "a move is no button");

    const NebulaOutputEvent up = wheel_event(WM_MOUSEWHEEL, MAKEWPARAM(0, static_cast<WORD>(2 * WHEEL_DELTA)), middle);
    check(up.kind == LUMA_DISPLAY_EVENT_MOUSE_WHEEL && up.wheel_y == 2.0f && up.wheel_x == 0.0f, "two notches up");
    const NebulaOutputEvent left = wheel_event(WM_MOUSEHWHEEL, MAKEWPARAM(0, static_cast<WORD>(-60)), middle);
    check(left.wheel_x == -0.5f && left.wheel_y == 0.0f, "half a notch left");

    PointerReport finger;
    finger.id = 7u;
    finger.at = middle;
    finger.pressure = 0.5f;
    NebulaOutputEvent out{};
    check(!pointer_report_event(finger, false, out), "a finger that neither touches nor did says nothing");
    finger.contact = true;
    check(pointer_report_event(finger, false, out) && out.kind == LUMA_DISPLAY_EVENT_TOUCH_DOWN && out.finger == 7u &&
              out.pressure == 0.5f && (out.flags & NEBULA_OUTPUT_POINTER_DOWN) != 0u,
          "a finger down");
    check(pointer_report_event(finger, true, out) && out.kind == LUMA_DISPLAY_EVENT_TOUCH_MOVE, "and on");
    finger.cancelled = true;
    check(pointer_report_event(finger, true, out) && out.kind == LUMA_DISPLAY_EVENT_TOUCH_UP &&
              (out.flags & NEBULA_OUTPUT_POINTER_CANCELLED) != 0u && out.pressure == 0.0f,
          "taken away");

    PointerReport pen;
    pen.pen = true;
    pen.at = middle;
    pen.in_reach = true;
    pen.secondary = true;
    pen.eraser = true;
    check(pointer_report_event(pen, false, out) && out.kind == NEBULA_OUTPUT_EVENT_PEN_HOVER &&
              out.flags == (NEBULA_OUTPUT_POINTER_INSIDE | NEBULA_OUTPUT_POINTER_ERASER) &&
              out.buttons == LUMA_DISPLAY_BUTTON_SECONDARY,
          "a pen over it, its eraser end and barrel button");
    pen.in_reach = false;
    check(pointer_report_event(pen, false, out) && (out.flags & NEBULA_OUTPUT_POINTER_INSIDE) == 0u, "and away");
    pen.contact = true;
    check(pointer_report_event(pen, false, out) && out.kind == LUMA_DISPLAY_EVENT_PEN_DOWN, "pen down");
    pen.contact = false;
    check(pointer_report_event(pen, true, out) && out.kind == LUMA_DISPLAY_EVENT_PEN_UP, "pen up");
}

void registry() {
    check(!is_display_window(reinterpret_cast<HWND>(1)) && !cursor_on_display(), "no display, no window is one");
}

}  // namespace

int main() {
    registry();
    sizes();
    screens();
    styles();
    edges();
    events();
    if (failures == 0) {
        std::cout << "display windows: all passed\n";
    }
    return failures == 0 ? 0 : 1;
}
