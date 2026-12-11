// SPDX-License-Identifier: GPL-3.0-only
#include "galaxy/ui/settings_graphics_page.h"
#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdio>
#include <utility>

namespace galaxy::ui {
using namespace galaxy::render;
unsigned lighting_mode(const RenderConfig& render) {
    return render.enhanced_lighting ? 2u : render.per_pixel_lighting ? 1u : 0u;
}

std::vector<SettingsRow> graphics_page(const RenderConfig& render, const GraphicsPageHost& host) {
    const GraphicsPageState state = host.query(render);
    std::vector<SettingsRow> rows;
    char text[96]{};
    rows.push_back(button_row("PRESET", {"PERFORMANCE"}, [](RenderConfig& draft, unsigned) { apply_performance_preset(draft); },
                              "LOWER RESOLUTION AND EVERY OPTIONAL EFFECT OFF FOR THE STEADIEST FRAME RATE"));
    rows.push_back({"RESOLUTION", {}, nullptr, {}, true});
    const std::vector<unsigned>& choices = state.upscalers;
    const bool offered = std::find(choices.begin(), choices.end(), render.upscaler) != choices.end();
    // One row sets the 3D resolution: the exact height with upscaling off, the upscaler's mode with it on
    // (render_internal_height: the renderer reads the height only with upscaling off).
    const bool upscaling = !offered || render.upscaler != 0u;
    {
        static constexpr const char* kUpscalers[] = {"OFF", "FSR 1", "FSR 3", "DLSS", "XESS", "SGSR 2", "METALFX"};
        std::string value = kUpscalers[offered ? std::min(render.upscaler, 6u) : 1u];
        if (offered && render.upscaler == 3u && !state.dlss_supported) {
            value += state.dlss_installed ? " (AFTER RESTART)" : " (DOWNLOAD)";
        }
        if (offered && render.upscaler == 4u && !state.xess_supported) {
            value += state.xess_installed ? " (AFTER RESTART)" : " (DOWNLOAD)";
        }
        if (offered && render.upscaler < state.upscaler_needs.size() && state.upscaler_needs[render.upscaler] != nullptr) {
            value += std::string(" (") + state.upscaler_needs[render.upscaler] + ")";
        }
        rows.push_back({"UPSCALING", value,
                        [&host](RenderConfig& draft, int delta) {
                            const std::vector<unsigned> options = host.query(draft).upscalers;
                            std::size_t index = 0u;
                            for (std::size_t i = 0; i < options.size(); ++i) {
                                if (options[i] == draft.upscaler) index = i;
                            }
                            draft.upscaler = options[settings_step(static_cast<unsigned>(index),
                                                                   static_cast<unsigned>(options.size()), delta)];
                            normalize_interpolation(draft, host.query(draft).frame_rates);
                        },
                        // The height row shows only with upscaling off (the mode row takes its place): the line says
                        // so, for a player whose first start chose an upscaler (P-364).
                        "SGSR 2, DLSS, FSR 3 AND XESS RENDER FEWER PIXELS AND REBUILD A SHARP IMAGE. TURN UPSCALING OFF TO "
                        "CHOOSE THE INTERNAL RESOLUTION"});
    }
    // Under the upscaler row, in the place its mode row takes: a change of upscaler moves no row above the one changed.
    if (!upscaling) {
        const unsigned height = normalized_internal_height(render.internal_height);
        const std::string value = height ? std::to_string(height) + "P" + (height == 2160 ? " (4K)" : "") : "MATCH DISPLAY";
        rows.push_back({"INTERNAL RESOLUTION", value,
            [](RenderConfig& draft, int delta) {
                const auto found = std::find(kInternalHeights.begin(), kInternalHeights.end(), normalized_internal_height(draft.internal_height));
                draft.internal_height = kInternalHeights[settings_step(unsigned(found - kInternalHeights.begin()), unsigned(kInternalHeights.size()), delta)];
            }, "HEIGHT IN PIXELS THE GAME IS DRAWN AT. MATCH DISPLAY FOLLOWS THE SCREEN, ALSO WHEN THE WINDOW OR A FOLDING SCREEN CHANGES SIZE"});
    }
    if (state.dynamic_resolution_offered) {
        rows.push_back({"DYNAMIC RESOLUTION", render.dynamic_resolution ? "ON" : "OFF",
                        [](RenderConfig& draft, int) { draft.dynamic_resolution = !draft.dynamic_resolution; },
                        "LOWERS THE RESOLUTION WHEN THE GRAPHICS CARD FALLS BEHIND AND RAISES IT AGAIN WHEN IT HAS ROOM"});
    }
    const unsigned render_percent = state.render_percent;
    if (upscaling) {
        // By the config's numbers (render_config.h temporal_quality: 5 ultra quality came last), shown sharpest first.
        static constexpr const char* kTemporal[] = {"NATIVE AA", "QUALITY", "BALANCED", "PERFORMANCE", "ULTRA PERFORMANCE", "ULTRA QUALITY"};
        static constexpr const char* kSpatial[] = {"NATIVE", "QUALITY", "BALANCED", "PERFORMANCE", "ULTRA PERFORMANCE", "ULTRA QUALITY"};
        static constexpr unsigned kOrder[] = {0u, 5u, 1u, 2u, 3u, 4u};
        static constexpr unsigned kDlssOrder[] = {0u, 1u, 2u, 3u, 4u};  // DLSS has no ultra quality mode
        // MetalFX (6) is temporal only where the device has its temporal scaler; elsewhere it enlarges the picture.
        const bool temporal = render.upscaler >= 2u && (render.upscaler != 6u || state.temporal_upscaling);
        const unsigned upscaler = std::min(render.upscaler, 6u);
        unsigned quality = temporal ? std::min(render.temporal_quality, 5u) : std::min(render.spatial_quality, 5u);
        if (upscaler == 3u && quality == 5u) quality = 1u;  // as DLSS runs it
        std::snprintf(text, sizeof(text), "%s (%u%%)",
                      upscaler == 3u && quality == 0u ? "DLAA" : temporal ? kTemporal[quality] : kSpatial[quality],
                      render_percent);
        rows.push_back({upscaler == 6u ? "METALFX MODE" : upscaler == 5u ? "SGSR 2 MODE" : upscaler == 4u ? "XESS MODE" : upscaler == 3u ? "DLSS MODE" : upscaler == 2u ? "FSR 3 MODE" : "QUALITY MODE", text,
                        [&host](RenderConfig& draft, int delta) {
                            const bool dlss = draft.upscaler == 3u;
                            const unsigned* order = dlss ? kDlssOrder : kOrder;
                            const unsigned count = dlss ? 5u : 6u;
                            const bool temporal_mode = draft.upscaler >= 2u && (draft.upscaler != 6u || host.query(draft).temporal_upscaling);
                            unsigned& value = temporal_mode ? draft.temporal_quality : draft.spatial_quality;
                            const unsigned current = dlss && value == 5u ? 1u : std::min(value, 5u);
                            unsigned at = 0u;
                            for (unsigned i = 0; i < count; ++i) {
                                if (order[i] == current) at = i;
                            }
                            value = order[settings_step(at, count, delta)];
                        },
                        "HIGHER RENDERS MORE PIXELS AND LOOKS SHARPER. LOWER RUNS FASTER"});
    }
    std::snprintf(text, sizeof(text), "%u%%", std::min(render.sharpness, 100u));
    rows.push_back({"SHARPENING", text,
                    [&host](RenderConfig& draft, int delta) {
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
                        [&host](RenderConfig& draft, int delta) { draft.aa_mode = settings_step(std::min(draft.aa_mode, 3u), 4u, delta); },
                        "SMOOTHS EDGES. AUTO SKIPS IT WHEN THE IMAGE IS ALREADY SUPERSAMPLED"});
    }
    if (!temporal && (render.aa_mode == 1u || render.aa_mode == 2u)) {
        static constexpr const char* kQuality[] = {"LOW", "MEDIUM", "HIGH", "ULTRA"};
        rows.push_back({"SMAA QUALITY", kQuality[std::min(render.smaa_quality, 3u)],
                        [&host](RenderConfig& draft, int delta) {
                            draft.smaa_quality = settings_step(std::min(draft.smaa_quality, 3u), 4u, delta);
                        },
                        "HIGHER FINDS MORE EDGES"});
    }
    // Ray tracing on (and offered): the renderers take no MSAA and no screen-space occlusion under it (the tracer reads
    // the scene's single-sample depth, and its sky and bounce light is the occlusion), so those rows go while it runs.
    const bool traced = state.ray_tracing_offered && render.ray_tracing_enabled;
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
                        "SAMPLES EACH EDGE OF THE 3D SCENE SEVERAL TIMES. COSTS GPU TIME"});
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
        // AMD's frame generation reads a temporal upscaler's depth and motion: FSR 3's, XeSS's or SGSR 2's.
        const auto fsr_generation_upscaler = [](unsigned upscaler) { return upscaler == 2u || upscaler == 4u || upscaler == 5u; };
        if (mode == Interpolation::kFsrGeneration && !fsr_generation_upscaler(render.upscaler)) {
            value += " (NEEDS FSR 3, XESS OR SGSR 2)";
        }
        if (mode == Interpolation::kFrameGeneration) {
            if (!state.frame_rates.generated_supported) value += " (AFTER RESTART)";
            else if (render.upscaler != 3u) value += " (NEEDS DLSS)";
        }
        // Nebula's own frames with no display clock to time them by (Linux before its clock runs, I-005).
        if (mode == Interpolation::kNative && state.frame_rates.display_clock_missing) {
            value += " (NOT SYNCHRONIZED)";
        }
        rows.push_back({"INTERPOLATION", value,
                        [&host, fsr_generation_upscaler](RenderConfig& draft, int delta) {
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
                            draft.frame_generation = next == Interpolation::kFrameGeneration ? 1u : next == Interpolation::kFsrGeneration ? 2u : 0u;
                            // Interpolation starts at the display's own rate.
                            draft.max_fps = next == Interpolation::kOff ? static_cast<float>(kStepRate) : 0.0f;
                            if (next == Interpolation::kFrameGeneration && draft.upscaler != 3u) {
                                draft.upscaler = 3u;  // frame generation runs with DLSS
                            }
                            if (next == Interpolation::kFsrGeneration && !fsr_generation_upscaler(draft.upscaler)) {
                                // FSR 3, AMD's own upscaler, else another this machine runs.
                                const std::vector<unsigned> offered = host.query(draft).upscalers;
                                for (const unsigned upscaler : {2u, 5u, 4u}) {
                                    if (std::find(offered.begin(), offered.end(), upscaler) != offered.end()) {
                                        draft.upscaler = upscaler;
                                        break;
                                    }
                                }
                            }
                            normalize_interpolation(draft, host.query(draft).frame_rates);
                        },
                        mode == Interpolation::kOff ? "THE GAME RUNS AT " + std::to_string(kStepRate) + ". INTERPOLATION ADDS FRAMES BETWEEN"
                        : mode == Interpolation::kNative
                            ? std::string("NEBULA DRAWS EXTRA FRAMES FROM THE GAME MOTION")
                        : mode == Interpolation::kFsrGeneration
                            ? "AMD GENERATES ONE FRAME BETWEEN EACH OF THE GAME'S " + std::to_string(kStepRate)
                            : "NVIDIA GENERATES THE FRAMES BETWEEN THE GAME'S " + std::to_string(kStepRate)});
    }
    const double measured = state.measured_fps;
    char now[48]{};
    std::snprintf(now, sizeof(now), "SHOWING %.1f FPS", measured);
    if (mode == Interpolation::kOff) {
        // 0 is the display's rate, which no faster than the step is the step's.
        const unsigned rate = frame_rate_target(render.max_fps);
        rows.push_back({"FRAME RATE LIMIT", std::to_string(rate != 0u && rate <= kHalfStepRate ? kHalfStepRate : kStepRate) + " FPS",
                        [&host](RenderConfig& draft, int delta) {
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

    rows.push_back({"DETAIL", {}, nullptr, {}, true});
    {
        static constexpr std::array<unsigned, 5> kAnisotropy{1u, 2u, 4u, 8u, 16u};
        if (render.anisotropic_filtering <= 1u) {
            std::snprintf(text, sizeof(text), "TRILINEAR");
        } else {
            std::snprintf(text, sizeof(text), "%uX ANISOTROPIC", std::min(render.anisotropic_filtering, 16u));
        }
        rows.push_back({"TEXTURE FILTERING", text,
                        [&host](RenderConfig& draft, int delta) {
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
                        [&host](RenderConfig& draft, int) { draft.curved_surfaces = !draft.curved_surfaces; },
                        "ROUNDS THE OUTLINES OF CURVED MODELS"});
    }
    {
        static constexpr const char* kLighting[] = {"PER VERTEX", "PER PIXEL", "ENHANCED"};
        rows.push_back({"LIGHTING", kLighting[lighting_mode(render)],
                        [&host](RenderConfig& draft, int delta) {
                            const unsigned mode = settings_step(lighting_mode(draft), 3u, delta);
                            draft.per_pixel_lighting = mode != 0u;
                            draft.enhanced_lighting = mode == 2u;
                        },
                        lighting_mode(render) == 2u
                            ? "HIGHLIGHTS, SOFT SKY LIGHT AND SHINIER METALS FROM THE GAME'S OWN LIGHTS"
                            : "PER PIXEL LIGHTS EVERY PIXEL INSTEAD OF EVERY CORNER"});
    }
    if (!traced) {
        static constexpr const char* kOcclusion[] = {"OFF", "SSAO", "GTAO"};
        const auto occlusion_mode = [](const RenderConfig& config) {
            return !config.ambient_occlusion ? 0u : config.ambient_occlusion_ssao ? 1u : 2u;
        };
        rows.push_back({"AMBIENT OCCLUSION", kOcclusion[occlusion_mode(render)],
                        [&host, occlusion_mode](RenderConfig& draft, int delta) {
                            const unsigned mode = settings_step(occlusion_mode(draft), 3u, delta);
                            draft.ambient_occlusion = mode != 0u;
                            draft.ambient_occlusion_ssao = mode == 1u;
                        },
                        "SOFT SHADOWS IN CORNERS, CREASES AND WHERE THINGS MEET THE GROUND"});
    }
    if (state.ray_tracing_offered) {
        // The preset sets every part below; a part changed on its own makes it CUSTOM, from the levels shown.
        static constexpr const char* kPresets[] = {"OFF", "LOW", "MEDIUM", "HIGH", "ULTRA", "CUSTOM"};
        static constexpr const char* kLevels[] = {"OFF", "LOW", "MEDIUM", "HIGH", "ULTRA"};
        rows.push_back({"RAY TRACING PRESET", kPresets[render.ray_tracing_preset()],
                        [](RenderConfig& draft, int delta) {
                            // CUSTOM is offered only where it is already set: the preset steps through the five.
                            const unsigned now = draft.ray_tracing_preset();
                            const unsigned next = now == 5u ? (delta < 0 ? 4u : 0u) : settings_step(now, 5u, delta);
                            draft.ray_tracing_enabled = next != 0u;
                            draft.ray_tracing_custom = false;
                            if (next != 0u) draft.ray_tracing_quality = next - 1u;
                        },
                        "LIGHT, SHADOWS, REFLECTIONS AND WATER TRACED THROUGH THE WHOLE SCENE. HIGHER PRESETS LOWER THE FRAME RATE"});
        if (render.ray_tracing_enabled) {
            static constexpr const char* kParts[6] = {"  SUN SHADOWS", "  LOCAL LIGHTS", "  GLOBAL ILLUMINATION",
                                                      "  REFLECTIONS", "  WATER, GLASS AND CRYSTALS", "  FOG AND LIGHT BEAMS"};
            static constexpr const char* kPartHelp[6] = {
                "SHADOWS FROM THE SUN WITH SOFT EDGES. HIGH ADDS TINTED SHADOWS THROUGH GLASS AND WATER",
                "LAMPS, FIRE, STARS AND GLOWING OBJECTS LIGHT AND SHADOW WHAT IS AROUND THEM",
                "LIGHT BOUNCES OFF SURFACES AND SOFTLY FILLS SHADED AREAS",
                "TRACED REFLECTIONS ON METAL, WATER AND POLISHED FLOORS",
                "WAVES, REFRACTION AND CLEAR DEPTHS IN WATER, GLASS, ICE AND CRYSTALS",
                "LIGHT SHAFTS THROUGH HAZE, SPOTLIGHT BEAMS AND GLOW UNDER WATER"};
            unsigned levels[6]{};
            render.ray_tracing_running_levels(levels);
            for (unsigned p = 0; p < 6u; ++p) {
                rows.push_back({kParts[p], kLevels[levels[p]],
                                [p](RenderConfig& draft, int delta) {
                                    unsigned running[6]{};
                                    draft.ray_tracing_running_levels(running);
                                    running[p] = settings_step(running[p], 5u, delta);
                                    for (unsigned q = 0; q < 6u; ++q) draft.ray_tracing_levels[q] = running[q];
                                    draft.ray_tracing_custom = true;
                                },
                                kPartHelp[p]});
            }
            // What cleans the traced light's noise: AUTO, DLSS Ray Reconstruction where it is installed and supported, NRD
            // where this build holds it, the game's own filters. A choice this device does not offer shows what runs in
            // its place (BUILT-IN) and steps from there; Ray Reconstruction without DLSS upscaling says it needs it.
            {
                static constexpr const char* kDenoisers[4] = {"AUTO", "RAY RECONSTRUCTION", "BUILT-IN", "NRD"};
                const auto denoisers_offered = [](const GraphicsPageState& now, unsigned (&options)[4]) {
                    unsigned count = 0u;
                    options[count++] = RenderConfig::kRtDenoiserAuto;
                    if (now.ray_reconstruction_offered) options[count++] = RenderConfig::kRtDenoiserDlss;
                    if (now.nrd_offered) options[count++] = RenderConfig::kRtDenoiserNrd;
                    options[count++] = RenderConfig::kRtDenoiserBuiltIn;
                    return count;
                };
                const auto denoiser_shown = [denoisers_offered](const GraphicsPageState& now, unsigned denoiser) {
                    unsigned options[4]{};
                    const unsigned count = denoisers_offered(now, options);
                    return std::find(options, options + count, denoiser) != options + count ? denoiser : RenderConfig::kRtDenoiserBuiltIn;
                };
                const unsigned denoiser = denoiser_shown(state, std::min(render.ray_tracing_denoiser, 3u));
                std::string value = kDenoisers[denoiser];
                if (denoiser == RenderConfig::kRtDenoiserDlss && render.upscaler != 3u) {
                    value += " (NEEDS DLSS)";
                }
                rows.push_back({"  DENOISER", value,
                                [&host, denoisers_offered, denoiser_shown](RenderConfig& draft, int delta) {
                                    const GraphicsPageState now = host.query(draft);
                                    unsigned options[4]{};
                                    const unsigned count = denoisers_offered(now, options);
                                    const unsigned at = denoiser_shown(now, std::min(draft.ray_tracing_denoiser, 3u));
                                    const unsigned index = static_cast<unsigned>(std::find(options, options + count, at) - options);
                                    draft.ray_tracing_denoiser = options[settings_step(index, count, delta)];
                                },
                                "CLEANS UP THE NOISE OF THE TRACED LIGHT. AUTO USES DLSS RAY RECONSTRUCTION WITH DLSS UPSCALING, AND THE "
                                "GAME'S OWN FILTERS OTHERWISE"});
            }
            // The mark under the player to judge a landing, in RenderConfig::ray_tracing_landing_shadow's order.
            {
                static constexpr const char* kLanding[3] = {"OFF", "AIRBORNE", "CLASSIC"};
                rows.push_back({"  LANDING SHADOW", kLanding[std::min(render.ray_tracing_landing_shadow, 2u)],
                                [](RenderConfig& draft, int delta) {
                                    draft.ray_tracing_landing_shadow =
                                        settings_step(std::min(draft.ray_tracing_landing_shadow, 2u), 3u, delta);
                                },
                                "A SOFT MARK UNDER THE PLAYER WHILE IN THE AIR, TO JUDGE A LANDING. CLASSIC SHOWS IT ALWAYS, LIKE THE "
                                "ORIGINAL GAME"});
            }
        }
    }
    {
        {
            // In steps of ten percent; 0 off.
            const unsigned value = std::min(render.bloom, kMaxBloom);
            if (value == 0u) {
                std::snprintf(text, sizeof(text), "OFF");
            } else {
                std::snprintf(text, sizeof(text), "%u%%", value);
            }
            rows.push_back({"BLOOM", text,
                            [&host](RenderConfig& draft, int delta) {
                                draft.bloom = static_cast<unsigned>(std::clamp(
                                    static_cast<int>(std::min(draft.bloom, kMaxBloom)) + delta * 10, 0,
                                    static_cast<int>(kMaxBloom)));
                            },
                            "HOW STRONGLY BRIGHT THINGS GLOW"});
            rows.back().slider_steps = static_cast<std::uint16_t>(kMaxBloom / 10u);
            rows.back().slider_at = static_cast<std::uint16_t>(value / 10u);
        }
    }
    // Texture packs (the enabled mods') apply with the settings above; the folders of dumped textures and movies.
    rows.push_back({"TEXTURE PACKS", {}, nullptr, {}, true});
    rows.push_back({"TEXTURE PACKS", !render.texture_packs ? "OFF" : render.texture_pack_preload ? "PRELOAD" : "ON",
                    [&host](RenderConfig& draft, int delta) {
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
            help += ". FILES THAT NAME NO TEXTURE OF THIS GAME: " + std::to_string(packs.unknown.size()) + ". THE FIRST: " +
                    mods_ui_text(packs.unknown.front(), 48u);
        }
        rows.push_back({"  REPLACEMENTS", packs.indexed ? std::string(value) : std::string("READING"), nullptr, help});
    }
    rows.push_back({"DUMP TEXTURES", render.texture_dump ? "ON" : "OFF",
                    [&host](RenderConfig& draft, int) { draft.texture_dump = !draft.texture_dump; },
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
