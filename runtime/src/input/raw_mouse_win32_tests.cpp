// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
#include "galaxy/input/raw_mouse_win32.h"
#include "galaxy/windows_api.h"
#include <array>
#include <cstring>
#include <iostream>
#include <stdexcept>
int main() {
    using galaxy::host::decode_native_raw_mouse;
    const auto check = [](bool value) { if (!value) throw std::runtime_error("raw packet invariant"); };
    RAWINPUT input{};
    input.header.dwType = RIM_TYPEMOUSE; input.header.dwSize = sizeof(input); input.header.wParam = RIM_INPUT;
    input.data.mouse.lLastX = -123456; input.data.mouse.lLastY = 789012;
    std::array<std::byte, sizeof(input) + 1> bytes{};
    const auto packet = [&] {
        std::memcpy(bytes.data() + 1, &input, sizeof(input));
        return std::span<const std::byte>(bytes).subspan(1);
    };
    auto sample = decode_native_raw_mouse(packet());
    check(sample && !sample->absolute && sample->motion.x == -123456 && sample->motion.y == 789012 && sample->motion.moved);
    for (std::size_t i = 0; i < offsetof(RAWINPUT, data) + sizeof(RAWMOUSE); ++i)
        check(!decode_native_raw_mouse(packet().first(i)));
    input.header.dwSize = sizeof(input) + 1; check(!decode_native_raw_mouse(packet()));
    input.header.dwSize = sizeof(RAWINPUTHEADER); check(!decode_native_raw_mouse(packet()));
    input.header.dwSize = sizeof(input); input.header.dwType = RIM_TYPEKEYBOARD; check(!decode_native_raw_mouse(packet()));
    input.header.dwType = RIM_TYPEMOUSE; input.header.wParam = RIM_INPUTSINK; check(!decode_native_raw_mouse(packet()));
    input.header.wParam = RIM_INPUT; input.data.mouse.usFlags = MOUSE_MOVE_ABSOLUTE | MOUSE_VIRTUAL_DESKTOP;
    input.data.mouse.lLastX = 32768; input.data.mouse.lLastY = 65535;
    sample = decode_native_raw_mouse(packet());
    check(sample && sample->absolute && sample->virtual_desktop && sample->x == 32768 && sample->y == 65535 &&
          !sample->motion.moved);
    // P-076: an absolute device's motion is the difference of its positions in desktop pixels; none for the first.
    galaxy::input::AbsoluteMouseTracker tracker;
    auto step = tracker.step(0, 0, 1921, 1081);
    check(!step.moved && step.x == 0 && step.y == 0);
    step = tracker.step(65535, 32768, 1921, 1081);
    check(step.moved && step.x == 1920 && step.y == 540);
    step = tracker.step(65535, 32768, 1921, 1081);
    check(!step.moved);
    step = tracker.step(32768, 0, 1921, 1081);
    check(step.moved && step.x == -960 && step.y == -540);
    tracker.clear();
    check(!tracker.step(0, 0, 1921, 1081).moved);
    std::cout << "Native relative packet exact; unaligned/truncated/type/size/background guarded; absolute positions as "
                 "pixel motion\n";
}
