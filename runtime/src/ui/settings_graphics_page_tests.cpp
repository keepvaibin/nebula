#include "galaxy/ui/settings_graphics_page.h"

#if defined(_WINDOWS_) || defined(_INC_WINDOWS)
#error The shared graphics page must not include Windows.h
#endif

#include <algorithm>
#include <functional>
#include <iostream>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace {
class Host final : public galaxy::ui::GraphicsPageHost {
public:
    bool temporal = false;
    bool folders = true;
    bool clock_missing = false;
    bool missed = false;
    bool dynamic_offered = false;
    bool ray_tracing = false;
    bool reconstruction = false;  // DLSS Ray Reconstruction installed and supported
    bool nrd = false;             // the build holds NRD
    unsigned msaa_max = 8;
    const char* fsr3_needs = nullptr;
    unsigned refresh_hz = 144;
    mutable int opened = -1;
    galaxy::ui::GraphicsPageState query(const galaxy::ui::RenderConfig&) const override {
        galaxy::ui::GraphicsPageState state;
        state.upscalers = {0, 1, 5};
        if (fsr3_needs != nullptr) {
            state.upscalers.push_back(2);
            state.upscaler_needs[2] = fsr3_needs;
        }
        state.msaa_max_samples = msaa_max;
        state.render_percent = 50;
        state.frame_rates.refresh_hz = refresh_hz;
        state.frame_rates.display_clock_missing = clock_missing;
        state.target_missed = missed;
        state.dynamic_resolution_offered = dynamic_offered;
        state.ray_tracing_offered = ray_tracing;
        state.ray_reconstruction_offered = reconstruction;
        state.nrd_offered = nrd;
        state.temporal_upscaling = temporal;
        state.folders_open = folders;
        state.anti_aliasing_text = "ANTI-ALIASING: OFF";
        state.texture_packs = {7, 2, true, {}, {}};
        return state;
    }
    void open_folder(galaxy::ui::GraphicsFolder folder) const override { opened = static_cast<int>(folder); }
};
void check(bool value, const char* text) { if (!value) throw std::runtime_error(text); }
galaxy::ui::SettingsRow& row(std::vector<galaxy::ui::SettingsRow>& rows, const char* label) {
    const auto found = std::find_if(rows.begin(), rows.end(), [label](const auto& r) { return !r.heading && r.label == label; });
    if (found == rows.end()) throw std::runtime_error(label);
    return *found;
}
bool has(const std::vector<galaxy::ui::SettingsRow>& rows, const char* label) {
    return std::any_of(rows.begin(), rows.end(), [label](const auto& r) { return r.label == label; });
}
std::size_t at(const std::vector<galaxy::ui::SettingsRow>& rows, const char* label) {
    return static_cast<std::size_t>(std::find_if(rows.begin(), rows.end(), [label](const auto& r) { return r.label == label; }) -
                                    rows.begin());
}

// The page as the player reads it: each row's label and value.
std::vector<std::pair<std::string, std::string>> shown(const std::vector<galaxy::ui::SettingsRow>& rows) {
    std::vector<std::pair<std::string, std::string>> text;
    for (const auto& r : rows) {
        if (!r.heading) text.emplace_back(r.label, r.value);
    }
    return text;
}

void fail(const std::string& text) { throw std::runtime_error(text); }

// Every setting applies only with Apply: each row turned (both ways) or pressed on the page `base` shows that changes
// what the page shows is at least one change to apply, and Apply (take_render_draft over `base`) leaves the page as the
// draft showed it, with nothing left to apply. A row whose setting the count or the apply leaves out fails here.
void every_row_applies(const Host& host, const galaxy::ui::RenderConfig& base, const char* what) {
    using galaxy::ui::RenderConfig;
    const std::vector<galaxy::ui::SettingsRow> rows = galaxy::ui::graphics_page(base, host);
    const auto before = shown(rows);
    check(galaxy::ui::render_draft_changes(base, base) == 0u, "a draft as it is has nothing to apply");
    int turned = 0;
    for (const auto& r : rows) {
        std::vector<std::function<void(RenderConfig&)>> moves;
        if (r.change) {
            moves.push_back([&r](RenderConfig& draft) { r.change(draft, 1); });
            moves.push_back([&r](RenderConfig& draft) { r.change(draft, -1); });
        }
        for (unsigned b = 0; b < r.buttons.size() && r.press; ++b) {
            moves.push_back([&r, b](RenderConfig& draft) { r.press(draft, b); });
        }
        for (const auto& move : moves) {
            RenderConfig draft = base;
            move(draft);
            const auto after = shown(galaxy::ui::graphics_page(draft, host));
            if (after == before) continue;  // at its end, or an action (a folder opened): nothing to apply
            ++turned;
            if (galaxy::ui::render_draft_changes(draft, base) == 0u) {
                fail(std::string(what) + ": " + r.label + " changes the page but is no change to apply");
            }
            RenderConfig applied = base;
            galaxy::ui::take_render_draft(applied, draft);
            if (shown(galaxy::ui::graphics_page(applied, host)) != after) {
                fail(std::string(what) + ": " + r.label + " is not what Apply applies");
            }
            if (galaxy::ui::render_draft_changes(draft, applied) != 0u) {
                fail(std::string(what) + ": " + r.label + " is still a change after Apply");
            }
        }
    }
    if (turned == 0) fail(std::string(what) + ": no row turned");
}
}

int main() {
    try {
        Host host;
        galaxy::ui::RenderConfig config;
        config.upscaler = 0;
        config.texture_packs = true;
        config.max_fps = 60;
        auto rows = galaxy::ui::graphics_page(config, host);
        check(row(rows, "ANTI-ALIASING").value == "OFF", "anti-aliasing label");
        check(row(rows, "INTERNAL RESOLUTION").value == "MATCH DISPLAY", "default internal resolution follows output");
        check(!has(rows, "QUALITY MODE"), "upscaling off has no mode row");
        const std::size_t resolution_at = at(rows, "INTERNAL RESOLUTION");
        check(at(rows, "UPSCALING") + 1u == resolution_at, "the resolution row is under the upscaler row");
        row(rows, "INTERNAL RESOLUTION").change(config, 1);
        check(config.internal_height == 144u, "pixel height selection");
        check(row(rows, "  REPLACEMENTS").value == "7 TEXTURES", "texture summary");
        row(rows, "UPSCALING").change(config, 1);
        check(config.upscaler == 1, "upscaler action");
        row(rows, "INTERPOLATION").change(config, 1);
        check(config.frame_generation == 0 && config.max_fps == 0, "native interpolation action");
        {
            // G2.9, P-009: a frame generation saved on another renderer, on one that does not offer it (Direct3D 11, Metal):
            // the rows show what runs, Nebula's own frames at the saved target, and step from there.
            galaxy::ui::RenderConfig saved = config;
            saved.max_fps = 0.0f;
            for (const unsigned generation : {1u, 2u}) {
                saved.frame_generation = generation;
                auto shown = galaxy::ui::graphics_page(saved, host);
                check(row(shown, "INTERPOLATION").value == "NATIVE", "a frame generation not offered shows as what runs");
                check(has(shown, "TARGET FRAME RATE") && !has(shown, "FRAME RATE LIMIT"), "the target row of what runs");
                galaxy::ui::RenderConfig stepped = saved;
                row(shown, "INTERPOLATION").change(stepped, -1);
                check(stepped.frame_generation == 0u && stepped.max_fps == 60.0f, "the mode before native is off, generation cleared");
            }
            // A display no faster than the step: nothing between runs, so no interpolation row, and the limit row says 60.
            host.refresh_hz = 60;
            saved.frame_generation = 1u;
            auto sixty = galaxy::ui::graphics_page(saved, host);
            check(!has(sixty, "INTERPOLATION") && row(sixty, "FRAME RATE LIMIT").value == "60 FPS",
                  "at 60 Hz a saved frame generation or the display's rate shows the step's limit");
            saved.frame_generation = 0u;
            sixty = galaxy::ui::graphics_page(saved, host);
            check(!has(sixty, "INTERPOLATION") && row(sixty, "FRAME RATE LIMIT").value == "60 FPS",
                  "the display's rate at 60 Hz is the step's limit, not 30");
            host.refresh_hz = 144;
        }
        row(rows, "TEXTURE DUMPS FOLDER").press(config, 0);
        check(host.opened == static_cast<int>(galaxy::ui::GraphicsFolder::TextureDumps), "texture folder action");
        row(rows, "MOVIES FOLDER").press(config, 0);
        check(host.opened == static_cast<int>(galaxy::ui::GraphicsFolder::Movies), "movie folder action");

        // Native interpolation with no display clock to time its frames by (Linux before its clock runs, I-005): the
        // row says they are not synchronized; with a clock it says nothing more.
        rows = galaxy::ui::graphics_page(config, host);
        check(row(rows, "INTERPOLATION").value == "NATIVE", "native interpolation on a display clock");
        host.clock_missing = true;
        rows = galaxy::ui::graphics_page(config, host);
        check(row(rows, "INTERPOLATION").value == "NATIVE (NOT SYNCHRONIZED)",
              "native interpolation with no display clock is marked not synchronized");
        host.clock_missing = false;

        // A target missed for a sustained time (the picture arbiter, G2.5) is said under TARGET FRAME RATE with what to
        // change; the frame rate is not changed.
        check(row(rows, "TARGET FRAME RATE").help.rfind("SHOWING", 0) == 0, "a held target shows the frame rate");
        host.missed = true;
        rows = galaxy::ui::graphics_page(config, host);
        check(row(rows, "TARGET FRAME RATE").help == "FRAMES ARE LATE. LOWER THE TARGET FRAME RATE", "a missed target is said");
        host.dynamic_offered = true;
        config.dynamic_resolution = false;
        rows = galaxy::ui::graphics_page(config, host);
        check(row(rows, "TARGET FRAME RATE").help ==
                  "FRAMES ARE LATE. LOWER THE TARGET FRAME RATE OR TURN ON DYNAMIC RESOLUTION",
              "a missed target with dynamic resolution off names it");
        check(config.max_fps == 0, "a missed target changes no setting");
        // Each setting shows only where it acts (G2.9, P-042): dynamic resolution only where the renderer offers it.
        check(has(rows, "DYNAMIC RESOLUTION"), "dynamic resolution shown where the renderer offers it");
        host.missed = false;
        host.dynamic_offered = false;
        rows = galaxy::ui::graphics_page(config, host);
        check(!has(rows, "DYNAMIC RESOLUTION"), "no dynamic resolution row where the renderer does not offer it");

        // An upscaler on: its mode sets the resolution, the exact height is not offered beside it.
        rows = galaxy::ui::graphics_page(config, host);
        check(!has(rows, "INTERNAL RESOLUTION") && has(rows, "QUALITY MODE"), "one resolution row with an upscaler");
        // P-364: the hidden row is named where it is hidden, with the way back to it.
        check(row(rows, "UPSCALING").help.find("TURN UPSCALING OFF TO CHOOSE THE INTERNAL RESOLUTION") != std::string::npos,
              "the upscaling row's help names the internal resolution row and how to show it");
        check(at(rows, "QUALITY MODE") == resolution_at, "the mode row takes the resolution row's place");
        // A temporal upscaler antialiases itself: no anti-aliasing or MSAA rows.
        config.upscaler = 5;
        host.temporal = true;
        rows = galaxy::ui::graphics_page(config, host);
        check(has(rows, "SGSR 2 MODE") && !has(rows, "ANTI-ALIASING") && !has(rows, "MSAA"), "temporal upscaling rows");
        host.temporal = false;
        config.upscaler = 0;

        // A 60 Hz display offers no interpolation: no one-choice row. A platform that opens no folders: no folder rows.
        host.refresh_hz = 60;
        host.folders = false;
        config.max_fps = 60;
        rows = galaxy::ui::graphics_page(config, host);
        check(!has(rows, "INTERPOLATION") && has(rows, "FRAME RATE LIMIT"), "no one-choice interpolation row");
        check(!has(rows, "MOVIES FOLDER") && !has(rows, "MOVIES") && !has(rows, "TEXTURE DUMPS FOLDER"), "no folder rows");
        host.refresh_hz = 144;
        host.folders = true;

        config.aa_mode = 1u;
        rows = galaxy::ui::graphics_page(config, host);
        check(!has(rows, "RAY TRACING PRESET") && has(rows, "SMAA QUALITY") && has(rows, "MSAA") && has(rows, "LIGHTING") &&
                  has(rows, "AMBIENT OCCLUSION"),
              "no ray tracing row on a device that cannot trace; anti-aliasing, MSAA, lighting and occlusion are always offered");
        host.ray_tracing = true;
        config.ray_tracing_enabled = false;
        rows = galaxy::ui::graphics_page(config, host);
        check(row(rows, "RAY TRACING PRESET").value == "OFF" && at(rows, "RAY TRACING PRESET") == at(rows, "AMBIENT OCCLUSION") + 1u &&
                  !has(rows, "  SUN SHADOWS"),
              "a device that can trace offers the preset, off, after ambient occlusion, without its parts");
        row(rows, "RAY TRACING PRESET").change(config, 1);
        check(config.ray_tracing_enabled && !config.ray_tracing_custom && config.ray_tracing_quality == 0u, "the next preset is Low");
        rows = galaxy::ui::graphics_page(config, host);
        check(row(rows, "RAY TRACING PRESET").value == "LOW" && row(rows, "  SUN SHADOWS").value == "MEDIUM" &&
                  row(rows, "  FOG AND LIGHT BEAMS").value == "OFF" && row(rows, "  REFLECTIONS").value == "LOW",
              "Low shows its parts: the sun at medium, reflections low, no fog");
        check(!has(rows, "MSAA") && !has(rows, "AMBIENT OCCLUSION") && has(rows, "SMAA QUALITY"),
              "ray tracing on: no MSAA and no screen-space occlusion rows (the renderers take neither under it)");
        row(rows, "RAY TRACING PRESET").change(config, -1);
        row(rows, "RAY TRACING PRESET").change(config, -1);
        rows = galaxy::ui::graphics_page(config, host);
        check(!config.ray_tracing_enabled && row(rows, "RAY TRACING PRESET").value == "OFF" && !has(rows, "  SUN SHADOWS"),
              "back past Off stays Off (the menu's steps stop at their ends)");
        check(has(rows, "MSAA") && has(rows, "AMBIENT OCCLUSION"), "ray tracing off: MSAA and occlusion are offered again");
        for (int s = 0; s < 6; ++s) {
            row(rows, "RAY TRACING PRESET").change(config, 1);
        }
        rows = galaxy::ui::graphics_page(config, host);
        check(config.ray_tracing_enabled && config.ray_tracing_quality == 3u && row(rows, "RAY TRACING PRESET").value == "ULTRA" &&
                  row(rows, "  GLOBAL ILLUMINATION").value == "ULTRA",
              "up past Ultra stays Ultra, every part at ultra");
        // A part changed on its own: CUSTOM, the other parts as the preset had them.
        row(rows, "  GLOBAL ILLUMINATION").change(config, -1);
        rows = galaxy::ui::graphics_page(config, host);
        check(config.ray_tracing_custom && config.ray_tracing_levels[2] == 3u && config.ray_tracing_levels[3] == 4u &&
                  row(rows, "RAY TRACING PRESET").value == "CUSTOM" && row(rows, "  GLOBAL ILLUMINATION").value == "HIGH" &&
                  row(rows, "  REFLECTIONS").value == "ULTRA",
              "a part changed alone makes the preset custom and keeps the others' levels");
        row(rows, "RAY TRACING PRESET").change(config, 1);
        check(!config.ray_tracing_enabled && !config.ray_tracing_custom, "custom then forward: off");
        config.ray_tracing_custom = true;
        config.ray_tracing_enabled = true;
        rows = galaxy::ui::graphics_page(config, host);
        row(rows, "RAY TRACING PRESET").change(config, -1);
        check(config.ray_tracing_enabled && !config.ray_tracing_custom && config.ray_tracing_quality == 3u, "custom then back: Ultra");
        check(!has(rows, "  RAY RECONSTRUCTION"), "no reconstruction row without DLSS Ray Reconstruction");
        // The denoiser, under the six parts: AUTO and BUILT-IN on every device that traces; Ray Reconstruction and NRD
        // only where they run, in the order AUTO, RAY RECONSTRUCTION, NRD, BUILT-IN; a choice the device does not offer
        // shows what runs in its place and steps from there.
        rows = galaxy::ui::graphics_page(config, host);
        check(row(rows, "  DENOISER").value == "AUTO" && at(rows, "  DENOISER") == at(rows, "  FOG AND LIGHT BEAMS") + 1u,
              "the denoiser follows the six parts, AUTO by default");
        row(rows, "  DENOISER").change(config, 1);
        check(config.ray_tracing_denoiser == galaxy::ui::RenderConfig::kRtDenoiserBuiltIn,
              "with neither Ray Reconstruction nor NRD, AUTO steps to the game's own filters");
        rows = galaxy::ui::graphics_page(config, host);
        check(row(rows, "  DENOISER").value == "BUILT-IN", "BUILT-IN shows");
        row(rows, "  DENOISER").change(config, 1);
        check(config.ray_tracing_denoiser == galaxy::ui::RenderConfig::kRtDenoiserBuiltIn, "the last choice stays at the end");
        row(rows, "  DENOISER").change(config, -1);
        check(config.ray_tracing_denoiser == galaxy::ui::RenderConfig::kRtDenoiserAuto, "and steps back to AUTO");
        // The landing shadow, under the denoiser: OFF, AIRBORNE (by default), CLASSIC, clamped at both ends; only while
        // ray tracing runs (with it off the game's own shadow is drawn).
        {
            using galaxy::ui::RenderConfig;
            rows = galaxy::ui::graphics_page(config, host);
            check(row(rows, "  LANDING SHADOW").value == "AIRBORNE" &&
                      at(rows, "  LANDING SHADOW") == at(rows, "  DENOISER") + 1u &&
                      config.ray_tracing_landing_shadow == RenderConfig::kRtLandingShadowAirborne,
                  "the landing shadow follows the denoiser, AIRBORNE by default");
            row(rows, "  LANDING SHADOW").change(config, 1);
            rows = galaxy::ui::graphics_page(config, host);
            check(config.ray_tracing_landing_shadow == RenderConfig::kRtLandingShadowClassic &&
                      row(rows, "  LANDING SHADOW").value == "CLASSIC",
                  "a step forward: CLASSIC");
            row(rows, "  LANDING SHADOW").change(config, 1);
            check(config.ray_tracing_landing_shadow == RenderConfig::kRtLandingShadowClassic, "CLASSIC stays at the end");
            row(rows, "  LANDING SHADOW").change(config, -1);
            row(rows, "  LANDING SHADOW").change(config, -1);
            rows = galaxy::ui::graphics_page(config, host);
            check(config.ray_tracing_landing_shadow == RenderConfig::kRtLandingShadowOff && row(rows, "  LANDING SHADOW").value == "OFF",
                  "two steps back: OFF");
            row(rows, "  LANDING SHADOW").change(config, -1);
            check(config.ray_tracing_landing_shadow == RenderConfig::kRtLandingShadowOff, "OFF stays at the start");
            config.ray_tracing_landing_shadow = 7u;
            rows = galaxy::ui::graphics_page(config, host);
            row(rows, "  LANDING SHADOW").change(config, -1);
            check(row(rows, "  LANDING SHADOW").value == "CLASSIC" &&
                      config.ray_tracing_landing_shadow == RenderConfig::kRtLandingShadowAirborne,
                  "a number past the end shows CLASSIC and steps from there");
            row(rows, "RAY TRACING PRESET").change(config, -9);
            rows = galaxy::ui::graphics_page(config, host);
            check(!config.ray_tracing_enabled && !has(rows, "  LANDING SHADOW") && has(rows, "RAY TRACING PRESET"),
                  "ray tracing off: no landing shadow row");
            check(config.ray_tracing_landing_shadow == RenderConfig::kRtLandingShadowAirborne,
                  "turning ray tracing off keeps the landing shadow's choice");
            config.ray_tracing_enabled = true;
        }
        host.reconstruction = true;
        host.nrd = true;
        config.upscaler = 3u;
        unsigned order[4]{};
        for (unsigned& choice : order) {
            rows = galaxy::ui::graphics_page(config, host);
            row(rows, "  DENOISER").change(config, 1);
            choice = config.ray_tracing_denoiser;
        }
        check(order[0] == galaxy::ui::RenderConfig::kRtDenoiserDlss && order[1] == galaxy::ui::RenderConfig::kRtDenoiserNrd &&
                  order[2] == galaxy::ui::RenderConfig::kRtDenoiserBuiltIn && order[3] == galaxy::ui::RenderConfig::kRtDenoiserBuiltIn,
              "with both offered: AUTO, RAY RECONSTRUCTION, NRD, BUILT-IN, the end");
        config.ray_tracing_denoiser = galaxy::ui::RenderConfig::kRtDenoiserDlss;
        rows = galaxy::ui::graphics_page(config, host);
        check(row(rows, "  DENOISER").value == "RAY RECONSTRUCTION", "Ray Reconstruction with DLSS upscaling shows as it is");
        config.upscaler = 1u;
        rows = galaxy::ui::graphics_page(config, host);
        check(row(rows, "  DENOISER").value == "RAY RECONSTRUCTION (NEEDS DLSS)", "without DLSS upscaling it says it needs it");
        host.reconstruction = false;
        rows = galaxy::ui::graphics_page(config, host);
        check(row(rows, "  DENOISER").value == "BUILT-IN", "on a device without it, what runs in its place shows");
        row(rows, "  DENOISER").change(config, -1);
        check(config.ray_tracing_denoiser == galaxy::ui::RenderConfig::kRtDenoiserNrd, "and steps from there");
        host.nrd = false;
        config.ray_tracing_denoiser = galaxy::ui::RenderConfig::kRtDenoiserAuto;
        config.upscaler = 0u;
        config.ray_tracing_enabled = false;
        host.ray_tracing = false;
        // P-087: MSAA offers no more samples than the renderer's scene target takes, and shows the count that runs.
        host.msaa_max = 4;
        config.msaa_samples = 8;
        rows = galaxy::ui::graphics_page(config, host);
        check(row(rows, "MSAA").value == "4X", "a device that takes 4 samples shows the 4X that runs, not 8X");
        row(rows, "MSAA").change(config, 1);
        check(config.msaa_samples == 4, "no step past the device's most");
        row(rows, "MSAA").change(config, -1);
        check(config.msaa_samples == 2, "a step down");
        host.msaa_max = 1;
        rows = galaxy::ui::graphics_page(config, host);
        check(!has(rows, "MSAA"), "no multisampled scene target: no MSAA row");
        host.msaa_max = 8;
        config.msaa_samples = 1;
        // P-362: an upscaler the device cannot run is listed with its reason.
        host.fsr3_needs = "NEEDS NEWER GPU FEATURES";
        config.upscaler = 2;
        rows = galaxy::ui::graphics_page(config, host);
        check(row(rows, "UPSCALING").value == "FSR 3 (NEEDS NEWER GPU FEATURES)", "FSR 3 shown with what the device lacks");
        config.upscaler = 5;
        rows = galaxy::ui::graphics_page(config, host);
        row(rows, "UPSCALING").change(config, 1);
        check(config.upscaler == 2, "the listed upscaler can be chosen (it runs FSR 1 meanwhile)");
        host.fsr3_needs = nullptr;
        config.upscaler = 0;

        // The owner's playtest of m19b: the RAY TRACING page changed the draft but were no change to apply, so Apply stayed
        // dim, leaving asked nothing and config.ini kept ray_tracing_enabled=0. Each row is one change, Apply takes it.
        {
            using galaxy::ui::RenderConfig;
            using galaxy::ui::render_draft_changes;
            using galaxy::ui::take_render_draft;
            Host traced;
            traced.ray_tracing = true;
            traced.reconstruction = true;
            traced.nrd = true;
            RenderConfig live;
            live.upscaler = 3u;
            live.max_fps = 60;
            // Off to LOW: one change, applied as ray tracing on at Low.
            RenderConfig draft = live;
            auto page = galaxy::ui::graphics_page(draft, traced);
            row(page, "RAY TRACING PRESET").change(draft, 1);
            check(render_draft_changes(draft, live) == 1u, "RAY TRACING PRESET Off to Low: one change to apply");
            RenderConfig applied = live;
            take_render_draft(applied, draft);
            check(applied.ray_tracing_enabled && applied.ray_tracing_quality == 0u && !applied.ray_tracing_custom,
                  "Apply turns ray tracing on at Low");
            // From HIGH: a preset is one change, not one for each part it moves.
            live.ray_tracing_enabled = true;
            live.ray_tracing_quality = 2u;
            draft = live;
            page = galaxy::ui::graphics_page(draft, traced);
            row(page, "RAY TRACING PRESET").change(draft, 1);
            check(draft.ray_tracing_quality == 3u && render_draft_changes(draft, live) == 1u, "High to Ultra: one change");
            row(page, "RAY TRACING PRESET").change(draft, -1);
            check(render_draft_changes(draft, live) == 0u, "and back to High: nothing to apply");
            // Each part from the preset: one change each (the preset's CUSTOM is that part's change), applied as custom.
            static constexpr const char* kParts[6] = {"  SUN SHADOWS", "  LOCAL LIGHTS", "  GLOBAL ILLUMINATION",
                                                      "  REFLECTIONS", "  WATER, GLASS AND CRYSTALS", "  FOG AND LIGHT BEAMS"};
            for (unsigned p = 0; p < 6u; ++p) {
                draft = live;
                page = galaxy::ui::graphics_page(draft, traced);
                row(page, kParts[p]).change(draft, -1);
                if (render_draft_changes(draft, live) != 1u) fail(std::string(kParts[p]) + " stepped: not one change to apply");
                applied = live;
                take_render_draft(applied, draft);
                unsigned levels[6]{};
                applied.ray_tracing_running_levels(levels);
                if (!applied.ray_tracing_custom || levels[p] != 2u) fail(std::string(kParts[p]) + ": Apply does not take its level");
                if (render_draft_changes(draft, applied) != 0u) fail(std::string(kParts[p]) + ": still a change after Apply");
            }
            draft = live;
            page = galaxy::ui::graphics_page(draft, traced);
            row(page, "  SUN SHADOWS").change(draft, -1);
            page = galaxy::ui::graphics_page(draft, traced);
            row(page, "  REFLECTIONS").change(draft, 1);
            check(render_draft_changes(draft, live) == 2u, "two parts stepped: two changes");
            page = galaxy::ui::graphics_page(draft, traced);
            row(page, "  REFLECTIONS").change(draft, -1);
            page = galaxy::ui::graphics_page(draft, traced);
            row(page, "  SUN SHADOWS").change(draft, 1);
            check(draft.ray_tracing_custom && render_draft_changes(draft, live) == 1u,
                  "parts stepped back: CUSTOM with High's levels is the preset row's one change");
            // DENOISER and LANDING SHADOW: one change each, applied.
            draft = live;
            page = galaxy::ui::graphics_page(draft, traced);
            row(page, "  DENOISER").change(draft, 1);
            check(draft.ray_tracing_denoiser != live.ray_tracing_denoiser && render_draft_changes(draft, live) == 1u,
                  "DENOISER stepped: one change");
            applied = live;
            take_render_draft(applied, draft);
            check(applied.ray_tracing_denoiser == draft.ray_tracing_denoiser, "Apply takes the denoiser");
            draft = live;
            page = galaxy::ui::graphics_page(draft, traced);
            row(page, "  LANDING SHADOW").change(draft, 1);
            check(render_draft_changes(draft, live) == 1u, "LANDING SHADOW stepped: one change");
            applied = live;
            take_render_draft(applied, draft);
            check(applied.ray_tracing_landing_shadow == RenderConfig::kRtLandingShadowClassic, "Apply takes the landing shadow");
            // HIGH to OFF: one change, and Apply turns it off.
            draft = live;
            page = galaxy::ui::graphics_page(draft, traced);
            for (int s = 0; s < 3; ++s) row(page, "RAY TRACING PRESET").change(draft, -1);
            check(!draft.ray_tracing_enabled && render_draft_changes(draft, live) == 1u, "High to Off: one change");
            applied = live;
            take_render_draft(applied, draft);
            check(!applied.ray_tracing_enabled, "Apply turns ray tracing off");

            // Every row of the page, on pages of every shape: what it changes is a change to apply, and Apply takes it.
            Host plain;
            RenderConfig base;
            base.max_fps = 60;
            every_row_applies(plain, base, "defaults, no ray tracing");
            base.upscaler = 0u;
            base.aa_mode = 1u;
            base.ambient_occlusion = true;
            base.texture_packs = true;
            every_row_applies(plain, base, "upscaling off, SMAA, occlusion, texture packs");
            base.ambient_occlusion_ssao = true;
            base.texture_pack_preload = true;
            base.per_pixel_lighting = true;
            base.enhanced_lighting = true;
            plain.dynamic_offered = true;
            every_row_applies(plain, base, "SSAO, preload, enhanced lighting, dynamic resolution");
            Host temporal;
            temporal.temporal = true;
            RenderConfig upscaled;
            upscaled.upscaler = 5u;
            upscaled.max_fps = 0.0f;
            every_row_applies(temporal, upscaled, "a temporal upscaler, interpolation");
            RenderConfig rt;
            rt.max_fps = 60;
            every_row_applies(traced, rt, "ray tracing offered, off");
            rt.ray_tracing_enabled = true;
            for (unsigned quality = 0; quality < 4u; ++quality) {
                rt.ray_tracing_quality = quality;
                every_row_applies(traced, rt, "ray tracing at a preset");
            }
            rt.ray_tracing_custom = true;
            const unsigned custom[6] = {0u, 1u, 2u, 3u, 4u, 2u};
            for (unsigned p = 0; p < 6u; ++p) rt.ray_tracing_levels[p] = custom[p];
            rt.ray_tracing_landing_shadow = RenderConfig::kRtLandingShadowOff;
            every_row_applies(traced, rt, "ray tracing custom, landing shadow off");
            rt.upscaler = 3u;
            rt.ray_tracing_denoiser = RenderConfig::kRtDenoiserDlss;
            every_row_applies(traced, rt, "ray tracing with DLSS and Ray Reconstruction");
        }
        std::cout << "graphics page: passed\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
