// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
#include "galaxy/ui/settings_graphics_page.h"
#include "galaxy/math/latency_policy.h"
#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdio>
#include <utility>

namespace galaxy::ui {
using namespace galaxy::render;

namespace {

constexpr const char* kUpscalers[] = {"OFF", "FSR 1", "FSR 3", "DLSS", "XESS", "SGSR 2", "METALFX"};

// A row's change to the choices: the rules settled, and the fields the renderers read with them.
void settle(RenderConfig& draft, const GraphicsPageState& state) { (void)normalize(draft, state.can); }

// RENDER SCALE's steps. Above the internal resolution only without an upscaler; with DLSS only its five modes and DLAA.
std::vector<unsigned> scale_steps(const RenderConfig& render) {
    if (render.upscaler == kEngineDlss) {
        std::vector<unsigned> modes(render::kDlssModeScales.begin(), render::kDlssModeScales.end());
        modes.push_back(100u);  // DLAA
        return modes;
    }
    std::vector<unsigned> steps(kRenderScaleSteps.begin(), kRenderScaleSteps.end());
    if (render.chosen.upscaler == UpscalerChoice::Off) steps.insert(steps.end(), {125u, 150u, 200u});
    return steps;
}

// The value one step from `now` among ordered `steps`: from between two of them, to the nearer one that way.
unsigned next_step(const std::vector<unsigned>& steps, unsigned now, int delta) {
    if (delta < 0) {
        const auto above = std::lower_bound(steps.begin(), steps.end(), now);
        return above == steps.begin() ? steps.front() : *(above - 1);
    }
    const auto above = std::upper_bound(steps.begin(), steps.end(), now);
    return above == steps.end() ? std::max(now, steps.back()) : *above;
}

}  // namespace

std::vector<SettingsRow> graphics_page(const RenderConfig& render, const GraphicsPageHost& host) {
    const GraphicsPageState state = host.query(render);
    std::vector<SettingsRow> rows;
    char text[96]{};
    rows.push_back(button_row("PRESET", {"NORMAL", "PERFORMANCE"},
                              [device = state.device](RenderConfig& draft, unsigned button) {
                                  button == 0u ? apply_normal_preset(draft, device) : apply_performance_preset(draft);
                              },
                              "PERFORMANCE LOWERS THE RESOLUTION AND TURNS OFF OPTIONAL EFFECTS FOR A STEADY FRAME RATE. NORMAL "
                              "PUTS THOSE SETTINGS BACK TO THE DEFAULTS FOR THIS DEVICE"));
    const bool traced = look_run(render, state.can) == Look::RayTraced;
    rows.push_back({"PICTURE", {}, nullptr, {}, true});
    {
        static constexpr const char* kLooks[] = {"ORIGINAL", "ENHANCED", "RAY TRACED"};
        static constexpr const char* kHelp[] = {
            "THE ORIGINAL LIGHTING AND MATERIALS, AT ANY RESOLUTION",
            "ADDS HIGHLIGHTS, SOFT SKY LIGHT AND SHINIER METALS",
            "RAY-TRACED LIGHTING, SHADOWS, REFLECTIONS AND WATER, AT A LOWER FRAME RATE"};
        const Look look = render.chosen.look;
        const Offer& offer = look == Look::RayTraced ? state.can.ray_traced : state.can.enhanced;
        std::string value = kLooks[static_cast<std::size_t>(look)];
        if (look != Look::Original && !offer.runs) value += std::string(" (") + offer.why + ")";
        // A look this device cannot show is not stepped to; the row says what it would need.
        std::string help = kHelp[static_cast<std::size_t>(look)];
        if (!state.can.enhanced.runs) {
            help += std::string(". ENHANCED: ") + state.can.enhanced.why;
        }
        if (!state.can.ray_traced.runs) {
            help += std::string(". RAY TRACED: ") + state.can.ray_traced.why;
        }
        rows.push_back({"LOOK", std::move(value),
                        [&host](RenderConfig& draft, int delta) {
                            const GraphicsPageState now = host.query(draft);
                            std::vector<Look> offered{Look::Original};
                            if (now.can.enhanced.runs) offered.push_back(Look::Enhanced);
                            if (now.can.ray_traced.runs) offered.push_back(Look::RayTraced);
                            unsigned index = 0u;
                            for (std::size_t i = 0; i < offered.size(); ++i) {
                                if (offered[i] <= draft.chosen.look) index = static_cast<unsigned>(i);
                            }
                            draft.chosen.look = offered[settings_step(index, static_cast<unsigned>(offered.size()), delta)];
                            settle(draft, now);
                        },
                        std::move(help)});
    }
    if (traced) {
        // Low to Ultra, then Custom: the player's own six levels, as they were last set (kept while a named preset is
        // chosen). The six parts follow at once under it, always the same rows, so the focus stays where it is.
        static constexpr const char* kPresets[] = {"LOW", "MEDIUM", "HIGH", "ULTRA", "CUSTOM"};
        static constexpr unsigned kPresetSteps = kRtNamedPresets + 1u;
        const auto preset_at = [](const GraphicsChoices& chosen) {
            return std::min(static_cast<unsigned>(chosen.rt_preset), kPresetSteps - 1u);
        };
        rows.push_back({"RAY TRACING PRESET", kPresets[preset_at(render.chosen)],
                        [&host, preset_at](RenderConfig& draft, int delta) {
                            draft.chosen.rt_preset = static_cast<RtPreset>(settings_step(preset_at(draft.chosen), kPresetSteps, delta));
                            settle(draft, host.query(draft));
                        },
                        // While the applied ray tracing gets ready the raster look stays on screen; the row says why.
                        std::string("HIGHER PRESETS TRACE MORE LIGHT AND LOWER THE FRAME RATE. CHANGING A PART BELOW MAKES IT CUSTOM") +
                            (state.rt_start == RtStart::Preparing ? ". RAY TRACING IS BEING PREPARED AND STARTS BY ITSELF"
                             : state.rt_start == RtStart::NextLoad
                                 ? ". RAY TRACING STARTS AT THE NEXT AREA LOAD. PLAY NEVER WAITS FOR ITS SHADERS"
                                 : "")});
        // Each part's own level (kRtParts' order). One changed makes the preset Custom from the levels shown, the other
        // five kept; a step past the ends changes nothing, and so does not make it Custom either.
        static constexpr const char* kLevels[kRtPartLevels] = {"OFF", "LOW", "MEDIUM", "HIGH", "ULTRA"};
        static constexpr const char* kParts[kRtParts] = {"  SUN SHADOWS", "  LOCAL AND EMISSIVE LIGHTS", "  SKY AND INDIRECT LIGHTING",
                                                         "  REFLECTIONS", "  WATER, GLASS AND CRYSTALS", "  VOLUMETRICS"};
        static constexpr const char* kPartHelp[kRtParts] = {
            "SHADOWS FROM THE SUN WITH SOFT EDGES",
            "LAMPS, FIRE, STARS AND GLOWING OBJECTS LIGHT AND SHADOW WHAT IS AROUND THEM",
            "SKY LIGHT AND LIGHT BOUNCING OFF SURFACES SOFTLY FILL SHADED AREAS",
            "TRACED REFLECTIONS ON METAL, WATER AND POLISHED FLOORS",
            "WAVES, REFRACTION AND CLEAR DEPTHS IN WATER, GLASS, ICE AND CRYSTALS",
            "LIGHT SHAFTS THROUGH HAZE, SPOTLIGHT BEAMS AND GLOW UNDER WATER"};
        const RtLevels levels = rt_levels_chosen(render.chosen);
        for (unsigned p = 0; p < kRtParts; ++p) {
            rows.push_back({kParts[p], kLevels[std::min<unsigned>(levels[p], kRtPartLevels - 1u)],
                            [&host, p](RenderConfig& draft, int delta) {
                                const unsigned now = rt_levels_chosen(draft.chosen)[p];
                                const unsigned next = settings_step(now, kRtPartLevels, delta);
                                if (next == now) return;
                                set_rt_part_level(draft.chosen, p, next);
                                settle(draft, host.query(draft));
                            },
                            kPartHelp[p]});
        }
        // What cleans the traced light's noise. A choice this device does not run says why, and steps from there. Ray
        // Reconstruction whose files are missing on an RTX GPU is offered for download; AUTO, which would run it with DLSS
        // upscaling, says the built-in denoiser runs instead and how to get it, never leaving it missing unsaid.
        static constexpr const char* kDenoisers[] = {"AUTO", "RAY RECONSTRUCTION", "BUILT-IN"};
        std::string value = kDenoisers[static_cast<std::size_t>(render.chosen.rt_denoiser)];
        std::string help = "REMOVES NOISE FROM RAY TRACING. AUTO USES DLSS RAY RECONSTRUCTION WITH DLSS UPSCALING AND THE "
                           "BUILT-IN DENOISER OTHERWISE";
        if (!state.can.built_in_denoiser) help = "METALFX REMOVES THE NOISE FROM RAY TRACING ON THIS DEVICE";
        const bool rr_waits = !state.can.ray_reconstruction.runs && state.rr_download;
        if (rr_waits && render.chosen.rt_denoiser == RtDenoiser::RayReconstruction) {
            value += state.dlss_downloaded ? " (AFTER RESTART)" : " (DOWNLOAD)";
        } else if (rr_waits && render.chosen.rt_denoiser == RtDenoiser::Auto && upscaler_run(render, state.can) == kEngineDlss) {
            value += " (BUILT-IN)";
            help += state.dlss_downloaded ? ". RAY RECONSTRUCTION STARTS AFTER A RESTART"
                                          : ". RAY RECONSTRUCTION NEEDS ITS DLSS FILES. CHOOSE IT TO DOWNLOAD THEM";
        } else if (const char* needs = denoiser_needs(render, state.can)) {
            value += std::string(" (") + needs + ")";
            // A Ray Reconstruction asked for without DLSS (a file of an older version, or DLSS chosen away from by hand).
            if (render.chosen.rt_denoiser == RtDenoiser::RayReconstruction && state.can.ray_reconstruction.runs) {
                help += ". THE BUILT-IN DENOISER RUNS UNTIL UPSCALING IS DLSS";
            }
        } else if (render.chosen.rt_denoiser == RtDenoiser::Auto) {
            // What AUTO comes to with this draft.
            const unsigned engine = upscaler_run(render, state.can);
            if (engine == kEngineDlss && state.can.ray_reconstruction.runs) {
                value += " (RAY RECONSTRUCTION)";
            } else {
                value += engine == kEngineMetalFx && state.can.metalfx_denoiser ? " (METALFX)" : " (BUILT-IN)";
            }
        }
        // What choosing it did to another row, while nothing else changed since.
        if (host.link.kind == GraphicsLinkKind::DlssForRr && host.link.holds(render.chosen)) {
            std::string said = "DLSS UPSCALING IS ON FOR RAY RECONSTRUCTION";
            if (host.link.before.frame_generation == FrameGeneration::Fsr && render.chosen.frame_generation == FrameGeneration::Off) {
                said += ". FSR FRAME GENERATION IS OFF WITH DLSS";
            }
            help = said + ". " + help;
        }
        rows.push_back({"  DENOISER", std::move(value),
                        [&host](RenderConfig& draft, int delta) {
                            const GraphicsPageState now = host.query(draft);
                            std::vector<RtDenoiser> offered{RtDenoiser::Auto};
                            if (now.can.ray_reconstruction.runs || now.rr_download) offered.push_back(RtDenoiser::RayReconstruction);
                            offered.push_back(RtDenoiser::BuiltIn);  // normalize takes it back where it never loads
                            unsigned index = 0u;
                            for (std::size_t i = 0; i < offered.size(); ++i) {
                                if (offered[i] <= draft.chosen.rt_denoiser) index = static_cast<unsigned>(i);
                            }
                            const RtDenoiser next = offered[settings_step(index, static_cast<unsigned>(offered.size()), delta)];
                            if (next == draft.chosen.rt_denoiser) return;
                            const bool dlss_listed = std::find(now.upscalers.begin(), now.upscalers.end(), kEngineDlss) != now.upscalers.end();
                            host.link = choose_denoiser(draft, now.can, dlss_listed, next, host.link);
                            normalize_interpolation(draft, host.query(draft).frame_rates);
                        },
                        std::move(help)});
        // The mark under the player to judge a landing, in RenderConfig::ray_tracing_landing_shadow's order.
        static constexpr const char* kLanding[3] = {"OFF", "AIRBORNE", "CLASSIC"};
        rows.push_back({"  LANDING SHADOW", kLanding[std::min(render.ray_tracing_landing_shadow, 2u)],
                        [](RenderConfig& draft, int delta) {
                            draft.ray_tracing_landing_shadow =
                                settings_step(std::min(draft.ray_tracing_landing_shadow, 2u), 3u, delta);
                        },
                        "SHOWS A SHADOW UNDER THE PLAYER IN THE AIR TO HELP WITH LANDINGS. CLASSIC ALWAYS SHOWS IT, LIKE THE "
                        "ORIGINAL GAME"});
    }
    rows.push_back({"RESOLUTION", {}, nullptr, {}, true});
    const unsigned running = upscaler_run(render, state.can);
    {
        const UpscalerChoice choice = render.chosen.upscaler;
        const unsigned engine = engine_upscaler(choice, running);
        // What the renderer drew the last scene with, once it has drawn one by these settings, not what it was expected to.
        const unsigned shown = state.upscaler_start == UpscalerStart::Running && state.upscaler_seen < std::size(kUpscalers)
                                   ? state.upscaler_seen : running;
        std::string value;
        if (choice == UpscalerChoice::Auto) {
            value = "AUTO";
            value.append(" (").append(kUpscalers[shown]).append(")");
        } else if (choice == UpscalerChoice::Dlss && !state.dlss_supported && state.can.upscalers[kEngineDlss].why == nullptr) {
            value = state.dlss_installed ? "DLSS (AFTER RESTART)" : "DLSS (DOWNLOAD)";
        } else if (choice == UpscalerChoice::Xess && !state.xess_supported && state.can.upscalers[kEngineXess].why == nullptr) {
            value = state.xess_installed ? "XESS (AFTER RESTART)" : "XESS (DOWNLOAD)";
        } else if (shown != engine) {
            // What runs in its place, at the same scale, and why.
            const char* why = state.can.upscalers[engine].why;
            value = std::string(kUpscalers[shown]) + " (" + kUpscalers[engine] + ": " + (why != nullptr ? why : "NOT HERE") + ")";
        } else {
            value = kUpscalers[engine];
        }
        if (state.upscaler_start == UpscalerStart::Failed) value += " (NOT RUNNING)";
        rows.push_back({"UPSCALING", std::move(value),
                        [&host](RenderConfig& draft, int delta) {
                            const GraphicsPageState now = host.query(draft);
                            std::vector<UpscalerChoice> offered{UpscalerChoice::Auto};
                            for (const unsigned listed : now.upscalers) {
                                // SGSR 2 has no part in a traced picture.
                                if (listed == kEngineSgsr2 && draft.chosen.look == Look::RayTraced) continue;
                                if (listed != kEngineMetalFx && metalfx_alone_cleans(draft, now.can)) continue;
                                offered.push_back(upscaler_choice(listed));
                            }
                            unsigned index = 0u;
                            for (std::size_t i = 0; i < offered.size(); ++i) {
                                if (offered[i] == draft.chosen.upscaler) index = static_cast<unsigned>(i);
                            }
                            const UpscalerChoice next = offered[settings_step(index, static_cast<unsigned>(offered.size()), delta)];
                            if (next == draft.chosen.upscaler) return;
                            host.link = choose_upscaler(draft, now.can, next, host.link);
                            normalize_interpolation(draft, host.query(draft).frame_rates);
                        },
                        std::string(host.link.kind == GraphicsLinkKind::RrNeedsDlss && host.link.holds(render.chosen)
                                        ? "RAY RECONSTRUCTION NEEDS DLSS. THE DENOISER IS BACK ON AUTO. "
                                    : host.link.kind == GraphicsLinkKind::DlssForRr && host.link.holds(render.chosen)
                                        ? "DLSS UPSCALING IS ON FOR RAY RECONSTRUCTION. "
                                        : "") +
                            "RENDERS FEWER PIXELS AND REBUILDS A SHARP IMAGE. AUTO PICKS THE BEST ONE FOR THIS DEVICE" +
                            (state.upscaler_start == UpscalerStart::Preparing ? ". THE UPSCALER IS BEING PREPARED AND STARTS BY ITSELF"
                             : state.upscaler_start == UpscalerStart::Failed  ? ". THE UPSCALER COULD NOT START. ANOTHER ONE MAY RUN HERE"
                                                                              : "")});
    }
    if (dlss_mode_shown(render, state.can)) {
        // DLSS's mode, right under UPSCALING while DLSS is chosen or AUTO runs it: the same value as RENDER SCALE (one
        // setting, two rows), named. Always DLAA or one of DLSS's five modes: a scale that is none (a config.ini's 100) runs at
        // the nearest mode, and the row names that mode and its scale, never the one asked for.
        const unsigned scale = render.chosen.render_scale;
        const unsigned mode = dlss_mode_of(scale, render.chosen.dlaa);
        std::string value = kDlssModes[mode].name;
        std::snprintf(text, sizeof(text), " (%u%%)", kDlssModes[mode].scale);
        value += text;
        std::string help = kDlssModes[mode].scale == 100u ? "DLAA DRAWS EVERY PIXEL AND USES DLSS ONLY TO SMOOTH THE EDGES"
                                                         : "HOW MANY PIXELS DLSS DRAWS BEFORE IT REBUILDS THE PICTURE. FEWER RUN FASTER";
        if (host.link.kind == GraphicsLinkKind::DlssPinned && host.link.holds(render.chosen)) {
            help = "UPSCALING IS NOW DLSS INSTEAD OF AUTO. " + help;
        } else if (render.chosen.upscaler == UpscalerChoice::Auto) {
            help += ". AUTO RUNS DLSS ON THIS DEVICE. CHOOSING A MODE SETS UPSCALING TO DLSS";
        }
        const unsigned runs_at = render_scale_run(scale, kEngineDlss, render.chosen.dlaa);
        if (runs_at != scale) {
            std::snprintf(text, sizeof(text), ". DLSS RUNS AT %u%%", runs_at);
            help += text;
        }
        if (state.output_size.first != 0u && state.output_size.second != 0u) {
            // The three sizes: what is drawn, what DLSS makes (the internal resolution), what the screen shows.
            std::snprintf(text, sizeof(text), ". DRAWS %uX%u, DLSS MAKES %uX%u", state.sizes.scene.first, state.sizes.scene.second,
                          state.sizes.target.first, state.sizes.target.second);
            help += text;
            if (state.sizes.target != state.output_size) {
                std::snprintf(text, sizeof(text), ". SHOWN AT %uX%u", state.output_size.first, state.output_size.second);
                help += text;
            }
        }
        // Never said to run when it does not: why not, and what runs (UPSCALING names it).
        if (!state.dlss_supported && state.can.upscalers[kEngineDlss].why == nullptr) {
            help += state.dlss_installed ? ". DLSS STARTS AFTER A RESTART" : ". DLSS NEEDS TO BE DOWNLOADED FIRST";
        } else if (upscaler_run(render, state.can) != kEngineDlss) {
            const char* why = state.can.upscalers[kEngineDlss].why;
            help += std::string(". DLSS DOES NOT RUN HERE: ") + (why != nullptr ? why : "NOT HERE");
        } else if (state.upscaler_start == UpscalerStart::Preparing) {
            help += ". DLSS IS BEING PREPARED AND STARTS BY ITSELF";
        } else if (state.upscaler_start == UpscalerStart::Failed) {
            help += ". DLSS COULD NOT START";
        }
        rows.push_back({"  DLSS MODE", std::move(value),
                        [&host](RenderConfig& draft, int delta) {
                            const unsigned next = dlss_mode_step(draft.chosen.render_scale, draft.chosen.dlaa, delta);
                            if (next == draft.chosen.render_scale && draft.chosen.dlaa == (next == 100u)) return;
                            const GraphicsPageState now = host.query(draft);
                            host.link = choose_dlss_mode(draft, now.can, next, host.link);
                            normalize_interpolation(draft, host.query(draft).frame_rates);
                        },
                        std::move(help)});
    }
    {
        // Two settings that stand apart: the resolution the picture is made at, and the part of it the 3D is drawn at.
        // Both say the sizes the device gives them.
        const bool sized = state.output_size.first != 0u && state.output_size.second != 0u;
        const auto [width, height] = state.sizes.target;
        const std::string name = render.internal_height == 0u ? std::string("NATIVE") : std::to_string(render.internal_height) + "P";
        if (sized) {
            std::snprintf(text, sizeof(text), "%s (%uX%u)", name.c_str(), width, height);
        } else {
            std::snprintf(text, sizeof(text), "%s", name.c_str());
        }
        rows.push_back({"INTERNAL RESOLUTION", text,
                        [&host](RenderConfig& draft, int delta) {
                            static const std::vector<unsigned> kSteps(kInternalHeightSteps.begin(), kInternalHeightSteps.end());
                            draft.internal_height = next_step(kSteps, normalized_internal_height(draft.internal_height), delta);
                            settle(draft, host.query(draft));
                        },
                        "THE RESOLUTION THE PICTURE IS MADE AT BEFORE IT IS FITTED TO THE SCREEN. NATIVE IS THE SCREEN'S OWN"});
        rows.push_back({"HUD RESOLUTION", render.hud_resolution == HudResolution::Internal ? "INTERNAL" : "DISPLAY",
                        [](RenderConfig& draft, int) {
                            draft.hud_resolution = draft.hud_resolution == HudResolution::Internal ? HudResolution::Display
                                                                                                   : HudResolution::Internal;
                        },
                        "INTERNAL DRAWS THE COUNTERS AND TEXT OF PLAY AT THE INTERNAL RESOLUTION, WHICH RUNS FASTER ON SLOW DEVICES"});
        const unsigned scale = render.chosen.render_scale;
        if (sized) {
            std::snprintf(text, sizeof(text), "%u%% (%uP -> %uP)", scale, height, state.sizes.scene.second);
        } else {
            std::snprintf(text, sizeof(text), "%u%%", scale);
        }
        rows.push_back({"RENDER SCALE", text,
                        [&host](RenderConfig& draft, int delta) {
                            draft.chosen.render_scale = next_step(scale_steps(draft), draft.chosen.render_scale, delta);
                            draft.chosen.dlaa = draft.upscaler == kEngineDlss && draft.chosen.render_scale == 100u;
                            settle(draft, host.query(draft));
                        },
                        "THE PART OF THE INTERNAL RESOLUTION THE 3D SCENE IS DRAWN AT. HIGHER LOOKS SHARPER, LOWER RUNS FASTER"});
    }
    if (state.dynamic_resolution_offered) {
        rows.push_back({"DYNAMIC RESOLUTION", render.dynamic_resolution ? "ON" : "OFF",
                        [](RenderConfig& draft, int) { draft.dynamic_resolution = !draft.dynamic_resolution; },
                        "LOWERS THE RESOLUTION WHEN THE FRAME RATE DROPS AND RAISES IT AGAIN WHEN IT RECOVERS"});
    }
    {
        static constexpr const char* kShown[] = {"ORIGINAL", "AUTO", "UNRESTRICTED"};
        // With ray tracing Original draws past the console's distance all the same (console_draw_distance): the help says so.
        const bool kept_by_tracing = render.draw_distance == DrawDistance::Original && render.chosen.look == Look::RayTraced;
        rows.push_back({"DRAW DISTANCE", kShown[static_cast<unsigned>(render.draw_distance)],
                        [](RenderConfig& draft, int delta) {
                            draft.draw_distance = static_cast<DrawDistance>(
                                (static_cast<int>(draft.draw_distance) + (delta < 0 ? 2 : 1)) % 3);
                        },
                        kept_by_tracing ? "RAY TRACING ALWAYS DRAWS DISTANT SCENERY, SO THAT ITS SHADOWS AND REFLECTIONS STAY COMPLETE"
                               : "ORIGINAL DRAWS AS FAR AS THE WII DID. AUTO ADDS DISTANT SCENERY AND DRAWS LESS OF IT WHEN THE FRAME RATE DROPS, AND UNRESTRICTED ALWAYS DRAWS ALL OF IT"});
    }
    std::snprintf(text, sizeof(text), "%u%%", std::min(render.sharpness, 100u));
    rows.push_back({"SHARPENING", text,
                    [](RenderConfig& draft, int delta) {
                        draft.sharpness = static_cast<unsigned>(
                            std::clamp(static_cast<int>(std::min(draft.sharpness, 100u)) + delta * 10, 0, 100));
                    },
                    "CONTRAST-ADAPTIVE SHARPENING OF THE FINAL IMAGE"});
    rows.back().slider_steps = 10u;
    rows.back().slider_at = static_cast<std::uint16_t>(std::min(render.sharpness, 100u) / 10u);
    // A temporal upscaler antialiases the scene itself: anti-aliasing and MSAA have no part in its picture (the
    // renderers skip both under it), so their rows go while it runs.
    const bool temporal = state.temporal_upscaling;
    if (!temporal) {
        std::string value = state.anti_aliasing_text;
        if (const std::size_t colon = value.find(": "); colon != std::string::npos) value.erase(0, colon + 2u);
        rows.push_back({"ANTI-ALIASING", value,
                        [](RenderConfig& draft, int delta) { draft.aa_mode = settings_step(std::min(draft.aa_mode, 2u), 3u, delta); },
                        "SMOOTHS EDGES. AUTO SKIPS IT WHEN THE IMAGE IS ALREADY SUPERSAMPLED"});
    }
    if (!temporal && (render.aa_mode == 1u || render.aa_mode == 2u)) {
        static constexpr const char* kQuality[] = {"LOW", "MEDIUM", "HIGH", "ULTRA"};
        rows.push_back({"SMAA QUALITY", kQuality[std::min(render.smaa_quality, 3u)],
                        [](RenderConfig& draft, int delta) {
                            draft.smaa_quality = settings_step(std::min(draft.smaa_quality, 3u), 4u, delta);
                        },
                        "HIGHER FINDS MORE EDGES"});
    }
    // The traced look: the renderers take no MSAA and no screen-space occlusion under it (the tracer reads the scene's
    // single-sample depth, and its sky and bounce light is the occlusion), so those rows go while it runs.
    // MSAA up to the samples the renderer's scene target takes (P-087): the row shows the count that runs. None: no row.
    const unsigned most_samples = std::bit_floor(std::clamp(state.msaa_max_samples, 1u, 8u));
    if (!temporal && !traced && most_samples > 1u) {
        const unsigned samples = std::bit_floor(std::clamp(render.msaa_samples, 1u, most_samples));
        const std::string value = samples <= 1u ? "OFF" : std::to_string(samples) + "X";
        rows.push_back({"MSAA", value,
                        [most_samples](RenderConfig& draft, int delta) {
                            const unsigned index = static_cast<unsigned>(
                                std::countr_zero(std::bit_floor(std::clamp(draft.msaa_samples, 1u, most_samples))));
                            const unsigned steps = static_cast<unsigned>(std::countr_zero(most_samples)) + 1u;
                            draft.msaa_samples = 1u << settings_step(index, steps, delta);
                        },
                        "SMOOTHS THE EDGES OF 3D MODELS. COSTS GPU TIME"});
    }

    rows.push_back({"FRAME RATE", {}, nullptr, {}, true});
    // What runs, not what was saved: a frame generation saved on another renderer shows as what this one does (P-009).
    const Interpolation mode = interpolation_acting(render, state.frame_rates);
    // A display no faster than the game's step rate offers nothing between: no row with one choice.
    if (interpolation_modes(state.frame_rates).size() > 1u || mode != Interpolation::kOff) {
        std::string value = mode == Interpolation::kOff      ? "OFF"
                            : mode == Interpolation::kNative ? "NATIVE"
                            : mode == Interpolation::kFsrGeneration ? "FSR FRAME GENERATION"
                                                             : "DLSS FRAME GENERATION";
        if (mode == Interpolation::kFrameGeneration && !state.frame_rates.generated_supported) {
            // Its files are installed and load at the next start, or (an older DLSS folder) still to download.
            value += state.dlss_frames_download && !state.dlss_downloaded ? " (DOWNLOAD)" : " (AFTER RESTART)";
        } else if (mode == Interpolation::kFrameGeneration || mode == Interpolation::kFsrGeneration) {
            if (const char* needs = frames_need(render, state.can)) value += std::string(" (") + needs + ")";
        }
        // Nebula's own frames with no display clock to time them by (Linux before its clock runs, I-005).
        if (mode == Interpolation::kNative && state.frame_rates.display_clock_missing) {
            value += " (NOT SYNCHRONIZED)";
        }
        rows.push_back({"INTERPOLATION", value,
                        [&host](RenderConfig& draft, int delta) {
                            const FrameRateCaps caps = host.query(draft).frame_rates;
                            const auto modes = interpolation_modes(caps);
                            const Interpolation current = interpolation_acting(draft, caps);
                            std::size_t index = 0u;
                            for (std::size_t i = 0; i < modes.size(); ++i) {
                                if (modes[i] == current) index = i;
                            }
                            const Interpolation next = modes[settings_step(static_cast<unsigned>(index),
                                                                           static_cast<unsigned>(modes.size()), delta)];
                            if (next == current) return;
                            // Interpolation starts at the display's own rate.
                            draft.max_fps = next == Interpolation::kOff ? static_cast<float>(kStepRate) : 0.0f;
                            const GraphicsPageState now = host.query(draft);
                            // NVIDIA's frames need DLSS; AMD's a temporal upscaler: its own, else another this machine runs.
                            if (next == Interpolation::kFrameGeneration) {
                                draft.chosen.upscaler = UpscalerChoice::Dlss;
                            } else if (next == Interpolation::kFsrGeneration && !feeds_fsr_frames(upscaler_run(draft, now.can))) {
                                for (const unsigned upscaler : {kEngineFsr3, kEngineSgsr2, kEngineXess}) {
                                    if (upscaler == kEngineSgsr2 && draft.chosen.look == Look::RayTraced) continue;
                                    if (now.can.upscalers[upscaler].runs) {
                                        draft.chosen.upscaler = upscaler_choice(upscaler);
                                        break;
                                    }
                                }
                            }
                            set_frame_generation(draft, next == Interpolation::kFrameGeneration ? FrameGeneration::Dlss
                                                        : next == Interpolation::kFsrGeneration ? FrameGeneration::Fsr
                                                                                                : FrameGeneration::Off);
                            settle(draft, now);
                            normalize_interpolation(draft, host.query(draft).frame_rates);
                        },
                        mode == Interpolation::kOff ? "THE GAME RUNS AT " + std::to_string(kStepRate) + ". INTERPOLATION ADDS FRAMES BETWEEN"
                        : mode == Interpolation::kNative
                            ? std::string("NEBULA ADDS FRAMES BASED ON THE GAME'S MOTION")
                        : mode == Interpolation::kFsrGeneration
                            ? "AMD FSR GENERATES ONE FRAME BETWEEN EACH PAIR OF REAL FRAMES"
                            : "NVIDIA DLSS GENERATES FRAMES BETWEEN THE REAL FRAMES"});
    }
    const double measured = state.measured_fps;
    char now[48]{};
    std::snprintf(now, sizeof(now), "SHOWING %.1f FPS", measured);
    if (mode == Interpolation::kOff) {
        // 0 is the display's rate, which no faster than the step is the step's.
        const unsigned rate = frame_rate_target(render.max_fps);
        rows.push_back({"FRAME RATE LIMIT", std::to_string(rate != 0u && rate <= kHalfStepRate ? kHalfStepRate : kStepRate) + " FPS",
                        [](RenderConfig& draft, int delta) {
                            draft.max_fps = static_cast<float>(delta < 0 ? kHalfStepRate : kStepRate);
                        },
                        now});
    } else {
        const unsigned rate = frame_rate_target(render.max_fps);
        // Unlimited where it is not offered (VSync on, or a display that always waits for its refresh) runs at the refresh.
        if (rate == kUnlimitedTarget && state.frame_rates.unlimited) {
            std::snprintf(text, sizeof(text), "UNLIMITED");
        } else if (rate == 0u || rate == kUnlimitedTarget) {
            const unsigned refresh = state.frame_rates.refresh_hz;
            std::snprintf(text, sizeof(text), refresh != 0u ? "MATCH REFRESH (%u HZ)" : "MATCH REFRESH", refresh);
        } else {
            std::snprintf(text, sizeof(text), "%u FPS", rate);
        }
        rows.push_back({"TARGET FRAME RATE", text,
                        [&host](RenderConfig& draft, int delta) {
                            const FrameRateCaps caps = host.query(draft).frame_rates;
                            const auto targets = interpolation_targets(interpolation_acting(draft, caps), caps);
                            if (targets.empty()) return;
                            const unsigned current = frame_rate_target(draft.max_fps);
                            std::size_t index = targets.size() - 1u;
                            for (std::size_t i = 0; i < targets.size(); ++i) {
                                if (targets[i] == current) index = i;
                            }
                            draft.max_fps = frame_rate_of_target(targets[settings_step(
                                static_cast<unsigned>(index), static_cast<unsigned>(targets.size()), delta)]);
                        },
                        // A target missed for a sustained time is said here with what to change; nothing switches
                        // by itself (FRAME-MODEL 2.16 target 5).
                        !state.target_missed ? std::string(now)
                        : state.dynamic_resolution_offered && !render.dynamic_resolution
                            ? std::string("FRAMES ARE LATE. LOWER THE TARGET FRAME RATE OR TURN ON DYNAMIC RESOLUTION")
                            : std::string("FRAMES ARE LATE. LOWER THE TARGET FRAME RATE")});
    }
    // Low latency keeps the game's pictures from queueing before the graphics card: NVIDIA Reflex (Off, On, On and Boost;
    // NVIDIA's frame generation needs it on), AMD Anti-Lag 2 or Intel XeLL (Off and On: neither has Boost, and a Boost
    // chosen on another card runs as On), each on its own vendor's card (render/vendor_latency.h).
    if (state.can.reflex.runs) {
        static constexpr const char* kReflex[] = {"OFF", "ON", "ON AND BOOST"};
        const bool held = reflex_held_on(render, state.can);
        const auto vendor = static_cast<galaxy::math::LatencyVendor>(state.can.latency_vendor);
        const bool reflex = vendor != galaxy::math::LatencyVendor::AntiLag2 && vendor != galaxy::math::LatencyVendor::XeLL;
        const unsigned modes = reflex ? 3u : 2u;
        const unsigned shown = std::min(static_cast<unsigned>(render.chosen.reflex), modes - 1u);
        SettingsRow row{reflex ? "REFLEX" : vendor == galaxy::math::LatencyVendor::AntiLag2 ? "ANTI-LAG" : "XELL",
                        held ? "ON (FRAME GENERATION)" : kReflex[shown], nullptr,
                        reflex ? "REDUCES INPUT LAG. BOOST ALSO KEEPS THE GRAPHICS CARD'S CLOCK SPEED UP" : "REDUCES INPUT LAG."};
        if (!held) {
            row.change = [modes](RenderConfig& draft, int delta) {
                const unsigned now = std::min(static_cast<unsigned>(draft.chosen.reflex), modes - 1u);
                draft.chosen.reflex = static_cast<ReflexMode>(settings_step(now, modes, delta));
            };
        }
        rows.push_back(std::move(row));
    }

    rows.push_back({"DETAIL", {}, nullptr, {}, true});
    {
        static constexpr std::array<unsigned, 5> kAnisotropy{1u, 2u, 4u, 8u, 16u};
        if (render.anisotropic_filtering <= 1u) {
            std::snprintf(text, sizeof(text), "TRILINEAR");
        } else {
            std::snprintf(text, sizeof(text), "%uX ANISOTROPIC", std::min(render.anisotropic_filtering, 16u));
        }
        rows.push_back({"TEXTURE FILTERING", text,
                        [](RenderConfig& draft, int delta) {
                            std::size_t index = 0u;
                            for (std::size_t i = 0; i < kAnisotropy.size(); ++i) {
                                if (kAnisotropy[i] <= draft.anisotropic_filtering) index = i;
                            }
                            draft.anisotropic_filtering = kAnisotropy[settings_step(
                                static_cast<unsigned>(index), static_cast<unsigned>(kAnisotropy.size()), delta)];
                        },
                        "SHARPER TEXTURES ON FLOORS AND WALLS AT AN ANGLE"});
    }
    if (state.curved_surfaces_offered) {
        rows.push_back({"CURVED SURFACES", render.curved_surfaces ? "ON" : "OFF",
                        [](RenderConfig& draft, int) { draft.curved_surfaces = !draft.curved_surfaces; },
                        "ROUNDS THE OUTLINES OF CURVED MODELS"});
    }
    if (!traced) {
        static constexpr const char* kOcclusion[] = {"OFF", "SSAO", "GTAO"};
        const auto occlusion_mode = [](const RenderConfig& config) {
            return !config.ambient_occlusion ? 0u : config.ambient_occlusion_ssao ? 1u : 2u;
        };
        rows.push_back({"AMBIENT OCCLUSION", kOcclusion[occlusion_mode(render)],
                        [occlusion_mode](RenderConfig& draft, int delta) {
                            const unsigned mode = settings_step(occlusion_mode(draft), 3u, delta);
                            draft.ambient_occlusion = mode != 0u;
                            draft.ambient_occlusion_ssao = mode == 1u;  // off: as a new file has it, so going there and back is no change
                        },
                        "SOFT SHADOWS IN CORNERS, CREASES AND WHERE THINGS MEET THE GROUND"});
    }
    {
        // In steps of ten percent; 0 off.
        const unsigned value = std::min(render.bloom, kMaxBloom);
        if (value == 0u) {
            std::snprintf(text, sizeof(text), "OFF");
        } else {
            std::snprintf(text, sizeof(text), "%u%%", value);
        }
        rows.push_back({"BLOOM", text,
                        [](RenderConfig& draft, int delta) {
                            const int now = static_cast<int>(std::min(draft.bloom, kMaxBloom));
                            draft.bloom = static_cast<unsigned>(std::clamp(now + delta * 10, 0, static_cast<int>(kMaxBloom)));
                        },
                        "HOW STRONGLY BRIGHT THINGS GLOW"});
        rows.back().slider_steps = static_cast<std::uint16_t>(kMaxBloom / 10u);
        rows.back().slider_at = static_cast<std::uint16_t>(value / 10u);
    }
    // Texture packs (the enabled mods') apply with the settings above; the folders of dumped textures and movies.
    rows.push_back({"TEXTURE PACKS", {}, nullptr, {}, true});
    rows.push_back({"TEXTURE PACKS", !render.texture_packs ? "OFF" : render.texture_pack_preload ? "PRELOAD" : "ON",
                    [](RenderConfig& draft, int delta) {
                        const int mode = !draft.texture_packs ? 0 : draft.texture_pack_preload ? 2 : 1;
                        const unsigned next = settings_step(static_cast<unsigned>(mode), 3u, delta);
                        draft.texture_packs = next != 0u;
                        draft.texture_pack_preload = next == 2u;
                    },
                    "ON LOADS TEXTURES AS EACH STAGE LOADS. PRELOAD LOADS THEM ALL AT ONCE"});
    if (render.texture_packs) {
        const TexturePackSummary& packs = state.texture_packs;
        char value[32]{};
        std::snprintf(value, sizeof(value), "%llu TEXTURES", static_cast<unsigned long long>(packs.textures));
        std::string help = "REPLACEMENT TEXTURES IN THE ENABLED MODS";
        if (packs.levels != 0u) help += ", WITH " + std::to_string(packs.levels) + " MIP LEVELS";
        // Whole phrases with the counts after a colon: the menu translates each phrase (no plural pieces).
        if (!packs.dolphin.empty()) {
            help += ". FILES WITH A DOLPHIN NAME: " + std::to_string(packs.dolphin.size()) + ". IMPORT THE PACK AS A MOD TO USE THEM";
        }
        if (!packs.unknown.empty()) {
            help += ". FILES THAT MATCH NO GAME TEXTURE: " + std::to_string(packs.unknown.size()) + ". FIRST: " +
                    mods_ui_text(packs.unknown.front(), 48u);
        }
        rows.push_back({"  REPLACEMENTS", packs.indexed ? std::string(value) : std::string("READING"), nullptr, help});
    }
    rows.push_back({"DUMP TEXTURES", render.texture_dump ? "ON" : "OFF",
                    [](RenderConfig& draft, int) { draft.texture_dump = !draft.texture_dump; },
                    "SAVES EVERY TEXTURE THE GAME SHOWS, FOR MAKING A PACK"});
    if (state.folders_open) {
        rows.push_back(button_row("TEXTURE DUMPS FOLDER", {"OPEN"},
                                  [&host](RenderConfig&, unsigned) { host.open_folder(GraphicsFolder::TextureDumps); },
                                  "WHERE DUMPED TEXTURES GO"));
    }
    if (state.folders_open) {
        rows.push_back({"MOVIES", {}, nullptr, {}, true});
        rows.push_back(button_row("MOVIES FOLDER", {"OPEN"}, [&host](RenderConfig&, unsigned) { host.open_folder(GraphicsFolder::Movies); },
                                  "VIDEOS NAMED LIKE THE GAME'S (PROLOGUEA.MP4) PLAY INSTEAD"));
    }
    return rows;
}

}  // namespace galaxy::ui
