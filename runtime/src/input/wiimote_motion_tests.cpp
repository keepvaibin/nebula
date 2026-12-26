// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
#include "galaxy/input/wiimote_motion.h"

#include <iostream>

namespace {
int failures = 0;

void expect(bool ok, const char* what) {
    if (!ok) {
        std::cerr << "FAILED: " << what << '\n';
        ++failures;
    }
}

galaxy::input::PlayerInput at_rest() {
    galaxy::input::PlayerInput input{};
    input.gravity = {0.0f, 0.0f, 1.0f};
    input.nunchuk_gravity = {0.0f, 0.0f, 1.0f};
    return input;
}

galaxy::input::PlayerInput lost_report() {
    auto input = at_rest();
    input.pointer_on = false;
    return input;
}
}  // namespace

int main() {
    using namespace galaxy::input::wiimote;
    using galaxy::input::tilt::Section;
    // A remote lying still: no spin, the tilt at rest.
    Motion motion;
    MotionFrame frame;
    int spins = 0;
    for (int i = 0; i < 120; ++i) {
        motion.add(at_rest());
        (void)motion.read(Section::None, frame);
        spins += frame.spin_presses + frame.sub_spin_presses;
    }
    expect(spins == 0, "a still remote does not spin");
    expect(frame.lean[2] > 0.99f, "at rest, flat: upright");
    // The same acceleration read for the Star Ball, whose neutral is the remote upright: flat is a full lean forward.
    (void)motion.read(Section::StarBall, frame);
    expect(frame.lean[1] > 0.98f && frame.lean[2] > 0.17f && frame.lean[2] < 0.18f && frame.lean[0] == 0.0f,
           "flat on the Star Ball: leaned far forward");
    expect(frame.sub_lean[2] > 0.99f, "the Nunchuk lies flat in either section");

    // A flick: one spin on the main hand; the Nunchuk, which did not move, none.
    spins = 0;
    int sub_spins = 0;
    for (int i = 0; i < 25; ++i) {
        auto input = at_rest();
        input.gravity = {3.0f, 0.0f, 1.0f};
        motion.add(input);
        (void)motion.read(Section::None, frame);
        spins += frame.spin_presses;
        sub_spins += frame.sub_spin_presses;
    }
    expect(spins == 1, "a flick is one spin");
    expect(sub_spins == 0, "only the hand that moved spins");

    // The sensors' reach holds the tilt.
    Motion limits;
    for (int i = 0; i < 200; ++i) {
        auto input = at_rest();
        input.gravity = {9.0f, 0.0f, 1.0f};
        limits.add(input);
    }
    (void)limits.read(Section::Ray, frame);
    expect(frame.lean[0] <= 3.4f, "the lean stays inside what the sensor can read");

    // The pointer comes on after five good reports, and rides over a short loss.
    Motion pointer;
    bool on = false;
    int reports = 0;
    for (; reports < 20 && !on; ++reports) {
        auto input = at_rest();
        input.pointer_on = true;
        input.pointer_x = 0.5f;
        input.has_roll = input.has_distance = true;
        input.roll_x = 0.0f;
        input.roll_y = 1.0f;
        input.distance = 2.0f;
        pointer.add(input);
        on = pointer.read(Section::None, frame).pointer_on;
    }
    expect(reports == 6, "the pointer comes on after five reports");
    {
        // The remote goes with A held and comes back: nobody presses A until a report says so.
        Motion again;
        auto held = at_rest();
        held.buttons.a = true;
        again.add(held);
        again.restart();
        expect(!again.read(Section::None, frame).buttons.a, "a remote that comes back does not press what it held as it went");
        again.add(held);
        expect(again.read(Section::None, frame).buttons.a, "its first report does");
        // The game's own reset is no reconnection: a button held through it stays down.
        again.reset();
        expect(again.read(Section::None, frame).buttons.a, "the game's reset lets no held button go");
    }
    for (int i = 0; i < 3; ++i) {
        auto lost = at_rest();
        lost.pointer_on = false;
        pointer.add(lost);
    }
    auto back = at_rest();
    back.pointer_on = true;
    back.pointer_x = 0.25f;
    pointer.add(back);
    const auto kept = pointer.read(Section::None, frame);
    expect(kept.pointer_on && kept.pointer_x == 0.25f, "a short loss keeps the pointer");
    expect(!kept.has_roll && !kept.has_distance, "the pointer's measures are its newest report's");
    back.has_roll = back.has_distance = true;
    back.roll_x = 0.6f;
    back.roll_y = 0.8f;
    back.distance = 1.25f;
    pointer.add(back);
    pointer.add(lost_report());
    const auto measured = pointer.read(Section::None, frame);
    expect(measured.has_roll && measured.has_distance && measured.roll_y == 0.8f && measured.distance == 1.25f,
           "a lost report keeps the last measures with the pointer");

    // A press between two reads (P-075): A down in one report and up in the next is down for the next read, once.
    Motion buttons;
    auto pressed = at_rest();
    pressed.buttons.a = true;
    buttons.add(pressed);
    buttons.add(at_rest());
    expect(buttons.read(Section::None, frame).buttons.a, "a press that came and went between two reads is read");
    buttons.add(at_rest());
    expect(!buttons.read(Section::None, frame).buttons.a, "and only once");
    buttons.add(pressed);
    expect(buttons.read(Section::None, frame).buttons.a, "a held button is down");
    buttons.add(pressed);
    expect(buttons.read(Section::None, frame).buttons.a, "and stays down while held");

    // Reports that arrive in bunches (Bluetooth on Linux) leave some frames without one: those frames keep the
    // pointer as it was, on or off; only reports change it.
    Motion bunched;
    for (int i = 0; i < 6; ++i) {
        auto input = at_rest();
        input.pointer_on = true;
        bunched.add(input);
        (void)bunched.read(frame);
    }
    bool stayed_on = true;
    for (int i = 0; i < 3; ++i) {
        stayed_on = bunched.read(frame).pointer_on && stayed_on;
    }
    expect(stayed_on, "frames without a report keep the pointer on");
    // Reports that stop (flat batteries, out of range) take the pointer away within a quarter second.
    bool went_off = false;
    for (int i = 0; i < 20; ++i) {
        went_off = !bunched.read(frame).pointer_on;
    }
    expect(went_off, "reports that stop turn the pointer off");
    Motion idle;
    bool stayed_off = true;
    for (int i = 0; i < 10; ++i) {
        stayed_off = !idle.read(frame).pointer_on && stayed_off;
    }
    expect(stayed_off, "frames without a report do not turn the pointer on");

    if (failures != 0) {
        return 1;
    }
    std::cout << "wiimote motion checks passed\n";
    return 0;
}
