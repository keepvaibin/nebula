// SPDX-License-Identifier: GPL-3.0-only
#pragma once

// What the host tells the tracer of the stage (render/core/rt_stages.h): the pak's table of each stage's numbers, read
// once before the renderer starts, and the stage the game is playing, each time it names one (svc_game_stage). Builds
// with no tracer (Direct3D 11, Android) keep neither.

#include "galaxy/render/rt/rt_active.h"

#include <string_view>

namespace galaxy::render::rt {

// Where the pak holds the table (nebula-import cook/rt_data.rs STAGES_PATH).
inline constexpr const char* kRtStagesPath = "NebulaData/RtStages.tsv";
// And of the particle effects that are lights (EFFECTS_PATH).
inline constexpr const char* kRtEffectsPath = "NebulaData/RtEffects.tsv";
// And of the surfaces, the suns and the skies (pbr_pack.rs PATH).
inline constexpr const char* kRtSurfacesPath = "NebulaData/Surfaces.npbr";

#if defined(NEBULA_GPU_D3D11) || defined(__ANDROID__)
inline void set_rt_stage_table(std::string_view) noexcept {}
inline void set_rt_effect_table(std::string_view) noexcept {}
inline void set_rt_surfaces(std::string_view) noexcept {}
inline void note_rt_stage(const char*) noexcept {}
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
#endif

}  // namespace galaxy::render::rt
