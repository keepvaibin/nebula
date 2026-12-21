// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The benchmark's results pages (settings_benchmark_page.h) and their graph (benchmark_results.h): the table's marks
// as the game reads them, and the graph's scale and stage columns.
#include "galaxy/ui/settings_benchmark_page.h"

#include <iostream>
#include <limits>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
namespace bench = galaxy::bench;
namespace ui = galaxy::ui;

void check(bool value, const char* label) {
    if (!value) throw std::runtime_error(label);
}

std::vector<std::string> split(const std::string& text, char at) {
    std::vector<std::string> out(1u);
    for (const char c : text) {
        if (c == at) {
            out.emplace_back();
        } else {
            out.back() += c;
        }
    }
    return out;
}

bench::PartView part(double fps, std::size_t stages) {
    bench::PartView p;
    p.present = true;
    p.average_fps = fps;
    p.low_10_fps = fps * 0.85;
    p.low_1_fps = fps * 0.7;
    p.p99_ms = 1000.0 / (fps * 0.6);
    p.stutters = 3u;
    p.steps_per_s = 59.96;
    p.steps_low_1 = 58.4;
    p.limiter = "gpu";
    p.gpu_passes = {{"opaque", 4.0}, {"bloom", 1.0}, {"scene ao", 0.5}, {"ao denoise", 0.25}, {"present", 0.001}};
    p.game_ms = 2.0;
    p.render_ms = 3.0;
    p.audio_ms = 0.5;
    for (std::size_t i = 0u; i < stages; ++i) {
        bench::StageView s;
        s.stage = i == 0u ? "CosmosGardenGalaxy" : "HeavenlyBeachGalaxy";
        s.average_fps = fps;
        s.low_10_fps = fps * 0.85;
        s.low_1_fps = fps * 0.7;
        s.p99_ms = 12.5;
        p.stages.push_back(s);
    }
    return p;
}

bench::ResultView result(const char* when, const char* backend) {
    bench::ResultView r;
    r.created_utc = when;
    r.status = "complete";
    r.backend = backend;
    r.gpu = "Example\tGPU\nName";  // the table's own separators in a name never make cells
    r.driver = "1.2.3";
    r.cpu = "Example CPU";
    r.os = "Example OS";
    r.ram_mb = 16384u;
    r.gpu_memory_peak_mb = 900u;
    r.logical_cores = 8u;
    r.output_width = 1920u;
    r.output_height = 1080u;
    r.refresh_hz = 60.0;
    r.verdict = "fits";
    r.yours = part(143.0, 2u);
    r.yours.stages[1].average_fps = 98.6;
    return r;
}

// Every cell of a table: its marks in order, then at most one of '@' and '"'; a second group starts at one column.
void check_marks(const std::string& table, std::size_t columns, const char* label) {
    std::size_t second = 0u;
    for (const std::string& line : split(table, '\n')) {
        const std::vector<std::string> cells = split(line, '\t');
        check(cells.size() <= columns, label);
        for (std::size_t c = 0u; c < cells.size(); ++c) {
            const std::string& cell = cells[c];
            if (!cell.empty() && cell[0] == '|') {
                check(c != 0u && (second == 0u || second == c), label);
                second = c;
            }
            std::size_t at = 0u;
            for (const char mark : {'|', '*', '#', '<'}) {
                if (at < cell.size() && cell[at] == mark) ++at;
            }
            check(cell.find_first_of("|*#<", at) == std::string::npos || cell[at] == '"', label);
        }
    }
}
}  // namespace

int main() {
    try {
        const ui::BenchmarkClock clock = [](const std::string&) { return std::string("2026-11-15 01:43"); };
        const std::vector<bench::ResultView> runs = {result("2026-11-15T09:43:00Z", "d3d12"),
                                                    result("2026-11-14T09:43:00Z", "vulkan")};
        const std::vector<ui::BenchmarkPage> pages = ui::benchmark_pages(runs, 0u, clock);
        check(pages.size() == 6u, "five pages and the comparison with the other run");
        check(pages[0].title == "SUMMARY" && pages[0].graph, "the summary has the graph");
        check(pages[1].title == "STAGES" && !pages[1].graph, "the stages page has none");
        check(pages[2].title == "WHERE THE TIME GOES" && pages[3].title == "SETTINGS" && pages[4].title == "EARLIER RUNS", "the other pages");

        // Summary: two columns, the outcome and the numbers.
        check_marks(pages[0].table, 2u, "summary marks");
        check(pages[0].table.find("RESULT\tMEETS 60 FPS TARGET\nTARGET\t60 FPS, 1% LOW OF 58 OR MORE\n") != std::string::npos,
              "the outcome, and what it means");
        check(pages[0].table.find("TEST MODE") == std::string::npos && pages[0].table.find("GAME SPEED") == std::string::npos,
              "an older result says no more than it knows");
        {
            std::vector<bench::ResultView> one = {runs[0]};
            const auto summary = [&] { return ui::benchmark_pages(one, 0u, clock)[0].table; };
            const auto says = [&](const char* what) { return summary().find(what) != std::string::npos; };
            one[0].test_mode = "as_played";
            one[0].yours.simulation = "holds";
            one[0].yours.limiter = "waiting";
            one[0].yours.frame_limited = true;
            one[0].yours.limiter_basis = "measured";
            check(says("\nTEST MODE\tAS PLAYED\n") && says("\nGAME SPEED\tFULL SPEED\n") && says("\nLIMITED BY\tFRAME RATE LIMIT"),
                  "a run as played, held by the player's own limit");
            one[0].test_mode = "throughput";
            one[0].yours.simulation = "behind";
            one[0].yours.frame_limited = false;
            one[0].yours.limiter_basis = "undetermined";
            check(says("\nTEST MODE\tNO FRAME RATE LIMIT\n") && says("\nGAME SPEED\tSLOWED DOWN\n") && says("\nLIMITED BY\tNOT DETERMINED"),
                  "a run with no limit whose steps fell behind, its limiter not known");
            one[0].yours.limiter = "render thread";
            one[0].yours.limiter_basis = "estimated";
            check(says("\nLIMITED BY\tTHE RENDER THREAD\n\tESTIMATED: THIS DEVICE TELLS NO GPU TIMES"), "an estimate says it is one");
            one[0].one_configuration = false;
            check(says("RESULT\tTHE SETTINGS CHANGED DURING THE RUN\n"), "figures of no one configuration are no verdict");
        }
        check(pages[0].table.find("AVERAGE\t143 FPS") != std::string::npos, "whole above 100 FPS");
        check(pages[0].table.find("GAME STEPS A SECOND\t60.0") != std::string::npos &&
                  pages[0].table.find("GAME STEPS, 1% LOW\t58.4") != std::string::npos,
              "the game's own steps beside the pictures");

        // Stages: the stage column left aligned, a stage named by its id, each part's heading spanning.
        check_marks(pages[1].table, 6u, "stage marks");
        check(pages[1].table.rfind("\t#<STAGE\t#AVERAGE", 0) == 0, "the stage heading is left aligned");
        check(pages[1].table.find("1\t<@CosmosGardenGalaxy\t143 FPS") != std::string::npos, "a stage line");
        check(pages[1].table.find("\n#YOUR SETTINGS\n") != std::string::npos, "the part heading is a line alone");
        check(pages[1].table.find("2\t<@HeavenlyBeachGalaxy\t98.6 FPS") != std::string::npos, "one place under 100 FPS");

        // Where the time goes: four cells a line, the hardware group's names left aligned.
        check_marks(pages[2].table, 4u, "time marks");
        for (const std::string& line : split(pages[2].table, '\n')) {
            const std::vector<std::string> cells = split(line, '\t');
            check(cells.size() == 4u ? cells[2][0] == '|' : cells.size() == 2u, "two groups of two");
        }
        check(pages[2].table.find("\"Example GPU Name") != std::string::npos, "a name's tab and break become spaces");
        {
            // A device's whole name (an emulator's runs long); a longer one cut, its end marked.
            std::vector<bench::ResultView> named = runs;
            named[0].gpu = "Goldfish GFXStream (NVIDIA GeForce RTX 5090 Laptop GPU)";
            named[0].driver = std::string(80u, 'x');
            const std::string table = ui::benchmark_pages(named, 0u, clock)[2].table;
            check(table.find("\"Goldfish GFXStream (NVIDIA GeForce RTX 5090 Laptop GPU)\n") != std::string::npos,
                  "a long name whole");
            check(table.find("\"" + std::string(37u, 'x') + "...\n") != std::string::npos, "a cut name ends in ...");
        }
        check(pages[2].table.find("|MEMORY\t16 GB") != std::string::npos, "memory in GB");
        check(pages[2].table.find("\"opaque\t4.00 MS (70%)") != std::string::npos, "a pass no renderer names, as it is");
        check(pages[2].table.find("\nBLOOM\t1.00 MS (17%)") != std::string::npos, "a pass by its feature's name");
        check(pages[2].table.find("\nAMBIENT OCCLUSION\t0.75 MS (13%)") != std::string::npos, "one feature's passes together");
        check(pages[2].table.find("SCREEN OUTPUT") == std::string::npos, "a feature under 0.005 ms left out");

        // The settings: the player's beside what ran, in the menu's sections. An older result's, the little it knows.
        {
            check_marks(pages[3].table, 6u, "settings marks");
            std::vector<bench::ResultView> one = {runs[0]};
            bench::ResultView& r = one[0];
            const auto table = [&] { return ui::benchmark_pages(one, 0u, clock)[3].table; };
            // A group's lines, each its three cells; the second group's start at the mark.
            const auto group = [&](std::size_t which) {
                std::vector<std::string> out;
                for (const std::string& line : split(table(), '\n')) {
                    const std::vector<std::string> cells = split(line, '\t');
                    const std::size_t first = which * 3u;
                    if (cells.size() <= first) continue;
                    std::string text = cells[first];
                    if (which == 1u) {
                        check(!text.empty() && text[0] == '|', "every line of the second group starts at its mark");
                        text.erase(0u, 1u);
                    }
                    for (std::size_t c = 1u; c < 3u; ++c) text += "\t" + (first + c < cells.size() ? cells[first + c] : std::string());
                    if (text != "\t\t") out.push_back(text);
                }
                return out;
            };
            const auto says = [&](const std::string& what) {
                for (const std::size_t which : {0u, 1u}) {
                    for (const std::string& line : group(which)) {
                        if (line == what) return true;
                    }
                }
                return false;
            };
            const auto names = [&](const char* label) { return table().find(label) != std::string::npos; };
            check(table() == "NO STAGE WAS MEASURED", "no settings known: said, with no made-up line");
            r.yours.settings.known = true;
            r.yours.settings.msaa_samples = 4u;
            r.yours.settings.aa = 1u;
            check(says("#GRAPHICS\t#YOUR SETTINGS\t#IN USE") && says("MSAA\t4X\t\"-") && says("ANTI-ALIASING\tSMAA\tSMAA") &&
                      says("INTERNAL RESOLUTION\tNATIVE\t\"-") && says("AMBIENT OCCLUSION\tOFF\tOFF"),
                  "an older result: its choices, and what ran not known");
            r.yours.settings.ambient_occlusion = true;
            check(says("AMBIENT OCCLUSION\tON\tON"), "an older result does not say which occlusion");
            check(!names("LOOK") && !names("UPSCALING") && !names("RENDER SCALE") && !names("FRAME RATE") && !names("VSYNC") && group(1u).empty(),
                  "no line for what it never wrote, and one group");

            bench::SettingsView s;
            s.known = true;
            s.look = "enhanced";
            s.render_scale = 100u;
            s.dynamic_resolution = true;
            s.upscaler_chosen = "auto";
            s.aa = 2u;
            s.msaa_samples = 2u;
            s.ambient_occlusion = true;
            s.ambient_occlusion_ssao = false;
            s.present_mode = "vsync";
            s.vsync_interval = 1u;
            s.max_fps = 60.0;
            s.hdr = true;
            r.settings = s;
            r.yours.settings = s;
            r.yours.output_width = 1920u;
            r.yours.output_height = 1080u;
            bench::ObservedView& ran = r.yours.observed;
            ran.known = true;
            ran.scene_width = 1920u;
            ran.scene_height = 1080u;
            ran.msaa_samples = 2u;
            ran.upscaler = "none";
            ran.dynamic_resolution = false;
            ran.frame_generation = false;
            ran.hdr = true;
            ran.waits_for_refresh = true;
            check_marks(table(), 6u, "settings marks");
            check(group(0u) == std::vector<std::string>{"#GRAPHICS\t#YOUR SETTINGS\t#IN USE", "LOOK\tENHANCED\tENHANCED", "UPSCALING\tAUTO\tOFF",
                                                        "INTERNAL RESOLUTION\tNATIVE\t1920X1080", "RENDER SCALE\t100%\t1920X1080",
                                                        "DYNAMIC RESOLUTION\tON\tOFF", "ANTI-ALIASING\tAUTO\tAUTO", "MSAA\t2X\t2X",
                                                        "AMBIENT OCCLUSION\tGTAO\tGTAO"},
                  "the picture's settings on the left");
            check(group(1u) == std::vector<std::string>{"#FRAME RATE\t#YOUR SETTINGS\t#IN USE", "INTERPOLATION\tOFF\tOFF",
                                                        "FRAME RATE LIMIT\t60 FPS\t60 FPS", "#DISPLAY\t\t", "VSYNC\tON\tON", "HDR\tON\tON"},
                  "the frame rate's and the display's on the right");
            s.max_fps = 0.0;
            r.settings = s;
            r.refresh_hz = 60.0;
            check(says("INTERPOLATION\tOFF\tOFF") && says("FRAME RATE LIMIT\tMATCH REFRESH\t60 FPS"), "nothing between on a 60 Hz display");
            r.refresh_hz = 120.0;
            check(says("INTERPOLATION\tNATIVE\tOFF") && says("TARGET FRAME RATE\tMATCH REFRESH\t60 FPS"), "pictures between on a 120 Hz display");

            s.look = "ray_traced";
            s.render_scale = 67u;
            s.upscaler_chosen = "dlss";
            s.aa = 1u;
            s.rt_preset = "custom";
            s.rt_levels = {3u, 2u, 1u, 4u, 0u, 2u};
            s.rt_denoiser = "auto";
            s.max_fps = 120.0;
            r.test_mode = "throughput";
            r.settings = s;
            r.yours.settings = s;  // what a run with no limit sets over them
            r.yours.settings.present_mode = "immediate";
            r.yours.settings.vsync_interval = 0u;
            r.yours.settings.max_fps = std::numeric_limits<double>::infinity();
            ran.scene_width = 2560u;
            ran.scene_height = 1440u;
            ran.resolution_share = 0.875;
            ran.msaa_samples = 1u;
            ran.upscaler = "DLSS";
            ran.denoiser = "ray reconstruction";
            ran.dynamic_resolution = true;
            ran.ray_tracing = true;
            ran.hdr = false;
            ran.waits_for_refresh = false;
            check_marks(table(), 6u, "settings marks");
            check(says("LOOK\tRAY TRACED\tRAY TRACED") && says("INTERNAL RESOLUTION\tNATIVE\t1920X1080") && says("RENDER SCALE\t67%\t2560X1440") &&
                      says("DYNAMIC RESOLUTION\tON\t88%") && says("UPSCALING\t\"DLSS\t\"DLSS"),
                  "the picture's settings");
            check(!names("ANTI-ALIASING") && !names("MSAA") && !names("AMBIENT OCCLUSION"), "no line where the menu has no row");
            check(group(1u) == std::vector<std::string>{"#RAY TRACING\t#YOUR SETTINGS\t#IN USE", "RAY TRACING PRESET\tCUSTOM\tCUSTOM",
                                                        "SUN SHADOWS\tHIGH\tHIGH", "LOCAL AND EMISSIVE LIGHTS\tMEDIUM\tMEDIUM",
                                                        "SKY AND INDIRECT LIGHTING\tLOW\tLOW", "REFLECTIONS\tULTRA\tULTRA",
                                                        "WATER, GLASS AND CRYSTALS\tOFF\tOFF", "VOLUMETRICS\tMEDIUM\tMEDIUM",
                                                        "DENOISER\tAUTO\tRAY RECONSTRUCTION", "#DISPLAY\t\t", "VSYNC\tON\tOFF", "HDR\tON\tOFF"},
                  "ray tracing on the right: the six levels and the denoiser that ran, then the display");
            check(says("VSYNC\tON\tOFF") && says("#FRAME RATE\t\t") && says("INTERPOLATION\tNATIVE\tNATIVE") &&
                      says("TARGET FRAME RATE\t120 FPS\tUNLIMITED") && says("HDR\tON\tOFF"),
                  "what the run set over them, and what the display did not take");
            check(group(0u).back() == "TARGET FRAME RATE\t120 FPS\tUNLIMITED" && group(1u).back() == "HDR\tON\tOFF" &&
                      group(0u).size() + 3u >= group(1u).size() && group(1u).size() + 3u >= group(0u).size(),
                  "each further section under the shorter side: the frame rate's left, the display's under ray tracing");
            s.frame_generation = 1u;
            r.settings = s;
            check(says("INTERPOLATION\tDLSS FRAME GENERATION\tNATIVE"), "frame generation asked for that did not run");
            ran.frame_generation = true;
            check(says("INTERPOLATION\tDLSS FRAME GENERATION\tDLSS FRAME GENERATION"), "and that did");
            // What was asked for and did not run.
            ran.upscaler = "none";
            ran.denoiser = "none";
            ran.ray_tracing = false;
            check(says("UPSCALING\t\"DLSS\tOFF") && says("ANTI-ALIASING\tSMAA\tSMAA") && says("LOOK\tRAY TRACED\tNOT RUNNING") &&
                      says("RAY TRACING PRESET\tCUSTOM\tNOT RUNNING") && says("SUN SHADOWS\tHIGH\tOFF") && says("DENOISER\tAUTO\tNOT RUNNING"),
                  "a fallback is seen");
            ran.denoiser = "metalfx denoised";
            check(says("DENOISER\tAUTO\tMETALFX"), "MetalFX's denoiser is never called Ray Reconstruction");
            ran.upscaler.clear();
            ran.varied = true;
            check(says("UPSCALING\t\"DLSS\tVARIED"), "stages that ran another thing");
            // A display that always waits for its refresh does so whatever was chosen.
            ran.waits_for_refresh = true;
            check(says("VSYNC\tON\tON"), "what the display does");
        }

        // Earlier runs: the renderer left aligned, the shown run marked on every cell.
        check_marks(pages[4].table, 6u, "runs marks");
        check(split(pages[4].table, '\n').size() == 3u, "a heading and a line each");
        const std::vector<std::string> lines = split(ui::benchmark_pages(runs, 1u, clock)[4].table, '\n');
        check(lines[0] == "#DATE\t#<RENDERER\t#<TEST MODE\t#AVERAGE\t#10% LOW\t#1% LOW", "the runs heading");
        {
            // Each run by its test; two of different tests are not set side by side.
            std::vector<bench::ResultView> two = runs;
            two[0].test_mode = "as_played";
            const std::vector<ui::BenchmarkPage> mixed = ui::benchmark_pages(two, 0u, clock);
            const std::vector<std::string> rows = split(mixed[4].table, '\n');
            check(rows[1].find("\t*<AS PLAYED\t") != std::string::npos && rows[2].find("\t<\"-\t") != std::string::npos, "each run's test");
            check(mixed.size() == 5u, "runs of two tests are not compared");
            two[1].test_mode = "as_played";
            check(ui::benchmark_pages(two, 0u, clock).size() == 6u, "two of one test are");
            two[1].one_configuration = false;
            check(ui::benchmark_pages(two, 0u, clock).size() == 5u, "but not one whose settings changed");
        }
        check(lines[1].rfind("\"2026-11-15 01:43\t<\"Direct3D 12\t", 0) == 0, "a run not shown: no mark");
        check(lines[2].rfind("*\"2026-11-15 01:43\t*<\"Vulkan\t*", 0) == 0, "the shown run: marked, renderer left aligned");

        // Two runs compared: both dates, the better figure marked, the change in percent of the other run's.
        {
            std::vector<bench::ResultView> two = runs;
            two[1].yours = part(130.0, 2u);
            two[1].yours.stutters = 0u;
            two[1].yours.game_ms = 1.0;
            ui::BenchmarkPage page = ui::benchmark_pages(two, 0u, clock)[5];
            check(page.title == "TWO RUNS COMPARED" && page.against == 1 && !page.graph, "the comparison's page");
            check(pages[0].against == -1 && pages[3].against == -1 && pages[4].against == -1, "the other pages compare nothing");
            check_marks(page.table, 4u, "comparison marks");
            for (const std::string& line : split(page.table, '\n')) {
                const std::vector<std::string> cells = split(line, '\t');
                for (const std::string& cell : cells) check(cell.empty() || cell[0] != '|', "a comparison is one group");
            }
            check(page.table.rfind("\t#\"2026-11-15 01:43\t#\"2026-11-15 01:43\t#CHANGE\n", 0) == 0, "the dates over the columns");
            check(page.table.find("\nAVERAGE\t*143 FPS\t130 FPS\t\"+10.0%\n") != std::string::npos, "the better average marked");
            check(page.table.find("\nSTUTTERS (OVER 25 MS)\t3\t*0\t\"+3\n") != std::string::npos, "stutters against none: how many more");
            check(page.table.find("\nGAME THREAD\t2.00 MS\t*1.00 MS\t\"+100.0%\n") != std::string::npos, "a shorter time is better");
            check(page.table.find("\nRENDER THREAD\t3.00 MS\t3.00 MS\t\"0.0%") != std::string::npos, "equal: neither marked");
            check(page.table.find("\n<@HeavenlyBeachGalaxy\t98.6 FPS\t*130 FPS\t\"-24.2%") != std::string::npos, "each stage's average");
            ui::add_export_line(page, "compare-a-b.json, .csv");
            check(page.table.size() > 9u && page.table.find("\nSAVED AS\t\"compare-a-b.json, .csv") != std::string::npos, "where it was written");
            ui::add_export_line(page, "");
            check(page.table.find("\nTHE FILE COULD NOT BE WRITTEN") != std::string::npos, "or that it was not");
            two[1].status = "aborted";
            check(ui::benchmark_pages(two, 0u, clock).size() == 5u, "a stopped run is not compared");
        }

        // Outcomes.
        bench::ResultView r = runs[0];
        r.status = "aborted";
        r.failure = "stopped";
        check(ui::benchmark_outcome(r) == "STOPPED BEFORE THE END", "stopped");
        r.failure = "closed";
        check(ui::benchmark_outcome(r) == "CLOSED BEFORE THE END", "closed");
        r.status = "failed";
        check(ui::benchmark_outcome(r) == "DID NOT FINISH", "failed");
        check(ui::benchmark_local_time("2026-11-15 09:43").empty() && ui::benchmark_local_time("2026-13-15T09:43:00Z").empty(),
              "a time not written as benchmark.cpp writes it is none");
        const std::string local = ui::benchmark_local_time("2026-11-15T09:43:00Z");
        check(local.size() == 16u && local[4] == '-' && local[7] == '-' && local[10] == ' ' && local[13] == ':',
              "a local time");

        // The graphs' moments: two stages of part 0 side by side by the time each took, the other part's frames left out.
        std::vector<bench::FrameList> lists(3u);
        lists[0].part = 0u;
        lists[0].frame_ms.assign(600u, 8.0f);   // 4.8 s
        lists[0].frame_ms[300u] = 40.0f;
        lists[1].part = 0u;
        lists[1].frame_ms.assign(100u, 16.0f);  // 1.6 s
        lists[2].part = 1u;
        lists[2].frame_ms.assign(100u, 90.0f);
        const bench::FrameGraph graph = bench::frame_graph(lists, 0u, ui::kBenchmarkGraphColumns);
        check(graph.mean_ms.size() == 240u && graph.longest_ms.size() == 240u, "as many moments as asked for");
        check(graph.stage_starts == std::vector<unsigned>{0u, 180u}, "each stage by its share of the time");
        unsigned slow = 0u;
        for (std::size_t i = 0u; i < 240u; ++i) {
            check(graph.mean_ms[i] <= graph.longest_ms[i], "a moment's longest frame is no shorter than its mean");
            slow += graph.longest_ms[i] == 40.0f ? 1u : 0u;
            check(i < 180u ? graph.mean_ms[i] >= 8.0f && graph.mean_ms[i] <= 40.0f : graph.mean_ms[i] == 16.0f, "its own stage's frames");
        }
        check(slow >= 1u && slow <= 2u, "one long frame stays in its moment");
        {
            // More moments than frames: each inside a frame shows it. A stage of one frame still has a column.
            std::vector<bench::FrameList> few(2u);
            few[0].frame_ms.assign(3u, 20.0f);
            few[1].frame_ms.assign(1u, 0.01f);
            few[1].frame_ms.push_back(std::numeric_limits<float>::quiet_NaN());
            const bench::FrameGraph sparse = bench::frame_graph(few, 0u, 64u);
            check(sparse.mean_ms.size() == 64u && sparse.stage_starts == std::vector<unsigned>{0u, 63u}, "a short stage has a column");
            for (std::size_t i = 0u; i < 63u; ++i) check(sparse.longest_ms[i] == 20.0f, "a moment inside a frame");
            check(sparse.longest_ms[63] == 0.01f, "what is no time is left out");
        }
        check(bench::frame_graph(lists, 2u, 240u).mean_ms.empty(), "no frames: no graph");
        check(bench::frame_graph(lists, 0u, 10u).mean_ms.empty() && bench::frame_graph(lists, 0u, 5000u).mean_ms.empty(), "no such size");
    } catch (const std::exception& e) {
        std::cerr << "FAILED: " << e.what() << "\n";
        return 1;
    }
    std::cout << "settings_benchmark_page tests passed\n";
    return 0;
}
