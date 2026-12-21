// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
#include "galaxy/benchmark_recommend.h"
#include "galaxy/benchmark_stats.h"
#include "galaxy/render/render_config.h"
#include "galaxy/strict_json.h"

#include <algorithm>
#include <cmath>
#include <string>

namespace galaxy::bench {
namespace {

// The most lines a recommendation asks for above the panel's: larger internal resolutions are the player's to choose.
constexpr unsigned kRecommendedMost = 2160u;

bool measured(const Measured& m, Feature feature) {
    const double price = m.price_per_mpixel[static_cast<std::size_t>(feature)];
    return price >= 0.0 && std::isfinite(price);
}

double price(const Measured& m, Feature feature) {
    return measured(m, feature) ? m.price_per_mpixel[static_cast<std::size_t>(feature)] : 0.0;
}

bool on(const Choice& c, Feature feature) {
    switch (feature) {
    case Feature::Msaa: return c.msaa_samples > 1u;
    case Feature::Ao: return c.ambient_occlusion;
    case Feature::Enhanced: return c.enhanced_lighting;
    case Feature::Smaa: return c.aa == 1u || c.aa == 2u;  // SMAA, or auto (SMAA below 1.5x the window); FXAA unpriced
    case Feature::Bloom: return c.bloom != 0u;
    case Feature::Count: break;
    }
    return false;
}

void turn_off(Choice& c, GiveUp step) {
    switch (step) {
    case GiveUp::Msaa: c.msaa_samples = 1u; break;
    case GiveUp::Ao: c.ambient_occlusion = false; break;
    case GiveUp::Enhanced: c.enhanced_lighting = false; break;
    case GiveUp::Smaa: c.aa = 0u; break;
    case GiveUp::Bloom: c.bloom = 0u; break;
    case GiveUp::HeightAbovePanel:
    case GiveUp::HeightBelowPanel: break;
    }
}

// The probe's line for a choice's passes: their prices join the per-pixel term.
render::GpuTimeFit fit_of(const Measured& m, const Choice& c) {
    render::GpuTimeFit fit = m.base;
    for (std::size_t f = 0; f < kFeatureCount; ++f) {
        if (on(c, static_cast<Feature>(f))) {
            fit.b_ms_per_pixel += price(m, static_cast<Feature>(f)) / 1e6;
        }
    }
    return fit;
}

}  // namespace

double probe_ms(const Measured& m, const Choice& choice, double pixels) noexcept {
    return render::predicted_gpu_ms(fit_of(m, choice), pixels);
}

double predicted_vram(const Measured& m, const Choice& choice, double pixels) noexcept {
    if (!(m.vram_budget > 0.0) || !(m.vram_peak > 0.0)) {
        return 0.0;
    }
    const double now = render::scene_resident_bytes(m.current_pixels, m.current.msaa_samples, kRecommendDepthBytes);
    const double then = render::scene_resident_bytes(pixels, choice.msaa_samples, kRecommendDepthBytes);
    return std::max(0.0, m.vram_peak - now + then);
}

namespace {

// The choice for a picture drawn every `frames` steps (1: each, 60 a second; 2: kHalfRateFps): the GPU and the render
// thread have `frames` steps' budget for it, the game thread still one step's for each step.
Recommendation recommend_at(const Measured& m, unsigned frames) noexcept {
    Recommendation r;
    if (!m.base.valid || !(m.worst_gpu_ms > 0.0) || m.output_lines == 0u || m.output_width == 0u) {
        return r;
    }
    r.valid = true;
    const unsigned width = m.output_width, lines = m.output_lines;
    const double budget = render::fit_budget_ms() * static_cast<double>(frames);
    r.budget_ms = budget;
    const double tail = std::max(m.tail, kMinTail);
    const double current_probe = probe_ms(m, m.current, m.current_pixels);
    // The heaviest stage over the probe's stage, at the player's settings, and the frame's tail: the fit's heavy factor.
    const double heavy = (current_probe > 0.0 ? m.worst_gpu_ms / current_probe : 1.0) * tail;
    // The game thread's step counted `frames` times against the picture's budget: it must hold one step's.
    const double game_ms = m.worst_game_cpu_ms * tail * static_cast<double>(frames);
    const double render_ms = m.worst_render_cpu_ms * tail;
    const double cpu_ms = std::max(game_ms, render_ms);
    r.cpu_bound = cpu_ms > budget;
    r.cpu_thread = !r.cpu_bound ? "" : game_ms >= render_ms ? "game" : "render";
    const auto pixels_at = [&](unsigned height) { return render::scene_pixels(height, width, lines); };
    const auto gpu_at = [&](const Choice& c, double pixels) { return probe_ms(m, c, pixels) * heavy; };
    // 2D: a choice never takes the device past its share of video memory (render::kFitMemoryShare, the renderers' rule
    // for a new scene size): on a 2 GB card MSAA 4 at the panel's lines can, where its time fits.
    const double memory_cap = render::kFitMemoryShare * m.vram_budget;
    const auto memory_fits = [&](const Choice& c, double pixels) {
        const double vram = predicted_vram(m, c, pixels);
        return vram == 0.0 || vram <= memory_cap;
    };
    // The largest height at or below `height` (0: the panel's lines) whose memory fits; the fit's floor (480, or the panel's
    // lines when it has no more) when none.
    const auto memory_height = [&](const Choice& c, unsigned height) {
        if (memory_fits(c, pixels_at(height))) {
            return height;
        }
        const double cap = pixels_at(height);
        unsigned best = lines <= render::kFitLowestHeight ? 0u : render::kFitLowestHeight;  // the fit's floor
        for (const unsigned h : render::kInternalHeights) {
            if (h >= render::kFitLowestHeight && h <= std::max(kRecommendedMost, lines) && pixels_at(h) < cap && memory_fits(c, pixels_at(h))) {
                best = h;
            }
        }
        return best;
    };

    // The richest start: every pass the probe measured, at its measured quality (MSAA 4, SMAA high); the player's bloom
    // strength when it is on.
    Choice c = m.current;
    c.msaa_samples = measured(m, Feature::Msaa) ? 4u : 1u;
    c.ambient_occlusion = measured(m, Feature::Ao);
    c.enhanced_lighting = measured(m, Feature::Enhanced);
    c.aa = measured(m, Feature::Smaa) ? 1u : 0u;
    c.smaa_quality = c.aa != 0u ? 2u : m.current.smaa_quality;
    c.bloom = !measured(m, Feature::Bloom) ? 0u : m.current.bloom != 0u ? m.current.bloom : 100u;

    const auto finish = [&](const Choice& chosen, double pixels) {
        r.choice = chosen;
        r.choice.max_fps = frames == 2u ? kHalfRateFps : 0u;
        r.predicted_ms = std::max(gpu_at(chosen, pixels), cpu_ms);
        r.fits = r.predicted_ms <= budget;
        r.predicted_vram = predicted_vram(m, chosen, pixels);
        r.memory_fits = memory_fits(chosen, pixels);
        return r;
    };

    if (m.upscaler) {
        // The upscaler's quality sets the scene's size: passes only, at the size measured.
        r.height_left_out = true;
        c.internal_height = m.current.internal_height;
        for (const GiveUp step : kGiveUp) {
            if (gpu_at(c, m.current_pixels) <= budget && memory_fits(c, m.current_pixels)) {
                break;
            }
            turn_off(c, step);
        }
        return finish(c, m.current_pixels);
    }

    // Steps 1-6: with the passes still on, the largest height not below the panel's that fits (above it up to twice its
    // lines, 2160 at most); when none, the next pass goes.
    const unsigned above = std::min(2u * lines, kRecommendedMost);
    for (const GiveUp step : kGiveUp) {
        if (step == GiveUp::HeightBelowPanel) {
            break;
        }
        const unsigned h = render::largest_fitting_height(fit_of(m, c), width, lines, heavy, budget, above);
        if ((h == 0u || h > lines) && gpu_at(c, pixels_at(h)) <= budget) {
            // Above the panel's lines only as far as the memory goes; the panel's own lines must fit it with the passes.
            const unsigned held = memory_height(c, h);
            if (held == h || (h > lines && (held == 0u || held > lines))) {
                c.internal_height = held;
                return finish(c, pixels_at(held));
            }
            if (memory_fits(c, pixels_at(0u))) {
                c.internal_height = 0u;
                return finish(c, pixels_at(0u));
            }
        }
        turn_off(c, step);
    }
    // Step 7: every optional pass off; the largest height below the panel's that fits the time and the memory, else 480.
    c.internal_height = memory_height(c, render::largest_fitting_height(fit_of(m, c), width, lines, heavy, budget));
    return finish(c, pixels_at(c.internal_height));
}

}  // namespace

// 2D: 60 a second when any choice holds it; else, when the game thread holds its 60 steps (the GPU or the render thread is
// what limits), the choice for kHalfRateFps, whose pictures have twice the time: the richest that holds 30, or the
// smallest, said not to fit, when even that does not. A game thread past its step gets the 60 choice (30 cannot help it).
Recommendation recommend(const Measured& m) noexcept {
    const Recommendation full = recommend_at(m, 1u);
    if (!full.valid || full.fits || m.worst_game_cpu_ms * std::max(m.tail, kMinTail) > render::fit_budget_ms()) {
        return full;
    }
    return recommend_at(m, 2u);
}

bool parse_recommendation(std::string_view text, render::RenderConfig& config) {
    json::Value root;
    if (!json::parse(text, root) || root.type != json::Value::Object) return false;
    const json::Value* schema = root.find("schema");
    const json::Value* status = root.find("status");
    if (schema == nullptr || schema->number_or(0.0) != static_cast<double>(kResultSchema) || status == nullptr ||
        status->type != json::Value::String || status->text != "complete") {
        return false;
    }
    const json::Value* rec = root.find("recommendation");
    const json::Value* rows = rec != nullptr ? rec->find("settings") : nullptr;
    if (rows == nullptr || rows->type != json::Value::Array || rows->items.empty()) return false;
    render::RenderConfig c = config;
    for (const json::Value& row : rows->items) {
        const json::Value* key_value = row.find("key");
        const json::Value* recommended = row.find("recommended");
        if (key_value == nullptr || key_value->type != json::Value::String || recommended == nullptr ||
            !recommended->integer || recommended->number < 0.0 || recommended->number > 65535.0) {
            return false;
        }
        const std::string& key = key_value->text;
        const unsigned value = static_cast<unsigned>(recommended->number);
        if (key == "internal_height") {
            if (std::find(render::kInternalHeights.begin(), render::kInternalHeights.end(), value) ==
                render::kInternalHeights.end()) return false;
            // A recommended height is the scene's size: the 3D is drawn at all of it.
            c.internal_height = value;
            if (c.upscaler == 0u) c.chosen.render_scale = 100u;
        } else if (key == "render_scale" && value == 100u) {
            if (c.upscaler == 0u) c.chosen.render_scale = value;
        } else if (key == "msaa_samples") {
            if (value != 1u && value != 2u && value != 4u && value != 8u) return false;
            c.msaa_samples = value;
        } else if (key == "ambient_occlusion" && value <= 1u) {
            c.ambient_occlusion = value != 0u;
        } else if (key == "enhanced_lighting" && value <= 1u) {
            c.enhanced_lighting = value != 0u;
        } else if (key == "aa" && value <= 3u) {
            c.aa_mode = value;
        } else if (key == "smaa_quality" && value <= 3u) {
            c.smaa_quality = value;
        } else if (key == "bloom" && value <= render::kMaxBloom) {
            c.bloom = value;
        } else if (key == "max_fps" && value == kHalfRateFps) {
            // Half the step's rate: no in-between pictures and no generated frames either.
            c.max_fps = static_cast<float>(value);
            c.frame_generation = 0u;
        } else {
            return false;  // not a key or a value write_result writes
        }
    }
    config = c;
    return true;
}

}  // namespace galaxy::bench
