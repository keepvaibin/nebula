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

    // GitHub 148: a game step between two reports (Bluetooth bunches them, a catch-up step follows another at once) does
    // not take the pointer off the screen, which would drop a menu press; a remote silent for longer does.
    Motion gaps;
    auto pointing = at_rest();
    pointing.pointer_on = true;
    pointing.pointer_x = 0.3f;
    for (int i = 0; i < 8; ++i) {
        gaps.add(pointing);
        (void)gaps.read(Section::None, frame);
    }
    expect(gaps.read(Section::None, frame).pointer_on, "a read with no new report keeps the pointer");
    bool still_on = true;
    for (int i = 0; i < 30; ++i) {
        still_on = gaps.read(Section::None, frame).pointer_on;
    }
    expect(!still_on, "a remote that stays silent loses the pointer");

    // GitHub 148: in a menu the pointer holds still through an A press, though pressing moves the remote.
    Motion click;
    const auto at = [&](float x, bool a) {
        auto input = at_rest();
        input.pointer_on = true;
        input.pointer_x = x;
        input.buttons.a = a;
        click.add(input);
        return click.read(Section::None, frame, true);
    };
    for (int i = 0; i < 8; ++i) {
        (void)at(0.2f, false);
    }
    expect(at(0.2f, true).pointer_x == 0.2f, "the press is where the pointer was");
    expect(at(0.23f, true).pointer_x == 0.2f, "a shake with A down does not move it");
    const auto released = at(0.17f, false);
    expect(released.pointer_x == 0.2f && !released.buttons.a, "nor the shake of letting go");
    expect(at(0.17f, false).pointer_x == 0.17f, "after the press the pointer is free");
    (void)at(0.2f, true);
    expect(at(0.4f, true).pointer_x == 0.4f, "a drag is a drag");
    expect(at(0.41f, true).pointer_x == 0.41f, "and follows from then on");
    (void)at(0.41f, false);
    // Outside menus nothing is held.
    Motion play;
    auto down = pointing;
    down.buttons.a = true;
    for (int i = 0; i < 8; ++i) {
        play.add(down);
        (void)play.read(Section::None, frame);
    }
    down.pointer_x = 0.31f;
    play.add(down);
    expect(play.read(Section::None, frame).pointer_x == 0.31f, "in play the pointer follows with A down");

    if (failures != 0) {
        return 1;
    }
    std::cout << "wiimote motion checks passed\n";
    return 0;
}
