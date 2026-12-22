// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The GPU's time by pass (gpu_pass_times.h).
#include "galaxy/render/gpu_pass_times.h"

#include "galaxy/benchmark.h"
#include "galaxy/gpu_frame_window.h"
#include "galaxy/render_api.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <utility>

namespace galaxy::render {

const char* const kGpuPassPageNames[kGpuPassCount] = {
    "scene", "resolve", "frame read", "display copy", "bloom", "scene aa", "scene ao", "upscale", "present", "camera",
    "ao distance", "ao occlusion", "ao denoise", "ao upsample", "ao apply", "uploads", "poses"};
const char* const kGpuPassLogNames[kGpuPassCount] = {
    "scene", "resolve", "frame-read", "display-copy", "bloom", "scene-aa", "scene-ao", "upscale", "present", "camera",
    "ao-distance", "ao-occlusion", "ao-denoise", "ao-upsample", "ao-apply", "uploads", "poses"};

GpuPassMs gpu_pass_ms(const std::uint64_t* ticks, const GpuPass* marks, unsigned interval_count, double ms_per_tick,
                      unsigned valid_bits) noexcept {
    GpuPassMs ms{};
    for (unsigned i = 0u; i < interval_count; ++i) {
        const auto pass = static_cast<std::size_t>(marks[i]);
        if (const auto interval = timestamp_ticks(ticks[i], ticks[i + 1u], valid_bits);
            pass < kGpuPassCount && interval) {
            ms[pass] += static_cast<double>(*interval) * ms_per_tick;
        }
    }
    return ms;
}

const char* const kFrameBucketKeys[kFrameBucketCount] = {
    "async_simulation", "visibility", "top_level", "surface", "world_cache", "direct_light",
    "paths", "water", "volume", "finish", "denoise", "post"};
const char* const kFrameBucketNames[kFrameBucketCount] = {
    "Async simulation", "Visibility and shadows", "Top level", "Surface", "World cache", "Direct light",
    "Paths", "Water and glass", "Volume", "Finish", "Denoise and upscale", "Post"};

namespace {

struct BucketName {
    std::string_view pass;
    FrameBucket bucket;
};

constexpr BucketName kBucketOf[] = {
    // The raster's (GpuPass). The scene's own light and its ambient occlusion are part of drawing it; what comes after
    // the picture is whole is post.
    {"scene", FrameBucket::Visibility}, {"uploads", FrameBucket::Visibility},
    {"scene ao", FrameBucket::Visibility}, {"scene-ao", FrameBucket::Visibility},
    {"ao distance", FrameBucket::Visibility}, {"ao-distance", FrameBucket::Visibility},
    {"ao occlusion", FrameBucket::Visibility}, {"ao-occlusion", FrameBucket::Visibility},
    {"ao denoise", FrameBucket::Visibility}, {"ao-denoise", FrameBucket::Visibility},
    {"ao upsample", FrameBucket::Visibility}, {"ao-upsample", FrameBucket::Visibility},
    {"ao apply", FrameBucket::Visibility}, {"ao-apply", FrameBucket::Visibility},
    {"poses", FrameBucket::AsyncSimulation},
    {"upscale", FrameBucket::Denoise},
    {"resolve", FrameBucket::Post}, {"frame read", FrameBucket::Post}, {"frame-read", FrameBucket::Post},
    {"display copy", FrameBucket::Post}, {"display-copy", FrameBucket::Post}, {"bloom", FrameBucket::Post},
    {"scene aa", FrameBucket::Post}, {"scene-aa", FrameBucket::Post}, {"present", FrameBucket::Post},
    {"camera", FrameBucket::Post},
    // The tracer's walk (core/rt_walk.h kRtNodes). A filter is the denoiser's, whichever light it filters.
    {"tlas", FrameBucket::TopLevel}, {"builds", FrameBucket::AsyncSimulation},
    {"primary-vis", FrameBucket::Visibility}, {"surface", FrameBucket::Surface},
    {"sun", FrameBucket::DirectLight}, {"lights", FrameBucket::DirectLight},
    {"sharc-clear", FrameBucket::WorldCache}, {"sharc-update", FrameBucket::WorldCache},
    {"sharc-resolve", FrameBucket::WorldCache},
    {"near", FrameBucket::Paths}, {"indirect", FrameBucket::Paths}, {"indirect-up", FrameBucket::Paths},
    {"reflect", FrameBucket::Paths}, {"paths", FrameBucket::Paths},
    {"volume", FrameBucket::Volume}, {"volume-paths", FrameBucket::Volume}, {"scatter", FrameBucket::Volume},
    {"primary-vis-clear", FrameBucket::Water}, {"surface-clear", FrameBucket::Water},
    {"sun-clear", FrameBucket::Water}, {"sun-soft-1", FrameBucket::Water}, {"sun-soft-2", FrameBucket::Water},
    {"transmit", FrameBucket::Water}, {"transmit-paths", FrameBucket::Water},
    {"transmit-under", FrameBucket::Water}, {"transmit-glass", FrameBucket::Water},
    {"clear", FrameBucket::Water}, {"apply", FrameBucket::Finish}, {"apply-lit", FrameBucket::Finish},
    {"apply-reference", FrameBucket::Finish}, {"reflect-out", FrameBucket::Finish},
    {"paths-out", FrameBucket::Finish}, {"accumulate-first", FrameBucket::Finish},
    {"accumulate", FrameBucket::Finish}, {"accumulate-back", FrameBucket::Finish},
    {"sun-tiles", FrameBucket::Denoise}, {"sun-time", FrameBucket::Denoise}, {"sun-blur", FrameBucket::Denoise},
    {"sun-blur-last", FrameBucket::Denoise}, {"near-time", FrameBucket::Denoise},
    {"lights-time", FrameBucket::Denoise}, {"lights-variance", FrameBucket::Denoise},
    {"lights-space-1", FrameBucket::Denoise},
    {"lights-space-2", FrameBucket::Denoise}, {"lights-space-4", FrameBucket::Denoise},
    {"lights-spec-space", FrameBucket::Denoise}, {"lights-spec-space-2", FrameBucket::Denoise}, {"lights-spec-space-4", FrameBucket::Denoise},
    {"indirect-time", FrameBucket::Denoise}, {"indirect-variance", FrameBucket::Denoise},
    {"indirect-space-1", FrameBucket::Denoise},
    {"indirect-space-2", FrameBucket::Denoise}, {"indirect-space-4", FrameBucket::Denoise},
    {"reflect-time", FrameBucket::Denoise}, {"reflect-space-1", FrameBucket::Denoise},
    {"reflect-space-2", FrameBucket::Denoise}, {"clear-time", FrameBucket::Denoise},
    {"rr-guides", FrameBucket::Denoise},
    {"sun-raw", FrameBucket::DirectLight}, {"lights-space-raw", FrameBucket::Denoise}, {"indirect-space-raw", FrameBucket::Denoise},
    {"reflect-space-raw", FrameBucket::Denoise}, {"reflect-out-raw", FrameBucket::Finish},
    // A developer's measure of the signals (--diagnostics rt-signals, rt-signal-*), never in play.
    {"signal-sun", FrameBucket::Finish}, {"signal-lamps", FrameBucket::Finish}, {"signal-highlights", FrameBucket::Finish},
    {"signal-reflections", FrameBucket::Finish}, {"signal-bounce", FrameBucket::Finish}, {"signal-near", FrameBucket::Finish},
    {"signal-clear", FrameBucket::Finish}, {"signal-air", FrameBucket::Finish},
    // The water's async submission beside the tracer's graphics work (core/rt_walk.cpp read_pass_times): the spectrum,
    // ripples, clipmap displacement and refits.
    {"water async", FrameBucket::AsyncSimulation},
};

std::size_t index(FrameBucket bucket) noexcept {
    return static_cast<std::size_t>(bucket);
}

void add(FrameTable& table, const PassMs& pass, double ms) {
    const FrameBucket bucket = frame_bucket(pass.name);
    if (bucket == FrameBucket::Count) {
        if (std::find(table.unnamed.begin(), table.unnamed.end(), pass.name) == table.unnamed.end()) {
            table.unnamed.emplace_back(pass.name);
        }
        return;
    }
    table.ms[index(bucket)] += ms;
    table.ran[index(bucket)] = true;
}

bool usable(double ms) noexcept {
    return std::isfinite(ms) && ms > 0.0;
}

std::string ms_text(double ms) {
    char text[32];
    std::snprintf(text, sizeof(text), "%.3f ms", ms);
    return text;
}

}  // namespace

FrameBucket frame_bucket(std::string_view pass) noexcept {
    for (const BucketName& name : kBucketOf) {
        if (name.pass == pass) return name.bucket;
    }
    return FrameBucket::Count;
}

FrameTable frame_table(std::span<const PassMs> raster, std::span<const PassMs> tracer, double walk_ms,
                       std::string_view holder, std::span<const PassMs> compute) {
    FrameTable table;
    const double walk = usable(walk_ms) ? walk_ms : 0.0;
    table.traced = walk > 0.0;
    for (const PassMs& pass : raster) {
        if (!usable(pass.ms)) continue;
        table.frame_ms += pass.ms;
        add(table, pass, table.traced && pass.name == holder ? pass.ms - walk : pass.ms);
    }
    double inside = 0.0;
    for (const PassMs& pass : tracer) {
        if (!usable(pass.ms)) continue;
        inside += pass.ms;
        add(table, pass, pass.ms);
    }
    table.untimed_ms = walk - inside;
    for (const PassMs& pass : compute) {
        if (!usable(pass.ms)) continue;
        table.async_ms += pass.ms;
        add(table, pass, pass.ms);
    }
    return table;
}

FrameBucketSet needed_buckets(bool traced, bool water) noexcept {
    FrameBucketSet needed = bucket_bit(FrameBucket::Visibility) | bucket_bit(FrameBucket::Post);
    if (traced) {
        for (const FrameBucket bucket :
             {FrameBucket::AsyncSimulation, FrameBucket::TopLevel, FrameBucket::Surface, FrameBucket::WorldCache,
              FrameBucket::DirectLight, FrameBucket::Paths, FrameBucket::Volume, FrameBucket::Finish, FrameBucket::Denoise}) {
            needed |= bucket_bit(bucket);
        }
        if (water) needed |= bucket_bit(FrameBucket::Water);
    }
    return needed;
}

std::vector<std::string> check_frame_table(const FrameTable& table, FrameBucketSet needed) {
    std::vector<std::string> faults;
    for (const std::string& name : table.unnamed) {
        faults.push_back("no bucket takes the pass \"" + name + "\"");
    }
    double sum = table.untimed_ms;
    for (std::size_t bucket = 0u; bucket < kFrameBucketCount; ++bucket) {
        sum += table.ms[bucket];
        if ((needed & bucket_bit(static_cast<FrameBucket>(bucket))) != 0u && !table.ran[bucket]) {
            faults.push_back(std::string("no pass was timed for ") + kFrameBucketKeys[bucket]);
        }
        if (table.ms[bucket] < -kFrameTableSlackMs) {
            faults.push_back(std::string("the tracer took longer than the pass that holds it (") + kFrameBucketKeys[bucket] + ")");
        }
    }
    const double whole = table.frame_ms + table.async_ms;
    const double slack = std::max(kFrameTableSlackMs, whole * 0.01);
    if (!(std::fabs(sum - whole) <= slack)) {
        faults.push_back("the buckets add up to " + ms_text(sum) + " of a frame of " + ms_text(whole));
    }
    if (table.untimed_ms < -kFrameTableSlackMs) {
        faults.push_back("the tracer's passes took " + ms_text(-table.untimed_ms) + " longer than the walk that held them");
    }
    return faults;
}

AsyncOverlap async_overlap(std::span<const GpuSpan> spans) {
    std::vector<std::pair<double, double>> queues[2];
    for (const GpuSpan& span : spans) {
        if (std::isfinite(span.begin_ms) && std::isfinite(span.end_ms) && span.end_ms > span.begin_ms) {
            queues[span.compute ? 1u : 0u].emplace_back(span.begin_ms, span.end_ms);
        }
    }
    // The time at least one of a list's spans covers.
    const auto covered = [](std::vector<std::pair<double, double>> list) {
        std::sort(list.begin(), list.end());
        double total = 0.0, until = -HUGE_VAL;
        for (const auto& [begin, end] : list) {
            if (end <= until) continue;
            total += end - std::max(begin, until);
            until = end;
        }
        return total;
    };
    AsyncOverlap overlap;
    overlap.graphics_ms = covered(queues[0]);
    overlap.async_ms = covered(queues[1]);
    std::vector<std::pair<double, double>> both = queues[0];
    both.insert(both.end(), queues[1].begin(), queues[1].end());
    overlap.frame_ms = covered(std::move(both));
    overlap.exposed_ms = std::max(0.0, overlap.frame_ms - overlap.graphics_ms);
    overlap.hidden_ms = std::max(0.0, overlap.async_ms - overlap.exposed_ms);
    overlap.efficiency = overlap.async_ms > 0.0 ? std::clamp(overlap.hidden_ms / overlap.async_ms, 0.0, 1.0) : 0.0;
    return overlap;
}

bool GpuPassTimes::begin_frame(bool timed) noexcept {
    if (!timed && timed_) {
        for (std::atomic<float>& average : average_) {
            average.store(0.0f, std::memory_order_relaxed);
        }
    }
    timed_ = timed;
    return timed;
}

void GpuPassTimes::add_frame(const GpuPassMs& frame_ms, bool game_frame) noexcept {
    for (std::size_t pass = 0u; pass < kGpuPassCount; ++pass) {
        window_[pass] += frame_ms[pass];
        if (frame_ms[pass] > 0.0) {
            const float before = average_[pass].load(std::memory_order_relaxed);
            const float value = static_cast<float>(frame_ms[pass]);
            average_[pass].store(before == 0.0f ? value : before + (value - before) * 0.1f, std::memory_order_relaxed);
        }
    }
    ++window_frames_;
    galaxy::bench::note_gpu_frame(kGpuPassPageNames, frame_ms.data(), kGpuPassCount, game_frame);
}

std::size_t GpuPassTimes::page_times(GpuPassTime* out, std::size_t capacity) const noexcept {
    std::size_t count = 0u;
    for (std::size_t pass = 0u; pass < kGpuPassCount && count < capacity; ++pass) {
        if (const float ms = average_[pass].load(std::memory_order_relaxed); ms > 0.0f) {
            out[count++] = {kGpuPassPageNames[pass], ms};
        }
    }
    return count;
}

std::string GpuPassTimes::take_window(bool field) {
    std::string text;
    if (window_frames_ != 0u) {
        char item[64];
        for (std::size_t pass = 0u; pass < kGpuPassCount; ++pass) {
            if (window_[pass] <= 0.0) {
                continue;
            }
            const double ms = window_[pass] / static_cast<double>(window_frames_);
            if (field) {
                std::snprintf(item, sizeof(item), "%s%s:%.3f", text.empty() ? " gpu-pass-ms=" : ",", kGpuPassLogNames[pass], ms);
            } else {
                std::snprintf(item, sizeof(item), " %s=%.3f", kGpuPassLogNames[pass], ms);
            }
            text += item;
        }
    }
    window_.fill(0.0);
    window_frames_ = 0u;
    return text;
}

std::string GpuPassTimes::take_window_list() {
    return take_window(false);
}

std::string GpuPassTimes::take_window_field() {
    return take_window(true);
}

void FrameGpuTime::add(double gpu_ms, bool scene_drawn, bool generated) noexcept {
    const auto smooth = [gpu_ms](double& ema) { ema = ema == 0.0 ? gpu_ms : ema + (gpu_ms - ema) * 0.1; };
    if (scene_drawn) {
        smooth(scene_ema_ms_);
        galaxy::gpu_window::add(gpu_ms);  // the pacing window's (its [pace] line's gpu_* fields)
    }
    if (generated) {
        generated_ms_ += gpu_ms;
        ++generated_samples_;
        smooth(generated_ema_ms_);
    }
}

void FrameGpuTime::take_generated(double& total_ms, std::uint64_t& samples) noexcept {
    total_ms = std::exchange(generated_ms_, 0.0);
    samples = std::exchange(generated_samples_, 0u);
}

}  // namespace galaxy::render
