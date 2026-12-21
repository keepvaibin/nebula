// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
#pragma once

// Two benchmark results side by side (benchmark_results.h): each figure of the first run, the second's, how far they are
// apart and which is better, and the same as a file. The results window shows it (settings_benchmark_page.h) and writes
// it, as JSON for a program and as CSV for a spreadsheet.

#include "galaxy/benchmark_results.h"

#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace galaxy::bench {

// The comparison file's schema.
inline constexpr unsigned kCompareSchema = 1u;

enum class Better { Same, First, Second };

struct Compared {
    std::string name;   // "average_fps": the result file's own name for it
    std::string unit;   // "fps", "ms", "count", "per_s"
    double first = 0.0, second = 0.0;
    bool less_is_better = false;
    [[nodiscard]] double difference() const noexcept { return first - second; }
    // How much more or less the first has than the second, in percent of the second; 0 when the second is 0.
    [[nodiscard]] double percent() const noexcept { return second != 0.0 ? (first - second) * 100.0 / second : 0.0; }
    // Runs of one build differ by a percent or so: closer than kSamePercent is the same.
    [[nodiscard]] Better better() const noexcept;
};
inline constexpr double kSamePercent = 1.0;

struct ComparedStage {
    std::string stage;
    std::vector<Compared> figures;
};

struct Comparison {
    std::vector<Compared> run;           // the whole run's
    std::vector<ComparedStage> stages;   // the stages both measured, in the first's order
    std::vector<Compared> passes;        // the GPU's passes, the first's heaviest first; one run's alone: 0 in the other
    std::vector<std::string> first_only, second_only;  // stages one run alone measured: not compared
};

// Whether two results can be put side by side: both finished, each measured one configuration (ResultView), and both ran
// the same test: what a device can render and what a player sees at their own limit are not one figure.
[[nodiscard]] bool can_compare(const ResultView& first, const ResultView& second) noexcept;
// A figure one of them does not know is left out.
[[nodiscard]] Comparison compare_results(const ResultView& first, const ResultView& second);

[[nodiscard]] std::string comparison_json(const Comparison& c, const ResultView& first, const ResultView& second);
// One line a figure: part, name, unit, first, second, difference, percent, better. Numbers have a point in every locale.
[[nodiscard]] std::string comparison_csv(const Comparison& c, const ResultView& first, const ResultView& second);

// The comparison's file beside the results, without its ending: "compare-<first's time>-<second's time>".
[[nodiscard]] std::filesystem::path comparison_file(const std::filesystem::path& first, const std::filesystem::path& second);
// Writes `<comparison_file>.json` and `.csv`; false when either could not be written (none is then left half written).
[[nodiscard]] bool write_comparison(const std::filesystem::path& first_file, const ResultView& first,
                                    const std::filesystem::path& second_file, const ResultView& second);

}  // namespace galaxy::bench
