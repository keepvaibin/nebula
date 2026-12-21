// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// benchmark_results.h: the results folder, a result read back, and the frame-time graph.
#include "galaxy/benchmark_results.h"
#include "galaxy/path_text.h"

#include "galaxy/platform_paths.h"
#include "galaxy/strict_json.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <ctime>
#include <fstream>
#include <limits>
#include <system_error>

namespace galaxy::bench {

// ---- the folder ------------------------------------------------------------------------------------------------------

std::filesystem::path results_folder() {
    const std::filesystem::path diagnostics = nebula_diagnostics_directory();
    if (diagnostics.empty()) {
        return std::filesystem::path();
    }
    return diagnostics / "benchmarks";
}

std::filesystem::path new_result_file(const std::filesystem::path& folder) {
    const std::time_t now = std::time(nullptr);
    std::tm utc{};
#if defined(_WIN32)
    gmtime_s(&utc, &now);
#else
    gmtime_r(&now, &utc);
#endif
    char name[48];
    std::strftime(name, sizeof(name), "benchmark-%Y%m%dT%H%M%SZ.json", &utc);
    return folder / name;
}

std::filesystem::path frames_file(const std::filesystem::path& result) {
    std::filesystem::path frames = result;
    frames.replace_extension(".frames");
    return frames;
}

namespace {

bool is_result_name(const std::filesystem::path& file) {
    const std::string name = galaxy::path_text(file.filename());
    return name.size() == std::string("benchmark-20261115T070000Z.json").size() && name.rfind("benchmark-", 0) == 0 &&
           file.extension() == ".json";
}

}  // namespace

std::vector<std::filesystem::path> list_results(const std::filesystem::path& folder) {
    std::vector<std::filesystem::path> files;
    std::error_code error;
    if (folder.empty() || !std::filesystem::is_directory(folder, error)) return files;
    for (std::filesystem::directory_iterator it(folder, error), end; !error && it != end; it.increment(error)) {
        if (it->is_regular_file(error) && is_result_name(it->path())) files.push_back(it->path());
    }
    // The names hold the UTC time with fixed widths: newest first by name.
    std::sort(files.begin(), files.end(), [](const auto& a, const auto& b) { return a.filename() > b.filename(); });
    return files;
}

void keep_newest(const std::filesystem::path& folder, std::size_t count) {
    const std::vector<std::filesystem::path> files = list_results(folder);
    for (std::size_t i = count; i < files.size(); ++i) {
        std::error_code error;
        std::filesystem::remove(files[i], error);
        std::filesystem::remove(frames_file(files[i]), error);
        std::filesystem::remove(std::filesystem::path(files[i]).concat(".sent"), error);
    }
}

// ---- a result read back --------------------------------------------------------------------------------------------

namespace {

using json::Value;

double number_at(const Value* v, std::string_view key, double otherwise = 0.0) {
    const Value* item = v != nullptr ? v->find(key) : nullptr;
    return item != nullptr ? item->number_or(otherwise) : otherwise;
}

unsigned whole_at(const Value* v, std::string_view key) {
    const double n = number_at(v, key, 0.0);
    return n >= 0.0 && n <= 4294967295.0 ? static_cast<unsigned>(n) : 0u;
}

std::string text_at(const Value* v, std::string_view key) {
    const Value* item = v != nullptr ? v->find(key) : nullptr;
    return item != nullptr && item->type == Value::String ? item->text : std::string();
}

bool bool_at(const Value* v, std::string_view key) {
    const Value* item = v != nullptr ? v->find(key) : nullptr;
    return item != nullptr && item->type == Value::Bool && item->boolean;
}

std::optional<bool> known_bool(const Value* v, std::string_view key) {
    const Value* item = v != nullptr ? v->find(key) : nullptr;
    return item != nullptr && item->type == Value::Bool ? std::optional<bool>(item->boolean) : std::nullopt;
}

std::optional<unsigned> known_whole(const Value* v, std::string_view key) {
    const Value* item = v != nullptr ? v->find(key) : nullptr;
    return item != nullptr && item->type == Value::Number ? std::optional<unsigned>(whole_at(v, key)) : std::nullopt;
}

SettingsView settings_of(const Value* s) {
    SettingsView view;
    view.known = s != nullptr && s->type == Value::Object;
    view.internal_height = whole_at(s, "internal_height");
    view.upscaler = whole_at(s, "upscaler");
    view.msaa_samples = std::max(1u, whole_at(s, "msaa_samples"));
    view.aa = whole_at(s, "aa");
    view.smaa_quality = whole_at(s, "smaa_quality");
    view.bloom = whole_at(s, "bloom");
    view.aspect_mode = whole_at(s, "aspect_mode");
    view.ambient_occlusion = bool_at(s, "ambient_occlusion");
    view.ambient_occlusion_ssao = known_bool(s, "ambient_occlusion_ssao");
    view.enhanced_lighting = bool_at(s, "enhanced_lighting");
    view.vsync_interval = whole_at(s, "vsync_interval");
    view.frame_generation = whole_at(s, "frame_generation");
    if (const Value* most = s != nullptr ? s->find("max_fps") : nullptr; most != nullptr) {
        if (most->type == Value::Null) view.max_fps = std::numeric_limits<double>::infinity();
        if (most->type == Value::Number) view.max_fps = most->number_or(0.0);
    }
    view.look = text_at(s, "look");
    view.upscaler_chosen = text_at(s, "upscaler_chosen");
    view.present_mode = text_at(s, "present_mode");
    view.reflex = text_at(s, "reflex");
    view.rt_preset = text_at(s, "rt_preset");
    view.rt_denoiser = text_at(s, "rt_denoiser");
    view.render_scale = known_whole(s, "render_scale");
    view.temporal_quality = known_whole(s, "temporal_quality");
    view.spatial_quality = known_whole(s, "spatial_quality");
    view.anisotropic_filtering = known_whole(s, "anisotropic_filtering");
    view.sharpness = known_whole(s, "sharpness");
    view.dynamic_resolution = known_bool(s, "dynamic_resolution");
    view.hdr = known_bool(s, "hdr");
    view.curved_surfaces = known_bool(s, "curved_surfaces");
    if (const Value* levels = s != nullptr ? s->find("rt_levels") : nullptr; levels != nullptr && levels->type == Value::Array) {
        for (const Value& level : levels->items) {
            view.rt_levels.push_back(static_cast<unsigned>(std::clamp(level.number_or(0.0), 0.0, 255.0)));
        }
    }
    return view;
}

// What one stage ran.
ObservedView observed_of(const Value* o) {
    ObservedView view;
    if (o == nullptr || o->type != Value::Object) return view;
    view.known = true;
    if (const Value* size = o->find("scene_size"); size != nullptr && size->items.size() == 2u) {
        view.scene_width = static_cast<unsigned>(std::clamp(size->items[0].number_or(0.0), 0.0, 65535.0));
        view.scene_height = static_cast<unsigned>(std::clamp(size->items[1].number_or(0.0), 0.0, 65535.0));
    }
    if (const Value* share = o->find("resolution_share"); share != nullptr && share->type == Value::Object) {
        view.resolution_share = number_at(share, "average", 1.0);
    }
    view.msaa_samples = whole_at(o, "msaa_samples");
    view.upscaler = text_at(o, "upscaler");
    view.denoiser = text_at(o, "denoiser");
    view.dynamic_resolution = known_bool(o, "dynamic_resolution");
    view.ray_tracing = known_bool(o, "ray_tracing");
    view.frame_generation = known_bool(o, "frame_generation");
    view.hdr = known_bool(o, "hdr");
    view.waits_for_refresh = known_bool(o, "waits_for_refresh");
    return view;
}

// `all` with one more stage's: what differs between them is no longer given.
void add_observed(ObservedView& all, const ObservedView& one) {
    if (!one.known) return;
    if (!all.known) {
        all = one;
        return;
    }
    const auto same = [&](auto& kept, const auto& seen) {
        if (kept == seen) return;
        kept = {};
        all.varied = true;
    };
    if (all.scene_width != one.scene_width || all.scene_height != one.scene_height) {
        all.scene_width = all.scene_height = 0u;
        all.varied = true;
    }
    same(all.msaa_samples, one.msaa_samples);
    same(all.upscaler, one.upscaler);
    same(all.denoiser, one.denoiser);
    same(all.dynamic_resolution, one.dynamic_resolution);
    same(all.ray_tracing, one.ray_tracing);
    same(all.frame_generation, one.frame_generation);
    same(all.hdr, one.hdr);
    same(all.waits_for_refresh, one.waits_for_refresh);
}

// A per-frame cost's average, or -1 for null.
double average_of(const Value* v) {
    return v != nullptr && v->type == Value::Object ? number_at(v, "average", -1.0) : -1.0;
}

PartView part_of(const Value& run) {
    PartView part;
    part.present = true;
    const Value* summary = run.find("summary");
    part.average_fps = number_at(summary, "average_fps");
    part.low_10_fps = number_at(summary, "low_10_fps");
    part.low_1_fps = number_at(summary, "low_1_fps");
    part.low_01_fps = number_at(summary, "low_01_fps");
    const Value* frame_ms = summary != nullptr ? summary->find("frame_ms") : nullptr;
    part.average_ms = number_at(frame_ms, "average");
    part.p99_ms = number_at(frame_ms, "p99");
    part.stutters = whole_at(summary, "stutters");
    const Value* steps = summary != nullptr ? summary->find("game_steps") : nullptr;
    part.steps_per_s = number_at(steps, "average_per_s");
    part.steps_low_1 = number_at(steps, "low_1_per_s");
    part.limiter = text_at(summary, "limiter");
    part.limiter_basis = text_at(summary, "limiter_basis");
    part.simulation = text_at(summary, "simulation");
    part.frame_limited = bool_at(summary, "frame_limited");
    part.display_limited = bool_at(summary, "display_limited");
    part.settings = settings_of(run.find("measured_with"));
    const Value* scenes = run.find("scenes");
    double game = 0.0, render = 0.0, audio = 0.0, share = 0.0;
    unsigned game_n = 0u, render_n = 0u, audio_n = 0u, share_n = 0u;
    if (scenes != nullptr && scenes->type == Value::Array) {
        for (const Value& scene : scenes->items) {
            StageView stage;
            stage.stage = text_at(&scene, "stage");
            stage.average_fps = number_at(&scene, "average_fps");
            stage.low_10_fps = number_at(&scene, "low_10_fps");
            stage.low_1_fps = number_at(&scene, "low_1_fps");
            stage.p99_ms = number_at(scene.find("frame_ms"), "p99");
            stage.stutters = whole_at(&scene, "stutters");
            stage.steps_per_s = number_at(scene.find("game_steps"), "average_per_s");
            stage.steps_low_1 = number_at(scene.find("game_steps"), "low_1_per_s");
            stage.settings_held = bool_at(&scene, "settings_held");
            const ObservedView seen = observed_of(scene.find("observed"));
            add_observed(part.observed, seen);
            if (seen.resolution_share) {
                share += *seen.resolution_share;
                ++share_n;
            }
            stage.load_ms = number_at(scene.find("load"), "ms");
            stage.gpu_ms = average_of(scene.find("gpu_ms"));
            const Value* cpu = scene.find("cpu_ms");
            stage.game_ms = average_of(cpu != nullptr ? cpu->find("game") : nullptr);
            stage.render_ms = average_of(cpu != nullptr ? cpu->find("render") : nullptr);
            const double audio_ms = number_at(cpu, "audio", -1.0);
            const auto add = [](double ms, double& sum, unsigned& count) {
                if (ms >= 0.0) {
                    sum += ms;
                    ++count;
                }
            };
            add(stage.game_ms, game, game_n);
            add(stage.render_ms, render, render_n);
            add(audio_ms, audio, audio_n);
            if (const Value* passes = scene.find("gpu_passes"); passes != nullptr && passes->type == Value::Object) {
                for (const json::Member& pass : passes->fields) {
                    const double ms = number_at(&pass.second, "average");
                    auto at = std::find_if(part.gpu_passes.begin(), part.gpu_passes.end(),
                                           [&](const auto& p) { return p.first == pass.first; });
                    if (at == part.gpu_passes.end()) {
                        part.gpu_passes.emplace_back(pass.first, 0.0);
                        at = part.gpu_passes.end() - 1;
                    }
                    at->second += ms;
                }
            }
            if (const Value* output = scene.find("output"); output != nullptr && output->items.size() == 2u) {
                part.output_width = static_cast<unsigned>(std::clamp(output->items[0].number_or(0.0), 0.0, 65535.0));
                part.output_height = static_cast<unsigned>(std::clamp(output->items[1].number_or(0.0), 0.0, 65535.0));
            }
            part.stages.push_back(std::move(stage));
        }
    }
    if (!part.stages.empty()) {
        for (auto& pass : part.gpu_passes) pass.second /= static_cast<double>(part.stages.size());
        std::sort(part.gpu_passes.begin(), part.gpu_passes.end(), [](const auto& a, const auto& b) { return a.second > b.second; });
    }
    if (share_n != 0u) part.observed.resolution_share = share / static_cast<double>(share_n);
    part.game_ms = game_n != 0u ? game / static_cast<double>(game_n) : -1.0;
    part.render_ms = render_n != 0u ? render / static_cast<double>(render_n) : -1.0;
    part.audio_ms = audio_n != 0u ? audio / static_cast<double>(audio_n) : -1.0;
    return part;
}

}  // namespace

std::vector<std::pair<std::string, std::string>> settings_fields(const SettingsView& s) {
    std::vector<std::pair<std::string, std::string>> out;
    if (!s.known) return out;
    const auto whole = [&](const char* name, unsigned value) { out.emplace_back(name, std::to_string(value)); };
    const auto flag = [&](const char* name, bool value) { out.emplace_back(name, value ? "true" : "false"); };
    const auto text = [&](const char* name, const std::string& value) {
        if (!value.empty()) out.emplace_back(name, value);
    };
    const auto maybe = [&](const char* name, const std::optional<unsigned>& value) {
        if (value) whole(name, *value);
    };
    const auto maybe_flag = [&](const char* name, const std::optional<bool>& value) {
        if (value) flag(name, *value);
    };
    text("look", s.look);
    maybe("render_scale", s.render_scale);
    whole("internal_height", s.internal_height);
    maybe_flag("dynamic_resolution", s.dynamic_resolution);
    text("upscaler_chosen", s.upscaler_chosen);
    whole("upscaler", s.upscaler);
    maybe("temporal_quality", s.temporal_quality);
    maybe("spatial_quality", s.spatial_quality);
    maybe("sharpness", s.sharpness);
    whole("msaa_samples", s.msaa_samples);
    whole("aa", s.aa);
    whole("smaa_quality", s.smaa_quality);
    maybe("anisotropic_filtering", s.anisotropic_filtering);
    flag("ambient_occlusion", s.ambient_occlusion);
    maybe_flag("ambient_occlusion_ssao", s.ambient_occlusion_ssao);
    flag("enhanced_lighting", s.enhanced_lighting);
    whole("bloom", s.bloom);
    maybe_flag("curved_surfaces", s.curved_surfaces);
    text("rt_preset", s.rt_preset);
    if (!s.rt_levels.empty()) {
        std::string levels;
        for (const unsigned level : s.rt_levels) levels += (levels.empty() ? "" : " ") + std::to_string(level);
        out.emplace_back("rt_levels", levels);
    }
    text("rt_denoiser", s.rt_denoiser);
    text("present_mode", s.present_mode);
    whole("vsync_interval", s.vsync_interval);
    if (s.max_fps) out.emplace_back("max_fps", std::isfinite(*s.max_fps) ? std::to_string(std::lround(*s.max_fps)) : "unlimited");
    whole("frame_generation", s.frame_generation);
    text("reflex", s.reflex);
    maybe_flag("hdr", s.hdr);
    whole("aspect_mode", s.aspect_mode);
    return out;
}

bool parse_result(std::string_view text, ResultView& out) {
    out = ResultView{};
    Value root;
    if (!json::parse(text, root) || root.type != Value::Object) return false;
    const Value* schema = root.find("schema");
    if (schema == nullptr || schema->number_or(0.0) != static_cast<double>(kResultSchema)) return false;
    out.created_utc = text_at(&root, "created_utc");
    out.status = text_at(&root, "status");
    out.failure = text_at(&root, "failure");
    out.backend = text_at(&root, "backend");
    const Value* device = root.find("device");
    out.gpu = text_at(device, "gpu");
    out.driver = text_at(device, "driver_version");
    out.cpu = text_at(device, "cpu");
    out.os = text_at(device, "os");
    out.ram_mb = whole_at(device, "ram_mb");
    out.logical_cores = whole_at(device, "logical_cores");
    out.refresh_hz = number_at(device, "refresh_hz");
    if (const Value* output = device != nullptr ? device->find("output") : nullptr; output != nullptr && output->items.size() == 2u) {
        out.output_width = static_cast<unsigned>(std::clamp(output->items[0].number_or(0.0), 0.0, 65535.0));
        out.output_height = static_cast<unsigned>(std::clamp(output->items[1].number_or(0.0), 0.0, 65535.0));
    }
    if (const Value* runs = root.find("runs"); runs != nullptr && runs->type == Value::Array) {
        for (const Value& run : runs->items) {
            const std::string part = text_at(&run, "part");
            if (part == "yours") out.yours = part_of(run);
            if (const Value* scenes = run.find("scenes"); scenes != nullptr) {
                for (const Value& scene : scenes->items) {
                    out.gpu_memory_peak_mb = std::max(out.gpu_memory_peak_mb, whole_at(&scene, "gpu_memory_peak_mb"));
                }
            }
        }
    }
    out.test_mode = text_at(&root, "test_mode");
    out.settings = settings_of(root.find("settings"));
    const Value* summary = root.find("summary");
    out.verdict = text_at(summary, "verdict");
    // A result written before the run said so itself tells it by its stages.
    if (const std::optional<bool> one = known_bool(summary, "one_configuration")) {
        out.one_configuration = *one;
    } else {
        out.one_configuration = std::all_of(out.yours.stages.begin(), out.yours.stages.end(),
                                            [](const StageView& stage) { return stage.settings_held; });
    }
    out.spare_percent = number_at(summary, "spare_percent");
    if (const Value* rec = root.find("recommendation"); rec != nullptr && rec->type == Value::Object) {
        if (const Value* rows = rec->find("settings"); rows != nullptr && rows->type == Value::Array) {
            for (const Value& row : rows->items) {
                out.recommendation.push_back({text_at(&row, "key"), whole_at(&row, "current"), whole_at(&row, "recommended")});
            }
        }
    }
    if (const Value* thermal = root.find("thermal"); thermal != nullptr && thermal->type == Value::Object) {
        out.thermal_judged = bool_at(thermal, "judged");
        out.thermal_slowdown = number_at(thermal, "slowdown", 1.0);
    }
    return out.status == "complete" || out.status == "aborted" || out.status == "failed";
}

bool read_result(const std::filesystem::path& file, ResultView& out) {
    std::ifstream in(file, std::ios::binary);
    if (!in) return false;
    std::string text(1u << 20, '\0');
    in.read(text.data(), static_cast<std::streamsize>(text.size()));
    if (in.gcount() == static_cast<std::streamsize>(text.size())) return false;  // larger than any result
    text.resize(static_cast<std::size_t>(in.gcount()));
    return parse_result(text, out);
}

// ---- the graph -----------------------------------------------------------------------------------------------------

FrameGraph frame_graph(const std::vector<FrameList>& lists, unsigned part, unsigned count) {
    // The stages with their frames that took time, and how long each took.
    struct Stage {
        std::vector<float> ms;
        double total = 0.0;
    };
    std::vector<Stage> stages;
    double total = 0.0;
    for (const FrameList& list : lists) {
        if (list.part != part) continue;
        Stage stage;
        for (const double ms : list.frame_ms) {
            if (!std::isfinite(ms) || ms <= 0.0) continue;
            stage.ms.push_back(static_cast<float>(ms));
            stage.total += ms;
        }
        if (stage.ms.empty()) continue;
        total += stage.total;
        stages.push_back(std::move(stage));
    }
    FrameGraph graph;
    if (stages.empty() || count < kGraphLeastColumns || count > kGraphMostColumns || stages.size() > count) return graph;

    graph.mean_ms.reserve(count);
    graph.longest_ms.reserve(count);
    double before = 0.0;
    unsigned start = 0u;
    for (std::size_t s = 0u; s < stages.size(); ++s) {
        const Stage& stage = stages[s];
        before += stage.total;
        // Its end by the time so far, a column for it and for each stage after it.
        const unsigned after = static_cast<unsigned>(stages.size() - 1u - s);
        const auto share = static_cast<unsigned>(std::lround(before / total * count));
        const unsigned end = after == 0u ? count : std::clamp(share, start + 1u, count - after);
        graph.stage_starts.push_back(start);
        const unsigned columns = end - start;
        std::size_t at = 0u;       // the next frame
        double ended = 0.0;        // when the frames before it ended
        for (unsigned column = 0u; column < columns; ++column) {
            const double until = column + 1u == columns ? std::numeric_limits<double>::infinity() : stage.total * (column + 1u) / columns;
            double sum = 0.0;
            float longest = 0.0f;
            std::size_t frames = 0u;
            while (at < stage.ms.size() && ended + stage.ms[at] <= until) {
                ended += stage.ms[at];
                sum += stage.ms[at];
                longest = std::max(longest, stage.ms[at]);
                ++frames;
                ++at;
            }
            if (frames == 0u) {
                // Inside one long frame (or past the last one, by rounding): that frame's time.
                longest = stage.ms[std::min(at, stage.ms.size() - 1u)];
                sum = longest;
                frames = 1u;
            }
            graph.mean_ms.push_back(static_cast<float>(sum / static_cast<double>(frames)));
            graph.longest_ms.push_back(longest);
        }
        start = end;
    }
    return graph;
}

}  // namespace galaxy::bench
