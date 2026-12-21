// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
#include "galaxy/pacing.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <vector>

namespace galaxy::pacing {

namespace {

// The p-th percentile (0..100) of values, nearest rank; 0 for none. Sorts its argument.
double percentile(std::vector<double>& values, double p) {
    if (values.empty()) return 0.0;
    std::sort(values.begin(), values.end());
    const std::size_t rank = static_cast<std::size_t>(std::ceil(p / 100.0 * static_cast<double>(values.size())));
    return values[std::min(values.size() - 1, rank == 0 ? 0 : rank - 1)];
}

double average(const std::vector<double>& values) {
    if (values.empty()) return 0.0;
    double sum = 0.0;
    for (const double v : values) sum += v;
    return sum / static_cast<double>(values.size());
}

// The gaps between two pictures shown one after the other the check of a reported refresh needs before it judges it.
constexpr std::size_t kLeastGaps = 16;

// The window's refresh period: the renderer's report, unless the pictures shown contradict it. A display that keeps its refresh
// shows no two pictures less than a refresh apart, so a report longer by more than a twentieth than the median gap between two
// pictures shown one after the other (gaps under 1 ms, two pictures at one refresh, left out) is not the display's, and that
// median is (P-335: the tablet's reports said 33.333 ms while its pictures came 8.3 ms apart).
std::int64_t checked_refresh(const std::vector<Picture>& pictures, std::int64_t reported, std::int64_t frequency) {
    if (reported <= 0) return reported;
    std::vector<std::int64_t> gaps;
    const std::int64_t least = frequency / 1000;
    std::int64_t last = 0;
    for (const Picture& p : pictures) {
        if (p.displayed_qpc <= 0) continue;
        if (last != 0 && p.displayed_qpc - last >= least) gaps.push_back(p.displayed_qpc - last);
        last = p.displayed_qpc;
    }
    if (gaps.size() < kLeastGaps) return reported;
    std::nth_element(gaps.begin(), gaps.begin() + static_cast<std::ptrdiff_t>(gaps.size() / 2), gaps.end());
    const std::int64_t median = gaps[gaps.size() / 2];
    return median * 20 < reported * 19 ? median : reported;
}

}  // namespace

void Window::add_step(std::int64_t start_qpc) {
    steps_.push_back(start_qpc);
}

void Window::add_step_work(std::int64_t work_ns) {
    step_work_us_.push_back(static_cast<double>(work_ns) / 1000.0);
}

void Window::add_picture(const Picture& picture) {
    pictures_.push_back(picture);
}

void Window::forget_displayed() {
    for (Picture& p : pictures_) {
        if (p.displayed_qpc > 0) p.displayed_qpc = 0;
    }
    has_before_ = false;
}

void Window::clear() {
    next();
    has_before_ = false;
}

void Window::next() {
    for (auto p = pictures_.rbegin(); p != pictures_.rend(); ++p) {
        if (p->displayed_qpc > 0) {
            before_ = *p;
            has_before_ = true;
            break;
        }
    }
    steps_.clear();
    step_work_us_.clear();
    pictures_.clear();
    cpu_ns_ = -1;
    threads_.clear();
    gpu_ms_.clear();
    gpu_most_ms_ = 0.0f;
}

Summary Window::summarize(std::int64_t reported_refresh_qpc, std::int64_t frequency) const {
    Summary s;
    const std::int64_t refresh_qpc = checked_refresh(pictures_, reported_refresh_qpc, frequency);
    const double us_per_tick = 1e6 / static_cast<double>(frequency);
    s.steps = steps_.size();
    if (steps_.size() >= 2) {
        s.seconds = static_cast<double>(steps_.back() - steps_.front()) / static_cast<double>(frequency);
        // Steps a second over the steps' own span: n steps begin n - 1 periods apart.
        if (s.seconds > 0.0) s.steps_per_second = static_cast<double>(steps_.size() - 1) / s.seconds;
    }
    s.pictures = pictures_.size();
    s.refresh_ms = static_cast<double>(refresh_qpc) * us_per_tick / 1000.0;

    std::vector<double> offsets;  // display - content, us
    std::vector<double> delays;
    std::vector<double> render;
    std::vector<double> generated_render;
    const Picture* last = nullptr;
    const Picture* shown_before = has_before_ ? &before_ : nullptr;  // the picture shown before, for the jumps
    std::uint64_t held_run = 0;  // the still run of the last shown picture and all presented since it; 0 broken or none
    for (const Picture& p : pictures_) {
        if (p.still_run != held_run) held_run = 0;
        (p.generated ? generated_render : render).push_back(static_cast<double>(p.render_ns) / 1000.0);
        if (p.generated) ++s.generated;
        if (p.displayed_qpc < 0) {
            ++s.doubled_pictures;  // the renderer knows it never reached the display
            continue;
        }
        if (p.displayed_qpc == 0) {
            ++s.unreported;
            continue;
        }
        ++s.displayed;
        const double offset = static_cast<double>(p.displayed_qpc - p.content_qpc) * us_per_tick;
        offsets.push_back(offset);
        if (shown_before != nullptr && !p.seam && !shown_before->seam) {
            const double change =
                std::abs(offset - static_cast<double>(shown_before->displayed_qpc - shown_before->content_qpc) * us_per_tick);
            s.jump_max_us = std::max(s.jump_max_us, change);
            if (change > 1000.0) ++s.jumps;
        }
        shown_before = &p;
        if (!p.generated && p.step_qpc != 0) delays.push_back(static_cast<double>(p.displayed_qpc - p.step_qpc) * us_per_tick);
        if (last != nullptr && refresh_qpc > 0) {
            const double period = static_cast<double>(refresh_qpc);
            const long long shown = std::llround(static_cast<double>(p.displayed_qpc - last->displayed_qpc) / period);
            const long long asked = std::max(1LL, std::llround(static_cast<double>(p.asked_qpc - last->asked_qpc) / period));
            if (shown <= 0) {
                ++s.doubled_pictures;
            } else if (shown > asked) {
                s.missed_refreshes += static_cast<std::uint64_t>(shown - asked);
                // Due at the one before's display moment + the refreshes asked; called in time by half a refresh: the system's.
                const double due = static_cast<double>(last->displayed_qpc) + static_cast<double>(asked) * period;
                if (p.called_qpc != 0 && static_cast<double>(p.called_qpc) + period / 2.0 <= due) {
                    s.missed_system += static_cast<std::uint64_t>(shown - asked);
                } else if (held_run != 0) {
                    s.missed_still += static_cast<std::uint64_t>(shown - asked);
                }
            } else if (shown == asked) {
                ++s.on_time;
            }
        }
        last = &p;
        held_run = p.still_run;
    }
    if (!offsets.empty()) {
        std::vector<double> sorted = offsets;
        const double median = percentile(sorted, 50.0);
        std::vector<double> errors;
        std::uint64_t within = 0;
        for (const double o : offsets) {
            const double e = std::abs(o - median);
            errors.push_back(e);
            if (e <= 1000.0) ++within;
        }
        s.animation_within_1ms = static_cast<double>(within) / static_cast<double>(offsets.size());
        s.animation_p99_us = percentile(errors, 99.0);
    }
    s.delay_avg_us = average(delays);
    s.delay_p99_us = percentile(delays, 99.0);
    s.render_avg_us = average(render);
    s.render_p99_us = percentile(render, 99.0);
    s.generated_render_avg_us = average(generated_render);
    s.generated_render_p99_us = percentile(generated_render, 99.0);
    std::vector<double> work = step_work_us_;
    s.step_work_avg_us = average(work);
    s.step_work_p99_us = percentile(work, 99.0);
    s.step_work_max_us = work.empty() ? 0.0 : work.back();  // sorted by the percentile
    if (cpu_ns_ >= 0 && !steps_.empty()) {
        s.cpu_known = true;
        s.cpu_us_per_step = static_cast<double>(cpu_ns_) / 1000.0 / static_cast<double>(steps_.size());
    }
    if (!gpu_ms_.empty()) {
        std::vector<double> gpu;
        gpu.reserve(gpu_ms_.size());
        for (const float ms : gpu_ms_) gpu.push_back(static_cast<double>(ms) * 1000.0);
        s.gpu_known = true;
        s.gpu_frames = gpu.size();
        s.gpu_avg_us = average(gpu);
        s.gpu_p99_us = percentile(gpu, 99.0);
        s.gpu_max_us = std::max(static_cast<double>(gpu_most_ms_) * 1000.0, gpu.empty() ? 0.0 : gpu.back());
        if (s.refresh_ms > 0.0) {
            const double period_us = s.refresh_ms * 1000.0;
            s.gpu_over_refresh = static_cast<std::uint64_t>(std::count_if(gpu.begin(), gpu.end(), [period_us](double us) { return us > period_us; }));
        }
    }
    if (!threads_.empty() && !steps_.empty()) {
        s.work_known = true;
        for (const ThreadWorkNs& t : threads_) {
            const double us = static_cast<double>(t.ns) / 1000.0 / static_cast<double>(steps_.size());
            s.thread_cpu.push_back({t.name, us});
            s.cpu_work_us_per_step += us;
        }
    }
    return s;
}

}  // namespace galaxy::pacing
