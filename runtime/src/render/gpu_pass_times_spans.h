// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// GPU work timed as spans that may overlap, billed so that no instant counts twice. Metal times its work this way: each
// command buffer by its GPUStartTime and GPUEndTime, each encoder by its boundary samples. A command buffer the GPU
// takes up while it still runs the one before (a later pass waiting on an earlier one's results) starts early, so the
// spans' plain sum can run to several times the frame.
// An instant two spans share is billed to the one given first (submitted first), as a timestamp between two passes
// bills the work still in flight to the pass before it on Direct3D 12 and Vulkan (gpu_pass_ms). So each span is billed
// at most its own length, and the billed lengths add up to the union of the spans: never more than the first begin to
// the last end.
#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <span>
#include <vector>

namespace galaxy::render {

struct TimedSpan {
    double begin = 0.0, end = 0.0;  // any one unit; a span that ends at or before it begins, or is not finite, has no time
};

[[nodiscard]] inline bool timed_span_valid(const TimedSpan& span) noexcept {
    return std::isfinite(span.begin) && std::isfinite(span.end) && span.end > span.begin;
}

// Each span's billed length, in the order given (submission order).
[[nodiscard]] inline std::vector<double> exclusive_spans(std::span<const TimedSpan> spans) {
    std::vector<double> billed(spans.size(), 0.0);
    std::vector<double> cuts;
    cuts.reserve(spans.size() * 2u);
    for (const TimedSpan& span : spans) {
        if (timed_span_valid(span)) {
            cuts.push_back(span.begin);
            cuts.push_back(span.end);
        }
    }
    std::sort(cuts.begin(), cuts.end());
    cuts.erase(std::unique(cuts.begin(), cuts.end()), cuts.end());
    for (std::size_t k = 0u; k + 1u < cuts.size(); ++k) {
        const double from = cuts[k], to = cuts[k + 1u];
        for (std::size_t i = 0u; i < spans.size(); ++i) {
            if (timed_span_valid(spans[i]) && spans[i].begin <= from && spans[i].end >= to) {
                billed[i] += to - from;
                break;
            }
        }
    }
    return billed;
}

}  // namespace galaxy::render
