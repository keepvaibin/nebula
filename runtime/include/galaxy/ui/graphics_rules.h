// SPDX-License-Identifier: GPL-3.0-only
#pragma once

// Which graphics choices go together, in one place: the GRAPHICS page's rows, Apply and the tests all ask here. A choice
// this device cannot run keeps its value, and its row says what runs instead and why; only two choices that contradict each
// other are changed (normalize), and the player sees which.

#include "galaxy/render/render_config.h"

#include <algorithm>
#include <array>

namespace galaxy::ui {

// Whether this device and this build run something, and if not, why (a phrase of the menu's). It has no default, so a
// Capabilities that leaves one out does not compile.
struct Offer {
    bool runs;
    const char* why;
    constexpr Offer(bool runs_, const char* why_) noexcept : runs(runs_), why(why_) {}
};

struct Capabilities {
    Offer enhanced;
    Offer ray_traced;
    Offer path_traced;  // RtPreset::PathTraced: the renderer path traces (render::path_traced_runs)
    std::array<Offer, 7> upscalers;  // by RenderConfig::upscaler; Off is always offered
    Offer ray_reconstruction;
    Offer dlss_frames;
    Offer fsr_frames;
    Offer reflex;
    Offer present_fast;
    // Whose low latency the REFLEX row drives when it is not Reflex: galaxy::math::LatencyVendor's AntiLag2 or XeLL (Off
    // and On alone: neither has Boost); 0 (None) or Reflex: NVIDIA's.
    std::uint8_t latency_vendor = 0;
};

inline constexpr unsigned kEngineFsr1 = 1u, kEngineFsr3 = 2u, kEngineDlss = 3u, kEngineXess = 4u, kEngineSgsr2 = 5u,
                          kEngineMetalFx = 6u;

// A temporal upscaler whose depth and motion AMD's frame generation reads.
[[nodiscard]] constexpr bool feeds_fsr_frames(unsigned engine) noexcept {
    return engine == kEngineFsr3 || engine == kEngineXess || engine == kEngineSgsr2;
}

// What UpscalerChoice::Auto runs: never FSR 1; SGSR 2 only where a scene is not traced.
[[nodiscard]] constexpr unsigned best_upscaler(const Capabilities& can, bool traced) noexcept {
    for (const unsigned engine : {kEngineDlss, kEngineMetalFx, kEngineFsr3, kEngineSgsr2, kEngineXess}) {
        if (engine == kEngineSgsr2 && traced) continue;
        if (can.upscalers[engine].runs) return engine;
    }
    return 0u;
}

// What runs for the upscaler chosen: itself, or the next one at the same scale.
[[nodiscard]] constexpr unsigned upscaler_run(const render::RenderConfig& render, const Capabilities& can) noexcept {
    using render::UpscalerChoice;
    const bool traced = render.chosen.look == render::Look::RayTraced && can.ray_traced.runs;
    if (render.chosen.upscaler == UpscalerChoice::Off) return 0u;
    if (render.chosen.upscaler != UpscalerChoice::Auto) {
        const unsigned engine = render::engine_upscaler(render.chosen.upscaler, 0u);
        if (can.upscalers[engine].runs && !(engine == kEngineSgsr2 && traced)) return engine;
        if (engine == kEngineFsr1) return 0u;
    }
    return best_upscaler(can, traced);
}

[[nodiscard]] constexpr render::Look look_run(const render::RenderConfig& render, const Capabilities& can) noexcept {
    if (render.chosen.look == render::Look::RayTraced && can.ray_traced.runs) return render::Look::RayTraced;
    if (render.chosen.look != render::Look::Original && can.enhanced.runs) return render::Look::Enhanced;
    return render::Look::Original;
}

// Null where the choice runs; else the reason its row shows.
[[nodiscard]] constexpr const char* denoiser_needs(const render::RenderConfig& render, const Capabilities& can) noexcept {
    if (render.chosen.rt_denoiser != render::RtDenoiser::RayReconstruction) return nullptr;
    if (!can.ray_reconstruction.runs) return can.ray_reconstruction.why;
    return upscaler_run(render, can) == kEngineDlss ? nullptr : "NEEDS DLSS";
}
[[nodiscard]] constexpr const char* frames_need(const render::RenderConfig& render, const Capabilities& can) noexcept {
    switch (render.chosen.frame_generation) {
    case render::FrameGeneration::Off: return nullptr;
    case render::FrameGeneration::Dlss:
        if (!can.dlss_frames.runs) return can.dlss_frames.why;
        return upscaler_run(render, can) == kEngineDlss ? nullptr : "NEEDS DLSS";
    case render::FrameGeneration::Fsr:
        if (!can.fsr_frames.runs) return can.fsr_frames.why;
        return feeds_fsr_frames(upscaler_run(render, can)) ? nullptr : "NEEDS FSR 3, XESS OR SGSR 2";
    }
    return nullptr;
}
// Reflex stays on while NVIDIA generates frames.
[[nodiscard]] constexpr bool reflex_held_on(const render::RenderConfig& render, const Capabilities& can) noexcept {
    return render.chosen.frame_generation == render::FrameGeneration::Dlss && frames_need(render, can) == nullptr;
}

// What normalize changed, for the rows to say.
struct Normalized {
    bool frames_off = false;     // FSR's frame generation with DLSS
    bool scale_to_100 = false;   // above the output's size with an upscaler
    bool upscaler_auto = false;  // SGSR 2 with a ray traced scene
    [[nodiscard]] constexpr bool any() const noexcept { return frames_off || scale_to_100 || upscaler_auto; }
};

// Choices that contradict each other, whatever the device: the later rule sees what the earlier left.
[[nodiscard]] constexpr Normalized contradictions(const render::GraphicsChoices& chosen, unsigned running) noexcept {
    Normalized out;
    out.upscaler_auto = chosen.look == render::Look::RayTraced && chosen.upscaler == render::UpscalerChoice::Sgsr2;
    out.frames_off = chosen.frame_generation == render::FrameGeneration::Fsr && running == kEngineDlss;
    out.scale_to_100 = chosen.upscaler != render::UpscalerChoice::Off && chosen.render_scale > 100u;
    return out;
}
inline Normalized normalize(render::RenderConfig& render, const Capabilities& can) noexcept {
    Normalized done;
    if (contradictions(render.chosen, 0u).upscaler_auto) {
        render.chosen.upscaler = render::UpscalerChoice::Auto;
        done.upscaler_auto = true;
    }
    const Normalized rest = contradictions(render.chosen, upscaler_run(render, can));
    if (rest.frames_off) render.chosen.frame_generation = render::FrameGeneration::Off;
    // An exact height stands in for the scale (RENDER SCALE sets one or the other).
    if (rest.scale_to_100 || (render.chosen.upscaler == render::UpscalerChoice::Off && render.internal_height != 0u)) render.chosen.render_scale = 100u;
    done.frames_off = rest.frames_off;
    done.scale_to_100 = rest.scale_to_100;
    render::derive_engine_fields(render, render::auto_upscaler());
    return done;
}

}  // namespace galaxy::ui
