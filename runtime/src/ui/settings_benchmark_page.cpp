// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// settings_benchmark_page.h: the benchmark's results window, page by page.
#include "galaxy/ui/settings_benchmark_page.h"

#include "galaxy/benchmark_compare.h"
#include "galaxy/benchmark_stats.h"
#include "galaxy/render/render_config.h"
#include "galaxy/ui/gpu_pass_label.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <ctime>
#include <string_view>

namespace galaxy::ui {
namespace {

// `value` with `decimals` places and a decimal point in every locale (the game's text keeps it: "S.#_MS").
std::string fixed(double value, unsigned decimals) {
    if (!std::isfinite(value)) return "0";
    unsigned scale = 1u;
    for (unsigned i = 0u; i < decimals; ++i) scale *= 10u;
    const bool negative = value < 0.0;
    const long long units = std::llround(std::fabs(value) * scale);
    std::string text = std::to_string(units / scale);
    if (decimals != 0u) {
        std::string part = std::to_string(units % scale);
        text += '.' + std::string(decimals - part.size(), '0') + part;
    }
    return negative && units != 0 ? '-' + text : text;
}

// A frame rate: whole above 100, one place below (57.6 FPS reads against 60).
std::string fps(double value) {
    return fixed(value, value < 100.0 ? 1u : 0u) + " FPS";
}

// A low's frame rate; "-" for none (a result written before it was measured).
std::string low_fps(double value) {
    return value > 0.0 ? fps(value) : std::string("\"-");
}

// A time in milliseconds: two places under 10, one under 100, whole above.
std::string ms(double value) {
    return fixed(value, value < 10.0 ? 2u : value < 100.0 ? 1u : 0u) + " MS";
}

// A name shown as it is in a cell: no tab, line break or leading mark of the table's own. Longer than `most` bytes, it
// is cut at a character's start and ends in "...".
std::string name_cell(std::string_view text, std::size_t most = 64u) {
    std::string out = "\"";
    for (const char c : text) {
        out += c == '\t' || c == '\n' || c == '\r' ? ' ' : c;
    }
    if (out.size() > most + 1u) {
        std::size_t cut = most + 1u - 3u;
        while (cut > 1u && (static_cast<unsigned char>(out[cut]) & 0xC0u) == 0x80u) --cut;
        out.resize(cut);
        while (out.size() > 1u && (out.back() == ' ' || out.back() == '(' || out.back() == '-' || out.back() == ',')) {
            out.pop_back();
        }
        out += "...";
    }
    return out;
}

// A stage id the game names, left aligned (printable ASCII only: the result file's own check).
std::string stage_cell(const std::string& id) {
    std::string out = "<@";
    for (const char c : id) {
        if (c > ' ' && c < 0x7F) out += c;
    }
    return out;
}

void line(std::string& table, std::initializer_list<std::string_view> cells) {
    if (!table.empty()) table += '\n';
    bool first = true;
    for (const std::string_view cell : cells) {
        if (!first) table += '\t';
        table += cell;
        first = false;
    }
}

// A heading cell: the text, marked (the table's marks are added here, so the text tool sees each text as it is shown).
std::string heading(std::string_view text) {
    return "#" + std::string(text);
}

// A heading cell, left aligned.
std::string left_heading(std::string_view text) {
    return "#<" + std::string(text);
}

// Two groups side by side (a narrow window stacks them): each line of one beside the same line of the other, the second's
// first cell marked as its start. Every line of a group has as many cells as its first.
using Group = std::vector<std::vector<std::string>>;
void two_groups(std::string& table, const Group& left, const Group& right) {
    const std::size_t columns = left.empty() ? 0u : left.front().size();
    for (std::size_t i = 0u; i < std::max(left.size(), right.size()); ++i) {
        if (!table.empty()) table += '\n';
        for (std::size_t c = 0u; c < columns; ++c) {
            if (i < left.size()) table += left[i][c];
            table += '\t';
        }
        if (i >= right.size()) {
            table.pop_back();
            continue;
        }
        table += '|';
        for (std::size_t c = 0u; c < right[i].size(); ++c) {
            if (c != 0u) table += '\t';
            table += right[i][c];
        }
    }
}

const char* limiter_text(const bench::PartView& part) {
    if (part.frame_limited) return "FRAME RATE LIMIT";
    if (part.limiter == "gpu") return "THE GRAPHICS CARD";
    if (part.limiter == "render thread") return "THE RENDER THREAD";
    if (part.limiter == "game thread") return "THE GAME THREAD";
    if (part.limiter == "display") return "THE DISPLAY'S REFRESH RATE";
    if (part.limiter == "game frames") return "THE GAME'S 60 FPS LIMIT";
    return part.limiter_basis == "undetermined" ? "NOT DETERMINED" : "WAITING ON THE SYSTEM";
}

// The test a result ran; "-" for one that does not say.
const char* test_text(const std::string& mode) {
    if (mode == bench::kTestModeNames[static_cast<std::size_t>(bench::TestMode::AsPlayed)]) return "AS PLAYED";
    if (mode == bench::kTestModeNames[static_cast<std::size_t>(bench::TestMode::Throughput)]) return "NO FRAME RATE LIMIT";
    return "\"-";
}

const char* renderer_name(const std::string& backend) {
    if (backend == "d3d12") return "Direct3D 12";
    if (backend == "d3d11") return "Direct3D 11";
    if (backend == "vulkan") return "Vulkan";
    if (backend == "metal") return "Metal";
    return "-";
}

// The part the summary and the time page read: the player's settings.
const bench::PartView& main_part(const bench::ResultView& r) {
    return r.yours;
}

BenchmarkPage summary_page(const bench::ResultView& r, const BenchmarkClock& clock) {
    BenchmarkPage page{"SUMMARY", {}, true};
    line(page.table, {"RESULT", benchmark_outcome(r)});
    if (r.status == "failed" && r.failure.rfind("the game did not enter", 0) == 0) {
        line(page.table, {"REASON", "A STAGE DID NOT LOAD"});
    }
    const bench::PartView& part = main_part(r);
    if (part.present && !part.stages.empty()) {
        // What "target" means here: the verdict's own rule (benchmark_stats.h verdict_of).
        static_assert(bench::kFitsLowFps == 58.0);
        if (r.verdict == "fits" || r.verdict == "below_target" || r.verdict == "cpu_bound") {
            line(page.table, {"TARGET", "60 FPS, 1% LOW OF 58 OR MORE"});
        }
        if (!r.test_mode.empty()) line(page.table, {"TEST MODE", test_text(r.test_mode)});
        line(page.table, {"AVERAGE", fps(part.average_fps)});
        if (part.low_10_fps > 0.0) line(page.table, {"10% LOW", fps(part.low_10_fps)});
        line(page.table, {"1% LOW", fps(part.low_1_fps)});
        // The game's own steps: interpolated pictures can hold the frame rate while the game falls behind.
        if (part.steps_per_s > 0.0) {
            line(page.table, {"GAME STEPS A SECOND", fixed(part.steps_per_s, 1u)});
            line(page.table, {"GAME STEPS, 1% LOW", fixed(part.steps_low_1, 1u)});
        }
        // The same judged on its own, whatever the pictures did.
        if (part.simulation == "holds") line(page.table, {"GAME SPEED", "FULL SPEED"});
        if (part.simulation == "behind") line(page.table, {"GAME SPEED", "SLOWED DOWN"});
        line(page.table, {"99TH PERCENTILE FRAME TIME", ms(part.p99_ms)});
        line(page.table, {"STUTTERS (OVER 25 MS)", std::to_string(part.stutters)});
        line(page.table, {"LIMITED BY", limiter_text(part)});
        if (part.limiter_basis == "estimated") line(page.table, {"", "ESTIMATED: THIS DEVICE TELLS NO GPU TIMES"});
    }
    if (const std::string when = clock ? clock(r.created_utc) : std::string(); !when.empty()) {
        line(page.table, {"RUN ON", name_cell(when)});
    }
    return page;
}

void stage_lines(std::string& table, const bench::PartView& part, std::string_view title) {
    line(table, {heading(title)});
    unsigned number = 1u;
    for (const bench::StageView& stage : part.stages) {
        line(table, {std::to_string(number++), stage_cell(stage.stage), fps(stage.average_fps), low_fps(stage.low_10_fps),
                     fps(stage.low_1_fps), ms(stage.p99_ms)});
    }
    line(table, {"", left_heading("ALL STAGES"), heading(fps(part.average_fps)), heading(low_fps(part.low_10_fps)),
                 heading(fps(part.low_1_fps)), heading(ms(part.p99_ms))});
}

BenchmarkPage stages_page(const bench::ResultView& r) {
    BenchmarkPage page{"STAGES", {}, false};
    line(page.table, {"", left_heading("STAGE"), heading("AVERAGE"), heading("10% LOW"), heading("1% LOW"),
                      heading("99TH PERCENTILE")});
    if (r.yours.present && !r.yours.stages.empty()) {
        stage_lines(page.table, r.yours, "YOUR SETTINGS");
    } else {
        line(page.table, {"", "NO STAGE WAS MEASURED"});
    }
    return page;
}

BenchmarkPage time_page(const bench::ResultView& r) {
    BenchmarkPage page{"WHERE THE TIME GOES", {}, false};
    const bench::PartView& part = main_part(r);
    Group time;
    if (part.present && !part.stages.empty()) {
        // Each feature's passes under its one name, slowest first; a feature under 0.005 ms a frame is left out.
        std::vector<std::pair<std::string, double>> features;
        double total = 0.0;
        for (const auto& [pass, pass_ms] : part.gpu_passes) {
            if (!(pass_ms > 0.0)) continue;
            const char* const label = gpu_pass_label(pass);
            const std::string cell = label != nullptr ? std::string(label) : name_cell(pass, 24u);
            const auto at = std::find_if(features.begin(), features.end(), [&](const auto& f) { return f.first == cell; });
            if (at == features.end()) {
                features.emplace_back(cell, pass_ms);
            } else {
                at->second += pass_ms;
            }
            total += pass_ms;
        }
        std::stable_sort(features.begin(), features.end(), [](const auto& a, const auto& b) { return a.second > b.second; });
        features.erase(std::find_if(features.begin(), features.end(), [](const auto& f) { return f.second < 0.005; }),
                       features.end());
        if (!features.empty()) {
            time.push_back({heading("GRAPHICS CARD, EACH FRAME"), ""});
            constexpr std::size_t kFeaturesShown = 6u;
            for (std::size_t i = 0u; i < features.size() && i < kFeaturesShown; ++i) {
                time.push_back({features[i].first,
                                ms(features[i].second) + " (" + fixed(features[i].second * 100.0 / total, 0u) + "%)"});
            }
        }
        const std::string processor = heading("PROCESSOR, EACH FRAME");
        time.push_back({processor, ""});
        if (part.game_ms >= 0.0) time.push_back({"GAME THREAD", ms(part.game_ms)});
        if (part.render_ms >= 0.0) time.push_back({"RENDER THREAD", ms(part.render_ms)});
        if (part.audio_ms >= 0.0) time.push_back({"AUDIO", ms(part.audio_ms)});
        if (time.back().front() == processor) time.pop_back();
    }
    Group device;
    device.push_back({heading("HARDWARE"), ""});
    if (!r.gpu.empty()) device.push_back({"GRAPHICS CARD", name_cell(r.gpu)});
    if (!r.driver.empty()) device.push_back({"DRIVER", name_cell(r.driver, 40u)});
    if (r.gpu_memory_peak_mb != 0u) device.push_back({"VIDEO MEMORY USED", std::to_string(r.gpu_memory_peak_mb) + " MB"});
    if (!r.cpu.empty()) device.push_back({"PROCESSOR", name_cell(r.cpu)});
    if (r.logical_cores != 0u) device.push_back({"LOGICAL PROCESSORS", std::to_string(r.logical_cores)});
    if (r.ram_mb != 0u) device.push_back({"MEMORY", fixed(r.ram_mb / 1024.0, 0u) + " GB"});
    if (!r.os.empty()) device.push_back({"SYSTEM", name_cell(r.os, 48u)});
    device.push_back({"RENDERER", name_cell(renderer_name(r.backend))});
    if (r.output_width != 0u && r.output_height != 0u) {
        std::string display = std::to_string(r.output_width) + "X" + std::to_string(r.output_height);
        if (r.refresh_hz > 0.0) display += ", " + fixed(r.refresh_hz, 0u) + " HZ";
        device.push_back({"DISPLAY", display});
    }
    // The time on the left, the device on the right; with no time measured, the device alone.
    if (time.empty()) {
        for (const auto& row : device) line(page.table, {row[0], row[1]});
    } else {
        two_groups(page.table, time, device);
    }
    return page;
}

const char* on_off(bool on) {
    return on ? "ON" : "OFF";
}

// A name of one of render_config.h's lists as the menu's rows say it: `shown` beside `names`, "-" for one not known.
template <std::size_t N>
const char* choice_text(const std::string& name, const char* const (&names)[N], const char* const (&shown)[N]) {
    for (std::size_t i = 0u; i < N; ++i) {
        if (name == names[i]) return shown[i];
    }
    return "\"-";
}

// The settings as the menu's Graphics and Display pages name them, in those pages' sections: the player's beside what ran.
// What ran is what the renderer told (ObservedView) where it tells it, else the settings the run measured with (a run with
// no frame rate limit presents its own way). A setting the result does not know has no line, nor one whose row the menu
// does not show either: anti-aliasing and MSAA under a temporal upscaler, MSAA and ambient occlusion under ray tracing.
BenchmarkPage settings_page(const bench::ResultView& r) {
    BenchmarkPage page{"SETTINGS", {}, false};
    const bench::PartView& part = main_part(r);
    const bench::SettingsView& asked = r.settings.known ? r.settings : part.settings;
    const bench::SettingsView& with = part.settings.known ? part.settings : asked;
    const bench::ObservedView& ran = part.observed;
    if (!asked.known) {
        line(page.table, {"NO STAGE WAS MEASURED"});
        return page;
    }
    const bool measured = part.present && !part.stages.empty();
    const bool traced = asked.look == "ray_traced";
    // What ran: its value, or that the stages did not all run the same.
    const auto seen = [&](bool known, std::string value) {
        return known ? std::move(value) : std::string(ran.varied ? "VARIED" : "\"-");
    };
    const auto used = [&](std::string value) { return measured ? std::move(value) : std::string("\"-"); };
    const auto head = [](Group& group, std::string_view title) {
        // The columns' names over each group's first section alone.
        const bool first = group.empty();
        group.push_back({heading(title), first ? heading("YOUR SETTINGS") : "", first ? heading("IN USE") : ""});
    };

    Group graphics;
    head(graphics, "GRAPHICS");
    static constexpr const char* kLooks[] = {"ORIGINAL", "ENHANCED", "RAY TRACED"};
    if (!asked.look.empty()) {
        const std::string look = choice_text(asked.look, render::kLookNames, kLooks);
        graphics.push_back({"LOOK", look, !traced || !ran.known ? used(look)
                                          : !measured ? "\"-"
                                                      : seen(ran.ray_tracing.has_value(), ran.ray_tracing.value_or(false) ? "RAY TRACED" : "NOT RUNNING")});
    }
    if (!asked.upscaler_chosen.empty()) {
        static constexpr const char* kUpscalers[] = {"AUTO", "OFF", "\"DLSS", "\"FSR 3.1", "\"XeSS", "\"MetalFX", "\"SGSR 2", "\"FSR 1"};
        graphics.push_back({"UPSCALING", choice_text(asked.upscaler_chosen, render::kUpscalerNames, kUpscalers),
                            seen(!ran.upscaler.empty(), ran.upscaler == "none" ? std::string("OFF") : name_cell(ran.upscaler))});
    }
    // The menu's two sizes: the picture's, then the 3D scene's as a share of it. An older result has no share.
    const auto size = [](unsigned width, unsigned height) { return std::to_string(width) + "X" + std::to_string(height); };
    const std::string picture = asked.internal_height != 0u ? "\"" + std::to_string(asked.internal_height) + "p" : std::string("NATIVE");
    const std::string scene = seen(ran.scene_width != 0u, size(ran.scene_width, ran.scene_height));
    const bool shared = asked.render_scale.has_value();
    graphics.push_back({"INTERNAL RESOLUTION", picture,
                        !shared                       ? scene
                        : asked.internal_height != 0u ? used(picture)
                                                      : used(part.output_width != 0u ? size(part.output_width, part.output_height) : picture)});
    if (shared) graphics.push_back({"RENDER SCALE", std::to_string(*asked.render_scale) + "%", scene});
    if (asked.dynamic_resolution) {
        const bool runs = ran.dynamic_resolution.value_or(false);
        graphics.push_back({"DYNAMIC RESOLUTION", on_off(*asked.dynamic_resolution),
                            seen(ran.dynamic_resolution.has_value(),
                                 runs && ran.resolution_share ? fixed(*ran.resolution_share * 100.0, 0u) + "%" : std::string(on_off(runs)))});
    }
    const bool temporal = !ran.upscaler.empty() && ran.upscaler != "none" && ran.upscaler != "FSR 1";
    if (!temporal) {
        static constexpr const char* kSmoothing[] = {"OFF", "SMAA", "AUTO", "FXAA"};
        const auto smoothing = [&](const bench::SettingsView& s) { return kSmoothing[std::min<std::size_t>(s.aa, std::size(kSmoothing) - 1u)]; };
        graphics.push_back({"ANTI-ALIASING", smoothing(asked), used(smoothing(with))});
    }
    if (!temporal && !traced) {
        const auto samples = [](unsigned count) { return count <= 1u ? std::string("OFF") : std::to_string(count) + "X"; };
        graphics.push_back({"MSAA", samples(asked.msaa_samples), seen(ran.msaa_samples != 0u, samples(ran.msaa_samples))});
    }
    if (!traced) {
        const auto occlusion = [](const bench::SettingsView& s) {
            return !s.ambient_occlusion ? "OFF" : !s.ambient_occlusion_ssao ? "ON" : *s.ambient_occlusion_ssao ? "SSAO" : "GTAO";
        };
        graphics.push_back({"AMBIENT OCCLUSION", occlusion(asked), used(occlusion(with))});
    }

    Group rates;
    if (asked.max_fps) {
        // The menu's INTERPOLATION by the frame rate asked for (settings_model.cpp interpolation_of): none up to the game's own
        // rate, nor where the display is no faster.
        const auto interpolated = [&](const bench::SettingsView& s) {
            const double rate = !s.max_fps || *s.max_fps > 0.0 ? s.max_fps.value_or(0.0) : r.refresh_hz;
            return rate <= 0.0 || rate > 61.0;
        };
        const auto generated = [](unsigned mode) { return mode == 2u ? "FSR FRAME GENERATION" : "DLSS FRAME GENERATION"; };
        const auto limit = [](const bench::SettingsView& s) {
            return !s.max_fps ? std::string("\"-") : !std::isfinite(*s.max_fps) ? "UNLIMITED" : *s.max_fps > 0.0 ? fixed(*s.max_fps, 0u) + " FPS" : "MATCH REFRESH";
        };
        const bool between = asked.frame_generation != 0u || interpolated(asked);
        head(rates, "FRAME RATE");
        rates.push_back({"INTERPOLATION", asked.frame_generation != 0u ? generated(asked.frame_generation) : between ? "NATIVE" : "OFF",
                         seen(ran.frame_generation.has_value(), ran.frame_generation.value_or(false) ? generated(asked.frame_generation)
                                                                : interpolated(with)                 ? "NATIVE"
                                                                                                     : "OFF")});
        rates.push_back({between ? "TARGET FRAME RATE" : "FRAME RATE LIMIT", limit(asked), used(limit(with))});
    }

    Group display;
    if (!asked.present_mode.empty() || asked.hdr) head(display, "DISPLAY");
    if (!asked.present_mode.empty()) {
        static constexpr const char* kModes[] = {"ON", "HALF THE REFRESH RATE", "FAST", "OFF"};
        // A display that always waits does so whatever was chosen.
        display.push_back({"VSYNC", choice_text(asked.present_mode, render::kPresentModeNames, kModes),
                           used(with.vsync_interval == 0u && ran.waits_for_refresh.value_or(false) ? "ON"
                                : with.vsync_interval == 0u && with.present_mode != "fast"         ? "OFF"
                                                                                                   : choice_text(with.present_mode, render::kPresentModeNames, kModes))});
    }
    if (asked.hdr) display.push_back({"HDR", on_off(*asked.hdr), seen(ran.hdr.has_value(), on_off(ran.hdr.value_or(false)))});

    Group rays;
    if (traced) {
        static constexpr const char* kPresets[] = {"LOW", "MEDIUM", "HIGH", "ULTRA", "CUSTOM"};
        static constexpr const char* kLevels[] = {"OFF", "LOW", "MEDIUM", "HIGH", "ULTRA"};
        static constexpr const char* kParts[render::kRtParts] = {"SUN SHADOWS", "LOCAL AND EMISSIVE LIGHTS", "SKY AND INDIRECT LIGHTING",
                                                                "REFLECTIONS", "WATER, GLASS AND CRYSTALS", "VOLUMETRICS"};
        static constexpr const char* kDenoisers[] = {"AUTO", "RAY RECONSTRUCTION", "BUILT-IN"};
        const bool runs = ran.ray_tracing.value_or(measured);
        head(rays, "RAY TRACING");
        if (!asked.rt_preset.empty()) {
            rays.push_back({"RAY TRACING PRESET", choice_text(asked.rt_preset, render::kRtPresetNames, kPresets),
                            used(!runs ? "NOT RUNNING" : choice_text(with.rt_preset, render::kRtPresetNames, kPresets))});
        }
        const auto level = [](const bench::SettingsView& s, std::size_t at) {
            return at < s.rt_levels.size() && s.rt_levels[at] < std::size(kLevels) ? kLevels[s.rt_levels[at]] : "\"-";
        };
        for (std::size_t p = 0u; p < asked.rt_levels.size() && p < std::size(kParts); ++p) {
            rays.push_back({kParts[p], level(asked, p), used(runs ? level(with, p) : "OFF")});
        }
        if (!asked.rt_denoiser.empty()) {
            const std::string cleaned = ran.denoiser == "ray reconstruction" ? "RAY RECONSTRUCTION"
                                        : ran.denoiser == "metalfx denoised" ? "METALFX"
                                        : ran.denoiser == "built-in"         ? "BUILT-IN"
                                                                             : "NOT RUNNING";
            rays.push_back({"DENOISER", choice_text(asked.rt_denoiser, render::kRtDenoiserNames, kDenoisers), seen(!ran.denoiser.empty(), cleaned)});
        }
    }

    // Two groups about as long as each other: the picture's settings beside the rest; with ray tracing, its own beside the
    // picture's, and each other section, in order, under the side that is then shorter. Each side has the columns' names
    // over it, so a section that now starts one gets them.
    Group left = std::move(graphics);
    Group right = traced ? std::move(rays) : Group{};
    for (Group* const group : {&rates, &display}) {
        if (group->empty()) continue;
        Group& to = left.size() < right.size() ? left : right;
        group->front()[1] = to.empty() ? heading("YOUR SETTINGS") : "";
        group->front()[2] = to.empty() ? heading("IN USE") : "";
        to.insert(to.end(), group->begin(), group->end());
    }
    if (right.empty()) {
        for (const auto& row : left) line(page.table, {row[0], row[1], row[2]});
    } else {
        two_groups(page.table, left, right);
    }
    return page;
}

BenchmarkPage runs_page(const std::vector<bench::ResultView>& runs, std::size_t shown, const BenchmarkClock& clock) {
    BenchmarkPage page{"EARLIER RUNS", {}, false};
    line(page.table, {heading("DATE"), left_heading("RENDERER"), left_heading("TEST MODE"), heading("AVERAGE"), heading("10% LOW"),
                      heading("1% LOW")});
    for (std::size_t i = 0u; i < runs.size() && i < bench::kKeptResults; ++i) {
        const bench::ResultView& r = runs[i];
        const bench::PartView& part = main_part(r);
        const std::string mark = i == shown ? "*" : "";
        std::string when = clock ? clock(r.created_utc) : std::string();
        if (when.empty()) when = "-";
        const bool measured = r.status == "complete" && part.present && !part.stages.empty();
        line(page.table, {mark + name_cell(when), mark + "<" + name_cell(renderer_name(r.backend)), mark + "<" + test_text(r.test_mode),
                          mark + (measured ? fps(part.average_fps) : benchmark_outcome(r)),
                          mark + (measured ? low_fps(part.low_10_fps) : std::string("\"-")),
                          mark + (measured ? fps(part.low_1_fps) : std::string("\"-"))});
    }
    return page;
}

// The shown run beside another: each figure of both, the better one marked, and how far apart they are in percent of the
// other run's; then each stage's average.
BenchmarkPage compare_page(const std::vector<bench::ResultView>& runs, std::size_t shown, std::size_t other,
                           const BenchmarkClock& clock) {
    BenchmarkPage page{"TWO RUNS COMPARED", {}, false, static_cast<int>(other)};
    const bench::ResultView& a = runs[shown];
    const bench::ResultView& b = runs[other];
    const bench::Comparison compared = bench::compare_results(a, b);
    const auto when = [&](const bench::ResultView& r) {
        const std::string time = clock ? clock(r.created_utc) : std::string();
        return heading(name_cell(time.empty() ? "-" : time));
    };
    line(page.table, {"", when(a), when(b), heading("CHANGE")});
    line(page.table, {"RENDERER", name_cell(renderer_name(a.backend)), name_cell(renderer_name(b.backend))});
    const auto row = [&](const std::string& label, const bench::Compared& c) {
        const auto value = [&](double v) {
            return c.unit == "fps" ? fps(v) : c.unit == "ms" ? ms(v) : fixed(v, c.unit == "per_s" ? 1u : 0u);
        };
        const bench::Better better = c.better();
        // A count has no percent of nothing: how many more.
        const bool percent = c.second != 0.0;
        const double change = percent ? c.percent() : c.difference();
        std::string apart = fixed(change, percent ? 1u : 0u);
        if (change > 0.0 && apart.find_first_not_of("0.") != std::string::npos) apart.insert(apart.begin(), '+');
        line(page.table, {label, (better == bench::Better::First ? "*" : "") + value(c.first),
                          (better == bench::Better::Second ? "*" : "") + value(c.second), "\"" + apart + (percent ? "%" : "")});
    };
    static constexpr std::pair<std::string_view, const char*> kRows[] = {
        {"average_fps", "AVERAGE"},        {"low_10_fps", "10% LOW"},           {"low_1_fps", "1% LOW"},
        {"p99_ms", "99TH PERCENTILE"},     {"stutters", "STUTTERS (OVER 25 MS)"}, {"gpu_ms", "GRAPHICS CARD"},
        {"game_thread_ms", "GAME THREAD"}, {"render_thread_ms", "RENDER THREAD"}};
    for (const auto& [name, label] : kRows) {
        for (const bench::Compared& c : compared.run) {
            if (c.name == name) row(label, c);
        }
    }
    if (!compared.stages.empty()) {
        line(page.table, {left_heading("STAGE"), heading("AVERAGE"), heading("AVERAGE"), ""});
        for (const bench::ComparedStage& stage : compared.stages) {
            for (const bench::Compared& c : stage.figures) {
                if (c.name == "average_fps") row(stage_cell(stage.stage), c);
            }
        }
    }
    return page;
}

}  // namespace

void add_export_line(BenchmarkPage& page, std::string_view name) {
    if (name.empty()) {
        line(page.table, {"THE FILE COULD NOT BE WRITTEN"});
    } else {
        line(page.table, {"SAVED AS", name_cell(name, 80u)});
    }
}

std::string benchmark_local_time(const std::string& created_utc) {
    // benchmark.cpp writes %Y-%m-%dT%H:%M:%SZ.
    if (created_utc.size() != 20u || created_utc[4] != '-' || created_utc[7] != '-' || created_utc[10] != 'T' ||
        created_utc[13] != ':' || created_utc[16] != ':' || created_utc[19] != 'Z') {
        return {};
    }
    const auto field = [&](std::size_t at, std::size_t count, int& out) {
        out = 0;
        for (std::size_t i = at; i < at + count; ++i) {
            if (created_utc[i] < '0' || created_utc[i] > '9') return false;
            out = out * 10 + (created_utc[i] - '0');
        }
        return true;
    };
    std::tm utc{};
    int year = 0, month = 0;
    if (!field(0, 4, year) || !field(5, 2, month) || !field(8, 2, utc.tm_mday) || !field(11, 2, utc.tm_hour) ||
        !field(14, 2, utc.tm_min) || !field(17, 2, utc.tm_sec) || month < 1 || month > 12 || utc.tm_mday < 1 ||
        utc.tm_mday > 31 || utc.tm_hour > 23 || utc.tm_min > 59 || utc.tm_sec > 60) {
        return {};
    }
    utc.tm_year = year - 1900;
    utc.tm_mon = month - 1;
#if defined(_WIN32)
    const std::time_t time = _mkgmtime(&utc);
#else
    const std::time_t time = timegm(&utc);
#endif
    std::tm local{};
#if defined(_WIN32)
    if (time == static_cast<std::time_t>(-1) || localtime_s(&local, &time) != 0) return {};
#else
    if (time == static_cast<std::time_t>(-1) || localtime_r(&time, &local) == nullptr) return {};
#endif
    char text[32]{};
    if (std::strftime(text, sizeof(text), "%Y-%m-%d %H:%M", &local) == 0u) return {};
    return text;
}

std::string benchmark_outcome(const bench::ResultView& r) {
    if (r.status == "aborted") return r.failure == "stopped" ? "STOPPED BEFORE THE END" : "CLOSED BEFORE THE END";
    if (r.status != "complete") return "DID NOT FINISH";
    // Figures of no one configuration are no verdict, whatever an older result called it.
    if (r.yours.present && !r.yours.stages.empty() && !r.one_configuration) return "THE SETTINGS CHANGED DURING THE RUN";
    if (r.verdict == "fits") return "MEETS 60 FPS TARGET";
    if (r.verdict == "cpu_bound") return "LIMITED BY THE PROCESSOR";
    if (r.verdict == "below_target") return "DROPS BELOW 60 FPS";
    return "NOTHING WAS MEASURED";
}

std::vector<BenchmarkPage> benchmark_pages(const std::vector<bench::ResultView>& runs, std::size_t shown,
                                           const BenchmarkClock& clock) {
    std::vector<BenchmarkPage> pages;
    if (shown >= runs.size()) return pages;
    const bench::ResultView& r = runs[shown];
    pages.push_back(summary_page(r, clock));
    pages.push_back(stages_page(r));
    pages.push_back(time_page(r));
    pages.push_back(settings_page(r));
    pages.push_back(runs_page(runs, shown, clock));
    for (std::size_t other = 0u; other < runs.size() && other < bench::kKeptResults; ++other) {
        if (other != shown && bench::can_compare(r, runs[other])) pages.push_back(compare_page(runs, shown, other, clock));
    }
    return pages;
}

}  // namespace galaxy::ui
