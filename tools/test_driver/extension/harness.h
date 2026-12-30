// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The proof harness's host half (docs/modding/how-tos/testing-a-mod.md): reads the plan the runner
// (tools/lumacore/luma_test.py) wrote, keeps the test clock, drives the controls and menu keys, keeps the pictures
// asked for, and writes facts.jsonl. It offers the game half (tools/test_driver/luma_test, a LumaCore mod) the service
// "harness" (luma_harness.h).
#pragma once

#include <nebula_host_extension.h>

#include <cstdint>
#include <string>

namespace harness {

// `plan`: the plan file (LUMA_HARNESS_PLAN); without start this is not a harness run and every call below does nothing.
// `log` writes a line to the host's log; `quit` ends the run (the sound file closed first). False and a logged reason
// when the plan cannot be read: the run then ends at once.
bool start(const NebulaHostForExtension* host, const std::string& plan, void (*log)(const std::string&), void (*quit)());
[[nodiscard]] bool on();
// Waits for the threads harness 1.2 thread_start made (the process is ending).
void join_threads();

// Game thread, once a game frame, before its controls.
void frame(std::uint64_t game_frames);
// Game thread: the input the plan holds now.
void controls(std::uint64_t game_frames, NebulaExtensionControls* out);
// The plan's own controllers and mouse (0: it has no `controller` or `mouse` step, the machine's are played), and the
// motor of player 2's.
std::uint32_t devices(std::uint64_t game_frames, NebulaExtensionDevices* out);
void pad_motor(std::uint32_t controller, std::uint8_t strength);
// Render thread: the file for a picture the plan asks for at this present, or null.
const char* picture_path(std::uint64_t game_frame, std::uint32_t kind);
// Game thread, as the game writes game frame `game_frame`'s list: the plan's `paths` (NEBULA_EXT_PATHS_*, the groups
// on the new path in `new_groups`), the same at every frame.
std::uint32_t render_paths(std::uint64_t game_frame, std::uint32_t* new_groups);
// Any thread: a line of the host's log ("<tag> <text>").
void log_line(const char* tag, const char* text);
// Game thread: the harness's service for mods, or null.
const void* service(const char* name, std::uint32_t major, std::uint32_t minor);
// After start: the plan's controls are a controller's (`device pad`).
[[nodiscard]] bool as_pad();
// After start: the plan keeps the host's clocks (`time real`): the game steps in real time, the display paces the
// pictures, and frame numbers in the plan are game steps as they come. Without it the run takes fixed steps.
[[nodiscard]] bool real_time();
// Whether a step of the plan keeps a picture.
[[nodiscard]] bool takes_pictures();
bool takes_between();  // a step photographs a picture between two steps of the game
// Game thread: the controller's motor strength at a change (the fact input.motor).
void motor(std::uint8_t strength);
// Game thread: the setup is not done yet (frame 0 not fixed), so a menu the boot hid stays hidden: the setup's save and
// stage sequences run only while the scene goes, which an open menu holds.
[[nodiscard]] bool holds_menus();

}  // namespace harness
