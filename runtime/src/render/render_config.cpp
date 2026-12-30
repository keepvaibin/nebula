// The rendering settings: config.ini loading and saving, and the data folders beside config.ini.
#include "galaxy/portable.h"
#include "galaxy/render/render_config.h"
#include "galaxy/render/post_process_settings.h"
#include "galaxy/atomic_file.h"
#include "galaxy/benchmark.h"
#include "galaxy/launch_args.h"
#include "galaxy/platform_paths.h"
#include "galaxy/luma_system_platform.h"
#include "galaxy/ui/graphics_rules.h"
#include "galaxy/ui/settings_journal.h"
#include "galaxy/ui/settings_schema.h"

#include <algorithm>
#include <array>
#include <bit>
#include <atomic>
#include <cstdint>
#include <cerrno>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cmath>
#include <filesystem>
#include <iomanip>
#include <limits>
#include <locale>
#include <mutex>
#include <shared_mutex>
#include <sstream>
#include <string>
#include <set>
#include <string_view>
#include <system_error>
#include <vector>

#if defined(_WIN32)
#pragma comment(lib, "Shell32.lib")
#endif

namespace galaxy::render {

namespace {

// Guarded by s_lock.
static RenderConfig s_config{};
static RenderFeatureCaps s_feature_caps{};
static std::shared_mutex s_lock;
// Raised, under s_lock, with every write of s_config: a reader's kept copy is current while the number is the same.
static std::atomic<std::uint64_t> s_config_generation{1u};
// Last-write time of config.ini when this process last read or wrote it.
static std::uint64_t s_config_write_time = 0u;
// The gpu config.ini named when this process last read or wrote it (next_start_gpu).
static std::array<char, 32> s_file_gpu{};
// s_file_gpu was chosen in the game's menu (set_next_start_choices): saves write it, not what the file holds.
static bool s_gpu_chosen_here = false;
// The renderer config.ini named when this process last read or wrote it, and whether the menu chose it (as the gpu's).
static unsigned s_file_renderer = 0u;
static bool s_renderer_chosen_here = false;
// No config.ini when the process started (render_config_first_start).
static std::atomic<bool> s_first_start{false};
// The output's lines config.ini named when this process last read it: used for its next write until the renderer has sized
// its output (note_output_lines).
static std::atomic<unsigned> s_file_output_lines{0u};
static std::atomic<unsigned> s_output_lines{0u};
// What UpscalerChoice::Auto is on this device (set_auto_upscaler).

static std::uint64_t file_write_time(const std::filesystem::path& path) noexcept {
#if defined(_WIN32)
    WIN32_FILE_ATTRIBUTE_DATA data{};
    if (path.empty() || !GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &data)) {
        return 0u;
    }
    return (static_cast<std::uint64_t>(data.ftLastWriteTime.dwHighDateTime) << 32u) |
        data.ftLastWriteTime.dwLowDateTime;
#else
    std::error_code error;
    const auto time = path.empty() ? std::filesystem::file_time_type{} : std::filesystem::last_write_time(path, error);
    return path.empty() || error ? 0u : static_cast<std::uint64_t>(time.time_since_epoch().count());
#endif
}

static std::string trim_text(std::string_view text) {
    std::size_t begin = 0;
    while (begin < text.size() && (text[begin] == ' ' || text[begin] == '\t')) ++begin;
    std::size_t end = text.size();
    while (end > begin && (text[end - 1] == ' ' || text[end - 1] == '\t' || text[end - 1] == '\r' || text[end - 1] == '\n')) --end;
    return std::string(text.substr(begin, end - begin));
}

// What each system's renderers take of RenderConfig::upscaler.
// ---- The codecs of config.ini's own kinds of values (settings_schema.h).

using namespace galaxy::settings;

static constexpr const char* kDisplayModeNames[] = {"windowed", "borderless"};
static constexpr const char* kAntiAliasingNames[] = {"off", "smaa", "auto"};
static constexpr const char* kSmaaQualityNames[] = {"low", "medium", "high", "ultra"};
static constexpr const char* kRtLandingShadowNames[] = {"off", "airborne", "classic"};

// Fullscreen (2) is not offered: a file that names it opens borderless.
static constexpr auto DisplayModes() noexcept { return Numbered(kDisplayModeNames, Alias{"fullscreen", 1u}, Alias{"2", 1u}); }
// FXAA (3) is gone: SMAA stands in for it.
static constexpr auto AntiAliasings() noexcept { return Numbered(kAntiAliasingNames, Alias{"fxaa", 1u}, Alias{"3", 1u}); }
// Written as the numbers 2.0.0 reads. It took 3 to 5 as well and ran nothing for them.
static constexpr auto FrameGenerations() noexcept {
    return Numbered(kFrameGenerationNames, Alias{"3", 0u}, Alias{"4", 0u}, Alias{"5", 0u});
}

// The upscalers by name. 2.0.0 read "bilinear" and "fsr" and the names' places in its own list, and takes any other text for
// bilinear: "off" and "auto" are that to it, and FSR 1 is written as it knows it.
static bool read_upscaler(std::string_view text, UpscalerChoice& out) {
    for (unsigned i = 0; i < kUpscalerChoices; ++i) {
        if (settings::detail::same_text(text, kUpscalerNames[i])) return out = static_cast<UpscalerChoice>(i), true;
    }
    if (settings::detail::same_text(text, "bilinear")) return out = UpscalerChoice::Off, true;
    if (settings::detail::same_text(text, "fsr1")) return out = UpscalerChoice::Fsr1, true;
    unsigned old = 0u;
    if (!settings::detail::read_whole(text, old) || old > 6u) return false;
    return out = upscaler_choice(old), true;
}
static std::string write_upscaler(const UpscalerChoice& value) {
    return kUpscalerNames[std::min<std::size_t>(static_cast<std::size_t>(value), kUpscalerChoices - 1u)];
}
static void clamp_upscaler(UpscalerChoice& value) {
    if (static_cast<unsigned>(value) >= kUpscalerChoices) value = UpscalerChoice::Off;
}
static constexpr auto Upscalers() noexcept {
    return Own<UpscalerChoice>("enum", "auto|off|dlss|fsr3|xess|metalfx|sgsr2|fsr", read_upscaler, write_upscaler,
                               clamp_upscaler, "auto", "off", "dlss", "fsr3", "xess", "metalfx", "sgsr2", "fsr");
}

// Win32 client geometry is int while DXGI's is UINT: sizes representable in both.
static constexpr unsigned kMostWindowSize = static_cast<unsigned>(std::numeric_limits<int>::max());
static bool read_window_size(std::string_view text, unsigned& out) {
    unsigned value = 0u;
    if (!settings::detail::read_whole(text, value) || value == 0u || value > kMostWindowSize) return false;
    return out = value, true;
}
static std::string write_window_size(const unsigned& value) { return std::to_string(value); }
static void clamp_window_size(unsigned& value) { value = std::clamp(value, 1u, kMostWindowSize); }
static constexpr auto WindowSize() noexcept {
    return Own<unsigned>("int", "1..2147483647", read_window_size, write_window_size, clamp_window_size, "1", "2", "1280",
                         "2147483646", "2147483647");
}

// The frame rate limit: "unlimited" (kUnlimitedFrameRate), 0 (the display's rate) or a rate of at least kMinFrameRate.
static bool read_frame_rate(std::string_view text, float& out) {
    if (text == "unlimited") return out = kUnlimitedFrameRate, true;
    float value = 0.0f;
    if (!settings::detail::read_number(text, value) || !(value == 0.0f || value >= kMinFrameRate)) return false;
    return out = value, true;
}
static std::string write_frame_rate(const float& value) {
    return unlimited_frame_rate(value) ? std::string("unlimited") : settings::detail::write_number(value);
}
static void clamp_frame_rate(float& value) {
    if (!(value == 0.0f || value >= kMinFrameRate)) value = RenderConfig{}.max_fps;  // NaN, negative, under kMinFrameRate
}
static constexpr auto FrameRates() noexcept {
    return Own<float>("float", "0;1..;unlimited", read_frame_rate, write_frame_rate, clamp_frame_rate, "0", "1", "30", "60",
                      "120", "unlimited");
}

static bool read_hdr_peak(std::string_view text, unsigned& out) {
    unsigned value = 0u;
    if (!settings::detail::read_whole(text, value)) return false;
    return out = normalized_hdr_peak(value), true;
}
static std::string write_whole(const unsigned& value) { return std::to_string(value); }
static void clamp_hdr_peak(unsigned& value) { value = normalized_hdr_peak(value); }
static constexpr auto HdrPeaks() noexcept {
    return Own<unsigned>("int", "0;100..10000", read_hdr_peak, write_whole, clamp_hdr_peak, "0", "100", "125", "1000",
                         "9750", "10000");
}

static bool read_internal_height(std::string_view text, unsigned& out) {
    unsigned value = 0u;
    if (!settings::detail::read_whole(text, value)) return false;
    return out = normalized_internal_height(value), true;
}
static void clamp_internal_height(unsigned& value) { value = normalized_internal_height(value); }
static constexpr auto InternalHeights() noexcept {
    return Own<unsigned>("set", "0|144|240|360|480|720|1080|1440|2160|4320", read_internal_height, write_whole,
                         clamp_internal_height, "0", "144", "240", "360", "480", "720", "1080", "1440", "2160", "4320");
}

// The aspect by name (kAspectNames), or a number: a place in the list as it was before 3:2.
static bool read_aspect(std::string_view text, unsigned& out) {
    static constexpr unsigned kBefore3To2[] = {0u, 1u, 3u, 4u, 5u, 6u};
    for (unsigned i = 0; i < kAspectModeCount; ++i) {
        if (settings::detail::same_text(text, kAspectNames[i])) return out = i, true;
    }
    unsigned value = 0u;
    if (!settings::detail::read_whole(text, value) || value >= std::size(kBefore3To2)) return false;
    return out = kBefore3To2[value], true;
}
static std::string write_aspect(const unsigned& value) { return kAspectNames[std::min(value, kAspectModeCount - 1u)]; }
static void clamp_aspect(unsigned& value) { value = std::min(value, kAspectModeCount - 1u); }
static constexpr auto Aspects() noexcept {
    return Own<unsigned>("enum", "auto|4:3|3:2|16:10|16:9|21:9|32:9|48:9", read_aspect, write_aspect, clamp_aspect, "auto",
                         "4:3", "3:2", "16:10", "16:9", "21:9", "32:9", "48:9");
}

// A renderer a start can choose; anything else (Metal, a misspelling) is the automatic choice.
static bool read_renderer(std::string_view text, unsigned& out) {
    const std::optional<RendererKind> kind = renderer_from_key(text);
    return out = kind && *kind != RendererKind::kMetal ? static_cast<unsigned>(*kind) : 0u, true;
}
static std::string write_renderer(const unsigned& value) { return renderer_key(static_cast<RendererKind>(value)); }
static void clamp_renderer(unsigned& value) {
    if (value == static_cast<unsigned>(RendererKind::kMetal)) value = 0u;
}
static constexpr auto Renderers() noexcept {
    return Own<unsigned>("enum", "auto|d3d12|d3d11|vulkan", read_renderer, write_renderer, clamp_renderer, "auto", "d3d12",
                         "d3d11", "vulkan");
}

// ---- The settings of config.ini, from the one list.

static constexpr Descriptor kConfigSettings[] = {
#define SETTING_CONFIG(id_, member_, key_, codec_, page_, row_, scope_, seen_, label_, offered_)                              \
    Descriptor{#id_, Store::Config, #member_, key_, Page::page_, #row_, Scope::scope_, seen_, label_, offered_,               \
               (codec_).kind(),                                                                                               \
               [](void* o, std::string_view text) { return (codec_).read(text, static_cast<ConfigFile*>(o)->member_); },       \
               [](const void* o) { return (codec_).write(static_cast<const ConfigFile*>(o)->member_); },                       \
               [](void* o) { (codec_).clamp(static_cast<ConfigFile*>(o)->member_); },                                          \
               [](const void* a, const void* b) {                                                                              \
                   return static_cast<const ConfigFile*>(a)->member_ == static_cast<const ConfigFile*>(b)->member_;            \
               },                                                                                                              \
               [](void* to, const void* from) {                                                                                \
                   static_cast<ConfigFile*>(to)->member_ = static_cast<const ConfigFile*>(from)->member_;                      \
               },                                                                                                              \
               [] { return (codec_).values(); }, [] { return (codec_).domain(); }},
#include "galaxy/ui/settings_keys.inc"
};

// Every member of the structs above is a setting or says why it is none.
static constexpr auto kDescribedMembers = std::to_array<std::string_view>({
#define SETTING_CONFIG(id_, member_, ...) #member_,
#define SETTING_EXEMPT(owner_, member_, why_) "render." #member_,
#include "galaxy/ui/settings_keys.inc"
});
static_assert(named_members(kDescribedMembers, "") == member_count<ConfigFile>(),
              "ConfigFile has a member with no SETTING and no SETTING_EXEMPT(reason)");
static_assert(named_members(kDescribedMembers, "render.") == member_count<RenderConfig>(),
              "RenderConfig has a member with no SETTING and no SETTING_EXEMPT(reason)");
static_assert(named_members(kDescribedMembers, "render.chosen.") == member_count<GraphicsChoices>(),
              "GraphicsChoices has a member with no SETTING and no SETTING_EXEMPT(reason)");
static_assert(named_members(kDescribedMembers, "start.") == member_count<StartChoices>(),
              "StartChoices has a member with no SETTING and no SETTING_EXEMPT(reason)");

// ---- The keys of 2.0.0.

static constexpr const char* kOldTemporalNames[] = {"native", "quality", "balanced", "performance", "ultra_performance",
                                                    "ultra_quality"};
static constexpr const char* kOldSpatialNames[] = {"manual", "quality", "balanced", "performance", "ultra_performance",
                                                   "ultra_quality"};
static constexpr const char* kOldLevelNames[] = {"off", "low", "medium", "high", "ultra"};
// 2.0.0's ray_tracing_quality: the four named presets (Custom is its ray_tracing_custom and the six levels).
static constexpr const char* kOldQualityNames[] = {"low", "medium", "high", "ultra"};
static constexpr const char* kOldDenoiserNames[] = {"auto", "dlss", "built-in"};
static constexpr const char* kOldReconstructionNames[] = {"auto", "on", "off"};
// The parts' keys, in the order of RenderConfig::ray_tracing_levels.
static constexpr const char* kOldLevelKeys[6] = {"ray_tracing_sun",         "ray_tracing_lights", "ray_tracing_gi",
                                                 "ray_tracing_reflections", "ray_tracing_clear",  "ray_tracing_volume"};

// What a file says with them; empty for a key it does not have.
struct OldKeys {
    std::optional<unsigned> vsync_interval;
    std::optional<bool> ray_tracing_enabled, enhanced_lighting, per_pixel_lighting;
    std::optional<unsigned> temporal_quality, spatial_quality;
    std::optional<unsigned> ray_tracing_quality, denoiser;
    std::optional<bool> custom;
    std::optional<unsigned> internal_height;
    std::optional<bool> far_scenery_governor;
    unsigned levels[6] = {3u, 3u, 3u, 3u, 3u, 3u};  // 2.0.0's own for a part it had no line for: High

    // Whether `key` is one of them (its value taken where it is one).
    bool take(std::string_view key, std::string_view text) {
        const auto flag = [text](std::optional<bool>& into) {
            bool value = false;
            if (Bool().read(text, value)) into = value;
            return true;
        };
        const auto place = [text](std::optional<unsigned>& into, const auto& codec) {
            unsigned value = 0u;
            if (codec.read(text, value)) into = value;
            return true;
        };
        if (key == "vsync_interval") return place(vsync_interval, Whole(0u, 2u, 1u));
        if (key == "far_scenery_governor") return flag(far_scenery_governor);
        if (key == "ray_tracing_enabled") return flag(ray_tracing_enabled);
        if (key == "enhanced_lighting") return flag(enhanced_lighting);
        if (key == "per_pixel_lighting") return flag(per_pixel_lighting);
        if (key == "temporal_quality") return place(temporal_quality, Named(kOldTemporalNames));
        if (key == "spatial_quality") return place(spatial_quality, Named(kOldSpatialNames));
        if (key == "internal_height") return place(internal_height, InternalHeights());
        if (key == "ray_tracing_quality") return place(ray_tracing_quality, Named(kOldQualityNames));
        if (key == "ray_tracing_denoiser") {
            // The denoiser Nebula no longer has (the one line that may name it) loads as auto.
            return place(denoiser, Named(kOldDenoiserNames, Alias{"nrd", 0u}, Alias{"3", 0u}, Alias{"dlss-rr", 1u},
                                         Alias{"on", 1u}, Alias{"builtin", 2u}, Alias{"off", 2u}));
        }
        if (key == "ray_tracing_reconstruction") {
            unsigned number = 0u;
            if (settings::detail::read_whole(text, number)) return denoiser = std::min(number, 2u), true;
            return place(denoiser, Named(kOldReconstructionNames));
        }
        if (key == "ray_tracing_custom") {
            bool value = false;
            if (Bool().read(text, value)) custom = value;
            return true;
        }
        for (unsigned part = 0; part < 6u; ++part) {
            if (key != kOldLevelKeys[part]) continue;
            (void)Named(kOldLevelNames).read(text, levels[part]);
            return true;
        }
        return key == "hud_output_resolution" || key == "hud_internal_resolution";
    }
};

static Look look_of(bool traced, bool enhanced, bool per_pixel) noexcept {
    return traced ? Look::RayTraced : enhanced || per_pixel ? Look::Enhanced : Look::Original;
}

// Puts what a file said together: `seen` the settings it had a key for, `old` its keys of 2.0.0. A file without a new key
// takes the old ones. With both, the old keys say what the new ones made of them unless an older Nebula wrote the file
// since: then they are the newer choice.
static void settle_old_keys(ConfigFile& file, const std::set<std::string_view>& seen, const OldKeys& old, bool preset_unknown) {
    GraphicsChoices& chosen = file.render.chosen;
    RenderConfig now = file.render;
    derive_engine_fields(now, 0u);
    const auto newer = [&seen](const char* id, bool different) { return !seen.contains(id) || different; };

    if (old.ray_tracing_enabled || old.enhanced_lighting || old.per_pixel_lighting) {
        const Look said = look_of(old.ray_tracing_enabled.value_or(now.ray_tracing_enabled),
                                  old.enhanced_lighting.value_or(now.enhanced_lighting),
                                  old.per_pixel_lighting.value_or(now.per_pixel_lighting));
        if (newer("Look", said != chosen.look)) chosen.look = said;
    }
    // The preset: 2.0.0's own levels (ray_tracing_custom) are Custom, each level as it saved it; its preset a named one.
    // Nebula writes these keys too (config_text), from the same choice, so they are newer only where they say another.
    bool levels_differ = false;
    for (unsigned p = 0; p < kRtParts; ++p) levels_differ = levels_differ || std::min(old.levels[p], 4u) != now.ray_tracing_levels[p];
    if (preset_unknown) {
        // A preset this Nebula does not have (a later one's, or none): High, whatever the old keys say.
    } else if (old.custom.value_or(false) && newer("RtPreset", !now.ray_tracing_custom || levels_differ)) {
        chosen.rt_preset = RtPreset::Custom;
        for (unsigned p = 0; p < kRtParts; ++p) chosen.rt_custom_levels[p] = static_cast<std::uint8_t>(std::min(old.levels[p], 4u));
    } else if (old.custom && !*old.custom && now.ray_tracing_custom && seen.contains("RtPreset")) {
        // Custom left in 2.0.0 for its preset; the levels stay Custom's for later.
        chosen.rt_preset = static_cast<RtPreset>(old.ray_tracing_quality.value_or(now.ray_tracing_quality));
    } else if (!old.custom.value_or(false) && old.ray_tracing_quality &&
               newer("RtPreset", *old.ray_tracing_quality != now.ray_tracing_quality)) {
        chosen.rt_preset = static_cast<RtPreset>(*old.ray_tracing_quality);
    }
    // 2.0.1's switch of the far scenery governor; a file with draw_distance says what it means by that.
    if (old.far_scenery_governor && !seen.contains("DrawDistance")) {
        file.render.draw_distance = *old.far_scenery_governor ? DrawDistance::Auto : DrawDistance::Unrestricted;
    }
    if (old.denoiser && newer("RtDenoiser", *old.denoiser != now.ray_tracing_denoiser)) {
        chosen.rt_denoiser = static_cast<RtDenoiser>(*old.denoiser);
    }
    if (old.vsync_interval && newer("PresentMode", *old.vsync_interval != now.vsync_interval)) {
        chosen.present_mode = *old.vsync_interval == 0u   ? PresentMode::Immediate
                              : *old.vsync_interval == 2u ? PresentMode::Half
                                                          : PresentMode::Vsync;
    }

    // The render scale: with an upscaler its mode's, without one the height. The internal resolution has a key of its own,
    // internal_resolution, and a file with it says both as they are: what 2.0.0 would draw at (internal_height beside it) is
    // not read, so the two never multiply. 2.0.0 writes only the keys it knows: a file it wrote since has no such key, and is
    // read as one of its own.
    const bool marked = seen.contains("InternalResolution");
    const bool off = chosen.upscaler == UpscalerChoice::Off;
    const bool spatial = chosen.upscaler == UpscalerChoice::Fsr1;
    if (!off) {
        const std::optional<unsigned>& mode = spatial ? old.spatial_quality : old.temporal_quality;
        const unsigned derived = spatial ? now.spatial_quality : now.temporal_quality;
        if (mode && newer("RenderScale", *mode != derived)) chosen.render_scale = detail::kOldModeScales[*mode];
        if (!marked) file.render.internal_height = 0u;  // 2.0.0 kept the height of "off" beside an upscaler and never read it
    } else if (marked) {
        // both as they stand
    } else if (old.internal_height) {
        const unsigned height = *old.internal_height;
        if (seen.contains("RenderScale") && height == old_internal_height(chosen.render_scale, file.output_lines)) {
            file.render.internal_height = 0u;  // this file's own word for the scale
        } else {
            file.render.internal_height = height;  // an exact height, or the output's size
            chosen.render_scale = 100u;
        }
    } else if (seen.contains("RenderScale")) {
        file.render.internal_height = 0u;
    }
}

// Every value into its range.
static void clamp_config(ConfigFile& file) {
    for (const Descriptor& setting : kConfigSettings) setting.clamp(&file);
}

static void clamp_render_config(RenderConfig& cfg) {
    ConfigFile file{cfg, {}, 0u};
    clamp_config(file);
    cfg = file.render;
    // The derived fields, for the code that sets them itself (set_render_config with no token).
    cfg.vsync_interval = std::min(cfg.vsync_interval, 2u);
    cfg.upscaler = detail::runnable_upscaler(cfg.upscaler);
    cfg.frame_generation = std::min(cfg.frame_generation, 2u);
    cfg.temporal_quality = std::min(cfg.temporal_quality, 5u);
    cfg.spatial_quality = std::min(cfg.spatial_quality, 5u);
    cfg.ray_tracing_quality = std::min(cfg.ray_tracing_quality, 3u);
    cfg.ray_tracing_denoiser = std::min(cfg.ray_tracing_denoiser, 2u);
    for (unsigned& level : cfg.ray_tracing_levels) level = std::min(level, 4u);
    cfg.gpu.back() = '\0';
}

static void sanitize_feature_status(RenderFeatureStatus& status) {
    status.reason.back() = '\0';
    if (!status.implemented ||
        !status.runtime_supported ||
        !status.renderer_ready) {
        status.settings_exposed = false;
    }
}

static void clamp_feature_caps(RenderFeatureCaps& caps) {
    caps.adapter_description.back() = '\0';
    if (!caps.streamline_bridge_built) {
        caps.streamline.implemented = false;
        caps.streamline.runtime_supported = false;
        caps.streamline.renderer_ready = false;
    }

    sanitize_feature_status(caps.msaa);
    sanitize_feature_status(caps.hdr_output);
    sanitize_feature_status(caps.ten_bit_output);
    sanitize_feature_status(caps.present_fast);
    sanitize_feature_status(caps.taa);
    sanitize_feature_status(caps.streamline);
    sanitize_feature_status(caps.reflex);
    sanitize_feature_status(caps.low_latency);
    sanitize_feature_status(caps.dlss_super_resolution);
    sanitize_feature_status(caps.dlss_frame_generation);

    if (!caps.streamline.implemented ||
        !caps.streamline.runtime_supported ||
        !caps.streamline.renderer_ready) {
        caps.reflex.settings_exposed = false;
        caps.dlss_super_resolution.settings_exposed = false;
        caps.dlss_frame_generation.settings_exposed = false;
    }
    if (!caps.reflex.implemented ||
        !caps.reflex.runtime_supported ||
        !caps.reflex.renderer_ready) {
        caps.dlss_frame_generation.settings_exposed = false;
    }
}

static std::filesystem::path config_path() {
    const std::filesystem::path& named = galaxy::launch_args().settings;
    const std::filesystem::path folder = named.empty() ? galaxy::nebula_data_directory() : named;
    if (folder.empty()) {
        return folder;
    }
    return folder / "config.ini";
}

}  // namespace

std::span<const settings::Descriptor> config_descriptors() { return kConfigSettings; }

unsigned old_internal_height(unsigned render_scale, unsigned lines) noexcept {
    if (render_scale == 100u || lines == 0u) return 0u;
    const double wanted = static_cast<double>(lines) * render_scale_fraction(render_scale);
    unsigned best = 0u;
    for (const unsigned height : kInternalHeights) {
        if (height == 0u || height > kOldMostInternalHeight) continue;
        if (best == 0u || std::abs(height - wanted) < std::abs(best - wanted)) best = height;
    }
    return best;
}

unsigned old_internal_height(const RenderConfig& cfg, unsigned lines) noexcept {
    if (cfg.chosen.upscaler != UpscalerChoice::Off) return 0u;
    if (cfg.internal_height == 0u) return old_internal_height(cfg.chosen.render_scale, lines);
    return cfg.chosen.render_scale == 100u ? std::min(cfg.internal_height, kOldMostInternalHeight)
                                           : old_internal_height(cfg.chosen.render_scale, cfg.internal_height);
}

ConfigFile read_config_text(std::string_view text, const ConfigFile& before) {
    ConfigFile file = before;
    file.start = {};  // without the keys: the automatic choice
    file.output_lines = 0u;
    OldKeys old;
    std::set<std::string_view> seen;
    bool preset_unknown = false;
    while (!text.empty()) {
        const std::size_t end = text.find('\n');
        const std::string_view line = text.substr(0u, end);
        text.remove_prefix(end == std::string_view::npos ? text.size() : end + 1u);
        // A longer line is no setting; its tail is not another one either.
        constexpr std::size_t kLongestLine = 8192u;
        const std::size_t equals = line.find('=');
        if (line.size() > kLongestLine || equals == std::string_view::npos) continue;
        const std::string key = trim_text(line.substr(0u, equals));
        const std::string value = trim_text(line.substr(equals + 1u));
        if (key.empty() || key[0] == '#' || key[0] == ';' || old.take(key, value)) continue;
        for (const Descriptor& setting : kConfigSettings) {
            if (key != setting.key) continue;
            const bool read = setting.read(&file, value);
            if (read) seen.insert(setting.id);
            // A preset this Nebula does not have (a later version's, or no preset at all) is High, never the heaviest; the
            // last line of the key decides.
            if (std::string_view(setting.id) == "RtPreset") preset_unknown = !read;
            break;
        }
    }
    if (preset_unknown) file.render.chosen.rt_preset = static_cast<RtPreset>(kRtPresetUnknownAs);
    settle_old_keys(file, seen, old, preset_unknown);
    clamp_config(file);
    // Choices that cannot stand together, whatever the device (2.0.0 kept SGSR 2 beside ray tracing, and AMD's frames beside
    // DLSS, and ran neither).
    GraphicsChoices& chosen = file.render.chosen;
    if (ui::contradictions(chosen, 0u).upscaler_auto) chosen.upscaler = UpscalerChoice::Auto;
    const ui::Normalized apart = ui::contradictions(chosen, engine_upscaler(chosen.upscaler, 0u));
    if (apart.frames_off) chosen.frame_generation = FrameGeneration::Off;
    if (apart.scale_to_100) chosen.render_scale = 100u;
    return file;
}

std::string config_text(const ConfigFile& file) {
    ConfigFile out = file;
    clamp_config(out);
    std::string text;
    for (const Descriptor& setting : kConfigSettings) {
        text += setting.key;
        text += '=';
        text += setting.write(&out);
        text += '\n';
    }
    // The keys of 2.0.0 that are other settings now (settings_keys.inc SETTING_OLD), for one release.
    RenderConfig old = out.render;
    derive_engine_fields(old, 0u);
    const auto line = [&text](const char* key, const std::string& value) { text.append(key).append("=").append(value).append("\n"); };
    line("vsync_interval", std::to_string(old.vsync_interval));
    line("far_scenery_governor", old.draw_distance == DrawDistance::Unrestricted ? "0" : "1");
    line("ray_tracing_enabled", old.ray_tracing_enabled ? "1" : "0");
    line("enhanced_lighting", old.enhanced_lighting ? "1" : "0");
    line("per_pixel_lighting", old.per_pixel_lighting ? "1" : "0");
    line("temporal_quality", std::to_string(old.temporal_quality));
    line("spatial_quality", std::to_string(old.spatial_quality));
    line("internal_height", std::to_string(old_internal_height(out.render, out.output_lines)));
    line("ray_tracing_quality", kOldQualityNames[std::min(old.ray_tracing_quality, 3u)]);
    // Custom's levels as 2.0.0 reads them, so that going back keeps them; with a named preset its levels, unused there.
    line("ray_tracing_custom", old.ray_tracing_custom ? "1" : "0");
    for (unsigned p = 0; p < kRtParts; ++p) line(kOldLevelKeys[p], kOldLevelNames[std::min(old.ray_tracing_levels[p], 4u)]);
    line("ray_tracing_denoiser", kOldDenoiserNames[old.ray_tracing_denoiser]);
    return text;
}

void choices_from_engine(RenderConfig& cfg, unsigned auto_upscaler) noexcept {
    GraphicsChoices& chosen = cfg.chosen;
    RenderConfig derived = cfg;
    derive_engine_fields(derived, auto_upscaler);
    if (cfg.enhanced_lighting != derived.enhanced_lighting || cfg.per_pixel_lighting != derived.per_pixel_lighting ||
        cfg.ray_tracing_enabled != derived.ray_tracing_enabled) {
        chosen.look = look_of(cfg.ray_tracing_enabled, cfg.enhanced_lighting, cfg.per_pixel_lighting);
    }
    // Custom levels set in the fields are Custom, each level kept; a named preset set there keeps Custom's levels for later.
    const bool levels_differ = !std::equal(std::begin(cfg.ray_tracing_levels), std::end(cfg.ray_tracing_levels),
                                           std::begin(derived.ray_tracing_levels));
    if (cfg.ray_tracing_custom && (!derived.ray_tracing_custom || levels_differ)) {
        chosen.rt_preset = RtPreset::Custom;
        for (unsigned p = 0; p < kRtParts; ++p) {
            chosen.rt_custom_levels[p] = static_cast<std::uint8_t>(std::min(cfg.ray_tracing_levels[p], 4u));
        }
    } else if (!cfg.ray_tracing_custom && (derived.ray_tracing_custom || cfg.ray_tracing_quality != derived.ray_tracing_quality)) {
        chosen.rt_preset = static_cast<RtPreset>(std::min(cfg.ray_tracing_quality, kRtNamedPresets - 1u));
    }
    if (cfg.ray_tracing_denoiser != derived.ray_tracing_denoiser) {
        chosen.rt_denoiser = static_cast<RtDenoiser>(std::min(cfg.ray_tracing_denoiser, 2u));
    }
    if (cfg.vsync_interval != derived.vsync_interval) {
        chosen.present_mode = cfg.vsync_interval == 0u   ? PresentMode::Immediate
                              : cfg.vsync_interval == 2u ? PresentMode::Half
                                                         : PresentMode::Vsync;
    }
    if (cfg.frame_generation != derived.frame_generation) {
        chosen.frame_generation = cfg.frame_generation <= 2u ? static_cast<FrameGeneration>(cfg.frame_generation)
                                                              : FrameGeneration::Off;
    }
    if (cfg.upscaler != derived.upscaler) {
        chosen.upscaler = upscaler_choice(cfg.upscaler);
        chosen.render_scale = 100u;
        if (cfg.upscaler == 1u) {
            chosen.render_scale = detail::kOldModeScales[std::min(cfg.spatial_quality, 5u)];
        } else if (cfg.upscaler != 0u) {
            chosen.render_scale = detail::kOldModeScales[std::min(cfg.temporal_quality, 5u)];
        }
    } else if (cfg.upscaler == 1u && cfg.spatial_quality != derived.spatial_quality) {
        chosen.render_scale = detail::kOldModeScales[std::min(cfg.spatial_quality, 5u)];
    } else if (cfg.upscaler >= 2u && cfg.temporal_quality != derived.temporal_quality) {
        chosen.render_scale = detail::kOldModeScales[std::min(cfg.temporal_quality, 5u)];
    }
}

void set_auto_upscaler(unsigned engine) {
    detail::auto_upscaler_running.store(engine, std::memory_order_relaxed);
    s_lock.lock();
    if (s_config.chosen.upscaler == UpscalerChoice::Auto) {
        RenderConfig next = s_config;
        derive_engine_fields(next, engine);
        if (!(next == s_config)) {
            s_config = next;
            s_config_generation.fetch_add(1u, std::memory_order_release);
        }
    }
    s_lock.unlock();
}

void note_output_lines(unsigned lines) noexcept { s_output_lines.store(lines, std::memory_order_relaxed); }

unsigned output_lines() noexcept { return s_output_lines.load(std::memory_order_relaxed); }

namespace {
std::atomic<unsigned> s_max_dimension{kUsualMaxDimension};
}  // namespace

void note_max_dimension(unsigned texels) noexcept { s_max_dimension.store(texels, std::memory_order_relaxed); }

unsigned max_dimension() noexcept { return s_max_dimension.load(std::memory_order_relaxed); }

namespace {
std::atomic<bool> s_present_waits_for_refresh{false};
}  // namespace

void set_present_waits_for_refresh(bool waits) noexcept {
    s_present_waits_for_refresh.store(waits, std::memory_order_relaxed);
}

bool present_waits_for_refresh() noexcept { return s_present_waits_for_refresh.load(std::memory_order_relaxed); }

RenderConfig get_render_config_chosen() {
    // Each thread keeps the copy it took last and takes the lock only when a write has moved the generation.
    thread_local std::uint64_t seen = 0u;
    thread_local RenderConfig copy{};
    if (s_config_generation.load(std::memory_order_acquire) != seen) {
        s_lock.lock_shared();
        copy = s_config;
        seen = s_config_generation.load(std::memory_order_relaxed);
        s_lock.unlock_shared();
    }
    return copy;
}

RenderConfig get_render_config() {
    RenderConfig copy = get_render_config_chosen();
    if (copy.vsync_interval == 0u && present_waits_for_refresh()) {
        copy.vsync_interval = 1u;
    }
    return copy;
}

namespace {
std::atomic<bool> s_frame_generation_running{false};
std::atomic<bool> s_frame_generation_reported{false};  // on the frame the game is making
std::atomic<bool> s_frame_generation_allowed{false};   // on the frame whose picture is shown
}  // namespace

void set_frame_generation_running(bool running) noexcept {
    s_frame_generation_running.store(running, std::memory_order_relaxed);
}

bool frame_generation_running() noexcept { return s_frame_generation_running.load(std::memory_order_relaxed); }

void note_frame_generation_allowed(bool allowed) noexcept {
    s_frame_generation_reported.store(allowed, std::memory_order_relaxed);
}

bool take_frame_generation_report() noexcept { return s_frame_generation_reported.exchange(false, std::memory_order_relaxed); }

void set_frame_generation_allowed(bool allowed) noexcept {
    s_frame_generation_allowed.store(allowed, std::memory_order_relaxed);
}

bool frame_generation_allowed() noexcept { return s_frame_generation_allowed.load(std::memory_order_relaxed); }

RenderTimingConfig resolve_frame_timing_config_from_environment() {
    return RenderTimingConfig{};
}

const RenderTimingConfig& get_frame_timing_config() {
    static const RenderTimingConfig config =
        resolve_frame_timing_config_from_environment();
    return config;
}

RenderFeatureStatus make_render_feature_status(
    bool implemented,
    bool runtime_supported,
    bool renderer_ready,
    bool settings_exposed,
    const char* reason) {
    RenderFeatureStatus status{};
    status.implemented = implemented;
    status.runtime_supported = runtime_supported;
    status.renderer_ready = renderer_ready;
    status.settings_exposed = settings_exposed;
    if (reason != nullptr) {
        std::snprintf(
            status.reason.data(),
            status.reason.size(),
            "%s",
            reason);
    }
    return status;
}

namespace {
std::atomic<bool> s_curved_surfaces_offered{false};
std::atomic<bool> s_dynamic_resolution_offered{false};
std::atomic<bool> s_ray_tracing_offered{false};
}  // namespace

void set_ray_tracing_offered(bool offered) noexcept {
    s_ray_tracing_offered.store(offered, std::memory_order_relaxed);
}

bool ray_tracing_offered() noexcept {
    return s_ray_tracing_offered.load(std::memory_order_relaxed);
}

void set_dynamic_resolution_offered(bool offered) noexcept {
    s_dynamic_resolution_offered.store(offered, std::memory_order_relaxed);
}

bool dynamic_resolution_offered() noexcept {
    return s_dynamic_resolution_offered.load(std::memory_order_relaxed);
}

void set_curved_surfaces_offered(bool offered) noexcept {
    s_curved_surfaces_offered.store(offered, std::memory_order_relaxed);
}

bool curved_surfaces_offered() noexcept {
    return s_curved_surfaces_offered.load(std::memory_order_relaxed);
}

namespace {
void publish_render_config(const RenderConfig& cfg) {
    s_lock.lock();
    s_config = cfg;
    s_config_generation.fetch_add(1u, std::memory_order_release);
    s_lock.unlock();
}

// config.ini whole; nothing when it is not there or cannot be read now (galaxy/atomic_file.h).
std::optional<std::string> read_config_file(const std::filesystem::path& path) {
    std::string text;
    if (io::read_file(path, text) != io::ReadResult::Found) return std::nullopt;
    return text;
}

unsigned lines_to_write() noexcept {
    const unsigned lines = s_output_lines.load(std::memory_order_relaxed);
    return lines != 0u ? lines : s_file_output_lines.load(std::memory_order_relaxed);
}
}  // namespace

void set_render_config(const RenderConfig& cfg, const ui::CommitToken&) {
    RenderConfig next = cfg;
    clamp_render_config(next);
    derive_engine_fields(next, auto_upscaler());
    publish_render_config(next);
}

void set_render_config(const RenderConfig& cfg, ui::EngineCaller) {
    RenderConfig next = cfg;
    clamp_render_config(next);
    choices_from_engine(next, auto_upscaler());
    publish_render_config(next);
}

RenderFeatureCaps get_render_feature_caps() {
    s_lock.lock_shared();
    const RenderFeatureCaps copy = s_feature_caps;
    s_lock.unlock_shared();
    return copy;
}

void set_render_feature_caps(const RenderFeatureCaps& caps) {
    RenderFeatureCaps sanitized = caps;
    clamp_feature_caps(sanitized);
    s_lock.lock();
    s_feature_caps = sanitized;
    s_lock.unlock();
}

void load_render_config_from_file() {
    const std::filesystem::path path = config_path();
    static_cast<void>(settings::finish_commit(path.parent_path()));
    const std::uint64_t write_time = file_write_time(path);
    std::error_code missing;
    s_first_start.store(!path.empty() && !std::filesystem::exists(path, missing) && !missing, std::memory_order_relaxed);
    ConfigFile file{get_render_config_chosen(), {}, 0u};
    std::string text;
    std::error_code why;
    const io::ReadResult read = io::read_file(path, text, &why);
    file = read_config_text(text, file);
    // A file that cannot be read now (another program holds it, the drive answers with an error): the game runs on these
    // first values and nothing is written over it until it has been read (read_held_render_config).
    if (read == io::ReadResult::Held) {
        std::fprintf(stderr, "[settings] config.ini cannot be read now (%s): nothing is written over it until it can be\n",
                     why.message().c_str());
        io::hold_writes(path);
    } else {
        io::allow_writes(path);
    }
    s_file_output_lines.store(file.output_lines, std::memory_order_relaxed);
    // This start runs on what the file names.
    file.render.gpu = file.start.gpu;
    file.render.renderer = file.start.renderer;
    set_render_config(file.render, ui::StartupLoader::token());

    s_lock.lock();
    s_config_write_time = write_time;
    s_file_gpu = file.start.gpu;
    s_file_renderer = file.start.renderer;
    s_lock.unlock();
}

bool render_config_first_start() noexcept {
    return s_first_start.load(std::memory_order_relaxed);
}

unsigned first_start_internal_height(bool shared_memory, unsigned output_lines) noexcept {
    const unsigned height = shared_memory ? 480u : 1080u;
    return output_lines > height ? height : 0u;
}

void apply_performance_preset(RenderConfig& cfg) noexcept {
    cfg.chosen.look = Look::Original;
    cfg.chosen.upscaler = UpscalerChoice::Off;
    cfg.chosen.render_scale = 100u;
    cfg.chosen.dlaa = false;
    cfg.chosen.frame_generation = FrameGeneration::Off;
    cfg.internal_height = 480u;
    // The game's own 60 a second: a display of 90 Hz or more asks a weak device for pictures between the steps, at half the
    // time each. Dynamic resolution holds that rate where the device falls behind.
    cfg.dynamic_resolution = true;
    cfg.aa_mode = 0u;
    cfg.msaa_samples = 1u;
    cfg.sharpness = 0u;
    cfg.ambient_occlusion = false;
    cfg.bloom = 0u;
    cfg.anisotropic_filtering = 1u;
    cfg.hdr = false;
    cfg.max_fps = static_cast<float>(kGameStepsPerSecond);
    cfg.draw_distance = DrawDistance::Original;
    cfg.curved_surfaces = false;
    cfg.hud_resolution = HudResolution::Internal;
    derive_engine_fields(cfg, auto_upscaler());
}

void apply_normal_preset(RenderConfig& cfg, const DeviceDefaults& device) noexcept {
    const RenderConfig usual{};
    cfg.chosen.look = usual.chosen.look;
    cfg.chosen.upscaler = usual.chosen.upscaler;
    cfg.chosen.render_scale = usual.chosen.render_scale;
    cfg.chosen.dlaa = usual.chosen.dlaa;
    cfg.chosen.frame_generation = usual.chosen.frame_generation;
    cfg.internal_height = first_start_internal_height(device.shared_memory, device.output_lines);
    cfg.dynamic_resolution = usual.dynamic_resolution;
    cfg.aa_mode = usual.aa_mode;
    cfg.msaa_samples = usual.msaa_samples;
    cfg.sharpness = usual.sharpness;
    cfg.ambient_occlusion = usual.ambient_occlusion;
    cfg.bloom = usual.bloom;
    cfg.anisotropic_filtering = usual.anisotropic_filtering;
    cfg.hdr = usual.hdr;
    cfg.max_fps = even_first_frame_rate(usual.max_fps, device.display_hz, device.display_kind);
    cfg.draw_distance = usual.draw_distance;
    cfg.hud_resolution = usual.hud_resolution;
    cfg.curved_surfaces = usual.curved_surfaces;
    derive_engine_fields(cfg, auto_upscaler());
}

void apply_benchmark_presenting(RenderConfig& cfg) noexcept {
    cfg.chosen.present_mode = PresentMode::Immediate;
    cfg.chosen.frame_generation = FrameGeneration::Off;
    cfg.vsync_interval = 0u;
    cfg.frame_generation = 0u;
    cfg.max_fps = kUnlimitedFrameRate;
}

namespace {
// config.ini's text taken over the live settings. The device was created on the session's GPU by its renderer, so the
// file's are for the next start. `outside`: a change made outside the game, the newer choice of those two too.
void take_config_text(const std::string& text, std::uint64_t write_time, bool outside, const ui::CommitToken& token) {
    const ConfigFile file = read_config_text(text, {get_render_config_chosen(), {}, 0u});
    s_file_output_lines.store(file.output_lines, std::memory_order_relaxed);
    set_render_config(file.render, token);

    s_lock.lock();
    s_config_write_time = write_time;
    if (outside || !s_gpu_chosen_here) {
        s_file_gpu = file.start.gpu;
        s_gpu_chosen_here = false;
    }
    if (outside || !s_renderer_chosen_here) {
        s_file_renderer = file.start.renderer;
        s_renderer_chosen_here = false;
    }
    s_lock.unlock();
}
}  // namespace

bool reload_render_config_if_changed() {
    const std::filesystem::path path = config_path();
    const std::uint64_t write_time = file_write_time(path);
    s_lock.lock_shared();
    const std::uint64_t known = s_config_write_time;
    s_lock.unlock_shared();
    if (write_time == 0u || write_time == known) {
        return false;
    }
    const std::optional<std::string> text = read_config_file(path);
    if (!text) {
        return false;  // Being replaced or held; the next check reads it.
    }
    take_config_text(*text, write_time, true, ui::StartupLoader::token());
    io::allow_writes(path);
    return true;
}

bool read_held_render_config() {
    const std::filesystem::path path = config_path();
    if (!io::writes_held(path)) return true;
    std::string text;
    const io::ReadResult read = io::read_file(path, text);
    if (read == io::ReadResult::Held) return false;
    if (read == io::ReadResult::Found) {
        take_config_text(text, file_write_time(path), false, ui::StartupLoader::token());
        std::fprintf(stderr, "[settings] config.ini can be read now: its settings are taken\n");
    }
    io::allow_writes(path);
    return true;
}

namespace {
std::optional<RenderConfig> settings_before_confirm();
}  // namespace

bool save_render_config_to_file() {
    if (galaxy::bench::running()) {
        return false;  // a benchmark's settings are its own, never the player's file
    }
    const std::filesystem::path path = config_path();
    if (path.empty() || !settings::finish_commit(path.parent_path()) || !read_held_render_config()) {
        return false;
    }
    const std::lock_guard<std::mutex> writing(settings::files_mutex());
    s_lock.lock_shared();
    ConfigFile file{s_config, {s_file_gpu, s_file_renderer}, lines_to_write()};
    const bool gpu_chosen_here = s_gpu_chosen_here;
    const bool renderer_chosen_here = s_renderer_chosen_here;
    s_lock.unlock_shared();
    // The GPU and the renderer the menu chose; else those the file names now (an edit made outside the game since it
    // last read it).
    if (!gpu_chosen_here || !renderer_chosen_here) {
        if (const std::optional<std::string> text = read_config_file(path)) {
            const StartChoices named = read_config_text(*text, {}).start;
            if (!gpu_chosen_here) file.start.gpu = named.gpu;
            if (!renderer_chosen_here) file.start.renderer = named.renderer;
        }
    }
    if (const std::optional<RenderConfig> before = settings_before_confirm()) {
        const ConfigFile kept{*before, {}, 0u};
        for (const settings::Descriptor& setting : config_descriptors()) {
            if (setting.scope == settings::Scope::Confirm) setting.copy(&file, &kept);
        }
    }
    if (!io::write_file_atomically(path, config_text(file))) {
        return false;
    }
    // This process's own write is not a change to take back in.
    const std::uint64_t write_time = file_write_time(path);
    s_lock.lock();
    s_config_write_time = write_time;
    s_file_gpu = file.start.gpu;
    s_file_renderer = file.start.renderer;
    s_lock.unlock();
    return true;
}

namespace {
std::mutex s_unconfirmed_lock;
std::optional<RenderConfig> s_before_confirm;
std::optional<RenderConfig> settings_before_confirm() {
    const std::lock_guard<std::mutex> lock(s_unconfirmed_lock);
    return s_before_confirm;
}
}  // namespace

void hold_unconfirmed_settings(const std::optional<RenderConfig>& before) {
    const std::lock_guard<std::mutex> lock(s_unconfirmed_lock);
    s_before_confirm = before;
}

std::filesystem::path render_config_file() noexcept {
    try {
        return config_path();
    } catch (...) {
        return {};
    }
}

bool render_config_changed_outside() noexcept {
    const std::uint64_t write_time = file_write_time(render_config_file());
    s_lock.lock_shared();
    const std::uint64_t known = s_config_write_time;
    s_lock.unlock_shared();
    return write_time != 0u && write_time != known;
}

void note_render_config_written() {
    const std::uint64_t write_time = file_write_time(config_path());
    s_lock.lock();
    s_config_write_time = write_time;
    s_lock.unlock();
}

StartChoices next_start_choices() {
    s_lock.lock_shared();
    const StartChoices choices{s_file_gpu, s_file_renderer};
    s_lock.unlock_shared();
    return choices;
}

void set_next_start_choices(const StartChoices& choices, const ui::CommitToken&) {
    s_lock.lock();
    s_file_gpu = choices.gpu;
    s_gpu_chosen_here = true;
    s_file_renderer = choices.renderer;
    s_renderer_chosen_here = true;
    s_lock.unlock();
}

std::string gpu_identity(unsigned vendor_id, unsigned device_id, unsigned subsys_id) {
    char text[32]{};
    std::snprintf(text, sizeof(text), "%04x:%04x:%08x", vendor_id & 0xFFFFu, device_id & 0xFFFFu, subsys_id);
    return text;
}

std::string next_start_gpu() {
    s_lock.lock_shared();
    const std::array<char, 32> gpu = s_file_gpu;
    s_lock.unlock_shared();
    return gpu.data();
}

namespace {
std::mutex s_gpu_choices_lock;
std::vector<GpuChoice> s_gpu_choices;
}  // namespace

void record_gpu_choices(std::vector<GpuChoice> choices) noexcept {
    const std::lock_guard<std::mutex> lock(s_gpu_choices_lock);
    s_gpu_choices = std::move(choices);
}

std::vector<GpuChoice> gpu_choices() {
    const std::lock_guard<std::mutex> lock(s_gpu_choices_lock);
    return s_gpu_choices;
}

RendererKind next_start_renderer() {
    s_lock.lock_shared();
    const unsigned renderer = s_file_renderer;
    s_lock.unlock_shared();
    return static_cast<RendererKind>(renderer);
}

bool choose_next_start_renderer(RendererKind renderer, ui::EngineCaller) {
    if (renderer == RendererKind::kMetal) return false;
    s_lock.lock();
    s_file_renderer = static_cast<unsigned>(renderer);
    s_renderer_chosen_here = true;
    s_lock.unlock();
    return save_render_config_to_file();
}

RendererKind renderer_in_settings_file() {
    const std::filesystem::path path = config_path();
    static_cast<void>(settings::finish_commit(path.parent_path()));
    const std::string text = read_config_file(path).value_or(std::string());
    return static_cast<RendererKind>(read_config_text(text, {}).start.renderer);
}

namespace {
std::mutex s_adapter_lock;
RenderAdapter s_adapter;
}  // namespace

RenderAdapter render_adapter() {
    const std::lock_guard<std::mutex> lock(s_adapter_lock);
    return s_adapter;
}

void record_render_driver(std::string version) noexcept {
    // In the log beside the [gpu] adapter line: a test's pictures are approved for one adapter and driver.
    std::printf("[gpu] driver=%s\n", version.empty() ? "unknown" : version.c_str());
    std::fflush(stdout);
    const std::lock_guard<std::mutex> lock(s_adapter_lock);
    s_adapter.driver = std::move(version);
}

void record_render_adapter(const char* description, unsigned vendor_id, unsigned device_id,
                           unsigned subsys_id) noexcept {
    // LumaCore's system facts (services-system 3): this build's renderer and its device, whatever the config.
#if defined(NEBULA_GPU_METAL)
    constexpr std::uint32_t renderer = LUMA_SYSTEM_METAL;
#elif defined(NEBULA_GPU_VULKAN)
    constexpr std::uint32_t renderer = LUMA_SYSTEM_VULKAN;
#else
    constexpr std::uint32_t renderer = LUMA_SYSTEM_D3D12;
#endif
    galaxy::luma_system::set_renderer(renderer, description != nullptr ? description : "");
    try {
        {
            const std::lock_guard<std::mutex> lock(s_adapter_lock);
            s_adapter = {description != nullptr ? description : "", vendor_id, device_id, {}};
        }
        const std::filesystem::path config = config_path();
        if (config.empty() || description == nullptr || galaxy::bench::running()) {
            return;  // a benchmark writes nothing in the settings folder (adapter.ini included)
        }
        std::string name(description);
        name.resize(std::min<std::size_t>(name.size(), 255u));
        for (char& c : name) {
            if (c == '\r' || c == '\n') c = ' ';
        }
        std::ostringstream contents;
        contents.imbue(std::locale::classic());
        contents << "description=" << name << '\n'
                 << "vendor_id=" << vendor_id << '\n'
                 << "device_id=" << device_id << '\n'
                 << "id=" << gpu_identity(vendor_id, device_id, subsys_id) << '\n';
        static_cast<void>(io::write_file_atomically(config.parent_path() / L"adapter.ini", contents.str()));
    } catch (...) {
    }
}

namespace {

// A folder beside config.ini.
std::filesystem::path data_folder(const char* folder) {
    const std::filesystem::path config = config_path();
    return config.empty() ? std::filesystem::path{} : config.parent_path() / folder;
}

std::mutex s_mod_folders_mutex;
std::vector<std::filesystem::path> s_mod_folders;
std::vector<std::uint32_t> s_mod_categories_off;
std::atomic<std::uint64_t> s_mod_folders_generation{0};
std::vector<std::filesystem::path> s_movie_folders;
std::atomic<std::uint64_t> s_movie_folders_generation{0};
std::string s_texture_pack_game_id = "RMGE01";  // TexturePacks::kGameId until the host sets the disc's

}  // namespace

std::filesystem::path texture_dump_directory() {
    return data_folder("TextureDumps");
}

void set_texture_pack_mod_folders(std::vector<std::filesystem::path> folders, std::vector<std::uint32_t> categories_off) {
    const std::lock_guard<std::mutex> lock(s_mod_folders_mutex);
    s_mod_folders = std::move(folders);
    categories_off.resize(s_mod_folders.size(), 0u);
    s_mod_categories_off = std::move(categories_off);
    s_mod_folders_generation.fetch_add(1u, std::memory_order_release);
}

void set_texture_pack_game_id(std::string id) {
    const std::lock_guard<std::mutex> lock(s_mod_folders_mutex);
    s_texture_pack_game_id = std::move(id);
}

std::string texture_pack_game_id() {
    const std::lock_guard<std::mutex> lock(s_mod_folders_mutex);
    return s_texture_pack_game_id;
}

std::vector<std::filesystem::path> texture_pack_mod_folders() {
    const std::lock_guard<std::mutex> lock(s_mod_folders_mutex);
    return s_mod_folders;
}

std::vector<std::uint32_t> texture_pack_mod_categories_off() {
    const std::lock_guard<std::mutex> lock(s_mod_folders_mutex);
    return s_mod_categories_off;
}

std::uint64_t texture_pack_mod_folders_generation() noexcept {
    return s_mod_folders_generation.load(std::memory_order_acquire);
}

std::filesystem::path movie_directory() {
    static const std::filesystem::path folder = data_folder("Movies");
    return folder;
}

std::filesystem::path render_config_path() {
    return config_path();
}

std::filesystem::path shader_cache_directory() {
    const std::filesystem::path data = galaxy::nebula_data_directory();
    if (data.empty()) {
        return std::filesystem::path("generated") / "shadercache";
    }
    return data / "shadercache" / "RMGE01";
}

void set_movie_mod_folders(std::vector<std::filesystem::path> folders) {
    const std::lock_guard<std::mutex> lock(s_mod_folders_mutex);
    s_movie_folders = std::move(folders);
    s_movie_folders_generation.fetch_add(1u, std::memory_order_release);
}

std::vector<std::filesystem::path> movie_mod_folders() {
    const std::lock_guard<std::mutex> lock(s_mod_folders_mutex);
    return s_movie_folders;
}

std::uint64_t movie_mod_folders_generation() noexcept {
    return s_movie_folders_generation.load(std::memory_order_acquire);
}

}  // namespace galaxy::render
