// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// benchmark_compare.h: two results' figures side by side, which is better, and the JSON and CSV files read back.
#include "galaxy/benchmark_compare.h"

#include "galaxy/strict_json.h"

#include <cmath>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <string>

namespace {
namespace bench = galaxy::bench;
namespace json = galaxy::json;

int s_failures = 0;
void expect(bool ok, const std::string& what) {
    if (!ok) {
        std::fprintf(stderr, "FAIL: %s\n", what.c_str());
        ++s_failures;
    }
}

bench::ResultView result(const char* when, double fps, double gpu_scene) {
    bench::ResultView r;
    r.created_utc = when;
    r.status = "complete";
    r.backend = "d3d12";
    r.gpu = "Card, \"fast\"";  // a separator and a quote in a name
    r.gpu_memory_peak_mb = 900u;
    r.yours.present = true;
    r.yours.average_fps = fps;
    r.yours.low_1_fps = fps / 2.0;
    r.yours.p99_ms = 2000.0 / fps;
    r.yours.stutters = 2u;
    r.yours.game_ms = 2.0;
    r.yours.render_ms = -1.0;  // not known
    r.yours.gpu_passes = {{"scene", gpu_scene}, {"bloom", 0.5}};
    for (const char* name : {"CosmosGardenGalaxy", "HeavenlyBeachGalaxy"}) {
        bench::StageView s;
        s.stage = name;
        s.average_fps = fps;
        s.p99_ms = 2000.0 / fps;
        s.gpu_ms = gpu_scene;
        r.yours.stages.push_back(s);
    }
    return r;
}

const bench::Compared* find(const std::vector<bench::Compared>& figures, const char* name) {
    for (const bench::Compared& c : figures) {
        if (c.name == name) return &c;
    }
    return nullptr;
}

std::string text_of(const std::filesystem::path& file) {
    std::ifstream in(file, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), {}};
}

// One CSV line's fields (RFC 4180).
std::vector<std::string> fields(const std::string& line) {
    std::vector<std::string> out(1u);
    bool in_quotes = false;
    for (std::size_t i = 0u; i < line.size(); ++i) {
        if (in_quotes && line[i] == '"' && i + 1u < line.size() && line[i + 1u] == '"') {
            out.back() += line[i++];
        } else if (line[i] == '"') {
            in_quotes = !in_quotes;
        } else if (line[i] == ',' && !in_quotes) {
            out.emplace_back();
        } else {
            out.back() += line[i];
        }
    }
    return out;
}
}  // namespace

int main() {
    bench::ResultView first = result("2026-11-15T07:00:00Z", 120.0, 4.0);
    bench::ResultView second = result("2026-11-14T07:00:00Z", 100.0, 5.0);
    first.yours.stages[1].stage = "OnlyInTheFirst";
    first.yours.gpu_passes.emplace_back("upscale", 0.25);
    second.yours.stutters = 0u;

    expect(bench::can_compare(first, second), "two whole runs can be compared");
    bench::ResultView stopped = second;
    stopped.status = "aborted";
    expect(!bench::can_compare(first, stopped) && !bench::can_compare(stopped, first), "a stopped run cannot");
    bench::ResultView empty = second;
    empty.yours.stages.clear();
    expect(!bench::can_compare(first, empty), "a run that measured nothing cannot");
    bench::ResultView moved = second;
    moved.one_configuration = false;
    expect(!bench::can_compare(first, moved) && !bench::can_compare(moved, first), "a run whose settings changed cannot");
    bench::ResultView played = second;
    played.test_mode = "as_played";
    expect(!bench::can_compare(first, played), "a run as played and one that does not say its test cannot");
    bench::ResultView open = second;
    open.test_mode = "throughput";
    expect(!bench::can_compare(played, open), "a run as played and one with no limit cannot");
    expect(bench::can_compare(played, played), "two of one test can");

    // A result read back: what it does not say is not known, and an older one is judged by its stages.
    {
        const std::string older = text_of(NEBULA_BENCHMARK_FIXTURE), whole = text_of(NEBULA_BENCHMARK_PLAYED_FIXTURE);
        bench::ResultView r;
        expect(bench::parse_result(older, r) && r.test_mode.empty() && r.one_configuration && r.settings.known && r.settings.look.empty() &&
                   !r.settings.render_scale && !r.yours.observed.known && r.yours.limiter_basis.empty() && r.yours.simulation.empty(),
               "an older result: no test, no look, nothing observed");
        std::string unheld = older;
        const std::string held = "\"settings_held\":true";
        unheld.replace(unheld.find(held), held.size(), "\"settings_held\":false");
        expect(bench::parse_result(unheld, r) && !r.one_configuration, "an older result whose settings were not held is of no one configuration");
        expect(bench::parse_result(whole, r) && r.test_mode == "as_played" && r.one_configuration && r.settings.look == "ray_traced" &&
                   r.settings.rt_levels == std::vector<unsigned>{3u, 2u, 1u, 4u, 0u, 2u} && r.settings.render_scale == 100u &&
                   r.yours.settings.upscaler_chosen == "dlss" && r.yours.frame_limited && r.yours.limiter_basis == "measured" &&
                   r.yours.simulation == "holds" && r.recommendation.empty(),
               "a run as played, its settings whole");
        const bench::ObservedView& ran = r.yours.observed;
        expect(ran.known && !ran.varied && ran.scene_width == 1280u && ran.scene_height == 720u && ran.upscaler == "DLSS" &&
                   ran.denoiser == "ray reconstruction" && ran.resolution_share && std::fabs(*ran.resolution_share - 0.95) < 1e-9,
               "and what ran");
        std::string varied = whole;
        const std::string upscaler = "\"upscaler\":\"DLSS\"";
        varied.replace(varied.rfind(upscaler), upscaler.size(), "\"upscaler\":\"none\"");
        expect(bench::parse_result(varied, r) && r.yours.observed.varied && r.yours.observed.upscaler.empty() &&
                   r.yours.observed.denoiser == "ray reconstruction",
               "an upscaler that stopped before the last stage: not named, the rest kept");
    }

    const bench::Comparison c = bench::compare_results(first, second);
    const bench::Compared* average = find(c.run, "average_fps");
    expect(average != nullptr && average->difference() == 20.0 && average->percent() == 20.0 && average->better() == bench::Better::First,
           "more frames a second is better");
    const bench::Compared* p99 = find(c.run, "p99_ms");
    expect(p99 != nullptr && p99->percent() < 0.0 && p99->better() == bench::Better::First, "a shorter frame is better");
    const bench::Compared* stutters = find(c.run, "stutters");
    expect(stutters != nullptr && stutters->percent() == 0.0 && stutters->difference() == 2.0 && stutters->better() == bench::Better::Second,
           "two stutters more than none, with no percent of nothing");
    const bench::Compared* gpu = find(c.run, "gpu_ms");
    expect(gpu != nullptr && gpu->first == 4.75 && gpu->second == 5.5, "the passes together");
    expect(find(c.run, "render_thread_ms") == nullptr && find(c.run, "game_thread_ms") != nullptr, "a time not known is left out");
    expect(find(c.run, "low_10_fps") == nullptr, "a low not measured is left out");
    expect(find(c.run, "game_thread_ms")->better() == bench::Better::Same, "equal is the same");
    expect((bench::Compared{"x", "fps", 100.9, 100.0, false}).better() == bench::Better::Same &&
               (bench::Compared{"x", "fps", 101.5, 100.0, false}).better() == bench::Better::First,
           "within a percent is the same");
    expect(c.stages.size() == 1u && c.stages[0].stage == "CosmosGardenGalaxy", "the stage both measured");
    expect(c.first_only == std::vector<std::string>{"OnlyInTheFirst"} && c.second_only == std::vector<std::string>{"HeavenlyBeachGalaxy"},
           "the others by name");
    expect(c.passes.size() == 3u && c.passes[2].name == "upscale" && c.passes[2].second == 0.0, "a pass one run alone has");

    // The other way round says the same the other way round.
    const bench::Comparison back = bench::compare_results(second, first);
    for (std::size_t i = 0u; i < c.run.size() && i < back.run.size(); ++i) {
        expect(c.run[i].difference() == -back.run[i].difference(), "turned round: " + c.run[i].name);
        expect((c.run[i].better() == bench::Better::First) == (back.run[i].better() == bench::Better::Second), "the better one: " + c.run[i].name);
    }

    // The files, beside the results, read back.
    const std::filesystem::path folder = std::filesystem::temp_directory_path() / "nebula_benchmark_compare_tests";
    std::error_code error;
    std::filesystem::remove_all(folder, error);
    std::filesystem::create_directories(folder, error);
    const std::filesystem::path first_file = folder / "benchmark-20261115T070000Z.json", second_file = folder / "benchmark-20261114T070000Z.json";
    expect(bench::write_comparison(first_file, first, second_file, second), "both files written");
    const std::filesystem::path base = folder / "compare-20261115T070000Z-20261114T070000Z";
    expect(bench::comparison_file(first_file, second_file) == base, "named after both runs");
    expect(bench::list_results(folder).empty(), "a comparison is no result of its own");

    json::Value root;
    expect(json::parse(text_of(std::filesystem::path(base).concat(".json")), root), "the JSON reads");
    const json::Value* run = root.find("run");
    bool found = false;
    if (run != nullptr) {
        for (const json::Value& item : run->items) {
            if (item.find("name")->text != "average_fps") continue;
            found = true;
            expect(item.find("first")->number_or(0.0) == 120.0 && item.find("second")->number_or(0.0) == 100.0 &&
                       item.find("percent")->number_or(0.0) == 20.0 && item.find("better")->text == "first",
                   "its figures");
        }
    }
    expect(found, "the average is in it");
    expect(root.find("first") != nullptr && root.find("first")->find("gpu")->text == "Card, \"fast\"", "a name with a quote whole");
    {
        // Both runs' settings whole, and what ran, in both files.
        bench::ResultView r;
        expect(bench::parse_result(text_of(NEBULA_BENCHMARK_PLAYED_FIXTURE), r), "the fixture reads");
        const bench::Comparison same = bench::compare_results(r, r);
        json::Value told;
        expect(json::parse(bench::comparison_json(same, r, r), told), "its JSON reads");
        const json::Value* const run_told = told.find("first");
        expect(run_told != nullptr && run_told->find("test_mode")->text == "as_played" &&
                   run_told->find("settings")->find("rt_levels")->text == "3 2 1 4 0 2" &&
                   run_told->find("settings")->find("render_scale")->number_or(0.0) == 100.0 &&
                   run_told->find("observed")->find("denoiser")->text == "ray reconstruction",
               "the settings and what ran");
        const std::string lines = bench::comparison_csv(same, r, r);
        expect(lines.find("about,test_mode,,as_played,as_played,,,\r\n") != std::string::npos &&
                   lines.find("settings,rt_levels,,3 2 1 4 0 2,3 2 1 4 0 2,,,\r\n") != std::string::npos &&
                   lines.find("observed,upscaler,,DLSS,DLSS,,,\r\n") != std::string::npos,
               "and in the CSV");
    }
    expect(root.find("stages") != nullptr && root.find("stages")->items.size() == 1u, "its stage");

    const std::string csv = text_of(std::filesystem::path(base).concat(".csv"));
    expect(csv.rfind("\xEF\xBB\xBFpart,name,unit,", 0) == 0, "the CSV's heading");
    std::size_t lines = 0u;
    for (std::size_t at = 0u; at < csv.size();) {
        const std::size_t end = csv.find("\r\n", at);
        if (end == std::string::npos) break;
        const std::vector<std::string> cells = fields(csv.substr(at, end - at));
        expect(cells.size() == 8u, "eight fields a line: " + csv.substr(at, end - at));
        if (cells.size() == 8u && cells[1] == "gpu") expect(cells[3] == "Card, \"fast\"", "a name with a comma and a quote in one field");
        if (cells.size() == 8u && cells[0] == "run" && cells[1] == "average_fps") {
            expect(cells[3] == "120.000" && cells[4] == "100.000" && cells[5] == "20.000" && cells[7] == "first", "the CSV's figures");
        }
        ++lines;
        at = end + 2u;
    }
    expect(lines == 1u + 7u + c.run.size() + c.stages[0].figures.size() + c.passes.size(), "a line a figure " + std::to_string(lines));
    bench::ResultView formula = first;
    formula.gpu = "=1+1";
    expect(bench::comparison_csv(c, formula, second).find("about,gpu,,'=1+1,") != std::string::npos, "a name is never a formula");

    // A folder that cannot be made: a file stands where it would be.
    const std::filesystem::path blocked = folder / "blocked";
    std::ofstream(blocked) << "a file";
    expect(!bench::write_comparison(blocked / "benchmark-a.json", first, second_file, second), "no folder: it says so");
    std::filesystem::remove_all(folder, error);

    if (s_failures == 0) std::printf("benchmark compare: all passed\n");
    return s_failures == 0 ? 0 : 1;
}
