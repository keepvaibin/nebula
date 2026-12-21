// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The first start's own choice, told once (first_start_note.h, P-364), with a fake host: its frames, and whether each
// shows a picture.
#include "galaxy/first_start_note.h"

#include <cstdio>

namespace {
int failures = 0;
void expect(bool ok, const char* what) {
    if (!ok) {
        std::printf("FAILED: %s\n", what);
        ++failures;
    }
}

// The host's frames: `pictures[i]` whether frame i shows a picture, `chosen_at` the frame the renderer chose at (-1
// never). The frames it tells at.
int told_count(const bool* pictures, int frames, int chosen_at, int* first) {
    galaxy::FirstStartNote note;
    int told = 0;
    *first = -1;
    for (int frame = 0; frame < frames; ++frame) {
        if (frame == chosen_at) {
            note.chosen();
        }
        if (note.tell(pictures[frame])) {
            if (told == 0) {
                *first = frame;
            }
            ++told;
        }
    }
    return told;
}
}  // namespace

int main() {
    bool pictures[600];
    for (int i = 0; i < 600; ++i) {
        pictures[i] = i >= 40;  // the window shows its first picture at frame 40
    }
    int first = 0;
    // Chosen before the first picture (the renderer's start): told at the first picture, once in 600 frames.
    expect(told_count(pictures, 600, 0, &first) == 1 && first == 40, "chosen at the start: told once, at the first picture");
    // Chosen after pictures show: told at the next frame, once.
    expect(told_count(pictures, 600, 100, &first) == 1 && first == 100, "chosen later: told at that frame, once");
    // No choice (a settings file, a discrete GPU, an Apple GPU): never told.
    expect(told_count(pictures, 600, -1, &first) == 0, "no choice: nothing told");
    // A window that never shows a picture: never told.
    bool none[600] = {};
    expect(told_count(none, 600, 0, &first) == 0, "no picture: nothing told");
    // The picture goes and comes back (a minimised window): still once.
    for (int i = 200; i < 260; ++i) {
        pictures[i] = false;
    }
    expect(told_count(pictures, 600, 0, &first) == 1, "a picture gone and back: still once");
    if (failures != 0) {
        std::printf("%d failed\n", failures);
        return 1;
    }
    std::printf("first start note tests passed\n");
    return 0;
}
