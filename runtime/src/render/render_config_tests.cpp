#include "galaxy/render/render_config.h"
#include "galaxy/render/renderer_common.h"
#include "galaxy/render/post_process_settings.h"
#include "galaxy/render/resolution_fit.h"
#include "galaxy/render/first_start.h"
#include "galaxy/render/dynamic_resolution.h"
#include "galaxy/render/interval_bins.h"
#include "galaxy/render/resolution_governor.h"
#include "galaxy/launch_args.h"
#include "galaxy/test_files.h"
#include "galaxy/test_temp.h"
#include "galaxy/display_aspect.h"
#include "galaxy/ui/settings_schema.h"

#include "galaxy/windows_api.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <limits>
#include <map>
#include <sstream>
#include <cmath>
#include <process.h>
#include <string>
#include <thread>

namespace {

bool expect(bool condition, const char* message) {
    if (!condition) {
        std::cerr << "FAILED: " << message << '\n';
    }
    return condition;
}

// The run's --settings folder for one scope.
class ScopedSettingsFolder {
public:
    explicit ScopedSettingsFolder(const std::filesystem::path& folder) : old_(galaxy::g_launch_args.settings) {
        galaxy::g_launch_args.settings = folder;
    }
    ~ScopedSettingsFolder() { galaxy::g_launch_args.settings = old_; }
    ScopedSettingsFolder(const ScopedSettingsFolder&) = delete;
    ScopedSettingsFolder& operator=(const ScopedSettingsFolder&) = delete;

private:
    std::filesystem::path old_;
};

// ---- The files of 2.0.0: each as it was written, and what its player chose as the settings are now.

// config.ini as 2.0.0-beta.1 wrote it, and with the keys the builds after it added (m19), every setting off its default.
constexpr const char* kBetaFile =
    "vsync_interval=0\nmax_fps=144\ntexture_lod_bias=1\nanisotropic_filtering=8\ncurved_surfaces=0\nper_pixel_lighting=0\n"
    "enhanced_lighting=0\nambient_occlusion=1\nbloom=70\nwide_scene=0\nambient_occlusion_ssao=1\naa=1\nsmaa_quality=3\n"
    "msaa_samples=4\nupscaler=0\nframe_generation=0\ntemporal_quality=1\ninternal_height=0\ndynamic_resolution=1\n"
    "spatial_quality=0\nsharpness=30\nhdr=1\npaper_white=240\nhdr_peak=1200\nhdr_black=2\nhud_output_resolution=1\n"
    "hud_internal_resolution=0\ntexture_packs=0\ntexture_pack_preload=1\ntexture_dump=1\ntexture_pack_budget_mb=4096\n"
    "window_width=1600\nwindow_height=900\ndisplay_mode=0\nmonitor=\\\\.\\DISPLAY2\ngpu=10de:2b85:89ef1043\n"
    "renderer=vulkan\naspect=21:9\n";
constexpr const char* kM19Keys =
    "ray_tracing_enabled=0\nray_tracing_quality=high\nray_tracing_custom=0\nray_tracing_sun=high\nray_tracing_lights=high\n"
    "ray_tracing_gi=high\nray_tracing_reflections=high\nray_tracing_clear=high\nray_tracing_volume=high\n"
    "ray_tracing_denoiser=auto\nray_tracing_landing_shadow=airborne\npost_process=1\nten_bit_output=1\n";

struct OldFile {
    const char* name;
    bool m19;             // else the beta's
    const char* changes;  // "key=value" lines over the file above
    const char* now;      // what differs from look=original, render_scale=100, upscaler=off, ... (kPlain)
};

// The settings whose keys changed, as a plain file of 2.0.0 loads.
constexpr const char* kPlain =
    "look=original\nrender_scale=100\ninternal_resolution=0\nupscaler=off\nframe_generation=0\nrt_preset=high\n"
    "rt_denoiser=auto\npresent_mode=immediate\nreflex=off\naa=1\ndisplay_mode=0\naspect=21:9\nmax_fps=144\nrenderer=vulkan\n"
    "ray_tracing_landing_shadow=airborne\nrt_sun=high\nrt_lights=high\nrt_sky=high\nrt_reflections=high\nrt_clear=high\n"
    "rt_volumetrics=high\n";

constexpr OldFile kOldFiles[] = {
    // How the picture is made.
    {"beta, as installed", false, "", ""},
    {"m19, as installed", true, "", ""},
    {"beta, enhanced lighting", false, "enhanced_lighting=1\n", "look=enhanced\n"},
    {"beta, per-pixel lighting", false, "per_pixel_lighting=1\n", "look=enhanced\n"},
    {"beta, both lightings", false, "enhanced_lighting=1\nper_pixel_lighting=1\n", "look=enhanced\n"},
    {"m19, ray tracing", true, "ray_tracing_enabled=1\n", "look=ray_traced\n"},
    {"m19, ray tracing over enhanced lighting", true, "ray_tracing_enabled=1\nenhanced_lighting=1\n", "look=ray_traced\n"},
    // The scene's size without an upscaler.
    {"beta, 480 lines", false, "internal_height=480\n", "internal_resolution=480\n"},
    {"m19, 720 lines", true, "internal_height=720\n", "internal_resolution=720\n"},
    {"m19, 2160 lines", true, "internal_height=2160\n", "internal_resolution=2160\n"},
    {"m19, 1080 lines, an upscaler's mode beside it", true, "internal_height=1080\ntemporal_quality=3\nspatial_quality=4\n",
     "internal_resolution=1080\n"},
    // FSR 1 and its modes.
    {"beta, FSR 1, manual", false, "upscaler=1\n", "upscaler=fsr\n"},
    {"beta, FSR 1, manual at 720 lines", false, "upscaler=1\ninternal_height=720\n", "upscaler=fsr\n"},
    {"m19, FSR 1 quality", true, "upscaler=1\nspatial_quality=1\n", "upscaler=fsr\nrender_scale=67\n"},
    {"m19, FSR 1 balanced", true, "upscaler=1\nspatial_quality=2\n", "upscaler=fsr\nrender_scale=58\n"},
    {"m19, FSR 1 ultra quality", true, "upscaler=1\nspatial_quality=5\n", "upscaler=fsr\nrender_scale=77\n"},
    // The temporal upscalers and theirs.
    {"beta, FSR 3 native", false, "upscaler=2\ntemporal_quality=0\n", "upscaler=fsr3\n"},
    {"beta, FSR 3 quality", false, "upscaler=2\n", "upscaler=fsr3\nrender_scale=67\n"},
    {"m19, FSR 3 performance", true, "upscaler=2\ntemporal_quality=3\n", "upscaler=fsr3\nrender_scale=50\n"},
    {"m19, FSR 3 ultra performance", true, "upscaler=2\ntemporal_quality=4\n", "upscaler=fsr3\nrender_scale=33\n"},
    {"beta, DLSS quality", false, "upscaler=3\n", "upscaler=dlss\nrender_scale=67\n"},
    {"m19, DLSS balanced, an old height beside it", true, "upscaler=3\ntemporal_quality=2\ninternal_height=1440\n",
     "upscaler=dlss\nrender_scale=58\n"},
    {"m19, XeSS ultra quality", true, "upscaler=4\ntemporal_quality=5\n", "upscaler=xess\nrender_scale=77\n"},
    {"m19, SGSR 2 balanced", true, "upscaler=5\ntemporal_quality=2\n", "upscaler=sgsr2\nrender_scale=58\n"},
    {"m19, MetalFX performance", true, "upscaler=6\ntemporal_quality=3\n", "upscaler=metalfx\nrender_scale=50\n"},
    {"m19, SGSR 2 with ray tracing, which takes another", true, "upscaler=5\nray_tracing_enabled=1\n",
     "look=ray_traced\nupscaler=auto\nrender_scale=67\n"},
    // Frames between.
    {"beta, NVIDIA's frame generation", false, "upscaler=3\nframe_generation=1\n",
     "upscaler=dlss\nrender_scale=67\nframe_generation=1\n"},
    {"m19, AMD's frame generation", true, "upscaler=2\nframe_generation=2\n", "upscaler=fsr3\nrender_scale=67\nframe_generation=2\n"},
    {"m19, AMD's frames with DLSS, which never ran", true, "upscaler=3\nframe_generation=2\n", "upscaler=dlss\nrender_scale=67\n"},
    {"beta, a frame generation that ran nothing", false, "frame_generation=4\n", ""},
    // Ray tracing's preset, its own levels and its denoiser.
    {"m19, ray tracing low", true, "ray_tracing_enabled=1\nray_tracing_quality=low\n", "look=ray_traced\nrt_preset=low\n"},
    {"m19, ray tracing ultra, off", true, "ray_tracing_quality=ultra\n", "rt_preset=ultra\n"},
    {"m19, own levels near medium", true,
     "ray_tracing_enabled=1\nray_tracing_custom=1\nray_tracing_sun=medium\nray_tracing_lights=medium\nray_tracing_gi=medium\n"
     "ray_tracing_reflections=low\nray_tracing_clear=medium\nray_tracing_volume=medium\n",
     "look=ray_traced\nrt_preset=custom\nrt_sun=medium\nrt_lights=medium\nrt_sky=medium\nrt_reflections=low\nrt_clear=medium\n"
     "rt_volumetrics=medium\n"},
    {"m19, own levels near ultra", true,
     "ray_tracing_enabled=1\nray_tracing_custom=1\nray_tracing_sun=ultra\nray_tracing_lights=ultra\nray_tracing_gi=ultra\n"
     "ray_tracing_reflections=ultra\nray_tracing_clear=high\nray_tracing_volume=ultra\n",
     "look=ray_traced\nrt_preset=custom\nrt_sun=ultra\nrt_lights=ultra\nrt_sky=ultra\nrt_reflections=ultra\nrt_clear=high\n"
     "rt_volumetrics=ultra\n"},
    {"m19, every part off but the sun", true,
     "ray_tracing_enabled=1\nray_tracing_custom=1\nray_tracing_sun=low\nray_tracing_lights=off\nray_tracing_gi=off\n"
     "ray_tracing_reflections=off\nray_tracing_clear=off\nray_tracing_volume=off\n",
     "look=ray_traced\nrt_preset=custom\nrt_sun=low\nrt_lights=off\nrt_sky=off\nrt_reflections=off\nrt_clear=off\n"
     "rt_volumetrics=off\n"},
    {"beta with 2.0.0's levels by hand, lines missing", false,
     "ray_tracing_enabled=1\nray_tracing_custom=1\nray_tracing_sun=low\n",
     "look=ray_traced\nrt_preset=custom\nrt_sun=low\n"},
    {"m19, own levels exactly High's", true,
     "ray_tracing_enabled=1\nray_tracing_custom=1\n", "look=ray_traced\nrt_preset=custom\n"},
    {"m19, Ray Reconstruction", true, "ray_tracing_enabled=1\nupscaler=3\nray_tracing_denoiser=dlss\n",
     "look=ray_traced\nupscaler=dlss\nrender_scale=67\nrt_denoiser=ray_reconstruction\n"},
    {"m19, the game's own filters", true, "ray_tracing_enabled=1\nray_tracing_denoiser=built-in\n",
     "look=ray_traced\nrt_denoiser=built_in\n"},
    {"m19, the denoiser there is no more", true, "ray_tracing_enabled=1\nray_tracing_denoiser=nrd\n", "look=ray_traced\n"},
    {"before m19, Ray Reconstruction's own key", true,
     "ray_tracing_enabled=1\nray_tracing_denoiser=\nray_tracing_reconstruction=on\n", "look=ray_traced\nrt_denoiser=ray_reconstruction\n"},
    // Synchronisation, anti-aliasing and the window.
    {"beta, half the refresh rate, FXAA, full screen, an aspect by its old place", false,
     "vsync_interval=2\naa=3\ndisplay_mode=2\naspect=4\n", "present_mode=half\naa=1\ndisplay_mode=1\naspect=21:9\n"},
};
static_assert(std::size(kOldFiles) == 42u);

using Lines = std::map<std::string, std::string>;
Lines lines_of(std::string_view text) {
    Lines lines;
    std::istringstream in{std::string(text)};
    for (std::string line; std::getline(in, line);) {
        const std::size_t equals = line.find('=');
        if (equals != std::string::npos) lines[line.substr(0u, equals)] = line.substr(equals + 1u);
    }
    return lines;
}
std::string text_of(const Lines& lines) {
    std::string text;
    for (const auto& [key, value] : lines) text += key + "=" + value + "\n";
    return text;
}
void over(Lines& lines, std::string_view changes) {
    for (const auto& [key, value] : lines_of(changes)) lines[key] = value;
}
// `file`'s settings by their keys, as a test compares them.
Lines settings_of(const galaxy::render::ConfigFile& file) {
    Lines lines;
    for (const galaxy::settings::Descriptor& setting : galaxy::render::config_descriptors()) lines[setting.key] = setting.write(&file);
    return lines;
}

// The internal resolution and the render scale, two settings now where 2.0.0 had one height: a file with internal_resolution
// says both as they are, and one without it is read as 2.0.0's. Neither is ever taken for the other, whatever wrote last.
bool internal_resolution_files() {
    using namespace galaxy::render;
    bool passed = true;
    const auto check = [&passed](bool ok, const std::string& what) {
        if (!ok) passed = expect(false, what.c_str());
    };
    const auto sizes = [](const ConfigFile& file) { return std::pair{file.render.internal_height, file.render.chosen.render_scale}; };
    const auto says = [](const ConfigFile& file) {
        return std::to_string(file.render.internal_height) + " lines, " + std::to_string(file.render.chosen.render_scale) + " %";
    };
    // Every pair written and read again is itself, at any output, with an upscaler and without; a restart more changes nothing.
    for (const char* upscaler : {"off", "fsr", "fsr3", "auto"}) {
        for (const unsigned height : kInternalHeights) {
            for (const unsigned scale : {25u, 33u, 50u, 71u, 100u, 150u, 200u}) {
                for (const unsigned lines : {0u, 720u, 1080u, 1440u, 2160u}) {
                    ConfigFile file = read_config_text(std::string("upscaler=") + upscaler + "\ninternal_resolution=" + std::to_string(height) +
                                                           "\nrender_scale=" + std::to_string(scale) + "\n", {});
                    const unsigned kept = std::string_view(upscaler) == "off" ? scale : std::min(scale, 100u);
                    check(sizes(file) == std::pair{height, kept}, "a file's two sizes are read as " + says(file));
                    file.output_lines = lines;
                    const ConfigFile again = read_config_text(config_text(file), {});
                    check(sizes(again) == sizes(file), "written at " + std::to_string(lines) + " lines they are " + says(again));
                    check(sizes(read_config_text(config_text(again), {})) == sizes(file), "and a start later");
                }
            }
        }
    }
    // The file that multiplied: half the size on 1440 lines, with the height 2.0.0 reads beside it. 720 lines, never 360.
    const std::string half = "upscaler=off\nrender_scale=50\ninternal_height=720\noutput_lines=1440\n";
    ConfigFile file = read_config_text(half, {});
    check(sizes(file) == std::pair{0u, 50u}, "half of 1440 lines with its height beside it is " + says(file));
    file.output_lines = 1440u;
    const Lines written = lines_of(config_text(file));
    check(written.at("internal_resolution") == "0" && written.at("render_scale") == "50" && written.at("internal_height") == "720",
          "it is written with the key of its own and 2.0.0's height");
    check(sizes(read_config_text(text_of(written), {})) == std::pair{0u, 50u}, "and read again the same");
    // A 720 line picture at half its size is 360 for 2.0.0, and both stay here.
    file = read_config_text("upscaler=off\nrender_scale=50\ninternal_resolution=720\n", {});
    file.output_lines = 1440u;
    Lines both = lines_of(config_text(file));
    check(both.at("internal_height") == "360", "2.0.0 reads the scene's own lines, " + both.at("internal_height"));
    check(sizes(read_config_text(text_of(both), {})) == std::pair{720u, 50u}, "this Nebula reads the two");
    // What 2.0.0 wrote since has only the keys it knows: its height is the newer choice, alone.
    both.erase("internal_resolution");
    both.erase("render_scale");
    both.erase("output_lines");
    both["internal_height"] = "1440";
    check(sizes(read_config_text(text_of(both), {})) == std::pair{1440u, 100u}, "a height 2.0.0 saved is the internal resolution at its whole size");
    for (const unsigned height : {144u, 240u, 360u, 480u, 720u, 1080u, 1440u, 2160u}) {
        const ConfigFile old = read_config_text("upscaler=0\ninternal_height=" + std::to_string(height) + "\n", {});
        check(sizes(old) == std::pair{height, 100u}, "a height alone is " + says(old));
    }
    // 8K is a size of this Nebula's: 2.0.0 is given the largest it knows, and a scale above its range too.
    file = read_config_text("upscaler=off\ninternal_resolution=4320\n", {});
    check(lines_of(config_text(file)).at("internal_height") == "2160", "2.0.0 is given 2160 lines for 4320");
    file = read_config_text("upscaler=off\nrender_scale=200\n", {});
    file.output_lines = 2160u;
    check(lines_of(config_text(file)).at("internal_height") == "2160" && sizes(read_config_text(config_text(file), {})) == std::pair{0u, 200u},
          "and for 200 % of 2160, which is read again as that");
    return passed;
}

// Output, internal resolution and scene: the sizes of one picture (SceneExtents).
bool picture_sizes() {
    using namespace galaxy::render;
    bool passed = true;
    passed &= expect(scaled_extent({3840u, 2160u}, 1.0, 16384u) == Extent{3840u, 2160u}, "the whole of an extent is itself");
    passed &= expect(scaled_extent({3840u, 2160u}, 0.5, 16384u) == Extent{1920u, 1080u}, "half of it on both sides");
    passed &= expect(scaled_extent({3840u, 2160u}, 2.0, 16384u) == Extent{7680u, 4320u}, "twice it");
    passed &= expect(scaled_extent({5120u, 1440u}, 3.0, 8192u) == Extent{8192u, 2304u}, "the wide side stops at the device's largest, the shape kept");
    passed &= expect(scaled_extent({1440u, 5120u}, 3.0, 8192u) == Extent{2304u, 8192u}, "and the high one");
    passed &= expect(scaled_extent({3u, 2u}, 0.01, 16384u) == Extent{1u, 1u} && scaled_extent({0u, 1080u}, 1.0, 16384u) == Extent{1u, 1u},
                     "never below a texel");
    passed &= expect(internal_extent(2560u, 1440u, 0u, 16384u) == Extent{2560u, 1440u}, "native is the output's own");
    passed &= expect(internal_extent(2560u, 1440u, 480u, 16384u) == Extent{853u, 480u}, "480 lines in its shape");
    passed &= expect(internal_extent(2560u, 1440u, 4320u, 16384u) == Extent{7680u, 4320u}, "4320 lines");
    passed &= expect(internal_extent(5120u, 1440u, 4320u, 8192u) == Extent{8192u, 2304u}, "4320 lines as far as the device goes");
    // 33 % of 480 lines is 158 or 159, of the target and not of the screen.
    const Extent target = internal_extent(3840u, 2160u, 480u, 16384u);
    passed &= expect(scaled_extent(target, 1.0 / 3.0, 16384u).second == 160u, "a third of 480 lines is 160, whatever the screen's size");
    passed &= expect(scaled_extent(internal_extent(1920u, 1080u, 2160u, 16384u), 0.5, 16384u) == Extent{1920u, 1080u},
                     "half of 2160 lines on a 1080 panel is the panel's size");
    return passed;
}

bool old_files() {
    using namespace galaxy::render;
    bool passed = true;
    for (const OldFile& old : kOldFiles) {
        Lines was = lines_of(kBetaFile);
        if (old.m19) over(was, kM19Keys);
        over(was, old.changes);
        const ConfigFile file = read_config_text(text_of(was), {});
        const Lines now = settings_of(file);
        const auto fault = [&](const std::string& what) {
            passed = false;
            std::cerr << "FAILED: the file \"" << old.name << "\": " << what << '\n';
        };
        Lines expected = lines_of(kPlain);
        over(expected, old.now);
        for (const auto& [key, value] : expected) {
            if (now.at(key) != value) fault(key + " is " + now.at(key) + ", not " + value);
        }
        // Every other setting as the file has it.
        for (const auto& [key, value] : was) {
            if (expected.contains(key) || !now.contains(key)) continue;
            if (now.at(key) != value) fault(key + " was " + value + " and is " + now.at(key));
        }
        // Written and read again the same, whatever the output's size.
        for (const unsigned lines : {0u, 1080u, 1440u, 2160u}) {
            ConfigFile saved = file;
            saved.output_lines = lines;
            const ConfigFile again = read_config_text(config_text(saved), {});
            Lines a = settings_of(saved);
            Lines b = settings_of(again);
            a.erase("output_lines");
            b.erase("output_lines");
            if (a != b) fault("written and read again it is another at " + std::to_string(lines) + " lines");
            ConfigFile derived = again;
            derive_engine_fields(derived.render, 0u);
            ConfigFile from = file;
            derive_engine_fields(from.render, 0u);
            if (!(derived.render == from.render)) fault("and what the renderers read is another");
        }
        // Going back: 2.0.0 reads the file written now as the choices its player had there.
        const Lines back = lines_of(config_text(file));
        const bool traced = was.contains("ray_tracing_enabled") && was["ray_tracing_enabled"] == "1";
        const auto same = [&](const char* key) {
            const std::string read = back.contains(key) ? back.at(key) : std::string("(none)");
            if (read != was.at(key)) fault(std::string("2.0.0 would read ") + key + "=" + read + ", not " + was.at(key));
        };
        same("vsync_interval");
        if (back.at("ray_tracing_enabled") != (traced ? "1" : "0")) fault("2.0.0 would read ray tracing otherwise");
        if (!traced && was["per_pixel_lighting"] == "0") same("enhanced_lighting");
        const bool same_upscaler = !(traced && was["upscaler"] == "5");
        static constexpr const char* kNames[] = {"off", "fsr", "fsr3", "dlss", "xess", "sgsr2", "metalfx"};
        const unsigned upscaler = static_cast<unsigned>(std::stoul(was["upscaler"]));
        if (same_upscaler && back.at("upscaler") != kNames[upscaler]) fault("2.0.0 would read another upscaler");
        if (upscaler == 0u) same("internal_height");
        if (upscaler == 1u) same("spatial_quality");
        if (upscaler > 1u) same("temporal_quality");
        const bool custom = was.contains("ray_tracing_custom") && was["ray_tracing_custom"] == "1";
        const auto written = [&back](const char* key) { return back.contains(key) ? back.at(key) : std::string("(none)"); };
        if (old.m19 && !custom) same("ray_tracing_quality");
        if (written("ray_tracing_custom") != (custom ? "1" : "0")) fault("2.0.0 would read its own levels otherwise");
        static constexpr const char* kLevelKeys[] = {"ray_tracing_sun", "ray_tracing_lights", "ray_tracing_gi",
                                                     "ray_tracing_reflections", "ray_tracing_clear", "ray_tracing_volume"};
        for (const char* key : kLevelKeys) {
            if (custom && written(key) != (was.contains(key) ? was.at(key) : std::string("high"))) {
                fault(std::string("2.0.0 would read ") + key + "=" + written(key));
            }
        }
        if (back.contains("hud_output_resolution")) fault("a removed setting is written");
    }
    // A file this Nebula wrote that an older one, or the player, changed by its old keys since: the old key is the newer
    // choice, and every other setting stays.
    struct Since {
        const char* chosen;
        const char* changed;
        const char* key;
        const char* now;
    };
    static constexpr Since kSince[] = {
        {"look=enhanced\n", "enhanced_lighting=0\n", "look", "original"},
        {"look=original\n", "ray_tracing_enabled=1\n", "look", "ray_traced"},
        {"look=ray_traced\nrt_preset=low\n", "ray_tracing_quality=ultra\n", "rt_preset", "ultra"},
        {"look=ray_traced\nrt_preset=high\n", "ray_tracing_custom=1\nray_tracing_sun=off\n", "rt_preset", "custom"},
        {"look=ray_traced\nrt_preset=high\n", "ray_tracing_custom=1\nray_tracing_sun=off\n", "rt_sun", "off"},
        {"look=ray_traced\nrt_preset=custom\nrt_sun=low\n", "ray_tracing_sun=ultra\n", "rt_sun", "ultra"},
        {"look=ray_traced\nrt_preset=custom\nrt_sun=low\n", "ray_tracing_custom=0\nray_tracing_quality=medium\n", "rt_preset", "medium"},
        {"look=ray_traced\nrt_preset=custom\nrt_sun=low\n", "ray_tracing_custom=0\nray_tracing_quality=medium\n", "rt_sun", "low"},
        {"rt_denoiser=built_in\n", "ray_tracing_denoiser=auto\n", "rt_denoiser", "auto"},
        {"present_mode=fast\n", "vsync_interval=1\n", "present_mode", "vsync"},
        {"upscaler=dlss\nrender_scale=50\n", "temporal_quality=1\n", "render_scale", "67"},
    };
    for (const Since& since : kSince) {
        ConfigFile chosen = read_config_text(since.chosen, {});
        chosen.output_lines = 1080u;
        const std::string written = config_text(chosen);
        const Lines kept = settings_of(read_config_text(written, {}));
        for (const auto& [key, value] : lines_of(since.chosen)) {
            if (kept.at(key) != value) passed = expect(false, (std::string("a choice written beside its old key is read back: ") + key).c_str());
        }
        Lines changed = lines_of(written);
        over(changed, since.changed);
        Lines after = settings_of(read_config_text(text_of(changed), {}));
        if (after.at(since.key) != since.now) {
            passed = expect(false, (std::string(since.changed) + " changed since is the newer choice: " + since.key + " is " + after.at(since.key)).c_str());
        }
    }
    passed &= internal_resolution_files();
    // The choices 2.0.0 has no key for: kept, and read as the nearest thing there.
    for (const char* chosen : {"present_mode=fast\n", "reflex=boost\n", "reflex=on\n", "upscaler=auto\nrender_scale=50\n", "render_scale=91\n",
                               "render_scale=150\n", "upscaler=dlss\nrender_scale=45\n"}) {
        ConfigFile file = read_config_text(chosen, {});
        for (const unsigned lines : {0u, 720u, 1080u, 2160u}) {
            file.output_lines = lines;
            const Lines again = settings_of(read_config_text(config_text(file), {}));
            for (const auto& [key, value] : lines_of(chosen)) {
                if (again.at(key) != value) passed = expect(false, (std::string(chosen) + " is read back at " + std::to_string(lines) + " lines").c_str());
            }
            if (again.at("internal_resolution") != "0") passed = expect(false, (std::string(chosen) + " makes no exact height of itself").c_str());
        }
    }
    // Choices that cannot stand together, from a file edited by hand.
    const Lines apart = settings_of(read_config_text("look=ray_traced\nupscaler=sgsr2\nframe_generation=2\nrender_scale=150\n", {}));
    passed &= expect(apart.at("upscaler") == "auto" && apart.at("render_scale") == "100" && apart.at("frame_generation") == "2",
                     "SGSR 2 ray traced is AUTO, and no upscaler draws above the output's size");
    return passed;
}

}  // namespace

// The ray tracing presets (render_config.h RtPreset): Low to Ultra by name or id, Custom by name with its six levels; any
// other value High. A part changed makes Custom, kept until a named preset is chosen; Custom's levels last.
bool presets_and_custom() {
    using namespace galaxy::render;
    bool passed = true;
    const auto preset_of = [](std::string_view text) { return read_config_text(text, {}).render.chosen.rt_preset; };
    const auto key_of = [](const ConfigFile& file, const char* key) {
        const Lines lines = lines_of(config_text(file));
        return lines.contains(key) ? lines.at(key) : std::string("(none)");
    };
    const auto check = [&passed](bool condition, const std::string& what) { passed &= expect(condition, what.c_str()); };
    // The one table.
    check(kRtPresetTableVersion == 3u && kRtPresetLevels[0] == RtLevels{2, 1, 1, 1, 1, 0} && kRtPresetLevels[1] == RtLevels{2, 2, 2, 2, 2, 2} &&
              kRtPresetLevels[2] == RtLevels{3, 3, 3, 3, 3, 3} && kRtPresetLevels[3] == RtLevels{4, 4, 4, 4, 4, 4},
          "the preset table is version 3: Low 2,1,1,1,1,0, Medium all 2, High all 3, Ultra all 4");
    check(rt_preset_levels(static_cast<RtPreset>(4)) == kRtPresetLevels[2] && rt_preset_levels(static_cast<RtPreset>(200)) == kRtPresetLevels[2],
          "a preset with no row of its own sets High's levels");
    // Each named one by name and id, written by name, the old key beside it the same.
    const char* const names[] = {"low", "medium", "high", "ultra"};
    for (unsigned id = 0; id < kRtNamedPresets; ++id) {
        const ConfigFile by_name = read_config_text(std::string("look=ray_traced\nrt_preset=") + names[id] + "\n", {});
        const ConfigFile by_id = read_config_text("look=ray_traced\nrt_preset=" + std::to_string(id) + "\n", {});
        check(static_cast<unsigned>(by_name.render.chosen.rt_preset) == id && by_id.render.chosen.rt_preset == by_name.render.chosen.rt_preset,
              std::string("rt_preset ") + names[id] + " and its id read as that preset");
        check(key_of(by_name, "rt_preset") == names[id] && key_of(by_name, "ray_tracing_quality") == names[id] &&
                  key_of(by_name, "ray_tracing_custom") == "0",
              std::string("rt_preset ") + names[id] + " is written by name, the old keys the same");
        RenderConfig cfg = by_name.render;
        derive_engine_fields(cfg, 0u);
        bool levels = !cfg.ray_tracing_custom && cfg.ray_tracing_quality == id;
        for (unsigned p = 0; p < kRtParts; ++p) levels = levels && cfg.ray_tracing_levels[p] == kRtPresetLevels[id][p];
        check(levels, std::string("rt_preset ") + names[id] + " runs its own row of the table");
    }
    // Custom by name only; never a number; any other value High, whatever the old keys beside it say.
    check(preset_of("rt_preset=custom\n") == RtPreset::Custom, "rt_preset=custom reads as Custom");
    for (const char* bad : {"4", "5", "9", "255", "4294967300", "-1", "path_traced", "pathtraced", "path traced", "max", "reference", ""}) {
        check(preset_of(std::string("rt_preset=") + bad + "\n") == RtPreset::High, std::string("rt_preset=") + bad + " reads as High");
        check(preset_of(std::string("rt_preset=") + bad + "\nray_tracing_quality=ultra\n") == RtPreset::High,
              std::string("rt_preset=") + bad + " beside the old key's Ultra is still High");
        check(preset_of(std::string("rt_preset=low\nrt_preset=") + bad + "\n") == RtPreset::High,
              std::string("rt_preset=") + bad + " as the last line is High, not the line before");
    }
    check(preset_of("rt_preset=ultra\nrt_preset=low\n") == RtPreset::Low && preset_of("rt_preset=custom\nrt_preset=2\n") == RtPreset::High,
          "a key twice: the last value read stands");
    check(preset_of("ray_tracing_quality=path_traced\n") == RtPreset::High && preset_of("ray_tracing_quality=4\n") == RtPreset::High,
          "the old key never names more than the four");
    // A value out of range in memory becomes High.
    {
        ConfigFile file{};
        file.render.chosen.rt_preset = static_cast<RtPreset>(7);
        file.render.chosen.rt_custom_levels[2] = 9u;
        for (const galaxy::settings::Descriptor& setting : config_descriptors()) setting.clamp(&file);
        check(file.render.chosen.rt_preset == RtPreset::High && file.render.chosen.rt_custom_levels[2] == 4u,
              "a preset out of range becomes High, a level out of range Ultra");
        RenderConfig cfg{};
        cfg.chosen.rt_preset = static_cast<RtPreset>(7);
        derive_engine_fields(cfg, 0u);
        check(cfg.ray_tracing_quality == 2u && !cfg.ray_tracing_custom && cfg.ray_tracing_levels[0] == 3u, "and runs as High unclamped");
    }
    // A part changed: Custom from the levels shown, the other five kept, and Custom while the levels match a preset.
    {
        GraphicsChoices chosen{};
        chosen.rt_preset = RtPreset::Low;
        set_rt_part_level(chosen, 3u, 4u);
        check(chosen.rt_preset == RtPreset::Custom && rt_levels_chosen(chosen) == RtLevels{2, 1, 1, 4, 1, 0},
              "Low with reflections at Ultra is Custom 2,1,1,4,1,0");
        set_rt_part_level(chosen, 3u, 1u);
        check(chosen.rt_preset == RtPreset::Custom && rt_levels_chosen(chosen) == kRtPresetLevels[0],
              "set back to Low's levels it stays Custom");
        chosen.rt_preset = RtPreset::Ultra;
        check(rt_levels_chosen(chosen) == kRtPresetLevels[3] && chosen.rt_custom_levels[5] == 0u, "a named preset keeps Custom's levels");
        chosen.rt_preset = RtPreset::Custom;
        check(rt_levels_chosen(chosen) == kRtPresetLevels[0], "Custom chosen again brings them back");
        chosen.rt_preset = RtPreset::Medium;
        set_rt_part_level(chosen, 0u, 0u);
        check(rt_levels_chosen(chosen) == RtLevels{0, 2, 2, 2, 2, 2}, "a part changed from Medium starts from Medium's levels");
        set_rt_part_level(chosen, 6u, 4u);
        check(rt_levels_chosen(chosen) == RtLevels{0, 2, 2, 2, 2, 2}, "a part there is not changes nothing");
        RenderConfig cfg{};
        cfg.chosen = chosen;
        derive_engine_fields(cfg, 0u);
        check(cfg.ray_tracing_custom && cfg.ray_tracing_levels[0] == 0u && cfg.ray_tracing_levels[5] == 2u && cfg.ray_tracing_quality == 1u,
              "Custom runs its own levels, the nearest preset named beside them");
    }
    // Written, read and written again: the same text, Custom and a named preset over a profile alike.
    for (const char* chosen : {"look=ray_traced\nrt_preset=custom\nrt_sun=off\nrt_lights=ultra\nrt_sky=low\nrt_reflections=medium\nrt_clear=high\nrt_volumetrics=off\n",
                               "look=ray_traced\nrt_preset=ultra\nrt_sun=off\nrt_lights=low\n", "rt_preset=custom\n",
                               "look=ray_traced\nrt_preset=custom\nrt_sun=high\nrt_lights=high\nrt_sky=high\nrt_reflections=high\nrt_clear=high\nrt_volumetrics=high\n"}) {
        const ConfigFile first = read_config_text(chosen, {});
        const std::string once = config_text(first);
        const ConfigFile second = read_config_text(once, {});
        const std::string twice = config_text(second);
        check(once == twice, std::string("saved twice the same: ") + chosen);
        for (const auto& [key, value] : lines_of(chosen)) check(lines_of(once).at(key) == value, std::string(chosen) + " keeps " + key);
        // And over another file: the file's own values, not the one before.
        const ConfigFile over_low = read_config_text(once, read_config_text("rt_preset=low\nrt_sun=off\n", {}));
        check(config_text(over_low) == once, std::string("read over another choice it is itself: ") + chosen);
    }
    // A partial file: a missing part keeps what it had; an unreadable level keeps it too.
    {
        const ConfigFile before = read_config_text("rt_preset=custom\nrt_sun=low\nrt_sky=off\n", {});
        const ConfigFile partial = read_config_text("rt_sun=ultra\nrt_sky=bright\n", before);
        check(partial.render.chosen.rt_preset == RtPreset::Custom && partial.render.chosen.rt_custom_levels[0] == 4u &&
                  partial.render.chosen.rt_custom_levels[2] == 0u && partial.render.chosen.rt_custom_levels[1] == 3u,
              "a partial file changes only what it has");
        check(read_config_text("rt_sun=5\nrt_sun=custom\n", {}).render.chosen.rt_custom_levels[0] == 3u, "a part's level is off to ultra only");
    }
    // Through the renderer's fields and back (choices_from_engine): Custom stays Custom, a preset keeps the profile.
    {
        RenderConfig cfg{};
        cfg.chosen.look = Look::RayTraced;
        cfg.chosen.rt_preset = RtPreset::Custom;
        for (unsigned p = 0; p < kRtParts; ++p) cfg.chosen.rt_custom_levels[p] = static_cast<std::uint8_t>(p % 5u);
        derive_engine_fields(cfg, 0u);
        RenderConfig back = cfg;
        choices_from_engine(back, 0u);
        check(back.chosen == cfg.chosen, "the fields of Custom give Custom back, each level kept");
        RenderConfig named = cfg;
        named.ray_tracing_custom = false;
        named.ray_tracing_quality = 0u;
        choices_from_engine(named, 0u);
        check(named.chosen.rt_preset == RtPreset::Low && named.chosen.rt_custom_levels[4] == 4u, "a preset set in the fields keeps Custom's levels");
        RenderConfig custom = named;
        derive_engine_fields(custom, 0u);
        custom.ray_tracing_custom = true;
        custom.ray_tracing_levels[1] = 0u;
        choices_from_engine(custom, 0u);
        check(custom.chosen.rt_preset == RtPreset::Custom && rt_levels_chosen(custom.chosen) == RtLevels{2, 0, 1, 1, 1, 0},
              "levels set in the fields are Custom, as set");
    }
    return passed;
}

int main() {
    bool passed = old_files();
    passed &= presets_and_custom();

    {
        // GH/45: frame generation chosen holds presents to 60 only while frames are generated; while the game does not
        // allow them (a menu, a load) the player's rate stands.
        using namespace galaxy::render;
        RenderConfig cfg{};
        cfg.max_fps = 120.0f;
        set_frame_generation_running(false);
        passed &= expect(presented_max_fps(cfg) == 120.0f, "no frame generation: the player's rate");
        set_frame_generation_running(true);
        set_frame_generation_allowed(false);
        passed &= expect(presented_max_fps(cfg) == 120.0f, "frame generation not allowed: the player's rate, not 60");
        set_frame_generation_allowed(true);
        passed &= expect(presented_max_fps(cfg) == 60.0f,
                         "frame generation adding frames: 60 presented");
        // The game's report goes with the frame it was made on, and no clock takes it back: a picture shown 100 ms or more
        // after its step (20 to 30 frames a second with the render queue's depth, or one long frame) turned generation off
        // for one present and on again, the generated frames' history lost each time.
        note_frame_generation_allowed(true);
        passed &= expect(take_frame_generation_report(), "a list takes the report made on it");
        passed &= expect(!take_frame_generation_report(), "a list with no report of its own (another scene's, a load's) allows none");
        note_frame_generation_allowed(false);
        passed &= expect(frame_generation_allowed(), "the report on the next frame leaves the picture shown now alone");
        passed &= expect(!take_frame_generation_report(), "a menu's frame allows none");
        std::this_thread::sleep_for(std::chrono::milliseconds(150));
        passed &= expect(frame_generation_allowed(), "a picture that takes 150 ms keeps its generated frames");
        set_frame_generation_running(false);
        set_frame_generation_allowed(false);
        passed &= expect(!frame_generation_allowed(), "none once a list says so");
        // Where the render core hands the report over (render_core.cpp), read from its source.
        std::ifstream file(GALAXY_RENDER_CORE_CPP, std::ios::binary);
        std::string core{std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
        core.erase(std::remove(core.begin(), core.end(), '\r'), core.end());
        const auto once = [&](const char* text) {
            const std::size_t at = core.find(text);
            return at != std::string::npos && core.find(text, at + 1u) == std::string::npos;
        };
        passed &= expect(once("        chunk.shows = list_shows;\n        chunk.generates = take_frame_generation_report();\n"),
                         "the game's thread takes the report with the list");
        passed &= expect(once("list_arrived(FrameChunk& chunk) {\n    in_hand_list_ = nullptr;\n    set_frame_generation_allowed(chunk.generates);\n"),
                         "the render thread sets it as the list arrives");
        passed &= expect(once("    set_frame_generation_allowed(false);\n    renderer_.present(layout, !snapshot_path.empty(), true);\n"),
                         "a black picture has none beside it");
        const std::size_t again = core.find("void RenderCore::present_cached_display_on_thread(");
        const std::size_t none = core.find("    if (duplicate_stamp) {\n", again), shown = core.find("renderer_.present(selected,", again);
        passed &= expect(again != std::string::npos && none < shown &&
                             core.substr(none, shown - none).find("        set_frame_generation_allowed(false);\n    }\n") != std::string::npos,
                         "a picture shown again, the settings over a held game, has none");
    }

    {
        // The scene target kinds made ready before play: each one a frame of those settings draws to, by samples, the wide
        // scene and HDR output, where the whole scene is in the wide format in every look (a set without it left every
        // object out of its first pictures).
        using galaxy::render::kSceneVariantHdr;
        using galaxy::render::kSceneVariantTarget;
        for (const unsigned samples : {0u, 1u, 2u, 3u}) {
            for (const bool wide : {false, true}) {
                for (const bool hdr : {false, true}) {
                    const std::vector<unsigned> made = galaxy::render::prepared_scene_variants(samples, wide, hdr);
                    const auto has = [&made](unsigned kind) { return std::ranges::count(made, kind) == 1; };
                    const bool ok = has(samples) && has(0u) && has(kSceneVariantTarget) &&
                                    has(samples | kSceneVariantHdr) == (wide || hdr) &&
                                    (samples == 0u || has(kSceneVariantHdr) == hdr);
                    if (!ok) {
                        passed = expect(false, (std::string("the scene's kinds at ") + std::to_string(1u << samples) + " samples" +
                                                (wide ? ", wide" : "") + (hdr ? ", HDR" : "")).c_str());
                    }
                }
            }
        }
    }

    {
        // A setting changed in play: draws wait until the game's lists have been drawn with no pipeline missing, however many
        // pictures a list is drawn in. The game takes the setting a list or more after the renderer, and misses again then.
        galaxy::render::PipelineSettle settle;
        constexpr unsigned kQuiet = galaxy::render::PipelineSettle::kQuietLists;
        settle.drew(1u, 5u);
        bool ok = !settle.waits();  // nothing changed yet
        settle.begin();
        std::uint64_t list = 2u, misses = 85u;  // the first picture after the change misses 80
        settle.drew(list, misses);
        ok = ok && settle.waits();
        for (int picture = 0; picture < 50; ++picture) {
            settle.drew(list, misses);  // the same list again and again at a high rate
        }
        ok = ok && settle.waits();
        settle.drew(++list, misses += 46u);  // the game's own lists have the setting now
        for (unsigned quiet = 1u; quiet < kQuiet; ++quiet) {
            settle.drew(++list, misses);
            ok = ok && settle.waits();
        }
        settle.drew(++list, misses);
        ok = ok && !settle.waits();
        settle.drew(++list, misses + 1u);  // a miss in play long after the change is no reason to wait
        ok = ok && !settle.waits();
        passed &= expect(ok, "draws wait for their pipelines until the lists after a changed setting miss none");
    }

    {
        using galaxy::render::aspect_window_sizes;
        using galaxy::render::kAspectRatios;
        if (!aspect_window_sizes(0u, 4000u, 4000u).empty()) {
            std::cerr << "the Auto aspect has no fixed window sizes\n";
            passed = false;
        }
        for (unsigned mode = 1u; mode < galaxy::render::kAspectModeCount; ++mode) {
            const auto sizes = aspect_window_sizes(mode, 4000u, 1400u);
            bool ok = sizes.size() >= 3u;
            for (std::size_t i = 0; i < sizes.size(); ++i) {
                const auto [w, h] = sizes[i];
                ok = ok && w * kAspectRatios[mode][1] == h * kAspectRatios[mode][0] &&
                     w <= 4000u && h <= 1400u && (i == 0u || sizes[i - 1u].second < h);
            }
            if (!ok) {
                std::cerr << "aspect " << mode << ": window sizes must have its shape, fit and grow\n";
                passed = false;
            }
        }
        const auto wide = aspect_window_sizes(5u, 2600u, 1400u);
        if (wide.empty() || wide.front() != std::pair{840u, 360u} || wide.back() != std::pair{2520u, 1080u}) {
            std::cerr << "21:9 window sizes within 2600 x 1400 must run from 840 x 360 to 2520 x 1080\n";
            passed = false;
        }
        // Every shape from a phone held upright to three 32:9 panels: the game's screen width in even units in proportion
        // to the shape, 832 at 16:9 (a unit as wide on every picture); 48:9 at 4K (11520 x 2160) three times as wide;
        // anything wider held to 96:9, anything narrower to 9:21.
        const auto units = [](double aspect) {
            const auto shape = galaxy::make_display_aspect(aspect);
            return shape ? shape->game_screen_width : 0u;
        };
        const auto held = [](double aspect) {
            const auto shape = galaxy::make_display_aspect(aspect);
            return shape ? shape->content_aspect : 0.0;
        };
        if (units(16.0 / 9.0) != 832u || units(4.0 / 3.0) != 624u || units(16.0 / 10.0) != 748u || units(3.0 / 2.0) != 702u ||
            units(5.0 / 4.0) != 586u || units(9.0 / 21.0) != 200u || units(0.1) != 200u ||
            units(32.0 / 9.0) != 1664u || units(11520.0 / 2160.0) != 2496u || units(96.0 / 9.0) != 4992u ||
            units(40.0) != 4992u || held(40.0) != galaxy::kWidestContentAspect ||
            held(0.1) != galaxy::kNarrowestContentAspect || units(0.0) != 0u ||
            units(std::numeric_limits<double>::quiet_NaN()) != 0u ||
            galaxy::display_aspect_extent(11520, 2160) != (11520u << 16u | 2160u) ||
            galaxy::display_aspect_extent(15360, 1440) != (15360u << 16u | 1440u)) {
            std::cerr << "the game's shape must follow the output from 9:21 to 96:9 and hold beyond\n";
            passed = false;
        }
        using galaxy::render::present_frame_rate;
        if (present_frame_rate(30.0f, 1u, 144.0) != 30.0 || present_frame_rate(144.0f, 1u, 144.0) != 144.0 ||
            present_frame_rate(240.0f, 1u, 144.0) != 144.0 || present_frame_rate(240.0f, 0u, 144.0) != 240.0 ||
            present_frame_rate(60.0f, 1u, 50.0) != 50.0 || present_frame_rate(0.0f, 0u, 50.0) != 60.0 ||
            present_frame_rate(0.0f, 1u, 240.0) != 240.0 || present_frame_rate(0.0f, 0u, 165.0) != 165.0 ||
            // With VSync a cap above the display's own rate is that rate: no in-between picture is made for it.
            present_frame_rate(62.0f, 1u, 59.99) != 59.99 || galaxy::render::interpolated_frames_per_game_frame(present_frame_rate(75.0f, 1u, 59.99)) != 0u ||
            present_frame_rate(0.0f, 0u, 0.0) != 60.0) {
            std::cerr << "present rate must follow the cap, the display rate and VSync\n";
            passed = false;
        }
        {
            // The DXGI sync interval (Direct3D 12 and 11 share it, P-022).
            using galaxy::render::dxgi_sync_interval;
            int asked = 0;
            const auto on = [&asked] { ++asked; return true; };
            const auto off = [&asked] { ++asked; return false; };
            const bool sync_ok =
                dxgi_sync_interval(0u, false, 120.0, 0.0f, true, on) == 0u &&   // VSync off stays off
                dxgi_sync_interval(2u, false, 120.0, 0.0f, true, on) == 2u &&   // 2 asked stays 2
                dxgi_sync_interval(1u, true, 120.0, 30.0f, true, on) == 1u &&   // a variable refresh: as asked
                dxgi_sync_interval(1u, false, 0.0, 30.0f, true, on) == 1u &&    // an unknown display rate
                asked == 0 &&                                                    // none of these asks
                dxgi_sync_interval(1u, false, 120.0, 0.0f, true, on) == 1u &&   // a game frame at 60 goes out at once
                dxgi_sync_interval(1u, false, 240.0, 0.0f, true, off) == 1u &&
                asked == 0 &&                                                    // a game frame never asks
                dxgi_sync_interval(1u, false, 120.0, 30.0f, true, on) == 4u &&  // 30 on 120: four refreshes each
                dxgi_sync_interval(1u, false, 144.0, 30.0f, true, on) == 1u &&  // 30 on 144: no whole multiple
                dxgi_sync_interval(1u, false, 60.0, 30.0f, true, on) == 2u &&   // 30 on 60: two
                dxgi_sync_interval(1u, false, 240.0, 120.0f, false, on) == 2u && // in-between pictures at half the rate
                dxgi_sync_interval(1u, false, 119.0, 59.94f, false, on) == 2u && // 119 for 119.88: within 1.5 %
                dxgi_sync_interval(1u, false, 120.0, 0.0f, false, off) == 1u &&  // no in-between pictures, 120: at once
                asked == 3;
            if (!sync_ok) {
                std::cerr << "the DXGI sync interval must keep whole refreshes only for a rate that is a part of the display's\n";
                passed = false;
            }
        }
        using galaxy::render::interpolated_frames_per_game_frame;
        if (interpolated_frames_per_game_frame(30.0) != 0u ||
            interpolated_frames_per_game_frame(60.0) != 0u ||
            interpolated_frames_per_game_frame(61.5) != 1u ||
            interpolated_frames_per_game_frame(75.0) != 1u ||
            interpolated_frames_per_game_frame(90.0) != 1u ||
            interpolated_frames_per_game_frame(120.0) != 1u ||
            interpolated_frames_per_game_frame(144.0) != 2u ||
            interpolated_frames_per_game_frame(165.0) != 2u ||
            interpolated_frames_per_game_frame(240.0) != 3u ||
            interpolated_frames_per_game_frame(360.0) != 5u ||
            interpolated_frames_per_game_frame(480.0) != 7u ||
            interpolated_frames_per_game_frame(500.0) != 8u ||
            interpolated_frames_per_game_frame(540.0) != 8u ||
            interpolated_frames_per_game_frame(1000.0) != 16u ||
            interpolated_frames_per_game_frame(1e12) != galaxy::render::kUnboundedGeneratedFrames ||
            interpolated_frames_per_game_frame(std::numeric_limits<double>::infinity()) !=
                galaxy::render::kUnboundedGeneratedFrames ||
            interpolated_frames_per_game_frame(std::numeric_limits<double>::quiet_NaN()) != 0u) {
            std::cerr << "interpolated frames must be ceil(rate / 60) - 1, unbounded at an unlimited rate\n";
            passed = false;
        }
    }

    {
        const auto root = galaxy::test_temp_path("galaxy_config_validation");
        const auto path = root / "config.ini";
        std::filesystem::create_directories(root);
        const ScopedSettingsFolder config_folder(root);
        for (const char* text : {"nan", "inf", "-1", "60junk", "0.00001", "1e100", "Unlimited", "unlimited60", "-inf"}) {
            galaxy::render::set_render_config(galaxy::render::RenderConfig{});
            {
                std::ofstream file(path, std::ios::binary | std::ios::trunc);
                file << "max_fps=" << text << '\n';
            }
            galaxy::render::load_render_config_from_file();
            passed &= expect(galaxy::render::get_render_config().max_fps == 60.0f,
                "malformed and unsafe FPS text preserves the prior cap");
        }
        {
            // The GPU chosen in Nebula Settings (config.ini gpu): the game starts on it and keeps it for the
            // session; a GPU chosen while it runs is kept in the file for the next start.
            passed &= expect(galaxy::render::gpu_identity(0x10DEu, 0x2B85u, 0x89EF1043u) == "10de:2b85:89ef1043" &&
                    galaxy::render::gpu_identity(0x1002u, 0x13C0u, 0x7E491462u) == "1002:13c0:7e491462",
                "a GPU's identity is its vendor, device and subsystem id in lowercase hex");
            const std::string started = galaxy::render::gpu_identity(0x1002u, 0x13C0u, 0x7E491462u);
            const std::string chosen = galaxy::render::gpu_identity(0x10DEu, 0x2B85u, 0x89EF1043u);
            const auto write = [&path](const std::string& text, std::uint64_t file_time) {
                {
                    std::ofstream file(path, std::ios::binary | std::ios::trunc);
                    file << text;
                }
                const HANDLE file = CreateFileW(path.c_str(), FILE_WRITE_ATTRIBUTES,
                    FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
                FILETIME time{static_cast<DWORD>(file_time), static_cast<DWORD>(file_time >> 32u)};
                const bool ok = file != INVALID_HANDLE_VALUE && SetFileTime(file, nullptr, nullptr, &time) != FALSE;
                if (file != INVALID_HANDLE_VALUE) CloseHandle(file);
                return ok;
            };
            const auto saved_gpu = [&path] {
                std::ifstream file(path, std::ios::binary);
                std::string line;
                while (std::getline(file, line)) {
                    if (line.rfind("gpu=", 0) == 0) return line.substr(4u);
                }
                return std::string("<none>");
            };
            const auto session_gpu = [] { return std::string(galaxy::render::get_render_config().gpu.data()); };

            passed &= expect(write("gpu=" + started + "\naa=1\n", 132'000'000'000'000'000ull), "gpu fixture written");
            galaxy::render::set_render_config(galaxy::render::RenderConfig{});
            galaxy::render::load_render_config_from_file();
            passed &= expect(session_gpu() == started && galaxy::render::next_start_gpu() == started,
                "the game starts on the GPU config.ini names");
            passed &= expect(galaxy::render::save_render_config_to_file() && saved_gpu() == started,
                "the game's save keeps it");

            passed &= expect(write("gpu=" + chosen + "\naa=2\n", 132'000'000'100'000'000ull), "gpu fixture rewritten");
            passed &= expect(galaxy::render::reload_render_config_if_changed() && galaxy::render::get_render_config().aa_mode == 2u &&
                    session_gpu() == started && galaxy::render::next_start_gpu() == chosen,
                "a GPU chosen while the game runs is read for the next start; the session keeps its GPU");
            passed &= expect(galaxy::render::save_render_config_to_file() && saved_gpu() == chosen,
                "the game's save keeps the GPU chosen during the session");

            // While the in-game menu is open the game does not re-read config.ini; its own save still keeps
            // the gpu the file has.
            passed &= expect(write("gpu=\naa=2\n", 132'000'000'200'000'000ull), "gpu fixture set to automatic");
            galaxy::render::RenderConfig live = galaxy::render::get_render_config();
            live.sharpness = 40u;
            galaxy::render::set_render_config(live);
            passed &= expect(galaxy::render::save_render_config_to_file() && saved_gpu().empty() &&
                    galaxy::render::next_start_gpu().empty() && session_gpu() == started,
                "a save that follows a change Nebula Settings made unread keeps that change's gpu");
            passed &= expect(write("gpu=" + chosen + "\n", 132'000'000'300'000'000ull), "gpu fixture rewritten again");
            live.gpu.fill('\0');
            std::memcpy(live.gpu.data(), started.c_str(), started.size());
            galaxy::render::set_render_config(live);
            passed &= expect(galaxy::render::save_render_config_to_file() && saved_gpu() == chosen,
                "the game's own gpu is never what it saves");
            passed &= expect(write("aa=1\n", 132'000'000'400'000'000ull), "gpu fixture without the key");
            galaxy::render::load_render_config_from_file();
            passed &= expect(galaxy::render::get_render_config().gpu[0] == '\0' && galaxy::render::next_start_gpu().empty() &&
                    galaxy::render::save_render_config_to_file() && saved_gpu().empty(),
                "a file without the key is the automatic choice, and saves as one");
        }
        {
            // A config.ini another program holds as the game starts (a sync client, a virus scanner): the game starts on
            // the first values, writes nothing over the file, and takes the player's settings once it can read it.
            const std::string theirs = "max_fps=120\nbloom=140\n";
            galaxy::test::put_bytes(path, theirs);
            galaxy::render::set_render_config(galaxy::render::RenderConfig{});
            galaxy::test::Held held(path);
            passed &= expect(held.ok(), "config.ini is held by another program");
            galaxy::render::load_render_config_from_file();
            passed &= expect(galaxy::render::get_render_config().max_fps == 60.0f &&
                    !galaxy::render::save_render_config_to_file(),
                "a config.ini that cannot be read is not written");
            held.release();
            passed &= expect(galaxy::test::bytes_of(path) == theirs, "and keeps the player's settings");
            passed &= expect(galaxy::render::save_render_config_to_file() &&
                    galaxy::render::get_render_config().max_fps == 120.0f &&
                    galaxy::test::bytes_of(path).find("max_fps=120\n") != std::string::npos,
                "once it can be read the player's settings are taken, and the next save keeps them");
            galaxy::render::set_render_config(galaxy::render::RenderConfig{});
        }
        for (float invalid : {std::numeric_limits<float>::quiet_NaN(),
                -std::numeric_limits<float>::infinity(), -1.0f, 0.00001f}) {
            galaxy::render::RenderConfig direct{};
            direct.max_fps = invalid;
            direct.texture_lod_bias = 99u;
            direct.anisotropic_filtering = 0u;
            galaxy::render::set_render_config(direct);
            const auto value = galaxy::render::get_render_config();
            passed &= expect(value.max_fps == 60.0f && value.texture_lod_bias == 8u &&
                value.anisotropic_filtering == 1u, "direct config applies the same numeric boundary checks");
        }
        for (float rate : {1.0f, 30.0f, 59.940002f, 60.0f, 10000000.0f, galaxy::render::kUnlimitedFrameRate}) {
            galaxy::render::RenderConfig original{};
            original.max_fps = rate;
            galaxy::render::set_render_config(original);
            passed &= expect(galaxy::render::save_render_config_to_file(), "FPS precision fixture saves");
            galaxy::render::set_render_config(galaxy::render::RenderConfig{});
            galaxy::render::load_render_config_from_file();
            passed &= expect(galaxy::render::get_render_config().max_fps == rate,
                "frame-rate caps survive exact float round trips");
        }
        {
            // The bloom's strength, away from its default.
            galaxy::render::RenderConfig original{};
            original.bloom = 140u;
            galaxy::render::set_render_config(original);
            passed &= expect(galaxy::render::save_render_config_to_file(), "bloom fixture saves");
            galaxy::render::set_render_config(galaxy::render::RenderConfig{});
            galaxy::render::load_render_config_from_file();
            passed &= expect(galaxy::render::get_render_config().bloom == 140u, "the bloom's strength survives a save");
            galaxy::render::set_render_config(galaxy::render::RenderConfig{});
        }
        {
            std::ofstream file(path, std::ios::binary | std::ios::trunc);
            file << std::string(511u, 'x') << "max_fps=0\n";
        }
        galaxy::render::set_render_config(galaxy::render::RenderConfig{});
        galaxy::render::load_render_config_from_file();
        passed &= expect(galaxy::render::get_render_config().max_fps == 60.0f,
            "an overlong physical INI line cannot smuggle an unlimited-cap suffix");
        {
            std::ofstream file(path, std::ios::binary | std::ios::trunc);
            file << "max_fps=0" << std::string(260u, ' ') << "junk\n";
        }
        galaxy::render::load_render_config_from_file();
        passed &= expect(galaxy::render::get_render_config().max_fps == 60.0f,
            "an oversized value cannot hide a malformed suffix beyond the parser buffer");
        {
            const auto unicode_folder = root / L"\u03a9-\u65e5";
            std::filesystem::create_directories(unicode_folder);
            const auto unicode_path = unicode_folder / "config.ini";
            const ScopedSettingsFolder unicode_settings(unicode_folder);
            galaxy::render::RenderConfig value{};
            value.max_fps = 59.940002f;
            galaxy::render::set_render_config(value);
            passed &= expect(galaxy::render::save_render_config_to_file() &&
                std::filesystem::exists(unicode_path), "the explicit Unicode path is preserved by publication");
            galaxy::render::set_render_config(galaxy::render::RenderConfig{});
            galaxy::render::load_render_config_from_file();
            passed &= expect(galaxy::render::get_render_config().max_fps == value.max_fps,
                "Unicode config paths reload the exact file that was saved");
        }
        {
            // Nebula Settings saves config.ini while the game runs: a newer file is read over the live
            // settings, and the game's own save is not read back.
            const auto stamp = [&path](std::uint64_t file_time) {
                const HANDLE file = CreateFileW(path.c_str(), FILE_WRITE_ATTRIBUTES,
                    FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
                FILETIME time{static_cast<DWORD>(file_time), static_cast<DWORD>(file_time >> 32u)};
                const bool ok = file != INVALID_HANDLE_VALUE && SetFileTime(file, nullptr, nullptr, &time) != FALSE;
                if (file != INVALID_HANDLE_VALUE) CloseHandle(file);
                return ok;
            };
            {
                std::ofstream file(path, std::ios::binary | std::ios::trunc);
                file << "aa=1\nsharpness=20\n";
            }
            passed &= expect(stamp(133'000'000'000'000'000ull), "config fixture time set");
            galaxy::render::set_render_config(galaxy::render::RenderConfig{});
            galaxy::render::load_render_config_from_file();
            passed &= expect(!galaxy::render::reload_render_config_if_changed(), "an unchanged config.ini is not re-read");
            galaxy::render::RenderConfig live = galaxy::render::get_render_config();
            live.enhanced_lighting = true;
            galaxy::render::set_render_config(live);
            {
                std::ofstream file(path, std::ios::binary | std::ios::trunc);
                file << "aa=2\nsharpness=50\n";
            }
            passed &= expect(stamp(133'000'000'000'000'000ull), "config fixture time kept");
            passed &= expect(!galaxy::render::reload_render_config_if_changed() &&
                    galaxy::render::get_render_config().aa_mode == 1u,
                "the same last-write time keeps the live settings");
            passed &= expect(stamp(133'000'000'100'000'000ull), "config fixture time advanced");
            passed &= expect(galaxy::render::reload_render_config_if_changed(), "a newer config.ini is re-read");
            const galaxy::render::RenderConfig reloaded = galaxy::render::get_render_config();
            passed &= expect(reloaded.aa_mode == 2u && reloaded.sharpness == 50u && reloaded.enhanced_lighting &&
                                 reloaded.chosen.look == galaxy::render::Look::Enhanced,
                "the file's settings apply over the live ones, and a setting it does not name keeps its value");
            passed &= expect(galaxy::render::save_render_config_to_file() && !galaxy::render::reload_render_config_if_changed(),
                "the game's own save is not read back");
            // The settings' thread looks at config.ini twice a second for as long as the game runs (P-343): a look keeps
            // nothing, with a --settings folder and with none (a player's start: the data folder, a portable copy's
            // looked for). MSVC 14.44 left a temporary of `return folder.empty() ? folder : folder / "config.ini";`
            // undestroyed, 32 bytes a look, and two of portable_data_directory's, 64 more.
            const auto heap_bytes = [] {
                HEAP_SUMMARY summary{};
                summary.cb = sizeof(summary);
                return HeapSummary(GetProcessHeap(), 0, &summary) ? static_cast<long long>(summary.cbAllocated) : -1ll;
            };
            // With no --settings the data folder is %LOCALAPPDATA%\Nebula: the test's own folder for these looks.
            wchar_t local_before[32768]{};
            const DWORD had_local = GetEnvironmentVariableW(L"LOCALAPPDATA", local_before, 32768u);
            SetEnvironmentVariableW(L"LOCALAPPDATA", root.c_str());
            for (const bool named : {true, false}) {
                const ScopedSettingsFolder folder(named ? galaxy::g_launch_args.settings : std::filesystem::path{});
                for (int i = 0; i < 100; ++i) (void)galaxy::render::reload_render_config_if_changed();
                const long long before = heap_bytes();
                for (int i = 0; i < 10000; ++i) (void)galaxy::render::reload_render_config_if_changed();
                const long long grew = heap_bytes() - before;
                std::cerr << "config.ini looked at 10000 times (" << (named ? "--settings" : "the data folder") << "): the heap "
                          << (grew >= 0 ? "+" : "") << grew << " bytes\n";
                passed &= expect(before >= 0 && grew < 4096, named ? "a look at config.ini keeps nothing (--settings)"
                                                                   : "a look at config.ini keeps nothing (the data folder)");
            }
            SetEnvironmentVariableW(L"LOCALAPPDATA", had_local != 0u ? local_before : nullptr);
        }
        std::filesystem::remove_all(root);
    }

    const galaxy::render::RenderConfig defaults{};
    passed &= expect(
        defaults.vsync_interval == 0 &&
            defaults.max_fps == 60.0f,
        "default Release config keeps a 60 Hz cap for launches without a realtime clock "
        "and the flip-discard swap chain");

    const galaxy::render::RenderTimingConfig& timing = galaxy::render::get_frame_timing_config();
    passed &= expect(
        timing.render_queue_depth == 2,
        "the timing is the shipped profile: queue depth 2");

    galaxy::render::RenderConfig config{};
    config.msaa_samples = 8;
    galaxy::render::set_render_config(config);

    const galaxy::render::RenderConfig sanitized =
        galaxy::render::get_render_config();
    passed &= expect(
        sanitized.msaa_samples == 8,
        "set_render_config keeps MSAA 8x");

    {
        const std::filesystem::path root = galaxy::test_temp_path("galaxy_render_config_tests");
        const std::filesystem::path path = root / "config.ini";
        std::filesystem::remove_all(root);
        const ScopedSettingsFolder config_folder(root);
        const auto stage_bloom = [](unsigned bloom) {
            galaxy::render::RenderConfig staged = galaxy::render::get_render_config();
            staged.bloom = bloom;
            galaxy::render::set_render_config(staged);
        };

        stage_bloom(20u);
        passed &= expect(
            galaxy::render::save_render_config_to_file(),
            "a setting saves to an isolated config file");
        std::ifstream file(path, std::ios::binary);
        const std::string contents{
            std::istreambuf_iterator<char>(file),
            std::istreambuf_iterator<char>()};
        file.close();
        passed &= expect(contents.find("bloom=20") != std::string::npos, "the saved config holds the setting");

        HANDLE locked = CreateFileW(
            path.c_str(),
            GENERIC_READ,
            FILE_SHARE_READ,
            nullptr,
            OPEN_EXISTING,
            FILE_ATTRIBUTE_NORMAL,
            nullptr);
        passed &= expect(
            locked != INVALID_HANDLE_VALUE,
            "render settings destination can be locked for failure injection");
        stage_bloom(30u);
        const bool locked_save = galaxy::render::save_render_config_to_file();
        std::ifstream unchanged_file(path, std::ios::binary);
        const std::string unchanged{
            std::istreambuf_iterator<char>(unchanged_file),
            std::istreambuf_iterator<char>()};
        unchanged_file.close();
        passed &= expect(
            !locked_save &&
                unchanged.find("bloom=20") != std::string::npos &&
                unchanged.find("bloom=30") == std::string::npos,
            "render settings replace failure preserves the complete old file");
        if (locked != INVALID_HANDLE_VALUE) {
            (void)CloseHandle(locked);
        }
        stage_bloom(20u);
        passed &= expect(
            galaxy::render::save_render_config_to_file(),
            "render settings atomically recover after the destination unlocks");

        galaxy::render::load_render_config_from_file();
        passed &= expect(
            galaxy::render::get_render_config().bloom == 20u,
            "a new startup reads the persisted setting");
        std::filesystem::remove_all(root);
    }

    {
        const std::filesystem::path root = galaxy::test_temp_path("galaxy_custom_window_size_tests");
        const std::filesystem::path path = root / "config.ini";
        std::filesystem::remove_all(root);
        const ScopedSettingsFolder config_folder(root);
        galaxy::render::RenderConfig custom{};
        custom.internal_height = 240u;
        custom.window_width = 3440u;
        custom.window_height = 1440u;
        galaxy::render::set_render_config(custom);
        passed &= expect(
            galaxy::render::save_render_config_to_file(),
            "a non-preset window size persists to config.ini");
        galaxy::render::set_render_config(galaxy::render::RenderConfig{});
        galaxy::render::load_render_config_from_file();
        passed &= expect(
            galaxy::render::get_render_config().window_width == 3440u &&
                galaxy::render::get_render_config().window_height == 1440u,
            "a saved custom aspect and resolution survive reload");
        passed &= expect(galaxy::render::get_render_config().internal_height == 240u,
            "internal resolution persists independently of the output resolution");

        {
            std::ofstream file(path, std::ios::binary | std::ios::trunc);
            file << "aspect=4\n";
        }
        galaxy::render::load_render_config_from_file();
        passed &= expect(galaxy::render::get_render_config().aspect_mode == 5u,
                         "a numeric aspect is an index of the list before 3:2 (4 is 21:9)");
        {
            std::ofstream file(path, std::ios::binary | std::ios::trunc);
            file << "aspect=3:2\n";
        }
        galaxy::render::load_render_config_from_file();
        passed &= expect(galaxy::render::get_render_config().aspect_mode == 2u, "aspect=3:2 reads by name");
        {
            galaxy::render::RenderConfig wide = galaxy::render::get_render_config();
            wide.aspect_mode = 6u;
            galaxy::render::set_render_config(wide);
            passed &= expect(galaxy::render::save_render_config_to_file(), "the aspect saves");
            std::ifstream file(path, std::ios::binary);
            const std::string text((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
            passed &= expect(text.find("aspect=32:9\n") != std::string::npos, "the aspect saves by name");
            file.close();
            galaxy::render::set_render_config(galaxy::render::RenderConfig{});
            galaxy::render::load_render_config_from_file();
            passed &= expect(galaxy::render::get_render_config().aspect_mode == 6u, "a saved aspect name reads back");
            galaxy::render::set_render_config(custom);
            passed &= expect(galaxy::render::save_render_config_to_file(), "the custom size saves again");
        }

        {
            std::ofstream file(path, std::ios::binary | std::ios::trunc);
            file << "window_width=2561junk\n"
                    "window_height=2147483648\n";
        }
        galaxy::render::load_render_config_from_file();
        passed &= expect(
            galaxy::render::get_render_config().window_width == 3440u &&
                galaxy::render::get_render_config().window_height == 1440u,
            "numeric prefixes and dimensions beyond Win32 int are rejected");

        {
            std::ofstream file(path, std::ios::binary | std::ios::trunc);
            file << "window_width=1\nwindow_height=2147483647\n";
        }
        galaxy::render::load_render_config_from_file();
        passed &= expect(
            galaxy::render::get_render_config().window_width == 1u &&
                galaxy::render::get_render_config().window_height ==
                    static_cast<unsigned>(std::numeric_limits<int>::max()),
            "positive non-preset Win32-representable dimensions parse exactly");

        {
            std::ofstream file(path, std::ios::binary | std::ios::app);
            file << "window_width=1920pixels\nwindow_height=0\n";
        }
        galaxy::render::load_render_config_from_file();
        passed &= expect(
            galaxy::render::get_render_config().window_width == 1u &&
                galaxy::render::get_render_config().window_height ==
                    static_cast<unsigned>(std::numeric_limits<int>::max()),
            "a malformed or zero window size after a good one is ignored");

        galaxy::render::RenderConfig direct{};
        direct.window_width = 0u;
        direct.window_height = std::numeric_limits<unsigned>::max();
        galaxy::render::set_render_config(direct);
        passed &= expect(
            galaxy::render::get_render_config().window_width == 1u &&
                galaxy::render::get_render_config().window_height ==
                    static_cast<unsigned>(std::numeric_limits<int>::max()),
            "direct render settings cannot escape signed Win32 dimensions");
        std::filesystem::remove_all(root);
    }

    {
        const auto root = galaxy::test_temp_path("galaxy_config_features");
        std::filesystem::create_directories(root);
        const ScopedSettingsFolder config_folder(root);
        const auto load = [&root](const char* text) {
            {
                std::ofstream file(root / "config.ini", std::ios::binary | std::ios::trunc);
                file << text;
            }
            galaxy::render::load_render_config_from_file();
            return galaxy::render::get_render_config();
        };
        const galaxy::render::RenderConfig loaded = load(
            "msaa_samples=8\ntaa_enabled=1\nray_tracing_enabled=1\nrt_quality=custom\nrt_reflect=off\nrt_sun=high\n");
        passed &= expect(loaded.msaa_samples == 8 && loaded == load("msaa_samples=8\n"),
                         "a file's keys it no longer has (taa, ray tracing's) are ignored");

        passed &= expect(load("ray_tracing_quality=Ultra").ray_tracing_quality == 3u &&
                             load("ray_tracing_quality=low").ray_tracing_quality == 0u &&
                             load("ray_tracing_quality=1").ray_tracing_quality == 1u &&
                             load("ray_tracing_quality=best").ray_tracing_quality == 1u &&
                             load("ray_tracing_quality=7").ray_tracing_quality == 1u &&
                             load("ray_tracing_quality=HIGH").ray_tracing_quality == 2u,
                         "ray tracing's quality by name or number; anything else keeps what it was");
        using galaxy::render::RenderConfig;
        passed &= expect(load("ray_tracing_denoiser=auto").ray_tracing_denoiser == RenderConfig::kRtDenoiserAuto &&
                             load("ray_tracing_denoiser=DLSS").ray_tracing_denoiser == RenderConfig::kRtDenoiserDlss &&
                             load("ray_tracing_denoiser=dlss-rr").ray_tracing_denoiser == RenderConfig::kRtDenoiserDlss &&
                             load("ray_tracing_denoiser=built-in").ray_tracing_denoiser == RenderConfig::kRtDenoiserBuiltIn &&
                             load("ray_tracing_denoiser=off").ray_tracing_denoiser == RenderConfig::kRtDenoiserBuiltIn &&
                             load("ray_tracing_denoiser=2").ray_tracing_denoiser == RenderConfig::kRtDenoiserBuiltIn &&
                             load("ray_tracing_denoiser=dlss\nray_tracing_denoiser=sharpest").ray_tracing_denoiser ==
                                 RenderConfig::kRtDenoiserDlss,
                         "the denoiser by name or number; anything else keeps what it was");
        passed &= expect(load("ray_tracing_reconstruction=2").ray_tracing_denoiser == RenderConfig::kRtDenoiserBuiltIn &&
                             load("ray_tracing_reconstruction=1").ray_tracing_denoiser == RenderConfig::kRtDenoiserDlss &&
                             load("ray_tracing_reconstruction=9").ray_tracing_denoiser == RenderConfig::kRtDenoiserBuiltIn,
                         "a file from before the denoiser keeps its Ray Reconstruction choice (off: the built-in filters)");
        passed &= expect(RenderConfig{}.ray_tracing_landing_shadow == RenderConfig::kRtLandingShadowAirborne &&
                             load("").ray_tracing_landing_shadow == RenderConfig::kRtLandingShadowAirborne,
                         "the landing shadow is AIRBORNE by default and in a file without its key");
        passed &= expect(load("ray_tracing_landing_shadow=off").ray_tracing_landing_shadow == RenderConfig::kRtLandingShadowOff &&
                             load("ray_tracing_landing_shadow=Airborne").ray_tracing_landing_shadow ==
                                 RenderConfig::kRtLandingShadowAirborne &&
                             load("ray_tracing_landing_shadow=CLASSIC").ray_tracing_landing_shadow ==
                                 RenderConfig::kRtLandingShadowClassic &&
                             load("ray_tracing_landing_shadow=0").ray_tracing_landing_shadow == RenderConfig::kRtLandingShadowOff &&
                             load("ray_tracing_landing_shadow=2").ray_tracing_landing_shadow == RenderConfig::kRtLandingShadowClassic &&
                             load("ray_tracing_landing_shadow=classic\nray_tracing_landing_shadow=3").ray_tracing_landing_shadow ==
                                 RenderConfig::kRtLandingShadowClassic &&
                             load("ray_tracing_landing_shadow=off\nray_tracing_landing_shadow=always").ray_tracing_landing_shadow ==
                                 RenderConfig::kRtLandingShadowOff,
                         "the landing shadow by name (any case) or number; anything else keeps what it was");
        for (const unsigned mode : {RenderConfig::kRtLandingShadowOff, RenderConfig::kRtLandingShadowClassic,
                                    RenderConfig::kRtLandingShadowAirborne}) {
            static constexpr const char* kWritten[3] = {"ray_tracing_landing_shadow=off\n", "ray_tracing_landing_shadow=airborne\n",
                                                        "ray_tracing_landing_shadow=classic\n"};
            RenderConfig landing = galaxy::render::get_render_config();
            landing.ray_tracing_landing_shadow = mode;
            galaxy::render::set_render_config(landing);
            const bool saved = galaxy::render::save_render_config_to_file();
            std::string text;
            {
                std::ifstream file(root / "config.ini", std::ios::binary);
                text.assign(std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>());
            }
            landing.ray_tracing_landing_shadow = mode == RenderConfig::kRtLandingShadowOff ? RenderConfig::kRtLandingShadowClassic
                                                                                            : RenderConfig::kRtLandingShadowOff;
            galaxy::render::set_render_config(landing);
            galaxy::render::load_render_config_from_file();
            passed &= expect(saved && text.find(kWritten[mode]) != std::string::npos &&
                                 galaxy::render::get_render_config().ray_tracing_landing_shadow == mode,
                             "each landing shadow is written by name and read back");
        }
        // The denoiser Nebula no longer has: its name in any case, and its number, load as auto over whatever came before,
        // and the next save writes auto.
        for (const char* const old_choice : {"nrd", "NRD", "3"}) {
            const std::string line = std::string("ray_tracing_denoiser=built-in\nray_tracing_denoiser=") + old_choice + "\n";
            const RenderConfig read = load(line.c_str());
            galaxy::render::set_render_config(read);
            const bool saved = galaxy::render::save_render_config_to_file();
            std::ifstream file(root / "config.ini", std::ios::binary);
            const std::string text((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
            passed &= expect(read.ray_tracing_denoiser == RenderConfig::kRtDenoiserAuto && saved &&
                                 text.find("ray_tracing_denoiser=auto\n") != std::string::npos &&
                                 text.find("ray_tracing_denoiser=nrd") == std::string::npos,
                             "a removed denoiser in an old file loads as auto and is written back as auto");
        }
        {
            RenderConfig named = galaxy::render::get_render_config();
            named.ray_tracing_denoiser = RenderConfig::kRtDenoiserBuiltIn;
            galaxy::render::set_render_config(named);
            const bool saved = galaxy::render::save_render_config_to_file();
            std::string text;
            {
                std::ifstream file(root / "config.ini", std::ios::binary);
                text.assign(std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>());
            }
            named.ray_tracing_denoiser = RenderConfig::kRtDenoiserAuto;
            galaxy::render::set_render_config(named);
            galaxy::render::load_render_config_from_file();
            passed &= expect(saved && text.find("ray_tracing_denoiser=built-in\n") != std::string::npos &&
                                 text.find("ray_tracing_reconstruction=") == std::string::npos &&
                                 galaxy::render::get_render_config().ray_tracing_denoiser == RenderConfig::kRtDenoiserBuiltIn,
                             "the denoiser is written by name under its own key, and read back");
        }

        const galaxy::render::RenderConfig quality =
            load("texture_lod_bias=99\nanisotropic_filtering=99\nenhanced_mipmaps=1\n");
        passed &= expect(
            quality.texture_lod_bias == 8,
            "texture LOD bias is clamped to the supported range");
        passed &= expect(
            quality.anisotropic_filtering == 16,
            "anisotropic filtering is clamped to the supported range");

        std::filesystem::remove_all(root);
    }

    galaxy::render::RenderFeatureCaps caps{};
    caps.d3d12_device_created = true;
    caps.d3d_feature_level = 0xC100u;
    caps.adapter_vendor_id = 0x10DEu;
    caps.adapter_device_id = 0x2684u;
    caps.adapter_subsys_id = 0x12345678u;
    caps.adapter_revision = 0xA1u;
    caps.adapter_luid_low = 0x11223344u;
    caps.adapter_luid_high = 0x55667788u;
    std::snprintf(
        caps.adapter_description.data(),
        caps.adapter_description.size(),
        "Synthetic RTX Adapter");
    caps.streamline_bridge_built = false;
    caps.msaa = galaxy::render::make_render_feature_status(
        true,
        true,
        true,
        true,
        "scene target targets multisampled");
    caps.reflex = galaxy::render::make_render_feature_status(
        false,
        false,
        false,
        true,
        "Streamline Reflex integration is not built");
    caps.dlss_super_resolution = galaxy::render::make_render_feature_status(
        true,
        true,
        false,
        true,
        "available");
    caps.dlss_frame_generation = galaxy::render::make_render_feature_status(
        true,
        true,
        true,
        true,
        "available");
    galaxy::render::set_render_feature_caps(caps);

    const galaxy::render::RenderFeatureCaps readback =
        galaxy::render::get_render_feature_caps();
    passed &= expect(
        readback.d3d12_device_created &&
            readback.d3d_feature_level == 0xC100u &&
            readback.adapter_vendor_id == 0x10DEu &&
            readback.adapter_device_id == 0x2684u &&
            readback.adapter_subsys_id == 0x12345678u &&
            readback.adapter_revision == 0xA1u &&
            readback.adapter_luid_low == 0x11223344u &&
            readback.adapter_luid_high == 0x55667788u &&
            std::strcmp(
                readback.adapter_description.data(),
                "Synthetic RTX Adapter") == 0 &&
            readback.msaa.runtime_supported &&
            readback.msaa.implemented &&
            readback.msaa.renderer_ready &&
            readback.msaa.settings_exposed,
        "render feature caps preserve a feature's status");
    passed &= expect(
        std::strstr(readback.msaa.reason.data(), "multisampled") != nullptr,
        "render feature caps keep diagnostic reason text");
    passed &= expect(
            !readback.streamline_bridge_built &&
            !readback.streamline.implemented &&
            !readback.streamline.runtime_supported &&
            !readback.streamline.renderer_ready &&
            !readback.streamline.settings_exposed &&
            !readback.reflex.implemented &&
            !readback.reflex.runtime_supported &&
            !readback.reflex.renderer_ready &&
            !readback.reflex.settings_exposed,
        "render feature caps keep Streamline-dependent features hidden");
    passed &= expect(
        !readback.dlss_super_resolution.renderer_ready &&
            !readback.dlss_super_resolution.settings_exposed &&
            !readback.dlss_frame_generation.settings_exposed,
        "DLSS feature caps cannot be exposed without renderer/Streamline/Reflex gates");

    caps.adapter_description.fill('x');
    caps.msaa.reason.fill('x');
    caps.taa.reason.fill('x');
    caps.streamline.reason.fill('x');
    caps.reflex.reason.fill('x');
    caps.dlss_super_resolution.reason.fill('x');
    caps.dlss_frame_generation.reason.fill('x');
    galaxy::render::set_render_feature_caps(caps);
    const auto terminated = galaxy::render::get_render_feature_caps();
    passed &= expect(terminated.adapter_description.back() == '\0' &&
        terminated.msaa.reason.back() == '\0' && terminated.taa.reason.back() == '\0' &&
        terminated.streamline.reason.back() == '\0' &&
        terminated.reflex.reason.back() == '\0' && terminated.dlss_super_resolution.reason.back() == '\0' &&
        terminated.dlss_frame_generation.reason.back() == '\0',
        "direct capability strings are always terminated before UI snapshots");

    {
        // The first start: no config.ini; a saved file ends it.
        const std::filesystem::path root = galaxy::test_temp_path("galaxy_first_start_tests");
        std::filesystem::remove_all(root);
        const ScopedSettingsFolder config_folder(root);
        galaxy::render::set_render_config(galaxy::render::RenderConfig{});
        galaxy::render::load_render_config_from_file();
        passed &= expect(galaxy::render::render_config_first_start(), "no config.ini is the first start");
        passed &= expect(galaxy::render::save_render_config_to_file(), "the first start's settings save");
        galaxy::render::load_render_config_from_file();
        passed &= expect(!galaxy::render::render_config_first_start(), "a saved config.ini is no first start");
        std::filesystem::remove_all(root);
    }
    passed &= expect(galaxy::render::first_start_internal_height(true, 2400u) == 480u &&
                         galaxy::render::first_start_internal_height(true, 480u) == 0u &&
                         galaxy::render::first_start_internal_height(false, 2160u) == 1080u &&
                         galaxy::render::first_start_internal_height(false, 1080u) == 0u,
                     "the first start's table: 480 lines shared, 1080 dedicated, match display on outputs no taller");
    {
        // Brief AD point 3 (G10.8): the default 60 stays where it is even and turns to the display's own rate where a fixed
        // refresh cannot show it evenly; a rate the player set, a variable display and one not known yet stay.
        using galaxy::render::RefreshKind;
        using galaxy::render::even_first_frame_rate;
        bool even = true;
        for (const double hz : {60.0, 59.94, 120.0, 119.88, 180.0, 240.0, 360.0}) {
            even &= even_first_frame_rate(60.0f, hz, RefreshKind::kFixed) == 60.0f;
        }
        bool uneven = true;
        for (const double hz : {144.0, 165.0, 75.0, 50.0, 90.0, 100.0, 61.0, 170.0}) {
            uneven &= even_first_frame_rate(60.0f, hz, RefreshKind::kFixed) == 0.0f;
        }
        passed &= expect(even, "the default 60 stays on a fixed display of a whole number of refreshes a step");
        passed &= expect(uneven, "the default 60 turns to the display's rate on a fixed 144, 165, 75, 50, 90, 100, 61 and 170 Hz");
        passed &= expect(even_first_frame_rate(60.0f, 144.0, RefreshKind::kVariable) == 60.0f &&
                             even_first_frame_rate(60.0f, 144.0, RefreshKind::kUnknown) == 60.0f &&
                             even_first_frame_rate(60.0f, 0.0, RefreshKind::kFixed) == 60.0f,
                         "a variable display, one not known and no refresh leave the default");
        passed &= expect(even_first_frame_rate(30.0f, 144.0, RefreshKind::kFixed) == 30.0f &&
                             even_first_frame_rate(144.0f, 165.0, RefreshKind::kFixed) == 144.0f &&
                             even_first_frame_rate(0.0f, 144.0, RefreshKind::kFixed) == 0.0f &&
                             even_first_frame_rate(galaxy::render::kUnlimitedFrameRate, 144.0, RefreshKind::kFixed) ==
                                 galaxy::render::kUnlimitedFrameRate,
                         "a rate other than the default is never changed");
    }
    {
        // The window a first start measures against: settled, and a phone's turned.
        using galaxy::render::SettledSize;
        SettledSize size;
        const auto frames = [&size](unsigned width, unsigned height, unsigned count) {
            bool settled = false;
            for (unsigned i = 0; i < count; ++i) {
                settled = size.note(width, height);
            }
            return settled;
        };
        passed &= expect(!frames(853u, 480u, SettledSize::kSame - 1u), "a size a few frames old is not settled");
        passed &= expect(!frames(1080u, 2400u, SettledSize::kSame), "a phone still upright is not measured");
        passed &= expect(!frames(2400u, 1080u, 1u) && frames(2400u, 1080u, SettledSize::kSame - 1u), "turned and steady, it is");
        passed &= expect(!frames(2340u, 1080u, 1u) && !size.settled(), "a change of size starts the count again");
        passed &= expect(frames(1080u, 1920u, SettledSize::kUpright), "a window that stays taller than wide is the player's");
        passed &= expect(!frames(0u, 0u, 1000u), "no window is never settled");
        // The same phone: what its passing sizes would have been given, and what its own is.
        using galaxy::render::first_heights;
        passed &= expect(!first_heights(true, 480u).measures && first_heights(true, 480u).start == 0u,
                         "480 lines leave nothing to measure: the phone's first size must not be the one judged");
        passed &= expect(first_heights(true, 1080u).measures && first_heights(true, 1080u).start == 480u && first_heights(true, 1080u).other == 0u &&
                             first_heights(true, 1440u).other == 1080u && first_heights(false, 2160u).start == 1080u &&
                             first_heights(false, 2160u).other == 480u,
                         "the two heights timed");
        // The resolution the player chose stands: the render scale is a choice as the height and the upscaler are.
        using galaxy::render::RenderConfig;
        using galaxy::render::same_resolution;
        const RenderConfig plain{};
        RenderConfig scaled = plain, high = plain, enlarged = plain, other = plain;
        scaled.chosen.render_scale = 75u;
        high.internal_height = 720u;
        enlarged.chosen.upscaler = galaxy::render::UpscalerChoice::Fsr1;
        enlarged.upscaler = 1u;
        other.bloom = other.bloom == 0u ? 100u : 0u;
        passed &= expect(galaxy::render::resolution_unchosen(plain) && !galaxy::render::resolution_unchosen(scaled) &&
                             !galaxy::render::resolution_unchosen(high) && !galaxy::render::resolution_unchosen(enlarged),
                         "a render scale, a height or an upscaler of the player's is measured over by nothing");
        passed &= expect(same_resolution(plain, other) && !same_resolution(plain, scaled) && !same_resolution(plain, high) &&
                             !same_resolution(plain, enlarged),
                         "another resolution ends the measuring, another setting does not");
    }
    {
        // choose_even_rate, as RenderCore calls it each frame: what it sets and what it saves.
        using galaxy::render::EvenRate;
        using galaxy::render::RefreshKind;
        using galaxy::render::RenderConfig;
        const std::filesystem::path root = galaxy::test_temp_path("galaxy_even_rate_tests");
        constexpr std::int64_t kSecond = 1'000'000'000;
        struct Display {
            double hz;
            double even_hz;
            RefreshKind kind;
            bool takes;  // shows even_hz a second after it is asked
        };
        struct Outcome {
            float rate = 0.0f;
            bool saved = false, asked = false, asking = false, done = false;
        };
        const auto start = [&](float chosen_rate, bool first, const Display& display, bool measuring) {
            std::filesystem::remove_all(root);
            const ScopedSettingsFolder config_folder(root);
            RenderConfig cfg{};
            cfg.max_fps = chosen_rate;
            galaxy::render::set_render_config(cfg);
            EvenRate state;
            Outcome out;
            for (std::int64_t second = 0; second < 20 && !out.done; ++second) {
                const bool taken = out.asked && display.takes;
                // The display's kind is not known in the first two seconds.
                out.done = galaxy::render::choose_even_rate(
                    state,
                    {.first_start = first, .hz = taken ? display.even_hz : display.hz,
                     .kind = second < 2 ? RefreshKind::kUnknown : display.kind, .even_hz = display.even_hz, .now_ns = second * kSecond},
                    measuring, [](const RenderConfig& chosen) { galaxy::render::set_render_config(chosen); },
                    [] { (void)galaxy::render::save_render_config_to_file(); });
                out.asked |= state.asking();
            }
            out.asking = state.asking();
            out.rate = galaxy::render::get_render_config_chosen().max_fps;
            galaxy::render::load_render_config_from_file();
            out.saved = !galaxy::render::render_config_first_start();
            galaxy::render::set_render_config(RenderConfig{});
            return out;
        };
        const Outcome even = start(60.0f, true, {120.0, 60.0, RefreshKind::kFixed, true}, false);
        passed &= expect(even.done && even.rate == 60.0f && !even.asked && !even.saved, "an even display is asked for nothing");
        const Outcome taken = start(60.0f, true, {90.0, 60.0, RefreshKind::kFixed, true}, false);
        passed &= expect(taken.done && taken.rate == 60.0f && taken.asking && !taken.saved,
                         "a 90 Hz display that has 60 shows it, and the frame rate stays 60");
        const Outcome refused = start(60.0f, true, {90.0, 60.0, RefreshKind::kFixed, false}, false);
        passed &= expect(refused.done && refused.rate == 0.0f && refused.asked && !refused.asking && refused.saved,
                         "one that does not take it is asked no longer, and its own rate is set and saved");
        const Outcome alone = start(60.0f, true, {144.0, 0.0, RefreshKind::kFixed, false}, false);
        passed &= expect(alone.done && alone.rate == 0.0f && !alone.asked && alone.saved, "a display with no even rate: its own, as before");
        const Outcome measuring = start(60.0f, true, {144.0, 0.0, RefreshKind::kFixed, false}, true);
        passed &= expect(measuring.done && measuring.rate == 0.0f && !measuring.saved, "nothing is saved while a height is being timed");
        const Outcome later = start(60.0f, false, {90.0, 60.0, RefreshKind::kFixed, true}, false);
        passed &= expect(later.done && later.rate == 60.0f && later.asking && !later.saved, "a later start asks the display the same");
        const Outcome later_refused = start(60.0f, false, {90.0, 60.0, RefreshKind::kFixed, false}, false);
        passed &= expect(later_refused.done && later_refused.rate == 60.0f && !later_refused.asking && !later_refused.saved,
                         "and never changes the player's 60");
        const Outcome thirty = start(30.0f, true, {90.0, 60.0, RefreshKind::kFixed, true}, false);
        passed &= expect(thirty.done && thirty.rate == 30.0f && !thirty.asked, "a rate the player set asks for nothing");
        const Outcome varies = start(60.0f, true, {90.0, 60.0, RefreshKind::kVariable, true}, false);
        passed &= expect(varies.done && varies.rate == 60.0f && !varies.asked, "a display that varies asks for nothing");
        const Outcome unknown = start(60.0f, true, {90.0, 60.0, RefreshKind::kUnknown, true}, false);
        passed &= expect(!unknown.done && unknown.rate == 60.0f && !unknown.asked, "one not known yet is waited for");
        std::filesystem::remove_all(root);
    }
    {
        using galaxy::render::DrawDistance;
        const auto read = [](const char* text) { return galaxy::render::read_config_text(text, {}).render.draw_distance; };
        passed &= expect(read("") == DrawDistance::Auto && read("far_scenery_governor=1\n") == DrawDistance::Auto &&
                             read("far_scenery_governor=0\n") == DrawDistance::Unrestricted,
                         "2.0.1's far scenery governor: on is Auto, off is Unrestricted");
        passed &= expect(read("draw_distance=original\nfar_scenery_governor=0\n") == DrawDistance::Original &&
                             read("far_scenery_governor=1\ndraw_distance=unrestricted\n") == DrawDistance::Unrestricted,
                         "a file with both: draw_distance");
        galaxy::render::ConfigFile file{};
        file.render.draw_distance = DrawDistance::Original;
        const std::string written = galaxy::render::config_text(file);
        passed &= expect(written.find("draw_distance=original\n") != std::string::npos &&
                             written.find("far_scenery_governor=1\n") != std::string::npos &&
                             galaxy::render::read_config_text(written, {}).render.draw_distance == DrawDistance::Original,
                         "Original is kept, and 2.0.1 reads it as Auto");
        galaxy::render::RenderConfig short_view{};
        short_view.draw_distance = DrawDistance::Original;
        passed &= expect(galaxy::render::console_draw_distance(short_view), "Original ends the scenery where the console did");
        short_view.ray_tracing_enabled = true;
        passed &= expect(!galaxy::render::console_draw_distance(short_view), "with ray tracing the far scenery stays");
    }
    {
        galaxy::render::RenderConfig preset{};
        preset.upscaler = 2u;
        preset.aa_mode = 1u;
        preset.msaa_samples = 4u;
        preset.ambient_occlusion = true;
        preset.bloom = 150u;
        preset.enhanced_lighting = true;
        preset.max_fps = 144.0f;
        preset.chosen.present_mode = galaxy::render::PresentMode::Vsync;
        preset.curved_surfaces = true;
        preset.draw_distance = galaxy::render::DrawDistance::Unrestricted;
        galaxy::render::apply_performance_preset(preset);
        passed &= expect(preset.internal_height == 480u && preset.upscaler == 0u && preset.aa_mode == 0u && preset.msaa_samples == 1u &&
                             !preset.ambient_occlusion && preset.bloom == 0u && !preset.enhanced_lighting && !preset.per_pixel_lighting &&
                             preset.max_fps == 60.0f && preset.draw_distance == galaxy::render::DrawDistance::Original &&
                             !preset.curved_surfaces && preset.hud_resolution == galaxy::render::HudResolution::Internal && preset.dynamic_resolution && preset.frame_generation == 0u &&
                             !preset.hdr &&
                             preset.sharpness == 0u && preset.anisotropic_filtering == 1u,
                         "the performance preset turns every optional pass off at 480 lines and 60 pictures a second with "
                         "dynamic resolution, the console's draw distance and no curved surfaces");
        using galaxy::render::Extent;
        using galaxy::render::SceneExtents;
        const Extent output{1920u, 1080u};
        const auto hud_at_output = [&output](const galaxy::render::RenderConfig& cfg, Extent target, Extent scene) {
            return galaxy::render::render_hud_at_output(cfg, output, SceneExtents{target, scene});
        };
        passed &= expect(preset.chosen.render_scale == 100u && hud_at_output(preset, {853u, 480u}, {853u, 480u}),
                         "the performance preset's 2D layer has the output's size");
        galaxy::render::RenderConfig exact{};
        passed &= expect(hud_at_output(exact, {1280u, 720u}, {1280u, 720u}) && hud_at_output(exact, output, {960u, 540u}) &&
                             hud_at_output(exact, {3840u, 2160u}, {3840u, 2160u}) && hud_at_output(exact, output, {2880u, 1620u}) &&
                             !hud_at_output(exact, output, output) && !hud_at_output(exact, {3840u, 2160u}, output),
                         "a scene of another size than the output's has the 2D layer drawn over it at the output's, one of the output's "
                         "size has it in itself, whatever the internal resolution");
        exact.chosen.upscaler = galaxy::render::UpscalerChoice::Fsr1;
        galaxy::render::derive_engine_fields(exact, 0u);
        passed &= expect(!hud_at_output(exact, output, {960u, 540u}) && hud_at_output(exact, {1280u, 720u}, {640u, 360u}) &&
                             hud_at_output(exact, {3840u, 2160u}, {1920u, 1080u}),
                         "a scaler that enlarges the finished picture to the output takes the layer with it; one that makes another size "
                         "has it drawn over the output's picture");
        passed &= picture_sizes();
        {
            // HUD RESOLUTION (hud_extent): the size every renderer gives the 2D layer.
            using galaxy::render::hud_extent;
            const Extent lines480{853u, 480u};
            galaxy::render::RenderConfig shown{}, inside{};
            inside.hud_resolution = galaxy::render::HudResolution::Internal;
            passed &= expect(hud_extent(shown, output, lines480) == output && hud_extent(inside, output, lines480) == lines480 &&
                                 hud_extent(inside, output, output) == output &&
                                 hud_extent(inside, output, {3840u, 2160u}) == output,
                             "the 2D layer has the internal resolution's size only where that is chosen and smaller than the output");
            passed &= expect(hud_at_output(shown, lines480, lines480) &&
                                 !galaxy::render::render_hud_at_output(inside, lines480, SceneExtents{lines480, lines480}),
                             "a scene of the layer's size has the layer in itself, with no second pass");
            inside.chosen.upscaler = galaxy::render::UpscalerChoice::Fsr1;
            galaxy::render::derive_engine_fields(inside, 0u);
            passed &= expect(galaxy::render::render_hud_at_output(inside, lines480, SceneExtents{lines480, {640u, 360u}}),
                             "a smaller scene under a spatial upscaler is enlarged to the layer's size before the layer");
            inside.frame_generation = 2u;
            passed &= expect(hud_extent(inside, output, lines480) == output, "frame generation composes the layer at the output's size");
        }
        passed &= expect(preset.vsync_interval == 1u && preset.post_process,
                         "the performance preset keeps the present path and choices that are no pass");
    }
    {
        using galaxy::render::GpuTimeFit;
        // gpu ms = 2 + 4 a million pixels, sampled at 480 and 1080 lines of a 1920x1080 output.
        const double p480 = galaxy::render::scene_pixels(480u, 1920u, 1080u), p1080 = galaxy::render::scene_pixels(0u, 1920u, 1080u);
        const double pixels[] = {p480, p480, p1080, p1080};
        const double ms[] = {2.0 + 4e-6 * p480, 2.0 + 4e-6 * p480, 2.0 + 4e-6 * p1080, 2.0 + 4e-6 * p1080};
        const GpuTimeFit fit = galaxy::render::fit_gpu_time(pixels, ms, 4u);
        passed &= expect(fit.valid && std::fabs(fit.a_ms - 2.0) < 1e-9 && std::fabs(fit.b_ms_per_pixel - 4e-6) < 1e-12,
                         "the fit finds the line through its samples");
        passed &= expect(!galaxy::render::fit_gpu_time(pixels, ms, 2u).valid, "one pixel count fixes no fit");
        passed &= expect(p480 == 853.0 * 480.0 || p480 == 854.0 * 480.0, "480 lines of 16:9 are about 854 x 480 pixels");
        // A budget of 0.8 x 16.67 = 13.3 ms. 480 lines: 2 + 1.64 = 3.64 ms; 720: 2 + 3.69 = 5.69; 1080: 2 + 8.29 = 10.3.
        // x 2.5: 9.1, 14.2, 25.7, so 480; x 2: 7.3, 11.4, 20.6, so 720; x 1: all fit, so match display.
        const double budget = galaxy::render::kFitFrameShare * 1000.0 / 60.0;
        passed &= expect(galaxy::render::largest_fitting_height(fit, 1920u, 1080u, galaxy::render::kFitHeavyStage, budget) == 480u,
                         "a slow GPU's fit keeps 480 lines");
        passed &= expect(galaxy::render::largest_fitting_height(fit, 1920u, 1080u, 2.0, budget) == 720u &&
                             galaxy::render::largest_fitting_height(fit, 1920u, 1080u, 1.0, budget) == 0u,
                         "the largest offered height under the budget is chosen");
        GpuTimeFit fast = fit;
        fast.b_ms_per_pixel = 1e-7;
        passed &= expect(galaxy::render::largest_fitting_height(fast, 1920u, 1080u, galaxy::render::kFitHeavyStage, budget) == 0u,
                         "a fast GPU's fit matches the display");
        passed &= expect(galaxy::render::largest_fitting_height(GpuTimeFit{}, 1920u, 1080u, 1.0, budget) == 480u &&
                             galaxy::render::largest_fitting_height(fast, 854u, 480u, 1.0, budget) == 0u,
                         "no fit keeps 480 lines; an output of 480 lines matches the display");
        passed &= expect(galaxy::render::largest_fitting_height(fast, 1920u, 1080u, galaxy::render::kFitHeavyStage, budget, 2160u) == 2160u &&
                             galaxy::render::largest_fitting_height(fast, 1920u, 1080u, galaxy::render::kFitHeavyStage, budget, 1440u) == 1440u &&
                             galaxy::render::largest_fitting_height(fit, 1920u, 1080u, 1.0, budget, 2160u) == 0u,
                         "above the output only up to max_height, and only what fits");
    }

    {
        using galaxy::render::ResolutionGovernor;
        using galaxy::render::resolution_rectangle;
        passed &= expect(resolution_rectangle(1920u, 1080u, 16u) == std::pair{1920u, 1080u} &&
                             resolution_rectangle(1919u, 1081u, 16u) == std::pair{1919u, 1081u} &&
                             resolution_rectangle(1920u, 1080u, 12u) == std::pair{1440u, 810u} &&
                             resolution_rectangle(854u, 480u, 14u) == std::pair{747u, 420u} &&
                             resolution_rectangle(1920u, 1080u, 11u) == std::pair{1320u, 743u} &&
                             resolution_rectangle(1u, 1u, 8u) == std::pair{1u, 1u},
                         "a step's rectangle is the render size at 16/16 and n/16 of it rounded once otherwise");
        using galaxy::render::resolution_step_at_least;
        passed &= expect(resolution_step_at_least(16u) == 0u && resolution_step_at_least(12u) == 4u &&
                             resolution_step_at_least(1u) == 8u && resolution_step_at_least(17u) == 0u,
                         "the lowest step a floor allows");
        ResolutionGovernor governor;
        const double budget = 13.33;
        constexpr double at50 = 20.0;  // 50 pictures a second: exact sums, the picture counts decide
        bool held = true;
        for (unsigned f = 0; f < 200u; ++f) {
            held &= governor.update(10.0, budget, at50) == 16u;
        }
        passed &= expect(held, "a GPU inside 90 % of the budget keeps the whole render size");
        unsigned frames = 0u;
        while (governor.sixteenths() == 16u && frames < 100u) {
            (void)governor.update(20.0, budget, at50);
            ++frames;
        }
        // 20 ms at 256/256; 80 % of the budget is 10.66 ms: 12/16 would take 11.25 ms, 11/16 9.45 ms. So 11/16.
        passed &= expect(frames == ResolutionGovernor::kOverPictures && governor.sixteenths() == 11u,
                         "over the budget: down after three pictures and 50 ms, to the largest step that fits");
        // At 11/16 the scene takes 9.45 ms; 12/16 would take 11.25 ms, over 75 %: it stays.
        held = true;
        for (unsigned f = 0; f < 300u; ++f) {
            held &= governor.update(9.45, budget, at50) == 11u;
        }
        passed &= expect(held, "no step up while the next step would pass 75 % of the budget");
        // A lighter scene: 5 ms at 11/16 predicts 5.95 ms at 12/16: one step up after 60 pictures (1.2 s).
        frames = 0u;
        while (governor.sixteenths() == 11u && frames < 400u) {
            (void)governor.update(5.0, budget, at50);
            ++frames;
        }
        passed &= expect(governor.sixteenths() == 12u && frames == ResolutionGovernor::kRoomPictures,
                         "room for the next step: up one step after 60 pictures and 1 s");
        // The floor: a GPU far over the budget stops at 8/16.
        for (unsigned f = 0; f < 400u; ++f) {
            (void)governor.update(200.0, budget, at50);
        }
        passed &= expect(governor.sixteenths() == 8u, "never below half of each side");
        governor.reset();
        passed &= expect(governor.sixteenths() == 16u, "reset returns to the whole render size");
        held = true;
        for (unsigned f = 0; f < 50u; ++f) {
            held &= governor.update(0.0, budget, at50) == 16u;
        }
        passed &= expect(held, "no measurement moves nothing");

        // Thousands of pictures a second: every wait is a time too, so the step changes at the same pace.
        ResolutionGovernor fast;
        constexpr double at4000 = 0.25;
        unsigned pictures = 0u;
        while (fast.sixteenths() == 16u && pictures < 10000u) {
            (void)fast.update(20.0, budget, at4000);
            ++pictures;
        }
        // 800 settling pictures (0.2 s), then 200 over (50 ms).
        passed &= expect(pictures == 1000u && fast.sixteenths() == 11u,
                         "at 4,000 pictures a second the settle and the run over are 0.2 s and 50 ms");
        pictures = 0u;
        while (fast.sixteenths() == 11u && pictures < 10000u) {
            (void)fast.update(5.0, budget, at4000);
            ++pictures;
        }
        passed &= expect(pictures == 800u + 4000u && fast.sixteenths() == 12u,
                         "at 4,000 pictures a second a step up waits 0.2 s settling and 1 s of room");

        // An upscaler's floor: no step below it, and a step below it moves up at once.
        ResolutionGovernor floored;
        floored.set_floor(12u);
        for (unsigned f = 0; f < 400u; ++f) {
            (void)floored.update(200.0, budget, at50);
        }
        passed &= expect(floored.sixteenths() == 12u && floored.floor_sixteenths() == 12u, "never below the floor");
        floored.set_floor(14u);
        passed &= expect(floored.sixteenths() == 14u, "a higher floor lifts the step at once");
        floored.set_floor(8u);
        passed &= expect(floored.sixteenths() == 14u, "a lower floor leaves the step");
    }

    {
        // Dynamic resolution's step: one function on every renderer (DynamicResolution::picture_step), with the settings
        // and the switches each renderer gathers the same way (dynamic_resolution_live.h).
        using galaxy::render::DynamicResolution;
        using galaxy::render::FrameMap;
        using galaxy::render::ResolutionInputs;
        const FrameMap extent(2560u, 1600u);
        constexpr double kOverMs = 40.0;  // the scene pictures' GPU time, past any budget
        galaxy::render::RenderConfig cfg;
        cfg.dynamic_resolution = true;
        ResolutionInputs inputs;
        inputs.offered = true;
        inputs.refresh_hz = 60.0;
        inputs.picture_ms = 20.0;
        const auto steps = [&](DynamicResolution& resolution, unsigned pictures, double gpu_ms) {
            FrameMap rect;
            for (unsigned p = 0; p < pictures; ++p) {
                rect = resolution.picture_step(cfg, inputs, extent, 8u, gpu_ms, p, 0u);
            }
            return rect;
        };

        DynamicResolution not_offered;
        inputs.offered = false;
        passed &= expect(steps(not_offered, 200u, kOverMs) == extent && !not_offered.on(),
                         "a renderer that does not offer dynamic resolution draws the whole render size");
        inputs.walk_resolution = true;
        passed &= expect(steps(not_offered, 200u, 0.0) == extent, "nor walks its steps");
        inputs.walk_resolution = false;
        inputs.offered = true;

        DynamicResolution off;
        cfg.dynamic_resolution = false;
        passed &= expect(steps(off, 200u, kOverMs) == extent, "the setting off draws the whole render size");
        cfg.dynamic_resolution = true;

        // The far scenery governor off: every far object drawn, and the resolution alone answers to the budget (it moved
        // only once the detail had reached its deepest level, which a detail held at level 0 never does).
        cfg.draw_distance = galaxy::render::DrawDistance::Unrestricted;
        DynamicResolution alone;
        // 40 pictures of 20 ms: the governor's settling (20 pictures and 200 ms), then 3 over the budget.
        const FrameMap lowered = steps(alone, 40u, kOverMs);
        passed &= expect(alone.sixteenths() < 16u && lowered.width < extent.width && lowered.height < extent.height &&
                             alone.detail_level() == 0u,
                         "the far scenery governor off: the resolution alone follows a GPU over the budget");
        passed &= expect(steps(alone, 400u, 200.0).width == extent.width / 2u,
                         "and stops at the floor (8/16 of each side)");

        // The governor on: the detail is spent first, the resolution only once it is at its deepest level.
        cfg.draw_distance = galaxy::render::DrawDistance::Auto;
        DynamicResolution detail_first;
        bool resolution_waited = true;
        unsigned pictures = 0u;
        while (detail_first.sixteenths() == 16u && pictures < 5000u) {
            (void)detail_first.picture_step(cfg, inputs, extent, 8u, kOverMs, pictures++, 0u);
            resolution_waited &= detail_first.sixteenths() == 16u ||
                                 detail_first.detail_level() == galaxy::render::kDetailLevelCount - 1u;
        }
        passed &= expect(detail_first.sixteenths() < 16u && resolution_waited,
                         "the far scenery governor on: the detail first, then the resolution");

        // An unlimited rate: the arbiter's slot is what the GPU makes of it (2.0.0's own line: 0.44 ms of a 0.08 ms budget), so
        // it is no measure of a GPU with nothing to spare. The far scenery stays whole while the scene fits the display's
        // refresh; the resolution follows the arbiter as before; a scene too heavy for the refresh still thins it.
        cfg.max_fps = galaxy::render::kUnlimitedFrameRate;
        cfg.vsync_interval = 0u;
        galaxy::render::g_resolution_budget_ms.store(0.08);
        DynamicResolution unlimited;
        (void)steps(unlimited, 1500u, 0.44);
        passed &= expect(unlimited.detail_level() == 0u && unlimited.detail_changes() == 0u && unlimited.sixteenths() == 8u,
                         "an unlimited rate: all of the far scenery on a GPU far quicker than the display");
        DynamicResolution heavy;
        (void)steps(heavy, 1500u, kOverMs);
        passed &= expect(heavy.detail_level() == galaxy::render::kDetailLevelCount - 1u && heavy.sixteenths() == 8u,
                         "an unlimited rate: a scene too heavy for the display's refresh thins it");
        cfg.dynamic_resolution = false;
        DynamicResolution whole;
        (void)steps(whole, 1500u, 0.44);
        passed &= expect(whole.detail_level() == 0u && whole.sixteenths() == 16u,
                         "an unlimited rate, dynamic resolution off: all of the far scenery");
        cfg.dynamic_resolution = true;
        // A rate that was set is a promise: its slot is the budget of both.
        cfg.max_fps = 240.0f;
        galaxy::render::g_resolution_budget_ms.store(1000.0 / 240.0);
        DynamicResolution at240;
        (void)steps(at240, 1500u, 5.0);
        passed &= expect(at240.detail_level() == galaxy::render::kDetailLevelCount - 1u && at240.sixteenths() < 16u,
                         "a rate that was set: the arbiter's slot is the budget of the detail too");
        galaxy::render::g_resolution_budget_ms.store(0.0);
    }

    {
        // The diagnostics lines' windows (interval_bins.h): percentile edges of nanosecond samples in millisecond bins,
        // the last bin's edge the largest sample, nothing with no samples.
        using galaxy::render::IntervalBins;
        IntervalBins bins;
        passed &=
            expect(bins.upper_us(50u) == 0u && bins.percentile_bin(99u) == IntervalBins::kBins && bins.mean() == 0u,
                   "no samples: no percentile and no mean");
        for (unsigned i = 0; i < 90u; ++i) {
            bins.add(16'600'000u, 1'000'000u);  // 16.6 ms: bin 16
        }
        for (unsigned i = 0; i < 9u; ++i) {
            bins.add(33'300'000u, 1'000'000u);  // 33.3 ms: bin 33
        }
        bins.add(900'000'000u, 1'000'000u);  // 900 ms: past the last bin
        passed &= expect(bins.count == 100u && bins.upper_us(50u) == 17'000u && bins.upper_us(90u) == 17'000u &&
                             bins.upper_us(91u) == 34'000u && bins.upper_us(99u) == 34'000u,
                         "each percentile at its bin's upper edge, ranked by ceil(count * p / 100)");
        passed &= expect(bins.percentile_bin(100u) == IntervalBins::kBins - 1u && bins.upper_us(100u) == 900'000u &&
                             bins.largest == 900'000'000u,
                         "the last bin's edge is the largest sample");
        passed &= expect(bins.mean() == (90u * 16'600'000ull + 9u * 33'300'000ull + 900'000'000ull) / 100u,
                         "the mean of the window");
        bins.clear();
        passed &= expect(bins.count == 0u && bins.largest == 0u && bins.upper_us(95u) == 0u, "a cleared window is empty");
        IntervalBins whole;  // whole-unit samples: a bin's number is its samples' value
        whole.add(3u, 1u);
        whole.add(7u, 1u);
        passed &= expect(whole.percentile_bin(50u) == 3u && whole.percentile_bin(95u) == 7u,
                         "whole-unit samples land in the bin of their value");
    }

    {
        // A hand-edited or damaged config.ini (1E): every key with values out of range, of the wrong kind, overlong, with
        // a NUL or bytes of no text, and files of random bytes and pieces of lines. Every load ends with each setting
        // in its range, and what it saves reads back the same.
        using galaxy::render::RenderConfig;
        const auto root = galaxy::test_temp_path("galaxy_config_fuzz");
        const auto path = root / "config.ini";
        std::error_code ignored;
        std::filesystem::remove_all(root, ignored);
        std::filesystem::create_directories(root);
        const ScopedSettingsFolder settings(root);
        const auto in_range = [](const RenderConfig& c) {
            const bool rate = c.max_fps == 0.0f || c.max_fps == galaxy::render::kUnlimitedFrameRate ||
                              (std::isfinite(c.max_fps) && c.max_fps >= galaxy::render::kMinFrameRate);
            const auto terminated = [](const auto& text) { return text.back() == '\0'; };
            return c.vsync_interval <= 2u && rate && c.texture_lod_bias <= 8u && c.anisotropic_filtering >= 1u &&
                   c.anisotropic_filtering <= 16u && c.aa_mode <= 3u && c.smaa_quality <= 3u && c.upscaler <= 5u &&
                   c.frame_generation <= 5u && c.temporal_quality <= 5u && c.spatial_quality <= 5u &&
                   c.sharpness <= 100u && c.paper_white >= 80u && c.paper_white <= 500u &&
                   c.hdr_peak == galaxy::render::normalized_hdr_peak(c.hdr_peak) &&
                   c.hdr_black <= galaxy::render::kHdrBlackSteps && c.bloom <= galaxy::render::kMaxBloom &&
                   c.internal_height == galaxy::render::normalized_internal_height(c.internal_height) &&
                   c.texture_pack_budget_mb >= 64u && c.texture_pack_budget_mb <= 65536u && c.window_width >= 1u &&
                   c.window_width <= static_cast<unsigned>(std::numeric_limits<int>::max()) && c.window_height >= 1u &&
                   c.window_height <= static_cast<unsigned>(std::numeric_limits<int>::max()) &&
                   c.display_mode <= galaxy::render::kDisplayBorderless &&
                   c.aspect_mode < galaxy::render::kAspectModeCount && terminated(c.monitor) && terminated(c.gpu) &&
                   c.msaa_samples >= 1u && c.msaa_samples <= 8u && (c.msaa_samples & (c.msaa_samples - 1u)) == 0u;
        };
        const char* const keys[] = {
            "vsync_interval", "msaa_samples", "max_fps", "texture_lod_bias", "anisotropic_filtering",
            "per_pixel_lighting", "curved_surfaces", "enhanced_lighting", "ambient_occlusion", "ambient_occlusion_ssao",
            "wide_scene", "bloom", "post_process", "internal_height", "internal_resolution", "dynamic_resolution",
            "look", "render_scale", "rt_preset", "rt_denoiser", "reflex", "present_mode", "output_lines",
            "ray_tracing_enabled", "ray_tracing_quality", "ray_tracing_custom", "ray_tracing_sun", "ray_tracing_denoiser",
            "ray_tracing_reconstruction", "ray_tracing_landing_shadow", "hud_output_resolution", "hdr", "paper_white", "hdr_peak", "hdr_black", "ten_bit_output", "aa",
            "smaa_quality", "upscaler", "frame_generation", "temporal_quality", "spatial_quality", "sharpness",
            "texture_packs", "texture_pack_preload", "texture_dump", "texture_pack_budget_mb", "window_width",
            "window_height", "display_mode", "monitor", "gpu", "renderer", "aspect"};
        const std::string values[] = {
            "", "-1", "0", "1", "3", "7", "9", "65", "4294967295", "4294967296", "18446744073709551616",
            "99999999999999999999999999", "nan", "NaN", "inf", "-inf", "1e40", "-1e40", "0x10", "1.5", "0.0001", " 7 ",
            "true", "false", "TRUE", "unlimited", "Unlimited", "fullscreen", "metal", "ultra_performance",
            std::string(300u, '9'), std::string(9000u, 'a'), std::string("4\0" "9", 3u), "\x01\x02\x7f",
            "\xff\xfe\xfd", "\xef\xbb\xbf" "1", "=", "==1", "1;2", "#5"};
        const auto load_and_check = [&](const std::string& text, const char* what) {
            {
                std::ofstream file(path, std::ios::binary | std::ios::trunc);
                file.write(text.data(), static_cast<std::streamsize>(text.size()));
            }
            galaxy::render::set_render_config(RenderConfig{});
            galaxy::render::load_render_config_from_file();
            const RenderConfig loaded = galaxy::render::get_render_config();
            bool ok = in_range(loaded);
            ok = ok && galaxy::render::save_render_config_to_file();
            galaxy::render::set_render_config(RenderConfig{});
            galaxy::render::load_render_config_from_file();
            ok = ok && galaxy::render::get_render_config() == loaded;
            if (!ok) {
                std::cerr << "FAILED: config.ini fuzz (" << what << "): " << text.substr(0u, 120u) << '\n';
            }
            return ok;
        };
        bool fuzz_ok = true;
        for (const char* key : keys) {
            for (const std::string& value : values) {
                fuzz_ok &= load_and_check(std::string(key) + "=" + value + "\n", key);
                fuzz_ok &= load_and_check(std::string(key) + " = " + value, key);  // no end of line
            }
        }
        // Random files: pieces of real lines, separators and bytes of every value, cut anywhere.
        std::uint64_t seed = 0x6a09e667f3bcc909ull;
        const auto next = [&seed] {
            seed ^= seed << 13u;
            seed ^= seed >> 7u;
            seed ^= seed << 17u;
            return seed;
        };
        for (unsigned file = 0; file < 300u && fuzz_ok; ++file) {
            std::string text;
            const std::size_t pieces = 1u + next() % 60u;
            for (std::size_t i = 0; i < pieces; ++i) {
                switch (next() % 6u) {
                case 0: text += keys[next() % std::size(keys)]; break;
                case 1: text += values[next() % std::size(values)]; break;
                case 2: text += "="; break;
                case 3: text += (next() % 2u) != 0u ? "\n" : "\r\n"; break;
                case 4: text += static_cast<char>(next() & 0xffu); break;
                default: text += std::string(keys[next() % std::size(keys)]) + "=" + values[next() % std::size(values)] + "\n"; break;
                }
            }
            text.resize(next() % (text.size() + 1u));  // a file cut short
            fuzz_ok &= load_and_check(text, "random file");
        }
        passed &= expect(fuzz_ok, "every hand-edited or damaged config.ini loads in range and saves what it read");
        galaxy::render::set_render_config(RenderConfig{});
        std::filesystem::remove_all(root, ignored);
    }

    if (!passed) {
        return 1;
    }

    std::cout << "Render config feature gate tests passed\n";
    return 0;
}
