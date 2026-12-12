// SPDX-License-Identifier: GPL-3.0-only
#include "galaxy/ui/settings_model.h"
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <utility>

namespace galaxy::ui {
// A row of buttons; its value is their words with '|' between them (NEBULA_SETTINGS_ROW_BUTTONS).
SettingsRow button_row(std::string label, std::vector<std::string> buttons, std::function<void(RenderConfig&, unsigned)> press,
                       std::string help) {
    SettingsRow row{std::move(label), {}, nullptr, std::move(help)};
    for (const std::string& word : buttons) {
        row.value += (row.value.empty() ? "" : "|") + word;
    }
    row.buttons = std::move(buttons);
    row.press = std::move(press);
    return row;
}
float quality_render_fraction(unsigned quality) {
    // Native, quality, balanced, performance, ultra performance, then ultra quality (5, added after the others so
    // saved settings keep their meaning).
    static constexpr float kRatio[] = {1.0f, 1.5f, 1.7f, 2.0f, 3.0f, 1.3f};
    return 1.0f / kRatio[std::min(quality, 5u)];
}

std::string game_language_name(std::string_view language) {
    // The game's own languages by their own names; a language content adds by its folders' name.
    static constexpr std::pair<std::string_view, std::string_view> kNames[] = {
        {"Japanese", "\xE6\x97\xA5\xE6\x9C\xAC\xE8\xAA\x9E"}, {"German", "DEUTSCH"},  {"French", "FRAN\xC3\x87" "AIS"},
        {"Spanish", "ESPA\xC3\x91" "OL"},                     {"Italian", "ITALIANO"}, {"Dutch", "NEDERLANDS"},
        {"English", "ENGLISH"}};
    for (const auto& [name, shown] : kNames) {
        if (name == language) return std::string(shown);
    }
    if (language.empty()) return "ENGLISH";
    std::string shown(language);
    for (char& c : shown) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    return shown;
}

// Rows the panel shows at once; longer pages scroll.
unsigned native_settings_first_row(unsigned first, unsigned selected, unsigned count) {
    if (count <= kNativeSettingsVisibleRows) return 0u;
    if (selected < first) first = selected;
    if (selected >= first + kNativeSettingsVisibleRows) first = selected + 1u - kNativeSettingsVisibleRows;
    return std::min(first, count - kNativeSettingsVisibleRows);
}

float step_gain(float current, int delta) {
    const float snapped = std::round(current * 20.0f) / 20.0f;
    return std::clamp(snapped + static_cast<float>(delta) * 0.05f, 0.0f, 2.0f);
}

bool display_settings_differ(const RenderConfig& a, const RenderConfig& b) {
    return a.display_mode != b.display_mode || a.monitor != b.monitor ||
        (a.display_mode == render::kDisplayWindowed &&
         (a.window_width != b.window_width || a.window_height != b.window_height));
}

unsigned lighting_mode(const RenderConfig& render) {
    return render.enhanced_lighting ? 2u : render.per_pixel_lighting ? 1u : 0u;
}

namespace {
// RAY TRACING PRESET and the six parts under it. A preset is one change; a part stepped on its own makes the preset
// CUSTOM, which is that part's change and no other (two parts, two changes). Ray tracing turned on or off is the preset.
unsigned ray_tracing_changes(const RenderConfig& draft, const RenderConfig& live) {
    const unsigned preset = draft.ray_tracing_preset();
    const unsigned was = live.ray_tracing_preset();
    constexpr unsigned kCustom = 5u;
    if (preset != kCustom || was == 0u) return preset != was ? 1u : 0u;
    unsigned levels[6]{};
    unsigned live_levels[6]{};
    draft.ray_tracing_running_levels(levels);
    live.ray_tracing_running_levels(live_levels);
    unsigned parts = 0u;
    for (unsigned p = 0; p < 6u; ++p) parts += levels[p] != live_levels[p] ? 1u : 0u;
    // CUSTOM over a preset with every part as the preset has it: the preset row's change alone.
    return std::max(parts, preset != was ? 1u : 0u);
}
}  // namespace

unsigned render_draft_changes(const RenderConfig& draft, const RenderConfig& live) {
    const RenderConfig& d = draft;
    unsigned changes = 0u;
    const auto count = [&changes](bool changed) { changes += changed ? 1u : 0u; };
    // DISPLAY
    count(d.display_mode != live.display_mode);
    count(d.monitor != live.monitor);
    count(d.display_mode == render::kDisplayWindowed &&
          (d.window_width != live.window_width || d.window_height != live.window_height));
    count(d.aspect_mode != live.aspect_mode);
    count(d.vsync_interval != live.vsync_interval);
    count(d.hdr != live.hdr || d.paper_white != live.paper_white);
    count(d.ten_bit_output != live.ten_bit_output);
    count(d.hud_output_resolution != live.hud_output_resolution);
    count(d.hud_internal_resolution != live.hud_internal_resolution);
    // GRAPHICS
    count(d.max_fps != live.max_fps);
    count(d.frame_generation != live.frame_generation);
    count(d.aa_mode != live.aa_mode);
    count(d.smaa_quality != live.smaa_quality);
    count(d.msaa_samples != live.msaa_samples);
    count(d.upscaler != live.upscaler);
    count(d.temporal_quality != live.temporal_quality);
    count(d.spatial_quality != live.spatial_quality);
    count(d.internal_height != live.internal_height);
    count(d.dynamic_resolution != live.dynamic_resolution);
    count(d.sharpness != live.sharpness);
    count(d.anisotropic_filtering != live.anisotropic_filtering);
    count(d.curved_surfaces != live.curved_surfaces);
    count(lighting_mode(d) != lighting_mode(live));
    // One row (off, SSAO, GTAO): one change.
    count(d.ambient_occlusion != live.ambient_occlusion ||
          (d.ambient_occlusion && d.ambient_occlusion_ssao != live.ambient_occlusion_ssao));
    changes += ray_tracing_changes(d, live);
    // DENOISER and LANDING SHADOW show only while ray tracing is on.
    count(d.ray_tracing_enabled && d.ray_tracing_denoiser != live.ray_tracing_denoiser);
    count(d.ray_tracing_enabled && d.ray_tracing_landing_shadow != live.ray_tracing_landing_shadow);
    count(d.bloom != live.bloom);
    count(d.texture_packs != live.texture_packs || (d.texture_packs && d.texture_pack_preload != live.texture_pack_preload));
    count(d.texture_dump != live.texture_dump);
    return changes;
}

void take_render_draft(RenderConfig& applied, const RenderConfig& draft) {
    applied.display_mode = draft.display_mode;
    applied.monitor = draft.monitor;
    applied.window_width = draft.window_width;
    applied.window_height = draft.window_height;
    applied.aspect_mode = draft.aspect_mode;
    applied.vsync_interval = draft.vsync_interval;
    applied.hdr = draft.hdr;
    applied.paper_white = draft.paper_white;
    applied.ten_bit_output = draft.ten_bit_output;
    applied.hud_output_resolution = draft.hud_output_resolution;
    applied.hud_internal_resolution = draft.hud_internal_resolution;
    applied.max_fps = draft.max_fps;
    applied.frame_generation = draft.frame_generation;
    applied.aa_mode = draft.aa_mode;
    applied.smaa_quality = draft.smaa_quality;
    applied.msaa_samples = draft.msaa_samples;
    applied.upscaler = draft.upscaler;
    applied.temporal_quality = draft.temporal_quality;
    applied.spatial_quality = draft.spatial_quality;
    applied.internal_height = draft.internal_height;
    applied.dynamic_resolution = draft.dynamic_resolution;
    applied.sharpness = draft.sharpness;
    applied.anisotropic_filtering = draft.anisotropic_filtering;
    applied.curved_surfaces = draft.curved_surfaces;
    applied.per_pixel_lighting = draft.per_pixel_lighting;
    applied.enhanced_lighting = draft.enhanced_lighting;
    applied.ambient_occlusion = draft.ambient_occlusion;
    applied.ambient_occlusion_ssao = draft.ambient_occlusion_ssao;
    applied.ray_tracing_enabled = draft.ray_tracing_enabled;
    applied.ray_tracing_quality = draft.ray_tracing_quality;
    applied.ray_tracing_custom = draft.ray_tracing_custom;
    for (unsigned p = 0; p < 6u; ++p) applied.ray_tracing_levels[p] = draft.ray_tracing_levels[p];
    applied.ray_tracing_denoiser = draft.ray_tracing_denoiser;
    applied.ray_tracing_landing_shadow = draft.ray_tracing_landing_shadow;
    applied.bloom = draft.bloom;
    applied.texture_packs = draft.texture_packs;
    applied.texture_pack_preload = draft.texture_pack_preload;
    applied.texture_dump = draft.texture_dump;
}

unsigned frame_rate_target(float max_fps) {
    if (render::unlimited_frame_rate(max_fps)) return kUnlimitedTarget;
    if (!(max_fps > 0.0f)) return 0u;
    return static_cast<unsigned>(std::min<long long>(std::llround(max_fps), static_cast<long long>(kUnlimitedTarget) - 1));
}

float frame_rate_of_target(unsigned target) {
    return target == kUnlimitedTarget ? render::kUnlimitedFrameRate : static_cast<float>(target);
}

Interpolation interpolation_of(const RenderConfig& render) {
    if (render.frame_generation == 2u) {
        return Interpolation::kFsrGeneration;
    }
    if (render.frame_generation != 0u) {
        return Interpolation::kFrameGeneration;
    }
    const unsigned rate = frame_rate_target(render.max_fps);
    return rate != 0u && rate <= kStepRate + 1u ? Interpolation::kOff : Interpolation::kNative;
}

Interpolation interpolation_acting(const RenderConfig& render, const FrameRateCaps& caps) {
    Interpolation mode = interpolation_of(render);
    if ((mode == Interpolation::kFrameGeneration && !caps.generated_offered) ||
        (mode == Interpolation::kFsrGeneration && !caps.fsr_generation_offered)) {
        RenderConfig plain = render;
        plain.frame_generation = 0u;
        mode = interpolation_of(plain);
    }
    if (mode == Interpolation::kNative && interpolation_targets(Interpolation::kNative, caps).empty()) {
        mode = Interpolation::kOff;  // the display is no faster than the game's step: nothing between
    }
    return mode;
}

// The targets a mode offers, lowest first (0: the display's refresh rate): the standard rates
// below the display's, then its own, then Unlimited for native interpolation without VSync. Frame generation without
// dynamic multi frame generation runs at multiples of the step rate (and at most the multiplier the GPU runs).
// With VSync on a display of fixed refresh a picture stays a whole number of refreshes, so only the rates it shows
// evenly are offered: its refresh over a whole number (144 Hz: 72; 240 Hz: 80 and 120). Another target would
// show at the next of those down (a 120 target on 144 Hz shows 72) or unevenly. VSync off or a display of variable
// refresh shows any rate.
std::vector<unsigned> interpolation_targets(Interpolation mode, const FrameRateCaps& caps) {
    std::vector<unsigned> targets;
    if (mode == Interpolation::kOff) {
        return targets;
    }
    // FSR 3 makes one frame between each two.
    if (mode == Interpolation::kFsrGeneration) {
        targets.push_back(2u * kStepRate);
        return targets;
    }
    const unsigned refresh = caps.refresh_hz;
    const bool generated = mode == Interpolation::kFrameGeneration;
    // NVIDIA's fixed frame generation makes whole multiples of the game's step rate.
    const bool sixties = generated && caps.generated_supported && !caps.generated_dynamic;
    const unsigned most = generated && caps.generated_supported
        ? kStepRate * (caps.generated_max + 1u) : kUnlimitedTarget;
    const bool even = refresh != 0u && !caps.unlimited && !caps.variable_refresh;
    std::vector<unsigned> rates;
    if (even) {
        for (unsigned whole = refresh / (kStepRate + 2u) + 1u; whole >= 2u; --whole) {
            if (refresh % whole == 0u && refresh / whole > kStepRate + 1u) {
                rates.push_back(refresh / whole);
            }
        }
    } else {
        rates = {75u, 90u, 100u, 120u, 144u, 165u, 180u, 200u, 240u, 280u, 300u, 360u, 480u, 500u, 540u, 600u, 720u, 1000u};
    }
    for (const unsigned rate : rates) {
        if (refresh != 0u && rate + 1u >= refresh) {
            break;
        }
        if ((rate == 180u && !sixties && !even) || (sixties && rate % kStepRate != 0u) || rate > most) {
            continue;
        }
        targets.push_back(rate);
    }
    // Its own rate: above the step rate, and with the multiples of it only where it is one (frame generation
    // takes the largest multiple at or below it).
    const bool own = refresh == 0u || (refresh > kStepRate + 1u && (!sixties || generated || refresh % kStepRate <= 1u ||
                                                          refresh % kStepRate >= kStepRate - 1u));
    if (own) {
        targets.push_back(0u);
    }
    if (caps.unlimited && mode == Interpolation::kNative) {
        targets.push_back(kUnlimitedTarget);
    }
    return targets;
}

std::vector<Interpolation> interpolation_modes(const FrameRateCaps& caps) {
    std::vector<Interpolation> modes{Interpolation::kOff};
    if (!interpolation_targets(Interpolation::kNative, caps).empty()) {
        modes.push_back(Interpolation::kNative);
    }
    if (caps.generated_offered && !interpolation_targets(Interpolation::kFrameGeneration, caps).empty()) {
        modes.push_back(Interpolation::kFrameGeneration);
    }
    // Its doubled step rate needs a display that shows it.
    if (caps.fsr_generation_offered && (caps.refresh_hz == 0u || caps.refresh_hz >= 2u * kStepRate - 1u)) {
        modes.push_back(Interpolation::kFsrGeneration);
    }
    return modes;
}

// Keeps the draft's target one its mode offers: the same, else the highest at or below it (the
// display's rate counting as its refresh), else the lowest offered; a mode with none turns off.
void normalize_interpolation(RenderConfig& render, const FrameRateCaps& caps) {
    const Interpolation mode = interpolation_of(render);
    const unsigned rate = frame_rate_target(render.max_fps);
    if (mode == Interpolation::kOff) {
        render.max_fps = static_cast<float>(rate != 0u && rate <= kHalfStepRate ? kHalfStepRate : kStepRate);
        return;
    }
    const auto targets = interpolation_targets(mode, caps);
    if (targets.empty()) {
        render.frame_generation = 0u;
        render.max_fps = static_cast<float>(kStepRate);
        return;
    }
    if (std::find(targets.begin(), targets.end(), rate) != targets.end()) {
        return;
    }
    // An unknown display rate (0) bounds nothing.
    constexpr unsigned kUnboundedHz = kUnlimitedTarget;
    const unsigned refresh = caps.refresh_hz;
    const unsigned wanted = rate == 0u ? (refresh != 0u ? refresh : kUnboundedHz) : rate;
    unsigned chosen = targets.front();
    for (const unsigned target : targets) {
        const unsigned value = target == 0u ? (refresh != 0u ? refresh : kUnboundedHz) : target;
        if (value <= wanted) {
            chosen = target;
        }
    }
    render.max_fps = frame_rate_of_target(chosen);
}

std::string percent_text(float value) {
    char text[32]{};
    std::snprintf(
        text,
        sizeof(text),
        "%u%%",
        static_cast<unsigned>(std::lround(value * 100.0f)));
    return text;
}

// A name as the menu shows it, shortened to `width` characters (the overlay's font draws it in capitals).
std::string mods_ui_text(std::string_view text, std::size_t width) {
    std::size_t characters = 0u;
    std::size_t cut = text.size();
    for (std::size_t i = 0; i < text.size(); ++i) {
        if ((static_cast<unsigned char>(text[i]) & 0xC0u) == 0x80u) continue;
        if (characters == width - 3u) cut = i;
        ++characters;
    }
    return characters <= width ? std::string(text) : std::string(text.substr(0, cut)) + "...";
}

std::string upper_ascii(std::string text) {
    for (char& ch : text) {
        if (ch >= 'a' && ch <= 'z') ch = static_cast<char>(ch - 'a' + 'A');
    }
    return text;
}

// One step of a row's choice, clamped to its ends.
unsigned settings_step(unsigned value, unsigned count, int delta) {
    return static_cast<unsigned>(std::clamp(static_cast<int>(value) + delta, 0, static_cast<int>(count) - 1));
}


}  // namespace galaxy::ui
