// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// What the game tells the ray tracer, read from the loaded game module (native/petari/include/Game/Util/RtSignals.h).
// The module exports `nebula_rt_signals`; this finds it, refuses a record of another version, and hands the renderer the
// record, or nothing while the module has none (an older module, no module loaded). The game only writes the record: reading
// it changes nothing in the game.
#pragma once

#include "../../native/petari/include/Game/Util/RtSignals.h"

#include <cstdint>
#include <memory>

namespace galaxy {

// The picture darkens what stands close to a surface itself: the enhanced look's ambient occlusion running, or the traced
// light. The game then leaves out the player's wall shade (ScreenLens::drawsWallShade), which stands in for it. RtSignals.h's
// NEBULA_PICTURE_TAKES_OCCLUSION (review/duo-1 40d88cff0b), the same bit.
#ifdef NEBULA_PICTURE_TAKES_OCCLUSION
inline constexpr std::uint32_t kPictureTakesOcclusion = NEBULA_PICTURE_TAKES_OCCLUSION;
#else
inline constexpr std::uint32_t kPictureTakesOcclusion = 4u;
#endif

// A way to find a symbol of the loaded game module by name; null when it has none. The host already has one for the module
// it loaded (host_main.cpp: GetProcAddress / dlsym on the module's handle); it is the same kind as the mod log's and the
// audio replacements'.
using RtSymbolResolver = void* (*)(const char* name);

// The record from the module `resolve` looks in: bound when the module has `nebula_rt_signals`, and its record is this
// header's version and size. Anything else (no resolver, no export, an export that gives nothing, another version or size):
// not bound, and the answer is false. Binding again replaces the one before.
bool rt_game_bind(RtSymbolResolver resolve);

// The same, finding the module among those the process has loaded: smg_game.dll or smg_game_plain.dll on Windows; on the other
// systems the symbol among all loaded ones, then libsmg_game and libsmg_game_plain by name (only when already loaded: nothing
// is loaded here). False when none is found.
bool rt_game_bind_loaded();

// Tells the game whether ray tracing is drawing this frame, through the module's `nebula_rt_set_tracing`, so draw code can
// leave out what the tracer shows itself (GameLightSignal::tracing). The game uses it for draws only. Nothing happens (no
// error) while no module is bound, and for a module with no such export; a module whose record was refused (another
// version or size) is not bound, so it is never called. While unbound, a call now and then looks for the loaded module, as
// rt_game_signals does. Call it once a frame (any thread; the module reads it with an atomic load).
void rt_game_set_tracing(bool on);
// Tells the game what the picture takes from the frame list itself (RtSignals.h NEBULA_PICTURE_TAKES_* bits): the
// footprints as decals, the screen effects as the lens's record. What it does not take, the game draws in its own form, so
// a look never loses either. As rt_game_set_tracing: nothing while no module is bound, or for a module without the export.
void rt_game_set_picture_takes(std::uint32_t bits);

// Forgets the record (the module is unloaded, or a test ends).
void rt_game_unbind();

// The game's record, or null when none is bound. While unbound, a call now and then looks for the loaded module itself
// (rt_game_bind_loaded), so a renderer that only calls this finds the record once the game has started. The record is the
// game's own memory, written from the game thread: read it whole with rt_game_read from any other thread.
[[nodiscard]] const NebulaRtSignals* rt_game_signals();

// A whole copy of the record as the game last published it, safe from any thread (the sequence number around the copy; a
// few tries while the game is mid-publish). False (`out` then holds nothing to use) when none is bound, none was published yet, or the
// game kept publishing under every try.
// `tries`, when given, takes the tries the read took (its last on a failure).
[[nodiscard]] bool rt_game_read(NebulaRtSignals* out, int* tries = nullptr);

// The record as it stood when the game handed over the frame list of `game_frame` (host_main.cpp svc_submit_frame, on the
// game thread, after its draw published the record): taken there, so the renderer lights a list by the lamps, drop
// shadows and landing cue of the same step. Read live, the record was the one the game thread had reached by the walk:
// in real time the list's step or the next (one in five walks in the owner's Observatory route, gold6), so lamps and
// shadows stood a step off the geometry they were drawn with now and then.
void rt_game_capture(std::uint32_t game_frame);
// That record for `game_frame` (true), else the live one as rt_game_read gives it (`taken` false).
[[nodiscard]] bool rt_game_read_for(std::uint32_t game_frame, NebulaRtSignals* out, bool* taken, int* tries = nullptr);

// The renderer's reads (the render thread alone): rt_game_read_for, and where the game kept publishing under every try, the
// last whole record this read in the same stage (`held` true). Without it one lost read gave the frame the raster's lamps
// and drop shadows for a picture. A record never published, a module gone or another stage has none to hold: false.
class RtSignalsReader {
public:
    [[nodiscard]] bool read(std::uint32_t game_frame, std::uint32_t stage, NebulaRtSignals* out, bool* taken = nullptr, int* tries = nullptr,
                            bool* held = nullptr);

private:
    std::unique_ptr<NebulaRtSignals> last_;
    std::uint32_t stage_ = 0u;
    bool good_ = false;
};

}  // namespace galaxy
