// SPDX-License-Identifier: GPL-3.0-only
#include "galaxy/ui/settings_display_page.h"
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <functional>
#include <iterator>
#include <string>
#include <utility>

namespace galaxy::ui {
using namespace galaxy::render;
bool hdr_offered(const render::RenderFeatureStatus& renderer_hdr, bool display_hdr, bool display_switchable) noexcept {
    return renderer_hdr.implemented && renderer_hdr.runtime_supported && (display_hdr || display_switchable);
}

std::vector<SettingsRow> display_page(const RenderConfig& render, const DisplayPageHost& host) {
    std::vector<SettingsRow> rows;
    char text[96]{};
    const DisplayPageState state = host.query(render);
    rows.push_back({"SCREEN", {}, nullptr, {}, true});
    if (!state.fullscreen_only) {
        std::string value = "PRIMARY";
        if (state.current_monitor && *state.current_monitor < state.monitors.size()) {
            const std::size_t index = *state.current_monitor;
            const auto& monitor = state.monitors[index];
            const std::string name = monitor.name.empty() ? std::string("Display") : mods_ui_text(monitor.name, 22u);
            std::snprintf(text, sizeof(text), "%u %s", static_cast<unsigned>(index + 1u), name.c_str());
            value = text;
        }
        SettingsRow row{"MONITOR", value, nullptr, "THE DISPLAY THE GAME RUNS ON"};
        if (state.monitors.size() >= 2u) {
            row.change = [&host](RenderConfig& draft, int delta) {
                const auto live = host.query(draft);
                if (live.monitors.empty()) return;
                const std::size_t index = std::min(live.current_monitor.value_or(0u), live.monitors.size() - 1u);
                const std::size_t next = settings_step(static_cast<unsigned>(index), static_cast<unsigned>(live.monitors.size()), delta);
                if (next == index) return;
                const std::string& device = live.monitors[next].id;
                draft.monitor.fill('\0');
                std::memcpy(draft.monitor.data(), device.data(), std::min(device.size(), draft.monitor.size() - 1u));
                host.changed(DisplayChange::Monitor, draft);
            };
        }
        rows.push_back(std::move(row));
    }
    if (!state.fullscreen_only) {
        static constexpr const char* kModes[] = {"WINDOWED", "BORDERLESS FULLSCREEN"};
        rows.push_back({"DISPLAY MODE", kModes[std::min(render.display_mode, kDisplayBorderless)],
                        [&host](RenderConfig& draft, int delta) {
                            draft.display_mode = settings_step(std::min(draft.display_mode, kDisplayBorderless), 2u, delta);
                            host.changed(DisplayChange::Mode, draft);
                        },
                        "BORDERLESS FILLS THE SCREEN AND SWITCHES INSTANTLY"});
    }
    if (!state.fullscreen_only) {
        const auto [w, h] = state.output_size;
        std::snprintf(text, sizeof(text), "%uX%u", w, h);
        SettingsRow row{"RESOLUTION", text, nullptr, "BORDERLESS USES THE DESKTOP RESOLUTION"};
        if (render.display_mode == kDisplayWindowed) {
            row.help = "THE WINDOW SIZE";
            row.change = [&host](RenderConfig& draft, int delta) {
                const auto sizes = host.query(draft).window_sizes;  // smallest first
                if (sizes.empty()) return;
                std::size_t index = 0u;
                for (std::size_t i = 0; i < sizes.size(); ++i) {
                    if (std::uint64_t{sizes[i].first} * sizes[i].second <=
                        std::uint64_t{draft.window_width} * draft.window_height) {
                        index = i;
                    }
                }
                const int moved = static_cast<int>(index) + delta;
                if (moved < 0 || moved >= static_cast<int>(sizes.size())) return;
                draft.window_width = sizes[static_cast<std::size_t>(moved)].first;
                draft.window_height = sizes[static_cast<std::size_t>(moved)].second;
                host.changed(DisplayChange::Resolution, draft);
            };
        }
        rows.push_back(std::move(row));
    }
    {
        const unsigned hz = state.frame_rates.refresh_hz;
        // A rate the system did not report is said so, not guessed.
        if (hz != 0u) {
            std::snprintf(text, sizeof(text), "%u HZ", hz);
        } else {
            std::snprintf(text, sizeof(text), "UNKNOWN");
        }
        std::string value = text;
        const char* help = state.fullscreen_only ? "FOLLOWS THE PHONE DISPLAY" : "SET IN THE SYSTEM DISPLAY SETTINGS";
        // A display whose refreshes follow the pictures (G2.3.5): its mode's rate is the fastest, and each picture is
        // shown as it comes.
        if (state.frame_rates.variable_refresh) {
            value += " (VARIABLE)";
            help = "THE DISPLAY REFRESHES AS EACH PICTURE COMES";
        }
        rows.push_back({"REFRESH RATE", value, nullptr, help});
    }
    {
        static constexpr const char* kAspects[] = {"AUTO", "4:3", "3:2", "16:10", "16:9", "21:9", "32:9", "48:9"};
        static_assert(std::size(kAspects) == kAspectModeCount);
        rows.push_back({"ASPECT RATIO", kAspects[std::min(render.aspect_mode, kAspectModeCount - 1u)],
                        [&host](RenderConfig& draft, int delta) {
                            draft.aspect_mode = settings_step(draft.aspect_mode, kAspectModeCount, delta);
                            host.changed(DisplayChange::Aspect, draft);
                        },
                        "AUTO MATCHES THE WINDOW. WIDER SHOWS MORE OF THE WORLD"});
    }
    if (state.frame_rates.vsync_fixed) {
        rows.push_back({"VSYNC", "ON", nullptr, "THIS DISPLAY ALWAYS WAITS FOR ITS REFRESH"});
    } else {
        // In the order of how long a picture waits.
        const auto modes = [](const DisplayPageState& now) {
            std::vector<PresentMode> offered{PresentMode::Half, PresentMode::Vsync};
            if (now.fast_offered) offered.push_back(PresentMode::Fast);
            offered.push_back(PresentMode::Immediate);
            return offered;
        };
        const PresentMode mode = render.chosen.present_mode;
        const char* value = mode == PresentMode::Half        ? "HALF THE REFRESH RATE"
                            : mode == PresentMode::Immediate ? "OFF"
                            : mode == PresentMode::Fast      ? state.fast_offered ? "FAST" : "FAST (NOT ON THIS DISPLAY)"
                                                             : "ON";
        rows.push_back({"VSYNC", value,
                        [&host, modes](RenderConfig& draft, int delta) {
                            const std::vector<PresentMode> offered = modes(host.query(draft));
                            const auto at = std::find(offered.begin(), offered.end(), draft.chosen.present_mode);
                            // One this display does not offer steps from ON, which is what runs.
                            const std::size_t index = at != offered.end() ? static_cast<std::size_t>(at - offered.begin()) : 1u;
                            draft.chosen.present_mode =
                                offered[settings_step(static_cast<unsigned>(index), static_cast<unsigned>(offered.size()), delta)];
                            derive_engine_fields(draft, auto_upscaler());
                            normalize_interpolation(draft, host.query(draft).frame_rates);
                        },
                        mode == PresentMode::Fast ? "SHOWS THE NEWEST PICTURE AT EACH REFRESH: NO TEARING, THE GAME NEVER WAITS"
                                                  : "WAITS FOR THE DISPLAY: NO TEARING, A LITTLE MORE LATENCY"});
    }
    // Only on a display that takes HDR: the picture is sent as HDR10, white at the paper white, highlights up to the
    // display's peak. Windows HDR off for it: the game turns it on while HDR is on, and off again (render/os_hdr.h).
    if (state.hdr_offered) {
        // HDR applied and the picture not HDR yet: why.
        const char* waiting = state.hdr_held_sdr  ? "WAITING: FRAME GENERATION KEEPS THE PICTURE SDR"
                              : state.hdr_refused ? "WINDOWS HDR IS OFF FOR THIS DISPLAY"
                                                  : "WAITING FOR THE DISPLAY TO SWITCH TO HDR";
        const bool waits = state.hdr_in_use && !state.hdr_active;
        rows.push_back({"HDR", render.hdr ? "ON" : "OFF",
                        [](RenderConfig& draft, int) { draft.hdr = !draft.hdr; },
                        render.hdr && waits         ? waiting
                        : !state.hdr_display_on ? "TURNS ON WINDOWS HDR WHILE THE GAME RUNS"
                                                : "WIDE BRIGHTNESS RANGE ON AN HDR DISPLAY"});
        if (render.hdr) {
            std::snprintf(text, sizeof(text), "%u NITS", std::clamp(render.paper_white, 80u, 500u));
            rows.push_back({"PAPER WHITE", text,
                            [](RenderConfig& draft, int delta) {
                                draft.paper_white = static_cast<unsigned>(std::clamp(static_cast<int>(draft.paper_white) + delta * 10, 80, 500));
                            },
                            "BRIGHTNESS OF THE PICTURE'S WHITE. RAISE IT IN A BRIGHT ROOM"});
            // The display's own peak and black found on test patterns, and the paper white over the game: only on an
            // HDR picture (HDR applied, and not held SDR by frame generation).
            const bool ready = state.hdr_in_use && state.hdr_active;
            std::function<void(RenderConfig&, unsigned)> calibrate;
            if (ready) {
                calibrate = [&host](RenderConfig& draft, unsigned) { host.calibrate_hdr(draft); };
            }
            rows.push_back(button_row("HDR CALIBRATION", {ready ? "CALIBRATE" : "-CALIBRATE"}, std::move(calibrate),
                                      ready                ? "MATCHES THE PICTURE TO THIS DISPLAY'S BRIGHTEST AND DARKEST LEVELS"
                                      : !state.hdr_in_use ? "APPLY HDR FIRST"
                                                           : waiting));
        }
    }
    // 10 bits a channel to an SDR display: smoother skies and shadows. An HDR picture is 10 bits already: not shown then.
    if (state.ten_bit_offered && !(render.hdr && state.hdr_offered)) {
        const bool waits = state.ten_bit_in_use && !state.ten_bit_active;
        rows.push_back({"10-BIT OUTPUT", render.ten_bit_output ? "ON" : "OFF",
                        [](RenderConfig& draft, int) { draft.ten_bit_output = !draft.ten_bit_output; },
                        render.ten_bit_output && waits ? "WAITING: THE DISPLAY OR FRAME GENERATION KEEPS IT AT EIGHT BITS"
                                                       : "TEN BITS A CHANNEL TO THE DISPLAY: SMOOTHER SKIES AND SHADOWS"});
    }
    return rows;
}


}  // namespace galaxy::ui
