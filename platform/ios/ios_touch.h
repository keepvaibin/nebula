// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The on-screen Wii Remote and Nunchuk on an iPhone or iPad (ios_touch.mm): Android's TouchControlsView, its layout,
// its fingers and its arranging, as a transparent UIKit view over the game's Metal view. Unlike Android, where the
// game owns the window's only surface and the controls are drawn into its frame (render/touch_overlay.h), iOS
// composites a view above the layer, so the controls draw themselves. Every touch comes to the view, as every touch
// comes to Android's: a finger on a control presses it, the first finger on the stick's side floats the stick, any
// other finger is the pointer (handed to the host as Android's nativePointer); hidden, every finger is the pointer.
#pragma once

#include <cstdint>
#include <string>

namespace galaxy::ios {

// The host's side, as GameActivity's native calls (host_window_sdl.cpp). Places are in the window's pixels.
struct TouchHost {
    void (*controls)(std::uint32_t buttons, float stick_x, float stick_y);  // sdl_host.h TouchButton bits; up positive
    void (*pointer)(int action, std::uint64_t id, float x, float y);       // 0 down, 1 moved, 2 up, 3 cancelled
    bool (*menu_context)();                                                // a pointer screen
    bool (*title_screen)();
    bool (*touch_target)(float x, float y);  // a finger there grabs something: it points
    float (*corner_buttons_foot)();          // how far down the game's corner buttons reach; negative: none
    void (*settings)(unsigned size_percent, unsigned opacity_percent, bool haptics);  // General's rows for this shape
    void (*arranging_done)();
};

// The controls for the SDL window (an SDL_Window*), once, on the main thread. They go into SDL's Metal view
// (touch_metal_view_made), the view controller's view from then on: SDL takes its first view out of the window then.
void touch_attach(void* sdl_window, const TouchHost& host);
// SDL_Metal_CreateView made `metal_view` (an SDL_MetalView, a UIView): the controls are its last subview. Any thread.
void touch_metal_view_made(void* metal_view);

// From any thread; each is carried out on the main thread.
void touch_shown(bool shown);         // the controls wanted (the input mode, no controller in hand, no menu open)
void touch_sync_menu_context();       // the game went to or from a pointer screen or the title, or its corner buttons moved
void touch_configure(unsigned size_percent, unsigned opacity_percent, bool haptics);  // General's rows
void touch_reset_places();
void touch_start_arranging();
void touch_finish_arranging(bool save);
void touch_reset_arranged();

// A test run's finger on a control (ios_host.mm NEBULA_IOS_TEST_PAD "touch-a" and the like): the control named (a, b,
// z, c, shake, minus, plus, home, one, two, up, down, left, right) held a fifth of a second, as a thumb would; "tap" a
// finger on the picture off the controls (the pointer).
// With NEBULA_IOS_TEST_PAD set, also: "arrange" and "arrange-done" (every control shown, as the ARRANGE row does), and
// "hit-<control>" (a control above, or stick, dpad): logs the view UIKit's hit test gives a finger at its centre.
bool touch_test_press(const std::string& name);

}  // namespace galaxy::ios
