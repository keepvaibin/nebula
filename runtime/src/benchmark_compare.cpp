// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// benchmark_compare.h: two results side by side.
#include "galaxy/benchmark_compare.h"

#include "galaxy/atomic_file.h"
#include "galaxy/path_text.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <system_error>

namespace galaxy::bench {
namespace {

// Three decimals and a point, whatever the process locale.
std::string number(double value) {
    if (!std::isfinite(value)) return "0";
    char digits[64];
    std::snprintf(digits, sizeof(digits), "%.3f", value);
    for (char* c = digits; *c != '\0'; ++c) {
        if (*c == ',') *c = '.';
    }
    return digits[0] == '-' && std::string_view(digits + 1).find_first_not_of("0.") == std::string_view::npos ? digits + 1 : digits;
}

// A JSON string: quotes, backslashes and control characters escaped, the rest (UTF-8) as it is.
std::string json_quoted(std::string_view text) {
    std::string out = "\"";
    for (const char c : text) {
        if (c == '"' || c == '\\') {
            out += '\\';
            out += c;
        } else if (static_cast<unsigned char>(c) < 0x20u) {
            char escape[8];
            std::snprintf(escape, sizeof(escape), "\\u%04x", static_cast<unsigned>(static_cast<unsigned char>(c)));
            out += escape;
        } else {
            out += c;
        }
    }
    return out + '"';
}

// A CSV field (RFC 4180): in quotes when it holds a separator, a quote or a line's end. A text a spreadsheet would take
// for a formula is kept a text.
std::string field(std::string_view text) {
    std::string out(text);
    if (!out.empty() && (out[0] == '=' || out[0] == '+' || out[0] == '-' || out[0] == '@')) out.insert(out.begin(), '\'');
    if (out.find_first_of(",\"\r\n") == std::string::npos) return out;
    std::string in_quotes = "\"";
    for (const char c : out) {
        if (c == '"') in_quotes += '"';
        in_quotes += c;
    }
    return in_quotes + '"';
}

const char* better_name(Better better) noexcept {
    return better == Better::First ? "first" : better == Better::Second ? "second" : "same";
}

// `known` from this value on: 0 is a count, a time below 0 was not measured, a low of 0 neither.
void add(std::vector<Compared>& out, const char* name, const char* unit, double first, double second, bool less_is_better,
         bool known) {
    if (known && std::isfinite(first) && std::isfinite(second)) out.push_back({name, unit, first, second, less_is_better});
}

void add_rate(std::vector<Compared>& out, const char* name, double first, double second, const char* unit = "fps") {
    add(out, name, unit, first, second, false, first > 0.0 && second > 0.0);
}

void add_time(std::vector<Compared>& out, const char* name, double first, double second) {
    add(out, name, "ms", first, second, true, first >= 0.0 && second >= 0.0);
}

double passes_sum(const PartView& part) {
    double sum = 0.0;
    for (const auto& pass : part.gpu_passes) sum += pass.second;
    return part.gpu_passes.empty() ? -1.0 : sum;
}

const StageView* find_stage(const PartView& part, const std::string& name) {
    const auto at = std::find_if(part.stages.begin(), part.stages.end(), [&](const StageView& s) { return s.stage == name; });
    return at != part.stages.end() ? &*at : nullptr;
}

std::string compared_json(const std::vector<Compared>& figures, const char* indent) {
    std::string out = "[";
    for (const Compared& c : figures) {
        out += out.size() > 1u ? "," : "";
        out += std::string("\n") + indent + "{\"name\": " + json_quoted(c.name) + ", \"unit\": " + json_quoted(c.unit) + ", \"first\": " +
               number(c.first) + ", \"second\": " + number(c.second) + ", \"difference\": " + number(c.difference()) +
               ", \"percent\": " + number(c.percent()) + ", \"better\": \"" + better_name(c.better()) + "\"}";
    }
    return out + "]";
}

std::string names_json(const std::vector<std::string>& names) {
    std::string out = "[";
    for (const std::string& name : names) out += (out.size() > 1u ? ", " : "") + json_quoted(name);
    return out + "]";
}

// What each run ran (ObservedView), its names as the result's; a value that was not the same in every stage left out.
std::vector<std::pair<std::string, std::string>> observed_fields(const ObservedView& o) {
    std::vector<std::pair<std::string, std::string>> out;
    if (!o.known) return out;
    const auto flag = [&](const char* name, const std::optional<bool>& value) {
        if (value) out.emplace_back(name, *value ? "true" : "false");
    };
    if (o.scene_width != 0u) out.emplace_back("scene_size", std::to_string(o.scene_width) + "x" + std::to_string(o.scene_height));
    flag("dynamic_resolution", o.dynamic_resolution);
    if (o.resolution_share) out.emplace_back("resolution_share", number(*o.resolution_share));
    if (o.msaa_samples != 0u) out.emplace_back("msaa_samples", std::to_string(o.msaa_samples));
    if (!o.upscaler.empty()) out.emplace_back("upscaler", o.upscaler);
    flag("ray_tracing", o.ray_tracing);
    if (!o.denoiser.empty()) out.emplace_back("denoiser", o.denoiser);
    flag("frame_generation", o.frame_generation);
    flag("hdr", o.hdr);
    flag("waits_for_refresh", o.waits_for_refresh);
    return out;
}

// Names and values as a JSON object: true, false and whole numbers as they are, anything else a text.
std::string fields_json(const std::vector<std::pair<std::string, std::string>>& fields) {
    std::string out = "{";
    for (const auto& [name, value] : fields) {
        const bool plain = value == "true" || value == "false" ||
                           (!value.empty() && value.size() < 10u && value.find_first_not_of("0123456789") == std::string::npos);
        out += (out.size() > 1u ? ", " : "") + json_quoted(name) + ": " + (plain ? value : json_quoted(value));
    }
    return out + "}";
}

std::string run_json(const ResultView& r) {
    return "{\"created_utc\": " + json_quoted(r.created_utc) + ", \"renderer\": " + json_quoted(r.backend) + ", \"gpu\": " + json_quoted(r.gpu) +
           ", \"driver\": " + json_quoted(r.driver) + ", \"cpu\": " + json_quoted(r.cpu) + ", \"os\": " + json_quoted(r.os) + ", \"output\": [" +
           std::to_string(r.yours.output_width) + ", " + std::to_string(r.yours.output_height) + "], \"test_mode\": " +
           (r.test_mode.empty() ? std::string("null") : json_quoted(r.test_mode)) + ", \"limiter\": " + json_quoted(r.yours.limiter) +
           ", \"limiter_basis\": " + (r.yours.limiter_basis.empty() ? std::string("null") : json_quoted(r.yours.limiter_basis)) +
           ", \"settings\": " + fields_json(settings_fields(r.yours.settings)) + ", \"player_settings\": " +
           fields_json(settings_fields(r.settings)) + ", \"observed\": " + fields_json(observed_fields(r.yours.observed)) + "}";
}

void csv_lines(std::string& out, std::string_view part, const std::vector<Compared>& figures) {
    for (const Compared& c : figures) {
        out += field(part) + ',' + field(c.name) + ',' + field(c.unit) + ',' + number(c.first) + ',' + number(c.second) + ',' +
               number(c.difference()) + ',' + number(c.percent()) + ',' + better_name(c.better()) + "\r\n";
    }
}

// "20261115T070000Z" of "benchmark-20261115T070000Z.json"; another name whole.
std::string time_of(const std::filesystem::path& file) {
    const std::string stem = galaxy::path_text(file.stem());
    constexpr std::string_view kBefore = "benchmark-";
    return stem.rfind(kBefore, 0) == 0 ? stem.substr(kBefore.size()) : stem;
}

}  // namespace

Better Compared::better() const noexcept {
    const double far = std::fabs(first - second);
    if (far <= std::fabs(second) * kSamePercent / 100.0) return Better::Same;
    return (first < second) == less_is_better ? Better::First : Better::Second;
}

bool can_compare(const ResultView& first, const ResultView& second) noexcept {
    const auto measured = [](const ResultView& r) {
        return r.status == "complete" && r.yours.present && !r.yours.stages.empty() && r.one_configuration;
    };
    return measured(first) && measured(second) && first.test_mode == second.test_mode;
}

Comparison compare_results(const ResultView& first, const ResultView& second) {
    Comparison c;
    const PartView& a = first.yours;
    const PartView& b = second.yours;
    add_rate(c.run, "average_fps", a.average_fps, b.average_fps);
    add_rate(c.run, "low_10_fps", a.low_10_fps, b.low_10_fps);
    add_rate(c.run, "low_1_fps", a.low_1_fps, b.low_1_fps);
    add_rate(c.run, "low_01_fps", a.low_01_fps, b.low_01_fps);
    add(c.run, "p99_ms", "ms", a.p99_ms, b.p99_ms, true, a.p99_ms > 0.0 && b.p99_ms > 0.0);
    add(c.run, "stutters", "count", a.stutters, b.stutters, true, true);
    add_rate(c.run, "game_steps_per_s", a.steps_per_s, b.steps_per_s, "per_s");
    add_rate(c.run, "game_steps_low_1_per_s", a.steps_low_1, b.steps_low_1, "per_s");
    add_time(c.run, "gpu_ms", passes_sum(a), passes_sum(b));
    add_time(c.run, "game_thread_ms", a.game_ms, b.game_ms);
    add_time(c.run, "render_thread_ms", a.render_ms, b.render_ms);
    add_time(c.run, "audio_ms", a.audio_ms, b.audio_ms);
    add(c.run, "gpu_memory_peak_mb", "mb", first.gpu_memory_peak_mb, second.gpu_memory_peak_mb, true,
        first.gpu_memory_peak_mb != 0u && second.gpu_memory_peak_mb != 0u);

    for (const StageView& stage : a.stages) {
        const StageView* const other = find_stage(b, stage.stage);
        if (other == nullptr) {
            c.first_only.push_back(stage.stage);
            continue;
        }
        ComparedStage compared{stage.stage, {}};
        add_rate(compared.figures, "average_fps", stage.average_fps, other->average_fps);
        add_rate(compared.figures, "low_10_fps", stage.low_10_fps, other->low_10_fps);
        add_rate(compared.figures, "low_1_fps", stage.low_1_fps, other->low_1_fps);
        add(compared.figures, "p99_ms", "ms", stage.p99_ms, other->p99_ms, true, stage.p99_ms > 0.0 && other->p99_ms > 0.0);
        add(compared.figures, "stutters", "count", stage.stutters, other->stutters, true, true);
        add_time(compared.figures, "gpu_ms", stage.gpu_ms, other->gpu_ms);
        add_time(compared.figures, "game_thread_ms", stage.game_ms, other->game_ms);
        add_time(compared.figures, "render_thread_ms", stage.render_ms, other->render_ms);
        add(compared.figures, "load_ms", "ms", stage.load_ms, other->load_ms, true, stage.load_ms > 0.0 && other->load_ms > 0.0);
        c.stages.push_back(std::move(compared));
    }
    for (const StageView& stage : b.stages) {
        if (find_stage(a, stage.stage) == nullptr) c.second_only.push_back(stage.stage);
    }

    if (!a.gpu_passes.empty() && !b.gpu_passes.empty()) {
        const auto ms_of = [](const PartView& part, const std::string& pass) {
            const auto at = std::find_if(part.gpu_passes.begin(), part.gpu_passes.end(), [&](const auto& p) { return p.first == pass; });
            return at != part.gpu_passes.end() ? at->second : 0.0;
        };
        for (const auto& [pass, ms] : a.gpu_passes) c.passes.push_back({pass, "ms", ms, ms_of(b, pass), true});
        for (const auto& [pass, ms] : b.gpu_passes) {
            const bool seen = std::any_of(a.gpu_passes.begin(), a.gpu_passes.end(), [&](const auto& p) { return p.first == pass; });
            if (!seen) c.passes.push_back({pass, "ms", 0.0, ms, true});
        }
    }
    return c;
}

std::string comparison_json(const Comparison& c, const ResultView& first, const ResultView& second) {
    std::string out = "{\n  \"schema\": " + std::to_string(kCompareSchema) + ",\n  \"first\": " + run_json(first) +
                      ",\n  \"second\": " + run_json(second) + ",\n  \"run\": " + compared_json(c.run, "    ") + ",\n  \"stages\": [";
    bool any = false;
    for (const ComparedStage& stage : c.stages) {
        out += std::string(any ? "," : "") + "\n    {\"stage\": " + json_quoted(stage.stage) + ", \"figures\": " +
               compared_json(stage.figures, "      ") + "}";
        any = true;
    }
    return out + "],\n  \"first_only\": " + names_json(c.first_only) + ",\n  \"second_only\": " + names_json(c.second_only) +
           ",\n  \"gpu_passes\": " + compared_json(c.passes, "    ") + "\n}\n";
}

std::string comparison_csv(const Comparison& c, const ResultView& first, const ResultView& second) {
    // A byte order mark: a spreadsheet then reads the names as UTF-8.
    std::string out = "\xEF\xBB\xBFpart,name,unit,first,second,difference,percent,better\r\n";
    const auto line_of = [&](const char* part, const std::string& name, const std::string& a, const std::string& b) {
        out += std::string(part) + "," + field(name) + ",," + field(a) + ',' + field(b) + ",,,\r\n";
    };
    const auto text_line = [&](const char* name, const std::string& a, const std::string& b) { line_of("about", name, a, b); };
    // Every name either run knows, the first's in order; one it does not know stays empty.
    const auto text_lines = [&](const char* part, const std::vector<std::pair<std::string, std::string>>& a,
                                const std::vector<std::pair<std::string, std::string>>& b) {
        const auto value_in = [](const std::vector<std::pair<std::string, std::string>>& fields, const std::string& name) {
            const auto at = std::find_if(fields.begin(), fields.end(), [&](const auto& f) { return f.first == name; });
            return at != fields.end() ? at->second : std::string();
        };
        for (const auto& [name, value] : a) line_of(part, name, value, value_in(b, name));
        for (const auto& [name, value] : b) {
            if (value_in(a, name).empty()) line_of(part, name, std::string(), value);
        }
    };
    text_line("created_utc", first.created_utc, second.created_utc);
    text_line("renderer", first.backend, second.backend);
    text_line("gpu", first.gpu, second.gpu);
    text_line("driver", first.driver, second.driver);
    text_line("cpu", first.cpu, second.cpu);
    text_line("test_mode", first.test_mode, second.test_mode);
    text_line("limiter", first.yours.limiter, second.yours.limiter);
    text_lines("settings", settings_fields(first.yours.settings), settings_fields(second.yours.settings));
    text_lines("observed", observed_fields(first.yours.observed), observed_fields(second.yours.observed));
    csv_lines(out, "run", c.run);
    for (const ComparedStage& stage : c.stages) csv_lines(out, stage.stage, stage.figures);
    csv_lines(out, "gpu_passes", c.passes);
    return out;
}

std::filesystem::path comparison_file(const std::filesystem::path& first, const std::filesystem::path& second) {
    return first.parent_path() / ("compare-" + time_of(first) + "-" + time_of(second));
}

bool write_comparison(const std::filesystem::path& first_file, const ResultView& first, const std::filesystem::path& second_file,
                      const ResultView& second) {
    const Comparison c = compare_results(first, second);
    const std::filesystem::path base = comparison_file(first_file, second_file);
    const std::filesystem::path json = std::filesystem::path(base).concat(".json");
    const std::filesystem::path csv = std::filesystem::path(base).concat(".csv");
    if (!io::write_file_atomically(json, comparison_json(c, first, second))) return false;
    if (io::write_file_atomically(csv, comparison_csv(c, first, second))) return true;
    std::error_code error;
    std::filesystem::remove(json, error);  // one without the other would look whole
    return false;
}

}  // namespace galaxy::bench
