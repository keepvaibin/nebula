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
    if (rest.scale_to_100) render.chosen.render_scale = 100u;
    done.frames_off = rest.frames_off;
    done.scale_to_100 = rest.scale_to_100;
    render::derive_engine_fields(render, render::auto_upscaler());
    return done;
}

// ---- DLSS's mode and the choices that bring one another (gold6 playtest, 2026-12-20). One rule for every way a row is
// changed (keys, a controller, the mouse, touch): the rows call these, and so do the tests.

// DLSS's named modes in the order the DLSS MODE row lists them, each by its render scale (render_config.h's exact ratios:
// 67 is 1/1.5, 58 1/1.7, 33 1/3). DLSS has no ultra quality mode: a scale of 77 is a size of the player's own (CUSTOM), run
// with the nearest mode's model (render::detail::nearest_mode).
struct DlssModeName {
    const char* name;
    unsigned scale;
};
inline constexpr std::array<DlssModeName, 5> kDlssModes{
    {{"DLAA", 100u}, {"QUALITY", 67u}, {"BALANCED", 58u}, {"PERFORMANCE", 50u}, {"ULTRA PERFORMANCE", 33u}}};
inline constexpr unsigned kDlssModeCustom = static_cast<unsigned>(kDlssModes.size());
inline constexpr unsigned kDlssQualityScale = 67u;

// The mode a render scale is, or kDlssModeCustom.
[[nodiscard]] constexpr unsigned dlss_mode_of(unsigned scale) noexcept {
    for (unsigned i = 0; i < kDlssModes.size(); ++i) {
        if (kDlssModes[i].scale == scale) return i;
    }
    return kDlssModeCustom;
}
// The named mode one step from `scale` (the list's order, larger scales first): from a size of the player's own, the
// nearest named one that way.
[[nodiscard]] constexpr unsigned dlss_mode_step(unsigned scale, int delta) noexcept {
    const unsigned at = dlss_mode_of(scale);
    if (at != kDlssModeCustom) {
        const int next = static_cast<int>(at) + (delta < 0 ? -1 : delta > 0 ? 1 : 0);
        return kDlssModes[static_cast<unsigned>(std::clamp(next, 0, static_cast<int>(kDlssModes.size()) - 1))].scale;
    }
    if (delta < 0) {  // toward the larger scales
        for (std::size_t i = kDlssModes.size(); i-- > 0;) {
            if (kDlssModes[i].scale > scale) return kDlssModes[i].scale;
        }
        return kDlssModes.front().scale;
    }
    for (const DlssModeName& mode : kDlssModes) {
        if (mode.scale < scale) return mode.scale;
    }
    return kDlssModes.back().scale;
}
// Whether the draft shows DLSS's mode: DLSS chosen (by the player, or with Ray Reconstruction), or AUTO running it.
[[nodiscard]] constexpr bool dlss_mode_shown(const render::RenderConfig& render, const Capabilities& can) noexcept {
    return render.chosen.upscaler == render::UpscalerChoice::Dlss ||
           (render.chosen.upscaler == render::UpscalerChoice::Auto && upscaler_run(render, can) == kEngineDlss);
}

// A change one row made to another row's choice, kept while the menu is open (GraphicsPageHost::link): the rows say it,
// and stepping the first row past its choice undoes it while nothing else changed since. DlssForRr: RAY RECONSTRUCTION
// chose DLSS upscaling (and perhaps its mode, and FSR's frame generation off). RrNeedsDlss: another upscaler than DLSS put
// the denoiser back on AUTO. DlssPinned: a DLSS mode chosen under AUTO made the upscaler DLSS.
enum class GraphicsLinkKind : std::uint8_t { None, DlssForRr, RrNeedsDlss, DlssPinned };
struct GraphicsLink {
    GraphicsLinkKind kind = GraphicsLinkKind::None;
    render::GraphicsChoices before{};
    render::GraphicsChoices after{};
    // Whether it still describes the draft: the player changed nothing since.
    [[nodiscard]] constexpr bool holds(const render::GraphicsChoices& now) const noexcept {
        return kind != GraphicsLinkKind::None && now == after;
    }
};

// The DENOISER row chose `next`. RAY RECONSTRUCTION, where this device lists DLSS upscaling (`dlss_listed`: it runs, or
// its files download) and DLSS would not run, chooses DLSS with it: at the DLSS scale already chosen, a size of the
// player's own kept; else at QUALITY. Frame generation is never turned on; FSR's, which cannot run with DLSS, goes off
// (normalize). Stepping past RAY RECONSTRUCTION while nothing else changed gives the choices back as they were.
inline GraphicsLink choose_denoiser(render::RenderConfig& draft, const Capabilities& can, bool dlss_listed,
                                    render::RtDenoiser next, const GraphicsLink& last) noexcept {
    using render::RtDenoiser;
    if (last.kind == GraphicsLinkKind::DlssForRr && last.holds(draft.chosen) && next != RtDenoiser::RayReconstruction) {
        draft.chosen = last.before;
        draft.chosen.rt_denoiser = next;
        (void)normalize(draft, can);
        return {};
    }
    const render::GraphicsChoices before = draft.chosen;
    draft.chosen.rt_denoiser = next;
    if (next == RtDenoiser::RayReconstruction && before.rt_denoiser != RtDenoiser::RayReconstruction && dlss_listed &&
        upscaler_run(draft, can) != kEngineDlss) {
        if (before.upscaler != render::UpscalerChoice::Dlss) draft.chosen.render_scale = kDlssQualityScale;
        draft.chosen.upscaler = render::UpscalerChoice::Dlss;
        (void)normalize(draft, can);
        return {GraphicsLinkKind::DlssForRr, before, draft.chosen};
    }
    (void)normalize(draft, can);
    return last.holds(draft.chosen) ? last : GraphicsLink{};
}

// The UPSCALING row chose `next`: the player's latest choice stands. Ray Reconstruction chosen with DLSS, which another
// upscaler leaves with nothing to run on, gives way to AUTO (the built-in denoiser then); the upscaler is never put back.
// Stepping back to DLSS while nothing else changed chooses Ray Reconstruction again.
inline GraphicsLink choose_upscaler(render::RenderConfig& draft, const Capabilities& can, render::UpscalerChoice next,
                                    const GraphicsLink& last) noexcept {
    using render::RtDenoiser;
    const render::GraphicsChoices before = draft.chosen;
    const bool dlss_ran = upscaler_run(draft, can) == kEngineDlss;
    draft.chosen.upscaler = next;
    (void)normalize(draft, can);
    const bool dlss_runs = upscaler_run(draft, can) == kEngineDlss;
    if (last.kind == GraphicsLinkKind::RrNeedsDlss && dlss_runs) {
        render::GraphicsChoices was = last.after;
        was.upscaler = draft.chosen.upscaler;
        if (was == draft.chosen) {
            draft.chosen.rt_denoiser = last.before.rt_denoiser;
            (void)normalize(draft, can);
            return {};
        }
    }
    if (before.rt_denoiser == RtDenoiser::RayReconstruction && dlss_ran && !dlss_runs) {
        draft.chosen.rt_denoiser = RtDenoiser::Auto;
        (void)normalize(draft, can);
        return {GraphicsLinkKind::RrNeedsDlss, before, draft.chosen};
    }
    if (last.kind == GraphicsLinkKind::RrNeedsDlss) {
        // Still away from DLSS: the change stays said, from the choices as they are now.
        GraphicsLink kept = last;
        kept.after = draft.chosen;
        return dlss_runs ? GraphicsLink{} : kept;
    }
    return {};
}

// The DLSS MODE row chose a render scale. Under AUTO it makes the upscaler DLSS, so the mode chosen is the one that runs;
// RENDER SCALE is the same value, so the two rows always agree.
inline GraphicsLink choose_dlss_mode(render::RenderConfig& draft, const Capabilities& can, unsigned scale,
                                     const GraphicsLink& last) noexcept {
    const render::GraphicsChoices before = draft.chosen;
    draft.chosen.render_scale = scale;
    if (draft.chosen.upscaler == render::UpscalerChoice::Auto) {
        draft.chosen.upscaler = render::UpscalerChoice::Dlss;
        (void)normalize(draft, can);
        return {GraphicsLinkKind::DlssPinned, before, draft.chosen};
    }
    (void)normalize(draft, can);
    // A mode chosen for a DLSS that Ray Reconstruction brought makes that DLSS the player's own: nothing undoes it then.
    if (last.kind == GraphicsLinkKind::DlssPinned) {
        render::GraphicsChoices was = last.after;
        was.render_scale = draft.chosen.render_scale;
        if (was == draft.chosen) {
            GraphicsLink kept = last;
            kept.after = draft.chosen;
            return kept;
        }
    }
    return {};
}

}  // namespace galaxy::ui
