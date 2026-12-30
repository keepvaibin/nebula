// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The settings menu and HOME Menu on every platform: their state, keys and what they show. The window's own side is the
// interface in host_window.h (host_window_win32.cpp, the SDL host).

#include "galaxy/render/xr_bridge.h"
#include "galaxy/input/device_motion.h"
#include "galaxy/benchmark.h"
#include "galaxy/content_viewport.h"
#include "galaxy/desktop_window.h"
#include "galaxy/discord_presence.h"
#include "galaxy/render/present_clock.h"
#include "galaxy/render/device_memory.h"
#include "galaxy/render/host_window.h"
#include "galaxy/ui/benchmark_menu.h"
#include "galaxy/ui/device_sign.h"
#include "galaxy/ui/hdr_calibration.h"
#include "galaxy/ui/log_groups.h"
#include "galaxy/ui/rich_text.h"
#include "galaxy/launch_args.h"
#include "galaxy/virtual_keys.h"
#include "galaxy/path_text.h"
#include "galaxy/picked_files.h"
#include "galaxy/ui/settings_save_model.h"
#include "galaxy/ui/settings_threads.h"
#include "galaxy/ui/background_writers.h"
#include "galaxy/windows_power.h"
#include "galaxy/controller_hid.h"

#include "galaxy/render/display_modes.h"
#include "galaxy/render/os_hdr.h"
#include "galaxy/render/galaxy_select.h"
#include "galaxy/render/post_process_settings.h"
#include "galaxy/render/render_config.h"
#include "galaxy/render/rt/rt_denoiser.h"
#include "galaxy/render/rt/rt_stage.h"
#include "galaxy/render/renderer_choice.h"
#include "galaxy/render/renderer_common.h"
#include "galaxy/render/screenshot.h"
#include "galaxy/platform_paths.h"
#include <nebula_game_api.h>
#if defined(_WIN32)
#include "galaxy/render/renderer_check.h"
#endif
#if defined(__APPLE__)
#include <TargetConditionals.h>
#endif
// A phone or a tablet (Android, an iPhone or an iPad): the on-screen controls and their input mode, the touch
// prompts, the system's full screen window alone.
#if defined(__ANDROID__) || (defined(__APPLE__) && TARGET_OS_IPHONE)
#define NEBULA_SETTINGS_PHONE 1
#endif
#include "galaxy/render/texture_pack.h"
#include "galaxy/render_api.h"
#include "nebula_color_wheel.h"
#include "galaxy/mii_import.h"
#include "galaxy/guarded_steps.h"
#include "galaxy/ui/background_read.h"
#include "galaxy/mod_fetch.h"
#include "galaxy/mod_import.h"
#include "galaxy/mod_link.h"
#include "galaxy/mod_consent.h"
#include "galaxy/luma_mods_service.h"
#include "galaxy/mod_log.h"
#include "galaxy/launch_payload.h"
#include "galaxy/mod_screens.h"
#include "galaxy/mod_stack.h"
#include "galaxy/luma_fs_service.h"
#include "galaxy/input/key_positions.h"
#include "galaxy/input/mod_actions.h"
#include "galaxy/luma.h"
#include "galaxy/mods.h"
#include "galaxy/game_paths.h"
#include "galaxy/native_settings_pad.h"
#include "galaxy/nrd_library.h"
#include "galaxy/platform_time.h"
#include "galaxy/runtime_settings.h"
#include "galaxy/wiimote_link.h"
#include "galaxy/speaker_law.h"
#include "galaxy/ui/home_menu_model.h"
#include "galaxy/ui/launcher.h"
#include "galaxy/ui/launcher_model.h"
#include "galaxy/ui/menu_steps.h"
#include "galaxy/ui/card_grid.h"
#include "galaxy/ui/settings_lock.h"
#include "galaxy/ui/sentences.h"
#include "galaxy/ui/controls_rows.h"
#include "galaxy/input/impulses.h"
#include "galaxy/ui/graphics_rules.h"
#include "galaxy/ui/settings_model.h"
#include "galaxy/ui/settings_transaction.h"
#include "galaxy/ui/settings_graphics_page.h"
#include "galaxy/ui/upscaler_start.h"
#include "galaxy/ui/settings_access_page.h"
#include "galaxy/ui/settings_general_page.h"
#include "galaxy/ui/settings_retro_page.h"
#include "galaxy/retro_achievements.h"
#include "galaxy/ui/menu_keys.h"
#include "galaxy/ui/settings_diff.h"
#include "galaxy/ui/settings_display_page.h"
#include "galaxy/ui/settings_advanced_page.h"
#include "galaxy/ui/settings_system_page.h"
#include "galaxy/ui/settings_tabs.h"
#include "galaxy/mod_support.h"
#include "galaxy/achievements.h"
#include "galaxy/recomp_achievements.h"
#include "galaxy/host_extension.h"
#include "galaxy/luma_capture_service.h"
#include "galaxy/stats.h"
#include "galaxy/save_transfer.h"
#if defined(NEBULA_UPDATE_CHECK)
#include "galaxy/update.h"
#include "galaxy/vendor_download.h"
#endif

#include <luma_services.h>

#include <algorithm>
#include <cctype>
#include <array>
#include <atomic>
#include <bit>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <condition_variable>
#include <map>
#include <exception>
#include <functional>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <ctime>
#include <cstdlib>
#include <cstring>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <future>
#include <iostream>
#include <iterator>
#include <limits>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <thread>
#include <tuple>
#include <string>
#include <utility>
#include <vector>

namespace galaxy::render {

namespace host_window {

std::atomic<double> measured_present_hz{0.0};
std::atomic<double> measured_shown_hz{0.0};
void note_present_rate(const PresentRate& rate) noexcept {
    measured_present_hz.store(rate.presents_hz(), std::memory_order_relaxed);
    measured_shown_hz.store(rate.shown_hz(), std::memory_order_relaxed);
    // One line where frame generation starts, stops or shows another number of pictures a present.
    static long told = 1;
    const long times = rate.presents_hz() > 0.0 ? std::lround(rate.shown_hz() / rate.presents_hz()) : 1;
    if (std::exchange(told, times) != times) {
        std::fprintf(stderr, "[frame-generation] %.1f presents, %.1f pictures a second on the screen\n", rate.presents_hz(), rate.shown_hz());
    }
}
std::atomic<std::int32_t> pointer_wheel{0};
std::atomic<float> mod_mouse_x{0.0f};
std::atomic<float> mod_mouse_y{0.0f};
std::atomic<std::uint32_t> mod_mouse_buttons{0u};
std::atomic<bool> mod_mouse_over{false};
std::atomic<bool> mod_mouse_seen{false};
std::atomic<std::int32_t> mod_wheel{0};

void mod_mouse_button(unsigned bit, bool down) noexcept {
    if (bit > 4u) {
        return;
    }
    if (down) {
        mod_mouse_buttons.fetch_or(1u << bit, std::memory_order_relaxed);
    } else {
        mod_mouse_buttons.fetch_and(~(1u << bit), std::memory_order_relaxed);
    }
    mod_mouse_seen.store(true, std::memory_order_relaxed);
}

void mod_mouse_at(float x, float y, bool over) noexcept {
    mod_mouse_x.store(x, std::memory_order_relaxed);
    mod_mouse_y.store(y, std::memory_order_relaxed);
    mod_mouse_over.store(over, std::memory_order_relaxed);
    mod_mouse_seen.store(true, std::memory_order_relaxed);
}
// The session's GPU is an NVIDIA RTX (RendererD3D12::initialize): DLSS can be offered.
std::atomic<bool> rtx_adapter{false};

}  // namespace host_window

using host_window::flush_native_settings_if_dirty;
using host_window::watch_render_config_file;
using host_window::hidden_window_mode_enabled;

namespace {

#if defined(GALAXY_WITH_STREAMLINE) || defined(GALAXY_STREAMLINE_VK)
constexpr bool kStreamlineBuilt = true;
#else
constexpr bool kStreamlineBuilt = false;
#endif

// DLSS offered before it is installed (defined below).
bool dlss_offered();
bool dlss_installed_now();
bool xess_offered();
bool xess_installed_now();
bool vendor_prompting();
// A save import is being written: the menu stays open (ui::saves_step_holds_menu; defined below).
bool saves_import_holds_menu();
unsigned vendor_upscaler();
bool frame_generation_offered();
bool rr_download_offered();
bool dlss_frames_download_offered();
bool dlss_downloaded_now();
void hold_back_vendor_upscaler(RenderConfig& next, const RenderConfig& now);
void ask_dlss_part_download(const RenderConfig& next, const RenderConfig& now);
void ask_vendor_restart(const RenderConfig& applied);
bool hold_for_denoiser();
void ask_denoiser_restart(const RenderConfig& applied, const RenderConfig& before);
void ask_missing_denoiser();
bool dlss_prompt_key(std::uintptr_t key, bool was_down);
bool restart_ask_key(std::uintptr_t key, bool was_down);
bool mod_question_key(std::uintptr_t key, bool was_down);
bool mod_question_up();
void close_retro_phone();
bool retro_phone_key(std::uintptr_t key, bool was_down);
extern std::atomic<bool> s_retro_phone;
extern std::atomic<bool> s_retro_ask_sign_out;
bool mods_page_key(std::uintptr_t key, bool accept, bool was_down);
// The MODS page's screen of its own, in the order mods_page_rows picks them (ui::SettingsScreen's Mod ones); None: the
// lists, or another page.
ui::SettingsScreen mods_screen();
// What is up over the page (ui/settings_lock.h): a window (a question, a binding or a text waiting, the calibration, the
// benchmark's window) or a screen of its own (a MODS screen, a save import). While one is (settings_subflow_locked), no
// page is turned, F1 never closes the menu past it, and Enter and Backspace never apply or undo the page's changes
// behind it (defined below).
ui::SettingsFlow settings_flow();
bool settings_window_up();
bool settings_subflow_locked();
void cancel_saves_import();
void cancel_screen(ui::SettingsScreen screen);
ui::SettingsKey settings_key_of(std::uintptr_t key, bool accept);
void close_mod_options(const RenderConfig& render);
void close_import_page(const RenderConfig& render);
std::vector<std::string> license_pages(const std::string& text, std::size_t first_page_taken = 0u);
void open_log_entry(std::size_t at);
void open_text_page(const std::string& id, const std::string& text);
void revert_mods_draft();
void revert_mod_settings(const std::string& id);
std::string mod_settings_open_pending();
std::vector<ui::SettingChange> mod_settings_changes(const std::string& id);
void back_from_mod_screen();
bool mod_settings_shown();
bool card_grid_key(std::uintptr_t key, bool accept, bool was_down);
bool hold_for_consent();
void dlss_dismiss_prompt();
void poll_dlss_download();
std::string dlss_footer(std::uint64_t now_ms, bool& error);
NativeSettingsStatus dlss_status(std::uint64_t now_ms);

// Settings pages built from rows (DISPLAY, GRAPHICS, GAME, MODS, SYSTEM: settings_page): a label, the
// value for the draft, how left/right change the draft (none: the row is fixed) and a help line; a
// heading starts a section and is never selected. CONTROLS and AUDIO keep their own rows.
using ui::SettingsRow;
std::vector<std::pair<std::size_t, std::string>> changed_mod_rows_locked(const galaxy::mods::ModInfo& draft,
                                                                         const std::vector<SettingsRow>& rows);
using ui::button_row;
std::vector<SettingsRow> settings_page(unsigned tab, const RenderConfig& draft, const RuntimeSettings& runtime,
                                       const RenderFeatureCaps& caps);
bool settings_page_tab(unsigned tab) { return tab != 2u && tab != 3u; }
bool selected_row_takes_a_key(unsigned tab);

// The temporal upscaler this configuration runs here, FSR 3.1 where it stands in for DLSS or XeSS (ui::temporal_upscaler_runs);
// once the renderer spoke of this setting, the one that does run (upscaler_status.h).
unsigned temporal_upscaler(const RenderConfig& render) {
    const host_window::UpscalerCaps caps = host_window::upscaler_caps();
    const auto [start, seen] = ui::upscaler_start(render::upscaler_status(), render.upscaler);
    return ui::temporal_upscaler_now(ui::temporal_upscaler_runs(render.upscaler, sgsr2_available(), metalfx_temporal_available(),
                                                                fsr3_available(), caps.dlss, caps.xess),
                                     start, seen);
}

// Why an upscaler this build holds cannot run on the device (P-362): FSR 3 and MetalFX by the renderer's device
// (render::upscaler_needs), DLSS where the build holds Streamline and the GPU, now known, is no NVIDIA RTX. Null where
// it runs or the build lacks it.
const char* upscaler_needs(unsigned upscaler) {
    if (upscaler == 3u) {
        const bool adapter_known = get_render_feature_caps().adapter_description[0] != '\0';
        return kStreamlineBuilt && adapter_known && !host_window::upscaler_caps().dlss && !dlss_offered() &&
                       !host_window::rtx_adapter.load(std::memory_order_relaxed)
                   ? "NEEDS AN NVIDIA RTX GPU"
                   : nullptr;
    }
    return render::upscaler_needs(upscaler);
}

// The upscaler choices this runtime and machine offer, in menu order; one the build holds and the device cannot run is
// listed with its reason (upscaler_needs), chosen, it runs FSR 1 like any upscaler that cannot start.
std::vector<unsigned> available_upscalers() {
    std::vector<unsigned> choices{0u, 1u};
    if (metalfx_available() || upscaler_needs(6u) != nullptr) choices.push_back(6u);
    if (sgsr2_available()) choices.push_back(5u);
    if (fsr3_available() || upscaler_needs(2u) != nullptr) choices.push_back(2u);
    if (host_window::upscaler_caps().dlss || dlss_offered() || upscaler_needs(3u) != nullptr) choices.push_back(3u);
    if (host_window::upscaler_caps().xess || xess_offered()) choices.push_back(4u);
    return choices;
}

// The fraction of the internal resolution the scene renders at: the render scale, whatever enlarges it. DLSS's mode has a
// narrowest render width for the size it makes, which is the internal resolution's and never the window's.
float upscaler_render_fraction(const RenderConfig& render, Extent target) {
    const unsigned temporal = temporal_upscaler(render);
    const unsigned engine = ui::render_scale_engine(render.upscaler, temporal);
    float fraction = render_scale_fraction(render_scale_run(render.chosen.render_scale, engine, render.chosen.dlaa));
    if (temporal == 3u && target.first != 0u) {
        const unsigned narrowest = host_window::dlss_min_width(render.temporal_quality, target.first, target.second);
        fraction = std::min(std::max(fraction, static_cast<float>(narrowest) / static_cast<float>(target.first)), 1.0f);
    }
    return fraction;
}

SceneExtents scene_extents(const RenderConfig& render, Extent output, unsigned largest) {
    SceneExtents sizes;
    sizes.target = internal_extent(output.first, output.second, render.internal_height, largest);
    sizes.scene = scaled_extent(sizes.target, upscaler_render_fraction(render, sizes.target), largest);
    return sizes;
}

// What this device and this build run, each named with its reason when it does not (ui/graphics_rules.h).
ui::Capabilities graphics_capabilities() {
    const host_window::UpscalerCaps& window = host_window::upscaler_caps();
    const RenderFeatureCaps caps = get_render_feature_caps();
    const auto offer = [](bool runs, const char* why) { return ui::Offer{runs, runs ? nullptr : why}; };
    const auto upscaler = [](unsigned engine, bool runs) { return ui::Offer{runs, runs ? nullptr : upscaler_needs(engine)}; };
    const bool rtx = host_window::rtx_adapter.load(std::memory_order_relaxed);
    const bool d3d11 = running_renderer() == RendererKind::kD3D11;
    constexpr bool built_in_denoiser = galaxy::nrd_package() != nullptr;
#if defined(__APPLE__)
    const bool metalfx_denoiser = rt::metalfx_denoised_scaler_available();
#else
    constexpr bool metalfx_denoiser = false;
#endif
    return {
        .enhanced = {true, nullptr},  // the core every renderer shares lights it
        .ray_traced = ui::ray_traced_offer(ray_tracing_offered(), d3d11 ? "NEEDS DIRECT3D 12 OR VULKAN" : "NEEDS A GRAPHICS CARD THAT TRACES RAYS",
                                           built_in_denoiser, metalfx_denoiser),
        .upscalers = {ui::Offer{true, nullptr}, ui::Offer{true, nullptr}, upscaler(2u, fsr3_available()), upscaler(3u, window.dlss),
                      upscaler(4u, window.xess), upscaler(5u, sgsr2_available()), upscaler(6u, metalfx_available())},
        .ray_reconstruction = offer(window.dlss_rr, rtx ? "NEEDS ITS DLSS FILES" : "NEEDS AN NVIDIA RTX GPU"),
        .dlss_frames = offer(frame_generation_offered(), rtx ? "NEEDS ITS DLSS FILES" : "NEEDS AN NVIDIA RTX GPU"),
        .fsr_frames = offer(window.fsr_frame_generation, "NOT WITH THIS RENDERER"),
        // NVIDIA's Reflex, else the adapter's own vendor's low latency (AMD Anti-Lag 2, Intel XeLL).
        .reflex = offer(caps.reflex.settings_exposed || caps.low_latency.settings_exposed, "NEEDS AN NVIDIA GPU"),
        .present_fast = offer(caps.present_fast.settings_exposed, "NOT ON THIS DISPLAY"),
        .latency_vendor = caps.reflex.settings_exposed ? std::uint8_t{0} : caps.low_latency_vendor,
        .built_in_denoiser = built_in_denoiser,
        .metalfx_denoiser = metalfx_denoiser,
    };
}

std::string native_settings_row_text(
    unsigned tab, unsigned row,
    const RenderConfig& render, const RuntimeSettings& runtime,
    const RenderFeatureCaps& caps);

std::recursive_mutex s_native_settings_mutex;

std::atomic<bool> s_native_settings_visible{false};
galaxy::ui::HomeMenuModel s_home_menu;
bool handle_home_menu_key(std::uintptr_t key, bool was_down) {
    using galaxy::ui::HomeAction;
    HomeAction action = HomeAction::Ignore;
    switch (key) {
    case VK_UP:
    case VK_LEFT: action = HomeAction::Previous; break;
    case VK_DOWN:
    case VK_RIGHT: action = HomeAction::Next; break;
    case VK_RETURN:
    case VK_SPACE:
    case galaxy::input::settings_pad::kKeyAccept: action = HomeAction::Accept; break;
    case VK_ESCAPE:
    case VK_BACK: action = HomeAction::Back; break;
    case VK_HOME: action = HomeAction::Close; break;
    default:
        // The key that opened it (the keyboard's HOME binding) closes it; a held key's repeats do nothing (key()).
        if (galaxy::host::key_opens_home(key)) action = HomeAction::Close;
        break;
    }
    s_home_menu.key(action, was_down);
    return true;
}
// Every setting the menu changes, from a changed row to the files (ui/settings_transaction.h): one draft, one count, one
// Apply, one Undo. The rows edit the parts of its draft named here; nothing runs and nothing is written before Apply. A
// display change (monitor, mode, resolution) stays only when it is kept within kDisplayConfirmMs. All guarded by
// s_native_settings_mutex.
ui::SettingsTransaction s_transaction;
RenderConfig& s_settings_draft = s_transaction.draft().config.render;
RuntimeSettings& s_runtime_draft = s_transaction.draft().runtime;

bool write_settings_files();
bool write_render_config();
// After the transaction: its thread, which writes the transaction's files, ends first.
ui::SettingsSaveModel s_settings_save{
    write_settings_files, write_render_config,
    [] { std::cerr << "[settings] save failed; kept for retry\n"; },
    [] { galaxy::host::name_current_thread(L"Nebula Settings Save"); }};
std::atomic<unsigned> s_native_settings_tab{0};
std::atomic<unsigned> s_native_settings_row{0};
// The selected row's selected button, for the page and row it was chosen on (page << 16 | row); selecting a row
// starts it at its first.
std::atomic<unsigned> s_native_settings_button{0};
std::atomic<unsigned> s_native_settings_button_row{~0u};
// The game's menu has asked for its view (native_settings_view). Before that an open request is held: the menu opens
// at that first call, and its keys wait.
std::atomic<bool> s_settings_drawn_by_game{false};
// Leaving with changes not applied asks first: apply them, discard them, or stay. Under s_native_settings_mutex.
bool s_settings_leave_asking = false;
// The leave question's list of changes, as it was when it was asked, and the page of it shown.
std::vector<ui::SettingChange> s_leave_changes;
// The mod whose Settings page the leave question was asked on (empty: it asks about closing the menu), and whether that
// page closes once the Apply that answered it has landed. Under s_native_settings_mutex.
std::string s_leave_mod;
std::string s_back_from_mod;
unsigned s_leave_page = 0u;
std::vector<ui::SettingChange> settings_changes();
// HDR was just turned on with Apply: the calibration opens by itself once the picture is HDR (the next frame, or when
// frame generation stops holding it SDR), after any question already up; closing the menu drops it.
bool s_hdr_calibration_due = false;
// Hidden by the game's close where it shows no menu (the boot) with a question standing: nothing answered, nothing
// discarded; it opens again where the game first shows a menu (native_settings_reopen_held). Written under
// s_native_settings_mutex; atomic for reopen's check before the lock.
std::atomic<bool> s_settings_held{false};
// Apply saved mod changes this session did not start with: the menu asks whether to restart now.
std::atomic<bool> s_mods_restart_ask{false};
// SYSTEM > DIAGNOSTICS > RECORD: the menu asks to restart into a recorded session (the launcher's recording).
std::atomic<bool> s_diagnostics_ask{false};

// A restart question is up (the mods', the diagnostics run's).
bool restart_asking() {
    return s_mods_restart_ask.load(std::memory_order_acquire) || s_diagnostics_ask.load(std::memory_order_acquire);
}
// The pages by their numbers.
constexpr const char* kNativeSettingsTabNames[] = {"DISPLAY", "GRAPHICS", "CONTROLS", "AUDIO", "GENERAL", "MODS", "SYSTEM",
                                                   "ADVANCED", "ACCESSIBILITY"};
static_assert(std::size(kNativeSettingsTabNames) == ui::kSettingsTabCount);
constexpr unsigned kSystemTab = 6u;
constexpr unsigned kAdvancedTab = 7u;

// ADVANCED (any galaxy and star, the Grand Stars) is a testing tool: in test builds (CMake NEBULA_TEST_TOOLS) and in
// dev mode (--mod-dev, beside mod hot-swapping) only, never in a release.
bool advanced_shown() {
#if defined(NEBULA_TEST_TOOLS)
    return true;
#else
    return !::galaxy::launch_args().mod_dev.empty();
#endif
}

// The pages shown.
struct ShownTabs {
    unsigned tabs[ui::kSettingsTabCount]{};
    unsigned count = 0u;
    [[nodiscard]] const unsigned* begin() const { return tabs; }
    [[nodiscard]] const unsigned* end() const { return tabs + count; }
};

ShownTabs shown_tabs() {
    ShownTabs shown;
    const ui::SettingsTabs list = ui::settings_tabs(advanced_shown(), ::galaxy::mod_support());
    for (unsigned i = 0u; i < list.count; ++i) shown.tabs[shown.count++] = list.tabs[i];
    return shown;
}

unsigned shown_position(unsigned tab) {
    const ShownTabs shown = shown_tabs();
    for (unsigned i = 0; i < shown.count; ++i) {
        if (shown.tabs[i] == tab) return i;
    }
    return 0u;
}

// The GRAPHICS page's rows for what is not built natively yet. Each goes with its feature.
bool graphics_row_hidden(const char* label) {
    static constexpr const char* kHidden[] = {
        "TEXTURE PACKS", "  REPLACEMENTS", "DUMP TEXTURES", "TEXTURE DUMPS FOLDER",
    };
    for (const char* hidden : kHidden) {
        if (std::strcmp(label, hidden) == 0) return true;
    }
    return false;
}

// Rows of the shown pages for what is not there yet or not on this platform.
bool row_hidden(const char* label) {
    static constexpr const char* kHidden[] = {
        "POST-PROCESS", "NVIDIA STREAMLINE", "NVIDIA REFLEX", "DLSS", "DLSS FRAME GENERATION",
#if defined(NEBULA_SETTINGS_PHONE)
        // MONITOR, DISPLAY MODE and RESOLUTION: the display page has none on a phone (fullscreen_only). VSYNC stays: off,
        // the swap chain keeps only the newest picture (mailbox) and runs uncapped; on, it shows every picture.
        "REFRESH RATE", "DISCORD STATUS",
#endif
    };
    for (const char* hidden : kHidden) {
        if (std::strcmp(label, hidden) == 0) return true;
    }
    return false;
}

ui::TouchChoices& touch_draft_settings() { return s_transaction.draft().touch; }

std::vector<host_window::SettingsMonitor> s_settings_monitors;
std::uint64_t s_display_confirm_deadline_ms = 0u;
bool s_asking_input = false;  // the question under way is about the input mode, not the display
std::uint64_t s_settings_applied_ms = 0u;
constexpr std::uint64_t kDisplayConfirmMs = 15000u;

// CONTROLS page (tab 2): a draft of the bindings/tuning and of the input source, applied together with the other
// pages. The edited device (keyboard and mouse or an attached controller) selects the scheme whose table the rows
// show. A binding row waiting for an input is s_capture_target (kGameInputCount: none). Guarded by
// s_native_settings_mutex.
constexpr unsigned kControlsTab = 2u;
constexpr unsigned kAudioTab = 3u;
constexpr unsigned kAudioSpeakersRow = 7u;  // after the seven volumes
constexpr unsigned kAudioProfileRow = 8u;   // the console's sound response or Nebula's own (RuntimeAudioSettings::profile)
constexpr unsigned kAudioSpaceRow = 9u;
constexpr unsigned kAudioHeadphonesRow = 10u;
constexpr unsigned kAudioResetRow = 11u;  // the last
constexpr unsigned kGeneralTab = 4u;
constexpr unsigned kModsTab = 5u;
galaxy::input::ControlsConfig& s_controls_draft = s_transaction.draft().controls;
RuntimeInputMode& s_input_mode_draft = s_transaction.draft().runtime.input_mode;
galaxy::input::ControlScheme s_controls_scheme = galaxy::input::ControlScheme::Keyboard;
galaxy::input::DeviceKey s_controls_device{};
galaxy::input::DeviceList s_controls_devices{};
std::uint64_t s_controls_devices_ms = 0u;
std::size_t s_capture_target = galaxy::input::kGameInputCount;
// The mods' input actions (services/input.md 6): a row each after the game's bindings, bound per scheme
// as those are. The draft holds, per scheme, only the actions edited since it was taken, by "<mod id>/<action id>"; the
// rest show their live bindings. A capture for action i waits as s_capture_target kModCaptureBase + i.
constexpr std::size_t kModCaptureBase = galaxy::input::kGameInputCount + 1u;
// General's screenshot key waits as this one, for a key whatever controller CONTROLS shows.
constexpr std::size_t kScreenshotKeyCapture = std::numeric_limits<std::size_t>::max();
ui::ModBinds& s_mod_binds_draft = s_transaction.draft().mod_binds;
// The harness facts controls.<mod id> last written per action ("<mod id>/<action id>"), written when they change.
std::map<std::string, std::string> s_mod_action_facts;
// A capture waits kCaptureTimeoutMs of the time the menu was seen moving: each step between two looks counts at most
// kCaptureStepMs, so a game that stalls (a load, a machine far too busy for its frames) does not use the wait up before
// the player sees the row asking for an input.
std::uint64_t s_capture_left_ms = 0u;
std::uint64_t s_capture_seen_ms = 0u;
std::atomic<bool> s_capture_focus_lost{false};  // the window lost the keyboard since the wait began
constexpr std::uint64_t kCaptureTimeoutMs = 6000u;
constexpr std::uint64_t kCaptureStepMs = 100u;
galaxy::input::WheelNotches s_capture_wheel;  // the wheel's turn while a row waits (s_native_settings_mutex)
std::string s_controls_message;
std::uint64_t s_controls_message_until_ms = 0u;
// The window thread's left/right-resolved code for the key being handled.
std::uint32_t s_handled_key_normalized = 0u;
// A key bound to a row, or one that ended its wait, is still held: its repeats do nothing until a key is pressed again.
bool s_capture_key_held = false;
// The controller key being handled is a held direction's repeat (native_settings_pad_key): the rows stop at the ends.
bool s_pad_key_repeat = false;

constexpr unsigned kNativeSettingsTabCount = ui::kSettingsTabCount;

// Each language in its own name (UTF-8: Ç, Ñ, 日本語); a disc offers only its own, whose letters its font has.
using ui::game_language_name;
using ui::native_settings_first_row;
using ui::kNativeSettingsVisibleRows;

using ui::step_gain;
using ui::display_settings_differ;

const host_window::SettingsMonitor* settings_monitor(const RenderConfig& render);

// The refresh rate the menu assumes in place of the display's (tests; 0 in the game).
std::atomic<unsigned> s_refresh_override_hz{0u};

// The refresh rate the picture will be shown at with these settings.
unsigned settings_refresh_hz(const RenderConfig& render) {
    if (const unsigned hz = s_refresh_override_hz.load(std::memory_order_relaxed); hz != 0u) {
        return hz;
    }
    const host_window::SettingsMonitor* monitor = settings_monitor(render);
    return monitor != nullptr ? monitor->refresh_hz : 0u;
}

// GRAPHICS > FRAME RATE. INTERPOLATION OFF presents the game's own frames (FRAME RATE LIMIT 30 or 60); NATIVE adds
// Nebula's interpolated frames up to the TARGET FRAME RATE; DLSS FRAME GENERATION has NVIDIA's generated frames reach
// it. The target is max_fps (0: the display's refresh rate); frame_generation selects DLSS.
using ui::Interpolation;
ui::FrameRateCaps settings_frame_rate_caps(const RenderConfig& render, bool offer = false) {
    const bool vsync_fixed = present_waits_for_refresh();
    ui::FrameRateCaps caps{settings_refresh_hz(render), offer && frame_generation_offered(),
                           host_window::upscaler_caps().frame_generation, host_window::upscaler_caps().frame_generation_dynamic,
                           host_window::upscaler_caps().frame_generation_max, host_window::upscaler_caps().fsr_frame_generation,
                           render.vsync_interval == 0u && !vsync_fixed, vsync_fixed,
                           galaxy::render::g_variable_refresh.load(std::memory_order_relaxed)};
#if defined(__linux__) && !defined(__ANDROID__)
    // Linux's display clock comes from the presents (platform/sdl/display_clock.cpp): none yet, or none running.
    std::int64_t vblank = 0, period = 0;
    caps.display_clock_missing = !host_window::vblank_grid_known(vblank, period);
#endif
    return caps;
}
Interpolation interpolation_of(const RenderConfig& render) { return ui::interpolation_of(render); }
std::vector<unsigned> interpolation_targets(const RenderConfig& render, Interpolation mode) {
    return ui::interpolation_targets(mode, settings_frame_rate_caps(render));
}
std::vector<Interpolation> interpolation_modes(const RenderConfig& render) {
    return ui::interpolation_modes(settings_frame_rate_caps(render, true));
}
void normalize_interpolation(RenderConfig& render) {
    ui::normalize_interpolation(render, settings_frame_rate_caps(render));
}

const host_window::SettingsMonitor* settings_monitor(const RenderConfig& render) {
    const std::string wanted = render.monitor.data();
    const host_window::SettingsMonitor* primary = nullptr;
    for (const host_window::SettingsMonitor& monitor : s_settings_monitors) {
        if (monitor.id == wanted) return &monitor;
        if (monitor.primary) primary = &monitor;
    }
    return primary != nullptr || s_settings_monitors.empty() ? primary : &s_settings_monitors.front();
}

// The picture size the settings target: the monitor (borderless) or the window.
std::pair<unsigned, unsigned> settings_output_size(const RenderConfig& render) {
    const host_window::SettingsMonitor* monitor = settings_monitor(render);
    const unsigned desktop_w = monitor ? monitor->width : host_window::backbuffer_width;
    const unsigned desktop_h = monitor ? monitor->height : host_window::backbuffer_height;
    switch (render.display_mode) {
    case kDisplayBorderless:
        return {desktop_w, desktop_h};
    default:
        return {render.window_width, render.window_height};
    }
}

// Window client sizes that fit the monitor's work area, smallest first: those
// of a fixed aspect (aspect_window_sizes), or common sizes and the monitor's
// own resolutions.
std::vector<std::pair<unsigned, unsigned>> settings_window_sizes(
    const host_window::SettingsMonitor* monitor, unsigned aspect_mode) {
    static constexpr std::pair<unsigned, unsigned> kCommon[] = {
        {854u, 480u}, {1024u, 768u}, {1280u, 720u}, {1280u, 800u}, {1366u, 768u},
        {1440u, 900u}, {1600u, 900u}, {1680u, 1050u}, {1920u, 1080u}, {1920u, 1200u},
        {2560u, 1080u}, {2560u, 1440u}, {2560u, 1600u}, {3440u, 1440u}, {3840u, 1080u},
        {3840u, 2160u}, {5120u, 1440u}, {5120u, 2160u}, {5120u, 2880u}, {7680u, 4320u}};
    long max_w = 7680;
    long max_h = 4320;
    if (monitor != nullptr) {
        max_w = monitor->max_client_width;
        max_h = monitor->max_client_height;
    }
    const unsigned aspect = std::min(aspect_mode, kAspectModeCount - 1u);
    if (aspect != 0u) {
        auto sizes = aspect_window_sizes(aspect, static_cast<unsigned>(std::max(max_w, 0L)),
                                         static_cast<unsigned>(std::max(max_h, 0L)));
        if (sizes.empty()) {
            // Nothing fits: offer the smallest.
            sizes = aspect_window_sizes(aspect, std::numeric_limits<unsigned>::max(), 360u);
        }
        return sizes;
    }
    std::vector<std::pair<unsigned, unsigned>> sizes;
    const auto add = [&](unsigned w, unsigned h) {
        if (static_cast<long>(w) <= max_w && static_cast<long>(h) <= max_h &&
            std::find(sizes.begin(), sizes.end(), std::pair{w, h}) == sizes.end()) {
            sizes.emplace_back(w, h);
        }
    };
    for (const auto& [w, h] : kCommon) add(w, h);
    if (monitor != nullptr) {
        for (const auto& [w, h] : monitor->resolutions) add(w, h);
    }
    if (sizes.empty()) sizes.emplace_back(854u, 480u);
    std::sort(sizes.begin(), sizes.end(), [](const auto& a, const auto& b) {
        return std::uint64_t{a.first} * a.second < std::uint64_t{b.first} * b.second;
    });
    return sizes;
}

// Fixed aspect, windowed: the smallest listed size at least as tall as the
// current window, or the largest one.
void snap_window_size(RenderConfig& render) {
    const auto sizes = settings_window_sizes(settings_monitor(render), render.aspect_mode);
    auto chosen = sizes.back();
    for (const auto& size : sizes) {
        if (size.second >= render.window_height) {
            chosen = size;
            break;
        }
    }
    render.window_width = chosen.first;
    render.window_height = chosen.second;
}

// Keeps the draft inside what its display allows.
void sanitize_settings_draft(RenderConfig& render) {
    const host_window::SettingsMonitor* monitor = settings_monitor(render);
    if (render.display_mode == kDisplayWindowed) {
        const auto sizes = settings_window_sizes(monitor, render.aspect_mode);
        const auto& largest = sizes.back();
        if (render.aspect_mode != 0u &&
            (render.window_width > largest.first || render.window_height > largest.second)) {
            snap_window_size(render);
        } else {
            render.window_width = std::min(render.window_width, largest.first);
            render.window_height = std::min(render.window_height, largest.second);
        }
    }
}

// A binding as the menu shows it: a key by what the keyboard in use prints on it (Z, Q, S, D on a French one).
std::string menu_bindings(galaxy::input::ControlScheme scheme, const galaxy::input::TargetBindings& bindings) {
    return galaxy::input::menu_binding_names(scheme, bindings,
                                             [](galaxy::input::InputSource source) { return galaxy::host::key_character(source); });
}

// The screenshot key as the menu shows it, None for none.
std::string screenshot_key_name(std::uint8_t key) {
    galaxy::input::TargetBindings bindings{};
    if (key != 0u) bindings[0] = {galaxy::input::SourceKind::Key, key};
    return menu_bindings(galaxy::input::ControlScheme::Keyboard, bindings);
}

// The declared actions on the scheme being edited (none until the first code mod begins: services/input.md 3).
std::vector<galaxy::input::mod_actions::Listed> mod_action_list() {
    if (!galaxy::input::mod_actions::any()) return {};
    return galaxy::input::mod_actions::list(s_controls_scheme);
}

std::string mod_action_key(const galaxy::input::mod_actions::Listed& action) {
    return action.mod_id + "/" + action.id;
}

std::map<std::string, galaxy::input::TargetBindings>& mod_binds_draft(galaxy::input::ControlScheme scheme) {
    return s_mod_binds_draft[static_cast<std::size_t>(scheme) % galaxy::input::kControlSchemeCount];
}

// An action's bindings on `scheme` as the draft has them (none: it follows its game control).
galaxy::input::TargetBindings mod_action_draft(galaxy::input::ControlScheme scheme,
                                               const galaxy::input::mod_actions::Listed& action) {
    const auto& draft = mod_binds_draft(scheme);
    const auto it = draft.find(mod_action_key(action));
    return it != draft.end() ? it->second : action.bindings;
}

bool no_bindings(const galaxy::input::TargetBindings& bindings) {
    return std::all_of(bindings.begin(), bindings.end(), [](const galaxy::input::InputSource& s) { return s.empty(); });
}

// The game controls of an action's default, in the order luma.json gives them and the played language (each its
// CONTROLS label's S. row; Plus and Minus by name, Mods.ControlPlus and Mods.ControlMinus, since their signs read as the
// joiner (MODQA-007: "minus+plus" was "Same as + + -"); a digit as is), joined by " + " for a chord. Empty: it has none.
std::string mod_action_control(const galaxy::input::mod_actions::Listed& action) {
    std::string controls;
    for (const galaxy::input::GameInput target : galaxy::input::mod_actions::chord_controls(action.chord, action.chord_order)) {
        const std::string label = galaxy::input::mod_actions::chord_control_name(target);
        std::string control;
        if (target == galaxy::input::GameInput::Plus || target == galaxy::input::GameInput::Minus) {
            control = galaxy::modlog::row_words(target == galaxy::input::GameInput::Plus ? "Mods.ControlPlus" : "Mods.ControlMinus",
                                                action.mod_id, {});
        } else if (label.find_first_of("0123456789") == std::string::npos || label.find(' ') != std::string::npos) {
            std::string row = "S.";
            for (const char c : label) row += c == ' ' ? '_' : c;
            control = galaxy::modlog::row_words(row.c_str(), action.mod_id, {});
        }
        if (!controls.empty()) controls += " + ";
        controls += control.empty() ? label : control;
    }
    return controls;
}

// An action's keyboard default as the keyboard's bindings name it ("F5", "MouseMiddle"); empty off the keyboard's
// scheme or with none.
std::string mod_action_default_key(galaxy::input::ControlScheme scheme, const galaxy::input::mod_actions::Listed& action) {
    if (scheme != galaxy::input::ControlScheme::Keyboard || action.key.empty()) return {};
    return menu_bindings(scheme, galaxy::input::TargetBindings{action.key});
}

// An unbound action's value: its keyboard default on the keyboard, else the game controls it has by default
// (Mods.ActionFollows), else none.
std::string mod_action_follows(const galaxy::input::mod_actions::Listed& action) {
    if (std::string key = mod_action_default_key(s_controls_scheme, action); !key.empty()) return key;
    const std::string control = mod_action_control(action);
    if (control.empty()) {
        const std::string none = galaxy::modlog::row_words((std::string("S.") + "NONE").c_str(), action.mod_id, {});
        return none.empty() ? std::string("NONE") : none;
    }
    std::string words = galaxy::modlog::row_words("Mods.ActionFollows", action.mod_id, {{"control", control}});
    return words.empty() ? "SAME AS " + control : words;
}

// config.ini was written by another program (look_at_render_config_file).
std::atomic<bool> s_config_changed_outside{false};

unsigned pending_settings_changes() { return s_transaction.changes(); }

using ui::ControlsRow;

struct ControlsRowInfo {
    ControlsRow kind = ControlsRow::Reset;
    galaxy::input::GameInput target = galaxy::input::GameInput::A;
    std::uint32_t action = 0;
    friend bool operator==(const ControlsRowInfo&, const ControlsRowInfo&) = default;
};

// The Pair Joy-Con screen (CONTROLS > PAIR JOY-CON): open while the controller worker pairs the halves whose L and R
// are held; it closes a moment after a pair is made, or with Escape or B.
bool s_joycon_pairing = false;
std::uint32_t s_joycon_paired_at_open = 0u;
std::uint64_t s_joycon_paired_ms = 0u;
std::uint64_t s_joycon_opened_ms = 0u;
constexpr std::uint64_t kJoyConPairedShowMs = 1500u;

void open_joycon_pairing() {
    s_joycon_pairing = true;
    s_joycon_opened_ms = galaxy::steady_ms();
    s_joycon_paired_at_open = galaxy::host::joycon_status().paired;
    s_joycon_paired_ms = 0u;
    galaxy::host::set_joycon_pairing(true);
    std::cerr << "[settings] pair joy-con\n";
}

void close_joycon_pairing() {
    if (!s_joycon_pairing) return;
    s_joycon_pairing = false;
    galaxy::host::set_joycon_pairing(false);
}

using ui::ControlsSensors;
// What the DEVICE MOTION setting does with the controllers connected now.
bool device_motion_lends(galaxy::DeviceMotionUse use) {
    return use == galaxy::DeviceMotionUse::On ||
           (use == galaxy::DeviceMotionUse::Auto && galaxy::input::g_built_in_pad.load(std::memory_order_relaxed));
}
ControlsSensors controls_sensors() {
    ControlsSensors have;
    have.sensors = have.gyro = galaxy::input::scheme_has_motion(s_controls_scheme);
    have.touch = galaxy::input::scheme_has_touch(s_controls_scheme);
#if defined(__ANDROID__)
    have.device = true;
#endif
    have.device_on = device_motion_lends(s_runtime_draft.device_motion);
    std::array<galaxy::input::ControllerInfo, galaxy::input::kMaxControllers> connected{};
    const std::size_t count = galaxy::host::connected_controllers(connected);
    for (std::size_t i = 0; i < count; ++i) {
        if (connected[i].scheme == s_controls_device.scheme && connected[i].slot == s_controls_device.slot) {
            have.sensors = have.sensors && connected[i].sensors;
            have.gyro = have.gyro && connected[i].gyro;
            have.own_gyro = connected[i].own_gyro;
            have.touch = have.touch && connected[i].touch;
        }
    }
    have.device_gyroscope = galaxy::input::g_device_has_gyroscope.load(std::memory_order_relaxed);
    return ui::with_device_motion(s_controls_scheme, have);
}

void refresh_controls_devices(bool force);


// The CONTROLS page's rows top to bottom: the input mode; PAIR JOY-CON while a Joy-Con half is connected (Auto,
// Controller only); then, but in the Wii Remote mode (its buttons are its own), the device being set up and, while
// there is one, its bindings (the jump/back row after A and B) and its settings.
std::vector<ControlsRowInfo> controls_rows() {
    using galaxy::input::GameInput;
    std::vector<ControlsRowInfo> rows{{ControlsRow::InputMode}};
    const galaxy::host::JoyConStatus joycons = galaxy::host::joycon_status();
    if ((s_input_mode_draft == RuntimeInputMode::Auto || s_input_mode_draft == RuntimeInputMode::Controller) &&
        joycons.lefts + joycons.rights != 0u) {
        rows.push_back({ControlsRow::PairJoyCon});
    }
    // Co-Star: one setting for every controller, so it sits with the input mode (every host: input/co_star.h).
    rows.push_back({ControlsRow::CoStar});
    if (galaxy::is_wii_remote_mode(s_input_mode_draft)) {
        rows.push_back({ControlsRow::WiimoteStatus});
        return rows;
    }
    if (s_controls_devices.count == 0u) {
        rows.push_back({ControlsRow::Device});
        return rows;
    }
    if (s_controls_devices.count != 1u || !galaxy::input::is_phone(s_controls_devices.entries[0].key)) {
        rows.push_back({ControlsRow::Device});
    }
    // The phone's own controls are arranged and sized, not bound.
    if (galaxy::input::is_phone(s_controls_device)) {
#if defined(__ANDROID__)
        for (const ControlsRow kind : ui::phone_motion_rows(
                 s_runtime_draft, galaxy::input::g_device_has_gyroscope.load(std::memory_order_relaxed),
                 galaxy::input::g_device_has_accelerometer.load(std::memory_order_relaxed))) {
            rows.push_back({kind});
        }
#endif
        rows.push_back({ControlsRow::ArrangeTouch});
        if (galaxy::host::touch_controls_present()) {
            for (const ControlsRow kind : {ControlsRow::TouchSize, ControlsRow::TouchOpacity, ControlsRow::TouchVibration,
                                           ControlsRow::TouchPlaces}) {
                rows.push_back({kind});
            }
        }
        return rows;
    }
    std::vector<ControlsRow> tail =
        ui::controls_tail_rows(s_controls_scheme, s_controls_draft.tune(s_controls_scheme), controls_sensors());
    // On a device that lends its sensors the motion rows come first, above the bindings.
    for (const ControlsRow kind : ui::lift_motion_rows(tail)) rows.push_back({kind});
    for (unsigned index = 0; index < galaxy::input::kGameInputCount; ++index) {
        const GameInput target = index == 2u ? GameInput::JumpBack
                                 : index > 2u ? static_cast<GameInput>(index - 1u)
                                              : static_cast<GameInput>(index);
        rows.push_back({ControlsRow::Binding, target});
    }
    const std::size_t actions = mod_action_list().size();
    for (std::uint32_t action = 0; action < actions; ++action) {
        rows.push_back({ControlsRow::ModAction, GameInput::A, action});
    }
    for (const ControlsRow kind : tail) {
        rows.push_back({kind});
    }
    return rows;
}

unsigned controls_row_count() {
    const std::lock_guard<std::recursive_mutex> lock(s_native_settings_mutex);
    refresh_controls_devices(false);
    return static_cast<unsigned>(controls_rows().size());
}

ControlsRowInfo controls_row(unsigned row) {
    const std::vector<ControlsRowInfo> rows = controls_rows();
    return row < rows.size() ? rows[row] : ControlsRowInfo{};
}

// The rows changed under the selection (a Joy-Con half came or went, a sensitivity row with its source): the selection
// stays on the row it was on.
void keep_controls_selection(const std::vector<ControlsRowInfo>& rows) {
    static std::vector<ControlsRowInfo> s_last;
    if (rows == s_last) return;
    const unsigned selected = s_native_settings_row.load(std::memory_order_relaxed);
    if (selected < s_last.size()) {
        const auto it = std::find(rows.begin(), rows.end(), s_last[selected]);
        const unsigned row = it != rows.end() ? static_cast<unsigned>(it - rows.begin())
                                              : std::min(selected, static_cast<unsigned>(rows.size()) - 1u);
        s_native_settings_row.store(row, std::memory_order_relaxed);
    }
    s_last = rows;
}

void show_controls_message(std::string message) {
    s_controls_message = std::move(message);
    s_controls_message_until_ms = galaxy::steady_ms() + 2500u;
}

bool controls_capturing() {
    return s_capture_target != galaxy::input::kGameInputCount;
}

// The row that waits takes a key (the keyboard's bindings, the screenshot key), not a controller's input.
bool capturing_a_key() {
    return controls_capturing() &&
           (s_capture_target == kScreenshotKeyCapture || s_controls_scheme == galaxy::input::ControlScheme::Keyboard);
}

void end_controls_capture() {
    if (controls_capturing()) {
        s_capture_target = galaxy::input::kGameInputCount;
        galaxy::host::cancel_controller_binding_capture();
    }
}

// `target`: a GameInput, kModCaptureBase + a mod action's place, or kScreenshotKeyCapture.
void start_controls_capture_at(std::size_t target) {
    s_capture_target = target;
    s_capture_left_ms = kCaptureTimeoutMs;
    s_capture_seen_ms = galaxy::steady_ms();
    s_capture_focus_lost.store(false, std::memory_order_relaxed);
    s_capture_wheel.reset();
    if (!capturing_a_key()) {
        galaxy::host::arm_controller_binding_capture(s_controls_scheme, s_controls_device.slot);
    }
}

void start_controls_capture(galaxy::input::GameInput target) {
    start_controls_capture_at(static_cast<std::size_t>(target));
}

void set_screenshot_key(std::uint8_t key) {
    s_runtime_draft.screenshot_key = key;
    std::cerr << "[settings] SCREENSHOT KEY: " << screenshot_key_name(key) << '\n';
}

void finish_controls_capture(galaxy::input::InputSource source) {
    if (!controls_capturing()) {
        return;
    }
    if (s_capture_target == kScreenshotKeyCapture) {
        end_controls_capture();
        if (source.kind != galaxy::input::SourceKind::Key || !screenshot::key_allowed(source.code)) {
            show_controls_message("THAT INPUT CANNOT DRIVE THIS ROW");
            return;
        }
        set_screenshot_key(source.code);
        return;
    }
    if (s_capture_target >= kModCaptureBase) {
        // A mod's action: a source its game control could take (mod_actions::bind refuses the others).
        const std::size_t index = s_capture_target - kModCaptureBase;
        end_controls_capture();
        const std::vector<galaxy::input::mod_actions::Listed> actions = mod_action_list();
        if (index >= actions.size()) return;
        const galaxy::input::mod_actions::Listed& action = actions[index];
        if (!galaxy::input::binding_source_allowed(s_controls_scheme, action.follows, source)) {
            show_controls_message("THAT INPUT CANNOT DRIVE THIS ROW");
            return;
        }
        galaxy::input::TargetBindings bindings = mod_action_draft(s_controls_scheme, action);
        galaxy::input::add_binding(bindings, source);
        mod_binds_draft(s_controls_scheme)[mod_action_key(action)] = bindings;
        std::cerr << "[settings] bind " << galaxy::input::control_scheme_id(s_controls_scheme) << ".mod "
                  << mod_action_key(action) << " = " << galaxy::input::format_target_bindings(s_controls_scheme, bindings)
                  << '\n';
        return;
    }
    const auto target = static_cast<galaxy::input::GameInput>(s_capture_target);
    end_controls_capture();
    if (!galaxy::input::binding_source_allowed(s_controls_scheme, target, source)) {
        show_controls_message("THAT INPUT CANNOT DRIVE THIS ROW");
        return;
    }
    galaxy::input::add_binding(s_controls_draft.table(s_controls_scheme)[target], source);
    std::cerr << "[settings] bind " << galaxy::input::control_scheme_id(s_controls_scheme) << '.'
              << galaxy::input::game_input_id(target) << " = "
              << galaxy::input::format_target_bindings(
                     s_controls_scheme, s_controls_draft.table(s_controls_scheme)[target])
              << '\n';
}

void expire_controls_capture() {
    if (!controls_capturing()) {
        return;
    }
    const std::uint64_t now = galaxy::steady_ms();
    s_capture_left_ms -= std::min({now - s_capture_seen_ms, kCaptureStepMs, s_capture_left_ms});
    s_capture_seen_ms = now;
    if (s_capture_left_ms == 0u || s_capture_focus_lost.load(std::memory_order_relaxed)) {
        end_controls_capture();
    }
}

constexpr std::uint64_t kControlsDevicesRefreshMs = 500u;

// Rebuilds the device list from what is attached and keeps the edited device
// through hot plug (a controller of the same family takes over, else the
// keyboard and mouse).
void refresh_controls_devices(bool force) {
    const std::uint64_t now = galaxy::steady_ms();
    if (!force && s_controls_devices_ms != 0u && now - s_controls_devices_ms < kControlsDevicesRefreshMs) {
        return;
    }
    s_controls_devices_ms = now;
    std::array<galaxy::input::ControllerInfo, galaxy::input::kMaxControllers> connected{};
    const std::size_t count = galaxy::host::connected_controllers(connected);
    const std::optional<galaxy::input::DeviceKey> active = galaxy::host::last_input_device();
#if defined(NEBULA_SETTINGS_PHONE)
    constexpr bool kHasPhone = true;
#else
    constexpr bool kHasPhone = false;
#endif
    // Only what is attached, on every system.
    galaxy::input::build_device_list(std::span<const galaxy::input::ControllerInfo>(connected.data(), count), active,
                                     s_controls_devices, galaxy::host::keyboard_or_mouse_attached(), kHasPhone);
    // Only what the input mode reads.
    if (s_input_mode_draft != RuntimeInputMode::Auto) {
        std::size_t kept = 0;
        for (std::size_t i = 0; i < s_controls_devices.count; ++i) {
            const galaxy::input::DeviceKey key = s_controls_devices.entries[i].key;
            const bool phone = galaxy::input::is_phone(key);
            const bool keyboard = !phone && key.scheme == galaxy::input::ControlScheme::Keyboard;
            const bool wanted = s_input_mode_draft == RuntimeInputMode::Phone          ? phone
                                : s_input_mode_draft == RuntimeInputMode::KeyboardMouse ? keyboard
                                                                                        : !phone && !keyboard;
            if (wanted) s_controls_devices.entries[kept++] = s_controls_devices.entries[i];
        }
        s_controls_devices.count = kept;
    }
    if (s_controls_devices.count == 0u) {
        end_controls_capture();
        return;
    }
    const galaxy::input::DeviceKey edited =
        s_controls_devices.entries[galaxy::input::resolve_device(s_controls_devices, s_controls_device)].key;
    if (!(edited == s_controls_device)) {
        end_controls_capture();
        s_controls_device = edited;
        s_controls_scheme = edited.scheme;
    }
}

unsigned native_settings_row_count(unsigned tab) {
    tab %= kNativeSettingsTabCount;
    if (settings_page_tab(tab)) {
        return static_cast<unsigned>(
            settings_page(tab, s_settings_draft, s_runtime_draft, get_render_feature_caps()).size());
    }
    return tab == 2u ? controls_row_count() : kAudioResetRow + 1u;
}

// A heading row (never selected).
bool native_settings_heading(unsigned tab, unsigned row) {
    tab %= kNativeSettingsTabCount;
    if (!settings_page_tab(tab)) {
        return false;
    }
    const auto page = settings_page(tab, s_settings_draft, s_runtime_draft, get_render_feature_caps());
    return row < page.size() && page[row].heading;
}

bool settings_display_confirming() {
    return s_display_confirm_deadline_ms != 0u;
}

// The mods' own lines of runtime_settings.ini as they would be with `next`'s bindings: the others (mods off or gone) as
// they are.
std::string mod_bindings_text(const ui::ModBinds& next) {
    const std::string now = galaxy::input::mod_actions::format_settings();
    std::map<std::string, std::string> lines;
    for (std::size_t at = 0; at < now.size();) {
        const std::size_t end = std::min(now.find('\n', at), now.size());
        const std::string line = now.substr(at, end - at);
        at = end + 1u;
        if (const std::size_t eq = line.find('='); eq != std::string::npos) lines[line.substr(0u, eq)] = line.substr(eq + 1u);
    }
    for (std::size_t i = 0; i < galaxy::input::kControlSchemeCount; ++i) {
        const auto scheme = static_cast<galaxy::input::ControlScheme>(i);
        for (const auto& [action, bindings] : next[i]) {
            const std::string key = std::string("modbind.") + galaxy::input::control_scheme_id(scheme) + "." + action;
            if (no_bindings(bindings)) {
                lines.erase(key);  // it follows its default
            } else {
                lines[key] = galaxy::input::format_target_bindings(scheme, bindings);
            }
        }
    }
    std::string text;
    for (const auto& [key, sources] : lines) text += key + "=" + sources + "\n";
    return text;
}

// ui::set_device_rebuild.
std::atomic<ui::DeviceRebuild> s_device_rebuild{nullptr};

// What the transaction needs of the running game.
class GameSettingsHost final : public ui::SettingsHost {
public:
    ui::SettingsValues live() const override {
        ui::SettingsValues now;
        now.config = {get_render_config_chosen(), next_start_choices(), output_lines()};
        now.runtime = get_runtime_settings();
        now.controls = galaxy::input::get_controls_config();
        if (galaxy::input::mod_actions::any()) {
            for (std::size_t i = 0; i < galaxy::input::kControlSchemeCount; ++i) {
                for (const auto& action : galaxy::input::mod_actions::list(static_cast<galaxy::input::ControlScheme>(i))) {
                    if (!no_bindings(action.bindings)) now.mod_binds[i][mod_action_key(action)] = action.bindings;
                }
            }
        }
        if (galaxy::host::touch_controls_present()) {
            const galaxy::host::TouchControlsSettings touch = galaxy::host::touch_controls_settings();
            now.touch = {touch.size, touch.opacity, touch.vibration};
        }
#if defined(NEBULA_UPDATE_CHECK)
        now.update.check_at_start = galaxy::update::check_enabled();
#endif
        now.gpu_timing = gpu_timing_on();
        return now;
    }
    void settle(ui::SettingsValues& next) const override {
        // A settings file that was held when the game loaded it is read before the Apply writes over it.
        static_cast<void>(read_held_render_config());
        static_cast<void>(galaxy::read_held_runtime_settings());
        RenderConfig& render = next.config.render;
        sanitize_settings_draft(render);
        (void)ui::normalize(render, graphics_capabilities());
    }
    void hold_back(ui::SettingsValues& next, const ui::SettingsValues& now) override {
        hold_back_vendor_upscaler(next.config.render, now.config.render);
        ask_dlss_part_download(next.config.render, now.config.render);
    }
    bool rebuild(const ui::SettingsValues& next, std::string& why) override {
        auto* const make_again = s_device_rebuild.load(std::memory_order_acquire);
        return make_again == nullptr || make_again(next.config.render, why);
    }
    std::vector<galaxy::settings::StagedFile> files(const ui::SettingsValues& next) const override {
        std::vector<galaxy::settings::StagedFile> files;
        if (std::filesystem::path path = render_config_file(); !path.empty()) files.push_back({std::move(path), config_text(next.config)});
        if (std::filesystem::path path = galaxy::runtime_settings_file(); !path.empty()) {
            files.push_back({std::move(path),
                             galaxy::runtime_settings_text_to_apply(next.runtime, next.controls, mod_bindings_text(next.mod_binds))});
        }
#if defined(NEBULA_UPDATE_CHECK)
        // Its file holds the last answer too: written only for a change of the setting.
        if (ui::setting_differs(next, live(), "CheckAtStart")) {
            galaxy::update::CheckFile check = galaxy::update::check_file_with(next.update.check_at_start);
            if (!check.path.empty()) files.push_back({std::move(check.path), std::move(check.text)});
        }
#endif
        return files;
    }
    std::filesystem::path journal_folder() const override { return render_config_file().parent_path(); }
    void publish(const ui::SettingsValues& next, const ui::CommitToken& token) override {
        const ui::SettingsValues before = live();
        if (!(next.controls == before.controls)) galaxy::input::set_controls_config(next.controls);
        publish_mod_binds(next.mod_binds);
        if (!(next.runtime == before.runtime)) set_runtime_settings(next.runtime, token);
        if (ui::setting_differs(next, before, "InputMode")) galaxy::host::input_mode_changed();
        if (!(next.config.start == before.config.start)) set_next_start_choices(next.config.start, token);
        if (!(next.config.render == before.config.render)) set_render_config(next.config.render, token);
        if (next.config.render.hdr && ui::setting_differs(next, before, "Hdr")) s_hdr_calibration_due = true;
        if (ui::setting_differs(next, before, "Upscaler")) ask_vendor_restart(next.config.render);
        ask_denoiser_restart(next.config.render, before.config.render);
        if (galaxy::host::touch_controls_present()) {
            if (!(next.touch == before.touch)) {
                galaxy::host::set_touch_controls_settings({next.touch.size, next.touch.opacity, next.touch.vibration});
            }
            if (next.reset_touch_places) galaxy::host::reset_touch_controls_places();
        }
#if defined(NEBULA_UPDATE_CHECK)
        if (ui::setting_differs(next, before, "CheckAtStart")) {
            galaxy::update::set_check_enabled(next.update.check_at_start, token);
        }
#endif
        if (next.gpu_timing != before.gpu_timing) set_gpu_timing(next.gpu_timing);
    }
    void unconfirmed(const ui::SettingsValues* before) override {
        hold_unconfirmed_settings(before != nullptr ? std::optional<RenderConfig>(before->config.render) : std::nullopt);
        galaxy::hold_unconfirmed_input_mode(before != nullptr ? std::optional<galaxy::RuntimeInputMode>(before->runtime.input_mode)
                                                             : std::nullopt);
    }
    // A new display always; a new input mode only when it would leave the controller in the player's hand dead.
    bool asks(const ui::SettingsValues& next, const ui::SettingsValues& before) const override {
        for (const char* id : {"DisplayMode", "Monitor", "WindowWidth", "WindowHeight"}) {
            if (ui::setting_differs(next, before, id)) {
                s_asking_input = false;
                return true;
            }
        }
        const bool input = ui::input_mode_asks(next.runtime.input_mode, galaxy::host::last_input_device());
        if (input) s_asking_input = true;
        return input;
    }

private:
    static void publish_mod_binds(const ui::ModBinds& next) {
        if (!galaxy::input::mod_actions::any()) return;
        for (std::size_t i = 0; i < galaxy::input::kControlSchemeCount; ++i) {
            const auto scheme = static_cast<galaxy::input::ControlScheme>(i);
            for (const auto& action : galaxy::input::mod_actions::list(scheme)) {
                const auto it = next[i].find(mod_action_key(action));
                if (it == next[i].end() || it->second == action.bindings) continue;
                if (!galaxy::input::mod_actions::bind(scheme, action.mod_id, action.id, it->second)) {
                    std::cerr << "[settings] mod action " << mod_action_key(action) << ": binding refused\n";
                }
            }
        }
    }
};
GameSettingsHost s_settings_host;

// On the settings' own thread. An Apply waiting writes every file as one; else the settings that changed by themselves (the
// window's size, the first start's measured height) go to their two files.
bool s_wrote_every_file = false;  // that thread's only
std::atomic<bool> s_save_after_apply{false};
bool write_settings_files() {
    using Step = ui::SettingsTransaction::Step;
    const Step step = s_transaction.step();
    s_wrote_every_file = step != Step::Idle;
    if (step == Step::Idle) return save_runtime_settings_to_file();
    if (step == Step::Prepared) {
        // This process's own write is no change made outside. A failure is the Apply's to say (settle_settings_apply):
        // nothing is tried again behind the player.
        if (s_transaction.write()) note_render_config_written();
    } else {
        // The files hold an Apply that does not run yet: what runs now would undo it there.
        s_save_after_apply.store(true, std::memory_order_release);
    }
    return true;
}
bool write_render_config() {
    if (std::exchange(s_wrote_every_file, false)) return true;
    // Changed outside and not answered yet: left as it is (config_changed_row).
    return render_config_changed_outside() || save_render_config_to_file();
}

// The Apply under way: how many changes it was asked for with, whether the menu closes after it, and whether Apply was
// pressed again meanwhile. Under s_native_settings_mutex.
unsigned s_applying_changes = 0u;
bool s_close_after_apply = false;
bool s_apply_again = false;

void keep_display_settings() {
    s_display_confirm_deadline_ms = 0u;
    s_transaction.keep(s_settings_host);
    s_settings_save.dirty.store(true, std::memory_order_release);
    flush_native_settings_if_dirty();
    std::cerr << "[settings] display kept\n";
}

// Returns the display to the settings it had before the last apply; the
// other settings of that apply stay. No file ever had the display given up.
void revert_display_settings() {
    if (!settings_display_confirming()) {
        // The menu closed on a slow disk before its Apply was written (settle_settings_apply): no new display was shown,
        // none is kept.
        if (s_transaction.step() != ui::SettingsTransaction::Step::Idle) s_transaction.go_back(s_settings_host);
        return;
    }
    s_display_confirm_deadline_ms = 0u;
    s_transaction.go_back(s_settings_host);
    std::cerr << "[settings] display reverted\n";
}

void expire_display_confirmation() {
    if (settings_display_confirming() && galaxy::steady_ms() >= s_display_confirm_deadline_ms) {
        revert_display_settings();
    }
}

void apply_native_settings_draft();
void set_native_settings_visible(bool visible);
// The draft starts over (the menu opened or closed, Cancel, an Apply landed): a change one GRAPHICS row made to another is
// no longer the player's to undo or be told of.
void forget_graphics_link();
// The mod's page, if it still shows, left for where it was opened from.
void leave_mod_page(const std::string& id);

// The end of an Apply whose files are written: published, or said why not. `wait`: for the write too (the menu closes or
// opens). The menu looks here at every key and every drawn frame.
void settle_settings_apply(bool wait) {
    using Outcome = ui::SettingsTransaction::Outcome;
    if (s_transaction.step() == ui::SettingsTransaction::Step::Idle) return;
    if (wait) (void)s_settings_save.save_now(std::chrono::seconds(2));
    if (s_transaction.step() != ui::SettingsTransaction::Step::Written) return;
    const bool confirmed = s_transaction.confirming();
    const Outcome outcome = s_transaction.finish(s_settings_host);
    if (outcome == Outcome::Applied) {
        forget_graphics_link();
        galaxy::note_runtime_settings_written(get_runtime_settings());
        if (s_transaction.confirming() && (!confirmed || !settings_display_confirming())) {
            s_display_confirm_deadline_ms = galaxy::steady_ms() + kDisplayConfirmMs;
        }
        s_settings_applied_ms = galaxy::steady_ms();
        // Also to the extensions' log (a test's "cond log" waits on it): the Apply lands frames after its key, when the
        // worker has written the files.
        const std::string applied =
            "applied " + std::to_string(s_applying_changes) + " change" + (s_applying_changes == 1u ? "" : "s");
        std::cerr << "[settings] " << applied << '\n';
        galaxy::extensions::log_line("settings:", applied.c_str());
    } else if (outcome == Outcome::WriteFailed) {
        std::cerr << "[settings] not applied: the settings files could not be written\n";
        galaxy::extensions::log_line("settings:", "not applied: the settings files could not be written");
        show_controls_message("COULD NOT SAVE THE SETTINGS. YOUR PREVIOUS SETTINGS WERE KEPT");
    }
    if (s_save_after_apply.exchange(false, std::memory_order_acq_rel)) {
        s_settings_save.dirty.store(true, std::memory_order_release);
        flush_native_settings_if_dirty();
    }
    const bool again = std::exchange(s_apply_again, false);
    const bool close = std::exchange(s_close_after_apply, false);
    if (again) {
        s_close_after_apply = close;
        apply_native_settings_draft();
        return;
    }
    if (const std::string left = std::exchange(s_back_from_mod, std::string()); !left.empty() && outcome == Outcome::Applied) {
        leave_mod_page(left);
    }
    // A new display waits to be kept, DLSS to be downloaded and new mods to be restarted for, on the page; anything else
    // closes. So does a write that failed: it stays open with its changes.
    if (close && outcome == Outcome::Applied && !settings_display_confirming() && !vendor_prompting() && !restart_asking()) {
        set_native_settings_visible(false);
    }
}

// Every change at once: the device first where a row needs it, then the files as one on the settings' own thread, then the
// running game (settle_settings_apply).
void apply_native_settings_draft() {
    settle_settings_apply(false);
    if (s_transaction.step() != ui::SettingsTransaction::Step::Idle) {
        s_apply_again = true;
        return;
    }
    if (pending_settings_changes() == 0u) {
        s_close_after_apply = false;
        return;
    }
    if (s_config_changed_outside.load(std::memory_order_acquire)) {
        // Apply writes the whole file: the player says first which of the two it keeps (config_changed_row).
        s_close_after_apply = false;
        s_native_settings_tab.store(0u, std::memory_order_relaxed);
        s_native_settings_row.store(0u, std::memory_order_relaxed);
        show_controls_message("CONFIG.INI WAS CHANGED. LOAD IT OR KEEP YOURS FIRST");
        return;
    }
    if (hold_for_consent()) return;  // a mod turned on asks first; its last answer goes on with this Apply
    if (hold_for_denoiser()) return;  // so does ray tracing whose denoiser is not on this computer yet
    s_applying_changes = pending_settings_changes();
    if (!s_transaction.prepare(s_settings_host)) {
        s_close_after_apply = false;
        if (s_transaction.outcome() == ui::SettingsTransaction::Outcome::RebuildFailed) {
            std::cerr << "[settings] not applied: " << s_transaction.why() << '\n';
            show_controls_message("COULD NOT START THE GRAPHICS WITH THESE SETTINGS. YOUR PREVIOUS SETTINGS WERE KEPT");
        }
        return;
    }
    s_settings_save.dirty.store(true, std::memory_order_release);
    if (!flush_native_settings_if_dirty()) {
        // No thread to write on: written here, or the change would wait for ever.
        s_settings_save.write();
        settle_settings_apply(false);
    }
}

void revert_native_settings_draft() {
    end_controls_capture();
    s_transaction.revert();
    forget_graphics_link();
    std::cerr << "[settings] reverted\n";
}

// Every overlay change is logged with its new row text.
void adjust_native_setting_unlogged(int delta);

void adjust_native_setting(int delta) {
    const std::lock_guard<std::recursive_mutex> lock(s_native_settings_mutex);
    const unsigned tab =
        s_native_settings_tab.load(std::memory_order_relaxed) %
        kNativeSettingsTabCount;
    const unsigned row = s_native_settings_row.load(std::memory_order_relaxed);
    const auto text = [tab, row] {
        return native_settings_row_text(tab, row, s_settings_draft,
                                        s_runtime_draft,
                                        get_render_feature_caps());
    };
    const std::string before = text();
    adjust_native_setting_unlogged(delta);
    const std::string after = text();
    if (after != before) {
        std::cerr << "[settings] " << after << '\n';
    }
}

// What a step of a setting can change: the drafts, the settings that change at once, and the row's text (for what lives
// elsewhere, as the galaxy chosen to travel to). Two values may read the same (anti-aliasing's modes while MSAA runs).
struct SettingsStepState {
    ui::SettingsValues values;
    galaxy::input::DeviceKey device;
    std::string text;
    friend bool operator==(const SettingsStepState& a, const SettingsStepState& b) {
        return a.device == b.device && a.text == b.text && ui::changed_rows(a.values, b.values).empty();
    }
};

// A step that goes round at the ends (the pointer's arrows): on, or where it can go no further, back to the other end.
void step_native_setting_round(int direction) {
    const std::lock_guard<std::recursive_mutex> lock(s_native_settings_mutex);
    const unsigned tab = s_native_settings_tab.load(std::memory_order_relaxed) % kNativeSettingsTabCount;
    const unsigned row = s_native_settings_row.load(std::memory_order_relaxed);
    // A binding (on: wait for an input) and the reset (on: the defaults) are no lists: stepped as the keys step them.
    if (tab == kControlsTab &&
        (controls_row(row).kind == ControlsRow::Binding || controls_row(row).kind == ControlsRow::ModAction ||
         controls_row(row).kind == ControlsRow::Reset ||
         controls_row(row).kind == ControlsRow::PairJoyCon || controls_row(row).kind == ControlsRow::ArrangeTouch ||
         controls_row(row).kind == ControlsRow::TouchPlaces || controls_row(row).kind == ControlsRow::PhoneRecentre)) {
        adjust_native_setting(direction);
        return;
    }
    if (selected_row_takes_a_key(tab)) {
        adjust_native_setting(direction);
        return;
    }
    const auto state = [tab, row] {
        return SettingsStepState{s_transaction.draft(), s_controls_device,
                                 native_settings_row_text(tab, row, s_settings_draft, s_runtime_draft,
                                                          get_render_feature_caps())};
    };
    const SettingsStepState before = state();
    adjust_native_setting_unlogged(direction);
    if (state() == before) {
        // At its end: stepped back as far as it goes.
        for (unsigned guard = 0u; guard < 256u; ++guard) {
            const SettingsStepState was = state();
            adjust_native_setting_unlogged(-direction);
            if (state() == was) break;
        }
    }
    const SettingsStepState after = state();
    if (after != before) {
        std::cerr << "[settings] " << after.text << '\n';
    }
}

void adjust_native_setting_unlogged(int delta) {
    const std::lock_guard<std::recursive_mutex> lock(s_native_settings_mutex);
    const unsigned tab =
        s_native_settings_tab.load(std::memory_order_relaxed) %
        kNativeSettingsTabCount;
    const unsigned row = s_native_settings_row.load(std::memory_order_relaxed);
    if (delta == 0 || settings_display_confirming()) {
        return;
    }
    RenderConfig& draft = s_settings_draft;
    const auto step = [delta](unsigned value, unsigned count) {
        return static_cast<unsigned>(std::clamp(
            static_cast<int>(value) + delta, 0, static_cast<int>(count) - 1));
    };

    if (settings_page_tab(tab)) {
        const auto page = settings_page(tab, draft, s_runtime_draft, get_render_feature_caps());
        if (row < page.size() && page[row].change) {
            page[row].change(draft, delta);
            // A change can bring rows or take them away (DLSS MODE under UPSCALING, the SMAA row): the focus stays on the
            // row that was changed, found by its label (the same one of that label, counted from the top).
            const std::size_t same = static_cast<std::size_t>(std::count_if(
                page.begin(), page.begin() + row, [&](const SettingsRow& r) { return r.label == page[row].label; }));
            const auto after = settings_page(tab, draft, s_runtime_draft, get_render_feature_caps());
            if (row >= after.size() || after[row].label != page[row].label) {
                std::size_t seen = 0u;
                for (std::size_t i = 0u; i < after.size(); ++i) {
                    if (after[i].label != page[row].label) continue;
                    if (seen++ == same) {
                        s_native_settings_row.store(static_cast<unsigned>(i), std::memory_order_relaxed);
                        break;
                    }
                }
            }
        }
        return;
    }

    RuntimeSettings& settings = s_runtime_draft;
    if (tab == kControlsTab) {
        using galaxy::input::ControlScheme;
        const ControlsRowInfo info = controls_row(row);
        if (ui::change_tuning(info.kind, s_controls_draft.tune(s_controls_scheme), controls_sensors(), delta) ||
            ui::change_touch(info.kind, touch_draft_settings(), delta)) {
            return;
        }
        switch (info.kind) {
        case ControlsRow::InputMode: {
#if defined(NEBULA_SETTINGS_PHONE)
            static constexpr RuntimeInputMode kModes[] = {RuntimeInputMode::Auto, RuntimeInputMode::Phone,
                                                          RuntimeInputMode::Controller, RuntimeInputMode::KeyboardMouse,
                                                          RuntimeInputMode::RealWiimote, RuntimeInputMode::WiimoteMotion};
#else
            static constexpr RuntimeInputMode kModes[] = {RuntimeInputMode::Auto, RuntimeInputMode::KeyboardMouse,
                                                          RuntimeInputMode::Controller, RuntimeInputMode::RealWiimote,
                                                          RuntimeInputMode::WiimoteMotion};
#endif
            // The Wii Remote modes close the list; without a link (macOS, Linux, iOS) the list stops before them.
            constexpr unsigned kCount = static_cast<unsigned>(std::size(kModes)) - (galaxy::host::wiimote_link::kBuilt ? 0u : 2u);
            static_assert(kModes[std::size(kModes) - 2u] == RuntimeInputMode::RealWiimote &&
                          kModes[std::size(kModes) - 1u] == RuntimeInputMode::WiimoteMotion);
            unsigned index = 0u;
            for (unsigned i = 0; i < kCount; ++i) {
                if (kModes[i] == s_input_mode_draft) index = i;
            }
            s_input_mode_draft = kModes[step(index, kCount)];
            refresh_controls_devices(true);
            return;
        }
        case ControlsRow::Device: {
            refresh_controls_devices(true);
            if (s_controls_devices.count == 0u) return;
            const unsigned current = static_cast<unsigned>(
                galaxy::input::resolve_device(s_controls_devices, s_controls_device));
            const unsigned next = step(current, static_cast<unsigned>(s_controls_devices.count));
            s_controls_device = s_controls_devices.entries[next].key;
            s_controls_scheme = s_controls_device.scheme;
            return;
        }
        case ControlsRow::Binding:
            if (delta > 0) start_controls_capture(info.target);
            return;
        case ControlsRow::ModAction:
            if (delta > 0) start_controls_capture_at(kModCaptureBase + info.action);
            return;
        case ControlsRow::CoStar: {
            // A runtime setting: drafted with the others and applied with them (runtime_draft_changes).
            RuntimeSettings& runtime = s_runtime_draft;
            runtime.co_star = !runtime.co_star;
            return;
        }
        case ControlsRow::PhonePointer:
        case ControlsRow::PhoneGyroSensitivity:
        case ControlsRow::PhoneInvertX:
        case ControlsRow::PhoneInvertY:
        case ControlsRow::PhoneTilt:
        case ControlsRow::PhoneShake:
        case ControlsRow::PhoneShakeSensitivity: {
            (void)ui::change_phone_motion(info.kind, s_runtime_draft, delta);
            return;
        }
        case ControlsRow::DeviceMotion: {
            RuntimeSettings& runtime = s_runtime_draft;
            runtime.device_motion = static_cast<galaxy::DeviceMotionUse>(
                (static_cast<int>(runtime.device_motion) + (delta > 0 ? 1 : 2)) % 3);
            return;
        }
        case ControlsRow::PairJoyCon:
            if (delta > 0) open_joycon_pairing();
            return;
        case ControlsRow::PhoneRecentre:
            if (delta > 0) galaxy::input::g_recentre_asked.store(true, std::memory_order_relaxed);
            return;
        case ControlsRow::ArrangeTouch:
            if (delta > 0) galaxy::host::arrange_touch_controls();
            return;
        case ControlsRow::TouchPlaces:
            // Pressed again: kept as they are.
            if (delta > 0) s_transaction.draft().reset_touch_places = !s_transaction.draft().reset_touch_places;
            return;
        case ControlsRow::Reset:
            if (delta > 0) {
                s_controls_draft.table(s_controls_scheme) =
                    galaxy::input::default_binding_table(s_controls_scheme);
                s_controls_draft.tune(s_controls_scheme) =
                    galaxy::input::default_scheme_tuning(s_controls_scheme);
                // The mods' actions back to following their game controls.
                for (const auto& action : mod_action_list()) {
                    mod_binds_draft(s_controls_scheme)[mod_action_key(action)] = {};
                }
                s_runtime_draft.device_motion = galaxy::DeviceMotionUse::Auto;  // one value, a row of this page as of every controller's
            }
            return;
        default: return;  // the remote's status: shown only
        }
        return;
    }
    if (tab == 3u) {
        float* const gains[] = {&settings.audio.master, &settings.audio.music,
                                &settings.audio.sfx, &settings.audio.voice,
                                &settings.audio.ambience, &settings.audio.cutscene,
                                &settings.audio.wiimote_speaker};
        if (row == std::size(gains)) {
            // The values the device's speakers can play, in both directions (speaker_law.h).
            settings.audio.speakers =
                galaxy::audio::next_offered_speakers(settings.audio.speakers, delta, galaxy::audio::device_speakers());
            return;
        }
        const auto turned = [delta](auto value, auto last) {
            const int count = static_cast<int>(last) + 1;
            return static_cast<decltype(value)>((static_cast<int>(value) + delta + count) % count);
        };
        switch (row) {
        case kAudioProfileRow: settings.audio.profile = turned(settings.audio.profile, SoundProfile::Native); return;
        case kAudioSpaceRow: settings.audio.space = turned(settings.audio.space, SoundSpace::OpenSpace); return;
        case kAudioHeadphonesRow: settings.audio.headphones = !settings.audio.headphones; return;
        default: break;
        }
        if (row >= std::size(gains)) return;
        *gains[row] = step_gain(*gains[row], delta);
    }
}

// The selection a row on, past headings. `wrap`: from the last row to the first and back; else it stays at the end.
void move_native_setting_row(int delta, bool wrap) {
    end_controls_capture();
    s_native_settings_button_row.store(~0u, std::memory_order_relaxed);
    const unsigned tab =
        s_native_settings_tab.load(std::memory_order_relaxed) %
        kNativeSettingsTabCount;
    const unsigned count = native_settings_row_count(tab);
    if (count == 0u) {
        s_native_settings_row.store(0u, std::memory_order_relaxed);
        return;
    }
    const int from = static_cast<int>(s_native_settings_row.load(std::memory_order_relaxed));
    int row = from;
    for (unsigned tries = 0u; tries < count; ++tries) {
        row += delta;
        if (row < 0 || row >= static_cast<int>(count)) {
            if (!wrap) {
                return;  // no row past the end: the selection stays
            }
            row = row < 0 ? static_cast<int>(count) - 1 : 0;
        }
        if (!native_settings_heading(tab, static_cast<unsigned>(row))) {
            break;
        }
    }
    s_native_settings_row.store(static_cast<unsigned>(row), std::memory_order_relaxed);
}

// The selection never rests on a heading or past the page's end.
void settle_native_settings_row() {
    const unsigned tab = s_native_settings_tab.load(std::memory_order_relaxed) % kNativeSettingsTabCount;
    const unsigned count = native_settings_row_count(tab);
    unsigned row = std::min(s_native_settings_row.load(std::memory_order_relaxed), count == 0u ? 0u : count - 1u);
    while (row + 1u < count && native_settings_heading(tab, row)) {
        ++row;
    }
    s_native_settings_row.store(row, std::memory_order_relaxed);
}

void cycle_native_settings_tab(int delta) {
    if (settings_subflow_locked()) return;
    end_controls_capture();
    s_native_settings_button_row.store(~0u, std::memory_order_relaxed);
    const ShownTabs shown = shown_tabs();
    int place = static_cast<int>(shown_position(s_native_settings_tab.load(std::memory_order_relaxed) % kNativeSettingsTabCount));
    place = (place + delta) % static_cast<int>(shown.count);
    if (place < 0) {
        place += static_cast<int>(shown.count);
    }
    const int tab = static_cast<int>(shown.tabs[place]);
    s_native_settings_tab.store(
        static_cast<unsigned>(tab), std::memory_order_relaxed);
    unsigned first = 0u;
    const unsigned count = native_settings_row_count(static_cast<unsigned>(tab));
    while (first + 1u < count && native_settings_heading(static_cast<unsigned>(tab), first)) {
        ++first;
    }
    s_native_settings_row.store(first, std::memory_order_relaxed);
}

void deny_asks();
void end_text_edit(bool keep);
bool text_edit_key(std::uintptr_t key, bool was_down, bool accept, bool from_pad);
extern std::atomic<bool> s_text_editing;
std::atomic<bool> s_last_key_from_pad{false};  // the menu's last key came from a pad

void set_native_settings_visible(bool visible) {
    const std::lock_guard<std::recursive_mutex> lock(s_native_settings_mutex);
    if (!visible && s_native_settings_visible.load(std::memory_order_relaxed) && saves_import_holds_menu()) {
        std::cerr << "[settings] the menu stays open: a save import is being written" << std::endl;
        return;
    }
    s_settings_leave_asking = false;
    s_leave_mod.clear();
    s_back_from_mod.clear();
    s_settings_held = false;
    if (visible && !s_native_settings_visible.load(std::memory_order_relaxed)) {
        // A fresh draft, monitor list and controller list each time the menu opens.
        s_settings_monitors = host_window::settings_monitors();
        settle_settings_apply(true);
        end_controls_capture();
        revert_mods_draft();
        s_transaction.begin(s_settings_host);
        forget_graphics_link();
        refresh_controls_devices(true);
        settle_native_settings_row();
        ui::benchmark_menu::refresh();
        ask_missing_denoiser();
#if defined(_WIN32) && defined(_M_X64)
        // The renderer check, started with the window (open_game_window); here for a hidden window, which does not.
        (void)renderer_check();
#endif
    }
    if (!visible) {
        ui::benchmark_menu::close();
        ui::hdr_calibration::close();
        s_hdr_calibration_due = false;
        // A mod's request screen left unanswered is the player's no (services/mods.md 9, services/save.md 8).
        deny_asks();
        end_text_edit(false);
        close_retro_phone();
        s_retro_ask_sign_out.store(false, std::memory_order_relaxed);
        // Closing discards an unapplied draft, an unconfirmed display, an
        // unanswered DLSS question and controls being arranged.
        close_joycon_pairing();
        if (galaxy::host::touch_arranging()) {
            galaxy::host::finish_arranging_touch_controls(false);
        }
        dlss_dismiss_prompt();
        settle_settings_apply(true);
        revert_display_settings();
        end_controls_capture();
        revert_mods_draft();
        s_transaction.begin(s_settings_host);
        forget_graphics_link();
        s_close_after_apply = false;
        flush_native_settings_if_dirty();
    }
    if (s_native_settings_visible.exchange(visible, std::memory_order_relaxed) != visible) {
        std::cerr << (visible ? "[settings] overlay open" : "[settings] overlay closed") << std::endl;
    }
}

// Binds a mouse button while a keyboard-scheme row waits for an input.
bool native_settings_capture_mouse_button(galaxy::input::MouseButton button) {
    const std::lock_guard<std::recursive_mutex> lock(s_native_settings_mutex);
    if (!s_native_settings_visible.load(std::memory_order_relaxed) || !capturing_a_key() ||
        s_capture_target == kScreenshotKeyCapture) {
        return false;
    }
    finish_controls_capture({galaxy::input::SourceKind::Mouse, static_cast<std::uint8_t>(button)});
    return true;
}

// The selected row of a page of rows is one whose value is a key (SettingsRow::input: General's screenshot key).
bool selected_row_takes_a_key(unsigned tab) {
    if (!settings_page_tab(tab)) return false;
    const std::vector<SettingsRow> page = settings_page(tab, s_settings_draft, s_runtime_draft, get_render_feature_caps());
    const unsigned row = s_native_settings_row.load(std::memory_order_relaxed);
    return row < page.size() && page[row].input;
}

// Keys on the CONTROLS page that differ from the other pages: Enter/A on a
// binding row waits for an input, Backspace/X clears it, Space/Y applies.
// Returns true when the key was handled here.
bool handle_controls_key(std::uintptr_t key, bool was_down, bool from_pad) {
    if (key == galaxy::host::kBindingCaptureKey) {
        if (const auto source = galaxy::host::take_controller_binding_capture()) {
            finish_controls_capture(*source);
        }
        return true;
    }
    expire_controls_capture();
    if (!from_pad && was_down && s_capture_key_held) {
        return true;
    }
    if (controls_capturing()) {
        // A controller's B ends a keyboard row's wait; in a controller row's wait every button is the row's.
        if (key == VK_ESCAPE && (!from_pad || capturing_a_key())) {
            s_capture_key_held = !from_pad;
            end_controls_capture();
        } else if (capturing_a_key() && !from_pad && !was_down) {
            s_capture_key_held = true;
            const std::uint32_t vk = s_handled_key_normalized != 0u ? s_handled_key_normalized
                                                                    : static_cast<std::uint32_t>(key);
            finish_controls_capture({galaxy::input::SourceKind::Key, static_cast<std::uint8_t>(vk & 0xffu)});
        }
        return true;
    }
    const unsigned tab = s_native_settings_tab.load(std::memory_order_relaxed) % kNativeSettingsTabCount;
    if (tab != kControlsTab) {
        // A page's row whose value is a key, as a binding's row below.
        if ((key != VK_SPACE && key != VK_BACK) || !selected_row_takes_a_key(tab)) return false;
        if (key == VK_SPACE) {
            if (from_pad) return false;  // Y applies
            if (!was_down) adjust_native_setting(1);
        } else if (!was_down) {
            set_screenshot_key(0u);
        }
        return true;
    }
    const ControlsRowInfo info = controls_row(s_native_settings_row.load(std::memory_order_relaxed));
    switch (key) {
    case VK_SPACE:
        // The row's, as on every other page (below): a binding row's adds an input, and Space applies nothing (S-16).
        // Enter is not taken here: it applies, as on every other page (it added an input too until 12-17, and with
        // Space the row's no key applied from a binding row, while the hints named Space for Apply: mod test 2504).
        if (was_down) return true;
        if (from_pad || settings_display_confirming()) return false;  // Y applies
        if (info.kind == ControlsRow::Binding) {
            start_controls_capture(info.target);
            return true;
        }
        if (info.kind == ControlsRow::ModAction) {
            start_controls_capture_at(kModCaptureBase + info.action);
            return true;
        }
        if (info.kind == ControlsRow::Reset || info.kind == ControlsRow::PairJoyCon || info.kind == ControlsRow::ArrangeTouch ||
            info.kind == ControlsRow::TouchPlaces || info.kind == ControlsRow::PhoneRecentre) {
            adjust_native_setting(1);
            return true;
        }
        return false;
    case VK_BACK:
        if (info.kind == ControlsRow::Binding) {
            if (!was_down) {
                s_controls_draft.table(s_controls_scheme)[info.target] = {};
                std::cerr << "[settings] clear " << galaxy::input::control_scheme_id(s_controls_scheme) << '.'
                          << galaxy::input::game_input_id(info.target) << '\n';
            }
            return true;
        }
        if (info.kind == ControlsRow::ModAction) {
            // Back to following its game control.
            const std::vector<galaxy::input::mod_actions::Listed> actions = mod_action_list();
            if (!was_down && info.action < actions.size()) {
                mod_binds_draft(s_controls_scheme)[mod_action_key(actions[info.action])] = {};
                std::cerr << "[settings] clear " << galaxy::input::control_scheme_id(s_controls_scheme) << ".mod "
                          << mod_action_key(actions[info.action]) << '\n';
            }
            return true;
        }
        return false;
    default:
        return false;
    }
}

// The selected row's buttons: a page's row of buttons, or the CONTROLS page's reset.
std::size_t selected_settings_buttons() {
    const unsigned tab = s_native_settings_tab.load(std::memory_order_relaxed) % kNativeSettingsTabCount;
    const unsigned row = s_native_settings_row.load(std::memory_order_relaxed);
    if (tab == kControlsTab) {
        const ControlsRow kind = controls_row(row).kind;
        return kind == ControlsRow::Reset || kind == ControlsRow::PairJoyCon || kind == ControlsRow::ArrangeTouch ||
                       kind == ControlsRow::TouchPlaces || kind == ControlsRow::PhoneRecentre
                   ? 1u
                   : 0u;
    }
    if (tab == kAudioTab) {
        return row == kAudioResetRow ? 1u : 0u;
    }
    if (!settings_page_tab(tab)) {
        return 0u;
    }
    const std::vector<SettingsRow> page = settings_page(tab, s_settings_draft, s_runtime_draft, get_render_feature_caps());
    return row < page.size() ? page[row].buttons.size() : 0u;
}

unsigned selected_row_key() {
    return (s_native_settings_tab.load(std::memory_order_relaxed) % kNativeSettingsTabCount) << 16u |
           s_native_settings_row.load(std::memory_order_relaxed);
}

unsigned selected_settings_button() {
    return s_native_settings_button_row.load(std::memory_order_relaxed) == selected_row_key()
               ? s_native_settings_button.load(std::memory_order_relaxed)
               : 0u;
}

void select_settings_button(unsigned button) {
    s_native_settings_button.store(button, std::memory_order_relaxed);
    s_native_settings_button_row.store(selected_row_key(), std::memory_order_relaxed);
}

// Presses the selected row's button `button`, logged with the row's label and the button's word.
void press_settings_button(unsigned button) {
    const std::lock_guard<std::recursive_mutex> lock(s_native_settings_mutex);
    const unsigned tab = s_native_settings_tab.load(std::memory_order_relaxed) % kNativeSettingsTabCount;
    const unsigned row = s_native_settings_row.load(std::memory_order_relaxed);
    select_settings_button(button);
    if (tab == kControlsTab) {
        adjust_native_setting(1);
        return;
    }
    if (tab == kAudioTab) {
        if (row == kAudioResetRow) {
            // Every volume and the output as a new install has them; saved with Apply.
            s_runtime_draft.audio = RuntimeAudioSettings{};
            std::cerr << "[settings] AUDIO: RESET\n";
        }
        return;
    }
    if (!settings_page_tab(tab) || settings_display_confirming()) {
        return;
    }
    const std::vector<SettingsRow> page = settings_page(tab, s_settings_draft, s_runtime_draft, get_render_feature_caps());
    if (row >= page.size() || button >= page[row].buttons.size() || !page[row].press) {
        return;
    }
    std::cerr << "[settings] " << page[row].label << ": " << page[row].buttons[button] << '\n';
    page[row].press(s_settings_draft, button);
}

// A setting along a range, as its slider shows it: its steps from the first value and the step it is at; no steps for
// any other row. The mix's volumes run 0 to 200% in fives, the controls' numbers as adjust_native_setting steps them.
struct SliderPlace {
    unsigned steps = 0u;
    unsigned at = 0u;
};

SliderPlace settings_slider(unsigned tab, unsigned row, const std::vector<SettingsRow>& page, const std::vector<ControlsRowInfo>& controls) {
    SliderPlace place;
    if (settings_page_tab(tab)) {
        if (row < page.size()) {
            place.steps = page[row].slider_steps;
            place.at = page[row].slider_at;
        }
        return place;
    }
    const auto along = [&place](float value, float first, float step, float last) {
        place.steps = static_cast<unsigned>(std::lround((last - first) / step));
        place.at = static_cast<unsigned>(std::clamp(std::lround((value - first) / step), 0l, static_cast<long>(place.steps)));
    };
    if (tab == 3u) {
        const RuntimeSettings& settings = s_runtime_draft;
        const float gains[] = {settings.audio.master, settings.audio.music, settings.audio.sfx, settings.audio.voice,
                               settings.audio.ambience, settings.audio.cutscene, settings.audio.wiimote_speaker};
        if (row < std::size(gains)) along(gains[row], 0.0f, 0.05f, 2.0f);
        return place;
    }
    if (tab != kControlsTab) return place;
    const galaxy::input::SchemeTuning& tuning = s_controls_draft.tune(s_controls_scheme);
    switch (row < controls.size() ? controls[row].kind : ControlsRowInfo{}.kind) {
    case ControlsRow::PointerSpeed: along(tuning.pointer_speed, 0.2f, 0.2f, 6.0f); break;
    case ControlsRow::StickDeadzone: along(tuning.stick_deadzone, 0.0f, 0.02f, 0.5f); break;
    case ControlsRow::StickOuter: along(tuning.stick_outer, 0.5f, 0.02f, 1.0f); break;
    case ControlsRow::StickCurve: along(tuning.stick_curve, 1.0f, 0.1f, 3.0f); break;
    case ControlsRow::TriggerThreshold: along(tuning.trigger_threshold, 0.05f, 0.05f, 0.95f); break;
    case ControlsRow::PointerDeadzone: along(tuning.pointer_deadzone, 0.0f, 0.02f, 0.5f); break;
    case ControlsRow::PointerHide: along(tuning.pointer_hide_seconds, 0.0f, 1.0f, 30.0f); break;
    case ControlsRow::VibrationStrength: along(static_cast<float>(tuning.rumble), 10.0f, 10.0f, 100.0f); break;
    case ControlsRow::ShakeSensitivity:
        along(static_cast<float>(tuning.shake_sensitivity), 1.0f, 1.0f, static_cast<float>(galaxy::input::kShakeSensitivitySteps));
        break;
    case ControlsRow::GyroSensitivity: along(tuning.gyro_sensitivity, 0.2f, 0.1f, 5.0f); break;
    case ControlsRow::TouchSensitivity: along(tuning.touch_sensitivity, 0.2f, 0.1f, 5.0f); break;
    case ControlsRow::TouchOpacity:
        along(static_cast<float>(std::clamp(touch_draft_settings().opacity, 20u, 100u)), 20.0f, 10.0f, 100.0f);
        break;
    default: break;
    }
    return place;
}

// The selected setting's slider moved to step `target` (the pointer dragging it), stepped there as Left and Right would.
void set_slider(unsigned target) {
    const std::lock_guard<std::recursive_mutex> lock(s_native_settings_mutex);
    const unsigned tab = s_native_settings_tab.load(std::memory_order_relaxed) % kNativeSettingsTabCount;
    const unsigned row = s_native_settings_row.load(std::memory_order_relaxed);
    const auto place = [&] {
        return settings_slider(tab, row, settings_page_tab(tab) ? settings_page(tab, s_settings_draft, s_runtime_draft,
                                                                                get_render_feature_caps())
                                                                  : std::vector<SettingsRow>{},
                               tab == kControlsTab ? controls_rows() : std::vector<ControlsRowInfo>{});
    };
    const auto text = [tab, row] {
        return native_settings_row_text(tab, row, s_settings_draft, s_runtime_draft, get_render_feature_caps());
    };
    const std::string before = text();
    SliderPlace now = place();
    target = std::min(target, now.steps);
    if (settings_page_tab(tab)) {
        const std::vector<SettingsRow> page = settings_page(tab, s_settings_draft, s_runtime_draft, get_render_feature_caps());
        if (row < page.size() && page[row].slide) {
            if (now.at != target) page[row].slide(s_settings_draft, target);
            return;
        }
    }
    if (tab == 3u && now.steps != 0u && now.at != target) {
        // A volume straight to its step.
        RuntimeSettings& settings = s_runtime_draft;
        float* const gains[] = {&settings.audio.master, &settings.audio.music,    &settings.audio.sfx,
                                &settings.audio.voice,  &settings.audio.ambience, &settings.audio.cutscene,
                                &settings.audio.wiimote_speaker};
        if (row < std::size(gains)) {
            *gains[row] = static_cast<float>(target) * 0.05f;
        }
    }
    for (unsigned guard = 0u; tab != 3u && now.steps != 0u && now.at != target && guard < 64u; ++guard) {
        adjust_native_setting_unlogged(now.at < target ? 1 : -1);
        const unsigned was = now.at;
        now = place();
        if (now.at == was) break;
    }
    const std::string after = text();
    if (after != before) {
        std::cerr << "[settings] " << after << '\n';
    }
}

// Closing: at once, or with changes not applied, after asking (apply them, discard them, or stay).
void request_native_settings_close() {
    const std::lock_guard<std::recursive_mutex> lock(s_native_settings_mutex);
    settle_settings_apply(true);  // what is being written is no change left to ask about
    if (pending_settings_changes() != 0u) {
        s_leave_changes = settings_changes();
        s_leave_mod.clear();
        s_leave_page = 0u;
        s_settings_leave_asking = true;
        return;
    }
    set_native_settings_visible(false);
}

// Back from a mod's page or the log. A Settings page with a draft asks first, as leaving the menu does.
void back_from_mod_screen() {
    settle_settings_apply(true);  // what is being written is no change left to ask about
    if (const std::string id = mod_settings_open_pending(); !id.empty()) {
        s_leave_changes = mod_settings_changes(id);
        s_leave_mod = id;
        s_leave_page = 0u;
        s_settings_leave_asking = true;
        return;
    }
    close_mod_options(s_settings_draft);
}

bool handle_native_settings_key(std::uintptr_t key, bool was_down, bool from_pad = false) {
    // A controller's Menu alone: F1's in the settings menu (it answers no question), Escape's everywhere else.
    if (key == galaxy::input::settings_pad::kKeyMenu) {
        const bool settings = s_native_settings_visible.load(std::memory_order_relaxed) && !galaxy::bench::running() &&
                              !s_home_menu.visible.load(std::memory_order_acquire) &&
                              s_settings_drawn_by_game.load(std::memory_order_acquire);
        key = settings ? VK_F1 : VK_ESCAPE;
    }
    // A benchmark runs: its panel has the keys. Escape (a controller's B or Menu, Android's back) stops it; no menu
    // opens over it, and the game, which plays nothing then, gets no key.
    if (galaxy::bench::running()) {
        if (!was_down && key == VK_ESCAPE) galaxy::bench::stop();
        if (!from_pad) galaxy::host::note_keyboard_input();
        s_last_key_from_pad.store(from_pad, std::memory_order_relaxed);
        return true;
    }
    if (s_home_menu.visible.load(std::memory_order_acquire)) {
        return handle_home_menu_key(key, was_down);
    }
    // Opened before the game's menu is built (the boot's first seconds): held until the game first asks for its view.
    // F1 and Escape close it; every other key waits.
    if (s_native_settings_visible.load(std::memory_order_relaxed) &&
        !s_settings_drawn_by_game.load(std::memory_order_acquire)) {
        if (!was_down && (key == VK_F1 || key == VK_ESCAPE)) {
            set_native_settings_visible(false);
        }
        return true;
    }
    // A controller's A changes the selected setting, as Right does, and presses the selected button.
    const bool accept = key == galaxy::input::settings_pad::kKeyAccept;
    if (accept) {
        key = VK_RIGHT;
    }
    const std::lock_guard<std::recursive_mutex> lock(s_native_settings_mutex);
    if (!from_pad) {
        galaxy::host::note_keyboard_input();
    }
    if (s_settings_leave_asking && (key == galaxy::input::settings_pad::kKeyRowsBack || key == galaxy::input::settings_pad::kKeyRowsOn)) {
        key = key == galaxy::input::settings_pad::kKeyRowsBack ? VK_PRIOR : VK_NEXT;
    }
    // A screenful of rows at once (the right stick), and the list's two ends (Home and End): the arrows again and again,
    // as a held one, so every screen takes them as it takes those and the list stops at its ends.
    if (!from_pad && !was_down) {
        s_capture_key_held = false;
    }
    // Home and End are a waiting row's input, not the list's ends.
    if (const ui::MenuMove move = ui::menu_move(key, from_pad);
        move.steps != 0u && !controls_capturing() && s_native_settings_visible.load(std::memory_order_relaxed) &&
        !s_text_editing.load(std::memory_order_acquire)) {
        for (unsigned step = 0u; step < move.steps; ++step) {
            const unsigned row = s_native_settings_row.load(std::memory_order_relaxed);
            (void)handle_native_settings_key(move.back ? VK_UP : VK_DOWN, true, from_pad);
            if (s_native_settings_row.load(std::memory_order_relaxed) == row) break;
        }
        return true;
    }
    s_last_key_from_pad.store(from_pad, std::memory_order_relaxed);
    if (s_text_editing.load(std::memory_order_acquire) && s_native_settings_visible.load(std::memory_order_relaxed)) {
        return text_edit_key(key, was_down, accept, from_pad);
    }
    settle_settings_apply(false);
    if (key == galaxy::host::kBindingCaptureKey && !s_native_settings_visible.load(std::memory_order_relaxed)) {
        (void)galaxy::host::take_controller_binding_capture();
        return true;
    }
    if (galaxy::host::touch_arranging() && s_native_settings_visible.load(std::memory_order_relaxed)) {
        // The on-screen controls' editor: Enter, Space or Y saves the places, Backspace or X puts every control where
        // the game places it (kept with Save), Escape or B cancels. The rest (F1 too) waits; the controls are dragged on
        // the screen itself.
        if (!was_down) {
            if (key == VK_RETURN || key == VK_SPACE) {
                galaxy::host::finish_arranging_touch_controls(true);
                std::cerr << "[settings] ON-SCREEN CONTROLS: SAVE\n";
            } else if (key == VK_BACK) {
                galaxy::host::reset_arranged_touch_controls();
                std::cerr << "[settings] ON-SCREEN CONTROLS: RESET\n";
            } else if (key == VK_ESCAPE) {
                galaxy::host::finish_arranging_touch_controls(false);
                std::cerr << "[settings] ON-SCREEN CONTROLS: CANCEL\n";
            }
        }
        return true;
    }
    if (s_joycon_pairing && s_native_settings_visible.load(std::memory_order_relaxed)) {
        // The Pair Joy-Con screen: its one answer (Back) is Escape, B, A, Enter, Space or Backspace; the rest (F1 too)
        // waits (a paired Joy-Con's L and R must not turn the pages meanwhile).
        if (!was_down && (accept || key == VK_ESCAPE || key == VK_RETURN || key == VK_SPACE || key == VK_BACK)) {
            close_joycon_pairing();
        }
        return true;
    }
    if (s_settings_leave_asking && s_native_settings_visible.load(std::memory_order_relaxed)) {
        // Changes not applied: Enter, Space or Y applies them and closes, Backspace or X discards them and closes,
        // Escape or B goes back to the page; the arrows, the shoulders and the right stick turn the list of changes.
        // Every other key (F1 too: MODQA-063) waits for the answer.
        if (was_down) {
            return true;
        }
        if (key == VK_RIGHT && accept) key = VK_RETURN;
        const unsigned pages = ui::change_pages(s_leave_changes.size(), ui::kChangesAPage);
        if (key == VK_DOWN || key == VK_RIGHT || key == VK_NEXT) s_leave_page = std::min(s_leave_page + 1u, pages - 1u);
        if (key == VK_UP || key == VK_LEFT || key == VK_PRIOR) s_leave_page -= s_leave_page != 0u ? 1u : 0u;
        // Asked on a mod's Settings page, the answers leave that page, not the menu: Apply applies, Discard drops that
        // page's draft alone.
        if (key == VK_RETURN || key == VK_SPACE) {
            s_settings_leave_asking = false;
            // It closes once the files hold the changes (settle_settings_apply), unless something then waits for an answer.
            if (s_leave_mod.empty()) {
                s_close_after_apply = true;
            } else {
                s_back_from_mod = std::exchange(s_leave_mod, std::string());
            }
            apply_native_settings_draft();
        } else if (key == VK_BACK) {
            s_settings_leave_asking = false;
            if (const std::string id = std::exchange(s_leave_mod, std::string()); !id.empty()) {
                revert_mod_settings(id);
                leave_mod_page(id);
            } else {
                revert_native_settings_draft();
                set_native_settings_visible(false);
            }
        } else if (key == VK_ESCAPE) {
            s_settings_leave_asking = false;
            s_leave_mod.clear();
        }
        return true;
    }
    if (s_native_settings_visible.load(std::memory_order_relaxed)) {
        // Keep the new display? Enter, Space, Y or A keeps it, Escape or B goes back to the old one. Nothing else reaches
        // the page under the question (its rows, its pages, Undo, F1) while it counts down.
        expire_display_confirmation();
        if (settings_display_confirming()) {
            if (!was_down && key == VK_ESCAPE) {
                revert_display_settings();
            } else if (!was_down && (key == VK_RETURN || key == VK_SPACE || accept)) {
                keep_display_settings();
            }
            return true;
        }
    }
    // A window's keys. F1 answers no question (ui/settings_lock.h): only a mod's ABOUT, which shows something, goes back
    // with it; the questions take it and do nothing; the calibration and the benchmark's window leave it to the lock
    // below.
    if (s_native_settings_visible.load(std::memory_order_relaxed) &&
        ((key != VK_F1 && ui::hdr_calibration::key(accept ? galaxy::input::settings_pad::kKeyAccept : key, was_down)) ||
         retro_phone_key(key, was_down) || mod_question_key(key, was_down) || dlss_prompt_key(key, was_down) || restart_ask_key(key, was_down) ||
         (key != VK_F1 && ui::benchmark_menu::key(accept ? galaxy::input::settings_pad::kKeyAccept : key, was_down,
                                                  show_controls_message)))) {
        // Run benchmark started the run: the menu closes, its draft not applied (the run measures the settings in use).
        if (galaxy::bench::running()) {
            revert_native_settings_draft();
            set_native_settings_visible(false);
        }
        return true;
    }
    if (key != VK_F1 && s_native_settings_visible.load(std::memory_order_relaxed) &&
        handle_controls_key(key, was_down, from_pad)) {
        return true;
    }
    if (key == VK_RETURN && !was_down && !s_native_settings_visible.load(std::memory_order_relaxed) &&
        galaxy::host::input_missing_shown()) {
        set_native_settings_visible(true);
        return true;
    }
    if (key == VK_F1) {
        if (was_down) {
            return true;
        }
        const bool visible = s_native_settings_visible.load(
            std::memory_order_relaxed);
        // Never past a window or a screen of its own: a screen that only shows something (a mod's page, the log, an
        // import's result) goes back as Escape does; a question waits for its answer. Launcher mode's update notice asks
        // first: the menu does not open over it.
        const int launcher = galaxy::ui::launcher_view();
        const bool notice = launcher >= 0 && (static_cast<unsigned>(launcher) & galaxy::ui::LauncherModel::kNoticePage) != 0u;
        switch (ui::settings_key_route(visible ? settings_flow() : ui::SettingsFlow{}, ui::SettingsKey::F1, visible, notice)) {
        case ui::SettingsKeyRoute::Close: request_native_settings_close(); break;
        case ui::SettingsKeyRoute::Open: set_native_settings_visible(true); break;
        case ui::SettingsKeyRoute::Done: close_import_page(s_settings_draft); break;
        case ui::SettingsKeyRoute::Back: back_from_mod_screen(); break;
        default: break;
        }
        return true;
    }
    if (!s_native_settings_visible.load(std::memory_order_relaxed)) {
        return galaxy::ui::launcher_key(key, was_down, accept);
    }
    if (card_grid_key(key, accept, was_down) || mods_page_key(key, accept, was_down)) {
        return true;
    }
    if (const ui::SettingsFlow flow = settings_flow(); ui::settings_locked(flow)) {
        // A window or a screen of its own: what it answers was taken above. Nothing here turns a page, applies or undoes
        // the page's changes, or closes the menu past it (ui/settings_lock.h).
        switch (ui::settings_key_route(flow, settings_key_of(key, accept), true, false)) {
        case ui::SettingsKeyRoute::Rows:
            break;  // up, down, left, right, A and Space on the screen's rows, below
        case ui::SettingsKeyRoute::Press:
            if (!was_down) {
                const std::size_t buttons = selected_settings_buttons();
                press_settings_button(std::min<unsigned>(selected_settings_button(), static_cast<unsigned>(buttons) - 1u));
            }
            return true;
        case ui::SettingsKeyRoute::Done:
            if (!was_down) close_import_page(s_settings_draft);
            return true;
        case ui::SettingsKeyRoute::Back:
            if (!was_down) back_from_mod_screen();
            return true;
        case ui::SettingsKeyRoute::Apply:
            if (!was_down) apply_native_settings_draft();
            return true;
        case ui::SettingsKeyRoute::Undo:
            if (was_down) return true;
            // X or Backspace: the page's draft dropped; with nothing to drop, back to the lists.
            if (const std::string id = mod_settings_open_pending(); !id.empty()) {
                revert_mod_settings(id);
                std::cerr << "[settings] reverted\n";
            } else {
                back_from_mod_screen();
            }
            return true;
        case ui::SettingsKeyRoute::Cancel:
            if (!was_down) cancel_screen(flow.screen);
            return true;
        default:
            return true;
        }
        if (key != VK_UP && key != VK_DOWN && key != VK_LEFT && key != VK_RIGHT && key != VK_SPACE) return true;
    }
    switch (key) {
    case VK_ESCAPE:
        // A press steps back once; held, it goes no further.
        if (was_down) {
            return true;
        }
        if (settings_display_confirming()) {
            revert_display_settings();
            return true;
        }
        request_native_settings_close();
        return true;
    case VK_RETURN:
        if (was_down) {
            return true;
        }
        if (settings_display_confirming()) {
            keep_display_settings();
        } else {
            apply_native_settings_draft();
        }
        return true;
    case VK_BACK:
        if (!was_down && !settings_display_confirming()) {
            revert_native_settings_draft();
        }
        return true;
    case VK_TAB:
    case VK_NEXT:
    case VK_PRIOR:
        cycle_native_settings_tab(galaxy::ui::settings_tab_key_step(key, false));
        return true;
    case VK_UP:
    case VK_DOWN:
        // A press goes round from the last row to the first; a held key's repeats stop at the end.
        move_native_setting_row(key == VK_UP ? -1 : 1, !was_down && !s_pad_key_repeat);
        return true;
    case VK_LEFT:
    case VK_RIGHT:
    case VK_SPACE: {
        // A row of buttons: left and right move between them, A or Space presses one (Right too when it is the only
        // one); held, only the moves repeat.
        const std::size_t buttons = selected_settings_buttons();
        if (buttons == 0u) {
            if (key == VK_SPACE) return false;
            adjust_native_setting(key == VK_LEFT ? -1 : 1);
            return true;
        }
        const unsigned button = std::min<unsigned>(selected_settings_button(), static_cast<unsigned>(buttons) - 1u);
        if (key == VK_SPACE || accept || (key == VK_RIGHT && buttons == 1u)) {
            if (!was_down) press_settings_button(button);
        } else if (key == VK_LEFT) {
            select_settings_button(button == 0u ? 0u : button - 1u);
        } else {
            select_settings_button(std::min<unsigned>(button + 1u, static_cast<unsigned>(buttons) - 1u));
        }
        return true;
    }
    default:
        return false;
    }
}

using ui::percent_text;
using ui::mods_ui_text;
using ui::upper_ascii;
using ui::settings_step;

// The HDR calibration's Save: the three levels as changes of the draft, applied or undone with the rest (S-1).
void save_hdr_calibration(const ui::hdr_calibration::Levels& levels) {
    const std::lock_guard<std::recursive_mutex> lock(s_native_settings_mutex);
    s_settings_draft.hdr_peak = levels.peak_nits;
    s_settings_draft.hdr_black = levels.black;
    s_settings_draft.paper_white = levels.paper_white_nits;
}

class WindowDisplayPageHost final : public ui::DisplayPageHost {
public:
    ui::DisplayPageState query(const RenderConfig& render) const override {
        ui::DisplayPageState state;
        const host_window::SettingsMonitor* current = settings_monitor(render);
        for (std::size_t i = 0; i < s_settings_monitors.size(); ++i) {
            const auto& monitor = s_settings_monitors[i];
            state.monitors.push_back({monitor.id, monitor.name});
            if (&monitor == current) state.current_monitor = i;
        }
#if defined(NEBULA_SETTINGS_PHONE)
        state.fullscreen_only = true;
#endif
        state.fast_offered = get_render_feature_caps().present_fast.settings_exposed;
        {
            const DisplayHdr hdr = get_display_hdr();
            state.hdr_offered = ui::hdr_offered(get_render_feature_caps().hdr_output, hdr.available, hdr.switchable);
            state.hdr_display_on = hdr.available;
            state.hdr_active = hdr.active;
            state.hdr_in_use = get_render_config_chosen().hdr;
#if defined(_WIN32)
            state.hdr_refused = render::os_hdr::refused();
#endif
            state.ten_bit_offered = get_render_feature_caps().ten_bit_output.settings_exposed;
            state.ten_bit_in_use = get_render_config_chosen().ten_bit_output;
            state.ten_bit_active = hdr.ten_bit;
        }
        state.output_size = settings_output_size(render);
        state.window_sizes = settings_window_sizes(current, render.aspect_mode);
        state.frame_rates = settings_frame_rate_caps(render);
        return state;
    }
    void changed(ui::DisplayChange change, RenderConfig& draft) const override {
        if ((change == ui::DisplayChange::Mode || change == ui::DisplayChange::Aspect) &&
            draft.display_mode == kDisplayWindowed && draft.aspect_mode != 0u) snap_window_size(draft);
        if (change != ui::DisplayChange::Aspect) sanitize_settings_draft(draft);
        if (change == ui::DisplayChange::Monitor) normalize_interpolation(draft);
    }
    void calibrate_hdr(const RenderConfig& render) const override {
        ui::hdr_calibration::open(render, get_display_hdr(), save_hdr_calibration);
    }
};

std::vector<SettingsRow> display_page(const RenderConfig& render) {
    static const WindowDisplayPageHost host;
    return ui::display_page(render, host);
}

void open_folder_in_explorer(const std::filesystem::path& folder);

class WindowGraphicsPageHost final : public ui::GraphicsPageHost {
public:
    ui::GraphicsPageState query(const RenderConfig& render) const override {
        ui::GraphicsPageState state{.can = graphics_capabilities(), .upscalers = available_upscalers(),
                                    .output_size = settings_output_size(render), .sizes = {}};
        if (const unsigned most = get_render_feature_caps().msaa_max_samples; most != 0u) state.msaa_max_samples = most;
        state.sizes = scene_extents(render, state.output_size, max_dimension());
        state.dlss_supported = host_window::upscaler_caps().dlss;
        state.dlss_installed = dlss_installed_now();
        state.xess_supported = host_window::upscaler_caps().xess;
        state.xess_installed = xess_installed_now();
        state.rr_download = rr_download_offered();
        state.dlss_frames_download = dlss_frames_download_offered();
        state.dlss_downloaded = dlss_downloaded_now();
        std::tie(state.upscaler_start, state.upscaler_seen) = ui::upscaler_start(render::upscaler_status(), render.upscaler);
        state.temporal_upscaling = temporal_upscaler(render) != 0u;
        state.curved_surfaces_offered = curved_surfaces_offered();
        state.dynamic_resolution_offered = dynamic_resolution_offered();
        state.folders_open = host_window::folders_open();
        state.device = {device_unified_memory(), state.output_size.second, static_cast<double>(settings_refresh_hz(render)),
                        static_cast<render::RefreshKind>(render::g_refresh_kind.load(std::memory_order_relaxed))};
        state.measured_fps = host_window::shown_hz();
        state.frame_rates = settings_frame_rate_caps(render, true);
        state.target_missed = g_target_missed.load(std::memory_order_relaxed);
        // The renderer's readiness is the applied setting's: said only while the draft still asks for ray tracing.
        if (const rt::RtReadiness ready = rt::rt_readiness(); ready.requested && !ready.active && render.chosen.look == Look::RayTraced) {
            state.rt_start = ui::RtStart::Preparing;
        }
        state.anti_aliasing_text = anti_aliasing_row_text(render.aa_mode, render.smaa_quality, get_post_process_status());
        if (render.texture_packs) {
            const auto packs = TexturePacks::summary();
            state.texture_packs = {packs.textures, packs.levels, packs.indexed, packs.dolphin, packs.unknown};
        }
        return state;
    }
    void open_folder(ui::GraphicsFolder folder) const override {
        open_folder_in_explorer(folder == ui::GraphicsFolder::TextureDumps ? texture_dump_directory() : movie_directory());
    }
};

const WindowGraphicsPageHost s_graphics_page_host;

std::vector<SettingsRow> graphics_page(const RenderConfig& render) { return ui::graphics_page(render, s_graphics_page_host); }

void forget_graphics_link() { s_graphics_page_host.forget_link(); }

// GAME > GALAXY SELECT: the galaxy and star the TRAVEL row goes to.
ui::AdvancedPageModel s_advanced_page;

// Mii import (GENERAL page): the last import's result and the Mii count (read again after an import).
std::mutex s_mii_mutex;
std::string s_mii_status;
std::atomic<int> s_mii_count{-1};
std::atomic<bool> s_mii_dialog_open{false};

// A picker or Explorer may open on the player's desktop: never from a hidden test run (logged instead).
bool opens_on_desktop(const char* what) {
    if (!hidden_window_mode_enabled()) {
        return true;
    }
    std::cerr << "[settings] not opened in a hidden run: " << what << '\n';
    return false;
}

// The file picker (the game keeps running): the files chosen are imported into the Mii database and the running game's.
void start_mii_import_dialog() {
    if (!opens_on_desktop("the Mii picker")) {
        return;
    }
    if (s_mii_dialog_open.exchange(true, std::memory_order_acq_rel)) {
        return;
    }
    host_window::pick_files(host_window::FilePick::Miis, [](galaxy::PickedFiles picked) {
        // A file chosen that the picker could not hand over is said with what the others gave (P-342).
        const std::string problem = galaxy::picked_files_problem(picked);
        if (!picked.files.empty() || !problem.empty()) {
            std::string message;
            if (!picked.files.empty()) (void)galaxy::host::import_mii_files(picked.files, &message);
            if (!problem.empty()) message = message.empty() ? problem : message + ". " + problem;
            std::cerr << "[settings] mii import: " << message << '\n';
            {
                const std::lock_guard<std::mutex> lock(s_mii_mutex);
                s_mii_status = message;
            }
            s_mii_count.store(-1, std::memory_order_release);
        }
        s_mii_dialog_open.store(false, std::memory_order_release);
    });
}

// A folder shown on the desktop (made if missing).
void open_folder_in_explorer(const std::filesystem::path& folder) {
    if (folder.empty()) {
        return;
    }
    if (!opens_on_desktop(galaxy::path_text(folder).c_str())) {
        return;
    }
    host_window::open_folder(folder);
}

// Explorer at the Mii import folder (its files join the database at every start).
void open_mii_folder() { open_folder_in_explorer(galaxy::host::mii_import_folder()); }

// <data>/screenshots; empty without a data folder.
std::filesystem::path screenshot_folder() {
    const std::filesystem::path data = galaxy::nebula_data_directory();
    return data.empty() ? data : data / "screenshots";
}

// SAVES (GENERAL page): an import is picked, read and checked (save_transfer::plan_import). A save of this release is
// read by the game (save_transfer::game_reader, nebula_save_import.h) and the player places its files one by one; at
// the write the game reads it again with the save as it is then, and the chosen files are put together with it
// (merge_saves). Any other source, and REPLACE ALL SAVES, waits for the player's Replace and is placed whole. Either is
// written with the replaced files backed up, and the game starts again to read it. An export is made in the settings
// folder's .export and copied where the player chooses (host_window::save_copy).
std::mutex s_saves_mutex;
std::atomic<ui::SavesStep> s_saves_step{ui::SavesStep::Idle};

bool saves_import_holds_menu() {
    return ui::saves_step_holds_menu(s_saves_step.load(std::memory_order_acquire));
}

// A save import that waits on the player: the game reading the picked save for the choice, or the choice itself.
bool saves_import_asking() {
    const ui::SavesStep step = s_saves_step.load(std::memory_order_acquire);
    return step == ui::SavesStep::Reading || step == ui::SavesStep::Confirm;
}
std::shared_ptr<const galaxy::save_transfer::ImportPlan> s_saves_plan;  // under s_saves_mutex: the plan Confirm asks about
bool s_saves_replace = false;                                            // under s_saves_mutex
std::string s_saves_import_status;                                       // under s_saves_mutex
std::string s_saves_export_status;                                       // under s_saves_mutex

// The choice file by file, under s_saves_mutex: the picked save as the plan holds it, the game's reading of it in
// Nebula.sav's form, both saves' files and where each imported one goes.
struct SavesByFile {
    std::shared_ptr<const std::vector<std::byte>> source;
    std::vector<std::byte> imported;
    ui::SaveImportFiles imported_files{};
    ui::SaveImportFiles current_files{};
    ui::SaveImportTargets targets{};
};
std::optional<SavesByFile> s_saves_by_file;
// One more at each pick and each end of an import: the game's answer to an earlier import's read is dropped.
std::uint64_t s_saves_generation = 0;  // under s_saves_mutex

// A read asked of the game: the source it reads (kept until the answer), the import it is for, and whether it is the
// write's.
struct SavesRead {
    std::shared_ptr<const std::vector<std::byte>> source;
    std::uint64_t generation = 0;
    bool writing = false;
};

const char* saves_import_text(const galaxy::save_transfer::ImportPlan& plan) {
    using galaxy::save_transfer::Error;
    if (plan.kind == galaxy::save_transfer::Kind::kDatelSave) return "ACTION REPLAY SAVES CANNOT BE READ";
    switch (plan.error) {
    case Error::kNewerVersion: return "THIS SAVE IS FROM A NEWER VERSION OF NEBULA";
    case Error::kNewerHere: return "YOUR SAVE IS FROM A NEWER VERSION OF NEBULA. UPDATE NEBULA TO IMPORT A SAVE";
    case Error::kDamaged: return "THIS SAVE IS DAMAGED";
    case Error::kWrongGame: return "THIS SAVE IS FROM ANOTHER GAME";
    case Error::kWrongRegion: return "THIS FILE HAS NO SAVE FOR THIS VERSION OF THE GAME";
    case Error::kTooLarge: return "THIS FILE IS TOO LARGE TO BE A SAVE";
    case Error::kNoSaves: return "NO SAVE WAS FOUND IN THIS FILE";
    case Error::kIo: return "THE FILE COULD NOT BE READ";
    default: return "THIS FILE IS NOT A SAVE NEBULA CAN READ";
    }
}

void saves_import_status(std::string text) {
    const std::lock_guard<std::mutex> lock(s_saves_mutex);
    s_saves_import_status = std::move(text);
}

// With s_saves_mutex held: the import over, its status shown on the IMPORT SAVES row.
void end_saves_import_locked(std::string status) {
    s_saves_import_status = std::move(status);
    s_saves_plan.reset();
    s_saves_by_file.reset();
    ++s_saves_generation;
    s_saves_step.store(ui::SavesStep::Idle, std::memory_order_release);
}

ui::SaveImportFiles saves_files(const NebulaSaveImportFile* files) {
    ui::SaveImportFiles out{};
    for (std::size_t i = 0; i < out.size(); ++i) {
        out[i] = {files[i].exists != 0u, files[i].damaged != 0u, files[i].luigi != 0u, files[i].stars};
    }
    return out;
}

std::vector<std::byte> saves_bytes(const std::uint8_t* bytes, std::uint32_t length) {
    const std::byte* const first = reinterpret_cast<const std::byte*>(bytes);
    return std::vector<std::byte>(first, first + length);
}

// A written import: the game starts again to read it (the step stays Importing until it closes).
void finish_saves_import(const galaxy::save_transfer::ImportResult& result) {
    if (result.error != galaxy::save_transfer::Error::kNone) {
        std::cerr << "[settings] save import failed: error " << static_cast<int>(result.error) << '\n';
        saves_import_status("THE SAVE COULD NOT BE WRITTEN. YOUR SAVES ARE UNCHANGED");
        s_saves_step.store(ui::SavesStep::Idle, std::memory_order_release);
        return;
    }
    std::cerr << "[settings] save imported: " << result.written << " files; replaced files in "
              << galaxy::path_text(result.backup) << '\n';
    if (host_window::restart_game(host_window::Restart::Start)) return;
    saves_import_status("SAVE IMPORTED. CLOSE AND REOPEN NEBULA TO PLAY IT");
    s_saves_step.store(ui::SavesStep::Idle, std::memory_order_release);
}

// The writers started off the game thread (a save import's commit, a save export, a mod import): counted while they
// write, so the game's end and its restart wait for them (finish_background_writes) and a quit right after an import
// never cuts its write midway (INST-05). One is made on the starting thread, before its thread, and ends when its files
// are written (before it asks for a restart, which waits for it). Never destroyed: a writer left past the limit may
// still end after main returns.
galaxy::ui::BackgroundWriters& s_writers = *new galaxy::ui::BackgroundWriters;

// The archive's unlocks and counters (P-119), merged once its saves are in place.
void merge_imported_progress(const galaxy::save_transfer::ImportPlan& plan) {
    const unsigned unlocks = galaxy::achievements::merge(plan.achievements);
    const unsigned counters = galaxy::stats::merge(plan.stats);
    std::cerr << "[settings] save import: " << unlocks << " achievements and " << counters << " stats merged\n";
    // RecompLauncher: they were had before, on the install the save came from.
    std::vector<std::string> had;
    for (const galaxy::recomp::Builtin& one : galaxy::recomp::builtins()) {
        if (unlocks != 0u && galaxy::achievements::unlocked(one.id)) had.emplace_back(one.id);
    }
    galaxy::recomp::unlocked_earlier(had);
}

// Off the game thread: the chosen files put together with the save as the game read it at the write, then placed.
// `picked`: the plan of the file they came from, whose achievements and statistics come with them.
void write_saves_by_file(std::vector<std::byte> current, SavesByFile choice,
                         std::shared_ptr<const galaxy::save_transfer::ImportPlan> picked,
                         std::shared_ptr<galaxy::ui::BackgroundWriters::Run> run) {
    galaxy::save_transfer::ImportResult result;
    std::vector<std::byte> merged;
    result.error = galaxy::save_transfer::merge_saves(current, choice.imported, choice.targets, &merged);
    if (result.error == galaxy::save_transfer::Error::kNone) {
        const galaxy::save_transfer::ImportPlan plan =
            galaxy::save_transfer::plan_native_save(std::move(merged), galaxy::save_transfer::game_code());
        result = plan.error == galaxy::save_transfer::Error::kNone
                     ? (galaxy::recomp::casual("A save was imported"),
                        galaxy::save_transfer::commit_import(plan, galaxy::save_transfer::game_save_root()))
                     : galaxy::save_transfer::ImportResult{plan.error, {}, 0};
    }
    if (result.error == galaxy::save_transfer::Error::kNone && picked) merge_imported_progress(*picked);
    run->end();
    finish_saves_import(result);
}

// The game's answer (nebula_save_import.h), on the game thread: the choice's facts, or the write's save.
void saves_read_done(void* context, std::int32_t status, const std::uint8_t* imported, std::uint32_t imported_length,
                     const NebulaSaveImportFile* imported_files, const std::uint8_t* current, std::uint32_t current_length,
                     const NebulaSaveImportFile* current_files) {
    const std::unique_ptr<SavesRead> read(static_cast<SavesRead*>(context));
    std::cerr << "[settings] save import: the game's read: status " << status << (read->writing ? ", to write\n" : "\n");
    const std::lock_guard<std::mutex> lock(s_saves_mutex);
    const ui::SavesStep waiting = read->writing ? ui::SavesStep::Importing : ui::SavesStep::Reading;
    if (read->generation != s_saves_generation || s_saves_step.load(std::memory_order_acquire) != waiting) {
        return;  // cancelled meanwhile
    }
    if (status != NEBULA_SAVE_IMPORT_OK) {
        end_saves_import_locked(read->writing                          ? "THE SAVE COULD NOT BE WRITTEN. YOUR SAVES ARE UNCHANGED"
                                : status == NEBULA_SAVE_IMPORT_DAMAGED ? "THIS SAVE IS DAMAGED"
                                                                       : "THE GAME COULD NOT READ THIS SAVE");
        return;
    }
    try {
        const ui::SaveImportFiles now = saves_files(current_files);
        if (!read->writing) {
            SavesByFile choice;
            choice.source = read->source;
            choice.imported = saves_bytes(imported, imported_length);
            choice.imported_files = saves_files(imported_files);
            choice.current_files = now;
            if (std::none_of(choice.imported_files.begin(), choice.imported_files.end(),
                             [](const ui::SaveImportFile& file) { return file.exists || file.damaged; })) {
                end_saves_import_locked("THIS SAVE HAS NO FILES");
                return;
            }
            choice.targets = ui::save_import_first_targets(choice.imported_files, now);
            s_saves_by_file = std::move(choice);
            s_saves_import_status.clear();
            s_saves_step.store(ui::SavesStep::Confirm, std::memory_order_release);
            return;
        }
        if (!s_saves_by_file) {
            end_saves_import_locked("THE SAVE COULD NOT BE WRITTEN. YOUR SAVES ARE UNCHANGED");
            return;
        }
        // A file the choice places that was added, removed or damaged since it was shown: chosen anew.
        const SavesByFile& choice = *s_saves_by_file;
        for (const std::uint8_t target : choice.targets) {
            if (target == 0u) continue;
            const ui::SaveImportFile& was = choice.current_files[target - 1u];
            const ui::SaveImportFile& is = now[target - 1u];
            if (was.exists != is.exists || was.damaged != is.damaged) {
                end_saves_import_locked("YOUR SAVES CHANGED. IMPORT THE FILE AGAIN");
                return;
            }
        }
        std::thread(write_saves_by_file, saves_bytes(current, current_length), std::move(*s_saves_by_file),
                    std::move(s_saves_plan), s_writers.begin())
            .detach();
        s_saves_by_file.reset();
        s_saves_plan.reset();
    } catch (...) {
        end_saves_import_locked(read->writing ? "THE SAVE COULD NOT BE WRITTEN. YOUR SAVES ARE UNCHANGED"
                                              : "THE GAME COULD NOT READ THIS SAVE");  // out of memory
    }
}

// The game asked to read `read`'s source; false when it takes none now (no module half, or a read waits).
bool ask_game_read(std::unique_ptr<SavesRead> read) {
    const NebulaSaveImportRead reader = galaxy::save_transfer::game_reader();
    if (reader == nullptr || !read->source || read->source->empty() || read->source->size() > UINT32_MAX) return false;
    const std::uint8_t* const bytes = reinterpret_cast<const std::uint8_t*>(read->source->data());
    const std::uint32_t length = static_cast<std::uint32_t>(read->source->size());
    SavesRead* const context = read.release();
    if (reader(bytes, length, saves_read_done, context) == NEBULA_SAVE_IMPORT_OK) return true;
    delete context;
    return false;
}

// The import of `file`, read as `read` (the picker's file, or a save dropped on the window or opened with the game);
// the step is Choosing. A failed read ends the import with its reason; a save of this release goes to the game to be
// read file by file; anything else is asked as a whole import.
void begin_saves_import(const std::filesystem::path& file, galaxy::save_transfer::ImportPlan read_plan) {
    const std::filesystem::path root = galaxy::save_transfer::game_save_root();
    auto plan = std::make_shared<galaxy::save_transfer::ImportPlan>(std::move(read_plan));
    std::cerr << "[settings] save import: " << galaxy::path_text(file) << ": error " << static_cast<int>(plan->error) << ", "
              << plan->files.size() << " files\n";
    const std::lock_guard<std::mutex> lock(s_saves_mutex);
    ++s_saves_generation;
    if (plan->error != galaxy::save_transfer::Error::kNone) {
        end_saves_import_locked(saves_import_text(*plan));
        return;
    }
    if (galaxy::save_transfer::newer_save_in_place(*plan, root)) {
        plan->error = galaxy::save_transfer::Error::kNewerHere;
        end_saves_import_locked(saves_import_text(*plan));
        return;
    }
    s_saves_replace = galaxy::save_transfer::replaces_saves(*plan, root);
    s_saves_import_status.clear();
    // A save of this release: placed file by file once the game has read it (the reader never answers inside its
    // call, so the lock held here is not wanted by it).
    if (const galaxy::save_transfer::SaveFile* const save = galaxy::save_transfer::release_save(*plan); save != nullptr) {
        auto read = std::make_unique<SavesRead>();
        read->source = std::make_shared<const std::vector<std::byte>>(save->bytes);
        read->generation = s_saves_generation;
        s_saves_plan = plan;
        s_saves_step.store(ui::SavesStep::Reading, std::memory_order_release);
        if (ask_game_read(std::move(read))) return;
        std::cerr << "[settings] save import: the game takes no read now; the import is whole\n";
    }
    s_saves_plan = std::move(plan);
    s_saves_step.store(ui::SavesStep::Confirm, std::memory_order_release);
}

void start_saves_import() {
    if (!opens_on_desktop("the save picker")) return;
    ui::SavesStep idle = ui::SavesStep::Idle;
    if (!s_saves_step.compare_exchange_strong(idle, ui::SavesStep::Choosing, std::memory_order_acq_rel)) return;
    host_window::pick_files(host_window::FilePick::Saves, [](galaxy::PickedFiles picked) {
        if (picked.files.empty()) {
            // A save chosen that could not be copied (P-342): its cause where the import's outcome is shown.
            const std::string problem = galaxy::picked_files_problem(picked);
            if (!problem.empty()) {
                std::cerr << "[settings] save import: " << problem << '\n';
                const std::lock_guard<std::mutex> lock(s_saves_mutex);
                end_saves_import_locked(problem);
                return;
            }
            s_saves_step.store(ui::SavesStep::Idle, std::memory_order_release);
            return;
        }
        const std::filesystem::path& file = picked.files.front();
        begin_saves_import(file, galaxy::save_transfer::plan_import(file, galaxy::save_transfer::game_code()));
    });
}

void cancel_saves_import() {
    const ui::SavesStep step = s_saves_step.load(std::memory_order_acquire);
    if (step != ui::SavesStep::Confirm && step != ui::SavesStep::Reading) return;
    const std::lock_guard<std::mutex> lock(s_saves_mutex);
    ui::SavesStep expected = step;
    if (!s_saves_step.compare_exchange_strong(expected, ui::SavesStep::Idle, std::memory_order_acq_rel)) return;
    s_saves_plan.reset();
    s_saves_by_file.reset();
    ++s_saves_generation;
}

// The player chose Import (the choice file by file: the game reads the save again first) or Replace (the plan whole):
// written off the menu's thread, then the game starts again (it reads the save at its start).
void confirm_saves_import(bool whole) {
    ui::SavesStep confirm = ui::SavesStep::Confirm;
    if (!s_saves_step.compare_exchange_strong(confirm, ui::SavesStep::Importing, std::memory_order_acq_rel)) return;
    std::shared_ptr<const galaxy::save_transfer::ImportPlan> plan;
    {
        const std::lock_guard<std::mutex> lock(s_saves_mutex);
        if (!whole && s_saves_by_file) {
            auto read = std::make_unique<SavesRead>();
            read->source = s_saves_by_file->source;
            read->generation = s_saves_generation;
            read->writing = true;
            if (!ask_game_read(std::move(read))) {
                end_saves_import_locked("THE SAVE COULD NOT BE WRITTEN. YOUR SAVES ARE UNCHANGED");
            }
            return;
        }
        plan = std::move(s_saves_plan);
        s_saves_by_file.reset();
    }
    if (!plan) {
        s_saves_step.store(ui::SavesStep::Idle, std::memory_order_release);
        return;
    }
    std::thread([plan, run = s_writers.begin()] {
        galaxy::save_transfer::ImportResult result;
        result.error = galaxy::save_transfer::Error::kIo;  // what one that threw answers (guarded_steps.h)
        galaxy::guarded_steps(
            "the save import",
            [&] {
                galaxy::recomp::casual("A save was imported");
                result = galaxy::save_transfer::commit_import(*plan, galaxy::save_transfer::game_save_root());
            },
            [&] {
                if (result.error != galaxy::save_transfer::Error::kNone) return;
                merge_imported_progress(*plan);
            },
            [&] { run->end(); }, [&] { finish_saves_import(result); });
    }).detach();
}

void start_saves_export() {
    if (!opens_on_desktop("the save dialog")) return;
    ui::SavesStep idle = ui::SavesStep::Idle;
    if (!s_saves_step.compare_exchange_strong(idle, ui::SavesStep::Exporting, std::memory_order_acq_rel)) return;
    std::thread([run = s_writers.begin()] {
        const std::filesystem::path folder = galaxy::runtime_settings_folder() / ".export";
        galaxy::save_transfer::ExportResult made;
        made.error = galaxy::save_transfer::Error::kIo;  // what one that threw answers (guarded_steps.h)
        galaxy::guarded_steps(
            "the save export",
            [&] {
                std::error_code error;
                std::filesystem::remove_all(folder, error);
                made = galaxy::save_transfer::export_saves(galaxy::save_transfer::game_save_root(), folder, NEBULA_VERSION,
                                                           galaxy::save_transfer::Progress{galaxy::achievements::text(), galaxy::stats::text()});
            },
            [&] { run->end(); });
        if (made.error != galaxy::save_transfer::Error::kNone) {
            {
                const std::lock_guard<std::mutex> lock(s_saves_mutex);
                s_saves_export_status = made.error == galaxy::save_transfer::Error::kNoSaves ? "NO SAVES TO EXPORT YET"
                                                                                             : "THE SAVES COULD NOT BE EXPORTED";
            }
            s_saves_step.store(ui::SavesStep::Idle, std::memory_order_release);
            return;
        }
        host_window::save_copy(made.file, host_window::SaveKind::Saves, [folder](host_window::SaveCopy copied) {
            {
                const std::lock_guard<std::mutex> lock(s_saves_mutex);
                s_saves_export_status = copied == host_window::SaveCopy::Saved    ? "SAVES EXPORTED"
                                        : copied == host_window::SaveCopy::Failed ? "THE SAVES COULD NOT BE EXPORTED"
                                                                                  : "";
            }
            std::error_code ignored;
            std::filesystem::remove_all(folder, ignored);
            s_saves_step.store(ui::SavesStep::Idle, std::memory_order_release);
        });
    }).detach();
}

// The MODS page: the mods folder's mods (galaxy::mods), read when the page first shows and on a rescan (pages are
// rebuilt for every draw). Which are on, their order and their choices are a draft until Apply saves them to mods.ini
// (they apply at the next start, and Apply offers a restart); importing, removing and rescanning save the draft first.
std::mutex s_mods_mutex;
// The list, the blocklist, the packs' save copies and the own list kept: the draft, and as their files have them.
galaxy::mods::ModSettings s_mods_draft;
galaxy::mods::ModSettings s_mods_base;
std::optional<galaxy::mods::ModSettings> s_mods_staged;  // what the files are being given, between Apply and their write
bool s_mods_undone = false;                              // Undo, or the menu closed, meanwhile
std::vector<galaxy::mods::ModInfo>& s_mods = s_mods_draft.list;
std::vector<galaxy::mods::ModInfo>& s_mods_saved = s_mods_base.list;
bool s_mods_scanned = false;
std::string s_mod_focus;    // the mod last selected in a list: the buttons' Options act on it
std::string s_mod_held;     // a mod picked up to move with the arrows (empty: none)
std::string s_mod_options;  // the mod whose page shows instead of the lists (empty: none)
bool s_mod_settings_only = false;  // that page is its Settings page: its options alone (the SETTINGS button)
std::string s_mod_reset_ask;       // RESET TO DEFAULTS asks of this mod
// The colour picker up: the option, the pick and the value it had (Back puts it).
struct ModColor {
    std::string mod, key, name, old;
    nebula_color::Pick pick;
};
std::optional<ModColor> s_mod_color;
std::optional<std::pair<std::string, std::string>> s_mod_mii;  // the Mii picker open: the mod, the option
// The cards' grid as the menu last drew it (NativeSettingsInput::Grid): its columns and the lines in sight.
std::atomic<unsigned> s_grid_columns{1u};
std::atomic<unsigned> s_grid_lines{1u};
// The pages a modpack's CONTENTS went on from, the last on top: DONE on a member's page opened there goes back to the
// page it was opened from. Emptied when a page is opened from the lists.
std::vector<std::string> s_mod_options_back;
bool s_apply_after_consent = false;  // Apply was pressed: the consent question's last answer goes on with it
// PROFILE's match (mods.h Mod Profiles) as last looked up: the profile text it was matched for, and the match. Cleared
// when the profiles change. Under s_mods_mutex.
std::string s_profile_text;
std::optional<unsigned> s_profile_match;
bool s_mod_log_open = false;  // the log page shows instead of the lists (mod-log.md 4.2)
bool s_mod_log_facts = false; // its rows were written as harness facts since it opened
// The consent question: a page of rows shown instead of the lists while a mod on waits for an
// answer (first_code_to_allow_locked), so the menu's own rows, scrolling and input drive it. `choosing`: permission by
// permission (Choose), `chosen` the answers so far by name; `focus`: put the focus on Not now when it next builds
// (consent.md 2.2 item 5); `choose_focus`: put it on the first permission to turn once Choose was pressed, never on the
// button that took Choose's place (Not now); `facts_for`: the mod whose question was written as a harness fact. Under
// s_mods_mutex.
bool s_consent_open = false;
bool s_consent_choosing = false;
bool s_consent_focus = false;
bool s_consent_choose_focus = false;
std::map<std::string, bool> s_consent_chosen;
std::string s_consent_facts_for;
// The question after a crash that named a mod (when-a-mod-fails.md, "The next start after a crash"): keep it off, turn it on again or
// remove it. Shown instead of the lists the first time they would show this run; `asked`: answered or closed (not
// again this run); `showing`: the page built last was the question; `focus`: the focus goes to Keep it off when it
// next builds; `facts`: its harness fact was written. Under s_mods_mutex.
bool s_crash_asked = false;
bool s_crash_showing = false;
bool s_crash_focus = true;
bool s_crash_facts = false;
// The question about a library whose code failed under two mods' calls (when-a-mod-fails.md, "A library that fails
// under two mods"): turn it off, or turn the two on again. Shown as the crash question is, once per library a run;
// `common`: the library it is about while it shows; `asked`: the libraries answered or closed. Under s_mods_mutex.
std::string s_common;
std::set<std::string> s_common_asked;
bool s_common_focus = true;

// The Mods screen's lines about each mod as the harness facts `modscreen.<id>` (test-harness.md 4): its line in its
// list, and each row of its page while that shows, written when what they say changes (a page each time it opens).
// `wanted`: a harness run with the menu on this tab (read once per build of the page); `shown`: per place and mod
// ("list:<id>", "page:<id>") a hash of the lines last written; `pending`: the facts to write once s_mods_mutex is let
// go. Under s_mods_mutex.
std::atomic<bool> s_modscreen_wanted{false};
std::map<std::string, std::size_t> s_modscreen_shown;
std::vector<std::pair<std::string, std::string>> s_modscreen_pending;

// Rows shown about mod `id` at `page` ("list" or "page"), queued as facts `modscreen.<id>` {"line", "page", "label",
// "value", "help"} (with "buttons" for a row of buttons, "list" "on" or "off" for a mod's line in a list) when they
// differ from the lines last written there. With s_mods_mutex held.
void modscreen_facts_locked(const std::string& id, const char* page, const SettingsRow* rows, std::size_t count) {
    if (!s_modscreen_wanted.load(std::memory_order_relaxed)) return;
    std::vector<std::string> lines;
    lines.reserve(count);
    std::string all;
    for (std::size_t r = 0; r < count; ++r) {
        const SettingsRow& row = rows[r];
        std::string json = "{\"line\":" + std::to_string(r) + ",\"page\":\"" + page + "\",\"label\":";
        galaxy::modlog::append_json_text(json, row.label);
        json += ",\"value\":";
        galaxy::modlog::append_json_text(json, row.value);
        json += ",\"help\":";
        galaxy::modlog::append_json_text(json, row.help);
        if (!row.buttons.empty()) {
            json += ",\"buttons\":[";
            for (std::size_t b = 0; b < row.buttons.size(); ++b) {
                if (b != 0u) json += ',';
                galaxy::modlog::append_json_text(json, row.buttons[b]);
            }
            json += ']';
        }
        if (row.list != 0u) json += row.list == 2u ? ",\"list\":\"on\"" : ",\"list\":\"off\"";
        json += '}';
        all += json;
        all += '\n';
        lines.push_back(std::move(json));
    }
    const std::size_t hash = std::hash<std::string>{}(all);
    const auto [it, added] = s_modscreen_shown.try_emplace(std::string(page) + ":" + id, hash);
    if (!added && it->second == hash) return;
    it->second = hash;
    for (std::string& line : lines) s_modscreen_pending.emplace_back("modscreen." + id, std::move(line));
}

// The mod page's ABOUT window: the mod's name and description in pages, then its pictures (its icon first), a page at a
// time. A picture is read on its own thread when its page first shows (a large one takes a moment). Under s_mods_mutex.
struct ModAbout {
    std::string id;
    std::vector<std::string> pages;
    std::vector<std::filesystem::path> pictures;
    std::vector<std::string> captions;  // each picture's, "" for none: the words above it on its page
    std::shared_ptr<const NativeSettingsPicture> header;  // the banner over page 1's text, read as the window opens
    unsigned page = 0u;
    unsigned picture_page = ~0u;  // the page `picture` (or `reading`) is for
    std::shared_ptr<const NativeSettingsPicture> picture;
    std::future<std::shared_ptr<const NativeSettingsPicture>> reading;
    bool unreadable = false;  // the page's picture can't be read
    bool missing = false;     // ... because its file is not there
};
std::optional<ModAbout> s_mod_about;
// The mod whose REMOVE the menu asks about (empty: none). Under s_mods_mutex.
std::string s_mod_remove_ask;
// The removed mod whose kept data the menu asks to forget (empty: none). Under s_mods_mutex.
std::string s_mod_forget_ask;
// DELETE PROFILE's question: the profile to delete. Under s_mods_mutex.
std::optional<unsigned> s_profile_delete_ask;
// The removed mods' kept data for the REMOVED MODS line (services/mods.md 8): read when the page first lists the mods
// and again after a rescan or a FORGET, never each frame. Under s_mods_mutex.
std::vector<galaxy::luma_mods::KeptMod> s_mods_kept;
bool s_mods_kept_read = false;
// What each mod's files take of the Exchange folder (services/fs.md 1), read as the log's page opens. Under s_mods_mutex.
std::vector<galaxy::luma_fs::ExchangeUse> s_exchange_use;

// A mod as the MODS page names it: its own name (a .luma's, a resource pack's), else its folder's.
std::string mod_title(const galaxy::mods::ModInfo& mod) {
    return mods_ui_text(mod.pack_title.empty() ? mod.id : mod.pack_title, 40u);
}

// The pictures a mod's page shows: at most kMenuPictureSide texels a side, a larger one shown by the first of its
// halved levels that fits, else shrunk to it (P-211). Files over 64 MB, and pictures over 4096 a side, are not read at
// all.
constexpr unsigned kMenuPictureSide = 1024u;
// The rows the ABOUT window's first page keeps for a mod's banner over its text (nebula_game_api.h NEBULA_ABOUT_HEADER_ROWS).
constexpr std::size_t kAboutHeaderRows = 6u;

// RGBA8 pixels shrunk by a whole factor, each texel its block's mean (a block past the edge takes the edge's texels).
std::vector<std::uint8_t> shrink_picture(const std::vector<std::uint8_t>& from, unsigned width, unsigned height,
                                         unsigned factor, unsigned to_width, unsigned to_height) {
    std::vector<std::uint8_t> to(std::size_t{to_width} * to_height * 4u);
    for (unsigned y = 0u; y < to_height; ++y) {
        for (unsigned x = 0u; x < to_width; ++x) {
            unsigned sum[4]{};
            for (unsigned by = 0u; by < factor; ++by) {
                const unsigned sy = std::min(y * factor + by, height - 1u);
                for (unsigned bx = 0u; bx < factor; ++bx) {
                    const unsigned sx = std::min(x * factor + bx, width - 1u);
                    const std::size_t texel = (std::size_t{sy} * width + sx) * 4u;
                    for (unsigned c = 0u; c < 4u; ++c) sum[c] += from[texel + c];
                }
            }
            for (unsigned c = 0u; c < 4u; ++c) {
                to[(std::size_t{y} * to_width + x) * 4u + c] = static_cast<std::uint8_t>(sum[c] / (factor * factor));
            }
        }
    }
    return to;
}

// A PNG, JPEG or WebP in a mod as the menu shows it, at most 4096 pixels a side as luma.json allows a picture (an
// icon or banner is smaller); null when it can't be read.
std::shared_ptr<const NativeSettingsPicture> read_menu_picture(const std::filesystem::path& file) {
    std::error_code error;
    const std::uintmax_t bytes = std::filesystem::file_size(file, error);
    if (error || bytes < 24u || bytes > 64u * 1024u * 1024u) return nullptr;
    DecodedTexturePixels pixels;
    if (!load_mod_picture(file, 4096u, pixels, nullptr) || pixels.levels.empty()) return nullptr;
    std::size_t level = 0u;
    unsigned width = pixels.width;
    unsigned height = pixels.height;
    while ((width > kMenuPictureSide || height > kMenuPictureSide) && level + 1u < pixels.levels.size()) {
        ++level;
        width = std::max(1u, width / 2u);
        height = std::max(1u, height / 2u);
    }
    if (pixels.levels[level].size() != std::size_t{width} * height * 4u) return nullptr;
    auto picture = std::make_shared<NativeSettingsPicture>();
    if (width > kMenuPictureSide || height > kMenuPictureSide) {
        const unsigned factor = (std::max(width, height) + kMenuPictureSide - 1u) / kMenuPictureSide;
        picture->width = std::max(1u, width / factor);
        picture->height = std::max(1u, height / factor);
        picture->rgba = shrink_picture(pixels.levels[level], width, height, factor, picture->width, picture->height);
        std::cerr << "[mods] picture " << galaxy::path_text(file.filename()) << " (" << width << " by " << height << ") shown at "
                  << picture->width << " by " << picture->height << '\n';
        return picture;
    }
    picture->width = width;
    picture->height = height;
    picture->rgba = std::move(pixels.levels[level]);
    return picture;
}

// With s_mods_mutex held.
// The packages this start's check refused (modlog::check_packages, validator.md 2) say so on their rows, as the start
// did: the list's own pass leaves the validator's findings to it. The check ran before the game started; read only
// after.
void mark_refused(std::vector<galaxy::mods::ModInfo>& mods) {
    for (galaxy::mods::ModInfo& mod : mods) {
        if (!mod.package || !galaxy::modlog::package_refused(mod.id)) continue;
        mod.check_refused = true;
        if (mod.problem.empty()) mod.problem = galaxy::modlog::refused_sentence();
    }
}

unsigned mods_draft_changes_locked();
std::uint64_t s_mods_disk_seen = 0;

// One read of the mods folder and what goes with it. Made off s_mods_mutex: a folder of texture packs can take seconds to
// walk, and the page takes that lock at every draw (C-15).
struct ModsRead {
    std::vector<galaxy::mods::ModInfo> list;
    std::set<std::string> blocked;
    std::set<std::string> save_copies;
};
ModsRead mods_read_of(std::vector<galaxy::mods::ModInfo> list) {
    ModsRead read{std::move(list), galaxy::mods::blocked_mods(), {}};
    mark_refused(read.list);
    read.save_copies = galaxy::mods::save_copies_of(read.list);
    return read;
}
// Never destroyed, as s_writers: a read left past the end's limit may still use it.
galaxy::ui::BackgroundRead<ModsRead>& s_mods_read =
    *new galaxy::ui::BackgroundRead<ModsRead>([] { return mods_read_of(galaxy::mods::scan_mods_beside()); }, [] { return s_writers.begin(); });
std::optional<std::vector<galaxy::mods::ModInfo>> s_mods_at_start;  // the start's scan (mods_scanned_at_start), until first used
bool s_mods_replace = false;  // the read asked for takes the list's place: the files are what the page last saved

void take_mods_locked(ModsRead&& read);

// With s_mods_mutex held: the list as last read, at once. The first time it is the start's own scan, read again behind it.
std::vector<galaxy::mods::ModInfo>& mods_list() {
    if (!s_mods_scanned) {
        if (s_mods_at_start) {
            take_mods_locked(mods_read_of(std::move(*s_mods_at_start)));
            s_mods_at_start.reset();
            s_mods_replace = true;
            s_mods_read.ask();
        } else {
            take_mods_locked(s_mods_read.read_now());  // a start that scanned no mods
        }
    }
    // A mod changed on disk (Dev Mode's manifest reload): read again, unless a choice is not saved yet (then at its save).
    if (const std::uint64_t disk = galaxy::mods::mods_disk_generation(); disk != s_mods_disk_seen && mods_draft_changes_locked() == 0u) {
        s_mods_disk_seen = disk;
        s_mods_replace = true;
        s_mods_read.ask();
    }
    if (std::optional<ModsRead> read = s_mods_read.take()) take_mods_locked(std::move(*read));
    return s_mods;
}

// With s_mods_mutex held: the texture packs and movies of the mods mods.ini has on to the renderer now (disc changes
// wait for the next start).
void apply_live_mods() {
    set_texture_pack_mod_folders(galaxy::mods::texture_folders(s_mods_saved),
                                 galaxy::mods::texture_folder_categories_off(s_mods_saved));
    set_movie_mod_folders(galaxy::mods::movie_folders(s_mods_saved));
    // RecompLauncher: a mod on, whether it applies at once or at the next start, ends Ranked for this session.
    for (const galaxy::mods::ModInfo& mod : s_mods_saved) {
        if (mod.enabled && !galaxy::mods::built_in(mod)) galaxy::recomp::casual("A mod was turned on");
    }
}

// With s_mods_mutex held: the mods whose options differ from `before`'s are told (services/mods.md 8.2: options_applied
// takes the new values and posts its OPTION events for the next frame's start).
void tell_options_applied(const std::vector<galaxy::mods::ModInfo>& now, const std::vector<galaxy::mods::ModInfo>& before) {
    std::vector<const galaxy::mods::ModInfo*> changed;
    for (const galaxy::mods::ModInfo& mod : now) {
        const auto was = std::find_if(before.begin(), before.end(), [&](const galaxy::mods::ModInfo& m) { return m.id == mod.id; });
        if (was == before.end() || was->options.size() != mod.options.size()) continue;
        for (std::size_t o = 0; o < mod.options.size(); ++o) {
            if (mod.options[o].selected != was->options[o].selected || mod.options[o].text != was->options[o].text) {
                changed.push_back(&mod);
                break;
            }
        }
    }
    for (const galaxy::mods::ModInfo* mod : changed) galaxy::luma_mods::options_applied(*mod);
}

bool mods_restart_pending() {
    const std::lock_guard<std::mutex> lock(s_mods_mutex);
    return s_mods_scanned && galaxy::mods::mods_differ_from_session(s_mods_saved);
}

void refresh_overlaps_locked();

// With s_mods_mutex held: the mods folder as `read` has it (mods.ini's state), the draft's choices kept for the mods still
// there in the draft's order; mods new to the list as the read has them, the ones on at the top.
// What running mods set with set_option (mods 1.3) goes into the page's lists and mods.ini on a thread of its own, so no
// frame waits for the mods folder or the disk: into the lists as it comes, into mods.ini at most twice a second, and at
// once by save_native_settings_now (the game's end, a restart, a phone's going to the background). Sets not yet in
// mods.ini (under s_mods_mutex) are put into lists read again from disk too.
std::vector<galaxy::luma_mods::OptionWrite> s_mods_unsaved;
std::atomic<bool> s_mods_unsaved_any{false};

void apply_option_writes(std::vector<galaxy::mods::ModInfo>& list) {
    for (const galaxy::luma_mods::OptionWrite& write : s_mods_unsaved) {
        for (galaxy::mods::ModInfo& mod : list) {
            if (mod.id == write.mod) (void)galaxy::mods::set_mod_option(mod, write.key, write.value);
        }
    }
}

// mods.ini is written under s_mods_mutex, as the page's own writes are: a list taken before an Apply or a button press
// can never be written over it. The game's thread takes that lock only while the menu is open.
// `until`: one time by which both locks are had; a caller that may not stand still (iOS's background watch, on the main
// thread) gives a near one and leaves the writing to the writer's thread when it passes.
bool lock_within(std::unique_lock<std::mutex>& lock, std::chrono::steady_clock::time_point until) {
    while (!lock.try_lock()) {
        if (std::chrono::steady_clock::now() >= until) return false;
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    return true;
}

// False: something still waits for mods.ini (a lock not had in time, or the file held: by a scanner, a sync tool). It
// is kept and written at a later call.
bool persist_mod_option_writes(bool save, std::chrono::steady_clock::time_point until) {
    static std::mutex& one = *new std::mutex;  // one writer at a time; never destroyed
    std::unique_lock<std::mutex> writer(one, std::defer_lock);
    if (!lock_within(writer, until)) return false;
    static bool failing = false;  // under `writer`: a run of failed writes is logged once
    std::vector<galaxy::mods::ModInfo> scanned;
    {
        std::unique_lock<std::mutex> lock(s_mods_mutex, std::defer_lock);
        if (!lock_within(lock, until)) return false;
        // Taken with the lists locked: an Apply's options_applied sees a set either still waiting (and leaves it) or
        // already in the lists it compares.
        std::vector<galaxy::luma_mods::OptionWrite> writes;
        galaxy::luma_mods::take_option_writes(writes);
        for (galaxy::luma_mods::OptionWrite& write : writes) {
            std::erase_if(s_mods_unsaved, [&](const galaxy::luma_mods::OptionWrite& w) { return w.mod == write.mod && w.key == write.key; });
            s_mods_unsaved.push_back(std::move(write));
        }
        // The choices a mod gave its options since the last call (mods.set_option_choices), into every list, before the
        // values that may name one of them.
        static std::uint64_t given = 0;  // under `writer`
        if (const std::uint64_t now = galaxy::mods::given_choices_count(); now != given) {
            given = now;
            const auto rebuild = [](std::vector<galaxy::mods::ModInfo>& list) {
                for (galaxy::mods::ModInfo& mod : list) galaxy::mods::apply_given_choices(mod);
            };
            rebuild(s_mods);
            rebuild(s_mods_saved);
            if (s_mods_staged) rebuild(s_mods_staged->list);
            if (s_mods_at_start) rebuild(*s_mods_at_start);
        }
        if (s_mods_unsaved.empty()) return true;
        s_mods_unsaved_any.store(true, std::memory_order_release);
        apply_option_writes(s_mods);
        apply_option_writes(s_mods_saved);
        if (s_mods_staged) apply_option_writes(s_mods_staged->list);
        if (s_mods_at_start) apply_option_writes(*s_mods_at_start);
        // While the player's Apply writes the files, its write is the last: these follow it.
        if (!save || s_mods_staged) return false;
        if (!s_mods_scanned && !s_mods_at_start) {
            lock.unlock();
            scanned = galaxy::mods::scan_mods_beside();  // the folder, outside the lists' lock
            if (!lock_within(lock, until) || s_mods_staged) return false;
            apply_option_writes(scanned);
        }
        if (!galaxy::luma_mods::keep_mod_options(s_mods_scanned ? s_mods_saved : s_mods_at_start ? *s_mods_at_start : scanned)) {
            if (!failing) {
                std::cerr << "[mods] what a mod set of its options could not be written to mods.ini; it is tried again\n";
            }
            failing = true;
            return false;
        }
        if (std::exchange(failing, false)) std::cerr << "[mods] what a mod set of its options is written to mods.ini now\n";
        s_mods_unsaved.clear();  // added to only here, under the writer's lock
        s_mods_unsaved_any.store(false, std::memory_order_release);
    }
    return true;
}

void start_mod_option_writer() {
    static std::atomic<bool> started{false};
    if (started.exchange(true)) return;
    std::thread([] {
        std::chrono::steady_clock::time_point saved{};
        for (;;) {
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
            static std::uint64_t given = 0;
            const std::uint64_t now_given = galaxy::mods::given_choices_count();
            if (!galaxy::luma_mods::option_writes_waiting() && !s_mods_unsaved_any.load(std::memory_order_acquire) && now_given == given) {
                continue;
            }
            given = now_given;
            const auto time = std::chrono::steady_clock::now();
            const bool due = time - saved >= std::chrono::milliseconds(500);
            (void)persist_mod_option_writes(due, time + std::chrono::seconds(5));
            if (due) saved = time;
        }
    }).detach();
}

void take_mod_settings(galaxy::mods::ModInfo& to, const galaxy::mods::ModInfo& from);
void drop_mod_settings_locked(const std::string& id);

void take_mods_locked(ModsRead&& read) {
    const unsigned drafted = mods_draft_changes_locked();
    if (!s_mods_scanned || (std::exchange(s_mods_replace, false) && drafted == 0u)) {
        // The first list is the start's own, already on. One that takes its place can hold a texture pack or movies that
        // came since (an import, a folder copied in), or have lost some: on or off now, as the page shows it. Not in a
        // safe start, whose list keeps the choices it leaves out.
        const auto live = [] {
            std::vector<std::tuple<std::filesystem::path, std::string, unsigned, std::vector<std::filesystem::path>, std::vector<std::filesystem::path>>> on;
            for (const galaxy::mods::ModInfo& mod : s_mods_saved) {
                if (mod.enabled && (mod.textures || mod.movies)) {
                    on.emplace_back(mod.path, mod.problem, mod.categories_off, mod.luma_textures, mod.luma_movies);
                }
            }
            return on;
        };
        const bool replaced = s_mods_scanned && galaxy::mods::safe_start() == galaxy::mods::SafeStart::kNo;
        const auto before = live();
        s_mods = std::move(read.list);
        s_mods_draft.blocked = std::move(read.blocked);
        s_mods_draft.save_copies = std::move(read.save_copies);
        s_mods_draft.own_list.clear();
        s_mods_base = s_mods_draft;
        s_mods_scanned = true;
        if (replaced && live() != before) apply_live_mods();
        return;
    }
    // What the player changed of a list of ids and has not applied, over the list as it reads now.
    const auto reread = [](std::set<std::string>& draft, std::set<std::string>& base, std::set<std::string> now) {
        std::set<std::string> next = now;
        for (const std::string& id : draft) {
            if (!base.contains(id)) next.insert(id);
        }
        for (const std::string& id : base) {
            if (!draft.contains(id)) next.erase(id);
        }
        draft = std::move(next);
        base = std::move(now);
    };
    std::vector<galaxy::mods::ModInfo>& fresh = read.list;
    // With nothing drafted the list is the one read: a new mod's place among mods without a line in mods.ini is the
    // scan's, and the merge's own place for it (the top) would show as a change of the player's.
    s_mods = drafted != 0u ? galaxy::mods::merge_rescan(s_mods, fresh) : fresh;
    // A mod read again as another (another version, other options) keeps nothing drafted on its Settings page.
    for (galaxy::mods::ModInfo& mod : s_mods) {
        const auto same = [&mod](const galaxy::mods::ModInfo& m) { return m.id == mod.id; };
        const auto was = std::find_if(s_mods_saved.begin(), s_mods_saved.end(), same);
        const auto now = std::find_if(fresh.begin(), fresh.end(), same);
        if (was == s_mods_saved.end() || now == fresh.end() || galaxy::mods::same_mod_settings_shape(*was, *now)) continue;
        take_mod_settings(mod, *now);
    }
    s_mods_saved = std::move(fresh);
    reread(s_mods_draft.blocked, s_mods_base.blocked, std::move(read.blocked));
    reread(s_mods_draft.save_copies, s_mods_base.save_copies, std::move(read.save_copies));
    s_mods_kept_read = false;  // a folder that came back, or went
    refresh_overlaps_locked();
    apply_live_mods();
    apply_option_writes(s_mods);
    apply_option_writes(s_mods_saved);
}

// With s_mods_mutex held: the mods whose state or choices differ from mods.ini's, and one more when the order of the
// mods on does.
unsigned mods_draft_changes_locked() {
    if (!s_mods_scanned) return 0u;
    unsigned changes = 0u;
    std::vector<std::string> order;
    std::vector<std::string> saved_order;
    // Each saved mod by its id, once (M-104: not a walk of the saved list for each mod).
    std::unordered_map<std::string_view, const galaxy::mods::ModInfo*> saved_by_id;
    saved_by_id.reserve(s_mods_saved.size());
    // Dev Mode's mandatory toolkit and the player's own mod of its id it keeps off are no choice of the player's (they
    // share the id, so are not told apart by it): never a change to apply or undo, which kept PROFILE, SAVE AS PROFILE
    // and EXPORT refused in Dev Mode with nothing changed.
    for (const galaxy::mods::ModInfo& m : s_mods_saved) {
        if (!m.mandatory && !m.shadowed) saved_by_id.emplace(m.id, &m);
    }
    std::unordered_set<std::string_view> in_both;
    for (const galaxy::mods::ModInfo& mod : s_mods) {
        if (mod.mandatory || mod.shadowed) continue;
        const auto found = saved_by_id.find(mod.id);
        if (found == saved_by_id.end()) {
            ++changes;
            continue;
        }
        const galaxy::mods::ModInfo* const saved = found->second;
        bool same = mod.enabled == saved->enabled && mod.own_text == saved->own_text &&
                    mod.install_ask_never == saved->install_ask_never && mod.categories_off == saved->categories_off &&
                    mod.options.size() == saved->options.size() && mod.code_allowed == saved->code_allowed &&
                    mod.code_declined == saved->code_declined &&
                    mod.permission_answers.size() == saved->permission_answers.size();
        for (auto answer = mod.permission_answers.begin(); same && answer != mod.permission_answers.end(); ++answer) {
            const auto was = saved->permission_answers.find(answer->first);
            same = was != saved->permission_answers.end() && was->second.granted == answer->second.granted &&
                   was->second.digest == answer->second.digest;
        }
        for (std::size_t o = 0; same && o < mod.options.size(); ++o) {
            same = mod.options[o].selected == saved->options[o].selected && mod.options[o].text == saved->options[o].text;
        }
        same = same && s_mods_draft.blocked.contains(mod.id) == s_mods_base.blocked.contains(mod.id);
        changes += same ? 0u : 1u;
        if (mod.enabled && saved->enabled) {
            order.push_back(mod.id);
            in_both.insert(mod.id);
        }
    }
    for (const galaxy::mods::ModInfo& mod : s_mods_saved) {
        if (mod.enabled && in_both.count(mod.id) != 0u) saved_order.push_back(mod.id);
    }
    std::vector<std::string> copies;
    std::set_symmetric_difference(s_mods_draft.save_copies.begin(), s_mods_draft.save_copies.end(),
                                  s_mods_base.save_copies.begin(), s_mods_base.save_copies.end(), std::back_inserter(copies));
    return changes + (order != saved_order ? 1u : 0u) + static_cast<unsigned>(copies.size());
}

// With s_mods_mutex held: the first mod on that waits for the player's answer about its code or a permission
// (consent_needed: never a mod without code, never code the player said Not now to).
galaxy::mods::ModInfo* first_code_to_allow_locked() {
    for (galaxy::mods::ModInfo& mod : s_mods) {
        if (mod.enabled && mod.problem.empty() && galaxy::mods::consent_needed(mod)) return &mod;
    }
    return nullptr;
}

// With s_mods_mutex held: the mods one consent question asks about. The first that waits (first_code_to_allow_locked)
// and, when it is a modpack's member, every other member of that pack that is on and waits, in the list's order: a
// pack is allowed with one answer, not one question per member. Empty when none waits.
std::vector<galaxy::mods::ModInfo*> consent_group_locked() {
    std::vector<galaxy::mods::ModInfo*> group;
    galaxy::mods::ModInfo* const first = first_code_to_allow_locked();
    if (first == nullptr) return group;
    if (first->pack_id.empty()) {
        group.push_back(first);
        return group;
    }
    for (galaxy::mods::ModInfo& mod : s_mods) {
        if (mod.pack_id == first->pack_id && mod.enabled && mod.problem.empty() && galaxy::mods::consent_needed(mod)) {
            group.push_back(&mod);
        }
    }
    return group;
}

// The key of the player's choice for one mod's permission while choosing (s_consent_chosen).
std::string consent_choice_key(std::string_view mod, std::string_view permission) {
    std::string key(mod);
    key += '\n';
    key += permission;
    return key;
}

// With s_mods_mutex held: the question shows (or stays), its focus on Not now.
void open_consent_locked() {
    if (!s_consent_open) {
        s_consent_choosing = false;
        s_consent_choose_focus = false;
        s_consent_chosen.clear();
        s_consent_facts_for.clear();
        s_consent_focus = true;
    }
    s_consent_open = true;
    s_mod_options.clear();
    s_mod_log_open = false;
}

void select_mods_row(const RenderConfig& render, const std::string& key);

enum class ConsentAnswer { Allow, Chosen, NotNow };

// The player's answer for the mods the question shows (consent.md 2.3; a modpack's waiting members together): Allow
// grants each one's code and every permission and keeps it on; Chosen grants the code, the required permissions and
// the ones chosen; Not now records the code's no for this token, leaves the permissions not asked and turns it off.
// In the draft, as any other change of the page (S-5): then the next question, or the Apply that waited for it.
void answer_consent(ConsentAnswer answer) {
    std::vector<std::pair<std::string, std::string>> facts_out;
    bool go_on = false;
    std::string answered;  // the mod the focus goes back to on the lists when no question follows
    {
        const std::lock_guard<std::mutex> lock(s_mods_mutex);
        const std::vector<galaxy::mods::ModInfo*> group = consent_group_locked();
        if (!group.empty()) answered = group.front()->id;
        for (galaxy::mods::ModInfo* const mod : group) {
            const galaxy::mods::ModConsent facts = galaxy::mods::consent_facts(*mod);
            const bool yes = answer != ConsentAnswer::NotNow;
            if (facts.code) galaxy::mods::record_code_answer(*mod, yes);
            std::string fact_json = std::string("{\"code\":\"") + (yes ? "yes" : "no") + "\",\"permissions\":{";
            bool first = true;
            for (const galaxy::mods::PermissionFacts& permission : facts.permissions) {
                std::string said = "not asked";
                if (yes && permission.absent) {
                    said = "absent";  // never asked, nothing stored (mod_consent.h set_absent_permissions)
                } else if (yes) {
                    const auto chosen = s_consent_chosen.find(consent_choice_key(mod->id, permission.name));
                    const bool granted = answer == ConsentAnswer::Allow || permission.required ||
                                         chosen == s_consent_chosen.end() || chosen->second;
                    (void)galaxy::mods::record_answer(*mod, permission.name, granted);
                    said = granted ? "yes" : "no";
                }
                if (!first) fact_json += ',';
                first = false;
                galaxy::modlog::append_json_text(fact_json, permission.name);
                fact_json += ':';
                galaxy::modlog::append_json_text(fact_json, said);
            }
            fact_json += "}}";
            mod->enabled = yes;
            facts_out.emplace_back("consent.answer." + mod->id, std::move(fact_json));
        }
        s_consent_choosing = false;
        s_consent_chosen.clear();
        s_consent_facts_for.clear();
        if (first_code_to_allow_locked() != nullptr) {
            s_consent_focus = true;
            answered.clear();
        } else {
            s_consent_open = false;
            go_on = std::exchange(s_apply_after_consent, false);
        }
    }
    for (const auto& [key, json] : facts_out) galaxy::modlog::fact(key, json);
    // Back on the lists, the focus is on the mod answered, as after the crash question: the question's row and button
    // were kept otherwise, which put it on a button of the page (IMPORT FOLDER) that the next press opened.
    if (!answered.empty()) select_mods_row(s_settings_draft, "mod:" + answered);
    if (go_on) apply_native_settings_draft();
}

// Apply waits while a mod turned on waits for the player's answer about its code or a permission: the question opens, and
// its last answer goes on with the Apply. With s_native_settings_mutex held.
bool hold_for_consent() {
    const std::lock_guard<std::mutex> lock(s_mods_mutex);
    if (mods_draft_changes_locked() == 0u || first_code_to_allow_locked() == nullptr) return false;
    s_apply_after_consent = true;
    open_consent_locked();
    return true;
}

// The Mods page's part of the transaction (ui/settings_transaction.h): the draft's files with the others', published when
// they are written.
class ModsPart final : public ui::SettingsPart {
public:
    unsigned changes() const override {
        const std::lock_guard<std::mutex> lock(s_mods_mutex);
        return mods_draft_changes_locked();
    }
    void revert() override { revert_mods_draft(); }
    bool stage(std::vector<galaxy::settings::StagedFile>& files) const override {
        const std::lock_guard<std::mutex> lock(s_mods_mutex);
        if (mods_draft_changes_locked() == 0u) return true;
        for (std::size_t i = 0; i < s_mods.size(); ++i) s_mods[i].order = static_cast<unsigned>(i + 1u);
        s_mods_undone = false;
        s_mods_staged = s_mods_draft;
        return galaxy::mods::mod_settings_files(*s_mods_staged, s_mods_base, files);
    }
    void publish(const ui::CommitToken& token) override {
        const std::lock_guard<std::mutex> lock(s_mods_mutex);
        if (!s_mods_staged) return;
        galaxy::mods::set_mods(*s_mods_staged, token);
        tell_options_applied(s_mods_staged->list, s_mods_base.list);
        const std::vector<galaxy::mods::ModInfo> before = std::move(s_mods_base.list);
        // A change made while the files were written stays a change; with none the folder is read again.
        s_mods_base = std::move(*s_mods_staged);
        s_mods_staged.reset();
        apply_live_mods();
        s_profile_text.clear();
        // Restart is offered when this Apply changed something a restart is needed for (before is what `before` holds).
        if (galaxy::mods::mods_restart_differs(before, s_mods_saved) && galaxy::mods::mods_differ_from_session(s_mods_saved)) {
            s_mods_restart_ask.store(true, std::memory_order_release);
        }
        if (mods_draft_changes_locked() == 0u) {
            s_mod_held.clear();
            s_mods_replace = true;
            s_mods_read.ask();
        }
    }
    void not_written() override {
        const std::lock_guard<std::mutex> lock(s_mods_mutex);
        s_mods_staged.reset();
        if (std::exchange(s_mods_undone, false)) s_mods_draft = s_mods_base;
    }
};
ModsPart s_mods_part;
[[maybe_unused]] const bool s_mods_part_added = (s_transaction.add_part(s_mods_part), true);

// With s_mods_mutex held: the mod the last run's crash named (mods.h crashed_mod), as the lists hold it; null when
// none was named or it is gone (removed since).
galaxy::mods::ModInfo* crashed_mod_locked() {
    const galaxy::mods::CrashedMod crashed = galaxy::mods::crashed_mod();
    if (crashed.id.empty()) return nullptr;
    for (galaxy::mods::ModInfo& mod : s_mods) {
        if (mod.id == crashed.id && !galaxy::mods::built_in(mod)) return &mod;
    }
    return nullptr;
}

void ask_mod_remove();
void reset_open_pack();

enum class CrashAnswer { KeepOff, TurnOn, Remove, Closed };

// The player's answer to the crash question, in the draft (S-5). Keep it off: the mod off. Turn it on again: the mod on
// (Apply offers the restart it starts with). Remove: the mod's
// page with REMOVE's question. Closed (Escape): nothing changes. Not asked again this run. The lists come back with
// that mod selected.
void answer_crash(CrashAnswer answer) {
    std::string id;
    bool remove = false;
    {
        const std::lock_guard<std::mutex> lock(s_mods_mutex);
        s_crash_asked = true;
        s_crash_showing = false;
        galaxy::mods::ModInfo* const mod = crashed_mod_locked();
        if (mod == nullptr) return;
        id = mod->id;
        if (answer == CrashAnswer::KeepOff || answer == CrashAnswer::TurnOn) {
            mod->enabled = answer == CrashAnswer::TurnOn;
            refresh_overlaps_locked();
        } else if (answer == CrashAnswer::Remove) {
            s_mod_options = id;
            s_mod_options_back.clear();
            s_mod_settings_only = false;
            remove = true;
        }
    }
    const char* const said = answer == CrashAnswer::KeepOff  ? "off"
                             : answer == CrashAnswer::TurnOn ? "on"
                             : answer == CrashAnswer::Remove ? "remove"
                                                             : "closed";
    galaxy::modlog::fact("crash.answer." + id, std::string("{\"answer\":\"") + said + "\"}");
    if (remove) {
        ask_mod_remove();
        return;
    }
    select_mods_row(s_settings_draft, "mod:" + id);
}

enum class CommonAnswer { TurnOff, TurnOn, Closed };

// The player's answer to the common-place question about the library s_common. Turn it off: off in the
// draft (Apply offers the restart). Turn them on again: the two mods it faulted under are loaded again
// now (galaxy::mods::reload_later). Closed: nothing changes. Not asked again this run about it.
void answer_common(CommonAnswer answer) {
    std::string id;
    std::optional<galaxy::modlog::FaultsUnder> under;
    {
        const std::lock_guard<std::mutex> lock(s_mods_mutex);
        id = s_common;
        if (id.empty()) return;
        s_common.clear();
        s_common_asked.insert(id);
        s_common_focus = true;
        if (answer == CommonAnswer::TurnOff) {
            for (galaxy::mods::ModInfo& mod : s_mods) {
                if (mod.id != id || !mod.enabled) continue;
                mod.enabled = false;
            }
            refresh_overlaps_locked();
        }
    }
    if (answer == CommonAnswer::TurnOn) {
        under = galaxy::modlog::faults_under(id);
        if (under.has_value()) {
            if (!under->first.empty()) galaxy::mods::reload_later(under->first);
            if (!under->second.empty()) galaxy::mods::reload_later(under->second);
        }
    }
    const char* const said = answer == CommonAnswer::TurnOff ? "off" : answer == CommonAnswer::TurnOn ? "on" : "closed";
    galaxy::modlog::fact("common.answer." + id, std::string("{\"answer\":\"") + said + "\"}");
    select_mods_row(s_settings_draft, "mod:" + id);
}

// With s_mods_mutex held: the first library, on this start and not yet asked about, whose code failed under two
// different mods' calls, and those two; null when none.
galaxy::mods::ModInfo* common_place_locked(galaxy::modlog::FaultsUnder* under) {
    for (galaxy::mods::ModInfo& mod : s_mods) {
        if (!mod.enabled || s_common_asked.count(mod.id) != 0u) continue;
        const std::optional<galaxy::modlog::FaultsUnder> faults = galaxy::modlog::faults_under(mod.id);
        if (!faults.has_value() || faults->second.empty()) continue;
        *under = *faults;
        return &mod;
    }
    return nullptr;
}

void revert_mods_draft() {
    const std::lock_guard<std::mutex> lock(s_mods_mutex);
    s_mods_draft = s_mods_staged ? *s_mods_staged : s_mods_base;
    s_mods_undone = s_mods_staged.has_value();
    s_apply_after_consent = false;
    s_mod_held.clear();
}

// With s_mods_mutex held: the draft's list settled again (the families of saves, overlaps and who wins them) by the
// draft's order and on/off state; needs and conflicts by the draft as it stands (mark_needs: said before Apply),
// another copy and the rest of the start's check by its results (mark_refused).
void refresh_overlaps_locked() {
    galaxy::mods::settle_mods(s_mods);
    galaxy::mods::mark_needs(s_mods);
    mark_refused(s_mods);
}

// With s_mods_mutex held: mod `id` into the list of mods on at `index` (0 the top), or off (`on` false: among the
// others by name). The draft only.
// Why the mod's code did not start this run, as its rows say it: a required permission the player declined is their
// choice, Consent.OffDeclined as the mod log says it (consent.md 2.3), not the loader's L506.
galaxy::mods::NotStartedText mod_not_started_text(const std::string& id) {
    const std::string declined = galaxy::modlog::declined_at_start(id);
    if (declined.empty()) return galaxy::mods::plugin_not_started_text(id);
    return {galaxy::modlog::row_words("Consent.OffDeclined", id, {{"permission", declined}}), true};
}

void place_mod_locked(const std::string& id, bool on, std::size_t index) {
    if (on && s_mods_draft.blocked.contains(id)) return;  // a blocked mod stays off until its page unblocks it
    const auto find = [&] {
        return std::find_if(s_mods.begin(), s_mods.end(), [&](const galaxy::mods::ModInfo& m) { return m.id == id; });
    };
    auto it = find();
    if (it == s_mods.end()) return;
    if (it->mandatory || it->shadowed) return;  // Dev Mode's mandatory mods stay on and first; the mods they stand in for stay off
    const bool turned_on = on && !it->enabled;
    const std::string pack = it->pack_id;
    if (it->enabled != on) {
        galaxy::mods::set_mod_enabled(s_mods, static_cast<std::size_t>(it - s_mods.begin()), on, &s_mods_draft.blocked);
        it = find();
    }
    if (on) {
        const std::size_t enabled = static_cast<std::size_t>(
            std::count_if(s_mods.begin(), s_mods.end(), [](const galaxy::mods::ModInfo& m) { return m.enabled; }));
        const std::size_t pinned = static_cast<std::size_t>(
            std::count_if(s_mods.begin(), s_mods.end(), [](const galaxy::mods::ModInfo& m) { return m.mandatory; }));
        const std::size_t from = static_cast<std::size_t>(it - s_mods.begin());
        const std::size_t to = std::max(pinned, std::min(index, enabled - 1u));
        if (from < to) {
            std::rotate(s_mods.begin() + from, s_mods.begin() + from + 1, s_mods.begin() + to + 1);
        } else if (from > to) {
            std::rotate(s_mods.begin() + to, s_mods.begin() + from, s_mods.begin() + from + 1);
        }
        // A pack turned on from one member: its members where that one went, in the pack's order (MODQA-046).
        if (turned_on) galaxy::mods::keep_pack_order(s_mods, pack);
    }
    for (std::size_t i = 0; i < s_mods.size(); ++i) {
        s_mods[i].order = static_cast<unsigned>(i + 1u);
    }
    refresh_overlaps_locked();
}

// Mod import (the MODS page's rows and files dropped on the window): one batch at a time on its own thread; the
// IMPORT MOD row shows its progress and result.
std::mutex s_mod_import_mutex;
std::string s_mod_import_value;    // the row's value: progress, then the outcome
std::string s_mod_import_message;  // the outcome, the row's help
std::atomic<bool> s_mod_import_busy{false};
std::atomic<bool> s_mod_dialog_open{false};

// The last batch's outcomes for the result page: the same page after a drop, the picker, Open with or a
// link. Under s_mod_import_mutex; the page shows from the batch's end until Done.
struct ImportOutcome {
    std::string source;   // the file or folder's name
    std::string outcome;  // IMPORTED, UPDATED, ALREADY IN YOUR MODS, OLDER VERSION, NOT IMPORTED or FAILED
    std::string title;    // the mod's name (else the source's)
    std::string id;       // its folder in the mods folder ("" when nothing was added)
    std::string message;  // the importer's line (its words before ": " translated)
    bool ok = false;
    bool added = false;  // a mod added or updated: a restart plays it
    bool checked = false;
    bool refused = false;
    std::vector<galaxy::mods::ImportResult::Finding> findings;
    // An older version than the installed one, not placed: the file, for the page's INSTALL THE OLDER VERSION (M-106).
    std::filesystem::path older;
    // Its takes_over ids with no mod of theirs in the mods folder: what they kept moves to it at its first start
    // (services/save.md 6), and the page says so under it ("Takes over what {old} kept"; installing is the answer).
    std::vector<std::string> takes_over;
};
std::vector<ImportOutcome> s_import_outcomes;
std::atomic<bool> s_import_page_open{false};

// A mod's request screens (galaxy/mod_screens.h: mods.install, save.game's offer): at most one up, over the game on
// MODS, answered once through post_screen_answer (the game thread runs it at a frame's start). Under s_ask_mutex, which
// is taken after s_mods_mutex when both are (never the other way) and never with s_mod_import_mutex.
std::mutex s_ask_mutex;
struct InstallAsk {
    std::filesystem::path file;
    std::string asker;
    std::function<void(std::int32_t)> done;
    bool importing = false;  // INSTALL pressed: the import runs, its result page shows, and its outcome answers
    galaxy::mods::ImportPeek peek;  // the file's mod and the installed one of its id, read when asked
};
std::optional<InstallAsk> s_install_ask;
struct OfferAsk {
    galaxy::mods::OfferFacts facts;
    std::string asker;
    std::function<void(std::int32_t, std::uint32_t)> done;
    std::uint32_t picked = 0;  // 1-6: the file the confirm asks about; 0: the files to pick from
};
std::optional<OfferAsk> s_offer_ask;
struct HostAsk {  // net.internet's request_host
    std::string asker;
    std::string host;
    std::string why;
    std::function<void(std::int32_t)> done;
    bool focus = false;  // set once the screen is open: the focus goes to NOT NOW, so a press meant for the game allows nothing
};
std::optional<HostAsk> s_host_ask;
constexpr const char* kHostAnswer = "net.host:";  // ModInfo::permission_answers' name of an allowed server

struct StackAsk {
    std::string asker;
    std::function<void(std::int32_t)> done;
    galaxy::mods::StackPlan plan;
    std::vector<galaxy::mods::ModInfo> now;  // the list the plan changes
    bool restore = true;                     // the player's list comes back the next time they launch Nebula
    bool focus = false;                      // as HostAsk's: the focus goes to NOT NOW once the screen is open
};
std::optional<StackAsk> s_stack_ask;

// A one-click link (galaxy/mod_link.h): the player is asked before anything is requested, then the file is downloaded and
// imported as one they opened. The first one stays: a page that sends another cannot change what a press answers.
struct LinkAsk {
    galaxy::mod_link::Link link;
    bool fetching = false;  // allowed: the download runs (s_link_cancel stops it)
    bool focus = true;      // as HostAsk's
};
std::optional<LinkAsk> s_link_ask;
// Whether this system's Nebula downloads what a link names: where the update check's HTTPS is (not on Android and iOS).
#if defined(_WIN32) || defined(NEBULA_UPDATE_CHECK)
#define GALAXY_LINKS_INSTALL 1
constexpr bool kLinksInstall = true;
#else
constexpr bool kLinksInstall = false;
#endif
std::atomic<bool> s_link_cancel{false};
std::atomic<std::uint64_t> s_link_bytes{0};
// The downloaded file, removed once its import is over (kept while the result page offers INSTALL THE OLDER VERSION). Under
// s_mod_import_mutex.
std::filesystem::path s_link_file;

// With s_ask_mutex held: whether the link's screen shows. It waits for an import and its result.
bool link_ask_shows_locked() {
    return s_link_ask && !s_import_page_open.load(std::memory_order_acquire) && !s_mod_import_busy.load(std::memory_order_acquire) &&
           !s_mod_dialog_open.load(std::memory_order_acquire);
}

void drop_link_file() {
    std::filesystem::path file;
    {
        const std::lock_guard<std::mutex> lock(s_mod_import_mutex);
        file.swap(s_link_file);
    }
#if defined(GALAXY_LINKS_INSTALL)
    if (!file.empty()) galaxy::mods::drop_fetched(file);
#endif
}

// With s_ask_mutex held: the install request's answer, its screen closed.
void answer_install_locked(std::int32_t status) {
    if (!s_install_ask) return;
    galaxy::mods::post_screen_answer([done = std::move(s_install_ask->done), status] {
        if (done) done(status);
    });
    s_install_ask.reset();
}

// With s_ask_mutex held: the proposal's answer, its screen closed.
void answer_stack_locked(std::int32_t status) {
    if (!s_stack_ask) return;
    galaxy::mods::post_screen_answer([done = std::move(s_stack_ask->done), status] {
        if (done) done(status);
    });
    s_stack_ask.reset();
}

// With s_ask_mutex held: the offer's answer, its screen closed.
void answer_offer_locked(std::int32_t status, std::uint32_t file) {
    if (!s_offer_ask) return;
    galaxy::mods::post_screen_answer([done = std::move(s_offer_ask->done), status, file] {
        if (done) done(status, file);
    });
    s_offer_ask.reset();
}

// With s_ask_mutex held: request_host's answer, its screen closed.
void answer_host_locked(std::int32_t status) {
    if (!s_host_ask) return;
    galaxy::mods::post_screen_answer([done = std::move(s_host_ask->done), status] {
        if (done) done(status);
    });
    s_host_ask.reset();
}

// A request's screen showing (an install whose import runs shows the lists, then the import's result).
bool request_screen_up() {
    const std::lock_guard<std::mutex> lock(s_ask_mutex);
    return s_offer_ask.has_value() || s_host_ask.has_value() || s_stack_ask.has_value() ||
           (s_install_ask && !s_install_ask->importing) || link_ask_shows_locked();
}

// Escape, B, NO or the menu closed: an unanswered request is the player's no. An import already running answers by
// its outcome.
void deny_asks() {
    const std::lock_guard<std::mutex> lock(s_ask_mutex);
    if (s_install_ask && !s_install_ask->importing) answer_install_locked(LUMA_E_DENIED);
    answer_offer_locked(LUMA_E_DENIED, 0u);
    answer_host_locked(LUMA_E_DENIED);
    answer_stack_locked(LUMA_E_DENIED);
    if (s_link_ask && s_link_ask->fetching) {
        s_link_cancel.store(true, std::memory_order_release);  // its thread closes the screen
    } else {
        s_link_ask.reset();
    }
}

// The import thread's end: an install request's import answers it by its outcome (J-SM2: it starts at the next start).
void finish_install_ask(const std::vector<ImportOutcome>& outcomes) {
    const std::lock_guard<std::mutex> lock(s_ask_mutex);
    if (!s_install_ask || !s_install_ask->importing) return;
    std::int32_t status = LUMA_E_FORMAT;  // refused by the validator, or failed (the file changed or went)
    if (!outcomes.empty()) {
        const std::string& outcome = outcomes.front().outcome;
        if (outcome == "IMPORTED" || outcome == "UPDATED") {
            status = LUMA_OK;
        } else if (outcome == "ALREADY IN YOUR MODS" || outcome == "OLDER VERSION") {
            status = LUMA_E_EXISTS;  // the same or a newer version is installed (services/mods.md: install.DoneEvent)
        }
    }
    answer_install_locked(status);
}

// ---- A text option typed in (services/mods.md 8.4) ----
// The row being typed in: keys and typed text go to it until Enter (kept in the draft, applied as any option) or
// Escape (dropped). A pad edits the last character: up and down change it, right adds one, left or X deletes one,
// A or Y keeps, B drops. Under s_text_mutex, taken last: nothing else is locked while it is held.
struct TextEdit {
    std::string mod;
    std::string key;
    std::string text;
    std::uint32_t max_length = 0;
    bool pad = false;  // the last key was a pad's: its help says the pad's keys
    bool number = false;  // a number option's value typed in: digits, a point and a minus only
};
std::mutex s_text_mutex;
std::optional<TextEdit> s_text_edit;
std::atomic<bool> s_text_editing{false};

// RetroAchievements' sign-in typed in the menu (ui/settings_retro_page.h) is the text editor's too, under this mod id:
// "pu" then "p" (user name, password), "tu" then "t" (user name, token).
constexpr std::string_view kRetroEdit = "\x01retro";
std::string s_retro_user;  // typed first; under s_text_mutex
std::atomic<bool> s_retro_ask_sign_out{false};
void retro_edit_ended(TextEdit edit, bool keep);

// The characters a pad steps through for a sign-in, where a small letter and a capital are two things.
constexpr std::string_view kPadSecret =
    " abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789!\"#$%&'()*+,-./:;<=>?@[\\]^_`{|}~";

// The characters a pad steps through (the overlay's font draws capitals).
constexpr std::string_view kPadCharacters = " ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789.,!?-_'";
constexpr std::string_view kPadDigits = "0123456789.-";
constexpr std::uint32_t kNumberTyped = 24u;  // characters of a typed number at most

// A number option's left or right, held: the steps it moves. Each press within a quarter second of the last one the same
// way (a held key's repeats) counts; after 8 the step is 10 times larger, after 16 a hundred, after 24 a thousand, then
// ten thousand: a range of 65535 values crosses in a few seconds. With s_mods_mutex held.
struct NumberHold {
    std::string row;
    int direction = 0;
    unsigned count = 0;
    std::chrono::steady_clock::time_point last{};
};
NumberHold s_number_hold;

double number_hold_steps(const std::string& row, int delta) {
    const auto now = std::chrono::steady_clock::now();
    const int direction = delta < 0 ? -1 : 1;
    if (s_number_hold.row == row && s_number_hold.direction == direction && now - s_number_hold.last < std::chrono::milliseconds(250)) {
        ++s_number_hold.count;
    } else {
        s_number_hold = NumberHold{row, direction, 0u, now};
    }
    s_number_hold.last = now;
    const unsigned tier = std::min(s_number_hold.count / 8u, 4u);
    double scale = 1.0;
    for (unsigned i = 0; i < tier; ++i) scale *= 10.0;
    return static_cast<double>(delta) * scale;
}

// What a typed character may add to the edit.
bool edit_takes(const TextEdit& edit, std::string_view point) {
    if (!edit.number) return true;
    return point.size() == 1u && kPadDigits.find(point[0]) != std::string_view::npos;
}

std::uint32_t code_points(std::string_view text) {
    std::uint32_t n = 0u;
    for (const char c : text) n += (static_cast<unsigned char>(c) & 0xC0u) != 0x80u ? 1u : 0u;
    return n;
}

void drop_last_point(std::string& text) {
    while (!text.empty()) {
        const bool lead = (static_cast<unsigned char>(text.back()) & 0xC0u) != 0x80u;
        text.pop_back();
        if (lead) return;
    }
}

void begin_text_edit(std::string mod, std::string key, std::string text, std::uint32_t max_length, bool pad, bool number = false) {
    const std::lock_guard<std::mutex> lock(s_text_mutex);
    s_text_edit = TextEdit{std::move(mod), std::move(key), std::move(text), number ? kNumberTyped : max_length, pad, number};
    s_text_edit->text.reserve(512u);  // a secret is not left behind by the text growing
    s_text_editing.store(true, std::memory_order_release);
}

// Enter keeps the typed text in the draft (an empty one is the mod's default); Escape, closing the menu or the mod's
// page drops it.
void end_text_edit(bool keep) {
    std::optional<TextEdit> edit;
    {
        const std::lock_guard<std::mutex> lock(s_text_mutex);
        edit.swap(s_text_edit);
        s_text_editing.store(false, std::memory_order_release);
    }
    if (edit && edit->mod == kRetroEdit) {
        retro_edit_ended(std::move(*edit), keep);
        return;
    }
    if (!keep || !edit) return;
    const std::lock_guard<std::mutex> lock(s_mods_mutex);
    for (galaxy::mods::ModInfo& mod : s_mods) {
        if (mod.id != edit->mod) continue;
        for (galaxy::mods::ModOption& option : mod.options) {
            if (option.key != edit->key) continue;
            if (option.kind == "text" && !edit->number) option.text = edit->text;
            if (option.kind != "number" || !edit->number || mod.luma == nullptr) continue;
            // A typed number is kept when it is one of the option's values; anything else leaves it as it was.
            for (const galaxy::luma::Option& entry : mod.luma->options) {
                if (entry.id != option.key) continue;
                if (const std::optional<std::string> value = galaxy::luma::number_value(entry, edit->text)) option.text = *value;
            }
        }
    }
}

// Typed text (WM_CHAR, SDL's text input): each character that fits is added; controls are not text.
bool type_text(std::string_view utf8) {
    const std::lock_guard<std::mutex> lock(s_text_mutex);
    if (!s_text_edit) return false;
    for (std::size_t i = 0; i < utf8.size();) {
        std::size_t length = 1u;
        const auto b = static_cast<unsigned char>(utf8[i]);
        if (b >= 0xF0u) length = 4u; else if (b >= 0xE0u) length = 3u; else if (b >= 0xC0u) length = 2u;
        const std::string_view point = utf8.substr(i, length);
        i += length;
        s_text_edit->pad = false;
        if (!edit_takes(*s_text_edit, point)) continue;
        std::string next = s_text_edit->text;
        next.append(point);
        if (galaxy::mods::text_option_fits(next, s_text_edit->max_length)) s_text_edit->text = std::move(next);
    }
    return true;
}

// A key while a text is typed in: every key is the editor's (the game and the menu see none; F1 does nothing). A
// keyboard's arrows do nothing (the text is typed); a pad's edit the last character.
bool text_edit_key(std::uintptr_t key, bool was_down, bool accept, bool from_pad) {
    if (accept || key == VK_RETURN) {
        if (!was_down) end_text_edit(true);
        return true;
    }
    if (key == VK_ESCAPE) {
        if (!was_down) end_text_edit(false);
        return true;
    }
    if (key == VK_F1) return true;
    const std::lock_guard<std::mutex> lock(s_text_mutex);
    if (!s_text_edit) return true;
    std::string& text = s_text_edit->text;
    s_text_edit->pad = from_pad;
    if (!from_pad && key != VK_BACK) return true;
    if (key == VK_BACK || key == VK_LEFT) {
        drop_last_point(text);
    } else if (key == VK_RIGHT) {
        const char first = s_text_edit->number ? '0' : s_text_edit->mod == kRetroEdit ? 'a' : 'A';
        std::string next = text + (text.empty() ? first : text.back() & 0x80 ? first : text.back());
        if (galaxy::mods::text_option_fits(next, s_text_edit->max_length)) text = std::move(next);
    } else if (key == VK_UP || key == VK_DOWN) {
        const std::string_view characters = s_text_edit->number              ? kPadDigits
                                            : s_text_edit->mod == kRetroEdit ? kPadSecret
                                                                            : kPadCharacters;
        if (text.empty()) {
            const std::string first(1u, characters[s_text_edit->number ? 0u : 1u]);
            if (galaxy::mods::text_option_fits(first, s_text_edit->max_length)) text = first;
            return true;
        }
        std::size_t at = characters.find(text.back());
        if ((text.back() & 0x80) != 0 || at == std::string_view::npos) {
            drop_last_point(text);
            at = 0u;
        } else {
            text.pop_back();
        }
        const std::size_t count = characters.size();
        at = key == VK_UP ? (at + 1u) % count : (at + count - 1u) % count;
        text.push_back(characters[at]);
    }
    return true;
}

// The player's DON'T ASK AGAIN for `id`, pressed on the request a mod made during play: a transaction of its own with that
// one answer (S-5). The page's draft keeps it too, and nothing else of the draft is written.
class InstallAnswerPart final : public ui::SettingsPart {
public:
    explicit InstallAnswerPart(std::string id) : id_(std::move(id)) {}
    unsigned changes() const override {
        const std::lock_guard<std::mutex> lock(s_mods_mutex);
        (void)mods_list();
        return std::any_of(s_mods_saved.begin(), s_mods_saved.end(),
                           [&](const galaxy::mods::ModInfo& m) { return m.id == id_ && !m.install_ask_never; }) ? 1u : 0u;
    }
    void revert() override {}
    bool stage(std::vector<galaxy::settings::StagedFile>& files) const override {
        const std::lock_guard<std::mutex> lock(s_mods_mutex);
        galaxy::mods::ModSettings next = s_mods_base;
        answer(next.list);
        return galaxy::mods::mod_settings_files(next, s_mods_base, files);
    }
    void publish(const ui::CommitToken&) override {
        const std::lock_guard<std::mutex> lock(s_mods_mutex);
        answer(s_mods);
        answer(s_mods_saved);
    }

private:
    void answer(std::vector<galaxy::mods::ModInfo>& mods) const {
        for (galaxy::mods::ModInfo& mod : mods) {
            if (mod.id == id_) mod.install_ask_never = true;
        }
    }
    std::string id_;
};

// The player's ALLOW for a server a mod asked for during play: a transaction of its own with that one answer, as
// InstallAnswerPart. The mod's page takes it back.
class HostAnswerPart final : public ui::SettingsPart {
public:
    HostAnswerPart(std::string id, const std::string& host) : id_(std::move(id)), name_(kHostAnswer + host) {}
    unsigned changes() const override {
        const std::lock_guard<std::mutex> lock(s_mods_mutex);
        (void)mods_list();
        return std::any_of(s_mods_saved.begin(), s_mods_saved.end(), [&](const galaxy::mods::ModInfo& m) {
                   const auto found = m.permission_answers.find(name_);
                   return m.id == id_ && (found == m.permission_answers.end() || !found->second.granted);
               }) ? 1u : 0u;
    }
    void revert() override {}
    bool stage(std::vector<galaxy::settings::StagedFile>& files) const override {
        const std::lock_guard<std::mutex> lock(s_mods_mutex);
        galaxy::mods::ModSettings next = s_mods_base;
        answer(next.list);
        return galaxy::mods::mod_settings_files(next, s_mods_base, files);
    }
    void publish(const ui::CommitToken&) override {
        const std::lock_guard<std::mutex> lock(s_mods_mutex);
        answer(s_mods);
        answer(s_mods_saved);
    }

private:
    void answer(std::vector<galaxy::mods::ModInfo>& mods) const {
        for (galaxy::mods::ModInfo& mod : mods) {
            if (mod.id == id_) mod.permission_answers[name_] = {true, "1"};
        }
    }
    std::string id_;
    std::string name_;
};

const char* import_outcome_word(const galaxy::mods::ImportResult& result) {
    if (result.refused) return "NOT IMPORTED";
    if (!result.ok) return "FAILED";
    if (result.already) return "ALREADY IN YOUR MODS";
    if (result.older) return "OLDER VERSION";
    return result.replaced ? "UPDATED" : "IMPORTED";
}

// In a harness run, each line the result page shows for a file as the fact import.<file name> (test-harness.md 4), in
// the page's order: line 1 what happened {"line": 1, "text": the outcome word, "title", "id" ("" when nothing was
// added), "checked", "refused"}; then each finding {"line", "text", "code", "file", "at" ("<line>:<column>", when it
// names one), "error"}.
void write_import_facts() {
    std::vector<ImportOutcome> outcomes;
    {
        const std::lock_guard<std::mutex> lock(s_mod_import_mutex);
        outcomes = s_import_outcomes;
    }
    for (const ImportOutcome& o : outcomes) {
        const std::string key = "import." + o.source;
        std::string json = "{\"line\":1,\"text\":";
        galaxy::modlog::append_json_text(json, o.outcome);
        json += ",\"title\":";
        galaxy::modlog::append_json_text(json, o.title);
        json += ",\"id\":";
        galaxy::modlog::append_json_text(json, o.id);
        json += std::string(",\"checked\":") + (o.checked ? "true" : "false") + ",\"refused\":" + (o.refused ? "true" : "false") + "}";
        galaxy::modlog::fact(key, json);
        std::uint32_t line = 1;
        for (const std::string& old : o.takes_over) {
            std::string one = "{\"line\":" + std::to_string(++line) + ",\"text\":";
            galaxy::modlog::append_json_text(one, galaxy::modlog::row_words("Mods.TakesOver", o.id, {{"old", old}}));
            one += ",\"takes_over\":";
            galaxy::modlog::append_json_text(one, old);
            one += '}';
            galaxy::modlog::fact(key, one);
        }
        for (const galaxy::mods::ImportResult::Finding& f : o.findings) {
            std::string one = "{\"line\":" + std::to_string(++line) + ",\"text\":";
            galaxy::modlog::append_json_text(one, f.text);
            one += ",\"code\":" + std::to_string(f.code) + ",\"file\":";
            galaxy::modlog::append_json_text(one, f.file);
            if (f.line != 0u) {
                one += ",\"at\":\"" + std::to_string(f.line) + (f.column != 0u ? ":" + std::to_string(f.column) : std::string()) + "\"";
            }
            one += std::string(",\"error\":") + (f.error ? "true" : "false") + "}";
            galaxy::modlog::fact(key, one);
        }
    }
}

// The validator on a package before it is placed (validator.md 2 "at import"), against the packages placed now but the
// one it replaces. Off the UI thread: takes s_mods_mutex only to copy the list.
bool check_import_package(const std::filesystem::path& staged, const std::string& id, galaxy::mods::ImportResult& result) {
    std::vector<galaxy::modlog::StartPackage> others;
    {
        const std::lock_guard<std::mutex> lock(s_mods_mutex);
        for (const galaxy::mods::ModInfo& mod : mods_list()) {
            if (mod.package && mod.id != id) others.push_back({mod.id, mod.path, mod.enabled});
        }
    }
    const galaxy::modlog::ImportCheck found = galaxy::modlog::check_import(staged, others);
    result.checked = found.ran;
    result.refused = found.refused;
    for (const galaxy::modlog::ImportFinding& f : found.findings) {
        result.findings.push_back({f.error, f.code, f.file, f.text, f.line, f.column});
    }
    return !found.refused;
}

// One file or folder imported, off the UI thread: its outcome, as the result page shows it. `i` of `count`, for the progress.
ImportOutcome import_one(const std::filesystem::path& source, const std::filesystem::path& folder, std::size_t i, std::size_t count, bool allow_older) {
    const auto progress = [&](const galaxy::mods::ImportProgress& p) {
        char text[32]{};
        const unsigned percent =
            p.total != 0u ? static_cast<unsigned>(std::min<std::uint64_t>(99u, p.done * 100u / p.total)) : 0u;
        if (count > 1u) {
            std::snprintf(text, sizeof(text), "%zu/%zu: %u%%", i + 1u, count, percent);
        } else {
            std::snprintf(text, sizeof(text), "IMPORTING %u%%", percent);
        }
        const std::lock_guard<std::mutex> lock(s_mod_import_mutex);
        s_mod_import_value = text;
    };
    galaxy::mods::ImportResult result;
    if (folder.empty()) {
        result.message = "NO MODS FOLDER";
    } else {
        // An exception out of this thread ends the process: a failed import is a result.
        try {
            galaxy::mods::g_switch_converter = &galaxy::mods::switch_converter;
            // A .lumas is a modpack: checked whole, placed in the packs folder (CONTRACT-M1-M2 6).
            result = galaxy::mods::is_pack_file(source)
                         ? galaxy::mods::import_pack(source, folder, galaxy::modlog::check_pack_import(), progress)
                         : galaxy::mods::import_mod(source, folder, progress, nullptr, check_import_package, allow_older);
        } catch (const std::exception&) {
            result = galaxy::mods::ImportResult{};
            result.message = "THE IMPORT FAILED";
        }
    }
    std::cerr << "[mods] import " << galaxy::path_text(source) << ": " << result.message << " (" << result.files
              << " files, " << (result.bytes >> 20u) << " MB)\n";
    // A host that kept a copy of the file (iOS Documents/Imported) lets it go once the mod is in.
    galaxy::imported_file(source, result.ok);
    ImportOutcome one;
    one.ok = result.ok;
    one.added = result.ok && !result.already;
    one.source = galaxy::path_text(source.filename());
    one.outcome = import_outcome_word(result);
    one.title = result.title.empty() ? one.source : result.title;
    one.id = result.ok ? result.id : std::string();
    one.message = result.message;
    one.checked = result.checked;
    one.refused = result.refused;
    one.findings = std::move(result.findings);
    // What another archive held that no mod may have is said, with the first few names (M-7). A package that holds
    // any is refused, its findings naming each.
    if (result.ok && result.skipped != 0u) {
        std::string names;
        for (const std::string& name : result.skipped_names) names += (names.empty() ? "" : ", ") + name;
        if (result.skipped > result.skipped_names.size()) names += ", ...";
        const std::string left_out = std::to_string(result.skipped);
        std::string text = galaxy::modlog::row_words("Mods.EntriesLeftOut", one.title, {{"n", left_out}, {"names", names}});
        if (text.empty()) {  // a game library of another release has no such row
            text = left_out + " entries were left out, because a mod may not have links or names that lead out of its folder: " + names;
        }
        one.findings.push_back({false, 0u, one.source, std::move(text), 0u, 0u});
    }
    if (result.ok && result.programs != 0u) {
        std::string names;
        for (const std::string& name : result.program_names) names += (names.empty() ? "" : ", ") + name;
        if (result.programs > result.program_names.size()) names += ", ...";
        std::string text = galaxy::modlog::row_words("Mods.ProgramsLeftOut", one.title, {{"names", names}});
        if (text.empty()) text = "Programs in this archive were left out: " + names;
        one.findings.push_back({false, 0u, one.source, std::move(text), 0u, 0u});
    }
    // What came of the Switch version's files, with how many of its pictures have a texture in this game.
    if (result.ok && result.switch_pictures != 0u) {
        const std::string matched = std::to_string(result.switch_matched);
        const std::string pictures = std::to_string(result.switch_pictures);
        const std::string movies = std::to_string(result.switch_movies_in);
        const auto note = [&one](std::string text) {
            if (!text.empty()) one.findings.push_back({false, 0u, one.source, std::move(text), 0u, 0u});
        };
        note(galaxy::modlog::row_words("Mods.SwitchImported", one.title,
                                       {{"matched", matched}, {"pictures", pictures}, {"movies", movies}}));
        if (result.switch_movies_in < result.switch_movies) note(galaxy::modlog::row_words("Mods.SwitchMovies", one.title, {}));
    }
    if (result.older) one.older = source;
    if (result.ok && !result.already && !result.id.empty()) {
        if (const std::optional<galaxy::luma::Manifest> manifest = galaxy::luma::read_manifest(folder / result.id)) {
            for (const std::string& old : manifest->takes_over) {
                std::error_code exists_error;
                if (!old.empty() && !std::filesystem::exists(folder / old, exists_error)) one.takes_over.push_back(old);
            }
        }
    }
    return one;
}

// What the result page says of a file whose import threw: never an import that still runs.
ImportOutcome import_threw(const std::filesystem::path& source) {
    ImportOutcome one;
    one.source = galaxy::path_text(source.filename());
    one.title = one.source;
    one.outcome = "FAILED";
    one.message = "THE IMPORT FAILED";
    return one;
}

// False when it did not begin (nothing to import, or an import running). `problem`: what the picker could not hand over
// (galaxy::picked_files_problem), said with the imports' outcome, or alone when nothing came.
// `allow_older`: the player chose INSTALL THE OLDER VERSION for these files (M-106).
bool run_mod_imports(std::vector<std::filesystem::path> sources, std::string problem = {}, bool allow_older = false) {
    if (sources.empty()) {
        if (!problem.empty()) {
            const std::lock_guard<std::mutex> lock(s_mod_import_mutex);
            s_mod_import_value = "FAILED";
            s_mod_import_message = std::move(problem);
        }
        return false;
    }
    if (s_mod_import_busy.exchange(true, std::memory_order_acq_rel)) {
        const std::lock_guard<std::mutex> lock(s_mod_import_mutex);
        s_mod_import_message = "AN IMPORT IS RUNNING: TRY AGAIN WHEN IT ENDS";
        return false;
    }
    // Started as a whole or not at all: no thread means no import runs.
    const bool started = galaxy::guarded_step("the mod import", [&] {
        std::thread([sources = std::move(sources), problem = std::move(problem), allow_older, run = s_writers.begin()] {
            std::vector<ImportOutcome> outcomes = galaxy::guarded_outcomes<ImportOutcome>(
                "a mod import", sources.size(),
                [&](std::size_t i) { return import_one(sources[i], galaxy::mods::mods_folder(), i, sources.size(), allow_older); },
                [&](std::size_t i) { return import_threw(sources[i]); });
            galaxy::guarded_steps(
                "the mod import's end", [&] { finish_install_ask(outcomes); },
                [&] {
                    std::string message;
                    bool added = false;
                    std::size_t failed = sources.size();
                    for (const ImportOutcome& one : outcomes) {
                        message += (message.empty() ? "" : ". ") + one.message;
                        added = added || one.added;
                        failed -= one.ok ? 1u : 0u;
                    }
                    const std::lock_guard<std::mutex> lock(s_mod_import_mutex);
                    if (!problem.empty()) message += ". " + problem;
                    s_mod_import_value = failed == 0u && problem.empty() ? "DONE" : failed == sources.size() ? "FAILED" : "SOME FAILED";
                    // The restart note only when a mod was added or updated: one already there changes nothing.
                    s_mod_import_message = added ? message + ". MODS APPLY WHEN NEBULA RESTARTS" : message;
                    s_import_outcomes = std::move(outcomes);
                },
                [] {
                    // A downloaded file is not needed any more, unless the page offers to install that older version.
                    bool wanted = false;
                    {
                        const std::lock_guard<std::mutex> lock(s_mod_import_mutex);
                        for (const ImportOutcome& one : s_import_outcomes) wanted = wanted || (!s_link_file.empty() && one.older == s_link_file);
                    }
                    if (!wanted) drop_link_file();
                },
                // Its facts once the module's words are there (a takes_over line is a row of its table): an import at the
                // start (Open with, --import) runs before the game module's log is found.
                [] { galaxy::modlog::after_begin(write_import_facts); },
                // The lists read again first: the result page opens on them as they now are, and its keys never meet them half read.
                [] {
                    ModsRead read = s_mods_read.read_now();
                    const std::lock_guard<std::mutex> lock(s_mods_mutex);
                    (void)mods_list();
                    take_mods_locked(std::move(read));
                },
                [] { s_import_page_open.store(true, std::memory_order_release); }, [] { s_mod_import_busy.store(false, std::memory_order_release); });
        }).detach();
    });
    if (!started) {
        {
            const std::lock_guard<std::mutex> lock(s_mod_import_mutex);
            s_mod_import_value = "FAILED";
            s_mod_import_message = "THE IMPORT FAILED";
        }
        finish_install_ask({});
        s_mod_import_busy.store(false, std::memory_order_release);
    }
    return started;
}

// The link's file downloaded, then imported as one the player opened; the result page says what came of it.
void fetch_link(const galaxy::mod_link::Link& link) {
    galaxy::mods::Fetched fetched;
#if defined(GALAXY_LINKS_INSTALL)
    try {
        fetched = galaxy::mods::fetch_mod(link, galaxy::mods::mods_folder(), s_link_cancel,
                                          [](std::uint64_t bytes) { s_link_bytes.store(bytes, std::memory_order_relaxed); });
    } catch (const std::exception&) {
        fetched.message = "THE IMPORT FAILED";
    }
#endif
    const auto close = [] {
        const std::lock_guard<std::mutex> lock(s_ask_mutex);
        s_link_ask.reset();
    };
    if (!fetched.file.empty()) {
        // A file opened meanwhile is imported first.
        while (s_mod_import_busy.load(std::memory_order_acquire) && !s_link_cancel.load(std::memory_order_acquire)) {
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
        }
        {
            const std::lock_guard<std::mutex> lock(s_mod_import_mutex);
            s_link_file = fetched.file;
        }
        const bool started = !s_link_cancel.load(std::memory_order_acquire) && run_mod_imports({fetched.file});
        if (!started) drop_link_file();
        close();
        return;
    }
    if (!s_link_cancel.load(std::memory_order_acquire) || fetched.message != "THE DOWNLOAD WAS STOPPED") {
        ImportOutcome one;
        one.source = link.file;
        one.title = link.host;
        one.outcome = "FAILED";
        one.message = fetched.message;
        const std::lock_guard<std::mutex> lock(s_mod_import_mutex);
        s_mod_import_value = "FAILED";
        s_mod_import_message = one.message;
        s_import_outcomes.clear();
        s_import_outcomes.push_back(std::move(one));
        s_import_page_open.store(true, std::memory_order_release);
    } else {
        const std::lock_guard<std::mutex> lock(s_mod_import_mutex);
        s_mod_import_message = fetched.message;
    }
    close();
}

// INSTALL on the link's question.
void allow_link() {
    galaxy::mod_link::Link link;
    {
        const std::lock_guard<std::mutex> lock(s_ask_mutex);
        if (!s_link_ask || s_link_ask->fetching) return;
        s_link_ask->fetching = true;
        s_link_ask->focus = true;
        link = s_link_ask->link;
        s_link_cancel.store(false, std::memory_order_release);
        s_link_bytes.store(0u, std::memory_order_relaxed);
    }
    const bool started = galaxy::guarded_step("the mod download", [&] {
        std::thread([link, run = s_writers.begin()] { galaxy::guarded_step("a mod download", [&] { fetch_link(link); }); }).detach();
    });
    if (!started) {
        const std::lock_guard<std::mutex> lock(s_ask_mutex);
        s_link_ask.reset();
    }
}

// The picker for archives or folders (the game keeps running).
void start_mod_import_dialog(bool folders) {
    if (!opens_on_desktop("the mod picker")) {
        return;
    }
    if (s_mod_dialog_open.exchange(true, std::memory_order_acq_rel)) {
        return;
    }
    host_window::pick_files(folders ? host_window::FilePick::ModFolders : host_window::FilePick::ModArchives, [](galaxy::PickedFiles picked) {
        s_mod_dialog_open.store(false, std::memory_order_release);
        run_mod_imports(std::move(picked.files), galaxy::picked_files_problem(picked));
    });
}

std::vector<SettingsRow> mods_page(const RenderConfig& render);

// The name of a language folder as the menu says it.
std::string language_name(std::string_view folder) {
    static constexpr std::pair<const char*, const char*> kNames[] = {
        {"English", "ENGLISH"}, {"French", "FRENCH"}, {"Spanish", "SPANISH"}, {"German", "GERMAN"},
        {"Italian", "ITALIAN"}, {"Dutch", "DUTCH"}, {"Japanese", "JAPANESE"}, {"Korean", "KOREAN"},
        {"Portuguese", "PORTUGU\xC3\x8AS"},
        {"SimpChinese", "SIMPLIFIED CHINESE"}, {"TradChinese", "TRADITIONAL CHINESE"}};
    for (const auto& [suffix, name] : kNames) {
        if (folder.ends_with(suffix)) return name;
    }
    return mods_ui_text(folder, 12u);
}

// The language folder the next start plays in (the language setting applies at the next start, as mods do).
std::string next_start_language_folder() {
    std::string game_id = galaxy::mods::mods_game_id();
    if (game_id.empty()) game_id = "RMGE01";
    const RuntimeSettings settings = get_runtime_settings();
    return galaxy::game_language_folder(game_id, galaxy::story_language_resolved(settings.language, settings.story_language));
}

// The selection to a row of the MODS page (after a change moved it).
void select_mods_row(const RenderConfig& render, const std::string& key) {
    const std::vector<SettingsRow> rows = mods_page(render);
    for (std::size_t r = 0; r < rows.size(); ++r) {
        if (rows[r].key == key) {
            s_native_settings_row.store(static_cast<unsigned>(r), std::memory_order_relaxed);
            return;
        }
    }
}

// What a mod changes, its conflicts by the draft's order, or why it does nothing: the line under the page.
// What two mods both change, counted: "2 FILES, 1 TEXTURE".
std::string overlap_counts(const galaxy::mods::ModOverlap& overlap) {
    std::string what;
    if (overlap.files != 0u) what = std::to_string(overlap.files) + (overlap.files == 1u ? " FILE" : " FILES");
    if (overlap.textures != 0u) {
        what += (what.empty() ? "" : ", ") + std::to_string(overlap.textures) + (overlap.textures == 1u ? " TEXTURE" : " TEXTURES");
    }
    if (overlap.settings != 0u) {
        what += (what.empty() ? "" : ", ") + std::to_string(overlap.settings) + (overlap.settings == 1u ? " SETTING" : " SETTINGS");
    }
    return what;
}

std::string mod_details(const galaxy::mods::ModInfo& mod) {
    // Official Dev Mode's toolkit (--mandatory-mod): on and first for the session, never turned off, blocked or removed
    // here. The player's own mod of its id stays off while it stands in.
    if (mod.mandatory) {
        const std::string kinds = galaxy::mods::change_kinds(mod);
        return std::string("DEV TOOLKIT") + ". " + "ALWAYS ON IN DEV MODE" + (kinds.empty() ? "" : ". " + kinds);
    }
    if (mod.shadowed && !mod.used_instead.empty()) {
        // Another copy of its id is used (MODQA-037): which, and its version.
        const auto used = std::find_if(s_mods.begin(), s_mods.end(), [&](const galaxy::mods::ModInfo& m) { return m.id == mod.used_instead; });
        const std::string name = used != s_mods.end() ? mod_title(*used) : mod.used_instead;
        const std::string version = used != s_mods.end() && used->luma ? used->luma->version : std::string();
        std::string line = galaxy::modlog::row_words("Mods.CopyUsed", mod.id, {{"other", name}, {"version", version}});
        return line.empty() ? "NOT USED: " + name + " " + version + " IS USED" : line;
    }
    if (mod.shadowed) return "OFF WHILE DEV MODE RUNS";
    // A .luma's problem is why it is refused (another region, a newer Nebula...): it does nothing, whatever it holds.
    if (!mod.problem.empty() && (mod.package || mod.unreadable || mod.pack_textures != nullptr || mod.code_patches != 0u || (!mod.files && !mod.textures && !mod.movies && !mod.loose))) {
        return mods_ui_text(mod.problem, 120u);
    }
    std::string kinds = galaxy::mods::change_kinds(mod);
    if (!mod.languages.empty()) {
        std::string languages;
        for (const std::string& folder : mod.languages) {
            const std::string name = language_name(folder);
            if (languages.find(name) == std::string::npos) languages += languages.empty() ? name : ", " + name;
        }
        kinds += ". TEXT: " + languages;
    }
    for (const galaxy::mods::ModOverlap& overlap : mod.overlaps) {
        // The other mod's name apart from the words, so that the menu can name both ("OVERRIDDEN BY: X (2 FILES)").
        kinds += std::string(overlap.other_above ? ". OVERRIDDEN BY: " : ". OVERRIDES: ") + mods_ui_text(overlap.other, 24u) +
                 " (" + overlap_counts(overlap) + ")";
    }
    return kinds.empty() ? std::string("NOTHING THIS GAME USES") : kinds;
}

void close_mod_options(const RenderConfig& render);
void add_kept_rows_locked(std::vector<SettingsRow>& rows);
void add_exchange_rows_locked(std::vector<SettingsRow>& rows);
void close_import_page(const RenderConfig& render);

void open_mod_about();
void ask_mod_remove();

// Whether a mod's ABOUT has anything to show: its description, icon or pictures.
bool mod_has_about(const galaxy::mods::ModInfo& mod) {
    return !mod.pack_description.empty() || !mod.pack_about.empty() ||
           (mod.luma != nullptr && (!mod.luma->icon.empty() || !mod.luma->pictures.empty() || !mod.luma->banner.empty()));
}

// With s_mods_mutex held: the draft's mod in that folder, or null (a rescan or an import that ended took it). A row's
// change finds its mod by this, not by its place: an import ending while the page shows reorders the list.
galaxy::mods::ModInfo* mod_by_id_locked(const std::string& id) {
    const auto it = std::find_if(s_mods.begin(), s_mods.end(), [&](const galaxy::mods::ModInfo& m) { return m.id == id; });
    return it != s_mods.end() ? &*it : nullptr;
}

// The mod log on the MODS page: what was said about the mods this session, kept by the game
// module and read through galaxy::modlog. Its words come in the played language already (names 1, 2 and 4).

// A log row's value: where in the mod, and how many times it was said.
std::string log_place(const galaxy::modlog::PageEntry& entry) {
    std::string place = entry.file;
    if (!place.empty() && entry.line != 0u) place += ":" + std::to_string(entry.line);
    if (entry.count > 1u) {
        if (!place.empty()) place += ' ';
        place += "\xC3\x97";  // the multiplication sign
        place += std::to_string(entry.count);
    }
    return place;
}

// Who wrote an entry and its code's name, in the played language: "Loader (Validator.SignatureMismatch)".
std::string log_source(const galaxy::modlog::PageEntry& entry) {
    static constexpr const char* kSourceRows[] = {"ModLog.Source.Validator", "ModLog.Source.Loader", "ModLog.Source.Cook",
                                                  "ModLog.Source.Code",      "ModLog.Source.Content", "ModLog.Source.Guard"};
    std::string source = entry.source < sizeof(kSourceRows) / sizeof(kSourceRows[0])
                             ? galaxy::modlog::words(kSourceRows[entry.source], entry.mod, 0u)
                             : std::string();
    if (!entry.code_name.empty()) source += (source.empty() ? "" : " (") + entry.code_name + (source.empty() ? "" : ")");
    return source;
}

// The rows of one mod's entries, then its ModLog.TooMany line. The line under the page (the source in words, the
// code, the whole text) is made for the row `selected` only: it is the one shown.
void add_log_rows(std::vector<SettingsRow>& rows, const std::vector<galaxy::modlog::PageEntry>& entries,
                  const galaxy::modlog::PageMod& mod, unsigned selected) {
    // One row for the entries that say one thing of each platform's code (galaxy/ui/log_groups.h).
    for (const galaxy::ui::LogGroup& group : galaxy::ui::group_log_entries(entries, mod.id)) {
        const std::size_t e = group.members.front();
        const galaxy::modlog::PageEntry& entry = group.entry;
        // Its words as the row, cut where they do not fit, and OPEN for the whole entry a page at a time
        // (open_log_entry; A or Space on the row too): a finding runs longer than any row (MODQA-033).
        SettingsRow row = button_row(entry.text, {"OPEN"}, [e](RenderConfig&, unsigned) { open_log_entry(e); }, {});
        row.names = 1u;
        row.key = "log:" + std::to_string(e);
        if (rows.size() == selected) {
            // One line under the page: the file and line it names, then where it came from and its words.
            std::string help = log_place(entry);
            const std::string source = log_source(entry);
            if (!source.empty()) help += (help.empty() ? "" : "  ") + source;
            if (!help.empty()) help += ": ";
            help += entry.text;
            row.help = std::move(help);
            row.names |= 4u;
        }
        rows.push_back(std::move(row));
    }
    if (mod.past != 0u) {
        SettingsRow more{galaxy::modlog::words("ModLog.TooMany", mod.id, mod.past), {}, nullptr, {}};
        more.names = 1u;
        rows.push_back(std::move(more));
    }
}

// A safe start's notice, on the Mods lists and on the log's page: every mod is off for this start, and why.
const char* safe_start_notice(galaxy::mods::SafeStart safe) {
    return safe == galaxy::mods::SafeStart::kAsked
               ? "SAFE START: EVERY MOD IS OFF UNTIL THE NEXT START"
               : "NEBULA CLOSED UNEXPECTEDLY WITH MODS ON. EVERY MOD IS OFF UNTIL THE NEXT START";
}

// The log page (the LOG button): a safe start's notice, what removed mods keep (add_kept_rows_locked), then the entries
// grouped under each mod, in the MODS lists' order (the mods the lists do not have, a .luma that could not be read or
// Nebula's own lines, after them, in the log's order); Done goes back. In a harness
// run its rows are written as facts once each time it opens. With s_mods_mutex held.
std::vector<SettingsRow> log_page(const std::vector<galaxy::mods::ModInfo>& mods) {
    std::vector<SettingsRow> rows;
    // A safe start on top: every mod is off for this start, and why; the lists keep the player's choices.
    if (const galaxy::mods::SafeStart safe = galaxy::mods::safe_start(); safe != galaxy::mods::SafeStart::kNo) {
        rows.push_back(SettingsRow{safe_start_notice(safe), {}, nullptr, {}, true});
        modscreen_facts_locked("nebula", "log", rows.data(), rows.size());
    }
    add_kept_rows_locked(rows);
    add_exchange_rows_locked(rows);
    const std::vector<galaxy::modlog::PageEntry> entries = galaxy::modlog::entries();
    std::vector<galaxy::modlog::PageMod> said = galaxy::modlog::mods();
    const auto place_of = [&mods](const std::string& id) {
        const auto found = std::find_if(mods.begin(), mods.end(), [&id](const galaxy::mods::ModInfo& m) { return m.id == id; });
        return static_cast<std::size_t>(found - mods.begin());
    };
    std::stable_sort(said.begin(), said.end(), [&place_of](const galaxy::modlog::PageMod& a, const galaxy::modlog::PageMod& b) {
        return place_of(a.id) < place_of(b.id);
    });
    const unsigned selected = s_native_settings_row.load(std::memory_order_relaxed);
    for (const galaxy::modlog::PageMod& mod : said) {
        const std::size_t at = place_of(mod.id);
        SettingsRow heading{at < mods.size() ? mod_title(mods[at]) : mods_ui_text(mod.id, 40u), {}, nullptr, {}, true};
        heading.names = 1u;
        rows.push_back(std::move(heading));
        add_log_rows(rows, entries, mod, selected);
    }
    if (rows.empty()) {
        SettingsRow none{galaxy::modlog::words("ModLog.Empty", {}, 0u), {}, nullptr, {}};
        none.names = 1u;
        rows.push_back(std::move(none));
    }
    if (!s_mod_log_facts) {
        s_mod_log_facts = true;
        // Each row as shown, and an entry's place and count, which the page shows under it once it is selected.
        for (std::size_t r = 0; galaxy::modlog::facts_wanted() && r < rows.size(); ++r) {
            std::string json = "{\"row\":" + std::to_string(r) + ",\"label\":";
            galaxy::modlog::append_json_text(json, rows[r].label);
            json += ",\"value\":";
            galaxy::modlog::append_json_text(json, rows[r].value);
            if (rows[r].key.starts_with("log:")) {
                json += ",\"place\":";
                galaxy::modlog::append_json_text(json, log_place(entries[std::stoul(rows[r].key.substr(4u))]));
            }
            json += '}';
            galaxy::modlog::fact("modlog.page", json);
        }
    }
    return rows;
}

// The imports' result, one page whatever started them: under each source's mod (its name, as is) what
// happened, its file or folder as the value and the importer's line as the help; then each of the validator's
// findings in the played language (as is), the entry inside the mod as the value; Done goes back to the lists.
// With s_mods_mutex held.
std::vector<SettingsRow> import_page() {
    std::vector<ImportOutcome> outcomes;
    {
        const std::lock_guard<std::mutex> lock(s_mod_import_mutex);
        outcomes = s_import_outcomes;
    }
    std::vector<SettingsRow> rows;
    for (const ImportOutcome& o : outcomes) {
        SettingsRow heading{mods_ui_text(o.title, 40u), {}, nullptr, {}, true};
        heading.names = 1u;
        rows.push_back(std::move(heading));
        SettingsRow what{o.outcome, mods_ui_text(o.source, 40u), nullptr, mods_ui_text(o.message, 120u)};
        what.names = 2u;
        rows.push_back(std::move(what));
        if (!o.older.empty()) {
            // Asked, never done in silence (M-106): the installed newer version is replaced only when chosen.
            SettingsRow older = button_row({}, {"INSTALL THE OLDER VERSION"}, [file = o.older](RenderConfig&, unsigned) {
                (void)run_mod_imports({file}, {}, true);
            }, {});
            rows.push_back(std::move(older));
        }
        for (const std::string& old : o.takes_over) {
            SettingsRow takes{galaxy::modlog::row_words("Mods.TakesOver", o.id, {{"old", old}}), {}, nullptr, {}, true};
            takes.names = 1u;
            rows.push_back(std::move(takes));
        }
        // Each finding with OPEN: the whole of it a page at a time, as a log entry (MODQA-012: a long one is cut on its
        // row); the line under the page starts with its file.
        for (const galaxy::mods::ImportResult::Finding& f : o.findings) {
            const std::string whole = f.file.empty() ? f.text : f.file + "\n\n" + f.text;
            SettingsRow found = button_row(f.text, {"OPEN"}, [id = o.id, whole](RenderConfig&, unsigned) { open_text_page(id, whole); },
                                           f.file.empty() ? f.text : f.file + ": " + f.text);
            found.names = 1u | 4u;
            rows.push_back(std::move(found));
        }
    }
    return rows;
}

// The removed mods' kept data, read when first wanted and again after a FORGET. With s_mods_mutex held.
const std::vector<galaxy::luma_mods::KeptMod>& kept_mods_locked() {
    if (!s_mods_kept_read) {
        galaxy::luma_mods::kept(s_mods_kept);
        s_mods_kept_read = true;
    }
    return s_mods_kept;
}

// The LOG button's word: LOG, and how many lines its page holds when there are any (the log's entries, the removed
// mods that keep data, a safe start's notice). With s_mods_mutex held.
std::string mod_log_word_locked() {
    const std::size_t lines = galaxy::modlog::kept() + kept_mods_locked().size() +
                              (galaxy::mods::safe_start() != galaxy::mods::SafeStart::kNo ? 1u : 0u);
    return lines != 0u ? std::string("LOG") + " (" + std::to_string(lines) + ")" : std::string("LOG");
}

// Opens the log's page (the LOG button) on its first line that is not a heading (log_page): under a safe start's notice,
// the first removed mod or entry under its heading, else DONE (after Nothing to report when the page has nothing).
// With s_mods_mutex held.
void open_mod_log_locked() {
    s_mod_log_open = true;
    s_mod_log_facts = false;
    galaxy::luma_fs::exchange_use(s_exchange_use);
    s_mod_options.clear();
    s_mod_held.clear();
    const bool safe = galaxy::mods::safe_start() != galaxy::mods::SafeStart::kNo;
    const bool lines = !kept_mods_locked().empty() || galaxy::modlog::kept() != 0u;
    const unsigned row = (safe ? 1u : 0u) + (lines || !safe ? 1u : 0u);
    s_native_settings_row.store(row, std::memory_order_relaxed);
    s_native_settings_button_row.store(~0u, std::memory_order_relaxed);
}

// The consent question as rows (consent.md 2.2) for `group` (consent_group_locked): for one mod, its name and version;
// the code's warning (and that this version changes the code); each declared permission in the manifest's order
// (`native` first): its short name (new when asked again), whether the mod needs it to start, and as the help line
// what it does with the hosts and the mod's own words. For a modpack's members, the pack's name and one warning for
// them all, then each member's name and version with its own permissions. Then Allow, Choose (with an optional
// permission) and Not now, the focus on Not now: one answer for every mod shown. Choosing, each optional permission
// turns between allowed and not allowed, and Done records them. Every word is in the played language (row_words),
// shown as it is. With s_mods_mutex held.
std::vector<SettingsRow> consent_page(const std::vector<galaxy::mods::ModInfo*>& group) {
    std::vector<SettingsRow> rows;
    const galaxy::mods::ModInfo& lead = *group.front();
    const bool pack = group.size() > 1u;
    const auto line = [&rows](std::string text) {
        SettingsRow row{std::move(text), {}, nullptr, {}, true};
        row.names = 1u;
        rows.push_back(std::move(row));
    };
    const auto titled = [](const galaxy::mods::ModInfo& mod) {
        std::string title = mod_title(mod);
        if (mod.luma != nullptr && !mod.luma->version.empty()) title += "  " + mods_ui_text(mod.luma->version, 24u);
        return title;
    };
    if (pack) {
        line(mods_ui_text(lead.pack_name.empty() ? lead.pack_id : lead.pack_name, 64u));
        bool code = false;
        for (const galaxy::mods::ModInfo* const mod : group) code = code || galaxy::mods::consent_facts(*mod).code;
        if (code) line(galaxy::modlog::row_words("Consent.PackAsk", lead.id, {}));
    }
    bool optional = false;
    std::size_t first_choice = static_cast<std::size_t>(-1);  // the first row Choose turns, once choosing
    std::string shown_for;
    std::vector<std::pair<std::string, std::string>> shown;
    for (const galaxy::mods::ModInfo* const member : group) {
        const galaxy::mods::ModInfo& mod = *member;
        const galaxy::mods::ModConsent facts = galaxy::mods::consent_facts(mod);
        const std::string id = mod.id;
        const auto words = [&id](const char* row, std::vector<std::pair<std::string, std::string>> values = {}) {
            return galaxy::modlog::row_words(row, id, values);
        };
        line(titled(mod));
        if (facts.code) {
            if (facts.code_changed) line(words("Consent.CodeChanged"));
            if (!pack) line(words("SettingsModsCodeAsk"));
        }
        std::string fact_rows;
        for (const galaxy::mods::PermissionFacts& permission : facts.permissions) {
            // One this build cannot serve (mod_consent.h set_absent_permissions) is shown, not asked: no choice, never new.
            optional = optional || (!permission.required && !permission.absent);
            const bool fresh = !permission.absent &&
                               (permission.changed || (permission.answer == galaxy::mods::Answer::NotAsked &&
                                                       facts.code_answer == galaxy::mods::Answer::Granted));
            std::string label = words(permission.row.c_str());
            if (label.empty()) label = permission.name;
            // The aside as the language writes one (full-width brackets in Japanese and Chinese; F-C27-3).
            if (fresh) label = words("SettingsJoinAside", {{"0", label}, {"1", words("Consent.New")}});
            const std::string hosts = permission.hosts == "*" ? words("Permission.net.internet.Any")
                                      : permission.hosts.empty() ? words("Permission.net.internet.Asked")
                                                                 : permission.hosts;
            std::string help = words(permission.text_row.c_str(), {{"hosts", hosts}});
            if (!permission.roots.empty()) help += ' ' + words("Consent.Roots", {{"roots", permission.roots}});
            if (!permission.why.empty()) {
                help += ' ' + words("Consent.Why") + " \u201C" + mods_ui_text(permission.why, 200u) + "\u201D";
            }
            if (permission.absent) help += ' ' + words("Consent.AbsentText");
            const std::string key = consent_choice_key(id, permission.name);
            const auto chosen = s_consent_chosen.find(key);
            const bool allowed = chosen == s_consent_chosen.end() || chosen->second;
            std::string value;
            std::function<void(RenderConfig&, int)> change;
            if (permission.absent) {
                value = words("Consent.Absent");
            } else if (permission.required) {
                value = words("Consent.Required");
            } else if (s_consent_choosing) {
                value = words(allowed ? "Consent.Allowed" : "Consent.Denied");
                change = [key](RenderConfig&, int delta) {
                    if (delta == 0) return;
                    const std::lock_guard<std::mutex> change_lock(s_mods_mutex);
                    const auto at = s_consent_chosen.find(key);
                    s_consent_chosen[key] = at != s_consent_chosen.end() && !at->second;
                };
            } else {
                value = words("Consent.Optional");
            }
            if (change && first_choice == static_cast<std::size_t>(-1)) first_choice = rows.size();
            SettingsRow row{label, value, std::move(change), help};
            row.names = 1u | 2u | 4u;
            rows.push_back(std::move(row));
            // The harness's view of the row (consent.md 2.6).
            if (!fact_rows.empty()) fact_rows += ',';
            fact_rows += "{\"name\":";
            galaxy::modlog::append_json_text(fact_rows, permission.name);
            fact_rows += ",\"label\":";
            galaxy::modlog::append_json_text(fact_rows, label);
            fact_rows += ",\"text\":";
            galaxy::modlog::append_json_text(fact_rows, words(permission.text_row.c_str(), {{"hosts", hosts}}));
            fact_rows += ",\"why\":";
            galaxy::modlog::append_json_text(fact_rows, permission.why);
            fact_rows += ",\"roots\":";
            galaxy::modlog::append_json_text(fact_rows, permission.roots);
            // "absent" only when it is: a row the player is asked about reads as before (the tests match a row whole).
            fact_rows += std::string(",\"required\":") + (permission.required ? "true" : "false") +
                         ",\"new\":" + (fresh ? "true" : "false") + (permission.absent ? ",\"absent\":true" : "") + '}';
        }
        std::string json = std::string("{\"code\":") + (facts.code ? "true" : "false") +
                           ",\"code_changed\":" + (facts.code_changed ? "true" : "false") + ",\"rows\":[" + fact_rows + "]";
        if (pack) {
            json += ",\"pack\":";
            galaxy::modlog::append_json_text(json, mod.pack_id);
        }
        shown.emplace_back(id, std::move(json));
        shown_for += id;
        shown_for += '\n';
    }
    std::vector<std::string> buttons;
    std::vector<ConsentAnswer> answers;
    if (s_consent_choosing) {
        buttons = {"DONE", "NOT NOW"};
        answers = {ConsentAnswer::Chosen, ConsentAnswer::NotNow};
    } else if (optional) {
        buttons = {"ALLOW", "CHOOSE", "NOT NOW"};
        answers = {ConsentAnswer::Allow, ConsentAnswer::Chosen, ConsentAnswer::NotNow};
    } else {
        buttons = {"ALLOW", "NOT NOW"};
        answers = {ConsentAnswer::Allow, ConsentAnswer::NotNow};
    }
    const bool choose_button = !s_consent_choosing && optional;
    SettingsRow choice = button_row({}, buttons,
                                    [answers, choose_button](RenderConfig&, unsigned pressed) {
                                        if (pressed >= answers.size()) return;
                                        if (choose_button && pressed == 1u) {
                                            // Choose: the permissions turn one by one; Done records them.
                                            const std::lock_guard<std::mutex> lock(s_mods_mutex);
                                            s_consent_choosing = true;
                                            s_consent_choose_focus = true;
                                            return;
                                        }
                                        answer_consent(answers[pressed]);
                                    },
                                    {});
    choice.key = "consent-buttons";
    rows.push_back(std::move(choice));
    if (s_consent_focus) {
        s_consent_focus = false;
        s_native_settings_row.store(static_cast<unsigned>(rows.size() - 1u), std::memory_order_relaxed);
        select_settings_button(static_cast<unsigned>(buttons.size() - 1u));
    }
    // Choose pressed: the buttons became DONE and NOT NOW, and the one selected kept its place, NOT NOW, so a second
    // press of the same button turned the mod off. The focus goes to the first permission to turn instead.
    if (s_consent_choose_focus && s_consent_choosing) {
        s_consent_choose_focus = false;
        if (first_choice != static_cast<std::size_t>(-1)) {
            s_native_settings_row.store(static_cast<unsigned>(first_choice), std::memory_order_relaxed);
        }
    }
    if (s_consent_facts_for != shown_for) {
        s_consent_facts_for = shown_for;
        for (auto& [id, json] : shown) {
            json += ",\"focus\":";
            galaxy::modlog::append_json_text(json, buttons.back());
            json += '}';
            galaxy::modlog::fact("consent.shown." + id, json);
        }
    }
    return rows;
}

// The question after a crash that named `mod` (when-a-mod-fails.md, "The next start after a crash"): its name, what happened, what the
// next start does, then Keep it off (the focus), Turn it on again and Remove. With s_mods_mutex held.
std::vector<SettingsRow> crash_page(const galaxy::mods::ModInfo& mod) {
    std::vector<SettingsRow> rows;
    const bool twice = galaxy::mods::crashed_mod().twice;
    const std::string title = mod_title(mod);
    const auto line = [&rows](std::string text) {
        SettingsRow row{std::move(text), {}, nullptr, {}, true};
        row.names = 1u;
        rows.push_back(std::move(row));
    };
    line(title);
    line(galaxy::modlog::row_words(twice ? "Mods.CrashedTwice" : "Mods.Crashed", mod.id, {{"mod", title}}));
    line(galaxy::modlog::row_words(twice ? "Mods.CrashedAskTwice" : "Mods.CrashedAskOnce", mod.id, {}));
    const std::vector<std::string> buttons = {"KEEP IT OFF", "TURN IT ON AGAIN", "REMOVE"};
    SettingsRow choice = button_row({}, buttons,
                                    [](RenderConfig&, unsigned pressed) {
                                        constexpr CrashAnswer kAnswers[] = {CrashAnswer::KeepOff, CrashAnswer::TurnOn,
                                                                            CrashAnswer::Remove};
                                        if (pressed < std::size(kAnswers)) answer_crash(kAnswers[pressed]);
                                    },
                                    {});
    choice.key = "crash-buttons";
    rows.push_back(std::move(choice));
    if (s_crash_focus) {
        s_crash_focus = false;
        s_native_settings_row.store(static_cast<unsigned>(rows.size() - 1u), std::memory_order_relaxed);
        select_settings_button(0u);
    }
    if (!s_crash_facts) {
        s_crash_facts = true;
        std::string json = std::string("{\"twice\":") + (twice ? "true" : "false") + ",\"enabled\":" +
                           (mod.enabled ? "true" : "false") + ",\"text\":";
        galaxy::modlog::append_json_text(json, rows[1].label);
        json += ",\"focus\":";
        galaxy::modlog::append_json_text(json, buttons.front());
        json += '}';
        s_modscreen_pending.emplace_back("crash.shown." + mod.id, std::move(json));
    }
    return rows;
}

// The common-place question about `mod` (when-a-mod-fails.md): its name, what happened (Guard.CommonPlace) a sentence
// a line, then Turn it off (the focus) and Turn them on again. With s_mods_mutex held.
std::vector<SettingsRow> common_page(const galaxy::mods::ModInfo& mod, const galaxy::modlog::FaultsUnder& under) {
    std::vector<SettingsRow> rows;
    const std::string title = mod_title(mod);
    const auto line = [&rows](std::string text) {
        SettingsRow row{std::move(text), {}, nullptr, {}, true};
        row.names = 1u;
        rows.push_back(std::move(row));
    };
    line(title);
    const std::string told =
        galaxy::modlog::row_words("Guard.CommonPlace", mod.id, {{"mod", title}, {"first", under.first}, {"second", under.second}});
    for (std::string& sentence : ui::sentences_of(told)) line(std::move(sentence));
    const std::vector<std::string> buttons = {"TURN IT OFF", "TURN THEM ON AGAIN"};
    SettingsRow choice = button_row({}, buttons,
                                    [](RenderConfig&, unsigned pressed) {
                                        if (pressed < 2u) answer_common(pressed == 0u ? CommonAnswer::TurnOff : CommonAnswer::TurnOn);
                                    },
                                    {});
    choice.key = "common-buttons";
    rows.push_back(std::move(choice));
    if (s_common_focus) {
        s_common_focus = false;
        s_native_settings_row.store(static_cast<unsigned>(rows.size() - 1u), std::memory_order_relaxed);
        select_settings_button(0u);
        std::string json = "{\"first\":";
        galaxy::modlog::append_json_text(json, under.first);
        json += ",\"second\":";
        galaxy::modlog::append_json_text(json, under.second);
        json += ",\"text\":";
        galaxy::modlog::append_json_text(json, told);
        json += ",\"focus\":";
        galaxy::modlog::append_json_text(json, buttons.front());
        json += '}';
        s_modscreen_pending.emplace_back("common.shown." + mod.id, std::move(json));
    }
    return rows;
}

// A world clock's rate as the page writes it, in thousandths: "2X", "0.5X", "1.25X" (S.#X words it in each language).
std::string clock_rate_text(std::uint32_t rate) {
    std::string text = std::to_string(rate / 1000u);
    const std::uint32_t part = rate % 1000u;
    if (part != 0u) {
        std::string digits{static_cast<char>('0' + part / 100u), static_cast<char>('0' + part / 10u % 10u),
                           static_cast<char>('0' + part % 10u)};
        while (digits.back() == '0') digits.pop_back();
        text += '.' + digits;
    }
    return text + "X";
}

// A mod's page instead of the lists: what it is (version, makers, license, website, folder), whether it is on (left and
// right turn it on or off), what it changes, then its options (Riivolution choices, a .luma's options, the text it
// shows, a pack's texture categories), all part of the draft; ABOUT shows its description and pictures, REMOVE removes
// it, its log entries follow, Done, Escape or B goes back to the lists. With s_mods_mutex held.
// Whether a mod has anything on a Settings page: an option (a key's shows there, bound in CONTROLS), a text to choose
// or texture kinds.
bool mod_text_row_applies(const galaxy::mods::ModInfo& mod);
bool mod_has_settings(const galaxy::mods::ModInfo& mod) {
    const bool options = mod.luma != nullptr ? !mod.luma->options.empty() : !mod.options.empty();
    return options || mod.textures || mod_text_row_applies(mod);
}

bool mod_settings_differ_locked(const std::string& id);

// A button option pressed: an action of the mod's, which reads its options as they are applied. With changes on the page
// not applied yet, it says so and does nothing.
void press_mod_button(const std::string& id, const std::string& key) {
    const std::lock_guard<std::mutex> lock(s_mods_mutex);
    if (mod_settings_differ_locked(id)) {
        show_controls_message("APPLY YOUR CHANGES FIRST");
        return;
    }
    galaxy::luma_mods::option_pressed(id, key);
}

// The Mii row's button: the picker's page, and a row of it pressed. With s_mods_mutex not held.
void open_mod_mii(const std::string& id, const std::string& key) {
    const std::lock_guard<std::mutex> lock(s_mods_mutex);
    s_mod_mii.emplace(id, key);
    // A grid of cards opens on the card the option has.
    unsigned row = 0u;
    if (const galaxy::mods::ModInfo* const mod = mod_by_id_locked(id)) {
        for (const galaxy::mods::ModOption& option : mod->options) {
            if (option.key == key && option.kind != "mii" && option.selected != 0u) row = option.selected - 1u;
        }
    }
    s_native_settings_row.store(row, std::memory_order_relaxed);
    s_native_settings_button_row.store(~0u, std::memory_order_relaxed);
}

// A picker's row taken (a Mii, a card): the option set, and back to the settings page on its row.
void close_mod_options(const RenderConfig& render);
void choose_mod_value(const RenderConfig& render, const std::string& id, const std::string& key, const std::string& value) {
    {
        const std::lock_guard<std::mutex> lock(s_mods_mutex);
        if (galaxy::mods::ModInfo* const mod = mod_by_id_locked(id)) (void)galaxy::mods::set_mod_option(*mod, key, value);
    }
    close_mod_options(render);
}

// The colour row's button: the picker, on the value the option has. With s_mods_mutex not held.
void open_mod_color(const std::string& id, const std::string& key, const std::string& name, bool alpha) {
    const std::lock_guard<std::mutex> lock(s_mods_mutex);
    const galaxy::mods::ModInfo* const mod = mod_by_id_locked(id);
    if (mod == nullptr) return;
    for (const galaxy::mods::ModOption& option : mod->options) {
        if (option.key != key) continue;
        ModColor color{id, key, name, option.text, {}};
        color.pick.alpha = alpha;
        (void)nebula_color::read_text(color.pick, option.text.c_str());
        s_mod_color = std::move(color);
    }
}

// The picked colour written into the option's draft; the mod has it with Apply.
void take_mod_color_locked() {
    char text[10];
    nebula_color::write_text(s_mod_color->pick, text);
    if (galaxy::mods::ModInfo* const mod = mod_by_id_locked(s_mod_color->mod)) {
        (void)galaxy::mods::set_mod_option(*mod, s_mod_color->key, text);
    }
}

// The picker closed: `keep` the colour it shows, else the one it opened on.
void close_mod_color_locked(bool keep) {
    if (galaxy::mods::ModInfo* const mod = mod_by_id_locked(s_mod_color->mod); mod != nullptr && !keep) {
        (void)galaxy::mods::set_mod_option(*mod, s_mod_color->key, s_mod_color->old);
    }
    s_mod_color.reset();
}

// A mii option's row: the name of the Mii it holds; "NONE" for none, "NOT FOUND" for one no longer in the library
// (the words are translated; `named` for a name, shown as it is).
void open_mod_mii(const std::string& id, const std::string& key);
void add_mii_rows(std::vector<SettingsRow>& rows, const galaxy::mods::ModInfo& mod, const std::string& key);

template <class Id>
std::string mii_hex(const Id& id) {
    std::string hex;
    for (std::size_t i = 0; i < 8u; ++i) {
        hex += "0123456789abcdef"[id[i] >> 4];
        hex += "0123456789abcdef"[id[i] & 15];
    }
    return hex;
}

std::string mii_option_word(const std::string& id, bool& named) {
    named = false;
    if (id.empty()) return "NONE";
    const unsigned count = galaxy::host::mii_library_count();
    for (unsigned place = 0u; place < count; ++place) {
        const std::optional<galaxy::host::MiiFields> mii = galaxy::host::mii_library_mii(place);
        if (!mii) continue;
        if (id != mii_hex(mii->create_id)) continue;
        std::string name;
        for (const std::uint16_t unit : mii->name) {
            if (unit == 0u) break;
            if (unit < 0x80u) {
                name += static_cast<char>(unit);
            } else if (unit < 0x800u) {
                name += static_cast<char>(0xC0u | unit >> 6);
                name += static_cast<char>(0x80u | (unit & 63u));
            } else if (unit < 0xD800u || unit > 0xDFFFu) {
                name += static_cast<char>(0xE0u | unit >> 12);
                name += static_cast<char>(0x80u | (unit >> 6 & 63u));
                name += static_cast<char>(0x80u | (unit & 63u));
            }
        }
        named = true;
        return mods_ui_text(name, 24u);
    }
    return "NOT FOUND";
}

// The picker's rows: None, then every Mii of the library with its face; the chosen one says IN USE. A chosen Mii the
// library no longer has keeps a row of its own: the choice stands until the player takes another.
void add_mii_rows(std::vector<SettingsRow>& rows, const galaxy::mods::ModInfo& mod, const std::string& key) {
    std::string chosen;
    for (const galaxy::mods::ModOption& option : mod.options) {
        if (option.key == key) chosen = option.text;
    }
    bool found = chosen.empty();
    const auto add = [&](std::string label, const std::string& mii, bool name) {
        const bool in_use = mii == chosen;
        SettingsRow row = button_row(std::move(label), {std::string(in_use ? "-" : "") + (in_use ? "IN USE" : "CHOOSE")},
                                     [id = mod.id, key, mii](RenderConfig& render, unsigned) { choose_mod_value(render, id, key, mii); }, {});
        row.key = "mii:" + mii;
        row.names = name ? 1u : 0u;
        row.mii = mii;
        rows.push_back(std::move(row));
    };
    add("NONE", {}, false);
    const unsigned count = galaxy::host::mii_library_count();
    for (unsigned place = 0u; place < count; ++place) {
        const std::optional<galaxy::host::MiiFields> mii = galaxy::host::mii_library_mii(place);
        if (!mii) continue;
        const std::string hex = mii_hex(mii->create_id);
        found = found || hex == chosen;
        bool named = false;
        add(mii_option_word(hex, named), hex, true);
    }
    if (!found) add("NOT FOUND", chosen, false);
    if (rows.size() == 1u) rows.push_back(SettingsRow{"NO MIIS IMPORTED", {}, nullptr, {}});
}


// A number option as a slider: its steps from min, at most as many as a row holds.
void set_slider_place(SettingsRow& row, const galaxy::luma::Option& entry, const std::string& value) {
    const double steps = std::floor((entry.max - entry.min) / entry.step + 1e-6);
    if (!(steps >= 1.0 && steps <= 65535.0)) return;
    row.slider_steps = static_cast<std::uint16_t>(steps);
    const double at = std::round((std::strtod(value.c_str(), nullptr) - entry.min) / entry.step);
    row.slider_at = static_cast<std::uint16_t>(std::clamp(at, 0.0, steps));
}

// An option's and a section's name go whole to the page, which fits each to its row's room.
constexpr unsigned kOptionNameRoom = 96u;

// A choice's pictures, each read once on a thread of its own and kept at most kCardSide texels a side. With
// s_mods_mutex held.
constexpr unsigned kCardSide = 256u;
struct CardPicture {
    std::future<std::shared_ptr<const NativeSettingsPicture>> reading;
    std::shared_ptr<const NativeSettingsPicture> picture;
};
std::map<std::filesystem::path, CardPicture> s_cards;

std::shared_ptr<const NativeSettingsPicture> card_picture(const std::filesystem::path& file) {
    const auto [at, added] = s_cards.try_emplace(file);
    CardPicture& card = at->second;
    if (added) {
        card.reading = std::async(std::launch::async, [file]() -> std::shared_ptr<const NativeSettingsPicture> {
            const std::shared_ptr<const NativeSettingsPicture> whole = read_menu_picture(file);
            if (whole == nullptr || std::max(whole->width, whole->height) <= kCardSide) return whole;
            const unsigned factor = (std::max(whole->width, whole->height) + kCardSide - 1u) / kCardSide;
            auto shrunk = std::make_shared<NativeSettingsPicture>();
            shrunk->width = std::max(1u, whole->width / factor);
            shrunk->height = std::max(1u, whole->height / factor);
            shrunk->rgba = shrink_picture(whole->rgba, whole->width, whole->height, factor, shrunk->width, shrunk->height);
            return shrunk;
        });
    }
    if (card.reading.valid() && card.reading.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
        card.picture = card.reading.get();
    }
    return card.picture;
}

// A choice's cards: each value with its picture; the one the option has says IN USE. With preview mii_body the chosen
// Mii's face goes over each picture, and without a Mii the cards are shut.
void add_card_rows(std::vector<SettingsRow>& rows, const galaxy::mods::ModInfo& mod, const galaxy::luma::Option& entry,
                   const galaxy::mods::ModOption& option) {
    std::string face;
    for (const galaxy::mods::ModOption& other : mod.options) {
        if (other.key == entry.preview_mii) face = other.text;
    }
    const bool shut = !entry.preview_mii.empty() && face.empty();
    for (std::size_t c = 0; c < option.choice_ids.size() && c < option.choices.size(); ++c) {
        const std::string& value = option.choice_ids[c];
        const bool in_use = option.selected == c + 1u;
        SettingsRow row = button_row(mods_ui_text(option.choices[c], kOptionNameRoom),
                                     {std::string(shut || in_use ? "-" : "") + (in_use ? "IN USE" : "CHOOSE")},
                                     [id = mod.id, key = option.key, value](RenderConfig& render, unsigned) {
                                         choose_mod_value(render, id, key, value);
                                     },
                                     shut ? std::string("CHOOSE A MII FIRST") : std::string());
        row.key = "card:" + value;
        row.names = 1u;
        row.card = true;
        row.chosen = in_use && !shut;
        row.off = shut;
        if (shut) row.press = nullptr;
        for (const auto& [of, file] : entry.value_images) {
            if (of == value) row.thumb = card_picture(mod.path / galaxy::text_path(file));
        }
        row.mii = face;
        rows.push_back(std::move(row));
    }
}

// The rows of the picker open over a mod's settings page: the Miis, or a choice's cards.
void add_picker_rows(std::vector<SettingsRow>& rows, const galaxy::mods::ModInfo& mod, const std::string& key) {
    for (const galaxy::mods::ModOption& option : mod.options) {
        if (option.key != key) continue;
        if (option.kind == "mii") {
            add_mii_rows(rows, mod, key);
            return;
        }
        if (mod.luma == nullptr) return;
        for (const galaxy::luma::Option& entry : mod.luma->options) {
            if (entry.id == key) add_card_rows(rows, mod, entry, option);
        }
        return;
    }
}

// The picker's place in the page's crumbs: "MII", else the name of the option whose cards are open.
std::string picker_title_locked() {
    if (const galaxy::mods::ModInfo* const mod = mod_by_id_locked(s_mod_mii->first)) {
        for (const galaxy::mods::ModOption& option : mod->options) {
            if (option.key == s_mod_mii->second && option.kind != "mii") return mods_ui_text(option.name, kOptionNameRoom);
        }
    }
    return "MII";
}

// One option's row (add_option_rows). With s_mods_mutex held.
void add_option_row(std::vector<SettingsRow>& rows, const galaxy::mods::ModInfo& mod, std::size_t o,
                    const galaxy::luma::Option* entry) {
    const std::string id = mod.id;
    const galaxy::mods::ModOption& option = mod.options[o];
    if (option.kind == "text") {
        std::string_view name = option.name;
        while (!name.empty() && (name.back() == ':' || name.back() == ' ')) name.remove_suffix(1);
        std::string value = option.text.empty() && entry != nullptr ? entry->fallback : option.text;
        std::string help = mods_ui_text(option.section, kOptionNameRoom);
        {
            const std::lock_guard<std::mutex> text_lock(s_text_mutex);
            if (s_text_edit && s_text_edit->mod == id && s_text_edit->key == option.key) {
                // The end of what is typed, and the place the next character goes.
                value = s_text_edit->text;
                while (code_points(value) > 21u) {
                    std::size_t cut = 1u;
                    while (cut < value.size() && (static_cast<unsigned char>(value[cut]) & 0xC0u) == 0x80u) ++cut;
                    value.erase(0, cut);
                }
                value += '_';
                help = galaxy::modlog::row_words(s_text_edit->pad ? "Mods.OptionTypingPad" : "Mods.OptionTyping", id, {});
            } else {
                value = mods_ui_text(value, 22u);
            }
        }
        const std::uint32_t max_length = entry != nullptr ? entry->max_length : 0u;
        SettingsRow text{mods_ui_text(name, kOptionNameRoom), std::move(value),
                         [id, key = option.key, max_length](RenderConfig&, int delta) {
                             if (delta == 0) return;
                             std::string now;
                             {
                                 const std::lock_guard<std::mutex> change_lock(s_mods_mutex);
                                 galaxy::mods::ModInfo* const found = mod_by_id_locked(id);
                                 if (found == nullptr) return;
                                 for (const galaxy::mods::ModOption& o : found->options) {
                                     if (o.key == key) now = o.text;
                                 }
                             }
                             begin_text_edit(id, key, std::move(now), max_length,
                                             s_last_key_from_pad.load(std::memory_order_relaxed));
                         },
                         std::move(help)};
        text.names = 1u | 2u | 4u;
        text.key = "option:" + option.key;
        rows.push_back(std::move(text));
        return;
    }
    if (option.kind == "button") {
        SettingsRow button = button_row(mods_ui_text(option.name, kOptionNameRoom), {"RUN"},
                                        [id, key = option.key](RenderConfig&, unsigned) { press_mod_button(id, key); },
                                        mods_ui_text(option.section, kOptionNameRoom));
        button.key = "option:" + option.key;
        button.names = 1u | 4u;
        rows.push_back(std::move(button));
        return;
    }
    if (option.kind == "color") {
        const bool alpha = entry != nullptr && entry->alpha;
        SettingsRow color = button_row(mods_ui_text(option.name, kOptionNameRoom), {option.text},
                                       [id, key = option.key, name = option.name, alpha](RenderConfig&, unsigned) {
                                           open_mod_color(id, key, name, alpha);
                                       },
                                       mods_ui_text(option.section, kOptionNameRoom));
        color.key = "option:" + option.key;
        color.names = 1u | 4u;
        color.swatch = true;
        rows.push_back(std::move(color));
        return;
    }
    if (option.kind == "mii") {
        bool named = false;
        std::string word = mii_option_word(option.text, named);
        SettingsRow picked = button_row(mods_ui_text(option.name, kOptionNameRoom), {std::move(word)},
                                        [id, key = option.key](RenderConfig&, unsigned) { open_mod_mii(id, key); },
                                        mods_ui_text(option.section, kOptionNameRoom));
        picked.key = "option:" + option.key;
        picked.names = 1u | 4u;
        picked.mii = option.text;
        rows.push_back(std::move(picked));
        return;
    }
    if (option.kind == "number") {
        std::string_view name = option.name;
        while (!name.empty() && (name.back() == ':' || name.back() == ' ')) name.remove_suffix(1);
        std::string value = option.text;
        std::string help = galaxy::modlog::row_words("Mods.OptionNumber", id, {});
        if (!option.section.empty()) help = mods_ui_text(option.section, kOptionNameRoom) + "  " + help;
        {
            const std::lock_guard<std::mutex> text_lock(s_text_mutex);
            if (s_text_edit && s_text_edit->number && s_text_edit->mod == id && s_text_edit->key == option.key) {
                value = s_text_edit->text + '_';
                help = galaxy::modlog::row_words(s_text_edit->pad ? "Mods.OptionTypingNumberPad" : "Mods.OptionTyping", id, {});
            }
        }
        if (entry != nullptr && value == option.text) value += entry->unit;
        SettingsRow number{mods_ui_text(name, kOptionNameRoom), mods_ui_text(value, 26u),
                           [id, key = option.key](RenderConfig&, int delta) {
                               if (delta == 0) return;
                               const std::lock_guard<std::mutex> change_lock(s_mods_mutex);
                               galaxy::mods::ModInfo* const found = mod_by_id_locked(id);
                               if (found == nullptr || found->luma == nullptr) return;
                               for (const galaxy::luma::Option& entry : found->luma->options) {
                                   if (entry.id != key) continue;
                                   for (galaxy::mods::ModOption& o : found->options) {
                                       if (o.key == key && o.kind == "number") {
                                           o.text = galaxy::luma::number_stepped(entry, o.text, number_hold_steps(id + '/' + key, delta));
                                       }
                                   }
                               }
                           },
                           std::move(help)};
        number.key = "number:" + option.key;
        number.names = 1u | 2u | 4u;
        if (entry != nullptr && entry->slider) {
            set_slider_place(number, *entry, option.text);
            number.slide = [id, key = option.key](RenderConfig&, unsigned step) {
                const std::lock_guard<std::mutex> change_lock(s_mods_mutex);
                galaxy::mods::ModInfo* const found = mod_by_id_locked(id);
                if (found == nullptr || found->luma == nullptr) return;
                for (const galaxy::luma::Option& e : found->luma->options) {
                    if (e.id == key) (void)galaxy::mods::set_mod_option(*found, key, galaxy::luma::number_stepped(e, galaxy::luma::number_text(e.min), step));
                }
            };
        }
        rows.push_back(std::move(number));
        return;
    }
    // A toggle reads ON or OFF in the played language (its one choice, "on", has no name of its own).
    const bool toggle = option.kind == "toggle";
    const std::string value = option.selected == 0u || option.selected > option.choices.size()
                                  ? std::string("OFF")
                              : toggle ? std::string("ON")
                                       : mods_ui_text(option.choices[option.selected - 1u], 22u);
    const bool other_region = option.selected != 0u && option.selected <= option.other_region.size() &&
                              option.other_region[option.selected - 1u];
    // A choice with pictures: its button opens the cards.
    if (!toggle && entry != nullptr && !entry->value_images.empty()) {
        SettingsRow cards = button_row(mods_ui_text(option.name, kOptionNameRoom), {value},
                                       [id, key = option.key](RenderConfig&, unsigned) { open_mod_mii(id, key); },
                                       mods_ui_text(option.section, kOptionNameRoom));
        cards.key = "option:" + option.key;
        cards.names = 1u | 4u;
        rows.push_back(std::move(cards));
        return;
    }
    // A mod's option name as its menu shows it, without the colon some end in.
    std::string_view name = option.name;
    while (!name.empty() && (name.back() == ':' || name.back() == ' ')) name.remove_suffix(1);
    SettingsRow choice{mods_ui_text(name, kOptionNameRoom), value,
                       [id, o](RenderConfig&, int delta) {
                           const std::lock_guard<std::mutex> change_lock(s_mods_mutex);
                           galaxy::mods::ModInfo* const found = mod_by_id_locked(id);
                           if (found == nullptr || o >= found->options.size()) return;
                           galaxy::mods::ModOption& changed = found->options[o];
                           if (changed.must_choose) {
                               changed.selected = settings_step(std::max(changed.selected, 1u) - 1u, static_cast<unsigned>(changed.choices.size()), delta) + 1u;
                           } else {
                               changed.selected = settings_step(
                                   std::min<unsigned>(changed.selected, static_cast<unsigned>(changed.choices.size())),
                                   static_cast<unsigned>(changed.choices.size() + 1u), delta);
                           }
                       },
                       other_region ? std::string("MADE FOR ANOTHER REGION'S DISC: IT MAY NOT WORK WITH THIS ONE")
                       : option.gone != 0u && option.selected == option.gone ? std::string("THIS CHOICE IS NO LONGER OFFERED")
                                    : mods_ui_text(option.section, kOptionNameRoom)};
    choice.names = option.selected != 0u && !toggle ? 3u : 1u;
    choice.key = "option:" + option.key;
    rows.push_back(std::move(choice));
}

// A mod's options as rows: its sections as headings, each option its rules show, dimmed with its reason when they do
// not enable it, and RESET TO DEFAULTS after them. With s_mods_mutex held.
void add_option_rows(std::vector<SettingsRow>& rows, const galaxy::mods::ModInfo& mod) {
    const std::string id = mod.id;
    // Key options are the mod's input actions, bound in CONTROLS (services/input.md 2), not here.
    if (!std::any_of(mod.options.begin(), mod.options.end(), [](const galaxy::mods::ModOption& o) { return o.kind != "key"; })) return;
    const auto value_of = [&mod](std::string_view key) { return galaxy::mods::mod_option_value(mod, key); };
    std::string group;
    bool headed = false;
    for (std::size_t o = 0; o < mod.options.size(); ++o) {
        const galaxy::mods::ModOption& option = mod.options[o];
        if (option.kind == "key") continue;
        const galaxy::luma::Option* entry = nullptr;
        if (mod.luma != nullptr) {
            for (const galaxy::luma::Option& e : mod.luma->options) {
                if (e.id == option.key) entry = &e;
            }
        }
        if (entry != nullptr && entry->visible_when && !galaxy::luma::rule_holds(*entry->visible_when, value_of)) continue;
        const bool off = entry != nullptr && entry->enabled_when && !galaxy::luma::rule_holds(*entry->enabled_when, value_of);
        if (!headed || option.group != group) {
            group = option.group;
            headed = true;
            SettingsRow heading{group.empty() ? std::string("OPTIONS") : mods_ui_text(group, kOptionNameRoom), {}, nullptr, {}, true};
            heading.names = group.empty() ? 0u : 1u;
            rows.push_back(std::move(heading));
        }
        const std::size_t before = rows.size();
        add_option_row(rows, mod, o, entry);
        if (rows.size() == before) continue;
        SettingsRow& row = rows.back();
        // Its help line: why it is disabled, else the option's own help, else what its kind says (above).
        if (off && !option.reason.empty()) {
            row.help = mods_ui_text(option.reason, 160u);
            row.names |= 4u;
        } else if (!option.help.empty()) {
            row.help = mods_ui_text(option.help, 200u);
            row.names |= 4u;
        }
        if (off) {
            row.off = true;
            row.change = nullptr;
            row.press = nullptr;
            row.slide = nullptr;
            if (!row.buttons.empty()) row.value.clear();  // its buttons' words, as button_row keeps them
            for (std::string& button : row.buttons) {
                if (button.empty() || button.front() != '-') button.insert(0u, 1u, '-');
                row.value += (row.value.empty() ? "" : "|") + button;
            }
        }
    }
    SettingsRow reset = button_row({}, {"RESET TO DEFAULTS"},
                                   [id](RenderConfig&, unsigned) {
                                       const std::lock_guard<std::mutex> lock(s_mods_mutex);
                                       s_mod_reset_ask = id;
                                   },
                                   {});
    reset.key = "mod-reset";
    rows.push_back(std::move(reset));
}

// The mod's input actions (the manifest's key options, services/input.md 2): the record CONTROLS binds, on the scheme
// shown there, read here (its own inputs, else the game control it follows); changed in CONTROLS only.
void add_key_rows(std::vector<SettingsRow>& rows, const std::string& id) {
    bool actions_heading = false;
    for (const galaxy::input::mod_actions::Listed& action : mod_action_list()) {
        if (action.mod_id != id) continue;
        if (!actions_heading) {
            SettingsRow heading{"KEYS", {}, nullptr, {}, true};
            rows.push_back(std::move(heading));
            actions_heading = true;
        }
        std::string_view name = action.name.empty() ? std::string_view(action.id) : std::string_view(action.name);
        while (!name.empty() && (name.back() == ':' || name.back() == ' ')) name.remove_suffix(1);
        const galaxy::input::TargetBindings bindings = mod_action_draft(s_controls_scheme, action);
        SettingsRow shown{mods_ui_text(name, 24u),
                          no_bindings(bindings) ? mod_action_follows(action) : menu_bindings(s_controls_scheme, bindings),
                          nullptr,
                          galaxy::modlog::row_words("Mods.ActionWhere", id, {})};
        shown.names = 1u | 2u | 4u;
        rows.push_back(std::move(shown));
    }
}

// Whether a mod's text can be turned between its own and the game's: it has text, and none in the language played.
bool mod_text_row_applies(const galaxy::mods::ModInfo& mod) {
    const std::string playing = next_start_language_folder();
    return !mod.languages.empty() && !playing.empty() &&
           std::find(mod.languages.begin(), mod.languages.end(), playing) == mod.languages.end();
}

// Text in the language played: the mod's own (in a language it has) or the game's.
void add_text_row(std::vector<SettingsRow>& rows, const galaxy::mods::ModInfo& mod) {
    if (!mod_text_row_applies(mod)) return;
    const std::string id = mod.id;
    const std::string playing = next_start_language_folder();
    std::string theirs = language_name(mod.languages.front());
    for (const std::string& folder : mod.languages) {
        if (language_name(folder) == "ENGLISH") theirs = "ENGLISH";
    }
    // Whole sentences of the played language (M-108), the language named as it names itself (its S. row).
    const auto said = [&id](const char* row, const std::string& language) {
        return galaxy::modlog::row_words(row, id, {{"language", galaxy::modlog::row_words(("S." + language).c_str(), {}, {})}});
    };
    SettingsRow text{"TEXT", mod.own_text ? said("Mods.TextOwn", theirs) : said("Mods.TextGame", language_name(playing)),
                     [id](RenderConfig&, int delta) {
                         const std::lock_guard<std::mutex> change_lock(s_mods_mutex);
                         galaxy::mods::ModInfo* const found = mod_by_id_locked(id);
                         if (found == nullptr || delta == 0) return;
                         found->own_text = !found->own_text;
                     },
                     said("Mods.TextHelp", language_name(playing))};
    text.names = 2u | 4u;  // value and help are the played language's already
    text.key = "mod-text";
    rows.push_back(std::move(text));
}

// A pack's textures by what they are: each kind on or off, applied with the rest of the page.
void add_category_rows(std::vector<SettingsRow>& rows, const galaxy::mods::ModInfo& mod) {
    if (!mod.textures) return;
    const std::string id = mod.id;
    SettingsRow heading{"TEXTURE CATEGORIES", {}, nullptr, {}, true};
    rows.push_back(std::move(heading));
    if (!mod.categories_final) {
        rows.push_back({"SORTING TEXTURES", {}, nullptr, "THE GAME'S TEXTURES ARE BEING SORTED. THIS HAPPENS ONCE"});
    }
    for (std::size_t c = 0; c < galaxy::textures::kCategoryCount; ++c) {
        const unsigned count = mod.category_textures[c];
        if (count == 0u) continue;
        const auto category = static_cast<galaxy::textures::Category>(c);
        const bool off = (mod.categories_off & galaxy::textures::category_bit(category)) != 0u;
        rows.push_back({galaxy::textures::category_name(category),
                        std::string(off ? "OFF" : "ON") + " (" + std::to_string(count) + ")",
                        [id, category](RenderConfig&, int delta) {
                            const std::lock_guard<std::mutex> change_lock(s_mods_mutex);
                            galaxy::mods::ModInfo* const found = mod_by_id_locked(id);
                            if (found == nullptr || delta == 0) return;
                            found->categories_off ^= galaxy::textures::category_bit(category);
                        },
                        mods_ui_text(mod.pack_title.empty() ? mod.id : mod.pack_title, 40u)});
        rows.back().key = "category:" + std::to_string(c);
    }
    rows.push_back(button_row({}, {"ALL ON", "ALL OFF"},
                              [id](RenderConfig&, unsigned button) {
                                  const std::lock_guard<std::mutex> change_lock(s_mods_mutex);
                                  if (galaxy::mods::ModInfo* const found = mod_by_id_locked(id)) {
                                      std::uint32_t off = 0u;
                                      for (std::size_t c = 0; button != 0u && c < galaxy::textures::kCategoryCount; ++c) {
                                          if (found->category_textures[c] == 0u) continue;
                                          off |= galaxy::textures::category_bit(static_cast<galaxy::textures::Category>(c));
                                      }
                                      found->categories_off = off;
                                  }
                              },
                              {}));
}

// A mod's Settings page: its options, the text it shows, its keys and its texture kinds. Nothing of this is on Details.
void add_mod_settings_rows(std::vector<SettingsRow>& rows, const galaxy::mods::ModInfo& mod) {
    add_option_rows(rows, mod);
    if (mod_text_row_applies(mod)) {
        // After the options and before RESET TO DEFAULTS, which is of the options alone; a heading of its own without any.
        const bool reset = !rows.empty() && rows.back().key == "mod-reset";
        if (!reset) rows.push_back(SettingsRow{"OPTIONS", {}, nullptr, {}, true});
        add_text_row(rows, mod);
        if (reset) std::swap(rows[rows.size() - 2u], rows.back());
    }
    add_key_rows(rows, mod.id);
    add_category_rows(rows, mod);
}

// With s_mods_mutex held: the mod as mods.ini has it (the files' state the draft is compared with), or null.
const galaxy::mods::ModInfo* saved_mod_locked(const std::string& id) {
    const auto it = std::find_if(s_mods_saved.begin(), s_mods_saved.end(), [&](const galaxy::mods::ModInfo& m) { return m.id == id; });
    return it != s_mods_saved.end() ? &*it : nullptr;
}

// Whether what a mod's Settings page sets differs between the two.
bool mod_settings_differ(const galaxy::mods::ModInfo& a, const galaxy::mods::ModInfo& b) {
    if (a.own_text != b.own_text || a.categories_off != b.categories_off) return true;
    for (const galaxy::mods::ModOption& option : a.options) {
        for (const galaxy::mods::ModOption& other : b.options) {
            if (other.key == option.key && (other.selected != option.selected || other.text != option.text)) return true;
        }
    }
    return false;
}

bool mod_settings_differ_locked(const std::string& id) {
    const galaxy::mods::ModInfo* const draft = mod_by_id_locked(id);
    const galaxy::mods::ModInfo* const saved = saved_mod_locked(id);
    return draft != nullptr && saved != nullptr && mod_settings_differ(*draft, *saved);
}

// With s_mods_mutex held: what a mod's Settings page sets, put back as `from` has it; the rest of the draft stays.
void take_mod_settings(galaxy::mods::ModInfo& to, const galaxy::mods::ModInfo& from) {
    to.own_text = from.own_text;
    to.categories_off = from.categories_off;
    for (galaxy::mods::ModOption& option : to.options) {
        for (const galaxy::mods::ModOption& other : from.options) {
            if (other.key != option.key) continue;
            option.selected = other.selected;
            option.text = other.text;
        }
    }
}

// The draft of a mod's Settings page dropped (Back's Discard, Undo, BLOCK, a mod read again as another).
void drop_mod_settings_locked(const std::string& id) {
    galaxy::mods::ModInfo* const draft = mod_by_id_locked(id);
    const galaxy::mods::ModInfo* const saved = saved_mod_locked(id);
    if (draft != nullptr && saved != nullptr) take_mod_settings(*draft, *saved);
}

void revert_mod_settings(const std::string& id) {
    const std::lock_guard<std::mutex> lock(s_mods_mutex);
    drop_mod_settings_locked(id);
    s_apply_after_consent = false;
}

bool mod_settings_shown() {
    const std::lock_guard<std::mutex> lock(s_mods_mutex);
    return s_mod_settings_only && !s_mod_mii && !s_mod_options.empty();
}

// The mod whose Settings page shows with changes not applied; empty when none.
std::string mod_settings_open_pending() {
    const std::lock_guard<std::mutex> lock(s_mods_mutex);
    if (!s_mod_settings_only || s_mod_mii || s_mod_options.empty() || !mod_settings_differ_locked(s_mod_options)) return {};
    return s_mod_options;
}

// With s_mods_mutex held: each row of `rows` (a mod's Settings page as drafted) whose setting differs from mods.ini's,
// with what the row says there.
std::vector<std::pair<std::size_t, std::string>> changed_mod_rows_locked(const galaxy::mods::ModInfo& draft,
                                                                         const std::vector<SettingsRow>& rows) {
    std::vector<std::pair<std::size_t, std::string>> changed;
    const galaxy::mods::ModInfo* const saved = saved_mod_locked(draft.id);
    if (saved == nullptr || !mod_settings_differ(draft, *saved)) return changed;
    const auto option_of = [](const galaxy::mods::ModInfo& mod, std::string_view key) -> const galaxy::mods::ModOption* {
        for (const galaxy::mods::ModOption& option : mod.options) {
            if (option.key == key) return &option;
        }
        return nullptr;
    };
    for (std::size_t r = 0; r < rows.size(); ++r) {
        const std::string_view key = rows[r].key;
        bool differs = false;
        if (key.starts_with("option:") || key.starts_with("number:")) {
            const galaxy::mods::ModOption* const now = option_of(draft, key.substr(7u));
            const galaxy::mods::ModOption* const was = option_of(*saved, key.substr(7u));
            differs = now != nullptr && was != nullptr && (now->selected != was->selected || now->text != was->text);
        } else if (key.starts_with("category:")) {
            const std::uint32_t bit = galaxy::textures::category_bit(
                static_cast<galaxy::textures::Category>(std::strtoul(rows[r].key.c_str() + 9, nullptr, 10)));
            differs = (draft.categories_off & bit) != (saved->categories_off & bit);
        } else if (key == "mod-text") {
            differs = draft.own_text != saved->own_text;
        }
        if (!differs) continue;
        // What the row said: the page with this one setting as mods.ini has it (a rule may hide it on the saved page).
        galaxy::mods::ModInfo undone = draft;
        if (key.starts_with("category:")) {
            undone.categories_off = saved->categories_off;
        } else if (key == "mod-text") {
            undone.own_text = saved->own_text;
        } else {
            for (galaxy::mods::ModOption& option : undone.options) {
                const galaxy::mods::ModOption* const was = option_of(*saved, option.key);
                if (option.key != key.substr(7u) || was == nullptr) continue;
                option.selected = was->selected;
                option.text = was->text;
            }
        }
        std::vector<SettingsRow> before;
        add_mod_settings_rows(before, undone);
        const auto was = std::find_if(before.begin(), before.end(), [&](const SettingsRow& row) { return row.key == key; });
        // A row of buttons says its value on its button.
        std::string said;
        if (was != before.end()) said = !was->value.empty() || was->buttons.empty() ? was->value : was->buttons.front();
        changed.emplace_back(r, std::move(said));
    }
    return changed;
}

// The leave question's list for a mod's Settings page: each setting with what it was and what it is now.
std::vector<ui::SettingChange> mod_settings_changes(const std::string& id) {
    std::vector<ui::SettingChange> list;
    const std::lock_guard<std::mutex> lock(s_mods_mutex);
    const galaxy::mods::ModInfo* const mod = mod_by_id_locked(id);
    if (mod == nullptr) return list;
    std::vector<SettingsRow> rows;
    add_mod_settings_rows(rows, *mod);
    const auto said = [](std::string value) {
        if (!value.empty() && value.front() == '-') value.erase(0u, 1u);
        return value;
    };
    for (const auto& [r, before] : changed_mod_rows_locked(*mod, rows)) {
        list.push_back({rows[r].label, said(before), said(rows[r].value), rows[r].names & 3u});
    }
    // A change on a row that does not show now (an option its rules hide again) is still one to ask about.
    if (list.empty()) list.push_back({mod_title(*mod), "OPTIONS", "CHANGED", ui::SettingLine::kLabelName});
    return list;
}

std::vector<SettingsRow> mod_page(std::size_t i) {
    std::vector<SettingsRow> rows;
    const galaxy::mods::ModInfo& mod = s_mods[i];
    if (s_mod_settings_only && s_mod_mii && s_mod_mii->first == mod.id) {
        add_picker_rows(rows, mod, s_mod_mii->second);
        modscreen_facts_locked(mod.id, "miis", rows.data(), rows.size());
        return rows;
    }
    if (s_mod_settings_only) {
        add_mod_settings_rows(rows, mod);
        modscreen_facts_locked(mod.id, "settings", rows.data(), rows.size());
        return rows;
    }
    SettingsRow title{mod_title(mod), {}, nullptr, {}, true};
    title.names = 1u;
    rows.push_back(std::move(title));
    // A line of what it is: its value its maker's words, as they are.
    const auto fact = [&rows](const char* label, std::string value, std::string help) {
        SettingsRow row{label, std::move(value), nullptr, std::move(help)};
        row.names = 2u;
        rows.push_back(std::move(row));
    };
    const std::string id = mod.id;
    const std::size_t on = static_cast<std::size_t>(
        std::count_if(s_mods.begin(), s_mods.end(), [](const galaxy::mods::ModInfo& m) { return m.enabled; }));
    // Why its code did not start this run: a refusal is already in the played language, shown as is. On the list
    // but its code not running says so in the value: "On, not running (2 of 2)".
    const galaxy::mods::NotStartedText not_started =
        mod.problem.empty() ? mod_not_started_text(mod.id) : galaxy::mods::NotStartedText{};
    const std::string place = " (" + std::to_string(mod.order) + " OF " + std::to_string(on) + ")";
    SettingsRow status{"STATUS", !mod.enabled ? std::string("OFF") : not_started.text.empty() ? "ON" + place : "ON, NOT RUNNING" + place,
                       [id](RenderConfig&, int delta) {
                           const std::lock_guard<std::mutex> change_lock(s_mods_mutex);
                           const galaxy::mods::ModInfo* const found = mod_by_id_locked(id);
                           if (delta == 0 || found == nullptr) return;
                           place_mod_locked(id, !found->enabled, 0u);
                       },
                       mod.problem.empty() ? std::string() : mods_ui_text(mod.problem, 120u)};
    if (!not_started.text.empty()) {
        status.help = mods_ui_text(not_started.text, 160u);
        if (not_started.as_is) status.names |= 4u;
    }
    rows.push_back(std::move(status));
    // It takes over a mod that is still installed (services/save.md 6): nothing moves while that one is there.
    if (mod.luma != nullptr) {
        for (const std::string& old : mod.luma->takes_over) {
            if (mod_by_id_locked(old) == nullptr) continue;
            SettingsRow still{galaxy::modlog::row_words("Mods.TakesOverInstalled", id, {{"old", old}}), {}, nullptr, {}, true};
            still.names = 1u;
            rows.push_back(std::move(still));
        }
    }
    // The mod changes the game's speed or holds it (services/time.md 10): shown, and the player's last word, LET GO,
    // which clears its rate, hold and owed steps from the next frame (the row goes when the clock is back to normal).
    if (const std::optional<galaxy::modlog::ModClock> clock = galaxy::modlog::mod_clock(id);
        clock.has_value() && (clock->held || clock->rate != 1000u)) {
        rows.push_back(button_row("TIME: " + (clock->held ? std::string("HELD") : clock_rate_text(clock->rate)), {"LET GO"},
                                  [id](RenderConfig&, unsigned) { galaxy::modlog::let_go(id); }, {}));
    }
    // What its code costs (the guard's timing): the time per frame its hooks, events and calls took over the last 2
    // seconds, average and worst, against the 16.7 ms a frame has at 60 a second. Shown once its code ran.
    if (const std::optional<galaxy::modlog::CodeTime> time = galaxy::modlog::code_time(id); time.has_value()) {
        const auto ms = [](std::uint64_t ns) {
            char text[32];
            std::snprintf(text, sizeof(text), "%.2f", static_cast<double>(ns) / 1.0e6);
            return std::string(text);
        };
        SettingsRow cost{"CODE TIME",
                         galaxy::modlog::row_words("Mods.CodeTime", id,
                                                   {{"average", ms(time->average_ns)}, {"worst", ms(time->worst_ns)}}),
                         nullptr, galaxy::modlog::row_words("Mods.CodeTimeHelp", id, {})};
        cost.names = 2u | 4u;
        rows.push_back(std::move(cost));
    }
    // The player's DON'T ASK AGAIN to its install requests (services/mods.md 9, J-SM4), undone here: a draft like the
    // page's other rows, written to mods.ini with Apply. The row stays while either the draft or mods.ini says no.
    const auto saved = std::find_if(s_mods_saved.begin(), s_mods_saved.end(),
                                    [&id](const galaxy::mods::ModInfo& m) { return m.id == id; });
    if (mod.install_ask_never || (saved != s_mods_saved.end() && saved->install_ask_never)) {
        SettingsRow may{galaxy::modlog::row_words("Mods.InstallMayAsk", id, {}),
                        galaxy::modlog::row_words(mod.install_ask_never ? "Consent.Denied" : "Consent.Allowed", id, {}),
                        [id](RenderConfig&, int delta) {
                            if (delta == 0) return;
                            const std::lock_guard<std::mutex> change_lock(s_mods_mutex);
                            if (galaxy::mods::ModInfo* const found = mod_by_id_locked(id)) {
                                found->install_ask_never = !found->install_ask_never;
                            }
                        },
                        {}};
        may.names = 1u | 2u;
        rows.push_back(std::move(may));
    }
    // The player's answers for its code and permissions, each turned with left and right; a draft like any setting,
    // applied at the next start (consent.md 2.3). Code not allowed turns the mod off. Shown once the question was
    // answered.
    const galaxy::mods::ModConsent consent = galaxy::mods::consent_facts(mod);
    if (consent.code && consent.code_answer != galaxy::mods::Answer::NotAsked) {
        const auto answer_words = [&id](bool allowed) {
            return galaxy::modlog::row_words(allowed ? "Consent.Allowed" : "Consent.Denied", id, {});
        };
        const bool code_allowed = consent.code_answer == galaxy::mods::Answer::Granted;
        SettingsRow code{galaxy::modlog::row_words("Consent.Code", id, {}), answer_words(code_allowed),
                         [id, code_allowed](RenderConfig&, int delta) {
                             if (delta == 0) return;
                             const std::lock_guard<std::mutex> change_lock(s_mods_mutex);
                             galaxy::mods::ModInfo* const found = mod_by_id_locked(id);
                             if (found == nullptr) return;
                             galaxy::mods::record_code_answer(*found, !code_allowed);
                             if (code_allowed) found->enabled = false;
                         },
                         galaxy::modlog::row_words("SettingsModsCodeAsk", id, {})};
        code.names = 1u | 2u | 4u;
        rows.push_back(std::move(code));
        std::string declined;
        for (const galaxy::mods::PermissionFacts& permission : consent.permissions) {
            // One this build cannot serve, never asked: said, with nothing to turn (mod_consent.h set_absent_permissions).
            if (permission.absent && permission.answer == galaxy::mods::Answer::NotAsked) {
                std::string name = galaxy::modlog::row_words(permission.row.c_str(), id, {});
                if (name.empty()) name = permission.name;
                SettingsRow absent{name, galaxy::modlog::row_words("Consent.Absent", id, {}), nullptr,
                                   galaxy::modlog::row_words("Consent.AbsentText", id, {})};
                absent.names = 1u | 2u | 4u;
                rows.push_back(std::move(absent));
                continue;
            }
            if (permission.answer == galaxy::mods::Answer::NotAsked) continue;
            const bool granted = permission.answer == galaxy::mods::Answer::Granted;
            std::string name = galaxy::modlog::row_words(permission.row.c_str(), id, {});
            if (name.empty()) name = permission.name;
            if (!granted) declined += (declined.empty() ? "" : ", ") + name;
            const std::string hosts = permission.hosts == "*" ? galaxy::modlog::row_words("Permission.net.internet.Any", id, {})
                                      : permission.hosts.empty()
                                          ? galaxy::modlog::row_words("Permission.net.internet.Asked", id, {})
                                          : permission.hosts;
            std::string help = galaxy::modlog::row_words(permission.text_row.c_str(), id, {{"hosts", hosts}});
            if (!permission.roots.empty()) {
                help += ' ' + galaxy::modlog::row_words("Consent.Roots", id, {{"roots", permission.roots}});
            }
            // A required one turned to Not allowed says so before the restart does (H64-3): off from the next start.
            if (permission.required) {
                help += ' ' + (granted ? galaxy::modlog::row_words("Consent.Required", id, {})
                                         : galaxy::modlog::row_words("Consent.OffDeclined", id, {{"permission", name}}));
            }
            const std::string permission_name = permission.name;
            SettingsRow row{name, answer_words(granted),
                            [id, permission_name, granted](RenderConfig&, int delta) {
                                if (delta == 0) return;
                                const std::lock_guard<std::mutex> change_lock(s_mods_mutex);
                                galaxy::mods::ModInfo* const found = mod_by_id_locked(id);
                                if (found != nullptr) (void)galaxy::mods::record_answer(*found, permission_name, !granted);
                            },
                            help};
            row.names = 1u | 2u | 4u;
            rows.push_back(std::move(row));
        }
        if (!declined.empty()) {
            SettingsRow not_allowed{galaxy::modlog::row_words("Consent.NotAllowed", id, {{"list", declined}}), {}, nullptr, {}, true};
            not_allowed.names = 1u;
            rows.push_back(std::move(not_allowed));
        }
    }
    // The servers the player allowed it through request_host, each turned off (and on again) like a permission.
    for (const auto& [name, answer] : mod.permission_answers) {
        if (!name.starts_with(kHostAnswer)) continue;
        const std::string host = name.substr(std::strlen(kHostAnswer));
        const bool granted = answer.granted;
        SettingsRow row{galaxy::modlog::row_words("Permission.net.host", id, {{"host", host}}),
                        galaxy::modlog::row_words(granted ? "Consent.Allowed" : "Consent.Denied", id, {}),
                        [id, name, granted](RenderConfig&, int delta) {
                            if (delta == 0) return;
                            const std::lock_guard<std::mutex> change_lock(s_mods_mutex);
                            galaxy::mods::ModInfo* const found = mod_by_id_locked(id);
                            if (found != nullptr) found->permission_answers[name].granted = !granted;
                        },
                        galaxy::modlog::row_words("Permission.net.host.Text", id, {})};
        row.names = 1u | 2u | 4u;
        rows.push_back(std::move(row));
    }
    const std::string kinds = galaxy::mods::change_kinds(mod);
    rows.push_back({"CHANGES", kinds.empty() ? std::string("NOTHING THIS GAME USES") : kinds, nullptr, mod_details(mod)});
    if (mod.luma != nullptr && !mod.luma->version.empty()) fact("VERSION", mods_ui_text(mod.luma->version, 24u), {});
    if (!mod.pack_author.empty()) fact("BY", mods_ui_text(mod.pack_author, 60u), {});
    if (mod.luma != nullptr && !mod.luma->license.empty()) fact("LICENSE", mods_ui_text(mod.luma->license, 60u), {});
    if (mod.luma != nullptr && (mod.luma->homepage.starts_with("https://") || mod.luma->homepage.starts_with("http://"))) {
        fact("WEBSITE", mods_ui_text(mod.luma->homepage, 60u), {});
    }
    // The rest of its card: where its source and its issues are, the Nebula versions it is made for, its categories in
    // the played language (Mods.Category.<the name without spaces>; the name as written when there is none) and its
    // tags as written.
    if (mod.luma != nullptr) {
        const galaxy::luma::Manifest& card = *mod.luma;
        const auto web = [](const std::string& link) { return link.starts_with("https://") || link.starts_with("http://"); };
        if (web(card.source)) fact("SOURCE", mods_ui_text(card.source, 60u), {});
        if (web(card.issues)) fact("ISSUES", mods_ui_text(card.issues, 60u), {});
        if (!card.nebula.empty()) fact("MADE FOR", "Nebula " + mods_ui_text(card.nebula, 40u), {});
        std::string categories;
        for (const std::string& category : card.categories) {
            std::string row = "Mods.Category.";
            for (const char c : category) {
                if (c != ' ') row += c;
            }
            const std::string words = galaxy::modlog::row_words(row.c_str(), mod.id, {});
            categories += (categories.empty() ? "" : ", ") + (words.empty() ? mods_ui_text(category, 24u) : words);
        }
        if (!categories.empty()) fact("CATEGORIES", categories, {});
        std::string tags;
        for (const std::string& tag : card.tags) tags += (tags.empty() ? "" : ", ") + mods_ui_text(tag, 24u);
        if (!tags.empty()) fact("TAGS", tags, {});
    }
    fact("FOLDER", mods_ui_text(mod.id, 60u), {});
    // CREDITS: who made it, each with what they did.
    if (mod.luma != nullptr && !mod.luma->credits.empty()) {
        rows.push_back(SettingsRow{"CREDITS", {}, nullptr, {}, true});
        for (const galaxy::luma::Manifest::Credit& credit : mod.luma->credits) {
            SettingsRow row{mods_ui_text(credit.name, 40u), mods_ui_text(credit.role, 40u), nullptr, {}};
            row.names = 1u | 2u;
            rows.push_back(std::move(row));
        }
    }
    // NEEDS: each mod this one needs, as the list stands: on, off (TURN ON puts it on, at the end of the mods that are
    // on), not installed, or of another version than the range asks.
    if (mod.luma != nullptr && !mod.luma->needs.empty()) {
        rows.push_back(SettingsRow{"NEEDS", {}, nullptr, {}, true});
        for (const galaxy::luma::Dependency& need : mod.luma->needs) {
            const auto them = std::find_if(s_mods.begin(), s_mods.end(), [&need](const galaxy::mods::ModInfo& other) {
                return other.luma != nullptr && other.luma->id == need.id && !other.shadowed;
            });
            const bool installed = them != s_mods.end();
            const std::string name = installed ? mod_title(*them) : mods_ui_text(need.id, 40u);
            const int where = installed ? galaxy::luma::version_in_range(them->luma->version, need.version) : 0;
            if (installed && where == 0 && !them->enabled) {
                SettingsRow off = button_row(name, {"TURN ON"}, [other = them->id](RenderConfig&, unsigned) {
                    const std::lock_guard<std::mutex> lock(s_mods_mutex);
                    place_mod_locked(other, true, s_mods.size());
                }, "OFF");
                off.names = 1u;
                rows.push_back(std::move(off));
                continue;
            }
            SettingsRow row{name,
                            !installed    ? std::string("NOT INSTALLED")
                            : where < 0   ? std::string("NEWER VERSION NEEDED")
                            : where > 0   ? std::string("OLDER VERSION NEEDED")
                            : !them->problem.empty() ? std::string("ON, WITH A PROBLEM")
                                                     : std::string("ON"),
                            nullptr,
                            installed && !them->problem.empty() ? mods_ui_text(them->problem, 120u) : std::string()};
            row.names = 1u;
            rows.push_back(std::move(row));
        }
    }
    // OVERLAPS: each mod that changes some of the same things, and which wins (the higher in the list). Where the other
    // wins, MOVE ABOVE puts this mod just above it.
    if (mod.enabled && !mod.overlaps.empty()) {
        rows.push_back(SettingsRow{"OVERLAPS", {}, nullptr, {}, true});
        for (const galaxy::mods::ModOverlap& overlap : mod.overlaps) {
            const galaxy::mods::ModInfo* const other = mod_by_id_locked(overlap.other);
            const std::string name = other != nullptr ? mod_title(*other) : mods_ui_text(overlap.other, 40u);
            const std::string said = std::string(overlap.other_above ? "OVERRIDDEN BY: " : "OVERRIDES: ") + name + " (" +
                                     overlap_counts(overlap) + ")";
            if (overlap.other_above && other != nullptr && !other->mandatory) {
                SettingsRow below = button_row(name, {"MOVE ABOVE"}, [self = mod.id, above = overlap.other](RenderConfig&, unsigned) {
                    const std::lock_guard<std::mutex> lock(s_mods_mutex);
                    const auto at = std::find_if(s_mods.begin(), s_mods.end(), [&above](const galaxy::mods::ModInfo& m) { return m.id == above; });
                    if (at != s_mods.end()) place_mod_locked(self, true, static_cast<std::size_t>(at - s_mods.begin()));
                }, said);
                below.names = 1u;
                rows.push_back(std::move(below));
                continue;
            }
            SettingsRow row{name, overlap.other_above ? std::string("OVERRIDDEN BY") : std::string("OVERRIDES"), nullptr, said};
            row.names = 1u;
            rows.push_back(std::move(row));
        }
    }
    // CONTENTS: a modpack member's pack, every member in the pack's order, each with its own switch (ON or OFF, as the
    // lists turn it) and, for the others, OPEN: that member's page, whose DONE comes back here. The line under the page
    // says whether the pack needs it, its role and the pack author's note.
    if (!mod.pack_id.empty()) {
        std::vector<const galaxy::mods::ModInfo*> members;
        for (const galaxy::mods::ModInfo& other : s_mods) {
            if (other.pack_id == mod.pack_id && !other.shadowed) members.push_back(&other);
        }
        std::stable_sort(members.begin(), members.end(),
                         [](const galaxy::mods::ModInfo* a, const galaxy::mods::ModInfo* b) { return a->pack_index < b->pack_index; });
        const std::string pack = mods_ui_text(mod.pack_name.empty() ? mod.pack_id : mod.pack_name, 40u);
        rows.push_back(SettingsRow{"CONTENTS", {}, nullptr, {}, true});
        for (const galaxy::mods::ModInfo* member : members) {
            // Its role set apart, as the pack author wrote it, after whether the pack needs it (MODQA-038); left out when
            // it only says that again.
            const std::string role = mods_ui_text(member->pack_role, 40u);
            const auto said = [&role](std::string_view word) {
                return role.size() == word.size() && std::equal(role.begin(), role.end(), word.begin(), [](char a, char b) {
                           return std::tolower(static_cast<unsigned char>(a)) == b;
                       });
            };
            const bool own_role = !role.empty() && !said("required") && !said("optional");
            const char* const needs = member->pack_required ? (own_role ? "Mods.PackRequiredRole" : "Mods.PackRequired")
                                                            : (own_role ? "Mods.PackOptionalRole" : "Mods.PackOptional");
            std::string help = galaxy::modlog::row_words(needs, member->id, {{"pack", pack}, {"role", role}});
            if (help.empty() && own_role) help = role;  // no words table (a test): the role alone
            if (const std::string note = mods_ui_text(member->pack_note, 120u); !note.empty()) {
                help += (help.empty() ? "" : ". ") + note;
            }
            std::vector<std::string> words = {member->enabled ? "ON" : "OFF"};
            if (member->id != mod.id) words.push_back("OPEN");
            SettingsRow row = button_row(mod_title(*member), words, [target = member->id](RenderConfig&, unsigned button) {
                const std::lock_guard<std::mutex> lock(s_mods_mutex);
                const galaxy::mods::ModInfo* const found = mod_by_id_locked(target);
                if (found == nullptr) return;
                if (button == 0u) {
                    place_mod_locked(target, !found->enabled, s_mods.size());
                    return;
                }
                s_mod_options_back.push_back(s_mod_options);
                s_mod_options = target;
                s_mod_settings_only = false;
                s_native_settings_row.store(1u, std::memory_order_relaxed);
                s_native_settings_button_row.store(~0u, std::memory_order_relaxed);
            }, help);
            row.names = 1u | 4u;
            row.key = "contents:" + member->id;
            rows.push_back(std::move(row));
        }
    }
    // What the mod log has of this mod.
    for (const galaxy::modlog::PageMod& said : galaxy::modlog::mods()) {
        if (said.id != mod.id) continue;
        SettingsRow heading{"LOG", {}, nullptr, {}, true};
        rows.push_back(std::move(heading));
        add_log_rows(rows, galaxy::modlog::entries(), said, s_native_settings_row.load(std::memory_order_relaxed));
    }
    const bool about = mod_has_about(mod);
    // BLOCK: off and on the blocklist, in the draft (applied, it never starts again until UNBLOCK, even
    // removed and imported again); UNBLOCK leaves it off for the player to turn on. A modpack's member: REMOVE takes
    // the pack, RESET PACK gives every member the author's choices again, and with the pack's own saves COPY MAIN SAVE
    // (KEEP PACK SAVE takes that back before the start that would copy).
    enum class ModButton { About, Remove, Block, ResetPack, CopySave, KeepSave };
    // Dev Mode's toolkit is neither removed nor blocked from here ('-': unavailable).
    std::vector<std::string> words = {about ? "ABOUT" : "-ABOUT", mod.mandatory ? "-REMOVE" : "REMOVE",
                                      mod.mandatory ? "-BLOCK" : s_mods_draft.blocked.contains(mod.id) ? "UNBLOCK" : "BLOCK"};
    std::vector<ModButton> actions = {ModButton::About, ModButton::Remove, ModButton::Block};
    if (!mod.pack_id.empty()) {
        words.push_back("RESET PACK");
        actions.push_back(ModButton::ResetPack);
        if (mod.pack_saves_own) {
            const bool asked = s_mods_draft.save_copies.contains(mod.pack_id);
            words.push_back(asked ? "KEEP PACK SAVE" : "COPY MAIN SAVE");
            actions.push_back(asked ? ModButton::KeepSave : ModButton::CopySave);
        }
    }
    SettingsRow buttons = button_row({}, words,
                                     [actions](RenderConfig&, unsigned button) {
                                         if (button >= actions.size()) return;
                                         switch (actions[button]) {
                                         case ModButton::About:
                                             open_mod_about();
                                             break;
                                         case ModButton::Remove:
                                             ask_mod_remove();
                                             break;
                                         case ModButton::Block: {
                                             const std::lock_guard<std::mutex> lock(s_mods_mutex);
                                             const std::string id = s_mod_options;
                                             if (const galaxy::mods::ModInfo* const open = mod_by_id_locked(id); open != nullptr && open->mandatory) break;
                                             const bool blocked = s_mods_draft.blocked.contains(id);
                                             if (!blocked) place_mod_locked(id, false, 0u);
                                             if (blocked) {
                                                 s_mods_draft.blocked.erase(id);
                                             } else {
                                                 s_mods_draft.blocked.insert(id);
                                             }
                                             s_mods = galaxy::mods::scan_mods_as(s_mods, s_mods_draft.blocked);
                                             if (!blocked) drop_mod_settings_locked(id);
                                             refresh_overlaps_locked();
                                             break;
                                         }
                                         case ModButton::ResetPack:
                                             reset_open_pack();
                                             break;
                                         case ModButton::CopySave:
                                         case ModButton::KeepSave: {
                                             const std::lock_guard<std::mutex> lock(s_mods_mutex);
                                             const galaxy::mods::ModInfo* const found = mod_by_id_locked(s_mod_options);
                                             if (found == nullptr || found->pack_id.empty()) break;
                                             if (actions[button] == ModButton::CopySave) {
                                                 s_mods_draft.save_copies.insert(found->pack_id);
                                                 show_controls_message("THE MAIN SAVE IS COPIED HERE AT THE NEXT START");
                                             } else {
                                                 s_mods_draft.save_copies.erase(found->pack_id);
                                                 show_controls_message("THE PACK USES A SEPARATE SAVE");
                                             }
                                             break;
                                         }
                                         }
                                     },
                                     {});
    buttons.key = "mod-buttons";
    rows.push_back(std::move(buttons));
    modscreen_facts_locked(mod.id, "page", rows.data(), rows.size());
    return rows;
}

// What the lists' rows read of every mod, counted once a page build (M-104): how many mods have each title, and the
// mods whose code did not start this run.
struct ModRowFacts {
    std::unordered_map<std::string, unsigned> titles;
    std::unordered_set<std::string> not_started;
};
ModRowFacts mod_row_facts(const std::vector<galaxy::mods::ModInfo>& mods) {
    ModRowFacts facts;
    facts.titles.reserve(mods.size());
    for (const galaxy::mods::ModInfo& mod : mods) ++facts.titles[mod_title(mod)];
    for (galaxy::mods::NotStarted& record : galaxy::mods::plugins_not_started()) facts.not_started.insert(std::move(record.mod_id));
    return facts;
}

// A mod in its list: its name (with its folder's when another mod has its title), and what it changes as the line
// under the page. With s_mods_mutex held.
SettingsRow mod_row(const galaxy::mods::ModInfo& mod, const ModRowFacts& facts) {
    const std::string title = mod_title(mod);
    const auto same_title = facts.titles.find(title);
    const bool twin = same_title != facts.titles.end() && same_title->second > 1u;
    SettingsRow row{twin ? title + " (" + mods_ui_text(mod.id, 24u) + ")" : title, {}, nullptr, mod_details(mod)};
    row.key = "mod:" + mod.id;
    row.names = 1u;
    if (mod.problem.empty() && facts.not_started.count(mod.id) != 0u) {
        const galaxy::mods::NotStartedText not_started = mod_not_started_text(mod.id);
        if (!not_started.text.empty()) {
            row.help = mods_ui_text(not_started.text, 160u);
            if (not_started.as_is) row.names |= 4u;
        }
    }
    if (row.help.empty() && mod.problem.empty() && mod.code_declined) {
        // Not now was the answer for this code: it waits for the player (turning it on asks again).
        row.help = galaxy::modlog::row_words("Consent.Waiting", mod.id, {});
        row.names |= 4u;
    }
    row.list = mod.enabled ? 2u : 1u;
    row.held = s_mod_held == mod.id;
    // A mod with errors is marked on the list, not only on its line (MODQA-051).
    row.fault = !mod.problem.empty();
    return row;
}

// The buttons under the lists: Import file, Import folder, Details (the page of the mod last selected in a list; '-'
// before a word: unavailable), Open mods folder, Rescan, the Exchange folder and Log. The line under the page says how
// an import goes. With s_mods_mutex held.
constexpr unsigned kModLogButton = 6u;
SettingsRow mods_buttons_row() {
    std::string help;
    {
        const std::lock_guard<std::mutex> import_lock(s_mod_import_mutex);
        help = !s_mod_import_message.empty() ? mods_ui_text(s_mod_import_message, 120u) : s_mod_import_value;
    }
    if (s_mod_dialog_open.load(std::memory_order_acquire)) help = "CHOOSING";
    const auto focus = std::find_if(s_mods.begin(), s_mods.end(), [](const galaxy::mods::ModInfo& m) { return m.id == s_mod_focus; });
    const bool details = focus != s_mods.end();
    const bool settings = details && mod_has_settings(*focus);
    enum class Button { ImportFile, ImportFolder, Settings, Details, OpenFolder, Rescan, Exchange, Log };
    std::vector<std::string> words;
    std::vector<Button> actions;
    const auto offer = [&words, &actions](std::string word, Button button) {
        words.push_back(std::move(word));
        actions.push_back(button);
    };
    offer("IMPORT FILE", Button::ImportFile);
#if !defined(__ANDROID__)
    // A phone picks files (its picker has no folders); an iPhone's or iPad's picker takes both.
    offer("IMPORT FOLDER", Button::ImportFolder);
#endif
    offer(std::string(settings ? "" : "-") + "SETTINGS", Button::Settings);
    offer(details ? "DETAILS" : "-DETAILS", Button::Details);
#if !defined(__ANDROID__) && !(defined(__APPLE__) && TARGET_OS_IPHONE)
    offer("OPEN FOLDER", Button::OpenFolder);
#endif
    offer("RESCAN", Button::Rescan);
#if !defined(__ANDROID__) && !(defined(__APPLE__) && TARGET_OS_IPHONE)
    offer("EXCHANGE FOLDER", Button::Exchange);
#endif
    offer(mod_log_word_locked(), Button::Log);
    SettingsRow row = button_row(
        {}, words,
        [actions](RenderConfig&, unsigned button) {
            if (button >= actions.size()) return;
            switch (actions[button]) {
            case Button::ImportFile:
            case Button::ImportFolder:
                if (!s_mod_import_busy.load(std::memory_order_acquire)) start_mod_import_dialog(actions[button] == Button::ImportFolder);
                return;
            case Button::Settings:
            case Button::Details: {
                const std::lock_guard<std::mutex> lock(s_mods_mutex);
                const auto it = std::find_if(s_mods.begin(), s_mods.end(),
                                             [](const galaxy::mods::ModInfo& m) { return m.id == s_mod_focus; });
                if (it != s_mods.end()) {
                    s_mod_options = s_mod_focus;
                    s_mod_settings_only = actions[button] == Button::Settings;
                    s_mod_options_back.clear();
                    s_mod_held.clear();
                    s_native_settings_row.store(1u, std::memory_order_relaxed);
                    s_native_settings_button_row.store(~0u, std::memory_order_relaxed);
                }
                return;
            }
            case Button::OpenFolder:
                open_folder_in_explorer(galaxy::mods::mods_folder());
                return;
            case Button::Rescan: {
                const std::lock_guard<std::mutex> lock(s_mods_mutex);
                s_mods_kept_read = false;  // what removed mods keep is read again too, when next shown
                s_mods_read.ask();
                return;
            }
            case Button::Exchange: {
                // The Exchange folder (services/fs.md 1): the player's and every mod's allowed fs.exchange, made if
                // missing.
                const std::filesystem::path exchange = galaxy::luma_fs::exchange_folder();
                std::error_code ec;
                if (!exchange.empty()) std::filesystem::create_directories(exchange, ec);
                open_folder_in_explorer(exchange);
                return;
            }
            case Button::Log: {
                const std::lock_guard<std::mutex> lock(s_mods_mutex);
                open_mod_log_locked();
                return;
            }
            }
        },
        std::move(help));
    row.key = "buttons";
    return row;
}

// A size as the REMOVED MODS line says it, in the played language's units (Size.* rows): bytes, else whole KB or MB
// (of 1024), rounded up so a few bytes never read 0.
std::string kept_size_text(std::uint64_t bytes, const std::string& id) {
    const char* row = "Size.Bytes";
    std::uint64_t n = bytes;
    if (bytes >= 1024u * 1024u) {
        row = "Size.MB";
        n = (bytes + 1048575u) / 1048576u;
    } else if (bytes >= 1024u) {
        row = "Size.KB";
        n = (bytes + 1023u) / 1024u;
    }
    return galaxy::modlog::row_words(row, id, {{"n", std::to_string(n)}});
}

// The REMOVED MODS line on the log's page (services/mods.md 8, services/save.md 5): a mod whose folder is gone keeps
// its numbers and saved data for when it returns. One row each, "{mod}: kept for when it returns", its numbers and
// bytes as the help, and FORGET behind a question (mod_question_key). Nothing when no removed mod keeps anything. With
// s_mods_mutex held.
void add_kept_rows_locked(std::vector<SettingsRow>& rows) {
    if (kept_mods_locked().empty()) return;
    rows.push_back(SettingsRow{"REMOVED MODS", {}, nullptr, {}, true});
    for (const galaxy::luma_mods::KeptMod& kept : s_mods_kept) {
        const std::string id = kept.id;
        SettingsRow row = button_row(
            galaxy::modlog::row_words("Mods.Kept", id, {}), {"FORGET"},
            [id](RenderConfig&, unsigned) {
                const std::lock_guard<std::mutex> lock(s_mods_mutex);
                s_mod_forget_ask = id;
            },
            galaxy::modlog::row_words("Mods.KeptHelp", id,
                                      {{"numbers", std::to_string(kept.numbers)},
                                       {"size", kept_size_text(kept.save_bytes + kept.data_bytes, id)}}));
        row.key = "kept:" + id;
        row.names = 1u | 4u;  // both already in the played language
        rows.push_back(std::move(row));
    }
}

// What each mod takes of the Exchange folder, which the player and every allowed mod share, on the log's page: "{mod}:
// {size} of {most} in the Exchange folder" (services/fs.md 1). Nothing when no mod has a file there. With s_mods_mutex held.
void add_exchange_rows_locked(std::vector<SettingsRow>& rows) {
    if (s_exchange_use.empty()) return;
    rows.push_back(SettingsRow{"EXCHANGE FOLDER", {}, nullptr, {}, true});
    for (const galaxy::luma_fs::ExchangeUse& use : s_exchange_use) {
        SettingsRow row{galaxy::modlog::row_words("Mods.ExchangeUse", use.id,
                                                  {{"size", kept_size_text(use.bytes, use.id)},
                                                   {"most", kept_size_text(galaxy::luma_fs::kExchangeShare, use.id)}}),
                        {}, nullptr, {}};
        row.key = "exchange:" + use.id;
        row.names = 1u;  // already in the played language
        rows.push_back(std::move(row));
    }
}

// The MODS page: the mods off, then the mods on (the higher one wins a conflict), each list under its title, then the
// buttons. A mod's options, or the log, show instead while they are open.
// A user file on the offer screen: "Mario, 12 stars, saved 2026-11-12" (Save.OfferSummary, the local date of its
// last save), "Mario, 12 stars" when that is not known (Save.OfferSummaryUndated), or Save.OfferEmpty.
std::string offer_file_words(const galaxy::mods::OfferFile& file, const std::string& asker) {
    if (!file.exists) return galaxy::modlog::row_words("Save.OfferEmpty", asker, {});
    const std::string character = galaxy::modlog::row_words(file.luigi ? "Save.Luigi" : "Save.Mario", asker, {});
    std::tm local{};
    const std::time_t time = static_cast<std::time_t>(file.saved);
#if defined(_WIN32)
    const bool dated = file.saved > 0 && localtime_s(&local, &time) == 0;
#else
    const bool dated = file.saved > 0 && localtime_r(&time, &local) != nullptr;
#endif
    if (!dated) {
        return galaxy::modlog::row_words("Save.OfferSummaryUndated", asker,
                                         {{"character", character}, {"stars", std::to_string(file.stars)}});
    }
    char date[24];
    std::snprintf(date, sizeof(date), "%04d-%02d-%02d", local.tm_year + 1900, local.tm_mon + 1, local.tm_mday);
    return galaxy::modlog::row_words("Save.OfferSummary", asker,
                                     {{"character", character}, {"stars", std::to_string(file.stars)}, {"date", date}});
}

// mods.install's screen (services/mods.md 9): who asks, the file's name (never its path), and the answers; the line
// under the buttons says an installed mod starts at the next start (J-SM2). With s_ask_mutex held.
std::vector<SettingsRow> install_page_locked() {
    const InstallAsk& ask = *s_install_ask;
    std::vector<SettingsRow> rows;
    SettingsRow who{galaxy::modlog::row_words("Mods.InstallAsks", ask.asker, {}), {}, nullptr, {}, true};
    who.names = 1u;
    rows.push_back(std::move(who));
    SettingsRow file{"FILE", galaxy::path_text(ask.file.filename()), nullptr, {}};
    file.names = 2u;
    rows.push_back(std::move(file));
    // An installed mod of the file's id at an older version: the file updates it (UPDATE, and both versions under the
    // buttons). The same or a newer one installed: the import answers LUMA_E_EXISTS.
    const bool update = !ask.peek.installed.empty() && !ask.peek.version.empty() &&
                        galaxy::luma::compare_versions(ask.peek.version, ask.peek.installed) > 0;
    SettingsRow buttons = button_row(
        {}, {update ? "UPDATE" : "INSTALL", "NOT NOW", "DON'T ASK AGAIN"},
        [](RenderConfig&, unsigned button) {
            if (button == 0u) {
                std::filesystem::path file;
                {
                    const std::lock_guard<std::mutex> lock(s_ask_mutex);
                    if (!s_install_ask || s_install_ask->importing) return;
                    s_install_ask->importing = true;
                    file = s_install_ask->file;
                }
                if (!run_mod_imports({file})) {
                    const std::lock_guard<std::mutex> lock(s_ask_mutex);
                    if (s_install_ask && s_install_ask->importing) answer_install_locked(LUMA_E_BUSY);
                }
                return;
            }
            std::string asker;
            {
                const std::lock_guard<std::mutex> lock(s_ask_mutex);
                if (!s_install_ask || s_install_ask->importing) return;
                asker = s_install_ask->asker;
            }
            if (button == 2u) {
                settle_settings_apply(true);  // an Apply being written has the same file
                InstallAnswerPart never(asker);
                if (!ui::SettingsTransaction::apply_alone(never, render_config_file().parent_path())) {
                    show_controls_message("COULD NOT SAVE THE SETTINGS. YOUR PREVIOUS SETTINGS WERE KEPT");
                }
            }
            const std::lock_guard<std::mutex> lock(s_ask_mutex);
            if (s_install_ask && !s_install_ask->importing) answer_install_locked(LUMA_E_DENIED);
        },
        galaxy::modlog::row_words("Mods.InstallStartsNext", ask.asker, {}));
    buttons.names |= 4u;
    rows.push_back(std::move(buttons));
    if (update) {
        SettingsRow versions{galaxy::modlog::row_words("Mods.InstallUpdates", ask.asker,
                                                       {{"old", mods_ui_text(ask.peek.installed, 24u)},
                                                        {"new", mods_ui_text(ask.peek.version, 24u)}}),
                             {}, nullptr, {}, true};
        versions.names = 1u;
        rows.push_back(std::move(versions));
    }
    return rows;
}

// save.game's offer screen (services/save.md 8): the offered file, then the six to pick from, then the confirm for the
// one picked. With s_ask_mutex held.
std::vector<SettingsRow> offer_page_locked() {
    const OfferAsk& ask = *s_offer_ask;
    std::vector<SettingsRow> rows;
    SettingsRow title{galaxy::modlog::row_words("Save.OfferTitle", ask.asker, {}), {}, nullptr, {}, true};
    title.names = 1u;
    rows.push_back(std::move(title));
    SettingsRow offered{offer_file_words(ask.facts.offered, ask.asker), {}, nullptr, {}, true};
    offered.names = 1u;
    rows.push_back(std::move(offered));
    if (ask.picked == 0u) {
        SettingsRow pick{galaxy::modlog::row_words("Save.OfferPick", ask.asker, {}), {}, nullptr, {}, true};
        pick.names = 1u;
        rows.push_back(std::move(pick));
        for (std::uint32_t n = 1u; n <= 6u; ++n) {
            const galaxy::mods::OfferFile& file = ask.facts.files[n - 1u];
            std::string label = galaxy::modlog::row_words("Save.OfferFile", ask.asker, {{"file", std::to_string(n)}}) + ": ";
            if (file.in_play) label += galaxy::modlog::row_words("Save.OfferInPlay", ask.asker, {}) + ", ";
            label += offer_file_words(file, ask.asker);
            SettingsRow row = button_row(std::move(label), {file.in_play ? "-PICK" : "PICK"},
                                         [n](RenderConfig&, unsigned) {
                                             const std::lock_guard<std::mutex> lock(s_ask_mutex);
                                             if (!s_offer_ask || s_offer_ask->facts.files[n - 1u].in_play) return;
                                             s_offer_ask->picked = n;
                                             // The confirm's buttons (title, file, question, buttons).
                                             s_native_settings_row.store(3u, std::memory_order_relaxed);
                                             s_native_settings_button_row.store(~0u, std::memory_order_relaxed);
                                         },
                                         {});
            row.names |= 1u;
            rows.push_back(std::move(row));
        }
        return rows;
    }
    SettingsRow confirm{galaxy::modlog::row_words("Save.OfferConfirm", ask.asker, {{"file", std::to_string(ask.picked)}}),
                        {}, nullptr, {}, true};
    confirm.names = 1u;
    rows.push_back(std::move(confirm));
    SettingsRow buttons = button_row(
        {}, {"REPLACE", "KEEP"},
        [](RenderConfig&, unsigned button) {
            const std::lock_guard<std::mutex> lock(s_ask_mutex);
            if (!s_offer_ask || s_offer_ask->picked == 0u) return;
            const std::uint32_t picked = s_offer_ask->picked;
            if (button == 0u) {
                answer_offer_locked(LUMA_OK, picked);
                return;
            }
            // KEEP: back to the files, on the one picked (title, file, heading, then files 1-6).
            s_offer_ask->picked = 0u;
            s_native_settings_row.store(2u + picked, std::memory_order_relaxed);
            s_native_settings_button_row.store(~0u, std::memory_order_relaxed);
        },
        galaxy::modlog::row_words("Save.OfferKept", ask.asker, {}));
    buttons.names |= 4u;
    rows.push_back(std::move(buttons));
    return rows;
}

// request_host's screen (services/net.md): who asks, the server as it will be contacted, the mod's reason marked as
// the mod's words, then ALLOW / NOT NOW. With s_ask_mutex held.
std::vector<SettingsRow> host_page_locked() {
    const HostAsk& ask = *s_host_ask;
    std::vector<SettingsRow> rows;
    SettingsRow who{galaxy::modlog::row_words("Mods.HostAsks", ask.asker, {}), {}, nullptr, {}, true};
    who.names = 1u;
    rows.push_back(std::move(who));
    SettingsRow server{"SERVER", ask.host, nullptr, {}};
    server.names = 2u;
    rows.push_back(std::move(server));
    SettingsRow why{galaxy::modlog::row_words("Consent.Why", ask.asker, {}) + " \u201C" + mods_ui_text(ask.why, 200u) +
                        "\u201D",
                    {}, nullptr, {}, true};
    why.names = 1u;
    rows.push_back(std::move(why));
    SettingsRow buttons = button_row(
        {}, {"ALLOW", "NOT NOW"},
        [](RenderConfig&, unsigned button) {
            std::string asker;
            std::string host;
            {
                const std::lock_guard<std::mutex> lock(s_ask_mutex);
                if (!s_host_ask) return;
                asker = s_host_ask->asker;
                host = s_host_ask->host;
            }
            if (button == 0u) {
                settle_settings_apply(true);  // an Apply being written has the same file
                HostAnswerPart allow(asker, host);
                if (!ui::SettingsTransaction::apply_alone(allow, render_config_file().parent_path())) {
                    show_controls_message("COULD NOT SAVE THE SETTINGS. YOUR PREVIOUS SETTINGS WERE KEPT");
                }
            }
            const std::lock_guard<std::mutex> lock(s_ask_mutex);
            answer_host_locked(button == 0u ? LUMA_OK : LUMA_E_DENIED);
        },
        galaxy::modlog::row_words("Mods.HostAsksSeen", ask.asker, {}));
    buttons.names |= 4u;
    rows.push_back(std::move(buttons));
    if (std::exchange(s_host_ask->focus, false)) {  // as the consent question
        s_native_settings_row.store(static_cast<unsigned>(rows.size() - 1u), std::memory_order_relaxed);
        select_settings_button(1u);
    }
    return rows;
}

// A one-click link's screen: where the file comes from and its name, then INSTALL / NOT NOW; while it downloads, how much of
// it is there, and CANCEL. With s_ask_mutex held.
std::vector<SettingsRow> link_page_locked() {
    LinkAsk& ask = *s_link_ask;
    std::vector<SettingsRow> rows;
    SettingsRow who{ask.fetching ? std::string("DOWNLOADING") : galaxy::modlog::row_words("Mods.LinkAsks", {}, {}), {}, nullptr, {}, true};
    if (!ask.fetching) who.names = 1u;
    rows.push_back(std::move(who));
    SettingsRow server{"SERVER", ask.link.host, nullptr, {}};
    server.names = 2u;
    rows.push_back(std::move(server));
    SettingsRow file{"FILE", mods_ui_text(ask.link.file, 120u), nullptr, {}};
    file.names = 2u;
    rows.push_back(std::move(file));
    if (ask.fetching) {
        char size[32];
        std::snprintf(size, sizeof(size), "%.1f MB", static_cast<double>(s_link_bytes.load(std::memory_order_relaxed)) / 1048576.0);
        SettingsRow so_far{"DOWNLOADED", size, nullptr, {}};
        so_far.names = 2u;
        rows.push_back(std::move(so_far));
        rows.push_back(button_row({}, {"CANCEL"}, [](RenderConfig&, unsigned) { s_link_cancel.store(true, std::memory_order_release); }, {}));
    } else {
        SettingsRow buttons = button_row(
            {}, {"INSTALL", "NOT NOW"},
            [](RenderConfig&, unsigned button) {
                if (button == 0u) {
                    allow_link();
                    return;
                }
                const std::lock_guard<std::mutex> lock(s_ask_mutex);
                if (s_link_ask && !s_link_ask->fetching) s_link_ask.reset();
            },
            galaxy::modlog::row_words("Mods.LinkAsksSeen", {}, {}));
        buttons.names |= 4u;
        rows.push_back(std::move(buttons));
    }
    if (std::exchange(ask.focus, false)) {
        s_native_settings_row.store(static_cast<unsigned>(rows.size() - 1u), std::memory_order_relaxed);
        select_settings_button(ask.fetching ? 0u : 1u);
    }
    return rows;
}

// APPLY AND RESTART: the proposal written as the player's list, the lists in memory made it too (a write of them later
// keeps it), and Nebula started again. Not written: the list is as it was, and the asker hears it.
void apply_stack_ask() {
    galaxy::mods::StackPlan plan;
    std::vector<galaxy::mods::ModInfo> now;
    bool restore = true;
    {
        const std::lock_guard<std::mutex> lock(s_ask_mutex);
        if (!s_stack_ask) return;
        plan = s_stack_ask->plan;
        now = s_stack_ask->now;
        restore = s_stack_ask->restore;
    }
    settle_settings_apply(true);  // an Apply being written has the same file
    bool written = false;
    {
        const std::lock_guard<std::mutex> lock(s_mods_mutex);
        written = galaxy::mods::apply_stack(plan, now, restore);
        if (written) {
            s_mods_base.list = plan.list;
            s_mods = plan.list;
        }
    }
    {
        const std::lock_guard<std::mutex> lock(s_ask_mutex);
        answer_stack_locked(written ? LUMA_OK : LUMA_E_IO);
    }
    if (!written) {
        show_controls_message("COULD NOT SAVE THE SETTINGS. YOUR PREVIOUS SETTINGS WERE KEPT");
    } else if (!host_window::restart_game(host_window::Restart::Start)) {
        show_controls_message("COULD NOT RESTART");
    }
}

// mods.install 1.1's screen: who asks, each change, the restore switch and the answers. With s_ask_mutex held.
std::vector<SettingsRow> stack_page_locked() {
    const StackAsk& ask = *s_stack_ask;
    std::vector<SettingsRow> rows;
    SettingsRow who{galaxy::modlog::row_words("Mods.StackAsks", ask.asker, {}), {}, nullptr, {}, true};
    who.names = 1u;
    rows.push_back(std::move(who));
    for (const galaxy::mods::StackChange& change : ask.plan.changes) {
        using Kind = galaxy::mods::StackChange::Kind;
        const char* const what = change.kind == Kind::kOn     ? "TURN ON"
                                 : change.kind == Kind::kOff  ? "TURN OFF"
                                 : change.kind == Kind::kMove ? "MOVE"
                                                              : "NOT INSTALLED";
        SettingsRow row{mods_ui_text(change.name, kOptionNameRoom), what, nullptr, {}};
        row.names = 1u;
        rows.push_back(std::move(row));
    }
    SettingsRow restore{"BRING MY LIST BACK AFTER", ask.restore ? "ON" : "OFF",
                        [](RenderConfig&, int delta) {
                            if (delta == 0) return;
                            const std::lock_guard<std::mutex> lock(s_ask_mutex);
                            if (s_stack_ask) s_stack_ask->restore = !s_stack_ask->restore;
                        },
                        galaxy::modlog::row_words("Mods.StackRestore", ask.asker, {})};
    rows.push_back(std::move(restore));
    SettingsRow buttons = button_row(
        {}, {"APPLY AND RESTART", "NOT NOW", "DON'T ASK AGAIN"},
        [](RenderConfig&, unsigned button) {
            if (button == 0u) {
                apply_stack_ask();
                return;
            }
            std::string asker;
            {
                const std::lock_guard<std::mutex> lock(s_ask_mutex);
                if (!s_stack_ask) return;
                asker = s_stack_ask->asker;
            }
            if (button == 2u) {
                settle_settings_apply(true);
                InstallAnswerPart never(asker);
                if (!ui::SettingsTransaction::apply_alone(never, render_config_file().parent_path())) {
                    show_controls_message("COULD NOT SAVE THE SETTINGS. YOUR PREVIOUS SETTINGS WERE KEPT");
                }
            }
            const std::lock_guard<std::mutex> lock(s_ask_mutex);
            answer_stack_locked(LUMA_E_DENIED);
        },
        galaxy::modlog::row_words("Mods.StackKept", ask.asker, {}));
    buttons.names |= 4u;
    rows.push_back(std::move(buttons));
    if (std::exchange(s_stack_ask->focus, false)) {  // as the consent question
        s_native_settings_row.store(static_cast<unsigned>(rows.size() - 1u), std::memory_order_relaxed);
        select_settings_button(1u);
    }
    return rows;
}

// ---- The hooks the services call (galaxy/mod_screens.h) ----

bool screens_screen_up() {
    if (s_import_page_open.load(std::memory_order_acquire) || s_mod_import_busy.load(std::memory_order_acquire) ||
        s_mod_dialog_open.load(std::memory_order_acquire)) {
        return true;
    }
    {
        const std::lock_guard<std::mutex> lock(s_ask_mutex);
        if (s_install_ask || s_offer_ask || s_host_ask || s_stack_ask || s_link_ask) return true;
    }
    const std::lock_guard<std::mutex> lock(s_mods_mutex);
    const bool on_mods = s_native_settings_visible.load(std::memory_order_relaxed) &&
                         s_native_settings_tab.load(std::memory_order_relaxed) % kNativeSettingsTabCount == kModsTab;
    return s_consent_open || ((s_crash_showing || !s_common.empty()) && on_mods);
}

ui::SettingsScreen mods_screen() {
    using Screen = ui::SettingsScreen;
    if (s_native_settings_tab.load(std::memory_order_relaxed) % kNativeSettingsTabCount != kModsTab) return Screen::None;
    {
        const std::lock_guard<std::mutex> lock(s_ask_mutex);
        if (s_offer_ask) return Screen::ModOffer;
        if (s_host_ask) return Screen::ModInstall;  // the same kind of question: ALLOW or NOT NOW
        if (s_stack_ask) return Screen::ModStack;
        if (s_install_ask && !s_install_ask->importing) return Screen::ModInstall;
        if (link_ask_shows_locked()) return s_link_ask->fetching ? Screen::ModFetch : Screen::ModLink;
    }
    if (s_import_page_open.load(std::memory_order_acquire)) return Screen::ModImportResult;
    {
        const std::lock_guard<std::mutex> lock(s_mods_mutex);
        if (s_crash_showing) return Screen::ModCrash;
        if (!s_common.empty()) return Screen::ModCommon;
        if (s_consent_open) return Screen::ModConsent;
        if (s_mod_log_open) return Screen::ModLog;
        if (!s_mod_options.empty()) return s_mod_settings_only && !s_mod_mii ? Screen::ModSettings : Screen::ModPage;
    }
    if (s_mod_import_busy.load(std::memory_order_acquire) || s_mod_dialog_open.load(std::memory_order_acquire)) {
        return Screen::ModImporting;
    }
    return Screen::None;
}

// The window over the page, the first of them as they take the keys.
ui::SettingsWindow settings_window() {
    using Window = ui::SettingsWindow;
    if (s_settings_leave_asking) return Window::Leave;
    if (s_joycon_pairing) return Window::JoyCon;
    if (galaxy::host::touch_arranging()) return Window::Arrange;
    if (settings_display_confirming()) return Window::KeepDisplay;
    if (restart_asking()) return Window::Restart;
    if (vendor_prompting()) return Window::Vendor;
    if (mod_question_up() || s_retro_phone.load(std::memory_order_acquire)) return Window::ModQuestion;
    if (ui::benchmark_menu::up()) return Window::Benchmark;
    if (ui::hdr_calibration::up()) return Window::Calibration;
    if (controls_capturing()) return Window::Capture;
    if (s_text_editing.load(std::memory_order_acquire)) return Window::Text;
    return Window::None;
}

ui::SettingsFlow settings_flow() {
    ui::SettingsFlow flow;
    flow.window = settings_window();
    flow.screen = saves_import_asking()       ? ui::SettingsScreen::SaveAsk
                  : saves_import_holds_menu() ? ui::SettingsScreen::SaveWriting
                                              : mods_screen();
    flow.row_buttons = flow.screen != ui::SettingsScreen::None && selected_settings_buttons() != 0u;
    return flow;
}

bool settings_window_up() {
    return settings_window() != ui::SettingsWindow::None;
}

bool settings_subflow_locked() {
    return ui::settings_locked(settings_flow());
}

// A screen's safe no (settings_key_route's Cancel): nothing chosen, nothing changed.
void cancel_screen(ui::SettingsScreen screen) {
    switch (screen) {
    case ui::SettingsScreen::ModOffer:
    case ui::SettingsScreen::ModStack:
    case ui::SettingsScreen::ModLink:
    case ui::SettingsScreen::ModFetch:
    case ui::SettingsScreen::ModInstall: deny_asks(); break;
    case ui::SettingsScreen::ModCrash: answer_crash(CrashAnswer::Closed); break;
    case ui::SettingsScreen::ModCommon: answer_common(CommonAnswer::Closed); break;
    case ui::SettingsScreen::ModConsent: answer_consent(ConsentAnswer::NotNow); break;
    case ui::SettingsScreen::SaveAsk: cancel_saves_import(); break;
    default: break;
    }
}

// A key as settings_key_route names it; Count for one it does not name (it does nothing on a screen).
ui::SettingsKey settings_key_of(std::uintptr_t key, bool accept) {
    using Key = ui::SettingsKey;
    if (accept) return Key::Accept;
    switch (key) {
    case VK_F1: return Key::F1;
    case VK_TAB: return Key::Tab;
    case VK_PRIOR: return Key::PageBack;
    case VK_NEXT: return Key::PageOn;
    case VK_RETURN: return Key::Enter;
    case VK_BACK: return Key::Backspace;
    case VK_ESCAPE: return Key::Escape;
    case VK_SPACE: return Key::Space;
    case VK_UP: return Key::Up;
    case VK_DOWN: return Key::Down;
    case VK_LEFT: return Key::Left;
    case VK_RIGHT: return Key::Right;
    default: return Key::Count;
    }
}

// The view's lock and changes waiting, and for a screen of its own where it is and its footer: back (or its question's
// safe no) with Back's key, an import's result Done with Apply's, nothing while a mod or a save is being imported.
void fill_screen_view(NativeSettingsView& view) {
    static_assert(static_cast<unsigned>(ui::SettingsFooter::Page) == static_cast<unsigned>(NativeSettingsFooter::Page) &&
                  static_cast<unsigned>(ui::SettingsFooter::Done) == static_cast<unsigned>(NativeSettingsFooter::Done) &&
                  static_cast<unsigned>(ui::SettingsFooter::Back) == static_cast<unsigned>(NativeSettingsFooter::Back) &&
                  static_cast<unsigned>(ui::SettingsFooter::None) == static_cast<unsigned>(NativeSettingsFooter::None));
    const ui::SettingsFlow flow = settings_flow();
    view.locked = ui::settings_locked(flow);
    view.pending = pending_settings_changes() != 0u;
    const ui::SettingsScreenLook look = ui::settings_screen_look(flow.screen);
    for (std::size_t i = 0; i < look.crumb_count; ++i) view.crumbs.emplace_back(look.crumbs[i]);
    view.footer = static_cast<NativeSettingsFooter>(look.footer);
    view.footer_word = look.footer_word;
    if (!look.named) return;
    // The screen's name: the mod it is about (or that asks).
    std::string id;
    {
        const std::lock_guard<std::mutex> lock(s_ask_mutex);
        if (flow.screen == ui::SettingsScreen::ModOffer && s_offer_ask) id = s_offer_ask->asker;
        if (flow.screen == ui::SettingsScreen::ModInstall && s_install_ask) id = s_install_ask->asker;
        if (flow.screen == ui::SettingsScreen::ModInstall && s_host_ask) id = s_host_ask->asker;
        if (flow.screen == ui::SettingsScreen::ModStack && s_stack_ask) id = s_stack_ask->asker;
    }
    std::string name;
    {
        const std::lock_guard<std::mutex> lock(s_mods_mutex);
        if (flow.screen == ui::SettingsScreen::ModCommon) id = s_common;
        if (flow.screen == ui::SettingsScreen::ModPage || flow.screen == ui::SettingsScreen::ModSettings) id = s_mod_options;
        const galaxy::mods::ModInfo* const mod =
            flow.screen == ui::SettingsScreen::ModCrash ? crashed_mod_locked() : mod_by_id_locked(id);
        name = mod != nullptr ? mod_title(*mod) : mods_ui_text(id, 40u);
    }
    view.crumbs.push_back(std::move(name));
    view.crumb_last_name = true;
    // The mod's Settings page says so after its name ("Mods » Name » Settings"), apart from its Details page.
    if (flow.screen == ui::SettingsScreen::ModPage || flow.screen == ui::SettingsScreen::ModSettings) {
        const std::lock_guard<std::mutex> lock(s_mods_mutex);
        if (s_mod_settings_only) {
            view.crumbs.push_back(s_mod_mii ? picker_title_locked() : std::string("SETTINGS"));
            view.crumb_last_name = false;
            view.crumb_name_middle = true;
        }
    }
}

// The menu on MODS over the paused game, on `row` of the request's page.
void open_request_screen(unsigned row) {
    galaxy::mods::pause_for_screen();
    host_window::open_native_settings(kModsTab);
    s_native_settings_row.store(row, std::memory_order_relaxed);
    s_native_settings_button_row.store(~0u, std::memory_order_relaxed);
}

std::int32_t screens_ask_install(const std::filesystem::path& file, std::string_view asker,
                                 std::function<void(std::int32_t)> done) {
    if (screens_screen_up()) return LUMA_E_BUSY;
    {
        const std::lock_guard<std::mutex> lock(s_ask_mutex);
        if (s_install_ask || s_offer_ask || s_host_ask || s_stack_ask || s_link_ask) return LUMA_E_BUSY;
    }
    // The file's manifest and the installed mod of its id, read before the screen shows (the import reads it again).
    galaxy::mods::ImportPeek peek = galaxy::mods::peek_import(file, galaxy::mods::mods_folder());
    {
        const std::lock_guard<std::mutex> lock(s_ask_mutex);
        if (s_install_ask || s_offer_ask || s_host_ask || s_stack_ask || s_link_ask) return LUMA_E_BUSY;
        s_install_ask = InstallAsk{file, std::string(asker), std::move(done), false, std::move(peek)};
    }
    open_request_screen(2u);  // the buttons (who, file, buttons; the versions line under them)
    return LUMA_PENDING;
}

bool screens_install_ask_allowed(std::string_view id) {
    const std::lock_guard<std::mutex> lock(s_mods_mutex);
    (void)mods_list();
    for (const galaxy::mods::ModInfo& mod : s_mods_saved) {
        if (mod.id == id) return !mod.install_ask_never;
    }
    return true;
}

std::int32_t screens_ask_offer(const galaxy::mods::OfferFacts& facts, std::string_view asker,
                               std::function<void(std::int32_t, std::uint32_t)> done) {
    if (screens_screen_up()) return LUMA_E_BUSY;
    {
        const std::lock_guard<std::mutex> lock(s_ask_mutex);
        if (s_install_ask || s_offer_ask || s_host_ask || s_stack_ask || s_link_ask) return LUMA_E_BUSY;
        s_offer_ask = OfferAsk{facts, std::string(asker), std::move(done), 0u};
    }
    open_request_screen(3u);  // file 1 (title, offered, heading, files)
    return LUMA_PENDING;
}

void screens_close_asks(std::string_view asker) {
    const std::lock_guard<std::mutex> lock(s_ask_mutex);
    if (s_install_ask && !s_install_ask->importing && s_install_ask->asker == asker) s_install_ask.reset();
    if (s_stack_ask && s_stack_ask->asker == asker) s_stack_ask.reset();
    if (s_offer_ask && s_offer_ask->asker == asker) s_offer_ask.reset();
    if (s_host_ask && s_host_ask->asker == asker) s_host_ask.reset();
}

std::int32_t screens_ask_host(std::string_view asker, std::string_view host, std::string_view why,
                              std::function<void(std::int32_t)> done) {
    if (screens_screen_up()) return LUMA_E_BUSY;
    {
        const std::lock_guard<std::mutex> lock(s_ask_mutex);
        s_host_ask = HostAsk{std::string(asker), std::string(host), std::string(why), std::move(done)};
    }
    open_request_screen(3u);  // the buttons (who, server, why, buttons)
    {
        const std::lock_guard<std::mutex> lock(s_ask_mutex);
        if (s_host_ask) s_host_ask->focus = true;  // after the screen's own reset of the selected button
    }
    return LUMA_PENDING;
}

std::int32_t screens_ask_stack(std::string_view proposal, std::string_view asker, std::function<void(std::int32_t)> done) {
    // A platform where Nebula cannot start itself again cannot take a new list in play.
    if (!host_window::can_restart()) return LUMA_E_ABSENT;
    const std::optional<std::vector<galaxy::mods::StackEntry>> entries = galaxy::mods::parse_stack(proposal);
    if (!entries) return LUMA_E_ARGUMENT;
    if (screens_screen_up()) return LUMA_E_BUSY;
    std::vector<galaxy::mods::ModInfo> now;
    {
        const std::lock_guard<std::mutex> lock(s_mods_mutex);
        (void)mods_list();
        if (!s_mods_scanned || std::any_of(s_mods_saved.begin(), s_mods_saved.end(),
                                           [](const galaxy::mods::ModInfo& mod) { return mod.choices_unread; })) {
            return LUMA_E_BUSY;  // the list is not the player's yet
        }
        now = s_mods_saved;
    }
    galaxy::mods::StackPlan plan = galaxy::mods::plan_stack(now, *entries);
    if (!plan.changes_anything()) return LUMA_E_EXISTS;
    {
        const std::lock_guard<std::mutex> lock(s_ask_mutex);
        if (s_install_ask || s_offer_ask || s_host_ask || s_stack_ask || s_link_ask) return LUMA_E_BUSY;
        s_stack_ask = StackAsk{std::string(asker), std::move(done), std::move(plan), std::move(now), true};
    }
    open_request_screen(0u);  // then to the buttons, their row known once the page is made (focus)
    {
        const std::lock_guard<std::mutex> lock(s_ask_mutex);
        if (s_stack_ask) s_stack_ask->focus = true;  // as screens_ask_host
    }
    return LUMA_PENDING;
}

const galaxy::mods::ScreenHooks kScreenHooks = {screens_screen_up, screens_ask_install, screens_install_ask_allowed,
                                                screens_ask_offer, screens_close_asks, screens_ask_host, screens_ask_stack};
// Given before main: the services ask only once mods start.
[[maybe_unused]] const bool s_screen_hooks_given = (galaxy::mods::set_screen_hooks(&kScreenHooks), true);

// The profile the list shown is. With s_mods_mutex held.
std::optional<unsigned> profile_now_locked() {
    std::string text = galaxy::mods::mod_profile_text(s_mods);
    if (text != s_profile_text) {
        s_profile_match = galaxy::mods::profile_of(s_mods_draft);
        s_profile_text = std::move(text);
    }
    return s_profile_match;
}

std::string profile_name(std::optional<unsigned> n) {
    const auto words = [](const char* row, std::vector<std::pair<std::string, std::string>> values = {}) {
        return galaxy::modlog::row_words(row, {}, values);
    };
    if (!n) return words("Mods.ProfileUnsaved");
    if (*n == galaxy::mods::kVanilla) return words("Mods.ProfileVanilla");
    if (*n == galaxy::mods::kOwnList) return words("Mods.ProfileOwn");
    return words("Mods.ProfileNumber", {{"n", std::to_string(*n)}});
}

// PROFILE's left and right: the next profile in turn (the player's own list when kept, Vanilla, then each profile by
// number), in the draft like every change of the page (S-2). A list that matches no profile is kept as the own list, so no
// choice is lost. With s_mods_mutex held.
void switch_mod_profile_locked(int delta) {
    if (delta == 0) return;
    const std::optional<unsigned> now = profile_now_locked();
    const std::vector<unsigned> profiles = galaxy::mods::mod_profiles();
    std::vector<unsigned> turn;
    if (!now || !s_mods_draft.own_list.empty() ||
        std::find(profiles.begin(), profiles.end(), galaxy::mods::kOwnList) != profiles.end()) turn.push_back(galaxy::mods::kOwnList);
    turn.push_back(galaxy::mods::kVanilla);
    for (const unsigned n : profiles) {
        if (n != galaxy::mods::kOwnList) turn.push_back(n);
    }
    const auto here = std::find(turn.begin(), turn.end(), now.value_or(galaxy::mods::kOwnList));
    const std::size_t at = here != turn.end() ? static_cast<std::size_t>(here - turn.begin()) : 0u;
    const std::size_t next = (at + (delta > 0 ? 1u : turn.size() - 1u)) % turn.size();
    s_profile_text.clear();
    if (turn[next] == now || !galaxy::mods::take_profile(s_mods_draft, turn[next])) return;
    refresh_overlaps_locked();
}

// EXPORT AS MODPACK: a list (the mods on, in its order) as a .lumas (modlog::check::export_pack), made on a thread of
// its own and offered to the system's save dialog as a modpack. Its state for the buttons' help: under
// s_mod_import_mutex.
std::atomic<bool> s_pack_export_busy{false};
std::string s_pack_export_status;

void start_pack_export_locked(const std::vector<galaxy::mods::ModInfo>& list) {
    if (!opens_on_desktop("the save dialog")) return;
    if (s_pack_export_busy.exchange(true, std::memory_order_acq_rel)) return;
    {
        const std::lock_guard<std::mutex> lock(s_mod_import_mutex);
        s_pack_export_status = "EXPORTING";
    }
    // Named after a saved profile when the list is one; else "Nebula mods" (it was the profile button's "Unsaved list":
    // MODQA-044).
    const std::optional<unsigned> profile = galaxy::mods::matching_mod_profile(list);
    const bool numbered = profile && *profile != galaxy::mods::kVanilla && *profile != galaxy::mods::kOwnList;
    std::string name = numbered ? profile_name(profile) : std::string("Nebula mods");
    std::string id = numbered ? "nebula-profile-" + std::to_string(*profile) : std::string("nebula-mods");
    std::string file = numbered ? "Nebula-Profile-" + std::to_string(*profile) + ".lumas" : std::string("Nebula-Mods.lumas");
    std::thread([mods = list, name = std::move(name), id = std::move(id), file = std::move(file),
                 run = s_writers.begin()] {
        const std::filesystem::path folder = galaxy::runtime_settings_folder() / ".export-pack";
        std::error_code error;
        std::filesystem::remove_all(folder, error);
        std::filesystem::create_directories(folder, error);
        galaxy::modlog::PackExport made;
        try {
            made = galaxy::modlog::export_pack(mods, folder / file, name, id);
        } catch (const std::exception& failure) {
            made.why = failure.what();
        }
        run->end();
        std::cerr << "[mods] export as modpack: " << galaxy::modlog::export_summary(made) << '\n';
        if (!made.ok) {
            {
                const std::lock_guard<std::mutex> lock(s_mod_import_mutex);
                s_pack_export_status = made.members == 0u && made.why == "no mod on can go in a modpack"
                                           ? "NO MOD THAT IS ON CAN GO IN A MODPACK"
                                           : "THE MODPACK COULD NOT BE EXPORTED";
            }
            std::filesystem::remove_all(folder, error);
            s_pack_export_busy.store(false, std::memory_order_release);
            return;
        }
        const bool left_out = made.left_out != 0u;
        const bool with_errors = !made.with_errors.empty();
        const char* const exported =
            with_errors && left_out ? "MODPACK EXPORTED: MODS WITH ERRORS AND MODS THAT ARE NOT LUMA FILES ARE LEFT OUT"
            : with_errors           ? "MODPACK EXPORTED: MODS WITH ERRORS ARE LEFT OUT"
            : left_out              ? "MODPACK EXPORTED: MODS THAT ARE NOT LUMA FILES ARE LEFT OUT"
                                    : "MODPACK EXPORTED";
        host_window::save_copy(folder / file, host_window::SaveKind::Modpack, [folder, exported](host_window::SaveCopy copied) {
            {
                const std::lock_guard<std::mutex> lock(s_mod_import_mutex);
                s_pack_export_status = copied == host_window::SaveCopy::Saved ? exported
                                       : copied == host_window::SaveCopy::Failed ? "THE MODPACK COULD NOT BE EXPORTED"
                                                                                 : "";
            }
            std::error_code ignored;
            std::filesystem::remove_all(folder, ignored);
            s_pack_export_busy.store(false, std::memory_order_release);
        });
    }).detach();
}

// The profile's buttons after the mods' own, in the one row of buttons under the lists (the game's MODS page draws one
// there; MODQA-006): PROFILE with the profile in use, which a press moves on to the next (the player's own list when kept,
// Vanilla, each saved profile, round again), then SAVE AS PROFILE, DELETE PROFILE and EXPORT AS MODPACK. An export's
// progress is the row's line while it has one. With s_mods_mutex held.
void add_profile_buttons_locked(SettingsRow& row) {
    const std::optional<unsigned> now = profile_now_locked();
    const bool deletable = now && *now != galaxy::mods::kVanilla;
    const auto first = static_cast<unsigned>(row.buttons.size());
    row.buttons.push_back("PROFILE: " + profile_name(now));
    row.buttons.push_back("SAVE AS PROFILE");
    row.buttons.push_back(std::string(deletable ? "" : "-") + "DELETE PROFILE");
    row.buttons.push_back(std::string(s_pack_export_busy.load(std::memory_order_acquire) ? "-" : "") + "EXPORT AS MODPACK");
    // The menu draws a row's buttons from its value, their words with '|' between them (button_row): these four were
    // in `buttons` alone, so the game drew the mods' seven and none of these (MODQA-006).
    for (std::size_t b = first; b < row.buttons.size(); ++b) row.value += (row.value.empty() ? "" : "|") + row.buttons[b];
    {
        const std::lock_guard<std::mutex> import_lock(s_mod_import_mutex);
        if (!s_pack_export_status.empty()) row.help = s_pack_export_status;
    }
    row.press = [own = std::move(row.press), first](RenderConfig& config, unsigned button) {
        if (button < first) {
            if (own) own(config, button);
            return;
        }
        const std::lock_guard<std::mutex> lock(s_mods_mutex);
        if (button == first) {
            switch_mod_profile_locked(1);
            return;
        }
        if (button == first + 3u) {
            // The list as shown, its changes applied or not: with one to apply the press only showed a message the line
            // under the page held a moment (MODQA-044).
            start_pack_export_locked(s_mods);
            return;
        }
        s_profile_text.clear();
        if (button == first + 1u) {
            const unsigned saved = galaxy::mods::save_mod_profile(s_mods);  // the list as shown
            // Said with its name: the status line has it a few seconds (it was blank).
            show_controls_message(saved == 0u ? std::string("NO ROOM FOR ANOTHER PROFILE") : "SAVED AS: " + profile_name(saved));
        } else if (const std::optional<unsigned> shown = profile_now_locked(); shown && *shown != galaxy::mods::kVanilla) {
            s_profile_delete_ask = *shown;  // mod_question_key deletes it once the player says yes
        }
    };
}

// The lines over the lists that name who listens or watches now, as many as the page last had (s_mods_mutex).
unsigned s_device_rows = 0;

// A line for each microphone and camera a mod has open. One that comes or goes while the lists show moves the rows under
// the player's selection, which stays on the row it was on.
void device_rows_locked(std::vector<SettingsRow>& rows, const std::vector<galaxy::mods::ModInfo>& mods) {
    const unsigned above = static_cast<unsigned>(rows.size());
    for (const galaxy::luma_capture::DeviceInUse& device : galaxy::luma_capture::devices_in_use()) {
        const auto mod = std::find_if(mods.begin(), mods.end(), [&](const galaxy::mods::ModInfo& m) { return m.id == device.mod && m.enabled; });
        SettingsRow line{galaxy::modlog::row_words(device.camera ? "Mods.UsesCamera" : "Mods.UsesMicrophone", device.mod,
                                                   {{"mod", mod == mods.end() ? mods_ui_text(device.mod, 40u) : mod_title(*mod)}}),
                         {}, nullptr, {}, true};
        line.names = 1u;
        rows.push_back(std::move(line));
    }
    const unsigned now = static_cast<unsigned>(rows.size()) - above;
    const unsigned before = std::exchange(s_device_rows, now);
    const unsigned at = s_native_settings_row.load(std::memory_order_relaxed);
    if (now != before && at >= above + before && s_native_settings_tab.load(std::memory_order_relaxed) % kNativeSettingsTabCount == kModsTab) {
        s_native_settings_row.store(at - before + now, std::memory_order_relaxed);
    }
    if (now != 0u) modscreen_facts_locked("nebula", "devices", rows.data() + above, now);
}

std::vector<SettingsRow> mods_page_rows(const RenderConfig&) {
    std::vector<SettingsRow> rows;
    const std::lock_guard<std::mutex> lock(s_mods_mutex);
    std::vector<galaxy::mods::ModInfo>& mods = mods_list();
    // A mod that is on with code the player hasn't been asked about (imported, or put in the folder: on from the
    // start): the question comes as the page shows, before anything is drafted.
    if (s_native_settings_visible.load(std::memory_order_relaxed) &&
        s_native_settings_tab.load(std::memory_order_relaxed) % kNativeSettingsTabCount == kModsTab && !restart_asking() &&
        mods_draft_changes_locked() == 0u && !request_screen_up() && first_code_to_allow_locked() != nullptr) {
        open_consent_locked();
    }
    // The packs' categories, once the game's textures are sorted.
    for (galaxy::mods::ModInfo& mod : mods) {
        (void)galaxy::mods::update_pack_categories(mod);
    }
    // A mod's request first (services/mods.md 9, services/save.md 8): the game waits on the player's answer.
    {
        const std::lock_guard<std::mutex> ask_lock(s_ask_mutex);
        if (s_offer_ask) {
            rows = offer_page_locked();
            modscreen_facts_locked(s_offer_ask->asker, "offer", rows.data(), rows.size());
            return rows;
        }
        if (s_host_ask) {
            rows = host_page_locked();
            modscreen_facts_locked(s_host_ask->asker, "host", rows.data(), rows.size());
            return rows;
        }
        if (s_stack_ask) {
            rows = stack_page_locked();
            modscreen_facts_locked(s_stack_ask->asker, "stack", rows.data(), rows.size());
            return rows;
        }
        if (s_install_ask && !s_install_ask->importing) {
            rows = install_page_locked();
            modscreen_facts_locked(s_install_ask->asker, "install", rows.data(), rows.size());
            return rows;
        }
        if (link_ask_shows_locked()) {
            const bool fetching = s_link_ask->fetching;
            rows = link_page_locked();
            modscreen_facts_locked("link", fetching ? "download" : "link", rows.data(), rows.size());
            return rows;
        }
    }
    // An import's result first: a mod it added that runs code is asked about after it.
    if (s_import_page_open.load(std::memory_order_acquire)) {
        return import_page();
    }
    // The crash question, as the lists would first show (nothing drafted, no mod's page open): before the consent
    // question, which the crashed mod's answer may change.
    s_crash_showing = false;
    if (!s_crash_asked && !s_mod_log_open && s_mod_options.empty() && mods_draft_changes_locked() == 0u) {
        if (const galaxy::mods::ModInfo* crashed = crashed_mod_locked()) {
            s_crash_showing = true;
            return crash_page(*crashed);
        }
    }
    // The common-place question, as the crash question is shown (after it).
    s_common.clear();
    if (!s_mod_log_open && s_mod_options.empty() && mods_draft_changes_locked() == 0u) {
        galaxy::modlog::FaultsUnder under;
        if (const galaxy::mods::ModInfo* library = common_place_locked(&under)) {
            s_common = library->id;
            return common_page(*library, under);
        }
    }
    if (s_consent_open) {
        if (const std::vector<galaxy::mods::ModInfo*> asked = consent_group_locked(); !asked.empty()) return consent_page(asked);
        s_consent_open = false;  // answered elsewhere (turned off, removed)
    }
    if (s_mod_log_open) {
        return log_page(mods);
    }
    const auto open = std::find_if(mods.begin(), mods.end(), [](const galaxy::mods::ModInfo& m) { return m.id == s_mod_options; });
    if (open != mods.end()) {
        return mod_page(static_cast<std::size_t>(open - mods.begin()));
    }
    s_mod_options.clear();
    s_mod_about.reset();
    s_mod_remove_ask.clear();
    for (auto it = s_modscreen_shown.begin(); it != s_modscreen_shown.end();) {
        it = it->first.compare(0u, 5u, "page:") == 0 ? s_modscreen_shown.erase(it) : std::next(it);
    }
    // A safe start says so over both lists: every mod is off for this start, and why. The lists keep the player's
    // choices for the next start; the log has the notice too.
    if (const galaxy::mods::SafeStart safe = galaxy::mods::safe_start(); safe != galaxy::mods::SafeStart::kNo) {
        rows.push_back(SettingsRow{safe_start_notice(safe), {}, nullptr, {}, true});
        modscreen_facts_locked("nebula", "list", &rows.back(), 1u);
    } else if (const galaxy::mods::ModInfo* crashed = crashed_mod_locked()) {
        // The mod the last run's crash named is off for this start (off until turned on when it crashed at two of
        // its starts running and is still off).
        const bool twice = galaxy::mods::crashed_mod().twice && !crashed->enabled;
        SettingsRow notice{galaxy::modlog::row_words(twice ? "Mods.CrashedTwice" : "Mods.Crashed", crashed->id,
                                                     {{"mod", mod_title(*crashed)}}),
                           {}, nullptr, {}, true};
        notice.names = 1u;
        rows.push_back(std::move(notice));
        modscreen_facts_locked("nebula", "list", &rows.back(), 1u);
    }
    device_rows_locked(rows, mods);
    SettingsRow off{"DISABLED", {}, nullptr, {}, true};
    off.list = 1u;
    rows.push_back(std::move(off));
    // A library that comes with the game is part of it, not listed (galaxy::mods::built_in).
    const ModRowFacts row_facts = mod_row_facts(mods);
    for (const galaxy::mods::ModInfo& mod : mods) {
        if (!mod.enabled && !galaxy::mods::built_in(mod)) rows.push_back(mod_row(mod, row_facts));
    }
    SettingsRow on{"ENABLED (TOP HAS PRIORITY)", {}, nullptr, {}, true};
    on.list = 2u;
    rows.push_back(std::move(on));
    for (const galaxy::mods::ModInfo& mod : mods) {
        if (mod.enabled && !galaxy::mods::built_in(mod)) rows.push_back(mod_row(mod, row_facts));
    }
    for (const SettingsRow& row : rows) {
        if (row.list != 0u && !row.heading && row.key.compare(0u, 4u, "mod:") == 0) {
            modscreen_facts_locked(row.key.substr(4u), "list", &row, 1u);
        }
    }
    // The mod shown selected is the one the buttons act on, from the moment the page opens.
    const unsigned selected = s_native_settings_row.load(std::memory_order_relaxed);
    if (selected < rows.size() && rows[selected].list != 0u && !rows[selected].heading) {
        s_mod_focus = rows[selected].key.substr(4u);
    }
    SettingsRow buttons = mods_buttons_row();
    add_profile_buttons_locked(buttons);
    rows.push_back(std::move(buttons));
    // The page shows something to act on selected (MODQA-006): a title or a line over the lists selected (the page just
    // opened, an import's page closed, the rows moved under the selection) gives way to the first mod, else the buttons.
    if (s_native_settings_tab.load(std::memory_order_relaxed) % kNativeSettingsTabCount == kModsTab) {
        const unsigned at = s_native_settings_row.load(std::memory_order_relaxed);
        if (at >= rows.size() || rows[at].heading || (rows[at].list == 0u && rows[at].buttons.empty())) {
            unsigned pick = static_cast<unsigned>(rows.size() - 1u);
            for (unsigned r = 0; r < rows.size(); ++r) {
                if (rows[r].list != 0u && !rows[r].heading) {
                    pick = r;
                    break;
                }
            }
            s_native_settings_row.store(pick, std::memory_order_relaxed);
            s_native_settings_button_row.store(~0u, std::memory_order_relaxed);
            if (rows[pick].list != 0u) s_mod_focus = rows[pick].key.substr(4u);
        }
    }
    return rows;
}

std::vector<SettingsRow> mods_page(const RenderConfig& render) {
    // Facts only for what is on screen: the menu open on this tab, in a harness run.
    s_modscreen_wanted.store(s_native_settings_visible.load(std::memory_order_relaxed) &&
                                 s_native_settings_tab.load(std::memory_order_relaxed) % kNativeSettingsTabCount ==
                                     kModsTab &&
                                 galaxy::modlog::facts_wanted(),
                             std::memory_order_relaxed);
    std::vector<SettingsRow> rows = mods_page_rows(render);
    std::vector<std::pair<std::string, std::string>> facts;
    {
        const std::lock_guard<std::mutex> lock(s_mods_mutex);
        facts.swap(s_modscreen_pending);
    }
    for (const auto& [key, json] : facts) galaxy::modlog::fact(key, json);
    return rows;
}

// Back from an import's result to the lists, on the first mod it added, else the buttons.
void close_import_page(const RenderConfig& render) {
    std::string id;
    {
        const std::lock_guard<std::mutex> lock(s_mod_import_mutex);
        for (const ImportOutcome& o : s_import_outcomes) {
            if (!o.id.empty() && o.outcome != "ALREADY IN YOUR MODS") {
                id = o.id;
                break;
            }
        }
    }
    s_import_page_open.store(false, std::memory_order_release);
    if (!s_mod_import_busy.load(std::memory_order_acquire)) drop_link_file();
    select_mods_row(render, id.empty() ? std::string("buttons") : "mod:" + id);
}

// Back from a mod's options, or the log, to the lists, on that mod or the LOG button.
void close_mod_options(const RenderConfig& render) {
    end_text_edit(false);
    {
        // The Mii picker: back to the settings page, on the option's row.
        std::string key;
        {
            const std::lock_guard<std::mutex> lock(s_mods_mutex);
            if (s_mod_mii) key = s_mod_mii->second;
            s_mod_mii.reset();
        }
        if (!key.empty()) {
            select_mods_row(render, "option:" + key);
            return;
        }
    }
    std::string id;
    bool log = false;
    {
        // A member's page opened from a pack's CONTENTS: back to the page it was opened from, on that member's row.
        std::string back;
        {
            const std::lock_guard<std::mutex> lock(s_mods_mutex);
            while (!s_mod_log_open && !s_mod_options_back.empty() && back.empty()) {
                std::string last = std::move(s_mod_options_back.back());
                s_mod_options_back.pop_back();
                if (mod_by_id_locked(last) != nullptr) back = std::move(last);
            }
            if (!back.empty()) {
                id.swap(s_mod_options);
                s_mod_options = back;
            }
        }
        if (!back.empty()) {
            select_mods_row(render, "contents:" + id);
            return;
        }
    }
    {
        const std::lock_guard<std::mutex> lock(s_mods_mutex);
        id.swap(s_mod_options);
        log = s_mod_log_open;
        s_mod_log_open = false;
    }
    if (!log) {
        select_mods_row(render, "mod:" + id);
        return;
    }
    select_mods_row(render, "buttons");
#if defined(__ANDROID__)
    select_settings_button(3u);  // the LOG button among the four shown (mods_buttons_row)
#elif defined(__APPLE__) && TARGET_OS_IPHONE
    select_settings_button(4u);  // the LOG button among the five shown (mods_buttons_row)
#else
    select_settings_button(kModLogButton);
#endif
}

void leave_mod_page(const std::string& id) {
    {
        const std::lock_guard<std::mutex> lock(s_mods_mutex);
        if (s_mod_options != id || s_mod_mii) return;
    }
    close_mod_options(s_settings_draft);
}

// The picker's cards are a grid: the arrows, the D-pad and the stick move in two directions, L and R a screenful.
// A, Space and a click press the card (as any row's button).
bool card_grid_key(std::uintptr_t key, bool accept, bool was_down) {
    if (accept || s_native_settings_tab.load(std::memory_order_relaxed) % kNativeSettingsTabCount != kModsTab) return false;
    ui::CardMove move{};
    switch (key) {
    case VK_LEFT: move = ui::CardMove::Left; break;
    case VK_RIGHT: move = ui::CardMove::Right; break;
    case VK_UP: move = ui::CardMove::Up; break;
    case VK_DOWN: move = ui::CardMove::Down; break;
    case VK_PRIOR: move = ui::CardMove::PageUp; break;
    case VK_NEXT: move = ui::CardMove::PageDown; break;
    default: return false;
    }
    if (settings_window_up()) return false;
    {
        const std::lock_guard<std::mutex> lock(s_mods_mutex);
        if (!s_mod_mii) return false;
    }
    const std::vector<SettingsRow> rows = mods_page(s_settings_draft);
    if (rows.empty() || !rows.front().card) return false;
    const unsigned at = s_native_settings_row.load(std::memory_order_relaxed);
    const unsigned to = ui::card_move(at, static_cast<unsigned>(rows.size()), s_grid_columns.load(std::memory_order_relaxed),
                                      s_grid_lines.load(std::memory_order_relaxed), move, !was_down && !s_pad_key_repeat);
    if (to != at) {
        s_native_settings_row.store(to, std::memory_order_relaxed);
        s_native_settings_button_row.store(~0u, std::memory_order_relaxed);
    }
    return true;
}

// The MODS page's keys while its lists show, as the launcher's lists: up and down within a list, left and right to
// the other list at the same place, down from a list's last mod to the buttons, and up again. A or Space picks the
// selected mod up; held, up and down move it among the mods on (a higher one wins), left turns it off, right on, and
// A, Space, Enter or Escape puts it down. On a mod's options, Escape goes back to the lists.
bool mods_page_key(std::uintptr_t key, bool accept, bool was_down) {
    if (s_native_settings_tab.load(std::memory_order_relaxed) % kNativeSettingsTabCount != kModsTab) return false;
    const std::vector<SettingsRow> rows = mods_page(s_settings_draft);
    bool lists = false;
    for (const SettingsRow& row : rows) lists = lists || row.list != 0u;
    if (!lists) {
        // A log entry (the log page, a mod's page): A or Space opens it whole, a page at a time, in ABOUT's window; the
        // line under the page holds one line of it, and a refusal listing the game's signatures runs longer.
        const unsigned at = std::min(s_native_settings_row.load(std::memory_order_relaxed),
                                     static_cast<unsigned>(rows.size()) - 1u);
        if ((accept || key == VK_SPACE) && !rows.empty() && rows[at].key.rfind("log:", 0) == 0) {
            if (!was_down) open_log_entry(static_cast<std::size_t>(std::strtoul(rows[at].key.c_str() + 4, nullptr, 10)));
            return true;
        }
        // The screens' other keys (Done, Back, a question's safe no) are settings_key_route's (handle_native_settings_key).
        if (s_import_page_open.load(std::memory_order_acquire) || request_screen_up()) return false;
        if ((accept || key == VK_SPACE) && !rows.empty() && rows[at].key.rfind("number:", 0) == 0) {
            // A number option: A or Space types its value in (left and right step it).
            if (!was_down) {
                const std::string option_key = rows[at].key.substr(7u);
                std::string mod_id;
                std::string now;
                {
                    const std::lock_guard<std::mutex> lock(s_mods_mutex);
                    mod_id = s_mod_options;
                    if (const galaxy::mods::ModInfo* const found = mod_by_id_locked(mod_id)) {
                        for (const galaxy::mods::ModOption& o : found->options) {
                            if (o.key == option_key) now = o.text;
                        }
                    }
                }
                begin_text_edit(std::move(mod_id), option_key, std::move(now), 0u, s_last_key_from_pad.load(std::memory_order_relaxed), true);
            }
            return true;
        }
        return false;
    }
    const unsigned selected = std::min(s_native_settings_row.load(std::memory_order_relaxed),
                                       static_cast<unsigned>(rows.size()) - 1u);
    // The rows of each list (1 off, 2 on) in order, and the rows under the lists: the buttons.
    std::vector<unsigned> members[3];
    std::vector<unsigned> below;
    for (unsigned r = 0; r < rows.size(); ++r) {
        if (rows[r].list != 0u && !rows[r].heading) members[rows[r].list].push_back(r);
        if (rows[r].key == "buttons") below.push_back(r);
    }
    const unsigned buttons = !below.empty() ? below.back() : 0u;
    const std::uint8_t list = rows[selected].heading ? 0u : rows[selected].list;
    const std::size_t place = list != 0u ? static_cast<std::size_t>(
        std::find(members[list].begin(), members[list].end(), selected) - members[list].begin()) : 0u;
    const auto select = [&](unsigned row) {
        s_native_settings_row.store(row, std::memory_order_relaxed);
        s_native_settings_button_row.store(~0u, std::memory_order_relaxed);
        if (rows[row].list != 0u && !rows[row].heading) {
            const std::lock_guard<std::mutex> lock(s_mods_mutex);
            s_mod_focus = rows[row].key.substr(4u);
        }
    };
    if (rows[selected].heading) {
        // The rows moved under the selection (a rescan, an import): the first mod, else the buttons.
        select(!members[1].empty() ? members[1].front() : !members[2].empty() ? members[2].front() : buttons);
        return true;
    }
    std::string held;
    {
        const std::lock_guard<std::mutex> lock(s_mods_mutex);
        held = s_mod_held;
        // The mod the buttons act on: the one selected, however it was.
        if (list != 0u) s_mod_focus = rows[selected].key.substr(4u);
    }
    if (!held.empty()) {
        if (key != VK_UP && key != VK_DOWN && key != VK_LEFT && key != VK_RIGHT && key != VK_SPACE &&
            key != VK_RETURN && key != VK_ESCAPE) {
            return true;
        }
        const bool moves = (key == VK_UP || key == VK_DOWN || key == VK_LEFT || key == VK_RIGHT) && !accept;
        if (!moves) {
            if (!was_down) {
                const std::lock_guard<std::mutex> lock(s_mods_mutex);
                s_mod_held.clear();
            }
            return true;
        }
        {
            const std::lock_guard<std::mutex> lock(s_mods_mutex);
            const auto it = std::find_if(s_mods.begin(), s_mods.end(), [&](const galaxy::mods::ModInfo& m) { return m.id == held; });
            if (it == s_mods.end()) {
                s_mod_held.clear();
                return true;
            }
            const std::size_t enabled = static_cast<std::size_t>(
                std::count_if(s_mods.begin(), s_mods.end(), [](const galaxy::mods::ModInfo& m) { return m.enabled; }));
            const std::size_t at = static_cast<std::size_t>(it - s_mods.begin());
            if (key == VK_LEFT && it->enabled) {
                place_mod_locked(held, false, 0u);
            } else if (key == VK_RIGHT && !it->enabled) {
                place_mod_locked(held, true, std::min(place, enabled));
            } else if (key == VK_UP && it->enabled && at > 0u) {
                place_mod_locked(held, true, at - 1u);
            } else if (key == VK_DOWN && it->enabled) {
                place_mod_locked(held, true, at + 1u);
            }
        }
        select_mods_row(s_settings_draft, "mod:" + held);
        return true;
    }
    if (key == VK_RETURN || key == VK_ESCAPE) return false;  // apply and close, as on every page
    if (list == 0u) {
        // Under the lists: down and up step among the rows there; up from the first goes back to the mod last selected
        // (else the first in a list); left, right and pressing are the rows' buttons.
        const auto at = std::find(below.begin(), below.end(), selected);
        if (key == VK_DOWN) {
            if (at != below.end() && at + 1 != below.end()) select(*(at + 1));
            return true;
        }
        if (key != VK_UP) return false;
        if (at != below.end() && at != below.begin()) {
            select(*(at - 1));
            return true;
        }
        std::string focus;
        {
            const std::lock_guard<std::mutex> lock(s_mods_mutex);
            focus = s_mod_focus;
        }
        for (unsigned r = 0; r < rows.size(); ++r) {
            if (rows[r].key == "mod:" + focus) {
                select(r);
                return true;
            }
        }
        if (!members[2].empty() || !members[1].empty()) select(!members[1].empty() ? members[1].front() : members[2].front());
        return true;
    }
    switch (key) {
    case VK_UP:
        if (place > 0u) select(members[list][place - 1u]);
        return true;
    case VK_DOWN:
        select(place + 1u < members[list].size() ? members[list][place + 1u] : !below.empty() ? below.front() : buttons);
        return true;
    case VK_LEFT:
    case VK_RIGHT: {
        if (accept) break;
        const std::uint8_t other = key == VK_LEFT ? 1u : 2u;
        if (other != list && !members[other].empty()) select(members[other][std::min(place, members[other].size() - 1u)]);
        return true;
    }
    case VK_SPACE:
        break;
    default:
        return false;
    }
    // A or Space: picked up.
    if (!was_down) {
        const std::lock_guard<std::mutex> lock(s_mods_mutex);
        s_mod_held = rows[selected].key.substr(4u);
        s_mod_focus = s_mod_held;
    }
    return true;
}

class WindowGeneralPageHost final : public ui::GeneralPageHost {
public:
    ui::GeneralPageState query(const RuntimeSettings& settings) const override {
        ui::GeneralPageState state;
        if (settings.button_icons == ButtonIcons::Auto) {
            using input::ButtonIconStyle;
            switch (galaxy::host::button_icons_auto_style()) {
            case ButtonIconStyle::Xbox: state.auto_icons = ButtonIcons::Xbox; break;
            case ButtonIconStyle::Nintendo: state.auto_icons = ButtonIcons::Nintendo; break;
            case ButtonIconStyle::PlayStation: state.auto_icons = ButtonIcons::PlayStation; break;
            case ButtonIconStyle::Keyboard: state.auto_icons = ButtonIcons::Keyboard; break;
            default: state.auto_icons = ButtonIcons::Game; break;
            }
        }
        {
            const RuntimeSettings& saved = s_transaction.base().runtime;
            const GameLanguage story = story_language_resolved(settings.language, settings.story_language);
            state.column = text_column(settings.language);
            state.saved_language = saved.language;
            state.saved_column = text_column(saved.language);
            state.drawn_columns.clear();
            for (const TextLanguage& language : kTextLanguages) {
                if (text_language_drawn(language)) state.drawn_columns.push_back(language.column);
            }
            const auto own = std::find_if(std::begin(kTextLanguages), std::end(kTextLanguages),
                                          [&state](const TextLanguage& language) { return language.column == state.column; });
            const bool fits = own == std::end(kTextLanguages) || own->game == story || !settings.story_language.empty();
            state.language_help = galaxy::modlog::row_words(
                fits ? "Settings.Language.Story" : "Settings.Language.StoryOther", {},
                {{"language", std::string(language_shown(story))},
                 {"chosen", fits ? std::string() : std::string(language_shown(own->game))}});
            state.story_languages = game_languages();
            state.story_auto = galaxy::modlog::row_words(
                "Settings.Language.Auto", {}, {{"language", std::string(language_shown(story_language_resolved(settings.language, {})))}});
        }
        {
            const std::lock_guard<std::mutex> lock(s_mii_mutex);
            state.mii_status = s_mii_status;
        }
        state.choosing_miis = s_mii_dialog_open.load(std::memory_order_acquire);
        state.folders_open = host_window::folders_open();
        state.saves_offered = !galaxy::save_transfer::game_save_root().empty() && !galaxy::save_transfer::game_code().empty();
        state.saves_of_mod = galaxy::save_transfer::game_saves_of_mod();
        state.saves_step = s_saves_step.load(std::memory_order_acquire);
        {
            const std::lock_guard<std::mutex> lock(s_saves_mutex);
            state.saves_replace = s_saves_replace;
            state.saves_import_status = s_saves_import_status;
            state.saves_export_status = s_saves_export_status;
            if (s_saves_by_file) {
                state.saves_by_file = true;
                state.saves_whole_offered = s_saves_plan && galaxy::save_transfer::places_more_than_save(*s_saves_plan);
                state.import_files = s_saves_by_file->imported_files;
                state.current_files = s_saves_by_file->current_files;
                state.import_targets = s_saves_by_file->targets;
            }
        }
        // The desktop hosts pause or mute a game whose window is not in front (host_main.cpp follow_focus_loss).
        state.focus_loss_offered = galaxy::kDesktopWindow;
        state.discord_offered = galaxy::discord::supported();
        state.screenshots_offered = screenshot::kOffered;
        state.screenshot_key = screenshot_key_name(settings.screenshot_key);
        state.choosing_screenshot_key = s_capture_target == kScreenshotKeyCapture;
        state.mii_count = s_mii_count.load(std::memory_order_acquire);
        if (state.mii_count < 0) {
            state.mii_count = static_cast<int>(galaxy::host::mii_library_count());
            s_mii_count.store(state.mii_count, std::memory_order_release);
        }
        return state;
    }
    void act(ui::GeneralPageAction action) const override {
        switch (action) {
        case ui::GeneralPageAction::ImportMiis: start_mii_import_dialog(); break;
        case ui::GeneralPageAction::OpenMiiFolder: open_mii_folder(); break;
        case ui::GeneralPageAction::ImportSaves: start_saves_import(); break;
        case ui::GeneralPageAction::ConfirmImport: confirm_saves_import(false); break;
        case ui::GeneralPageAction::ReplaceAllSaves: confirm_saves_import(true); break;
        case ui::GeneralPageAction::CancelImport: cancel_saves_import(); break;
        case ui::GeneralPageAction::ExportSaves: start_saves_export(); break;
        case ui::GeneralPageAction::OpenSaveFolder: open_folder_in_explorer(galaxy::save_transfer::game_save_root()); break;
        case ui::GeneralPageAction::ChooseScreenshotKey: start_controls_capture_at(kScreenshotKeyCapture); break;
        case ui::GeneralPageAction::OpenScreenshotFolder: open_folder_in_explorer(screenshot_folder()); break;
        }
    }
    void step_import_target(unsigned file, int delta) const override {
        if (s_saves_step.load(std::memory_order_acquire) != ui::SavesStep::Confirm) return;
        const std::lock_guard<std::mutex> lock(s_saves_mutex);
        if (s_saves_by_file) ui::save_import_step(s_saves_by_file->targets, file, delta);
    }
};

// RetroAchievements' rows and its "sign in with your phone" screen.
std::atomic<bool> s_retro_phone{false};
std::mutex s_retro_phone_mutex;
std::shared_ptr<const NativeSettingsPicture> s_retro_phone_picture;

void open_retro_phone() {
    const auto words = [](const char* row) { return galaxy::modlog::row_words(row, {}, {}); };
    galaxy::retro::PhonePage page;
    page.language = words("Retro.PageLanguage");
    page.title = words("Retro.PageTitle");
    page.intro = words("Retro.PageIntro");
    page.user = words("Retro.PageUser");
    page.password = words("Retro.PagePassword");
    page.button = words("Retro.PageButton");
    page.sent = words("Retro.PageSent");
    page.failed = words("Retro.PageFailed");
    page.expired = words("Retro.PageExpired");
    page.warning = words("Retro.PageWarning");
    const std::string url = galaxy::retro::phone_start(page);
    const galaxy::retro::QrPicture code = galaxy::retro::qr_picture(url, 8u);
    if (url.empty() || code.width == 0u) {
        galaxy::retro::phone_stop();
        show_controls_message("NO LOCAL NETWORK WAS FOUND");
        return;
    }
    auto picture = std::make_shared<NativeSettingsPicture>();
    picture->width = picture->height = code.width;
    picture->rgba.assign(code.rgba.begin(), code.rgba.end());
    {
        const std::lock_guard<std::mutex> lock(s_retro_phone_mutex);
        s_retro_phone_picture = std::move(picture);
    }
    s_retro_phone.store(true, std::memory_order_release);
}

void close_retro_phone() {
    if (!s_retro_phone.exchange(false)) return;
    galaxy::retro::phone_stop();
    const std::lock_guard<std::mutex> lock(s_retro_phone_mutex);
    s_retro_phone_picture.reset();
}

// The screen's keys: Escape, B, Enter or F1 close it, and with it the page; every other key waits.
bool retro_phone_key(std::uintptr_t key, bool was_down) {
    if (!s_retro_phone.load(std::memory_order_acquire)) return false;
    if (!was_down && (key == VK_ESCAPE || key == VK_BACK || key == VK_RETURN || key == VK_SPACE || key == VK_F1)) {
        close_retro_phone();
    }
    return true;
}

bool fill_retro_phone_view(NativeSettingsView& view) {
    if (!s_retro_phone.load(std::memory_order_acquire)) return false;
    const bool waiting = galaxy::retro::phone_waiting();
    if (galaxy::retro::phone_arrived()) {
        close_retro_phone();
        return false;
    }
    view.status = NativeSettingsStatus::RetroPhone;
    view.long_text = galaxy::modlog::row_words(waiting ? "Retro.PhoneScreen" : "Retro.PhoneExpired", {}, {});
    if (waiting) {
        const std::lock_guard<std::mutex> lock(s_retro_phone_mutex);
        view.picture = s_retro_phone_picture;
    }
    return true;
}

void retro_edit_ended(TextEdit edit, bool keep) {
    const bool user = edit.key == "pu" || edit.key == "tu";
    if (keep && user && !edit.text.empty()) {
        {
            const std::lock_guard<std::mutex> lock(s_text_mutex);
            s_retro_user = edit.text;
        }
        begin_text_edit(std::string(kRetroEdit), edit.key == "pu" ? "p" : "t", {}, 128u, edit.pad);
        return;
    }
    std::string name;
    {
        const std::lock_guard<std::mutex> lock(s_text_mutex);
        name.swap(s_retro_user);
    }
    if (keep && !user && !name.empty() && !edit.text.empty()) {
        if (edit.key == "p") galaxy::retro::sign_in_password(name, edit.text);
        else galaxy::retro::sign_in_token(name, edit.text);
    }
    std::fill(edit.text.begin(), edit.text.end(), '\0');
}

class WindowRetroPageHost final : public ui::RetroPageHost {
public:
    ui::RetroPageState query() const override {
        ui::RetroPageState state;
        state.view = galaxy::retro::view();
        state.asking_sign_out = s_retro_ask_sign_out.load(std::memory_order_relaxed);
        const std::lock_guard<std::mutex> lock(s_text_mutex);
        if (s_text_edit && s_text_edit->mod == kRetroEdit) {
            const std::string& key = s_text_edit->key;
            state.typing_help = galaxy::modlog::row_words(s_text_edit->pad ? "Mods.OptionTypingPad" : "Mods.OptionTyping", {}, {});
            state.field = key == "pu"  ? ui::RetroField::PasswordUser
                          : key == "tu" ? ui::RetroField::TokenUser
                          : key == "p"  ? ui::RetroField::Password
                                        : ui::RetroField::Token;
            if (key == "pu" || key == "tu") {
                state.typed = s_text_edit->text;
            } else if (!s_text_edit->text.empty()) {
                state.typed.assign(code_points(s_text_edit->text), '*');
                // A pad steps through the last character: it is the one shown.
                if (s_text_edit->pad && !(s_text_edit->text.back() & 0x80)) state.typed.back() = s_text_edit->text.back();
            }
        }
        return state;
    }
    void set_enabled(bool on) const override { galaxy::retro::set_enabled(on); }
    void type(ui::RetroField first) const override {
        begin_text_edit(std::string(kRetroEdit), first == ui::RetroField::TokenUser ? "tu" : "pu", {}, 64u,
                        s_last_key_from_pad.load(std::memory_order_relaxed));
    }
    void phone() const override { open_retro_phone(); }
    void ask_sign_out(bool asking) const override { s_retro_ask_sign_out.store(asking, std::memory_order_relaxed); }
    void sign_out(bool drop_unsent) const override {
        s_retro_ask_sign_out.store(false, std::memory_order_relaxed);
        galaxy::retro::sign_out(drop_unsent);
    }
};

std::vector<SettingsRow> game_page(const RuntimeSettings& runtime) {
    static const WindowGeneralPageHost host;
    static const WindowRetroPageHost retro_host;
    std::vector<SettingsRow> rows = ui::general_page(runtime, s_runtime_draft, host);
    // Not on the save import's own screen, which holds its rows alone.
    if (!saves_import_asking() && !saves_import_holds_menu()) ui::add_retro_rows(rows, retro_host);
    return rows;
}

// ADVANCED: any galaxy and star, entered with the game's own stage change (names in its own words), and the Grand
// Stars that power the Observatory.
std::vector<SettingsRow> advanced_page() {
    return s_advanced_page.rows([] { set_native_settings_visible(false); });
}

// The RENDERER row's view. On Windows x64 (where Nebula.exe hands a start to another renderer's program) the choice:
// the renderer check's answers for the card the next start renders on, with what is known without it (a renderer whose
// program is not here does not run; the one running runs on its card).
ui::RendererPickerView renderer_picker_view(const RenderFeatureCaps& caps) {
    ui::RendererPickerView view;
    view.running = running_renderer();
#if defined(_WIN32) && defined(_M_X64)
    // A renderer given on the command line wins over the settings, and a restart keeps it: the row only shows it.
    if (::galaxy::launch_args().renderer != 0u) {
        return view;
    }
    const RendererCheck check = renderer_check();
    view.checked = check.done;
    StartChoices& next = s_transaction.draft().config.start;
    const StartChoices& saved = s_transaction.base().config.start;
    const std::string next_gpu = next.gpu.data();
    view.next = static_cast<RendererKind>(next.renderer);
    if (next == saved) {
        // Not changed since this start: a restart runs this program again (host_main renderer_restart_program),
        // whatever the automatic choice would pick for a new start.
        if (static_cast<unsigned>(view.next) == get_render_config().renderer) {
            view.next = view.running;
        }
    }
    view.card = renderers_for(check.cards, next_gpu);
    static const std::array<bool, kRendererPreference.size()> installed = [] {
        std::array<bool, kRendererPreference.size()> here{};
        for (std::size_t i = 0u; i < here.size(); ++i) here[i] = !renderer_program(kRendererPreference[i]).empty();
        return here;
    }();
    for (std::size_t i = 0u; i < installed.size(); ++i) {
        if (!installed[i]) view.card.set(kRendererPreference[i], RendererRefusal::kNotInstalled);
    }
    if (next_gpu.empty() || next_gpu == gpu_identity(caps.adapter_vendor_id, caps.adapter_device_id, caps.adapter_subsys_id)) {
        view.card.set(view.running, RendererRefusal::kNone);
    }
    // In the draft, applied with Apply. Turning the row back to the renderer it shows without a change leaves nothing to
    // apply, though the file may name it as the automatic choice.
    const bool same_card = !ui::setting_differs(s_transaction.draft(), s_transaction.base(), "Gpu");
    ui::RendererPickerView unchanged = view;
    unchanged.next = static_cast<RendererKind>(saved.renderer);
    if (const unsigned started_with = get_render_config().renderer; saved.renderer == started_with) unchanged.next = view.running;
    const RendererKind shown = ui::shown_renderer(unchanged);
    view.choose = [&next, &saved, same_card, shown](RendererKind kind) {
        next.renderer = same_card && kind == shown ? saved.renderer : static_cast<unsigned>(kind);
    };
#else
    (void)caps;
#endif
    return view;
}

// The GPU the next start renders on, in the draft, with the newest renderer it runs (the renderer check's answer; the
// automatic choice where the check has none or the GPU is the automatic choice). Back on the one saved: the renderer too.
void choose_gpu(const std::string& identity) {
    StartChoices& next = s_transaction.draft().config.start;
    const StartChoices& saved = s_transaction.base().config.start;
    if (identity.size() >= next.gpu.size()) return;
    next.gpu.fill('\0');
    std::copy(identity.begin(), identity.end(), next.gpu.begin());
    if (!ui::setting_differs(s_transaction.draft(), s_transaction.base(), "Gpu")) {
        next.renderer = saved.renderer;
        return;
    }
    RendererKind renderer = RendererKind::kAuto;
#if defined(_WIN32) && defined(_M_X64)
    if (const RendererCheck check = renderer_check(); !identity.empty() && check.done && !check.cards.empty()) {
        renderer = preferred_renderer(renderers_for(check.cards, identity));
    }
#endif
    next.renderer = static_cast<unsigned>(renderer);
}

std::vector<SettingsRow> system_page(const RenderFeatureCaps& caps) {
    // DIAGNOSTICS' Record restarts into a recorded run, where the game can start again.
    void (*const record_diagnostics)() =
        host_window::can_restart() ? +[] { s_diagnostics_ask.store(true, std::memory_order_release); } : nullptr;
    // BENCHMARK: its recommendation goes into the draft as changes to apply.
    const ui::BenchmarkView benchmark = ui::benchmark_menu::rows(
        s_settings_draft, caps.adapter_description.data(), [](const RenderConfig& recommended) {
            s_settings_draft = recommended;
            sanitize_settings_draft(s_settings_draft);
        });
    // GPU TIMING, CHECK AT START, GRAPHICS CARD and RENDERER: drafts the rows show, applied with Apply.
    ui::GpuTimingView timing;
    timing.on = s_transaction.draft().gpu_timing;
    timing.toggle = [] { s_transaction.draft().gpu_timing = !s_transaction.draft().gpu_timing; };
    if (gpu_timing_on()) {
        GpuPassTime times[32];
        const std::size_t count = gpu_pass_times(times, std::size(times));
        for (std::size_t i = 0u; i < count; ++i) {
            timing.passes.emplace_back(times[i].name, times[i].ms);
        }
    }
    ui::GpuPickerView gpus;
    gpus.choices = gpu_choices();
    gpus.next = s_transaction.draft().config.start.gpu.data();
    gpus.choose = choose_gpu;
    const ui::RendererPickerView renderers = renderer_picker_view(caps);
    ui::CaptureView capture;
    capture.while_hidden = s_runtime_draft.capture_while_hidden;
    if (::galaxy::mod_support()) capture.toggle = [] { s_runtime_draft.capture_while_hidden = !s_runtime_draft.capture_while_hidden; };
#if defined(NEBULA_UPDATE_CHECK)
    namespace update = galaxy::update;
    const update::CheckState check = update::check_state();
    if (check != update::CheckState::Unavailable) {
        ui::UpdatesView updates;
        updates.check_at_start = s_transaction.draft().update.check_at_start;
        updates.toggle = [] { s_transaction.draft().update.check_at_start = !s_transaction.draft().update.check_at_start; };
        updates.check = [] { (void)update::check_now(NEBULA_VERSION); };
        updates.can_install = update::can_install();
#if defined(_WIN32)
        updates.closes_game = true;
#endif
        const std::optional<update::Release> release = update::found();
        if (release) updates.version = release->version;
        const update::InstallProgress install = update::install_progress();
        switch (install.state) {
        case update::InstallState::Downloading:
            updates.step = ui::UpdateStep::Downloading;
            updates.percent = install.total != 0u ? static_cast<unsigned>(install.bytes * 100u / install.total) : 0u;
            break;
        case update::InstallState::Verifying:
        case update::InstallState::Installing: updates.step = ui::UpdateStep::Installing; break;
        case update::InstallState::Restart: updates.step = ui::UpdateStep::Restart; break;
        case update::InstallState::Failed: updates.step = ui::UpdateStep::InstallFailed; break;
        default:
            switch (check) {
            case update::CheckState::Checking: updates.step = ui::UpdateStep::Checking; break;
            case update::CheckState::UpToDate: updates.step = ui::UpdateStep::UpToDate; break;
            case update::CheckState::Failed: updates.step = ui::UpdateStep::CheckFailed; break;
            case update::CheckState::Available: updates.step = ui::UpdateStep::Available; break;
            default: updates.step = ui::UpdateStep::NotChecked; break;
            }
            break;
        }
        if (updates.step != ui::UpdateStep::NotChecked && updates.step != ui::UpdateStep::Checking &&
            updates.step != ui::UpdateStep::UpToDate && updates.step != ui::UpdateStep::CheckFailed && updates.version.empty()) {
            updates.step = ui::UpdateStep::NotChecked;  // no release in hand (an install's state outlived it)
        }
        updates.install = [] {
            const std::optional<update::Release> offered = update::found();
            if (!offered) return;
#if defined(_WIN32)
            // Nebula Setup downloads, checks and installs it once the game has closed.
            if (update::start_setup_update()) {
                host_window::quit_game();
            } else {
                show_controls_message("NEBULA SETUP COULD NOT START");
            }
#else
            if (!update::start_install(*offered)) show_controls_message("THE UPDATE COULD NOT START");
#endif
        };
        updates.restart = [] {
            if (!host_window::restart_game(host_window::Restart::Start)) show_controls_message("COULD NOT RESTART");
        };
        return ui::system_page(caps, post_process_caps_text(get_post_process_status()), record_diagnostics, &timing, &gpus,
                               &updates, &benchmark, &renderers, &capture);
    }
#endif
    return ui::system_page(caps, post_process_caps_text(get_post_process_status()), record_diagnostics, &timing, &gpus,
                           nullptr, &benchmark, &renderers, &capture);
}

// config.ini was changed outside the game: load it, or keep the game's own settings over it. Both are done at once: it is a
// question of its own, not a setting.
SettingsRow config_changed_row() {
    return button_row("CONFIG.INI WAS CHANGED", {"LOAD IT", "KEEP MINE"},
                      [](RenderConfig&, unsigned button) {
                          s_config_changed_outside.store(false, std::memory_order_release);
                          if (button == 0u) {
                              if (reload_render_config_if_changed()) std::cerr << "[settings] config.ini reloaded\n";
                              s_transaction.rebase(s_settings_host);
                              return;
                          }
                          note_render_config_written();
                          s_settings_save.dirty.store(true, std::memory_order_release);
                          flush_native_settings_if_dirty();
                          std::cerr << "[settings] config.ini written over with the game's settings\n";
                      },
                      "ANOTHER PROGRAM CHANGED THE SETTINGS FILE WHILE THE GAME RAN");
}

std::vector<SettingsRow> settings_page(unsigned tab, const RenderConfig& draft, const RuntimeSettings& runtime,
                                       const RenderFeatureCaps& caps) {
    std::vector<SettingsRow> rows;
    switch (tab % kNativeSettingsTabCount) {
    case 0: {
        rows = display_page(draft);
        std::vector<SettingsRow> hud = ui::hud_rows(runtime, s_runtime_draft);
        std::move(hud.begin(), hud.end(), std::back_inserter(rows));
        break;
    }
    case 1:
        rows = graphics_page(draft);
        std::erase_if(rows, [](const SettingsRow& row) { return graphics_row_hidden(std::string(row.label).c_str()); });
        break;
    case 4: rows = game_page(runtime); break;
    case 5: rows = mods_page(draft); break;
    case 6: rows = system_page(caps); break;
    case 7:
        if (advanced_shown()) rows = advanced_page();
        break;
    case ui::kSettingsTabAccessibility: rows = ui::access_page(runtime, s_runtime_draft); break;
    default: break;
    }
    std::erase_if(rows, [](const SettingsRow& row) { return row_hidden(std::string(row.label).c_str()); });
    if (tab % kNativeSettingsTabCount <= 1u && s_config_changed_outside.load(std::memory_order_acquire)) {
        rows.insert(rows.begin(), config_changed_row());
    }
    return rows;
}

// A CONTROLS row's text as the overlay shows it, from its place in controls_rows(); `actions` is mod_action_list(), read
// for a mod's action row only.
std::string controls_row_text(const ControlsRowInfo& info, const std::vector<galaxy::input::mod_actions::Listed>& actions) {
    char text[128]{};
    using galaxy::input::ControlScheme;
    const galaxy::input::SchemeTuning& tuning = s_controls_draft.tune(s_controls_scheme);
    const auto on_off = [](bool value) { return value ? "ON" : "OFF"; };
    switch (info.kind) {
    case ControlsRow::InputMode:
        switch (s_input_mode_draft) {
        case RuntimeInputMode::Controller: return "INPUT: CONTROLLER ONLY";
        case RuntimeInputMode::RealWiimote: return "INPUT: WII REMOTE (SENSOR BAR)";
        case RuntimeInputMode::WiimoteMotion: return "INPUT: WII REMOTE (MOTION)";
        case RuntimeInputMode::KeyboardMouse: return "INPUT: KEYBOARD+MOUSE ONLY";
        case RuntimeInputMode::Phone: return "INPUT: PHONE";
        default: {
            // Auto names what it is using now, by the name the device has (the menu shows a name as it is given).
            for (std::size_t i = 0; i < s_controls_devices.count; ++i) {
                if (s_controls_devices.entries[i].active) {
                    return "INPUT: AUTO (" + std::string(s_controls_devices.entries[i].label.data()) + ")";
                }
            }
            return "INPUT: AUTO";
        }
        }
    case ControlsRow::Device: {
        if (s_controls_devices.count == 0u) {
            return s_input_mode_draft == RuntimeInputMode::KeyboardMouse ? "NO KEYBOARD OR MOUSE CONNECTED" : "NO CONTROLLER CONNECTED";
        }
        const galaxy::input::DeviceEntry& entry = s_controls_devices.entries[
            galaxy::input::resolve_device(s_controls_devices, s_controls_device)];
        // Bluetooth is abbreviated: the row has no room for the longest names.
        std::string line = upper_ascii(entry.label.data());
        const std::size_t bluetooth = line.find("(BLUETOOTH)");
        if (bluetooth != std::string::npos) line.replace(bluetooth, 11u, "(BT)");
        if (line.size() > 40u) line = line.substr(0, 38u) + "..";
        return "EDIT: " + line + (entry.active ? "  ACTIVE" : "");
    }
    case ControlsRow::Binding: {
        std::string line = std::string(galaxy::input::game_input_label(info.target)) + ": ";
        if (controls_capturing() && s_capture_target == static_cast<std::size_t>(info.target)) {
            return line + "PRESS AN INPUT";
        }
        std::string bound = upper_ascii(menu_bindings(
            s_controls_scheme, s_controls_draft.table(s_controls_scheme)[info.target]));
        if (bound.size() > 34u) bound = bound.substr(0, 32u) + "..";
        return line + bound;
    }
    case ControlsRow::ModAction: {
        if (info.action >= actions.size()) return {};
        const galaxy::input::mod_actions::Listed& action = actions[info.action];
        std::string_view name = action.name.empty() ? std::string_view(action.id) : std::string_view(action.name);
        while (!name.empty() && (name.back() == ':' || name.back() == ' ')) name.remove_suffix(1);
        const std::string line = mods_ui_text(name, 24u) + ": ";
        if (s_capture_target == kModCaptureBase + info.action) return line + "PRESS AN INPUT";
        const galaxy::input::TargetBindings bindings = mod_action_draft(s_controls_scheme, action);
        if (no_bindings(bindings)) return line + mod_action_follows(action);
        std::string bound = upper_ascii(menu_bindings(s_controls_scheme, bindings));
        if (bound.size() > 34u) bound = bound.substr(0, 32u) + "..";
        return line + bound;
    }
    case ControlsRow::CoStar:
        return std::string("CO-STAR: ") + on_off(s_runtime_draft.co_star);
    case ControlsRow::PointerSpeed:
        std::snprintf(text, sizeof(text), "POINTER SPEED: %.1f", static_cast<double>(tuning.pointer_speed));
        return text;
    case ControlsRow::InvertPointerY:
        return std::string("INVERT POINTER Y: ") + on_off(tuning.invert_pointer_y);
    case ControlsRow::MouseShake: {
        static constexpr const char* kShake[] = {"OFF", "LOW", "MEDIUM", "HIGH"};
        return std::string("MOUSE SHAKE: ") + kShake[tuning.mouse_shake % 4u];
    }
    case ControlsRow::StickDeadzone:
        std::snprintf(text, sizeof(text), "STICK DEADZONE: %u%%",
                      static_cast<unsigned>(std::lround(tuning.stick_deadzone * 100.0f)));
        return text;
    case ControlsRow::StickOuter:
        std::snprintf(text, sizeof(text), "STICK OUTER DEADZONE: %u%%",
                      static_cast<unsigned>(std::lround(tuning.stick_outer * 100.0f)));
        return text;
    case ControlsRow::StickCurve:
        std::snprintf(text, sizeof(text), "STICK RESPONSE CURVE: %.1f", static_cast<double>(tuning.stick_curve));
        return text;
    case ControlsRow::TriggerThreshold:
        std::snprintf(text, sizeof(text), "TRIGGER THRESHOLD: %u%%",
                      static_cast<unsigned>(std::lround(tuning.trigger_threshold * 100.0f)));
        return text;
    case ControlsRow::PointerDeadzone:
        std::snprintf(text, sizeof(text), "POINTER STICK DEADZONE: %u%%",
                      static_cast<unsigned>(std::lround(tuning.pointer_deadzone * 100.0f)));
        return text;
    case ControlsRow::PointerHide:
        if (tuning.pointer_hide_seconds <= 0.0f) return "HIDE STILL POINTER: NEVER";
        std::snprintf(text, sizeof(text), "HIDE STILL POINTER: %.0f S",
                      static_cast<double>(tuning.pointer_hide_seconds));
        return text;
    case ControlsRow::Vibration:
        return std::string("VIBRATION: ") + on_off(tuning.vibration);
    case ControlsRow::VibrationStrength:
        std::snprintf(text, sizeof(text), "VIBRATION STRENGTH: %u%%", static_cast<unsigned>(tuning.rumble));
        return text;
    case ControlsRow::MotionShake: {
        static constexpr const char* kMotion[] = {"OFF", "WII REMOTE", "NUNCHUK"};
        return std::string("MOTION SHAKE: ") + kMotion[static_cast<unsigned>(ui::shake_of(tuning, controls_sensors())) % 3u];
    }
    case ControlsRow::ShakeSensitivity:
        std::snprintf(text, sizeof(text), "SHAKE SENSITIVITY: %u", static_cast<unsigned>(tuning.shake_sensitivity));
        return text;
    case ControlsRow::Pointer: {
        static constexpr const char* kSources[] = {"STICK", "MOTION", "TOUCHPAD", "MOTION + TOUCHPAD"};
        const ControlsSensors have = controls_sensors();
        return std::string("POINTER: ") +
               kSources[(ui::pointer_by_gyro(tuning, have) && have.gyro ? 1u : 0u) | (tuning.touch_pointer && have.touch ? 2u : 0u)];
    }
    case ControlsRow::TouchSensitivity:
        std::snprintf(text, sizeof(text), "TOUCHPAD SENSITIVITY: %.1f",
                      static_cast<double>(tuning.touch_sensitivity));
        return text;
    case ControlsRow::PhonePointer:
        return std::string("GYRO POINTER: ") + on_off(s_runtime_draft.phone_gyro_pointer);
    case ControlsRow::PhoneGyroSensitivity:
        std::snprintf(text, sizeof(text), "GYRO SENSITIVITY: %.1f", static_cast<double>(s_runtime_draft.phone_gyro_sensitivity));
        return text;
    case ControlsRow::PhoneInvertX:
        return std::string("INVERT POINTER X: ") + on_off(s_runtime_draft.phone_invert_pointer_x);
    case ControlsRow::PhoneRecentre:
        return "RECENTER";
    case ControlsRow::PhoneInvertY:
        return std::string("INVERT POINTER Y: ") + on_off(s_runtime_draft.phone_invert_pointer_y);
    case ControlsRow::PhoneTilt:
        return std::string("TILT STEERING: ") + (s_runtime_draft.phone_tilt ? "MOTION" : "STICK");
    case ControlsRow::PhoneShake:
        return std::string("MOTION SHAKE: ") + (s_runtime_draft.phone_shake ? "SHAKE TO SPIN" : "OFF");
    case ControlsRow::PhoneShakeSensitivity:
        std::snprintf(text, sizeof(text), "SHAKE SENSITIVITY: %u", s_runtime_draft.phone_shake_sensitivity);
        return text;
    case ControlsRow::DeviceMotion:
        return std::string("USE DEVICE MOTION WITH CONTROLLER: ") +
               (s_runtime_draft.device_motion != galaxy::DeviceMotionUse::Auto
                    ? on_off(s_runtime_draft.device_motion == galaxy::DeviceMotionUse::On)
                : device_motion_lends(s_runtime_draft.device_motion) ? "AUTO (ON)"
                                                                     : "AUTO (OFF)");
    case ControlsRow::GyroSensitivity:
        std::snprintf(text, sizeof(text), "GYRO SENSITIVITY: %.1f",
                      static_cast<double>(tuning.gyro_sensitivity));
        return text;
    case ControlsRow::WiimoteStatus: {
        const galaxy::host::WiiRemoteState remote = galaxy::host::wii_remote_state();
        // One line, no value: a state, not a setting (NebulaText has each whole).
        if (!remote.connected) return "NO WII REMOTE CONNECTED";
        if (s_input_mode_draft == RuntimeInputMode::WiimoteMotion) {
            if (remote.motion_plus) return "PRESS 2 TO CENTER THE POINTER";
            if (remote.has_motion_plus) return "TURNING ON THE MOTIONPLUS";
            return "NO MOTIONPLUS. POINTING AT THE SENSOR BAR";
        }
        return remote.nunchuk ? "WII REMOTE AND NUNCHUK CONNECTED" : "WII REMOTE CONNECTED";
    }
    case ControlsRow::PairJoyCon:
        return "PAIR JOY-CON";
    case ControlsRow::ArrangeTouch:
        return "ON-SCREEN CONTROLS";
    case ControlsRow::TouchSize: {
        const unsigned size = touch_draft_settings().size;
        return size == 0u ? std::string("BUTTON SIZE: AUTO") : "BUTTON SIZE: " + std::to_string(size) + "%";
    }
    case ControlsRow::TouchOpacity:
        return "BUTTON OPACITY: " + std::to_string(std::clamp(touch_draft_settings().opacity, 20u, 100u)) + "%";
    case ControlsRow::TouchVibration:
        return std::string("VIBRATION: ") + on_off(touch_draft_settings().vibration);
    case ControlsRow::TouchPlaces:
        return std::string("BUTTON PLACES: ") + (s_transaction.draft().reset_touch_places ? "KEEP" : "RESET");
    case ControlsRow::Reset:
        return std::string("RESET ") + galaxy::input::control_scheme_label(s_controls_scheme) + " TO DEFAULTS";
    }
    return {};
}

std::string native_settings_row_text(
    unsigned tab, unsigned row,
    const RenderConfig& render, const RuntimeSettings& runtime,
    const RenderFeatureCaps& caps) {
    if (settings_page_tab(tab % kNativeSettingsTabCount)) {
        const auto page = settings_page(tab % kNativeSettingsTabCount, render, runtime, caps);
        if (row >= page.size()) {
            return {};
        }
        return page[row].heading ? page[row].label : page[row].label + ": " + page[row].value;
    }
    switch (tab % kNativeSettingsTabCount) {
    case 2: {
        (void)runtime;
        const ControlsRowInfo info = controls_row(row);
        return controls_row_text(info, info.kind == ControlsRow::ModAction ? mod_action_list()
                                                                           : std::vector<galaxy::input::mod_actions::Listed>{});
    }
    case 3:
        switch (row) {
        case 0: return std::string("MASTER: ") + percent_text(runtime.audio.master);
        case 1: return std::string("MUSIC: ") + percent_text(runtime.audio.music);
        case 2: return std::string("SFX: ") + percent_text(runtime.audio.sfx);
        case 3: return std::string("VOICE: ") + percent_text(runtime.audio.voice);
        case 4: return std::string("AMBIENCE: ") + percent_text(runtime.audio.ambience);
        case 5: return std::string("CUTSCENE: ") + percent_text(runtime.audio.cutscene);
        case 6: return std::string("WIIMOTE SOUNDS: ") + percent_text(runtime.audio.wiimote_speaker);
        case 7:
            // The stored choice, also one the device cannot play now (it plays as Auto until a device that can returns).
            switch (runtime.audio.speakers) {
            case SpeakerChoice::Mono: return "SPEAKERS: MONO";
            case SpeakerChoice::Stereo: return "SPEAKERS: STEREO";
            case SpeakerChoice::Encoded: return "SPEAKERS: ENCODED STEREO";
            case SpeakerChoice::Layout31: return std::string("SPEAKERS: ") + "3.1";
            case SpeakerChoice::Layout51: return std::string("SPEAKERS: ") + "5.1";
            case SpeakerChoice::Layout71: return std::string("SPEAKERS: ") + "7.1";
            default: return "SPEAKERS: AUTO";
            }
        case kAudioProfileRow: return runtime.audio.profile == SoundProfile::Native ? "SOUND: ENHANCED" : "SOUND: ORIGINAL";
        case kAudioSpaceRow:
            switch (runtime.audio.space) {
            case SoundSpace::Observatory: return "REVERB: OBSERVATORY";
            case SoundSpace::Underwater: return "REVERB: UNDERWATER";
            case SoundSpace::Cave: return "REVERB: CAVE";
            case SoundSpace::OpenSpace: return "REVERB: OPEN SPACE";
            default: return "REVERB: AUTO";
            }
        case kAudioHeadphonesRow: return runtime.audio.headphones ? "HEADPHONES: ON" : "HEADPHONES: OFF";
        case kAudioResetRow: return "AUDIO DEFAULTS: RESET";
        default: return {};
        }
    default:
        return {};
    }
}

// A page's rows as a list of label and value, for the settings in `s_transaction`'s draft now.
// A page's lines from its rows as already made: a settings page's, or the CONTROLS rows with the mods' actions among them.
std::vector<ui::SettingLine> settings_page_lines(unsigned tab, const std::vector<SettingsRow>& page, const std::vector<ControlsRowInfo>& rows,
                                                 const std::vector<galaxy::input::mod_actions::Listed>& actions) {
    std::vector<ui::SettingLine> lines;
    const RenderFeatureCaps caps = get_render_feature_caps();
    const auto add_text = [&lines](const std::string& text, bool setting) {
        ui::SettingLine& line = lines.emplace_back();
        line.setting = setting;
        const std::size_t colon = text.find(": ");
        line.label = text.substr(0u, colon);
        if (colon != std::string::npos) line.value = text.substr(colon + 2u);
    };
    if (settings_page_tab(tab)) {
        for (unsigned row = 0u; row < page.size(); ++row) {
            const SettingsRow& from = page[row];
            ui::SettingLine& line = lines.emplace_back();
            line.key = from.key;
            line.label = from.label;
            line.value = from.value;
            line.words = from.names & 3u;
            line.at = settings_slider(tab, row, page, rows).at;
            line.setting = !from.heading && from.buttons.empty() && static_cast<bool>(from.change) && from.list == 0u;
            if (tab == 0u && from.label == "MONITOR") line.words |= ui::SettingLine::kValueName;
            if (from.input) line.words = ui::SettingLine::kInputs;
        }
    } else if (tab == kControlsTab) {
        for (const ControlsRowInfo& info : rows) {
            add_text(controls_row_text(info, actions), info.kind != ControlsRow::Device && info.kind != ControlsRow::WiimoteStatus);
            ui::SettingLine& line = lines.back();
            if (info.kind == ControlsRow::Binding) {
                line.value = menu_bindings(s_controls_scheme, s_controls_draft.table(s_controls_scheme)[info.target]);
                line.words = ui::SettingLine::kInputs;
            } else if (info.kind == ControlsRow::ModAction && info.action < actions.size()) {
                const galaxy::input::mod_actions::Listed& action = actions[info.action];
                const galaxy::input::TargetBindings bindings = mod_action_draft(s_controls_scheme, action);
                line.key = mod_action_key(action);
                line.label = action.name.empty() ? action.id : action.name;
                line.value = no_bindings(bindings) ? mod_action_follows(action) : menu_bindings(s_controls_scheme, bindings);
                line.words = ui::SettingLine::kLabelName | (no_bindings(bindings) ? unsigned{ui::SettingLine::kValueName} : unsigned{ui::SettingLine::kInputs});
            }
        }
    } else {
        const unsigned count = native_settings_row_count(tab);
        for (unsigned row = 0u; row < count; ++row) {
            add_text(native_settings_row_text(tab, row, s_settings_draft, s_runtime_draft, caps), true);
            lines.back().at = settings_slider(tab, row, page, rows).at;
        }
    }
    return lines;
}
std::vector<ui::SettingLine> settings_page_lines(unsigned tab) {
    const std::vector<ControlsRowInfo> rows = tab == kControlsTab ? controls_rows() : std::vector<ControlsRowInfo>{};
    const bool listed = std::any_of(rows.begin(), rows.end(), [](const ControlsRowInfo& info) { return info.kind == ControlsRow::ModAction; });
    return settings_page_lines(
        tab, settings_page_tab(tab) ? settings_page(tab, s_settings_draft, s_runtime_draft, get_render_feature_caps()) : std::vector<SettingsRow>{},
        rows, listed ? mod_action_list() : std::vector<galaxy::input::mod_actions::Listed>{});
}

// The same with the settings as they were before the player changed them.
std::vector<ui::SettingLine> settings_page_lines_before(unsigned tab) {
    ui::SettingsValues draft = std::exchange(s_transaction.draft(), s_transaction.base());
    std::vector<ui::SettingLine> lines = settings_page_lines(tab);
    s_transaction.draft() = std::move(draft);
    return lines;
}

// The mods the player changed, on or off as they were and as they are.
bool mod_settings_differ(const galaxy::mods::ModInfo& a, const galaxy::mods::ModInfo& b);

std::vector<std::pair<std::string, ui::SettingChange>> mod_changes() {
    std::vector<std::pair<std::string, ui::SettingChange>> list;
    const std::lock_guard<std::mutex> lock(s_mods_mutex);
    if (!s_mods_scanned || mods_draft_changes_locked() == 0u) return list;
    for (const galaxy::mods::ModInfo& mod : s_mods) {
        const auto was = std::find_if(s_mods_saved.begin(), s_mods_saved.end(), [&](const galaxy::mods::ModInfo& m) { return m.id == mod.id; });
        if (mod.mandatory || mod.shadowed || was == s_mods_saved.end()) continue;
        if (was->enabled != mod.enabled) {
            list.push_back({mod.id, {mod_title(mod), was->enabled ? "ON" : "OFF", mod.enabled ? "ON" : "OFF", ui::SettingLine::kLabelName}});
            continue;
        }
        if (mod_settings_differ(mod, *was)) {
            list.push_back({mod.id, {mod_title(mod), "OPTIONS", "CHANGED", ui::SettingLine::kLabelName}});
        }
    }
    return list;
}

// Every change waiting to be applied, in the order of the pages; the controls of every kind of controller.
std::vector<ui::SettingChange> settings_changes() {
    std::vector<ui::SettingChange> list;
    for (const unsigned tab : shown_tabs()) {
        if (tab == kControlsTab) {
            const galaxy::input::ControlScheme shown = s_controls_scheme;
            for (std::size_t s = 0u; s < galaxy::input::kControlSchemeCount; ++s) {
                s_controls_scheme = static_cast<galaxy::input::ControlScheme>(s);
                ui::add_changes(list, settings_page_lines_before(tab), settings_page_lines(tab));
            }
            s_controls_scheme = shown;
        } else if (tab == kModsTab) {
            for (auto& [id, change] : mod_changes()) list.push_back(std::move(change));
        } else {
            ui::add_changes(list, settings_page_lines_before(tab), settings_page_lines(tab));
        }
    }
    return list;
}

// NotInstalled: the denoiser's download ended without it, said in a window of its own; Failed: the others', a line for a moment.
enum class VendorOffer : std::uint8_t { None, Ask, License, Downloading, Ready, Failed, NotInstalled };
// The question's state: the menu's (under s_native_settings_mutex), read by the render thread's poll with no lock.
std::atomic<VendorOffer> s_vendor_offer{VendorOffer::None};
// What it is about: 3 DLSS, 4 XeSS, or the denoiser of ray tracing (NVIDIA NRD, galaxy/nrd_library.h), which is no upscaler and
// whose download is the same on every desktop.
constexpr unsigned kDenoiserOffer = 0u;
unsigned s_vendor_upscaler = 3u;
bool s_denoiser_apply = false;       // an Apply waits for it whole, and goes on once it is there
bool s_denoiser_downloaded = false;  // this session: ray tracing starts with the next launch
bool s_denoiser_asked = false;       // this session's question for settings that already ask for ray tracing
// The question came from Ray Reconstruction or DLSS Frame Generation (ask_dlss_part_download): their choice is already
// applied, so the download's end asks for the restart that starts them.
bool s_vendor_for_part = false;
std::atomic<bool> s_vendor_downloading{false};
std::atomic<unsigned> s_vendor_percent{0u};
// The download's end, from the render thread's poll to the menu (take_vendor_install); Running: none waiting.
std::atomic<host_window::VendorInstall> s_vendor_finished{host_window::VendorInstall::Running};
bool s_dlss_installed_now = false;
bool s_xess_installed_now = false;
std::uint64_t s_vendor_failed_until_ms = 0u;
std::vector<std::string> s_license_pages;
unsigned s_license_page = 0u;

bool dlss_offered() {
    if constexpr (!kStreamlineBuilt) {
        return false;
    } else {
        if (host_window::upscaler_caps().dlss) {
            return false;
        }
        if (s_dlss_installed_now) {
            return true;
        }
        static const bool offered = host_window::rtx_adapter.load(std::memory_order_relaxed) && !host_window::dlss_files_present();
        return offered;
    }
}

bool dlss_installed_now() {
    return s_dlss_installed_now && !host_window::upscaler_caps().dlss;
}

bool dlss_downloaded_now() { return s_dlss_installed_now; }

// A part of DLSS that does not run on this NVIDIA RTX GPU because its files are not all there (a folder installed before
// Ray Reconstruction came, or with DLSS alone): offered for download, only what is missing being read (the question shows
// host_window::vendor_missing_megabytes). Once downloaded this session it starts with the next launch. Where no download
// is offered (Direct3D 11: vendor_megabytes 0) or the build has no Streamline, never.
bool dlss_part_files_missing(bool (*files_present)(), const char* part) {
    if constexpr (!kStreamlineBuilt) {
        (void)files_present, (void)part;
        return false;
    } else {
        if (!host_window::rtx_adapter.load(std::memory_order_relaxed) || host_window::vendor_megabytes(3u) == 0u) return false;
        if (files_present()) return false;
        std::cerr << "[download] " << part << ": its DLSS files are missing (" << host_window::vendor_missing_megabytes(3u)
                  << " MB to download); offered in GRAPHICS\n";
        return true;
    }
}

bool rr_download_offered() {
    static const bool missing = dlss_part_files_missing(&host_window::dlss_rr_files_present, "Ray Reconstruction");
    return !host_window::upscaler_caps().dlss_rr && (missing || s_dlss_installed_now);
}

// NVIDIA's frames go with DLSS upscaling: offered for download where DLSS runs and their files are missing.
bool dlss_frames_download_offered() {
    static const bool missing = dlss_part_files_missing(&host_window::frame_generation_files_present, "DLSS Frame Generation");
    const host_window::UpscalerCaps caps = host_window::upscaler_caps();
    return !caps.frame_generation && caps.dlss && (missing || s_dlss_installed_now);
}

// Where the machine has a download for it (host_window::vendor_megabytes); it runs on any GPU that takes its shaders.
bool xess_offered() {
    if (host_window::upscaler_caps().xess || host_window::vendor_megabytes(4u) == 0u) {
        return false;
    }
    if (s_xess_installed_now) {
        return true;
    }
    static const bool offered = !host_window::xess_files_present();
    return offered;
}

bool xess_installed_now() {
    return s_xess_installed_now && !host_window::upscaler_caps().xess;
}

unsigned vendor_upscaler() { return s_vendor_upscaler; }

// A question of its own is up: the page and its rows wait.
bool vendor_prompting() {
    return s_vendor_offer != VendorOffer::None && s_vendor_offer != VendorOffer::Failed;
}

// DLSS Frame Generation (GRAPHICS > INTERPOLATION): offered while it runs, or with DLSS once its plugins are
// installed (it loads when the game starts with it on).
bool frame_generation_offered() {
    if (host_window::upscaler_caps().frame_generation) {
        return true;
    }
    if (host_window::upscaler_caps().dlss) {  // first: without DLSS (Direct3D 11 always) no file is read
        static const bool installed = host_window::frame_generation_files_present();
        if (installed) return true;
    }
    return dlss_frames_download_offered();
}

// DLSS or XeSS chosen before it is installed is not applied: it stays a change of the draft's, and the menu asks to
// download it (S-7).
void hold_back_vendor_upscaler(RenderConfig& next, const RenderConfig& now) {
    const UpscalerChoice wanted = next.chosen.upscaler;
    if ((wanted != UpscalerChoice::Dlss && wanted != UpscalerChoice::Xess) || now.chosen.upscaler == wanted) return;
    const bool dlss = wanted == UpscalerChoice::Dlss;
    if (dlss ? !dlss_offered() || s_dlss_installed_now : !xess_offered() || s_xess_installed_now) return;
    next.chosen.upscaler = now.chosen.upscaler;
    derive_engine_fields(next, auto_upscaler());
    if (s_vendor_offer != VendorOffer::Downloading) {
        s_vendor_offer = VendorOffer::Ask;
        s_vendor_upscaler = dlss ? 3u : 4u;
        s_vendor_for_part = false;
    }
}

// Ray Reconstruction or DLSS Frame Generation chosen where its files are missing: the choice is applied as it is (the
// built-in denoiser, or no generated frames, run until its files are in and the game starts again, and its row says
// DOWNLOAD), and the menu asks to download only what the DLSS folder lacks.
void ask_dlss_part_download(const RenderConfig& next, const RenderConfig& now) {
    if (s_dlss_installed_now || vendor_prompting()) return;
    const bool rr = next.chosen.rt_denoiser == RtDenoiser::RayReconstruction &&
                    now.chosen.rt_denoiser != RtDenoiser::RayReconstruction && rr_download_offered();
    const bool frames = next.chosen.frame_generation == FrameGeneration::Dlss && now.chosen.frame_generation != FrameGeneration::Dlss &&
                        dlss_frames_download_offered();
    if (!rr && !frames) return;
    s_vendor_upscaler = 3u;
    s_vendor_for_part = true;
    s_vendor_offer = VendorOffer::Ask;
}

// One downloaded this session was applied: it runs after a restart (the next one at the same scale until then), offered
// now.
void ask_vendor_restart(const RenderConfig& applied) {
    const bool dlss = applied.chosen.upscaler == UpscalerChoice::Dlss && dlss_installed_now();
    const bool xess = applied.chosen.upscaler == UpscalerChoice::Xess && xess_installed_now();
    if (!dlss && !xess) return;
    s_vendor_upscaler = dlss ? 3u : 4u;
    s_vendor_offer = VendorOffer::Ready;
}

void dlss_dismiss_prompt() {
    s_denoiser_apply = false;
    if (vendor_prompting() && s_vendor_offer != VendorOffer::Downloading) s_vendor_offer = VendorOffer::None;
}

// Whether these choices trace rays with the built-in denoiser, and a download of its plug-in is there for this system.
bool denoiser_wanted(const RenderConfig& render) {
#if defined(NEBULA_UPDATE_CHECK)
    return galaxy::vendor_download::download_megabytes(galaxy::vendor_download::Package::Nrd) != 0u &&
           ui::built_in_denoiser_runs(render, graphics_capabilities());
#else
    (void)render;
    return false;
#endif
}
bool denoiser_missing(const RenderConfig& render) {
#if defined(NEBULA_UPDATE_CHECK)
    return denoiser_wanted(render) && !galaxy::vendor_download::nrd_installed();
#else
    (void)render;
    return false;
#endif
}

void ask_for_denoiser() {
    s_vendor_upscaler = kDenoiserOffer;
    s_vendor_for_part = false;
    s_vendor_offer = VendorOffer::Ask;
}

// An Apply that turns on ray tracing, or its built-in denoiser, without the plug-in waits whole for the player's answer: with the
// plug-in there it goes on, without it nothing of it is applied.
bool hold_for_denoiser() {
    if (!denoiser_missing(s_settings_draft) || denoiser_missing(s_transaction.base().config.render)) return false;
    s_denoiser_apply = true;
    ask_for_denoiser();
    return true;
}

// Settings that already ask for it (an update from a Nebula that had no plug-in, a folder moved): asked once, as the menu opens.
void ask_missing_denoiser() {
    if (s_denoiser_asked || vendor_prompting() || !denoiser_missing(s_transaction.base().config.render)) return;
    s_denoiser_asked = true;
    ask_for_denoiser();
}

// Downloaded this session and applied: the restart that prepares its shaders before the title and starts ray tracing.
void ask_denoiser_restart(const RenderConfig& applied, const RenderConfig& before) {
    if (!s_denoiser_downloaded || vendor_prompting() || !denoiser_wanted(applied) || denoiser_wanted(before)) return;
    s_vendor_upscaler = kDenoiserOffer;
    s_vendor_offer = VendorOffer::Ready;
}

// No denoiser: what asked for it goes back to what runs. The player's other changes stay on the pages, none of them applied.
void give_up_denoiser() {
    s_close_after_apply = false;
    if (!std::exchange(s_denoiser_apply, false)) return;
    const GraphicsChoices& now = s_transaction.base().config.render.chosen;
    s_settings_draft.chosen.look = now.look;
    if (denoiser_missing(s_settings_draft)) {
        s_settings_draft.chosen.rt_denoiser = now.rt_denoiser;
        s_settings_draft.chosen.upscaler = now.upscaler;
    }
    derive_engine_fields(s_settings_draft, auto_upscaler());
}

void vendor_revert_draft() {
    if (s_vendor_upscaler == kDenoiserOffer) {
        give_up_denoiser();
        return;
    }
    if (s_settings_draft.chosen.upscaler == upscaler_choice(s_vendor_upscaler) &&
        !(s_vendor_upscaler == 3u ? s_dlss_installed_now : s_xess_installed_now)) {
        s_settings_draft.chosen.upscaler = s_transaction.base().config.render.chosen.upscaler;
        derive_engine_fields(s_settings_draft, auto_upscaler());
    }
}

void vendor_fail(const char* why) {
    vendor_revert_draft();
    s_vendor_offer = s_vendor_upscaler == kDenoiserOffer ? VendorOffer::NotInstalled : VendorOffer::Failed;
    s_vendor_failed_until_ms = galaxy::steady_ms() + 4000u;
    std::cerr << "[download] not installed: " << why << '\n';
}

// The license in pages the menu's window holds, broken between words; the first page `first_page_taken` rows shorter
// (a header over it).
std::vector<std::string> license_pages(const std::string& text, std::size_t first_page_taken) {
    // What the window holds (MODQA-032: pages counted in bytes alone put a page of headings, lists and callouts under
    // the buttons): at most kPageLines lines as the window breaks them, counting kLineChars characters a line (a
    // cautious count: the window at 900 units holds about 160 of the menu's text, a 4:3 screen's about 118; "Page N"
    // and its blank line come on top, and the window takes about 24), and at most kPageBytes bytes.
    constexpr std::size_t kPageBytes = 1100u;
    constexpr std::size_t kPageLines = 18u;
    constexpr std::size_t kLineChars = 100u;
    std::string clean;
    clean.reserve(text.size());
    for (const char c : text) {
        if (c != '\r') {
            clean.push_back(c == '\t' || c == '\f' ? ' ' : c);
        }
    }
    const auto chars = [](std::string_view s) {
        return static_cast<std::size_t>(std::count_if(s.begin(), s.end(), [](char c) { return (static_cast<unsigned char>(c) & 0xC0u) != 0x80u; }));
    };
    const auto rows_of = [&chars](std::string_view s) { return std::max<std::size_t>(1u, (chars(s) + kLineChars - 1u) / kLineChars); };
    // The text's lines; one too long for a page alone cut at spaces into pieces of at most half a page, each piece after
    // the first going on with a space where it was cut. A styled page's line (rich_text.h to_styled) begins with U+0001
    // and its kind: a heading's letters are larger and a card has a frame, so they take more of the page.
    struct Piece {
        std::string_view text;
        bool goes_on = false;   // the piece continues the line before it
        std::string_view mark;  // its line's mark, put back when the piece begins a page
        bool tall = false;      // a heading's: twice the rows (its size and the room above it)
        bool framed = false;    // the first line of a card: a row more for the card's frame
    };
    const auto piece_rows = [&rows_of](const Piece& p) { return rows_of(p.text) * (p.tall ? 2u : 1u) + (p.framed ? 1u : 0u); };
    std::vector<Piece> pieces;
    constexpr std::size_t kPieceChars = kLineChars * (kPageLines / 2u);
    char kind_before = 0;
    for (std::size_t at = 0; at <= clean.size();) {
        const std::size_t end = clean.find('\n', at);
        std::string_view line = std::string_view(clean).substr(at, end == std::string::npos ? std::string::npos : end - at);
        at = end == std::string::npos ? clean.size() + 1u : end + 1u;
        const std::string_view mark = line.size() >= 2u && line[0] == '\x01' ? line.substr(0, 2) : std::string_view();
        const char kind = mark.empty() ? 0 : mark[1];
        const bool card = kind == 'N' || kind == 'T' || kind == 'W' || kind == 'n' || kind == 't' || kind == 'w' || kind == 'q';
        const bool before_card = kind_before == 'N' || kind_before == 'T' || kind_before == 'W' || kind_before == 'n' ||
                                 kind_before == 't' || kind_before == 'w' || kind_before == 'q';
        const bool tall = kind == '1' || kind == '2' || kind == '3';
        const bool framed = card && (kind == 'N' || kind == 'T' || kind == 'W' || !before_card ||
                                     (kind == 'q') != (kind_before == 'q'));
        kind_before = kind;
        bool goes_on = false;
        while (chars(line) > kPieceChars || line.size() > kPageBytes / 2u) {
            std::size_t cut = 0;
            for (std::size_t i = 0, counted = 0; i < line.size() && counted < kPieceChars && i < kPageBytes / 2u; ++i) {
                if ((static_cast<unsigned char>(line[i]) & 0xC0u) != 0x80u) ++counted;
                if (line[i] == ' ') cut = i;
            }
            if (cut == 0) {
                // No space: at a character's start.
                cut = std::min(line.size(), kPageBytes / 2u);
                while (cut > 0 && (static_cast<unsigned char>(line[cut]) & 0xC0u) == 0x80u) --cut;
                if (cut == 0) cut = line.size();
            }
            pieces.push_back({line.substr(0, cut), goes_on, mark, tall, framed && !goes_on});
            line = line.substr(cut + (cut < line.size() && line[cut] == ' ' ? 1u : 0u));
            goes_on = true;
        }
        pieces.push_back({line, goes_on, mark, tall, framed && !goes_on});
    }
    std::vector<std::string> pages;
    std::vector<Piece> page;
    std::size_t rows = 0;
    std::size_t bytes = 0;
    const auto flush = [&pages](std::vector<Piece>& lines) {
        while (!lines.empty() && lines.back().text.empty()) lines.pop_back();
        std::string out;
        for (const Piece& p : lines) {
            if (out.empty() && p.goes_on && !p.mark.empty()) {
                out += p.mark;  // a styled line going on at a page's top keeps its kind
                out += p.text;
                continue;
            }
            if (!out.empty() || p.goes_on) out += p.goes_on ? " " : "\n";
            out += p.text;
        }
        if (!out.empty() && out.front() == ' ') out.erase(0, 1);
        if (!out.empty()) pages.push_back(std::move(out));
        lines.clear();
    };
    for (const Piece& piece : pieces) {
        if (page.empty() && piece.text.empty()) continue;  // no page starts with a blank line
        const std::size_t rows_of_piece = piece_rows(piece);
        // A piece is at most half a page: the first keeps room for one however much a header takes.
        const std::size_t page_lines = pages.empty() ? std::max(kPageLines - std::min(first_page_taken, kPageLines), kPageLines / 2u) : kPageLines;
        if (!page.empty() && (rows + rows_of_piece > page_lines || bytes + piece.text.size() + 1u > kPageBytes)) {
            // The page ends at its last blank line when that keeps at least half of it, so a paragraph stays whole.
            std::size_t keep = page.size();
            for (std::size_t i = page.size(); i-- > 1u;) {
                if (page[i].text.empty()) {
                    if (i * 2u >= page.size()) keep = i;
                    break;
                }
            }
            // A heading goes with the text under it: one left last on the page (and the blank lines after it) moves to
            // the next page (MODQA-032: page 1 ended with "Golden Coins" and its text began page 2).
            for (std::size_t last = keep; last > 1u;) {
                while (last > 1u && page[last - 1u].text.empty()) --last;
                if (last > 1u && page[last - 1u].tall && !page[last - 1u].goes_on) {
                    keep = --last;
                } else {
                    break;
                }
            }
            std::vector<Piece> rest(page.begin() + static_cast<std::ptrdiff_t>(keep), page.end());
            page.resize(keep);
            flush(page);
            while (!rest.empty() && rest.front().text.empty()) rest.erase(rest.begin());
            page = std::move(rest);
            rows = 0;
            bytes = 0;
            for (const Piece& p : page) {
                rows += piece_rows(p);
                bytes += p.text.size() + 1u;
            }
        }
        if (page.empty() && piece.text.empty()) continue;
        page.push_back(piece);
        rows += rows_of_piece;
        bytes += piece.text.size() + 1u;
    }
    flush(page);
    return pages;
}

// The download of what the question is about: the denoiser's here, DLSS's and XeSS's by the window.
#if defined(NEBULA_UPDATE_CHECK)
bool start_offered_download() {
    if (s_vendor_upscaler != kDenoiserOffer) return host_window::start_vendor_install(s_vendor_upscaler);
    const std::filesystem::path folder = galaxy::nrd_download_directory();
    return !folder.empty() && galaxy::vendor_download::start(galaxy::vendor_download::Package::Nrd, folder);
}
void cancel_offered_download() {
    if (s_vendor_upscaler != kDenoiserOffer) return host_window::cancel_vendor_install();
    galaxy::vendor_download::cancel();
}
host_window::VendorInstall poll_offered_download(unsigned& percent) {
    using galaxy::vendor_download::State;
    if (s_vendor_upscaler != kDenoiserOffer) return host_window::poll_vendor_install(percent);
    const galaxy::vendor_download::Progress progress = galaxy::vendor_download::progress();
    percent = progress.total_bytes != 0u ? static_cast<unsigned>(progress.done_bytes * 100u / progress.total_bytes) : 0u;
    if (progress.state == State::Running || progress.state == State::Idle) return host_window::VendorInstall::Running;
    galaxy::vendor_download::acknowledge();
    return progress.state == State::Done       ? host_window::VendorInstall::Done
           : progress.state == State::Canceled ? host_window::VendorInstall::Canceled
                                               : host_window::VendorInstall::Failed;
}
void fetch_offered_license() {
    if (s_vendor_upscaler != kDenoiserOffer) return host_window::fetch_vendor_license(s_vendor_upscaler);
    galaxy::vendor_download::fetch_license(galaxy::vendor_download::Package::Nrd);
}
host_window::VendorLicense offered_license(std::string& text) {
    if (s_vendor_upscaler != kDenoiserOffer) return host_window::vendor_license(text);
    galaxy::vendor_download::License license = galaxy::vendor_download::license();
    if (license.ready) text = std::move(license.text);
    return license.ready    ? host_window::VendorLicense::Ready
           : license.failed ? host_window::VendorLicense::Failed
                            : host_window::VendorLicense::Loading;
}
bool denoiser_download_offline() { return galaxy::vendor_download::last_failure() == galaxy::vendor_download::Failure::Offline; }
unsigned denoiser_megabytes() { return galaxy::vendor_download::download_megabytes(galaxy::vendor_download::Package::Nrd); }
#else
bool start_offered_download() { return host_window::start_vendor_install(s_vendor_upscaler); }
void cancel_offered_download() { host_window::cancel_vendor_install(); }
host_window::VendorInstall poll_offered_download(unsigned& percent) { return host_window::poll_vendor_install(percent); }
void fetch_offered_license() { host_window::fetch_vendor_license(s_vendor_upscaler); }
host_window::VendorLicense offered_license(std::string& text) { return host_window::vendor_license(text); }
bool denoiser_download_offline() { return false; }
unsigned denoiser_megabytes() { return 0u; }
#endif

// The vendor questions' keys: Enter/Y, Backspace/X and Esc/B; other keys wait for an answer.
bool dlss_prompt_key(std::uintptr_t key, bool was_down) {
    if (!vendor_prompting()) {
        return false;
    }
    if (was_down) {
        return true;
    }
    switch (s_vendor_offer) {
    case VendorOffer::Ask:
        if (key == VK_ESCAPE) {
            vendor_revert_draft();
            s_vendor_offer = VendorOffer::None;
        } else if (key == VK_BACK) {
            fetch_offered_license();
            s_license_pages.clear();
            s_license_page = 0u;
            s_vendor_offer = VendorOffer::License;
        } else if (key == VK_RETURN) {
            if (start_offered_download()) {
                s_vendor_percent.store(0u, std::memory_order_relaxed);
                s_vendor_downloading.store(true, std::memory_order_release);
                s_vendor_offer = VendorOffer::Downloading;
                std::cerr << "[download] started\n";
            } else {
                vendor_fail("could not start");
            }
        }
        break;
    case VendorOffer::License:
        if (key == VK_ESCAPE) {
            s_vendor_offer = VendorOffer::Ask;
        } else if (key == VK_BACK && s_license_page > 0u) {
            --s_license_page;
        } else if (key == VK_RETURN && s_license_page + 1u < s_license_pages.size()) {
            ++s_license_page;
        }
        break;
    case VendorOffer::Downloading:
        if (key == VK_ESCAPE) {
            cancel_offered_download();
        }
        break;
    case VendorOffer::Ready:
        if (key == VK_ESCAPE) {
            s_vendor_offer = VendorOffer::None;
        } else if (key == VK_RETURN) {
            s_vendor_offer = VendorOffer::None;
            if (host_window::restart_game(host_window::Restart::Start)) {
                std::cerr << "[download] restarting\n";
            } else {
                show_controls_message("COULD NOT RESTART");
            }
        }
        break;
    case VendorOffer::NotInstalled:
        if (key == VK_ESCAPE || key == VK_RETURN) {
            s_vendor_offer = VendorOffer::None;
        }
        break;
    default:
        break;
    }
    return true;
}

// After changes that take a restart were applied (mods): Enter,
// Space or Y restarts the game now; Escape, Backspace or B keeps them for the next start. Every other key waits for
// the answer.
bool restart_ask_key(std::uintptr_t key, bool was_down) {
    if (!restart_asking()) return false;
    if (was_down) return true;
    if (key == VK_RETURN || key == VK_SPACE) {
        s_mods_restart_ask.store(false, std::memory_order_release);
        const bool record = s_diagnostics_ask.exchange(false, std::memory_order_acq_rel);
        if (host_window::restart_game(record ? host_window::Restart::Diagnostics : host_window::Restart::Start)) {
            std::cerr << (record ? "[settings] restarting into a diagnostics run\n" : "[settings] restarting\n");
        } else {
            show_controls_message("COULD NOT RESTART");
        }
    } else if (key == VK_ESCAPE || key == VK_BACK) {
        s_mods_restart_ask.store(false, std::memory_order_release);
        s_diagnostics_ask.store(false, std::memory_order_release);
    }
    return true;
}

// Render thread, every frame: follows the download, publishing its percent and its end. It takes no settings lock: the
// menu applies the end (take_vendor_install) (P-306).
void poll_dlss_download() {
    if (!s_vendor_downloading.load(std::memory_order_acquire)) {
        return;
    }
    unsigned percent = 0u;
    const host_window::VendorInstall install = poll_offered_download(percent);
    s_vendor_percent.store(percent, std::memory_order_relaxed);
    if (install == host_window::VendorInstall::Running) {
        return;
    }
    s_vendor_finished.store(install, std::memory_order_release);
    s_vendor_downloading.store(false, std::memory_order_release);
}

// Under s_native_settings_mutex: the license once it arrived, in pages.
void take_vendor_license() {
    if (s_vendor_offer == VendorOffer::License && s_license_pages.empty()) {
        std::string text;
        if (offered_license(text) == host_window::VendorLicense::Ready) {
            s_license_pages = license_pages(text);
        }
    }
}

// Under s_native_settings_mutex: the download's end. The files are there now and no setting changes by itself (S-7): the
// upscaler the player asked for, if they still do, is a change waiting for Apply.
void take_vendor_install() {
    const host_window::VendorInstall install =
        s_vendor_finished.exchange(host_window::VendorInstall::Running, std::memory_order_acq_rel);
    if (install == host_window::VendorInstall::Running) {
        return;
    }
    if (install == host_window::VendorInstall::Canceled) {
        vendor_revert_draft();
        s_vendor_offer = VendorOffer::None;
        std::cerr << "[download] stopped\n";
        return;
    }
    if (install != host_window::VendorInstall::Done) {
        vendor_fail(s_vendor_upscaler == kDenoiserOffer && denoiser_download_offline() ? "no internet connection" : "download failed");
        return;
    }
    if (s_vendor_upscaler == kDenoiserOffer) {
        s_denoiser_downloaded = true;
        std::cerr << "[download] the ray tracing denoiser is installed; it starts with the next launch\n";
        if (std::exchange(s_denoiser_apply, false)) {
            // The Apply that waited; its end asks for the restart (ask_denoiser_restart).
            s_vendor_offer = VendorOffer::None;
            apply_native_settings_draft();
        } else {
            s_vendor_offer = denoiser_wanted(s_transaction.base().config.render) ? VendorOffer::Ready : VendorOffer::None;
        }
        return;
    }
    (s_vendor_upscaler == 3u ? s_dlss_installed_now : s_xess_installed_now) = true;
    if (s_vendor_for_part) {
        // Ray Reconstruction or Frame Generation is chosen already: it starts with the game.
        s_vendor_for_part = false;
        s_vendor_offer = VendorOffer::Ready;
        std::cerr << "[download] installed; it starts with the next launch\n";
        return;
    }
    s_vendor_offer = VendorOffer::None;
    show_controls_message(s_vendor_upscaler == 3u ? "DLSS IS INSTALLED. APPLY TO USE IT" : "XESS IS INSTALLED. APPLY TO USE IT");
    std::cerr << "[download] installed; it starts with the next launch once applied\n";
}

// What the question's download reads: the files missing from the folder (an older DLSS folder: Ray Reconstruction's
// alone), the whole package when none is there yet.
unsigned vendor_question_megabytes() {
    if (s_vendor_upscaler == kDenoiserOffer) return denoiser_megabytes();
    const unsigned missing = host_window::vendor_missing_megabytes(s_vendor_upscaler);
    return missing != 0u ? missing : host_window::vendor_megabytes(s_vendor_upscaler);
}

// The overlay's line for these questions.
std::string dlss_footer(std::uint64_t now_ms, bool& error) {
    const std::string name = s_vendor_upscaler == kDenoiserOffer ? "DENOISER" : s_vendor_upscaler == 3u ? "NVIDIA DLSS" : "INTEL XESS";
    switch (s_vendor_offer) {
    case VendorOffer::Ask:
        return "DOWNLOAD " + name + " (" + std::to_string(vendor_question_megabytes()) + " MB)? ENTER/Y YES  ESC/B NO";
    case VendorOffer::License:
        return name + " LICENSE";
    case VendorOffer::Downloading:
        return "DOWNLOADING " + name + " " + std::to_string(s_vendor_percent.load(std::memory_order_relaxed)) + "%";
    case VendorOffer::Ready:
        return name + " READY. RESTART NOW? ENTER/Y YES  ESC/B LATER";
    case VendorOffer::Failed:
        if (now_ms < s_vendor_failed_until_ms) {
            error = true;
            return name + " WAS NOT INSTALLED";
        }
        s_vendor_offer = VendorOffer::None;
        return {};
    case VendorOffer::NotInstalled:
        error = true;
        return name + " WAS NOT INSTALLED";
    default:
        return {};
    }
}

// The offer as the menu's status: its questions, the download, a failure for a moment; Help when there is none.
NativeSettingsStatus dlss_status(std::uint64_t now_ms) {
    bool error = false;
    if (dlss_footer(now_ms, error).empty()) {
        return NativeSettingsStatus::Help;
    }
    const bool dlss = s_vendor_upscaler == 3u;
    if (s_vendor_upscaler == kDenoiserOffer && s_vendor_offer != VendorOffer::License) {
        return s_vendor_offer == VendorOffer::Ask           ? NativeSettingsStatus::DenoiserAsk
               : s_vendor_offer == VendorOffer::Downloading ? NativeSettingsStatus::DenoiserInstalling
               : s_vendor_offer == VendorOffer::Ready       ? NativeSettingsStatus::DenoiserRestart
                                                            : NativeSettingsStatus::DenoiserNotInstalled;
    }
    switch (s_vendor_offer) {
    case VendorOffer::Ask: return dlss ? NativeSettingsStatus::DlssAsk : NativeSettingsStatus::XessAsk;
    case VendorOffer::License: return NativeSettingsStatus::License;
    case VendorOffer::Downloading: return dlss ? NativeSettingsStatus::DlssInstalling : NativeSettingsStatus::XessInstalling;
    case VendorOffer::Ready: return dlss ? NativeSettingsStatus::DlssRestart : NativeSettingsStatus::XessRestart;
    default: return dlss ? NativeSettingsStatus::DlssFailed : NativeSettingsStatus::XessFailed;
    }
}

// What the question says with it.
void fill_vendor_view(NativeSettingsView& view) {
    switch (s_vendor_offer) {
    case VendorOffer::Ask:
        view.status_number = static_cast<int>(vendor_question_megabytes());
        break;
    case VendorOffer::Downloading:
        view.status_number = static_cast<int>(s_vendor_percent.load(std::memory_order_relaxed));
        break;
    case VendorOffer::NotInstalled:
        view.status_number = denoiser_download_offline() ? 1 : 0;
        break;
    case VendorOffer::License:
        if (s_license_page < s_license_pages.size()) {
            view.status_number = static_cast<int>(s_license_page) + 1;
            view.long_text = s_license_pages[s_license_page];
        } else {
            std::string unused;
            view.status_number = offered_license(unused) == host_window::VendorLicense::Failed ? -2 : -1;
        }
        break;
    default:
        break;
    }
}

// The open mod page's ABOUT: its name and description in pages, then its icon and pictures. Nothing to show: nothing.
void open_mod_about() {
    const std::lock_guard<std::mutex> lock(s_mods_mutex);
    const auto it = std::find_if(s_mods.begin(), s_mods.end(), [](const galaxy::mods::ModInfo& m) { return m.id == s_mod_options; });
    if (it == s_mods.end() || !mod_has_about(*it)) return;
    ModAbout about;
    about.id = it->id;
    // Its name (a heading), version and authors, license and home page, then its description: format 1.1's Rich Text
    // (read as luma-validate reads it, rich_text.h) when it has one, styled as the window draws it (MODQA-032), else
    // its summary.
    std::string head = "\x01" "1" + mod_title(*it);
    const auto line = [&head, &it](const char* row, const char* name, const std::string& value) {
        if (value.empty()) return;
        const std::string words = galaxy::modlog::row_words(row, it->id, {{name, value}});
        if (!words.empty()) head += "\n" + words;
    };
    std::string body = it->pack_description;
    std::vector<std::pair<std::string, std::string>> text_pictures;  // the description's own: path, caption
    if (it->luma != nullptr) {
        line("Mods.AboutVersion", "version", it->luma->version);
        line("Mods.AboutBy", "authors", it->pack_author);
        line("Mods.AboutLicense", "license", it->luma->license);
        line("Mods.AboutHome", "link", it->luma->homepage);
    }
    if (!it->pack_about.empty()) {
        std::string text = it->pack_about;
        if (galaxy::luma::is_about_file(text)) {
            // The file as written in the package, at most the language's limit (a longer one reads as too long).
            text.clear();
            std::ifstream in(it->path / galaxy::text_path(it->pack_about), std::ios::binary);
            char chunk[4096];
            while (in && text.size() <= galaxy::rich_text::kMaxText) {
                in.read(chunk, sizeof(chunk));
                text.append(chunk, static_cast<std::size_t>(in.gcount()));
            }
        }
        const galaxy::rich_text::Doc doc = galaxy::rich_text::parse(text);
        const galaxy::rich_text::Labels labels{galaxy::modlog::row_words("Mods.AboutNote", it->id, {}),
                                               galaxy::modlog::row_words("Mods.AboutTip", it->id, {}),
                                               galaxy::modlog::row_words("Mods.AboutWarning", it->id, {})};
        const std::string about_text = galaxy::rich_text::to_styled(doc, labels);
        if (!about_text.empty()) body = about_text;
        for (const galaxy::rich_text::Block& block : doc.blocks) {
            if (block.kind == galaxy::rich_text::Block::Kind::Picture && galaxy::rich_text::picture_path_ok(block.path)) {
                text_pictures.push_back({block.path, block.caption});
            }
        }
    }
    // The banner heads page 1 (rows of it kept for it, NEBULA_ABOUT_HEADER_ROWS). One that can't be read has a page of
    // its own instead, which says why.
    std::filesystem::path banner;
    if (it->luma != nullptr && !it->luma->banner.empty()) {
        banner = it->path / galaxy::text_path(it->luma->banner);
        about.header = read_menu_picture(banner);
    }
    about.pages = license_pages(body.empty() ? head : head + "\n\n" + body, about.header != nullptr ? kAboutHeaderRows : 0u);
    // The banner (when not over page 1), the icon, the listed pictures, then those the description shows; each once,
    // with its caption (MODQA-032: a picture's page showed no words).
    if (it->luma != nullptr) {
        const auto add = [&about, &it, &banner](const std::string& picture, const std::string& caption) {
            const std::filesystem::path file = it->path / galaxy::text_path(picture);
            if (picture.empty() || (about.header != nullptr && file == banner)) return;
            const auto at = std::find(about.pictures.begin(), about.pictures.end(), file);
            if (at == about.pictures.end()) {
                about.pictures.push_back(file);
                about.captions.push_back(mods_ui_text(caption, 120u));
            } else if (const std::size_t i = static_cast<std::size_t>(at - about.pictures.begin()); about.captions[i].empty()) {
                about.captions[i] = mods_ui_text(caption, 120u);
            }
        };
        add(it->luma->banner, {});
        add(it->luma->icon, {});
        for (std::size_t p = 0; p < it->luma->pictures.size(); ++p) {
            add(it->luma->pictures[p], p < it->luma->captions.size() ? it->luma->captions[p] : std::string());
        }
        for (const auto& [picture, caption] : text_pictures) add(picture, caption);
    }
    s_mod_about = std::move(about);
}

// One mod-log entry in ABOUT's window: who wrote it, its place, then its whole text, in pages. The entry is the one at
// `at` in the log as it is now (a row's key keeps the number; the log only grows while the menu is up).
void open_log_entry(std::size_t at) {
    const std::vector<galaxy::modlog::PageEntry> entries = galaxy::modlog::entries();
    if (at >= entries.size()) return;
    const galaxy::modlog::PageEntry entry = galaxy::ui::grouped_log_entry(entries, at);
    std::string head = log_source(entry);
    const std::string place = log_place(entry);
    if (!place.empty()) head += (head.empty() ? "" : "  ") + place;
    ModAbout about;
    about.id = entry.mod;
    about.pages = license_pages(head.empty() ? entry.text : head + "\n\n" + entry.text);
    galaxy::modlog::entry_fact(entry.mod, static_cast<std::uint32_t>(about.pages.size()), entry.text);
    const std::lock_guard<std::mutex> lock(s_mods_mutex);
    s_mod_about = std::move(about);
}

// A text shown whole in the ABOUT window, a page at a time (an import's finding).
void open_text_page(const std::string& id, const std::string& text) {
    ModAbout about;
    about.id = id;
    about.pages = license_pages(text);
    const std::lock_guard<std::mutex> lock(s_mods_mutex);
    s_mod_about = std::move(about);
}

// The modpack the mod `id` is a member of; empty for a mod of its own. With s_mods_mutex held.
std::string pack_of_locked(const std::string& id) {
    const galaxy::mods::ModInfo* const found = mod_by_id_locked(id);
    return found != nullptr ? found->pack_id : std::string();
}

// REMOVE on the open mod page: asked first. A mod this session started with stays until the game restarts without it
// (its files are read while the game plays); a modpack's member asks about the whole pack, which stays while any of
// its members was started.
void ask_mod_remove() {
    const std::lock_guard<std::mutex> lock(s_mods_mutex);
    if (s_mod_options.empty()) return;
    // An import may be writing this mod's folder: removal waits for it to end.
    if (s_mod_import_busy.load(std::memory_order_acquire)) {
        show_controls_message("AN IMPORT IS RUNNING: TRY AGAIN WHEN IT ENDS");
        return;
    }
    if (const galaxy::mods::ModInfo* const open = mod_by_id_locked(s_mod_options); open != nullptr && open->mandatory) {
        show_controls_message("THE DEV TOOLKIT STAYS WHILE DEV MODE RUNS");
        return;
    }
    const galaxy::mods::SessionMods session = galaxy::mods::session_mods();
    const std::string pack = pack_of_locked(s_mod_options);
    const std::string member_prefix = pack + "+";
    const bool started = std::any_of(session.active.begin(), session.active.end(), [&](const std::string& active) {
        return active == s_mod_options || (!pack.empty() && active.starts_with(member_prefix));
    });
    if (started) {
        show_controls_message("IN USE UNTIL NEBULA RESTARTS: TURN IT OFF AND RESTART FIRST");
        return;
    }
    s_mod_remove_ask = s_mod_options;
}

// RESET PACK on a modpack member's page: every member back to the pack author's choices, in the draft; the answers about
// code and permissions stay.
void reset_open_pack() {
    const std::lock_guard<std::mutex> lock(s_mods_mutex);
    const std::string pack = pack_of_locked(s_mod_options);
    if (pack.empty()) return;
    galaxy::mods::reset_pack(s_mods_draft, pack);
    refresh_overlaps_locked();
    show_controls_message("PACK RESET TO ITS DEFAULTS");
}

// Either is up on the MODS page. Left otherwise (the menu closed with F1 and opened on another page): both end.
bool mod_question_up() {
    const std::lock_guard<std::mutex> lock(s_mods_mutex);
    if (s_native_settings_tab.load(std::memory_order_relaxed) % kNativeSettingsTabCount != kModsTab) {
        s_mod_about.reset();
        s_mod_remove_ask.clear();
        s_mod_forget_ask.clear();
        s_mod_reset_ask.clear();
        s_profile_delete_ask.reset();
        if (s_mod_color) close_mod_color_locked(false);
    }
    return s_mod_about.has_value() || !s_mod_remove_ask.empty() || !s_mod_forget_ask.empty() || s_profile_delete_ask.has_value() ||
           !s_mod_reset_ask.empty() || s_mod_color.has_value();
}

// The ABOUT window's keys: Enter, Space or Y the next page, Backspace or X the one before, Escape, B or F1 back to the
// mod's page. REMOVE's: Enter, Space or Y removes it (to the recycle bin where there is one) and goes back to the lists,
// Escape, Backspace, B or F1 keeps it. Every other key waits.
bool mod_question_key(std::uintptr_t key, bool was_down) {
    if (!mod_question_up()) return false;
    std::unique_lock<std::mutex> lock(s_mods_mutex);
    if (s_mod_about) {
        if (was_down) return true;
        ModAbout& about = *s_mod_about;
        const unsigned count = static_cast<unsigned>(about.pages.size() + about.pictures.size());
        if (key == VK_ESCAPE || key == VK_F1) {
            s_mod_about.reset();
        } else if (key == VK_BACK && about.page > 0u) {
            --about.page;
        } else if ((key == VK_RETURN || key == VK_SPACE) && about.page + 1u < count) {
            ++about.page;
        }
        return true;
    }
    if (!s_mod_forget_ask.empty()) {
        // FORGET's: Enter, Space or Y drops what the removed mod kept (services/mods.md 8: its numbers at once, its
        // saved data at each file's next save; one Note Mods.Forgotten), Escape, Backspace or B keeps it.
        if (was_down) return true;
        if (key == VK_RETURN || key == VK_SPACE) {
            const std::string id = s_mod_forget_ask;
            s_mod_forget_ask.clear();
            lock.unlock();
            galaxy::luma_mods::forget(id);
            {
                const std::lock_guard<std::mutex> relock(s_mods_mutex);
                s_mods_kept_read = false;  // read again after the forget, so the row is gone
            }
            const std::vector<SettingsRow> after = mods_page(s_settings_draft);
            const auto next = std::find_if(after.begin(), after.end(),
                                           [](const SettingsRow& r) { return r.key.rfind("kept:", 0) == 0; });
            if (next != after.end()) select_mods_row(s_settings_draft, next->key);
        } else if (key == VK_ESCAPE || key == VK_BACK) {
            s_mod_forget_ask.clear();
        }
        return true;
    }
    if (s_mod_color) {
        // The colour picker: the arrows move the part the focus is on (held, they go on), Tab or the shoulders the
        // focus, Enter, Space or A keeps the colour, Escape, Backspace or B puts the old one back.
        nebula_color::Pick& pick = s_mod_color->pick;
        const int dx = key == VK_RIGHT ? 1 : key == VK_LEFT ? -1 : 0;
        const int dy = key == VK_UP ? 1 : key == VK_DOWN ? -1 : 0;
        if (dx != 0 || dy != 0) {
            nebula_color::step(pick, dx, dy);
            take_mod_color_locked();
        } else if (!was_down && (key == VK_TAB || key == VK_NEXT || key == VK_PRIOR)) {
            nebula_color::next_area(pick, key == VK_PRIOR ? -1 : 1);
        } else if (!was_down && (key == VK_RETURN || key == VK_SPACE || key == galaxy::input::settings_pad::kKeyAccept)) {
            close_mod_color_locked(true);
        } else if (!was_down && (key == VK_ESCAPE || key == VK_BACK)) {
            close_mod_color_locked(false);
        }
        return true;
    }
    if (!s_mod_reset_ask.empty()) {
        // RESET TO DEFAULTS: Enter, Space or Y puts that mod's options back (kept with Apply, as a change of any),
        // Escape, Backspace or B keeps them.
        if (was_down) return true;
        if (key == VK_RETURN || key == VK_SPACE) {
            if (galaxy::mods::ModInfo* const found = mod_by_id_locked(s_mod_reset_ask)) galaxy::mods::reset_mod_options(*found);
            s_mod_reset_ask.clear();
        } else if (key == VK_ESCAPE || key == VK_BACK) {
            s_mod_reset_ask.clear();
        }
        return true;
    }
    if (s_profile_delete_ask) {
        if (was_down) return true;
        if (key == VK_RETURN || key == VK_SPACE) {
            const unsigned profile = *std::exchange(s_profile_delete_ask, std::nullopt);
            const bool deleted = galaxy::mods::delete_mod_profile(profile);
            s_profile_text.clear();
            lock.unlock();
            if (!deleted) show_controls_message("THE PROFILE COULD NOT BE DELETED");
        } else if (key == VK_ESCAPE || key == VK_BACK) {
            s_profile_delete_ask.reset();
        }
        return true;
    }
    if (s_mod_remove_ask.empty()) return false;
    if (was_down) return true;
    if (key == VK_RETURN || key == VK_SPACE) {
        const std::string id = s_mod_remove_ask;
        s_mod_remove_ask.clear();
        std::string message;
        const std::string pack = pack_of_locked(id);
        // Off the lock: a pack of thousands of files takes a while, and the page goes on drawing.
        lock.unlock();
        const bool removed = pack.empty() ? galaxy::mods::remove_mod(galaxy::mods::mods_folder(), id, &message)
                                          : galaxy::mods::remove_pack(galaxy::mods::mods_folder(), pack, &message);
        std::cerr << "[settings] mod remove: " << message << '\n';
        if (removed) {
            lock.lock();
            s_mod_options.clear();
            s_mod_held.clear();
            // Gone from the lists at once; what else the folder holds now comes with the read.
            const auto gone = [&](const galaxy::mods::ModInfo& mod) { return pack.empty() ? mod.id == id && !mod.mandatory : mod.pack_id == pack; };
            std::erase_if(s_mods, gone);
            std::erase_if(s_mods_saved, gone);
            s_mods_kept_read = false;
            refresh_overlaps_locked();
            apply_live_mods();
            s_mods_read.ask();
            lock.unlock();
        }
        {
            const std::lock_guard<std::mutex> import_lock(s_mod_import_mutex);
            s_mod_import_message = message;
        }
        if (removed) select_mods_row(s_settings_draft, "buttons");
    } else if (key == VK_ESCAPE || key == VK_BACK) {
        s_mod_remove_ask.clear();
    }
    return true;
}

// The ABOUT window or the REMOVE question as the menu's status; false when neither is up. A page's picture is read on
// its own thread; until it is in, the page says it loads.
bool fill_mod_question_view(NativeSettingsView& view) {
    const std::lock_guard<std::mutex> lock(s_mods_mutex);
    if (!s_mod_forget_ask.empty()) {
        view.status = NativeSettingsStatus::ModForgetAsk;
        view.status_text = s_mod_forget_ask;  // its folder is gone: its id is what names it
        return true;
    }
    if (s_mod_color) {
        char text[10];
        char state[64];
        nebula_color::write_text(s_mod_color->pick, text);
        nebula_color::write_state(s_mod_color->pick, state);
        view.status = NativeSettingsStatus::ModColor;
        view.status_text = s_mod_color->name + "\n" + text;
        view.long_text = state;
        return true;
    }
    if (!s_mod_reset_ask.empty()) {
        view.status = NativeSettingsStatus::ModResetAsk;
        if (const galaxy::mods::ModInfo* const mod = mod_by_id_locked(s_mod_reset_ask)) view.status_text = mod_title(*mod);
        return true;
    }
    if (s_profile_delete_ask) {
        view.status = NativeSettingsStatus::ModForgetAsk;
        view.status_number = 1;
        view.status_text = profile_name(s_profile_delete_ask);
        return true;
    }
    if (!s_mod_remove_ask.empty()) {
        view.status = NativeSettingsStatus::ModRemoveAsk;
        // 2 more for a modpack's member: the question names the pack and its members.
        view.status_number = pack_of_locked(s_mod_remove_ask).empty() ? 0 : 2;
#if defined(_WIN32)
        view.status_number += 1;
#endif
        return true;
    }
    if (!s_mod_about) return false;
    ModAbout& about = *s_mod_about;
    view.status = NativeSettingsStatus::ModAbout;
    view.status_number = static_cast<int>(about.page) + 1;
    if (about.page < about.pages.size()) {
        view.long_text = about.pages[about.page];
        if (about.page == 0u && about.header != nullptr) {
            view.picture = about.header;
            view.picture_header = true;
        }
        return true;
    }
    const std::size_t picture = about.page - about.pages.size();
    if (picture >= about.pictures.size()) return true;
    if (picture < about.captions.size()) view.long_text = about.captions[picture];
    if (about.picture_page != about.page) {
        // A page turned while one was read: that one is waited for (it is never more than a moment).
        if (about.reading.valid()) about.reading.wait();
        about.picture.reset();
        about.unreadable = false;
        about.missing = false;
        about.picture_page = about.page;
        about.reading = std::async(std::launch::async, read_menu_picture, about.pictures[picture]);
    }
    if (about.reading.valid() && about.reading.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
        about.picture = about.reading.get();
        about.unreadable = about.picture == nullptr;
        std::error_code exists_error;
        about.missing = about.unreadable && !std::filesystem::is_regular_file(about.pictures[picture], exists_error);
    }
    // No picture to show: the page's number with what keeps it away (nebula_game_api.h MOD_ABOUT).
    const int page_number = static_cast<int>(about.page) + 1;
    if (about.unreadable) {
        view.status_number = -(page_number * 4 + (about.missing ? 3 : 2));
    } else if (about.picture == nullptr) {
        view.status_number = -(page_number * 4 + 1);
    }
    view.picture = about.picture;
    return true;
}

}  // namespace

}  // namespace galaxy::render
namespace galaxy::ui {
MenuState menu_state() {
    const std::lock_guard<std::recursive_mutex> lock(render::s_native_settings_mutex);
    MenuState state;
    state.drawn = render::s_settings_drawn_by_game.load(std::memory_order_acquire);
    state.tab = render::s_native_settings_tab.load(std::memory_order_relaxed) % render::kNativeSettingsTabCount;
    if (!render::s_native_settings_visible.load(std::memory_order_relaxed)) return state;
    state.flow = render::settings_flow();
    if (render::settings_page_tab(state.tab)) {
        for (const SettingsRow& row : render::settings_page(state.tab, render::s_settings_draft, render::s_runtime_draft,
                                                            render::get_render_feature_caps())) {
            state.row_keys.push_back(row.key);
        }
    }
    return state;
}
void set_device_rebuild(DeviceRebuild rebuild) { render::s_device_rebuild.store(rebuild, std::memory_order_release); }
const SettingsTransaction& menu_settings() { return render::s_transaction; }
}  // namespace galaxy::ui
namespace galaxy::render {

bool native_settings_mods_changed() {
    return mods_restart_pending();
}

namespace host_window {

// Queues a save of the settings files when something changed; never waits on the disk.
bool flush_native_settings_if_dirty() {
    return s_settings_save.queue();
}

SceneExtents scene_extents(const RenderConfig& render, Extent output, unsigned largest) {
    note_output_lines(output.second);
    note_max_dimension(largest);
    // AUTO follows what the device turns out to run (an upscaler loads after the first frames).
    if (render.chosen.upscaler == UpscalerChoice::Auto) {
        set_auto_upscaler(ui::best_upscaler(graphics_capabilities(), render.ray_tracing_enabled));
    }
    return render::scene_extents(render, output, largest);
}

// Exit paths: the save asked of the model's thread and waited for, at most 5 s; nothing is written beside it (P-306).
void save_native_settings_now() {
    save_mod_option_writes();
    if (s_settings_save.save_now(std::chrono::seconds(5)) == ui::SettingsSaveModel::SaveNow::Late) {
        std::cerr << "[settings] the settings' save still runs after 5 s: it ends on its own thread\n";
    }
    // An Apply it wrote runs for what is left of the session; whoever holds the lock does that itself.
    if (const std::unique_lock<std::recursive_mutex> lock(s_native_settings_mutex, std::try_to_lock); lock.owns_lock()) {
        settle_settings_apply(false);
    }
}

namespace {
// config.ini can be written while the game runs (Nebula Settings, a text editor). The game loads it only when the player
// says so: the first pages show a row that asks (S-17), and until it is answered the file stays as it was found. Looked at
// twice a second on the settings' own thread (s_settings_save), between its saves.
void look_at_render_config_file() {
    // A save asked for since would read as a change made outside the game.
    if (s_settings_save.pending() || s_transaction.step() != ui::SettingsTransaction::Step::Idle) return;
    // A settings file held at the game's start is read as soon as it can be: what it holds is the player's.
    static_cast<void>(read_held_render_config());
    static_cast<void>(galaxy::read_held_runtime_settings());
    const bool changed = render_config_changed_outside();
    if (changed && !s_config_changed_outside.exchange(changed, std::memory_order_acq_rel)) {
        std::cerr << "[settings] config.ini was changed outside the game: the settings ask whether to load it\n";
    } else if (!changed) {
        s_config_changed_outside.store(false, std::memory_order_release);
    }
}
}  // namespace

// The render thread's only part: starting the watch, once (a flag's load after that). It never takes the settings'
// lock or reads their files.
void watch_render_config_file() {
    static std::atomic<bool> s_watching{false};
    if (s_watching.load(std::memory_order_relaxed) || s_watching.exchange(true, std::memory_order_relaxed)) {
        return;
    }
    s_settings_save.watch(look_at_render_config_file, std::chrono::milliseconds(500));
}

// A renderer chosen in Nebula Settings during the session that is not the one the game runs on.
bool renderer_change_pending(const RenderFeatureCaps& caps) {
    const ui::RendererPickerView view = renderer_picker_view(caps);
    return view.choose && view.checked && ui::shown_renderer(view) != view.running;
}

// A GPU chosen in Nebula Settings during the session that is not the one the game runs on.
bool gpu_change_pending(const RenderConfig& render, const RenderFeatureCaps& caps) {
    const std::string next = next_start_gpu();
    return next != render.gpu.data() &&
           next != gpu_identity(caps.adapter_vendor_id, caps.adapter_device_id, caps.adapter_subsys_id);
}

bool hidden_window_mode_enabled() {
    return ::galaxy::launch_args().started_hidden;
}

NativeSettingsView build_native_settings_view();

void open_native_settings(unsigned page) {
    const std::lock_guard<std::recursive_mutex> lock(s_native_settings_mutex);
    if (!ui::settings_tab_shown(page % kNativeSettingsTabCount, advanced_shown(), ::galaxy::mod_support())) page = 0u;
    s_native_settings_tab.store(page % kNativeSettingsTabCount, std::memory_order_relaxed);
    s_native_settings_row.store(0u, std::memory_order_relaxed);
    s_native_settings_button_row.store(~0u, std::memory_order_relaxed);
    set_native_settings_visible(true);
    // Past the page's headings, as when the menu opens: a page opened over the open menu (benchmark results, the
    // language's General, a harness step) kept row 0, a heading on Display and Accessibility, and no row showed the focus.
    settle_native_settings_row();
}

bool use_touch_controls() {
    const std::lock_guard<std::recursive_mutex> lock(s_native_settings_mutex);
    if (s_native_settings_visible.load(std::memory_order_relaxed)) return false;
    settle_settings_apply(false);
    if (s_transaction.step() != ui::SettingsTransaction::Step::Idle || pending_settings_changes() != 0u) return false;
    const RuntimeInputMode mode = get_runtime_settings().input_mode;
    if (mode != RuntimeInputMode::Controller && !galaxy::is_wii_remote_mode(mode)) return false;
    s_input_mode_draft = RuntimeInputMode::Phone;
    std::cerr << "[settings] the touch controls asked for on the screen: input mode phone\n";
    apply_native_settings_draft();
    // Written and published now: the game's lost-controller message goes at the next step.
    settle_settings_apply(true);
    return get_runtime_settings().input_mode == RuntimeInputMode::Phone;
}

bool choose_native_settings_row(const std::string& label) {
    const std::lock_guard<std::recursive_mutex> lock(s_native_settings_mutex);
    const unsigned tab = s_native_settings_tab.load(std::memory_order_relaxed) % kNativeSettingsTabCount;
    if (!s_native_settings_visible.load(std::memory_order_relaxed) || !settings_page_tab(tab)) return false;
    const std::vector<ui::SettingsRow> page = settings_page(tab, s_settings_draft, s_runtime_draft, get_render_feature_caps());
    for (std::size_t row = 0u; row < page.size(); ++row) {
        if (page[row].heading || page[row].label != label) continue;
        end_controls_capture();
        s_native_settings_button_row.store(~0u, std::memory_order_relaxed);
        s_native_settings_row.store(static_cast<unsigned>(row), std::memory_order_relaxed);
        return true;
    }
    return false;
}

void mods_scanned_at_start(std::vector<galaxy::mods::ModInfo> mods) {
    const std::lock_guard<std::mutex> lock(s_mods_mutex);
    if (!s_mods_scanned) s_mods_at_start = std::move(mods);
}

bool open_native_settings_for_waiting_code() {
    {
        const std::lock_guard<std::mutex> lock(s_mods_mutex);
        (void)mods_list();
        if (first_code_to_allow_locked() == nullptr) return false;
    }
    open_native_settings(kModsTab);
    return true;
}

void open_native_settings_results(const std::filesystem::path& result) {
    const std::lock_guard<std::recursive_mutex> lock(s_native_settings_mutex);
    open_native_settings(kSystemTab);
    if (!ui::benchmark_menu::open_results(result)) {
        std::cerr << "[settings] the benchmark's result could not be read: SYSTEM opened\n";
    }
}

void native_settings_present() {
    poll_dlss_download();
}

// The hints show the buttons the icons do: a chosen style whatever is in hand (the keyboard's: its keys), else what
// the player last used. NEBULA_SETTINGS_INPUT_*.
static unsigned hint_input() {
    const ButtonIcons icons = get_runtime_settings().button_icons;
    if (icons == ButtonIcons::Xbox || icons == ButtonIcons::Nintendo || icons == ButtonIcons::PlayStation) {
        return icons == ButtonIcons::Xbox ? 1u : icons == ButtonIcons::Nintendo ? 2u : 3u;
    }
    const auto device = galaxy::host::last_input_device();
#if defined(NEBULA_SETTINGS_PHONE)
    // Touch: no keys or buttons to name.
    if (icons == ButtonIcons::Auto && !device) return 4u;  // NEBULA_SETTINGS_INPUT_TOUCH
#endif
    if (!device || icons == ButtonIcons::Keyboard) return 0u;
    switch (device->scheme) {
    case galaxy::input::ControlScheme::Keyboard: return 0u;
    case galaxy::input::ControlScheme::SwitchPro:
    case galaxy::input::ControlScheme::SwitchPro2: return 2u;
    case galaxy::input::ControlScheme::PlayStation: return 3u;
    default: return 1u;
    }
}

// The menu as it stands: its pages, the open page's rows (label, value, a heading or not, whether it changes), the
// selection and what the line under the page says, in the order the overlay always chose it. Takes the menu's lock.
NativeSettingsView build_native_settings_view() {
    NativeSettingsView view;
    for (const unsigned shown : shown_tabs()) {
        view.pages.push_back(kNativeSettingsTabNames[shown]);
    }
    view.controls_page = shown_position(kControlsTab);
    view.input = hint_input();
    view.open = s_native_settings_visible.load(std::memory_order_relaxed);
    const unsigned tab = s_native_settings_tab.load(std::memory_order_relaxed) % kNativeSettingsTabCount;
    view.page = shown_position(tab);
    // A download that ended is applied whether or not the menu shows (its setting and its save).
    if (s_vendor_finished.load(std::memory_order_acquire) != VendorInstall::Running) {
        const std::lock_guard<std::recursive_mutex> lock(s_native_settings_mutex);
        take_vendor_install();
    }
    if (!view.open) {
        return view;
    }
    const std::lock_guard<std::recursive_mutex> settings_lock(s_native_settings_mutex);
    take_vendor_license();
    settle_settings_apply(false);
    expire_display_confirmation();
    expire_controls_capture();
    // The page's rows, or the CONTROLS rows and the mods' actions, made once for the count and every row (P-088).
    std::vector<ControlsRowInfo> controls;
    std::vector<galaxy::input::mod_actions::Listed> actions;
    if (tab == kControlsTab) {
        refresh_controls_devices(false);
        controls = controls_rows();
        keep_controls_selection(controls);
        if (std::any_of(controls.begin(), controls.end(),
                        [](const ControlsRowInfo& info) { return info.kind == ControlsRow::ModAction; })) {
            actions = mod_action_list();
        }
    }
    const RenderConfig row_render = s_settings_draft;
    const RuntimeSettings row_runtime = s_runtime_draft;
    const RenderFeatureCaps row_caps = get_render_feature_caps();
    const bool page_tab = settings_page_tab(tab);
    const std::vector<SettingsRow> page =
        page_tab ? settings_page(tab, row_render, row_runtime, row_caps) : std::vector<SettingsRow>{};
    const unsigned row_count = page_tab ? static_cast<unsigned>(page.size())
                               : tab == kControlsTab ? static_cast<unsigned>(controls.size())
                                                     : native_settings_row_count(tab);
    view.selected = std::min(s_native_settings_row.load(std::memory_order_relaxed), row_count == 0u ? 0u : row_count - 1u);
    view.rows.reserve(row_count);
    const std::uint32_t shared_targets =
        tab == kControlsTab ? galaxy::input::shared_binding_targets(s_controls_draft.table(s_controls_scheme)) : 0u;
    for (unsigned row = 0; row < row_count; ++row) {
        NativeSettingsViewRow shown;
        shown.changes = true;
        if (page_tab && row < page.size()) {
            shown.label = page[row].label;
            shown.value = page[row].value;
            shown.heading = page[row].heading;
            shown.changes = static_cast<bool>(page[row].change);
            shown.label_name = (page[row].names & 1u) != 0u;
            shown.name = (page[row].names & 2u) != 0u;
            shown.mod_list = page[row].list;
            shown.held = page[row].held;
            shown.shared = page[row].fault;
            shown.off = page[row].off;
            shown.swatch = page[row].swatch;
            shown.mii = page[row].mii;
            shown.thumb = page[row].thumb;
            shown.card = page[row].card;
            shown.chosen = page[row].chosen;
            shown.buttons = !page[row].buttons.empty();
            shown.inputs = page[row].input;
            if (page[row].waiting) shown.value = "PRESS AN INPUT";
            if (row == view.selected) {
                view.help = page[row].help;
                view.help_as_is = (page[row].names & 4u) != 0u;
            }
        } else {
            shown.label = tab == kControlsTab ? controls_row_text(controls[row], actions)
                                              : native_settings_row_text(tab, row, row_render, row_runtime, row_caps);
            if (const std::size_t colon = shown.label.find(": "); colon != std::string::npos) {
                shown.value = shown.label.substr(colon + 2u);
                shown.label.resize(colon);
            }
        }
        shown.name = shown.name || (tab == 0u && shown.label == "MONITOR") ||
                     (tab == 4u && (shown.label == "GALAXY" || shown.label == "STAR"));
        if (tab == kControlsTab) {
            // The controller being set up by its own name (the overlay's row has it in capitals), and the bindings as
            // lists of inputs.
            const ControlsRowInfo& info = controls[row];
            // Nothing to set up (controller only, none attached): the device row shows none, fixed.
            // The Wii Remote's state is a line to read, nothing to change.
            shown.changes = (info.kind != ControlsRow::Device || s_controls_devices.count != 0u) &&
                            info.kind != ControlsRow::WiimoteStatus;
            if (info.kind == ControlsRow::Device && s_controls_devices.count != 0u) {
                const galaxy::input::DeviceEntry& entry =
                    s_controls_devices.entries[galaxy::input::resolve_device(s_controls_devices, s_controls_device)];
                shown.value = entry.label.data();
                shown.name = true;
                shown.active = entry.active;
            }
            const bool capturing = controls_capturing() && s_capture_target == static_cast<std::size_t>(info.target);
            if (info.kind == ControlsRow::Binding && !capturing) {
                shown.value = menu_bindings(s_controls_scheme,
                                                                    s_controls_draft.table(s_controls_scheme)[info.target]);
            }
            shown.inputs = info.kind == ControlsRow::Binding;
            shown.shared = shown.inputs && (shared_targets & galaxy::input::game_input_bit(info.target)) != 0u;
            if (info.kind == ControlsRow::ModAction) {
                // A mod's action: its name as the mod gave it; its own inputs, else the game control it follows (in
                // the played language already), or the wait for an input.
                if (info.action < actions.size()) {
                    const galaxy::input::mod_actions::Listed& action = actions[info.action];
                    std::string_view name = action.name.empty() ? std::string_view(action.id) : std::string_view(action.name);
                    while (!name.empty() && (name.back() == ':' || name.back() == ' ')) name.remove_suffix(1);
                    shown.label = mods_ui_text(name, 24u);
                    shown.label_name = true;
                    const galaxy::input::TargetBindings bindings = mod_action_draft(s_controls_scheme, action);
                    if (s_capture_target == kModCaptureBase + info.action) {
                        shown.value = "PRESS AN INPUT";
                    } else if (no_bindings(bindings)) {
                        shown.value = mod_action_follows(action);
                        shown.name = true;
                    } else {
                        shown.value = menu_bindings(s_controls_scheme, bindings);
                        shown.inputs = true;
                    }
                    if (galaxy::modlog::facts_wanted()) {
                        // controls.<mod id> {"row", "action", "scheme", "label", "value", "inputs"} (harness), as shown.
                        std::string json = "{\"row\":" + std::to_string(row) + ",\"action\":";
                        galaxy::modlog::append_json_text(json, action.id);
                        json += ",\"scheme\":\"";
                        json += galaxy::input::control_scheme_id(s_controls_scheme);
                        json += "\",\"label\":";
                        galaxy::modlog::append_json_text(json, shown.label);
                        json += ",\"value\":";
                        galaxy::modlog::append_json_text(json, shown.value);
                        json += shown.inputs ? ",\"inputs\":true}" : ",\"inputs\":false}";
                        std::string& last = s_mod_action_facts[mod_action_key(action)];
                        if (last != json) {
                            last = json;
                            galaxy::modlog::fact("controls." + action.mod_id, json);
                        }
                    }
                    if (row == view.selected) {
                        std::string mod_name = action.mod_id;
                        {
                            const std::lock_guard<std::mutex> mods_lock(s_mods_mutex);
                            if (const galaxy::mods::ModInfo* const mod = mod_by_id_locked(action.mod_id)) mod_name = mod_title(*mod);
                        }
                        // What it is until bound: its key on the keyboard, its game controls, or nothing here.
                        const std::string key = mod_action_default_key(s_controls_scheme, action);
                        const std::string control = mod_action_control(action);
                        view.help = galaxy::modlog::row_words(
                            !key.empty() ? "Mods.ActionHelpKey" : !control.empty() ? "Mods.ActionHelp" : "Mods.ActionHelpNone",
                            action.mod_id, {{"mod", mod_name}, {"control", !key.empty() ? key : control}});
                        view.help_as_is = !view.help.empty();
                    }
                }
            }
            if (info.kind == ControlsRow::Reset) {
                shown.buttons = true;
                shown.value = "RESET";
            } else if (info.kind == ControlsRow::PairJoyCon) {
                shown.buttons = true;
                shown.value = "PAIR";
            } else if (info.kind == ControlsRow::ArrangeTouch) {
                shown.buttons = true;
                shown.value = "ARRANGE";
            } else if (info.kind == ControlsRow::TouchPlaces) {
                shown.buttons = true;
            } else if (info.kind == ControlsRow::PhoneRecentre) {
                shown.buttons = true;
                shown.value = "CENTER";
            }
            if (row == view.selected) {
                switch (info.kind) {
                case ControlsRow::CoStar: view.help = "A SECOND PLAYER HELPS WITH A CONTROLLER OR A MOUSE"; break;
                case ControlsRow::PhonePointer:
                    view.help = "AIM THE STAR POINTER BY MOVING THE DEVICE, OR BY TOUCH";
                    break;
                case ControlsRow::PhoneTilt:
                    view.help = "STEER STAR BALLS AND RAYS BY TILTING THE DEVICE, OR WITH THE ON-SCREEN STICK";
                    break;
                case ControlsRow::PhoneShake: view.help = "SHAKE THE DEVICE TO SPIN"; break;
                case ControlsRow::MouseShake: view.help = "SHAKE THE MOUSE OR PEN BACK AND FORTH TO SPIN"; break;
                case ControlsRow::PhoneRecentre:
                    view.help = "THE POINTER GOES BACK TO THE MIDDLE WHEN THIS MENU CLOSES";
                    break;
                case ControlsRow::DeviceMotion:
                    view.help = "USES THIS DEVICE'S MOTION SENSORS IF YOUR CONTROLLER HAS NO GYROSCOPE. AUTO ONLY DOES THIS FOR "
                                "BUILT-IN CONTROLS";
                    break;
                case ControlsRow::TouchSize:
                    view.help = "SAVED FOR EACH SCREEN SIZE AND ORIENTATION. AUTO SIZES THE BUTTONS FOR THIS SCREEN";
                    break;
                case ControlsRow::TouchOpacity: view.help = "HOW OPAQUE THE BUTTONS ARE"; break;
                case ControlsRow::TouchVibration: view.help = "A SHORT BUZZ WHEN A BUTTON IS PRESSED"; break;
                case ControlsRow::TouchPlaces:
                    view.help = s_transaction.draft().reset_touch_places ? "THE BUTTONS RETURN TO THEIR DEFAULT PLACES WHEN APPLIED"
                                                           : "MOVES THE BUTTONS BACK TO THEIR DEFAULT PLACES ON THIS SCREEN";
                    break;
                default: break;
                }
            }
        }
        if (tab == kAudioTab && row == kAudioSpeakersRow && row == view.selected) {
            view.help = "WHICH SPEAKERS THE GAME PLAYS ON. AUTO USES WHAT THE DEVICE REPORTS";
        }
        if (tab == kAudioTab && row == view.selected) {
            if (row == kAudioProfileRow) {
                view.help = "ORIGINAL SOUNDS LIKE THE WII. ENHANCED ADDS FULLER REVERB AND PLACES SOUNDS AROUND YOUR SPEAKERS";
            } else if (row == kAudioSpaceRow) {
                view.help = "THE ROOM SOUND FOR ENHANCED AUDIO. AUTO MATCHES THE CURRENT AREA";
            } else if (row == kAudioHeadphonesRow) {
                view.help = "TURN ON FOR HEADPHONES WITH ENHANCED AUDIO, SO SOUNDS COME FROM ALL AROUND YOU";
            }
        }
        if (tab == kAudioTab && row == kAudioResetRow) {
            shown.buttons = true;
            if (row == view.selected) view.help = "RESETS ALL VOLUMES AND THE SOUND OUTPUT WHEN APPLIED";
        }
        view.rows.push_back(std::move(shown));
    }
    // The rows the player changed and has not applied. What they said before is made again a few times a second.
    static unsigned s_before_tab = ~0u;
    static std::uint64_t s_before_ms = 0u;
    static galaxy::input::ControlScheme s_before_scheme{};
    static std::vector<ui::SettingLine> s_before;
    if (pending_settings_changes() == 0u) {
        s_before_tab = ~0u;
    } else if (tab == kModsTab && mod_settings_shown()) {
        const std::lock_guard<std::mutex> lock(s_mods_mutex);
        if (const galaxy::mods::ModInfo* const mod = mod_by_id_locked(s_mod_options)) {
            for (const auto& [row, before] : changed_mod_rows_locked(*mod, page)) {
                if (row < view.rows.size()) view.rows[row].changed = true;
            }
        }
    } else if (tab == kModsTab) {
        const std::vector<std::pair<std::string, ui::SettingChange>> changed = mod_changes();
        for (unsigned row = 0u; row < view.rows.size() && row < page.size(); ++row) {
            view.rows[row].changed = page[row].list != 0u && std::any_of(changed.begin(), changed.end(), [&](const auto& c) { return page[row].key == "mod:" + c.first; });
        }
    } else {
        const std::uint64_t now = galaxy::steady_ms();
        if (s_before_tab != tab || s_before_scheme != s_controls_scheme || now - s_before_ms > 250u) {
            s_before = settings_page_lines_before(tab);
            s_before_tab = tab;
            s_before_scheme = s_controls_scheme;
            s_before_ms = now;
        }
        const std::vector<bool> changed = ui::changed_lines(s_before, settings_page_lines(tab, page, controls, actions));
        for (std::size_t row = 0u; row < view.rows.size() && row < changed.size(); ++row) view.rows[row].changed = changed[row];
    }
    view.selected_button = view.selected < view.rows.size() && view.rows[view.selected].buttons ? selected_settings_button() : 0u;
    for (unsigned row = 0; row < view.rows.size(); ++row) {
        const SliderPlace place = settings_slider(tab, row, page, controls);
        view.rows[row].slider_steps = place.steps;
        view.rows[row].slider_at = place.at;
    }

    const std::uint64_t now_ms = galaxy::steady_ms();
    if (s_hdr_calibration_due && !ui::hdr_calibration::up() && get_display_hdr().active && !galaxy::host::touch_arranging() &&
        !s_joycon_pairing && !s_settings_leave_asking && !settings_display_confirming() && !restart_asking() &&
        !vendor_prompting() && !mod_question_up() && !ui::benchmark_menu::up()) {
        s_hdr_calibration_due = false;
        ui::hdr_calibration::open(s_settings_draft, get_display_hdr(), save_hdr_calibration);
    }
    if (galaxy::host::touch_arranging()) {
        view.status = NativeSettingsStatus::Arrange;
    } else if (s_joycon_pairing) {
        // The halves; a pair made since the screen opened shows a moment, then the screen closes.
        const galaxy::host::JoyConStatus joycons = galaxy::host::joycon_status();
        if (joycons.paired != s_joycon_paired_at_open && s_joycon_paired_ms == 0u) {
            s_joycon_paired_ms = now_ms;
            std::cerr << "[settings] joy-con paired\n";
        }
        view.status = NativeSettingsStatus::JoyCon;
        view.status_number = (joycons.lefts != 0u ? kJoyConLeftBit : 0) | (joycons.rights != 0u ? kJoyConRightBit : 0) |
                             (joycons.left_held ? kJoyConLeftHeldBit : 0) | (joycons.right_held ? kJoyConRightHeldBit : 0) |
                             (s_joycon_paired_ms != 0u ? kJoyConPairedBit : 0) |
                             (joycons.left_presses & 15) << kJoyConLeftPressesShift |
                             (joycons.right_presses & 15) << kJoyConRightPressesShift;
        if (s_joycon_paired_ms != 0u && now_ms - s_joycon_paired_ms >= kJoyConPairedShowMs) {
            close_joycon_pairing();
        }
    } else if (fill_retro_phone_view(view)) {
        // RetroAchievements' sign-in with a phone.
    } else if (tab == kModsTab && fill_mod_question_view(view)) {
        // The mod page's ABOUT or REMOVE.
    } else if (ui::hdr_calibration::fill(view)) {
        // The HDR calibration's steps.
    } else if (ui::benchmark_menu::fill(view)) {
        // The benchmark's questions and results window.
    } else if (s_settings_leave_asking) {
        view.status = NativeSettingsStatus::Leave;
        const unsigned pages = ui::change_pages(s_leave_changes.size(), ui::kChangesAPage);
        s_leave_page = std::min(s_leave_page, pages - 1u);
        const unsigned asked = s_leave_mod.empty() ? pending_settings_changes() : static_cast<unsigned>(s_leave_changes.size());
        view.status_number = static_cast<int>(std::min(asked, 0xffffu) | (s_leave_page & 0xffu) << 16u | (pages & 0x7fu) << 24u);
        view.long_text = ui::changes_text(s_leave_changes, s_leave_page, ui::kChangesAPage);
    } else if (s_mods_restart_ask.load(std::memory_order_acquire)) {
        view.status = NativeSettingsStatus::ModsRestartAsk;
    } else if (s_diagnostics_ask.load(std::memory_order_acquire)) {
        view.status = NativeSettingsStatus::DiagnosticsAsk;
    } else if (controls_capturing()) {
        view.status = capturing_a_key() ? NativeSettingsStatus::CaptureKey : NativeSettingsStatus::CapturePad;
    } else if (s_controls_message_until_ms > now_ms) {
        view.status = NativeSettingsStatus::Message;
        view.status_text = s_controls_message;
    } else if (const NativeSettingsStatus dlss = dlss_status(now_ms); dlss != NativeSettingsStatus::Help) {
        view.status = dlss;
        fill_vendor_view(view);
    } else if (settings_display_confirming()) {
        const std::uint64_t left_ms = s_display_confirm_deadline_ms > now_ms ? s_display_confirm_deadline_ms - now_ms : 0u;
        view.status = s_asking_input ? NativeSettingsStatus::KeepInput : NativeSettingsStatus::KeepDisplay;
        view.status_number = static_cast<int>((left_ms + 999u) / 1000u);
    } else if (s_settings_save.error.load(std::memory_order_acquire)) {
        view.status = NativeSettingsStatus::SaveFailed;
    } else if (const unsigned pending = pending_settings_changes(); pending != 0u) {
        view.status = NativeSettingsStatus::Pending;
        view.status_number = static_cast<int>(pending);
        // On a mod's Settings page each of its changed rows counts, as each setting does on the other pages.
        if (const std::string id = mod_settings_open_pending(); !id.empty()) {
            view.status_number += static_cast<int>(mod_settings_changes(id).size()) - 1;
        }
    } else if (s_settings_applied_ms != 0u && now_ms - s_settings_applied_ms < 2500u) {
        view.status = NativeSettingsStatus::Applied;
    } else if (const PipelineProgress pipelines = pipeline_progress();
               pipelines.left + pipelines.passes != 0u && (galaxy::extensions::flags() & NEBULA_EXT_FIXED_STEPS) == 0u) {
        // Not in fixed steps (deterministic test mode): the workers' pace is the machine's, so the line would differ run
        // to run; the title does not wait for them there either, and a draw waits for its own pipeline's worker.
        view.status = NativeSettingsStatus::Preparing;
        view.status_number = static_cast<int>(pipelines.share() / 100u);
    } else if (tab == 4u && language_restart_pending(row_runtime)) {
        view.status = NativeSettingsStatus::LanguageRestart;
    } else if (tab == 5u && mods_restart_pending()) {
        view.status = NativeSettingsStatus::ModsRestart;
    } else if (tab == 6u && gpu_change_pending(row_render, row_caps)) {
        view.status = NativeSettingsStatus::GpuRestart;
    } else if (tab == 6u && renderer_change_pending(row_caps)) {
        view.status = NativeSettingsStatus::RendererRestart;
    }
    fill_screen_view(view);
    return view;
}

}  // namespace host_window

HostClientExtent aspect_latch_extent() noexcept {
    const unsigned mode = std::min(get_render_config_chosen().aspect_mode, kAspectModeCount - 1u);
    if (mode != 0u) {
        // Any extent with the chosen ratio; only the ratio is latched.
        return {static_cast<int>(kAspectRatios[mode][0] * 120u),
                static_cast<int>(kAspectRatios[mode][1] * 120u)};
    }
    const HostClientExtent client = current_host_client_extent();
    if (client.width <= 1 || client.height <= 1) {
        return client;
    }
    const double aspect = static_cast<double>(client.width) / client.height;
    // Every shape from kNarrowestContentAspect (narrower than 4:3: Vert+, make_display_aspect) to kWidestContentAspect.
    static_assert(galaxy::kNarrowestContentAspect == 9.0 / 21.0 && galaxy::kWidestContentAspect == 96.0 / 9.0);
    if (aspect < galaxy::kNarrowestContentAspect) {
        return {900, 2100};
    }
    if (aspect > galaxy::kWidestContentAspect) {
        return {9600, 900};
    }
    return client;
}

unsigned native_settings_hint_input() {
    return host_window::hint_input();
}

bool native_settings_overlay_visible() noexcept {
    return s_native_settings_visible.load(std::memory_order_relaxed);
}

namespace {
std::atomic<bool> s_sharp_2d_requested{false};
}  // namespace

void request_sharp_2d(bool on) noexcept {
    s_sharp_2d_requested.store(on, std::memory_order_relaxed);
}

bool sharp_2d_requested() noexcept {
    return s_sharp_2d_requested.load(std::memory_order_relaxed);
}

bool native_window_input_captured() noexcept {
    return galaxy::bench::running() || s_native_settings_visible.load(std::memory_order_relaxed) ||
        s_home_menu.visible.load(std::memory_order_relaxed) || galaxy::ui::launcher_visible() ||
        host_window::window_modal_active();
}

namespace {
std::atomic<std::uint64_t> s_window_keys_done{0u};  // native_settings_window_keys_done
}

void native_settings_focus_lost() noexcept {
    s_capture_focus_lost.store(true, std::memory_order_relaxed);
}

namespace {

// `bindings` have key `vk`: named as a key, or as a letter's place that is this key on the keyboard in use.
bool bound_to_key(const galaxy::input::TargetBindings& bindings, std::uint8_t vk) {
    if (galaxy::input::bindings_take_key(bindings, vk)) return true;
    return std::any_of(bindings.begin(), bindings.end(), [vk](const galaxy::input::InputSource& source) {
        return source.kind == galaxy::input::SourceKind::KeyPosition &&
               galaxy::input::logical_key_of(source.code, galaxy::host::key_character(source)) == vk;
    });
}

// The screenshot key (render/screenshot.h): a picture, unless the player's own bindings or a running mod have the key, or a
// row waits for one. The key then goes on as it did before there were screenshots.
void ask_for_screenshot(std::uint8_t key, bool was_down, bool modified) {
    screenshot::KeyPress press;
    press.set = galaxy::get_runtime_settings().screenshot_key;
    // (Shift in the file is either Shift.)
    if (press.set == 0u || !bound_to_key({{{galaxy::input::SourceKind::Key, static_cast<std::uint8_t>(press.set)}}}, key)) return;
    press.key = press.set;
    press.held = was_down;
    press.modified = modified;
    press.benchmark = galaxy::bench::running();
    {
        const std::lock_guard<std::recursive_mutex> lock(s_native_settings_mutex);
        press.choosing_a_key = controls_capturing() || s_text_editing.load(std::memory_order_acquire);
    }
    const galaxy::input::BindingTable table = galaxy::input::get_controls_config().table(galaxy::input::ControlScheme::Keyboard);
    press.bound = std::any_of(table.targets.begin(), table.targets.end(),
                              [key](const galaxy::input::TargetBindings& bindings) { return bound_to_key(bindings, key); });
    if (galaxy::input::mod_actions::any()) {
        for (const auto& action : galaxy::input::mod_actions::list(galaxy::input::ControlScheme::Keyboard)) {
            // Its own binding, else its default.
            press.used_by_mod |= bound_to_key(no_bindings(action.bindings) ? galaxy::input::TargetBindings{action.key} : action.bindings, key);
        }
    }
    if (!screenshot::key_takes_picture(press)) return;
    screenshot::set_folder(screenshot_folder());
    (void)screenshot::request();
}

}  // namespace

bool native_settings_handle_window_key(
    std::uintptr_t virtual_key,
    bool was_down,
    std::uint32_t normalized,
    bool shift,
    bool modified) {
    if (screenshot::kOffered) {
        ask_for_screenshot(static_cast<std::uint8_t>(normalized != 0u ? normalized : virtual_key), was_down, modified);
    }
    {
        const std::lock_guard<std::recursive_mutex> lock(s_native_settings_mutex);
        s_handled_key_normalized = normalized;
    }
    // Shift+Tab: the page before, as Page Up (every page, Windows and SDL alike).
    if (virtual_key == VK_TAB && galaxy::ui::settings_tab_key_step(virtual_key, shift) < 0) {
        virtual_key = VK_PRIOR;
    }
    const bool taken = handle_native_settings_key(virtual_key, was_down);
    s_window_keys_done.fetch_add(1u, std::memory_order_release);
    return taken;
}

std::uint64_t native_settings_window_keys_done() noexcept {
    return s_window_keys_done.load(std::memory_order_acquire);
}

bool native_settings_handle_window_text(std::string_view utf8) {
    return s_text_editing.load(std::memory_order_acquire) && type_text(utf8);
}

bool native_settings_text_wanted() noexcept {
    return s_text_editing.load(std::memory_order_acquire) && s_native_settings_visible.load(std::memory_order_relaxed);
}

bool native_settings_pad_key(std::uintptr_t virtual_key) {
    // A held direction's repeat (native_settings_pad_step) comes marked: the rows stop at the page's ends for it.
    const bool repeat = (virtual_key & kMenuKeyRepeat) != 0u;
    s_pad_key_repeat = repeat;
    const bool taken = handle_native_settings_key(virtual_key & ~kMenuKeyRepeat, false, true);
    s_pad_key_repeat = false;
    return taken;
}

bool native_settings_capture_mouse(galaxy::input::MouseButton button) {
    return native_settings_capture_mouse_button(button);
}

// The wheel scrolls what the menu shows, as a page scrolls: the game takes it (pointer_wheel) and moves its list, never
// the selection, and stops at the list's ends. While a keyboard row waits for its input, a notch is that input (parts of a
// notch add up); any other wait drops the turn. False otherwise: the window gives it to the game.
bool native_settings_wheel(int delta) {
    if (!s_native_settings_visible.load(std::memory_order_relaxed)) {
        return false;
    }
    const std::lock_guard<std::recursive_mutex> lock(s_native_settings_mutex);
    if (!controls_capturing()) return false;
    if (capturing_a_key() && s_capture_target != kScreenshotKeyCapture) {
        const int notch = s_capture_wheel.add(delta, galaxy::steady_ms() * 1000u);
        if (notch != 0) {
            (void)native_settings_capture_mouse_button(notch > 0 ? galaxy::input::MouseButton::WheelUp
                                                                 : galaxy::input::MouseButton::WheelDown);
        }
    }
    return true;
}

namespace {

// Dropped files, sorted (route_dropped_files).
struct DroppedFiles {
    std::optional<std::pair<std::filesystem::path, galaxy::save_transfer::ImportPlan>> save;  // the first save
    unsigned more_saves = 0;  // saves after it, left out: the import takes one save at a time
    std::vector<std::filesystem::path> mods;
    std::vector<std::filesystem::path> miis;
    bool link = false;
    std::optional<galaxy::mod_link::Link> install;  // a one-click link: asked about before anything is downloaded
};

DroppedFiles sort_dropped_files(std::vector<std::filesystem::path> files) {
    DroppedFiles sorted;
    const std::string code = galaxy::save_transfer::game_code();  // empty without a save folder: no save import
    for (std::filesystem::path& path : files) {
        std::error_code error;
        if (const std::string given = galaxy::path_text(path); galaxy::mod_link::names_a_web_address(given)) {
            // A one-click install (galaxy/mod_link.h): one of the addresses Nebula knows, or nothing. No mod hears of it.
            std::optional<galaxy::mod_link::Link> link = galaxy::mod_link::parse(given);
            if (link && kLinksInstall) {
                if (!sorted.install) sorted.install = std::move(link);
            } else {
                std::cerr << "[mods] a link was refused: not a download Nebula takes\n";
            }
            continue;
        } else if (galaxy::launch_payload::is_link(given)) {
            // Kept for a mod (system.take_launch_payload); a link also opens MODS, an --invite opens nothing.
            (void)galaxy::launch_payload::keep(given);
            if (given.rfind(galaxy::launch_payload::kInvitePrefix, 0) != 0) sorted.link = true;
            continue;
        }
        if (!code.empty()) {
            galaxy::save_transfer::ImportPlan plan = galaxy::save_transfer::plan_import(path, code);
            if (galaxy::save_transfer::is_save_source(path, plan)) {
                if (sorted.save) {
                    ++sorted.more_saves;
                } else {
                    sorted.save.emplace(std::move(path), std::move(plan));
                }
                continue;
            }
        }
        std::string extension = galaxy::path_text(path.extension());
        for (char& c : extension) c = static_cast<char>(c >= 'A' && c <= 'Z' ? c - 'A' + 'a' : c);
        // A .luma or .lumas is a mod by its name: one that is not a zip is refused as a broken mod, on the import's page.
        if (extension == ".luma" || extension == ".lumas" || std::filesystem::is_directory(path, error) ||
            galaxy::mods::is_mod_archive(path)) {
            sorted.mods.push_back(std::move(path));
        } else {
            sorted.miis.push_back(std::move(path));
        }
    }
    return sorted;
}

// The GENERAL page open on the save import's row.
void open_saves_rows() {
    const std::lock_guard<std::recursive_mutex> lock(s_native_settings_mutex);
    host_window::open_native_settings(kGeneralTab);
    const auto rows = settings_page(kGeneralTab, s_settings_draft, s_runtime_draft, get_render_feature_caps());
    for (std::size_t i = 0; i < rows.size(); ++i) {
        if (rows[i].label == "IMPORT SAVES") {
            s_native_settings_row.store(static_cast<unsigned>(i), std::memory_order_relaxed);
            break;
        }
    }
    s_native_settings_button_row.store(~0u, std::memory_order_relaxed);
}

void route_dropped_files(std::vector<std::filesystem::path> files) {
    DroppedFiles sorted = sort_dropped_files(std::move(files));
    std::vector<std::filesystem::path>& mods = sorted.mods;
    std::vector<std::filesystem::path>& miis = sorted.miis;
    // A program with no mod support takes no mod: its files and links are left (no MODS page to show them on).
    if (!::galaxy::mod_support()) mods.clear();
    if (!::galaxy::mod_support()) sorted.install.reset();
    bool asks = false;
    if (sorted.install) {
        const std::lock_guard<std::mutex> lock(s_ask_mutex);
        if (!s_link_ask) {
            s_link_ask = LinkAsk{std::move(*sorted.install)};
        } else {
            std::cerr << "[mods] a link was left: another one is being asked about\n";
        }
        asks = true;
    }
    const bool link = (sorted.link && ::galaxy::mod_support()) || asks;
    if (sorted.save) {
        if (sorted.more_saves != 0u) {
            std::cerr << "[settings] save import (dropped): " << sorted.more_saves << " more saves left out\n";
        }
        ui::SavesStep idle = ui::SavesStep::Idle;
        if (s_saves_step.compare_exchange_strong(idle, ui::SavesStep::Choosing, std::memory_order_acq_rel)) {
            begin_saves_import(sorted.save->first, std::move(sorted.save->second));
        } else {
            std::cerr << "[settings] save import (dropped): another import or export is running\n";
        }
        if (mods.empty() && !link) open_saves_rows();
    }
    if (!mods.empty() || link) {
        if (!mods.empty()) run_mod_imports(std::move(mods));
        const std::lock_guard<std::recursive_mutex> lock(s_native_settings_mutex);
        s_native_settings_tab.store(kModsTab, std::memory_order_relaxed);
        s_native_settings_row.store(1u, std::memory_order_relaxed);
        s_native_settings_button_row.store(~0u, std::memory_order_relaxed);
        set_native_settings_visible(true);
    }
    if (!miis.empty()) {
        // On the dropped files' worker already (native_settings_files_dropped).
        std::string message;
        (void)galaxy::host::import_mii_files(miis, &message);
        std::cerr << "[settings] mii import (dropped): " << message << '\n';
        {
            const std::lock_guard<std::mutex> lock(s_mii_mutex);
            s_mii_status = message;
        }
        s_mii_count.store(-1, std::memory_order_release);
    }
}

// The dropped files' worker: each drop sorted and its Miis imported, one after another, off the window's thread. Owned,
// and joined as the game ends (finish_settings_threads), the drops not begun then left (P-306).
std::mutex s_drop_mutex;
std::condition_variable s_drop_wake;
std::vector<std::vector<std::filesystem::path>> s_drops;  // under s_drop_mutex, oldest first
bool s_drop_stop = false;                                 // under s_drop_mutex
std::thread s_drop_worker;                                // under s_drop_mutex

void drop_worker_loop() {
    galaxy::host::name_current_thread(L"Nebula Dropped Files");
    for (;;) {
        std::vector<std::filesystem::path> files;
        {
            std::unique_lock<std::mutex> lock(s_drop_mutex);
            s_drop_wake.wait(lock, [] { return s_drop_stop || !s_drops.empty(); });
            if (s_drop_stop) return;
            files = std::move(s_drops.front());
            s_drops.erase(s_drops.begin());
        }
        // A drop that could not be sorted or imported is left; the worker goes on.
        try {
            route_dropped_files(std::move(files));
        } catch (const std::exception& failure) {
            std::cerr << "[settings] dropped files: " << failure.what() << '\n';
        } catch (...) {
            std::cerr << "[settings] dropped files: not imported\n";
        }
    }
}

void stop_drop_worker() noexcept {
    std::thread worker;
    {
        const std::lock_guard<std::mutex> lock(s_drop_mutex);
        s_drop_stop = true;
        s_drops.clear();
        worker = std::move(s_drop_worker);
    }
    s_drop_wake.notify_all();
    if (worker.joinable()) worker.join();
}

}  // namespace

// Dropped files (and the files the game was opened with): a save to the save import (the GENERAL page opens on it),
// mod archives and folders into the mods folder (the MODS page opens on the import), anything else to the Mii import.
// A nebula:// link (the system's Open with a link, --import) opens the MODS page: importing by link waits on
// net.internet. Sorted off the caller's thread (the window's): a save is told from a mod or a Mii file by reading it.
void native_settings_files_dropped(std::vector<std::filesystem::path> files) {
    try {
        {
            const std::lock_guard<std::mutex> lock(s_drop_mutex);
            if (s_drop_stop) return;
            if (!s_drop_worker.joinable()) s_drop_worker = std::thread(drop_worker_loop);
            s_drops.push_back(std::move(files));
        }
        s_drop_wake.notify_all();
    } catch (const std::exception& failure) {
        std::cerr << "[settings] dropped files: " << failure.what() << '\n';
    }
}

namespace {
std::atomic<bool> s_launch_imports_taken{false};
}  // namespace

std::vector<std::filesystem::path> native_settings_take_launch_imports() {
    if (::galaxy::launch_args().imports.empty() || s_launch_imports_taken.exchange(true, std::memory_order_acq_rel)) return {};
    return ::galaxy::launch_args().imports;
}

bool native_settings_launch_imports_taken() noexcept {
    return s_launch_imports_taken.load(std::memory_order_acquire);
}

// A size and a monitor the player drags the window to become the windowed size and the monitor (P-111). Saved now, not
// when the game closes: Nebula Settings reads the file meanwhile.
void native_settings_window_resized(unsigned width, unsigned height, const char* monitor) {
    const std::lock_guard<std::recursive_mutex> lock(s_native_settings_mutex);
    const RenderConfig render = get_render_config_chosen();
    const bool moved = monitor != nullptr && monitor[0] != '\0' && std::strlen(monitor) < render.monitor.size() &&
                       std::strcmp(render.monitor.data(), monitor) != 0;
    if (render.window_width == width && render.window_height == height && !moved) return;
    // What runs and an open page's draft both move (S-8): it is no change of the player's to apply.
    s_transaction.from_outside(s_settings_host, [&](ui::SettingsValues& values) {
        RenderConfig& next = values.config.render;
        next.window_width = width;
        next.window_height = height;
        if (moved) {
            next.monitor.fill('\0');
            std::memcpy(next.monitor.data(), monitor, std::strlen(monitor));
        }
    });
    s_settings_save.dirty.store(true, std::memory_order_release);
    if (!s_native_settings_visible.load(std::memory_order_relaxed)) flush_native_settings_if_dirty();
}

void native_settings_display_mode_changed(unsigned mode) {
    const std::lock_guard<std::recursive_mutex> lock(s_native_settings_mutex);
    if (get_render_config_chosen().display_mode == mode) return;
    s_transaction.from_outside(s_settings_host, [mode](ui::SettingsValues& values) { values.config.render.display_mode = mode; });
    s_settings_save.dirty.store(true, std::memory_order_release);
    if (!s_native_settings_visible.load(std::memory_order_relaxed)) flush_native_settings_if_dirty();
}

NativeSettingsView native_settings_view() {
    s_settings_drawn_by_game.store(true, std::memory_order_release);
    if (galaxy::luma_mods::option_writes_waiting() || galaxy::mods::given_choices_count() != 0u) start_mod_option_writer();
    return host_window::build_native_settings_view();
}

// Whether the menu asks the player something: a question over the page, changes not applied (closing would ask first),
// a save import's choice, or a screen of the Mods page (an import running or its result waiting for its Done, a file
// dialog, a mod's request, the consent question).
static bool native_settings_asking() {
    return s_settings_leave_asking || s_joycon_pairing || galaxy::host::touch_arranging() || settings_display_confirming() ||
           restart_asking() || vendor_prompting() || mod_question_up() || pending_settings_changes() != 0u ||
           saves_import_asking() || screens_screen_up() || ui::benchmark_menu::up();
}

void save_mod_option_writes() {
    // Tried until a second has passed, the two locks and the file's retries together.
    const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(1);
    while (!persist_mod_option_writes(true, until) && std::chrono::steady_clock::now() < until) {
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
}

void native_settings_reopen_held() {
    // Asked at every frame of a 3D scene: two loads while nothing is held.
    if (s_transaction.step() == ui::SettingsTransaction::Step::Written) {
        // The menu closed on a slow disk before its Apply was written: it runs now.
        const std::lock_guard<std::recursive_mutex> lock(s_native_settings_mutex);
        settle_settings_apply(false);
    }
    if (!s_settings_held.load(std::memory_order_relaxed)) return;
    const std::lock_guard<std::recursive_mutex> lock(s_native_settings_mutex);
    if (!s_settings_held) return;
    s_settings_held = false;
    // Opened or closed since by the player (F1, a mod's request) or answered: nothing to bring back.
    if (s_native_settings_visible.load(std::memory_order_relaxed) || !native_settings_asking()) return;
    s_native_settings_visible.store(true, std::memory_order_relaxed);
    std::cerr << "[settings] overlay open: its question waited through the boot" << std::endl;
}

void native_settings_input(NativeSettingsInput input, int arg) {
    const std::lock_guard<std::recursive_mutex> lock(s_native_settings_mutex);
    const bool visible = s_native_settings_visible.load(std::memory_order_relaxed);
    switch (input) {
    case NativeSettingsInput::Open:
        set_native_settings_visible(true);
        return;
    case NativeSettingsInput::Close:
        if (visible) (void)handle_native_settings_key(VK_ESCAPE, false, true);
        return;
    case NativeSettingsInput::CloseUnseen:
        // The game's close where it shows no menu (consent.md 2.1: the player answers the question). One that asks
        // nothing closes as Escape closes it. One that asks is hidden as it stands, its question unanswered and its
        // draft kept, so the game goes on; it opens again where the game first shows a menu.
        if (!visible) return;
        // A save import being written keeps the menu, and the scene held, until the game starts again (P-082).
        if (saves_import_holds_menu()) return;
        // The calibration's test patterns never stay over a game that shows no menu: cancelled.
        ui::hdr_calibration::close();
        if (!native_settings_asking()) {
            (void)handle_native_settings_key(VK_ESCAPE, false, true);
            return;
        }
        s_settings_held = true;
        s_native_settings_visible.store(false, std::memory_order_relaxed);
        std::cerr << "[settings] overlay held: the game shows no menu here; its question waits" << std::endl;
        return;
    case NativeSettingsInput::Apply:
        // An import's result: the footer's Done, whichever row is selected.
        if (visible && !settings_window_up() && mods_screen() == ui::SettingsScreen::ModImportResult) {
            close_import_page(s_settings_draft);
            return;
        }
        if (visible) (void)handle_native_settings_key(VK_RETURN, false, true);
        return;
    case NativeSettingsInput::Revert:
        if (visible) (void)handle_native_settings_key(VK_BACK, false, true);
        return;
    case NativeSettingsInput::Press:
        // The benchmark results window's Send to developer, as Space presses it.
        if (visible && ui::benchmark_menu::results_up()) {
            (void)handle_native_settings_key(VK_SPACE, false, true);
            return;
        }
        break;
    default:
        break;
    }
    // How the menu drew the picker's grid: what the keys move by.
    if (input == NativeSettingsInput::Grid) {
        s_grid_columns.store(std::max(1, arg & 0xFF), std::memory_order_relaxed);
        s_grid_lines.store(std::max(1, arg >> 8 & 0xFF), std::memory_order_relaxed);
        return;
    }
    // The HDR calibration's slider.
    if (visible && ui::hdr_calibration::input(input, arg)) {
        return;
    }
    // A press or a drag on the colour picker's picture.
    if (input == NativeSettingsInput::Pick) {
        const std::lock_guard<std::mutex> mods_lock(s_mods_mutex);
        if (visible && s_mod_color) {
            nebula_color::press(s_mod_color->pick, arg >> 24 & 15, static_cast<float>(arg >> 12 & 4095), static_cast<float>(arg & 4095));
            take_mod_color_locked();
        }
        return;
    }
    // The leave question's list: the wheel, a click or a tap on it turns its pages, round from the last to the first.
    if (visible && s_settings_leave_asking && input == NativeSettingsInput::Change && arg != 0) {
        const unsigned pages = ui::change_pages(s_leave_changes.size(), ui::kChangesAPage);
        s_leave_page = (s_leave_page + (arg > 0 ? 1u : pages - 1u)) % pages;
        return;
    }
    // The page and its rows wait while a question is up (keep the display? leave without applying?).
    if (!visible || s_settings_leave_asking || s_joycon_pairing || galaxy::host::touch_arranging() || settings_display_confirming() ||
        restart_asking() || vendor_prompting() || mod_question_up() || ui::benchmark_menu::up() || ui::hdr_calibration::up()) {
        return;
    }
    switch (input) {
    case NativeSettingsInput::SelectPage: {
        if (settings_subflow_locked()) return;  // a screen of its own is left by its own answer
        const int current = static_cast<int>(shown_position(s_native_settings_tab.load(std::memory_order_relaxed) % kNativeSettingsTabCount));
        if (arg >= 0 && arg < static_cast<int>(shown_tabs().count) && arg != current) {
            cycle_native_settings_tab(arg - current);
        }
        return;
    }
    case NativeSettingsInput::SelectRow: {
        const unsigned tab = s_native_settings_tab.load(std::memory_order_relaxed) % kNativeSettingsTabCount;
        if (arg >= 0 && static_cast<unsigned>(arg) < native_settings_row_count(tab) &&
            !native_settings_heading(tab, static_cast<unsigned>(arg))) {
            end_controls_capture();
            if (static_cast<unsigned>(arg) != s_native_settings_row.load(std::memory_order_relaxed)) {
                s_native_settings_button_row.store(~0u, std::memory_order_relaxed);
            }
            s_native_settings_row.store(static_cast<unsigned>(arg), std::memory_order_relaxed);
            if (tab == kModsTab) {
                // The mod the buttons' Options and Remove act on.
                const std::vector<SettingsRow> rows = mods_page(s_settings_draft);
                if (static_cast<unsigned>(arg) < rows.size() && rows[static_cast<unsigned>(arg)].list != 0u) {
                    const std::lock_guard<std::mutex> mods_lock(s_mods_mutex);
                    s_mod_focus = rows[static_cast<unsigned>(arg)].key.substr(4u);
                }
            }
        }
        return;
    }
    case NativeSettingsInput::Change:
        if (arg == -2 || arg == 2) {
            step_native_setting_round(arg / 2);
        } else if (arg != 0) {
            adjust_native_setting(arg < 0 ? -1 : 1);
        }
        return;
    case NativeSettingsInput::Press:
        if (arg >= 0 && static_cast<std::size_t>(arg) < selected_settings_buttons()) {
            press_settings_button(static_cast<unsigned>(arg));
        }
        return;
    case NativeSettingsInput::SetValue:
        if (arg >= 0) set_slider(static_cast<unsigned>(arg));
        return;
    case NativeSettingsInput::MoveMod: {
        // The selected mod dropped into a list (arg >> 16: 1 off, 2 on) at a place (its low bits; 0 the top).
        const unsigned tab = s_native_settings_tab.load(std::memory_order_relaxed) % kNativeSettingsTabCount;
        const std::vector<SettingsRow> rows = tab == kModsTab ? mods_page(s_settings_draft) : std::vector<SettingsRow>{};
        const unsigned row = s_native_settings_row.load(std::memory_order_relaxed);
        if (arg < 0 || row >= rows.size() || rows[row].list == 0u || rows[row].heading) return;
        const std::string id = rows[row].key.substr(4u);
        {
            const std::lock_guard<std::mutex> mods_lock(s_mods_mutex);
            place_mod_locked(id, (arg >> 16) == 2, static_cast<std::size_t>(arg & 0xFFFF));
            s_mod_held.clear();
            s_mod_focus = id;
        }
        select_mods_row(s_settings_draft, "mod:" + id);
        return;
    }
    default:
        return;
    }
}

void home_menu_open() noexcept {
    // The settings (with the HDR calibration, the benchmark's results and the rest it holds) are open: no second menu
    // over them.
    if (s_native_settings_visible.load(std::memory_order_acquire)) {
        s_home_menu.refuse();
        std::cerr << "[home] not opened over the settings\n";
        return;
    }
    s_home_menu.open();
}
int home_menu_poll() noexcept { return s_home_menu.poll(); }
void home_menu_close() noexcept { s_home_menu.hide(); }
bool home_menu_visible() noexcept { return s_home_menu.visible.load(std::memory_order_acquire); }
int home_menu_view() noexcept { return s_home_menu.view(); }
void home_menu_point(unsigned answer) noexcept { s_home_menu.point(answer); }
void home_menu_choose(unsigned answer) noexcept { s_home_menu.click(answer); }
std::int32_t take_pointer_wheel() noexcept {
    return host_window::pointer_wheel.exchange(0, std::memory_order_relaxed);
}

std::optional<screenshot::Notice> screenshot_notice() {
    std::optional<screenshot::Notice> notice = screenshot::notice();
    if (notice) notice->folder &= screenshot::kOffered && host_window::folders_open();
    return notice;
}

bool screenshot_card_click(bool down, int x, int y) {
    const screenshot::CardClick click = screenshot::click_card(down, x, y);
    if (click == screenshot::CardClick::Open) open_folder_in_explorer(screenshot_folder());
    return click != screenshot::CardClick::Passed;
}

}  // namespace galaxy::render

std::string galaxy::ui::device_sign(unsigned index) {
    if (index == NEBULA_SIGN_SCREENSHOT) {
        // Why the headset could not be used (svc.xr's start).
        const std::string xr = galaxy::xr::notice();
        return xr.empty() ? std::string() : galaxy::modlog::row_words(xr.c_str(), {}, {});
    }
    const std::vector<galaxy::luma_capture::DeviceInUse> open = galaxy::luma_capture::devices_in_use();
    if (index >= open.size()) return {};
    const galaxy::luma_capture::DeviceInUse& device = open[index];
    // The names of the mods this run started with: they do not change while a mod's code runs, so each is looked up once.
    static std::mutex lock;
    static std::map<std::string, std::string, std::less<>> names;
    std::string name;
    {
        const std::lock_guard<std::mutex> held(lock);
        auto known = names.find(device.mod);
        if (known == names.end()) {
            const std::vector<galaxy::mods::ModInfo> mods = galaxy::mods::session_mods().started_with;
            const auto mod = std::find_if(mods.begin(), mods.end(), [&](const galaxy::mods::ModInfo& m) { return m.id == device.mod && m.enabled; });
            known = names.emplace(device.mod, mod == mods.end() ? galaxy::render::mods_ui_text(device.mod, 40u) : galaxy::render::mod_title(*mod)).first;
        }
        name = known->second;
    }
    return galaxy::modlog::row_words(device.camera ? "Mods.UsesCamera" : "Mods.UsesMicrophone", device.mod, {{"mod", name}});
}

void galaxy::ui::finish_settings_threads(unsigned save_wait_ms) noexcept {
    if (!galaxy::render::finish_background_writes(save_wait_ms)) {
        std::cerr << "[settings] an import or export still writes at the end: its thread is left to it\n";
    }
    galaxy::render::finish_settings_save(save_wait_ms);
    galaxy::render::finish_drop_worker();
    benchmark_menu::finish();
}

namespace galaxy::render {

// The settings' save at the end: asked of the model's thread and waited for; its thread then joined. A drive that
// stopped answering does not hold the end: the write ends on its thread or with the process.
void finish_settings_save(unsigned save_wait_ms) noexcept {
    try {
        if (s_settings_save.save_now(std::chrono::milliseconds(save_wait_ms)) == ui::SettingsSaveModel::SaveNow::Late) {
            std::cerr << "[settings] the settings' save still runs at the end: its thread is left to it\n";
        } else {
            s_settings_save.stop();
        }
    } catch (...) {
    }
}

void finish_drop_worker() noexcept {
    stop_drop_worker();
}

bool finish_background_writes(unsigned wait_ms) noexcept {
    try {
        return s_writers.finish(std::chrono::milliseconds(wait_ms));
    } catch (...) {
        return false;
    }
}

}  // namespace galaxy::render}
