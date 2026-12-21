// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The benchmark's measures (benchmark.h, render/gpu_pass_times.h): each on numbers worked out by hand, and each with a
// planted fault its check must refuse. A check that a fault passes is no check: the last test runs them all and fails
// when any is let through.
#include "galaxy/benchmark.h"
#include "galaxy/benchmark_arrival.h"
#include "galaxy/benchmark_plan.h"
#include "galaxy/benchmark_settings.h"
#include "galaxy/strict_json.h"

#include <array>
#include <cmath>
#include <iostream>
#include <limits>
#include <optional>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

namespace {

namespace bench = galaxy::bench;
namespace render = galaxy::render;
using bench::RenderPart;
using render::FrameBucket;

void check(bool value, const std::string& label) {
    if (!value) throw std::runtime_error(label);
}

bool near(double a, double b, double tolerance = 1e-9) {
    return std::abs(a - b) <= tolerance;
}

bool says(const std::string& text, std::string_view part) {
    return text.find(part) != std::string::npos;
}

bool says(const std::vector<std::string>& texts, std::string_view part) {
    for (const std::string& text : texts) {
        if (says(text, part)) return true;
    }
    return false;
}

double number_at(const galaxy::json::Value& value, std::string_view key) {
    const galaxy::json::Value* const found = value.find(key);
    check(found != nullptr, "the JSON has no " + std::string(key));
    return found->number_or(std::numeric_limits<double>::quiet_NaN());
}

// 1000 frames: 989 of 5 ms, 10 of 20 ms and one of 100 ms, the slow ones spread among the rest.
std::vector<double> known_frames() {
    std::vector<double> frames(1000u, 5.0);
    for (std::size_t i = 0; i < 10u; ++i) frames[i * 97u + 3u] = 20.0;
    frames[500] = 100.0;
    return frames;
}

// ---- the steps ----

std::string steps_of(const std::vector<bench::Item>& items) {
    std::string out;
    for (const bench::Item& item : items) {
        out += (out.empty() ? "" : " ") + item.stage.id;
        if (item.stage.grand) out += "+grand6";
        if (item.kind == bench::Kind::Probe) out += "+probe" + std::to_string(static_cast<unsigned>(item.probe));
        if (item.kind == bench::Kind::Thermal) out += "+again";
    }
    return out;
}

void plan_tests() {
    const std::string built_in = "AstroGalaxy+grand6 CosmosGardenGalaxy HeavenlyBeachGalaxy SandClockGalaxy OceanFloaterLandGalaxy "
                                 "IceVolcanoGalaxy BattleShipGalaxy HoneyBeeKingdomGalaxy";
    // The menu's run: the eight stages in order and no probe, whatever lies beside the pak.
    const std::string file = "CosmosGardenGalaxy 1 stage 5\nBattleShipGalaxy 1 probe 3\nCosmosGardenGalaxy 1 again 5\n";
    for (const std::optional<std::string>& beside : {std::optional<std::string>(), std::optional<std::string>(file), std::optional<std::string>("")}) {
        const bench::ChosenList menu = bench::choose_stages(false, beside);
        check(!menu.from_file && !menu.file_refused, "the menu's run takes no file");
        check(steps_of(bench::plan_steps(menu.list, false)) == built_in, "the menu's steps: " + steps_of(bench::plan_steps(menu.list, false)));
        check(bench::plan_steps(menu.list, false).size() == bench::kBuiltInStageCount, "as many as it says");
    }
    // The command line's: the file where one names a stage, its probe and its stage again; else the built-in stages and probe.
    const bench::ChosenList own = bench::choose_stages(true, file);
    check(own.from_file && steps_of(bench::plan_steps(own.list, true)) ==
                               "CosmosGardenGalaxy BattleShipGalaxy+probe0 BattleShipGalaxy+probe1 BattleShipGalaxy+probe2 BattleShipGalaxy+probe3 "
                               "BattleShipGalaxy+probe4 BattleShipGalaxy+probe5 BattleShipGalaxy+probe6 CosmosGardenGalaxy+again",
          "the file's steps: " + steps_of(bench::plan_steps(own.list, true)));
    const bench::ChosenList malformed = bench::choose_stages(true, "no such stage\nBattleShipGalaxy 1 probe 3\n");
    check(malformed.file_refused && !malformed.from_file, "a file that names no stage is refused");
    const std::vector<bench::Item> whole = bench::plan_steps(malformed.list, true);
    check(whole.size() == 15u, "and the built-in stages run with the probe");
    // The probe follows its own stage, so no travel parts them; Honeyhive stays last.
    check(whole[6].stage.id == "BattleShipGalaxy" && whole[6].kind == bench::Kind::Scene && whole[7].kind == bench::Kind::Probe &&
              whole[13].kind == bench::Kind::Probe && whole[14].stage.id == "HoneyBeeKingdomGalaxy",
          "the probe right after its stage");
    // One row, a row written twice, and a list with no probe row.
    check(steps_of(bench::plan_steps(bench::parse_stages("SandClockGalaxy 1 stage 5\n"), true)) == "SandClockGalaxy", "one row, no probe");
    const bench::StageList twice = bench::parse_stages("BattleShipGalaxy 1 stage 5\nBattleShipGalaxy 1 stage 5\nBattleShipGalaxy 1 probe 3\n");
    const std::vector<bench::Item> repeated = bench::plan_steps(twice, true);
    check(repeated.size() == 9u && repeated[1].kind == bench::Kind::Probe && repeated[8].kind == bench::Kind::Scene,
          "a stage twice is measured twice, the probe once");
    check(bench::plan_steps(twice, false).size() == 2u, "and no probe when none is asked for");
    check(bench::plan_steps(bench::parse_stages(""), true).empty(), "no list, no steps");
}

// ---- the scene a travel made ----

void arrival_tests() {
    bench::DirectArrival arrival;
    check(arrival.take("AstroGalaxy", 1, true) == 0u, "no travel asked: every scene opens as it does");
    const std::uint32_t first = arrival.ask("AstroGalaxy", 1);
    check(first != 0u && arrival.take("AstroGalaxy", 1, true) == first, "the scene the travel asked for");
    check(arrival.take("AstroGalaxy", 1, true) == 0u, "the same stage again (a lost life, a second visit) is not the travel's");
    const std::uint32_t second = arrival.ask("SandClockGalaxy", 1);
    check(second != first && arrival.take("SandClockGalaxy", 2, true) == 0u, "another star of the stage is not");
    check(arrival.take("SandClockGalaxy", 1, true) == 0u, "and a scene made between spends the travel");
    arrival.ask("SandClockGalaxy", 1);
    check(arrival.take("BattleShipGalaxy", 1, true) == 0u && arrival.take("SandClockGalaxy", 1, true) == 0u, "another stage likewise");
    arrival.ask("SandClockGalaxy", 1);
    check(arrival.take("SandClockGalaxy", 1, false) == 0u && arrival.take("SandClockGalaxy", 1, true) == 0u,
          "a run that stops, or a picture that shows: the scene opens as it does");
    arrival.ask("SandClockGalaxy", 1);
    arrival.call_off();
    check(arrival.take("SandClockGalaxy", 1, true) == 0u, "called off: the title's scene and every later one");
    arrival.ask("SandClockGalaxy", 1);
    const std::uint32_t again = arrival.ask("SandClockGalaxy", 1);
    check(arrival.take("SandClockGalaxy", 1, true) == again, "a travel asked for again is the last ask's");
    arrival.ask("AstroGalaxy", bench::DirectArrival::kGamesScenario);
    check(arrival.take("AstroGalaxy", 5, true) != 0u && arrival.take("AstroGalaxy", 5, true) == 0u, "the Observatory's scenario is the story's: any, once");
    arrival.ask("AstroGalaxy", bench::DirectArrival::kGamesScenario);
    check(arrival.take("SandClockGalaxy", 5, true) == 0u, "the stage is still the one asked for");
}

// ---- the settings a step asks for ----

void settings_tests() {
    render::RenderConfig player;
    player.chosen.look = render::Look::RayTraced;
    player.chosen.upscaler = render::UpscalerChoice::Dlss;
    player.chosen.render_scale = 50u;
    player.chosen.rt_preset = render::RtPreset::Custom;
    player.chosen.present_mode = render::PresentMode::Vsync;
    player.dynamic_resolution = true;
    render::derive_engine_fields(player, 0u);
    check(bench::same_settings(player, player), "the same settings");
    render::RenderConfig other = player;
    other.window_width += 100u;
    other.window_height += 100u;
    check(bench::same_settings(other, player), "the window's size is not a setting of the run's");
    const auto differs = [&](const char* what, auto&& change) {
        render::RenderConfig changed = player;
        change(changed);
        check(!bench::same_settings(changed, player), std::string("another ") + what + " is seen");
    };
    differs("render scale", [](render::RenderConfig& c) { c.chosen.render_scale = 67u; });
    differs("exact height", [](render::RenderConfig& c) { c.internal_height = 1080u; });
    differs("frame rate limit", [](render::RenderConfig& c) { c.max_fps = 30.0f; });
    differs("present mode", [](render::RenderConfig& c) { c.chosen.present_mode = render::PresentMode::Immediate; });
    differs("dynamic resolution", [](render::RenderConfig& c) { c.dynamic_resolution = false; });
    differs("denoiser", [](render::RenderConfig& c) { c.chosen.rt_denoiser = render::RtDenoiser::BuiltIn; });
    for (unsigned part = 0; part < render::kRtParts; ++part) {
        differs("ray tracing level", [part](render::RenderConfig& c) {
            c.chosen.rt_custom_levels[part] = static_cast<std::uint8_t>((c.chosen.rt_custom_levels[part] + 1u) % render::kRtPartLevels);
        });
    }

    // A probe draws at its exact lines whatever the player renders at.
    for (unsigned p = 0; p < static_cast<unsigned>(bench::ProbeCase::Count); ++p) {
        const auto which = static_cast<bench::ProbeCase>(p);
        const render::RenderConfig probe = bench::probe_config(player, which);
        check(probe.chosen.render_scale == 100u && probe.upscaler == 0u && probe.chosen.upscaler == render::UpscalerChoice::Off &&
                  !probe.dynamic_resolution && probe.frame_generation == 0u,
              "a probe at the whole render scale, nothing enlarging it");
        check(probe.internal_height == (which == bench::ProbeCase::Large ? 720u : 480u), "its lines");
        check((probe.msaa_samples == 4u) == (which == bench::ProbeCase::Msaa) && probe.ambient_occlusion == (which == bench::ProbeCase::Ao) &&
                  (probe.aa_mode == 1u) == (which == bench::ProbeCase::Smaa) && (probe.bloom != 0u) == (which == bench::ProbeCase::Bloom) &&
                  probe.enhanced_lighting == (which == bench::ProbeCase::Enhanced),
              "the one pass it prices, alone");
    }

    // The pixels as drawn: the targets' size and dynamic resolution's share of a side.
    const std::uint64_t extent = std::uint64_t{1920u} << 32u | 1080u;
    check(bench::drawn_pixels(extent, 16u) == 1920u * 1080u && bench::drawn_pixels(extent, 8u) == 960u * 540u, "the pixels drawn");
    check(bench::drawn_pixels(0u, 16u) == 0u, "no scene yet: none");
}

// ---- frame times ----

void frame_stats_tests() {
    const std::vector<double> frames = known_frames();
    const bench::FrameStats s = bench::frame_stats(frames);
    const double sum = 989.0 * 5.0 + 10.0 * 20.0 + 100.0;
    check(near(s.average_ms, sum / 1000.0), "mean");
    check(near(s.p50_ms, 5.0) && near(s.p95_ms, 5.0), "p50, p95");
    check(near(s.p99_ms, 20.0), "p99: the 990th of 1000 is the first slow one");
    check(near(s.worst_ms, 100.0), "worst");
    check(near(s.low_1_fps, 1000.0 / ((100.0 + 9.0 * 20.0) / 10.0)), "1% low: the slowest ten frames");
    check(near(s.low_01_fps, 10.0), "0.1% low: the slowest one");
    check(bench::check_frame_stats(s, frames).empty(), "the statistics are the list's own");
    check(bench::check_frame_stats(bench::FrameStats{}, {}).empty(), "nothing measured, nothing wrong");
    // A list shorter than a hundred frames, and one with frames that are no time.
    const std::vector<double> few{4.0, -1.0, 8.0, 0.0, std::numeric_limits<double>::infinity(), 6.0};
    check(bench::check_frame_stats(bench::frame_stats(few), few).empty(), "a short list with broken times");
    // A live run's count is seldom a whole ten, hundred or thousand: the lows hold at every count, each frame another time.
    std::vector<double> odd;
    for (std::size_t n = 1u; n <= 2111u; ++n) {
        odd.push_back(2.0 + static_cast<double>(n * 7919u % 2111u) / 100.0);
        if (const std::string fault = bench::check_frame_stats(bench::frame_stats(odd), odd); !fault.empty()) {
            check(false, "the statistics of " + std::to_string(n) + " frames: " + fault);
            break;
        }
    }
}

// A 1% low worked out wrongly in each of the ways it has been in other tools.
std::vector<std::string> planted_frame_stats() {
    std::vector<std::string> let_through;
    const std::vector<double> frames = known_frames();
    const bench::FrameStats right = bench::frame_stats(frames);
    const auto plant = [&](const char* what, const char* figure, auto&& change) {
        bench::FrameStats wrong = right;
        change(wrong);
        if (!says(bench::check_frame_stats(wrong, frames), figure)) let_through.push_back(what);
    };
    plant("1% low as the 99th percentile's rate", "low_1_fps", [](auto& s) { s.low_1_fps = 1000.0 / s.p99_ms; });
    plant("1% low as the average of frame rates", "low_1_fps", [](auto& s) { s.low_1_fps = (9.0 * 50.0 + 10.0) / 10.0; });
    plant("1% low over the fastest frames", "low_1_fps", [](auto& s) { s.low_1_fps = 200.0; });
    plant("1% low over 2% of the frames", "low_1_fps", [](auto& s) { s.low_1_fps = 1000.0 / ((100.0 + 200.0 + 45.0) / 20.0); });
    plant("0.1% low taken from the 1% low", "low_01_fps", [](auto& s) { s.low_01_fps = s.low_1_fps; });
    plant("average FPS as the average of frame rates", "average_fps",
          [](auto& s) { s.average_fps = (989.0 * 200.0 + 10.0 * 50.0 + 10.0) / 1000.0; });
    plant("p99 one rank low", "p99_ms", [](auto& s) { s.p99_ms = 5.0; });
    plant("the worst frame lost", "worst_ms", [](auto& s) { s.worst_ms = 20.0; });
    plant("a frame lost", "frames", [](auto& s) { s.frames -= 1u; });
    plant("a 1% low that is no number", "low_1_fps", [](auto& s) { s.low_1_fps = std::numeric_limits<double>::quiet_NaN(); });
    return let_through;
}

void missed_slot_tests() {
    const double slot = 1000.0 / 60.0;
    check(bench::missed_slots({slot, slot, slot}, slot) == 0u, "on time");
    check(bench::missed_slots({slot * 1.4, slot * 0.6}, slot) == 0u, "late, then early: none missed");
    check(bench::missed_slots({slot * 2.0}, slot) == 1u, "two slots: one missed");
    check(bench::missed_slots({slot * 2.1, slot, slot * 3.0}, slot) == 3u, "one and two");
    check(bench::missed_slots({4.0, 4.2, 3.9}, slot) == 0u, "faster than the slots");
    check(bench::missed_slots({slot * 5.0}, 0.0) == 0u, "no slot");
    check(bench::missed_slots({std::numeric_limits<double>::quiet_NaN(), std::numeric_limits<double>::infinity()}, slot) == 0u,
          "no times");
}

// ---- where the frame went ----

void breakdown_tests() {
    double parts[bench::kRenderParts] = {};
    parts[static_cast<unsigned>(RenderPart::Submit)] = 0.4;
    parts[static_cast<unsigned>(RenderPart::FrameWait)] = 1.0;
    parts[static_cast<unsigned>(RenderPart::Present)] = 0.3;
    parts[static_cast<unsigned>(RenderPart::Acquire)] = 0.2;
    parts[static_cast<unsigned>(RenderPart::PacingSleep)] = 0.5;
    parts[static_cast<unsigned>(RenderPart::TextureUpload)] = 0.1;
    parts[static_cast<unsigned>(RenderPart::GameWait)] = 0.3;
    const bench::FrameBreakdown b = bench::frame_breakdown(5.0, parts, 2.15, 4.4);
    check(near(b.cpu_submit_ms, 0.4) && near(b.gpu_wait_ms, 1.0) && near(b.present_wait_ms, 0.3), "submit, GPU wait, present");
    check(near(b.swapchain_acquire_ms, 0.2) && near(b.pacing_sleep_ms, 0.5), "acquire, pacing sleep");
    check(near(b.gpu_active_ms, 4.4) && near(b.other_calls_ms, 0.1), "the GPU's own, the other calls");
    check(near(b.game_wait_ms, 0.3) && near(b.render_work_ms, 2.15) && near(b.unexplained_ms, 0.05) && b.explained, "the thread's work explains the rest");
    check(bench::check_breakdown(b).empty(), "the parts are the frame");

    // A frame-generation hook or a display wait nobody marks: the thread sleeps 1.5 ms with no span around it.
    const bench::FrameBreakdown hidden = bench::frame_breakdown(6.5, parts, 2.15, 4.4);
    check(near(hidden.unexplained_ms, 1.55) && !hidden.explained, "a wait no span marks is told, not folded into work");
    check(bench::check_breakdown(hidden).empty(), "and still adds up");
    // Its CPU time not known: nothing may be called explained.
    check(!bench::frame_breakdown(5.0, parts, -1.0, 4.4).explained, "without the thread's CPU time nothing is explained");
}

std::vector<std::string> planted_breakdown() {
    std::vector<std::string> let_through;
    double parts[bench::kRenderParts] = {};
    parts[static_cast<unsigned>(RenderPart::Submit)] = 0.4;
    parts[static_cast<unsigned>(RenderPart::Present)] = 0.6;
    const bench::FrameBreakdown right = bench::frame_breakdown(5.0, parts, 4.0, 4.4);
    const auto plant = [&](const char* what, const char* word, auto&& change) {
        bench::FrameBreakdown wrong = right;
        change(wrong);
        if (!says(bench::check_breakdown(wrong), word)) let_through.push_back(what);
    };
    plant("the present's wait lost", "add up", [](auto& b) { b.present_wait_ms = 0.0; });
    plant("the present's wait counted twice", "add up", [](auto& b) { b.render_work_ms += b.present_wait_ms; });
    plant("a negative part", "no time", [](auto& b) { b.pacing_sleep_ms = -0.2; });
    plant("a part longer than the frame", "longer than its frame", [](auto& b) { b.swapchain_acquire_ms = 9.0; });
    plant("a part that is no number", "no time", [](auto& b) { b.cpu_submit_ms = std::numeric_limits<double>::quiet_NaN(); });
    // Two spans that overlap count one wait twice: the calls are longer than the frame.
    double twice[bench::kRenderParts] = {};
    twice[static_cast<unsigned>(RenderPart::Present)] = 4.0;
    twice[static_cast<unsigned>(RenderPart::FrameWait)] = 4.0;
    if (bench::check_breakdown(bench::frame_breakdown(5.0, twice, 1.0, 4.4)).empty()) let_through.push_back("nested spans");
    return let_through;
}

// ---- the twelve buckets ----

// A traced frame as the tracer's walk names its passes (core/rt_walk.h kRtNodes), the water's async submission beside
// it, and the raster's scene that holds them.
struct Frame {
    std::vector<render::PassMs> raster{{"scene", 3.1}, {"upscale", 0.9}, {"bloom", 0.1}, {"present", 0.2}};
    std::vector<render::PassMs> tracer{{"tlas", 0.05},  {"surface", 0.25}, {"sharc-update", 0.15},
                                       {"sun", 0.45},   {"paths", 0.8},    {"transmit", 0.7},
                                       {"volume", 0.05}, {"apply", 0.05}};
    std::vector<render::PassMs> compute{{"water async", 0.37}};
    double walk = 2.55;
    [[nodiscard]] render::FrameTable table() const { return render::frame_table(raster, tracer, walk, "scene", compute); }
};

double bucket_ms(const render::FrameTable& table, FrameBucket bucket) {
    return table.ms[static_cast<std::size_t>(bucket)];
}

void bucket_tests() {
    for (std::size_t i = 0; i < render::kGpuPassCount; ++i) {
        check(render::frame_bucket(render::kGpuPassPageNames[i]) != FrameBucket::Count,
              std::string("no bucket for the page's ") + render::kGpuPassPageNames[i]);
        check(render::frame_bucket(render::kGpuPassPageNames[i]) == render::frame_bucket(render::kGpuPassLogNames[i]),
              std::string("two buckets for ") + render::kGpuPassPageNames[i]);
    }
    check(render::frame_bucket("no such pass") == FrameBucket::Count, "an unknown pass has no bucket");
    check(render::frame_bucket("") == FrameBucket::Count, "no name, no bucket");

    const render::FrameTable table = Frame{}.table();
    check(table.traced && near(table.frame_ms, 4.3) && near(table.async_ms, 0.37), "the frame and the compute queue");
    check(near(bucket_ms(table, FrameBucket::Visibility), 0.55), "the scene less the walk inside it");
    check(near(bucket_ms(table, FrameBucket::AsyncSimulation), 0.37), "the water's async submission");
    check(near(bucket_ms(table, FrameBucket::TopLevel), 0.05), "the top level");
    check(near(bucket_ms(table, FrameBucket::Surface), 0.25), "surface");
    check(near(bucket_ms(table, FrameBucket::WorldCache), 0.15), "world cache");
    check(near(bucket_ms(table, FrameBucket::DirectLight), 0.45), "direct light");
    check(near(bucket_ms(table, FrameBucket::Paths), 0.8), "paths");
    check(near(bucket_ms(table, FrameBucket::Water), 0.7), "water");
    check(near(bucket_ms(table, FrameBucket::Volume), 0.05), "volume");
    check(near(bucket_ms(table, FrameBucket::Finish), 0.05), "finish");
    check(near(bucket_ms(table, FrameBucket::Denoise), 0.9), "denoise and upscale");
    check(near(bucket_ms(table, FrameBucket::Post), 0.3), "post");
    check(near(table.untimed_ms, 0.05), "between the tracer's passes");
    const std::vector<std::string> faults = render::check_frame_table(table, render::needed_buckets(true, true));
    check(faults.empty(), "a whole frame: " + (faults.empty() ? std::string() : faults.front()));

    // Without the tracer: the raster alone, its scene whole.
    const render::FrameTable plain = render::frame_table(std::array<render::PassMs, 2>{{{"scene", 1.5}, {"present", 0.1}}}, {}, 0.0, "scene");
    check(!plain.traced && near(bucket_ms(plain, FrameBucket::Visibility), 1.5), "no tracer, nothing taken out");
    check(render::check_frame_table(plain, render::needed_buckets(false, false)).empty(), "a raster frame needs no tracer");
}

std::vector<std::string> planted_buckets() {
    std::vector<std::string> let_through;
    const auto plant = [&](const std::string& what, const char* word, auto&& change) {
        Frame frame;
        change(frame);
        if (!says(render::check_frame_table(frame.table(), render::needed_buckets(true, true)), word)) let_through.push_back(what);
    };
    // Each of the tracer's passes losing its timer, one at a time.
    for (std::size_t i = 0; i < Frame{}.tracer.size(); ++i) {
        const std::string name(Frame{}.tracer[i].name);
        const auto bucket = static_cast<std::size_t>(render::frame_bucket(name));
        plant(name + " not timed", render::kFrameBucketKeys[bucket], [i](Frame& f) { f.tracer[i].ms = 0.0; });
        plant(name + " not told", render::kFrameBucketKeys[bucket],
              [i](Frame& f) { f.tracer.erase(f.tracer.begin() + static_cast<std::ptrdiff_t>(i)); });
    }
    plant("the compute queue not told", "async_simulation", [](Frame& f) { f.compute.clear(); });
    plant("the denoiser not told", "denoise", [](Frame& f) { f.raster.erase(f.raster.begin() + 1); });
    plant("a pass renamed", "\"mystery\"", [](Frame& f) { f.tracer[4].name = "mystery"; });
    plant("a pass renamed: the sum", "add up", [](Frame& f) { f.tracer[4].name = "mystery"; });
    plant("the walk longer than its scene", "longer than the pass", [](Frame& f) { f.raster[0].ms = 1.0; });
    plant("a pass counted twice", "longer than the walk", [](Frame& f) { f.tracer.push_back(f.tracer[4]); });
    render::FrameTable lost = Frame{}.table();
    lost.ms[static_cast<std::size_t>(FrameBucket::Paths)] = 0.1;
    if (!says(render::check_frame_table(lost, render::needed_buckets(true, true)), "add up")) let_through.push_back("time lost from a bucket");
    return let_through;
}

// ---- the compute queue beside the graphics queue ----

void overlap_tests() {
    using Span = render::GpuSpan;
    const auto of = [](std::vector<Span> spans) { return render::async_overlap(spans); };
    render::AsyncOverlap o = of({{0.0, 4.0, false}, {1.0, 2.0, true}});
    check(near(o.hidden_ms, 1.0) && near(o.exposed_ms, 0.0) && near(o.efficiency, 1.0), "wholly beside");
    o = of({{0.0, 1.0, false}, {1.0, 2.0, true}});
    check(near(o.hidden_ms, 0.0) && near(o.exposed_ms, 1.0) && near(o.efficiency, 0.0), "one after the other: nothing hidden");
    check(near(o.frame_ms, 2.0), "and the frame is both");
    o = of({{0.0, 1.0, false}, {0.5, 1.5, true}, {2.0, 3.0, false}});
    check(near(o.hidden_ms, 0.5) && near(o.exposed_ms, 0.5) && near(o.efficiency, 0.5) && near(o.frame_ms, 2.5), "half");
    // Two spans of one queue that overlap are one stretch of work.
    o = of({{0.0, 2.0, false}, {1.0, 3.0, false}, {0.0, 1.0, true}, {0.5, 1.5, true}});
    check(near(o.graphics_ms, 3.0) && near(o.async_ms, 1.5) && near(o.efficiency, 1.0), "a queue's own overlap counted once");
    o = of({{0.0, 1.0, false}});
    check(near(o.efficiency, 0.0) && near(o.async_ms, 0.0), "no compute queue, no efficiency");
    o = of({{0.0, 1.0, false}, {3.0, 2.0, true}, {0.0, std::numeric_limits<double>::quiet_NaN(), true}});
    check(near(o.async_ms, 0.0), "spans that are no time");
}

// ---- cold compiles ----

bench::PipelineBuild build(const char* name, double begin_ms, double end_ms, bool cached = false,
                           bench::PipelineSet set = bench::PipelineSet::Tracer) {
    return {name, set, static_cast<std::int64_t>(begin_ms * 1e6), static_cast<std::int64_t>(end_ms * 1e6), cached};
}

// Thirty passes of 200 ms on four threads: 1.6 s, each within its limit.
std::vector<bench::PipelineBuild> cold_start() {
    std::vector<bench::PipelineBuild> builds;
    for (int i = 0; i < 30; ++i) builds.push_back(build("pass", (i / 4) * 200.0, (i / 4) * 200.0 + 200.0));
    return builds;
}

void cold_compile_tests() {
    const bench::ColdCompile c = bench::cold_compile(cold_start());
    check(c.measured && c.pass(), "a start within both limits");
    check(near(c.total_ms, 1600.0) && near(c.threads_ms, 6000.0), "the time a start waits, and the threads' own");
    check(near(c.longest_ms, 200.0) && c.tracer_pipelines == 30u && c.over.empty(), "the longest one");
    check(bench::cold_compile({build("at the limits", 0.0, 250.0)}).pass(), "250 ms is within");
    std::vector<bench::PipelineBuild> whole;
    for (int i = 0; i < 8; ++i) whole.push_back(build("pass", i * 250.0, i * 250.0 + 250.0));
    check(bench::cold_compile(whole).pass(), "2000 ms is within");
    // Time between two sets being made is no compile.
    check(near(bench::cold_compile({build("a", 0.0, 100.0), build("b", 5000.0, 5100.0)}).total_ms, 200.0), "a pause is not counted");
    // Side by side: 0 to 100 and 50 to 150 are 150 ms of waiting and 200 of the threads.
    const bench::ColdCompile beside = bench::cold_compile({build("a", 0.0, 100.0), build("b", 50.0, 150.0)});
    check(near(beside.total_ms, 150.0) && near(beside.threads_ms, 200.0), "pipelines made side by side");
    // With a cache on, quick ones say nothing; one over the limit was compiled whatever the cache, and is told.
    const bench::ColdCompile warm = bench::cold_compile({build("a", 0.0, 20.0, true), build("b", 20.0, 900.0, true)});
    check(!warm.measured && warm.cached == 1u && warm.over.size() == 1u && warm.longest == "b", "a slow one with a cache on");
    // The raster's own pipelines are no part of the tracer's total, and each has the same limit.
    std::vector<bench::PipelineBuild> raster = cold_start();
    raster.push_back(build("draw", 9000.0, 9300.0, false, bench::PipelineSet::Raster));
    const bench::ColdCompile r = bench::cold_compile(raster);
    check(near(r.total_ms, 1600.0) && !r.pass() && r.longest == "draw", "a raster pipeline over its limit");

    // The log itself, from several threads.
    const std::size_t before = bench::g_pipeline_log.builds.size();
    const auto now = std::chrono::steady_clock::now();
    std::vector<std::thread> threads;
    for (int i = 0; i < 4; ++i) {
        threads.emplace_back([now] {
            for (int n = 0; n < 50; ++n) bench::note_pipeline("pass", bench::PipelineSet::Tracer, now, false);
        });
    }
    for (std::thread& thread : threads) thread.join();
    check(bench::g_pipeline_log.builds.size() == before + 200u, "every pipeline noted");
    check(bench::g_pipeline_log.builds.back().end_ns >= bench::g_pipeline_log.builds.back().begin_ns, "its end after its start");
}

std::vector<std::string> planted_compiles() {
    std::vector<std::string> let_through;
    const auto refuse = [&](const char* what, const std::vector<bench::PipelineBuild>& builds, std::uint64_t left_out = 0u) {
        const bench::ColdCompile c = bench::cold_compile(builds, left_out);
        if (c.pass() || !says(bench::cold_compile_json(c), "\"pass\":false")) let_through.push_back(what);
    };
    std::vector<bench::PipelineBuild> slow = cold_start();
    slow[7].end_ns += 51'000'000;
    refuse("one pipeline of 251 ms", slow);
    std::vector<bench::PipelineBuild> many;
    for (int i = 0; i < 9; ++i) many.push_back(build("pass", i * 223.0, i * 223.0 + 223.0));
    refuse("a set of 2007 ms, each within 250", many);
    std::vector<bench::PipelineBuild> warm = cold_start();
    for (bench::PipelineBuild& b : warm) b.cached = true;
    refuse("a start from a full cache, read as cold", warm);
    refuse("no pipeline told", {});
    refuse("a pipeline that ends before it begins", {build("pass", 10.0, 5.0)});
    refuse("pipelines past the log's end", cold_start(), 3u);
    return let_through;
}

// ---- memory, and what is written ----

std::vector<std::string> planted_memory() {
    constexpr std::uint64_t mb = 1024u * 1024u;
    check(bench::check_memory({5000u * mb, 88u * mb, 208u * mb}).empty(), "a sound heap");
    check(bench::MemoryPeaks{5000u * mb, 88u * mb, 208u * mb}.saved() == 120u * mb, "what it saves");
    check(bench::check_memory({5000u * mb, 0u, 0u}).empty(), "no transient heap");
    std::vector<std::string> let_through;
    if (bench::check_memory({5000u * mb, 220u * mb, 208u * mb}).empty()) let_through.push_back("a heap larger than its images apart");
    if (bench::check_memory({5000u * mb, 88u * mb, 0u}).empty()) let_through.push_back("a heap with no images");
    if (bench::check_memory({50u * mb, 88u * mb, 208u * mb}).empty()) let_through.push_back("a heap larger than the process");
    return let_through;
}

void written_tests() {
    const render::FrameTable table = Frame{}.table();
    const render::AsyncOverlap overlap = render::async_overlap(std::array<render::GpuSpan, 2>{{{0.0, 4.0, false}, {1.0, 2.0, true}}});
    double parts[bench::kRenderParts] = {};
    parts[static_cast<unsigned>(RenderPart::Present)] = 0.3;
    bench::SceneMeasures m;
    m.missed_pictures = 2u;
    m.missed_steps = 1u;
    m.breakdown = bench::frame_breakdown(5.0, parts, 4.7, 4.3);
    m.memory = {5000ull << 20u, 88ull << 20u, 208ull << 20u};
    m.table = &table;
    m.overlap = &overlap;
    galaxy::json::Value value;
    check(galaxy::json::parse(bench::scene_measures_json(m), value), "a scene's measures are JSON");
    check(near(number_at(value, "missed_pictures"), 2.0) && near(number_at(value, "missed_steps"), 1.0), "missed slots written");
    const auto* const buckets = value.find("gpu_buckets_ms");
    check(buckets != nullptr, "buckets written");
    for (const char* const key : render::kFrameBucketKeys) check(number_at(*buckets, key) > 0.0, std::string(key) + " written");
    check(near(number_at(*value.find("frame_breakdown"), "present_wait_ms"), 0.3), "present written");
    check(near(number_at(*value.find("async_overlap"), "efficiency"), 1.0), "overlap written");
    check(near(number_at(*value.find("memory"), "transient_saved_mb"), 120.0), "memory written");
    bench::SceneMeasures untold = m;  // what nobody measured is null and said so, never a 0 that reads as a measurement
    untold.memory = {};
    const std::string unmeasured = bench::scene_measures_json(untold);
    check(says(unmeasured, "\"dedicated_peak_mb\":null") && says(unmeasured, "\"transient_heap_mb\":null") &&
              says(unmeasured, "\"transient_unaliased_mb\":null") && says(unmeasured, "\"transient_saved_mb\":null"),
          "memory nobody told is null");
    check(says(bench::scene_measures_text("HeavenlyBeachGalaxy", untold), "memory peak not measured, transient heap not measured"),
          "memory nobody told is said");
    check(says(bench::scene_measures_text("HeavenlyBeachGalaxy", m), "memory peak 5000 MB, transient heap 88.0 MB (saves 120.0 MB)"),
          "memory told is said");
    check(says(bench::scene_measures_json(m), "\"whole\":true"), "no fault: whole");
    m.faults.push_back("a \"fault\"\n\\");
    const std::string faulted = bench::scene_measures_json(m);
    check(says(faulted, "\"whole\":false") && galaxy::json::parse(faulted, value), "a fault is told, as JSON");
    const std::string text = bench::scene_measures_text("HeavenlyBeachGalaxy", m);
    for (const char* const name : render::kFrameBucketNames) check(says(text, name), std::string("the summary names ") + name);
    check(says(text, "NOT WHOLE"), "the summary tells the fault");

    const std::string compile = bench::cold_compile_json(bench::cold_compile({build("slow \"one\"", 0.0, 2100.0)}));
    check(galaxy::json::parse(compile, value), "the cold compile is JSON");
    check(near(number_at(value, "max_pipeline_ms"), 2100.0) && near(number_at(value, "total_cold_compile_ms"), 2100.0), "its figures");
    check(says(compile, "\"pipeline_ok\":false") && says(compile, "\"total_ok\":false"), "both limits broken, both told");
    check(says(bench::cold_compile_text(bench::cold_compile({build("slow", 0.0, 2100.0)})), "FAIL"), "and for a person");
    check(says(bench::cold_compile_text(bench::cold_compile({})), "not measured"), "nothing compiled is not a pass");
}

// The hooks link nothing and cost a load while nothing listens.
void hook_tests() {
    static int tracer_calls = 0, queue_calls = 0;
    const char* const names[] = {"surface"};
    const double begin[] = {1.0}, end[] = {2.0};
    const bool compute[] = {true};
    bench::note_tracer_frame(names, begin, 1u, 1.0);
    bench::note_queue_spans(names, begin, end, compute, 1u);
    check(!bench::tracer_timed(), "nobody asks for the tracer's times");
    bench::g_tracer_frame_hook.store([](const char* const*, const double*, std::size_t, double) { ++tracer_calls; });
    bench::g_queue_spans_hook.store(
        [](const char* const*, const double*, const double*, const bool*, std::size_t) { ++queue_calls; });
    check(bench::tracer_timed(), "a run asks for them");
    bench::note_tracer_frame(names, begin, 1u, 1.0);
    bench::note_queue_spans(names, begin, end, compute, 1u);
    bench::g_tracer_frame_hook.store(nullptr);
    bench::g_queue_spans_hook.store(nullptr);
    check(tracer_calls == 1 && queue_calls == 1, "one frame each");
    bench::note_transient_heap(88u, 208u);
    check(bench::g_transient_heap.load() == 88u && bench::g_transient_unaliased.load() == 208u, "the heap told");
    check(std::string(bench::kRenderPartNames[static_cast<unsigned>(RenderPart::PacingSleep)]) == "pacing sleep", "its name");
    for (const char* const name : bench::kRenderPartNames) check(name != nullptr && name[0] != '\0', "every part has a name");
}

}  // namespace

int main() {
    try {
        plan_tests();
        arrival_tests();
        settings_tests();
        frame_stats_tests();
        missed_slot_tests();
        breakdown_tests();
        bucket_tests();
        overlap_tests();
        cold_compile_tests();
        written_tests();
        hook_tests();
        std::size_t let_through = 0u;
        for (const auto& [name, plants] : {std::pair{"frame statistics", planted_frame_stats()}, std::pair{"breakdown", planted_breakdown()},
                                           std::pair{"buckets", planted_buckets()}, std::pair{"cold compile", planted_compiles()},
                                           std::pair{"memory", planted_memory()}}) {
            for (const std::string& what : plants) {
                std::cerr << "let through (" << name << "): " << what << '\n';
                ++let_through;
            }
        }
        if (let_through != 0u) throw std::runtime_error("planted faults let through");
    } catch (const std::exception& error) {
        std::cerr << "benchmark test failed: " << error.what() << '\n';
        return 1;
    }
    std::cout << "benchmark tests passed\n";
    return 0;
}
