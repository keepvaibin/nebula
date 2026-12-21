// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
#pragma once

// The benchmark's results after a run (benchmark.h writes them): where they are kept, a result read back for the
// results screen, and the frame-time graph drawn from a result's frame lists (benchmark_stats.h).
//
// Results live in the data folder's diagnostics/benchmarks folder as benchmark-<UTC>.json with
// benchmark-<UTC>.frames beside it (and benchmark-<UTC>.json.sent once sent, diag_report.h); the newest kKeptResults
// are kept and older ones deleted.

#include "galaxy/benchmark_stats.h"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace galaxy::bench {

inline constexpr std::size_t kKeptResults = 5u;

// The results folder; empty when there is no data folder.
[[nodiscard]] std::filesystem::path results_folder();
// A new result's file in `folder`, named by the UTC time now.
[[nodiscard]] std::filesystem::path new_result_file(const std::filesystem::path& folder);
// The frame lists beside a result.
[[nodiscard]] std::filesystem::path frames_file(const std::filesystem::path& result);
// The results in `folder`, newest first.
[[nodiscard]] std::vector<std::filesystem::path> list_results(const std::filesystem::path& folder);
// Deletes all but the newest `count` results in `folder`, each with its frame lists and sent marker.
void keep_newest(const std::filesystem::path& folder, std::size_t count);

// The settings of a result, as the results screen names them. What its version of the benchmark did not write is not known:
// no value, or an empty name.
struct SettingsView {
    bool known = false;             // the result has them
    unsigned internal_height = 0u;  // 0: the display's
    unsigned upscaler = 0u;
    unsigned msaa_samples = 1u;
    unsigned aa = 0u;               // 0 off, 1 SMAA
    unsigned smaa_quality = 0u;
    unsigned bloom = 0u;
    unsigned aspect_mode = 0u;
    bool ambient_occlusion = false;
    bool enhanced_lighting = false;
    unsigned vsync_interval = 0u;
    unsigned frame_generation = 0u;
    std::optional<double> max_fps;  // the frame rate limit: 0 the display's rate, infinite unlimited
    // As render_config.h names them: kLookNames, kUpscalerNames, kPresentModeNames, kReflexNames, kRtPresetNames, kRtDenoiserNames.
    std::string look, upscaler_chosen, present_mode, reflex, rt_preset, rt_denoiser;
    std::optional<unsigned> render_scale, temporal_quality, spatial_quality, anisotropic_filtering, sharpness;
    std::optional<bool> ambient_occlusion_ssao, dynamic_resolution, hdr, curved_surfaces;
    std::vector<unsigned> rt_levels;  // the six parts' levels (render_config.h kRtParts), or none
};
// The settings' names and values as the result file writes them, the known ones only: what a comparison's file tells of them.
[[nodiscard]] std::vector<std::pair<std::string, std::string>> settings_fields(const SettingsView& settings);

// What the renderer ran (benchmark.cpp write_observed), over the stages: a value that was not the same in every one is
// not given, and `varied` is set.
struct ObservedView {
    bool known = false;
    bool varied = false;
    unsigned scene_width = 0u, scene_height = 0u;
    std::optional<double> resolution_share;  // dynamic resolution's average share of a side, over the stages
    unsigned msaa_samples = 0u;
    std::string upscaler, denoiser;
    std::optional<bool> dynamic_resolution, ray_tracing, frame_generation, hdr, waits_for_refresh;
};

struct StageView {
    std::string stage;  // the game's stage name (CosmosGardenGalaxy)
    double average_fps = 0.0, low_10_fps = 0.0, low_1_fps = 0.0, p99_ms = 0.0;
    double steps_per_s = 0.0, steps_low_1 = 0.0;  // the game's own steps a second and their 1% low
    double gpu_ms = -1.0, game_ms = -1.0, render_ms = -1.0;  // per frame, < 0 when not known
    double load_ms = 0.0;
    std::uint32_t stutters = 0u;
    bool settings_held = true;
};

// The run's part at the player's settings.
struct PartView {
    bool present = false;
    double average_fps = 0.0, low_10_fps = 0.0, low_1_fps = 0.0, low_01_fps = 0.0, average_ms = 0.0, p99_ms = 0.0;
    double steps_per_s = 0.0, steps_low_1 = 0.0;  // the game's own steps a second and their 1% low
    std::uint32_t stutters = 0u;
    std::string limiter;            // "gpu", "render thread", "game thread", "display", "game frames", "waiting"
    std::string limiter_basis;      // benchmark_stats.h kLimiterBasisNames; empty: not known
    std::string simulation;         // benchmark_stats.h kSimulationNames; empty: not known
    bool frame_limited = false;     // the player's own frame rate limit held it
    bool display_limited = false;   // the frame rate stood at a rate it cannot pass (benchmark_stats.h ceiling_of)
    std::vector<StageView> stages;
    std::vector<std::pair<std::string, double>> gpu_passes;  // each pass's average milliseconds, over the stages
    double game_ms = -1.0, render_ms = -1.0, audio_ms = -1.0;
    SettingsView settings;          // what the run measured with
    ObservedView observed;
    unsigned output_width = 0u, output_height = 0u;
};

struct RecommendationRow {
    std::string key;  // the result file's key (internal_height, msaa_samples, ...)
    unsigned current = 0u, recommended = 0u;
};

struct ResultView {
    std::string created_utc;  // 2026-11-15T07:00:00Z
    std::string status;       // complete, aborted, failed
    std::string failure;
    std::string backend;      // d3d12, d3d11, vulkan, metal
    std::string gpu, driver, cpu, os;
    unsigned ram_mb = 0u, gpu_memory_peak_mb = 0u, logical_cores = 0u;
    unsigned output_width = 0u, output_height = 0u;  // the display's pixels
    double refresh_hz = 0.0;
    std::string test_mode;    // benchmark_stats.h kTestModeNames; empty: not known
    SettingsView settings;    // the player's, as the run found them
    // Every stage measured at one size with the settings asked for, and the same thing run in each. False: its figures are of
    // no one configuration, and nothing is concluded from them.
    bool one_configuration = true;
    std::string verdict;      // fits, cpu_bound, below_target, none
    double spare_percent = 0.0;
    PartView yours;
    std::vector<RecommendationRow> recommendation;
    bool thermal_judged = false;
    double thermal_slowdown = 1.0;  // the GPU's time at the end over its time at the start
};
// The result in `file` (schema 3); false for a file that cannot be read or is not one.
[[nodiscard]] bool read_result(const std::filesystem::path& file, ResultView& out);
// The same from the file's text.
[[nodiscard]] bool parse_result(std::string_view text, ResultView& out);

// The frames of one part's stages (FrameList::part), side by side in the run's order, as the results window's graphs draw
// them: `count` columns along the run's time. A column holds one stage's frames of its moment: their mean time, and the
// longest, so that no stutter is lost between columns; a moment inside one long frame holds that frame. Each stage has as
// many columns as its share of the time, one at least. Empty when the part has no frames or `count` is outside
// kGraphLeastColumns to kGraphMostColumns.
inline constexpr unsigned kGraphLeastColumns = 64u;
inline constexpr unsigned kGraphMostColumns = 1024u;
struct FrameGraph {
    std::vector<float> mean_ms, longest_ms;  // one each a column
    std::vector<unsigned> stage_starts;      // each stage's first column, the first at 0
};
[[nodiscard]] FrameGraph frame_graph(const std::vector<FrameList>& lists, unsigned part, unsigned count);

}  // namespace galaxy::bench
