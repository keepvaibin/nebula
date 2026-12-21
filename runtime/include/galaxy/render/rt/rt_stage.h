// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
#pragma once

// What the host tells the tracer of the stage (render/core/rt_stages.h): the pak's table of each stage's numbers, read
// once before the renderer starts, and the stage the game is playing, each time it names one (svc_game_stage). Builds
// with no tracer (Direct3D 11, Android) keep neither.

#include "galaxy/render/rt/rt_active.h"

#include <cstdint>
#include <string_view>

namespace galaxy::render::rt {

// Where the pak holds the table (nebula-import cook/rt_data.rs STAGES_PATH).
inline constexpr const char* kRtStagesPath = "NebulaData/RtStages.tsv";
// And of the particle effects that are lights (EFFECTS_PATH).
inline constexpr const char* kRtEffectsPath = "NebulaData/RtEffects.tsv";
// And of the surfaces, the suns and the skies (pbr_pack.rs PATH).
inline constexpr const char* kRtSurfacesPath = "NebulaData/Surfaces.npbr";

// Ray tracing asked for and the raster still shown (the readiness of a start, rt_glue.cpp): what a menu shows as being
// prepared, and why. `requested` the setting on a device that traces; `active` the tracer draws the frames; `waiting_for`
// the RtWait bits while requested and not active (0: nothing waited for); `passes_left` the tracer's passes not yet made
// (being made, or left for the next time out of play: kRtWaitPassesLater, Direct3D 12 in play). Any thread, the render
// thread's last frame.
enum RtWait : std::uint32_t {
    kRtWaitPasses = 1u,       // the tracer's passes are being made (beside the frames)
    kRtWaitPassesLater = 2u,  // passes the cache does not hold, made at the next scene load (nothing compiled in play)
    kRtWaitForms = 4u,        // the raster's visibility forms queued for the tracer are being made
};
struct RtReadiness {
    bool requested = false;
    bool active = false;
    std::uint32_t waiting_for = 0u;
    std::uint32_t passes_left = 0u;
};
#if defined(NEBULA_GPU_D3D11) || defined(__ANDROID__)
inline void set_rt_stage_table(std::string_view) noexcept {}
inline void set_rt_effect_table(std::string_view) noexcept {}
inline void set_rt_surfaces(std::string_view) noexcept {}
inline void note_rt_stage(const char*) noexcept {}
inline bool rt_start_hold_active() noexcept { return false; }
inline void note_rt_start_hold(bool) noexcept {}
inline std::uint32_t rt_pipelines_made() noexcept { return 0u; }
inline RtReadiness rt_readiness() noexcept { return {}; }
inline void note_rt_readiness(const RtReadiness&) noexcept {}
#else
// The pak's table's text (empty: a pak without one; every stage keeps the defaults). Before the renderer starts.
void set_rt_stage_table(std::string_view text);
// The pak's table of the particle effects that are lights (empty: none is). Before the renderer starts.
void set_rt_effect_table(std::string_view text);
// The pak's section of surfaces and suns, its bytes (empty: none; each draw goes by its own words and each stage's sun
// by the game's lights). Before the renderer starts.
void set_rt_surfaces(std::string_view bytes);
// The stage the game plays now, by its name (null or empty: none). Any thread.
void note_rt_stage(const char* name) noexcept;
// Whether the renderer is holding a hidden test's start for the tracer's pipelines (RenderCore::rt_hold_for_start: the
// game thread waits on purpose, a cold shader cache some seconds): a watchdog's frame gap meanwhile is that wait, not a
// hang. Any thread.
[[nodiscard]] bool rt_start_hold_active() noexcept;
// Set and cleared by the renderer around that wait.
void note_rt_start_hold(bool holding) noexcept;
// The tracer's pipelines its start's threads have made so far (rt_shaders.h g_rt_pipelines_made): while the hold lasts,
// a watchdog's evidence that the wait moves. A hold whose count has stood still for a watchdog's own limit is a hang;
// the renderer ends one itself after kRtStartStillMost (60 s). Any thread.
[[nodiscard]] std::uint32_t rt_pipelines_made() noexcept;
[[nodiscard]] RtReadiness rt_readiness() noexcept;
void note_rt_readiness(const RtReadiness& readiness) noexcept;  // the renderer, each frame
#endif

}  // namespace galaxy::render::rt
