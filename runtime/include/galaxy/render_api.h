#pragma once

// The renderer API the host calls (D3D12 or Vulkan behind one RenderCore): window, the game's records and
// presentation, the game's scene and light reports, and the native settings overlay.

#include "galaxy/render/render_config.h"
#include "galaxy/render/pointer_response.h"
#include "galaxy/controller_roster.h"
#include "galaxy/host_pointer_events.h"

#include <chrono>
#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <span>
#include <vector>

struct NebulaFrameList;
struct NebulaOutputPicture;

namespace galaxy::render {

class TextureStore;
namespace core {
class Registries;
}

struct HostPointerState {
    bool window_focused = false;
    bool inside_client = false;
    bool absolute_valid = false;
    bool left_button = false;
    bool right_button = false;
    int client_x = 0;
    int client_y = 0;
    int client_width = 0;
    int client_height = 0;
    std::uint64_t absolute_sequence = 0;
    // GetTickCount64 time (ms) at which the position of absolute_sequence was published; a host clock, not the
    // The time base of HID report deadlines.
    std::uint64_t absolute_acquired_ms = 0;
    std::uint32_t debug_flags = 0;
    std::uint32_t debug_error = 0;
    std::uintptr_t debug_window = 0;
    float fraction_x = 0.0f;  // a pen's place past the whole pixel (host_pointer_events.h)
    float fraction_y = 0.0f;
};

struct HostClientExtent {
    int width = 0;
    int height = 0;
};

// The window's current client area, read directly rather than from the pointer state.
[[nodiscard]] HostClientExtent current_host_client_extent() noexcept;

// The picture shape selected by the aspect setting, latched each video frame: the window's client
// extent limited to kNarrowestContentAspect..kWidestContentAspect, or the chosen ratio.
[[nodiscard]] HostClientExtent aspect_latch_extent() noexcept;

// Creates the window and the renderer (device, swap chain, queues, root signature, pipelines, upload buffers).
// Returns false on failure.
bool initialize(int width, int height);
// The reason initialize failed, as shown to the player; empty when unknown.
std::string startup_failure();

// Whether a game frame presents as soon as the renderer reaches its end (else only at the host's presents): off while
// the host's fast start shows one frame a display period. On by default.
void set_frame_end_presents(bool enabled) noexcept;

// Walks the frame list attached (attach_frame_list) and optionally presents: the newest picture, or black when
// `black`. Nothing attached: at most a present. `list_shows`: the game shows the attached list's picture (the frame
// clock shows a picture and the start does not skip frames), so with in-between pictures its sequence starts as it
// arrives (I-004); otherwise it is shown by the present the next step asks for.
void render_frame(bool present_swap_chain = true, bool black = false, bool list_shows = false);
// Simulation thread, as each step starts: the moment its step clock set for it (qpc_now() ticks). The frame the next
// render_frame hands over arrives at that moment for the interpolation's clock, not when the thread got to run: a late
// wake would otherwise move the frame's place in time. Used once; 0 or none: render_frame's own time.
void set_step_moment(std::int64_t qpc) noexcept;

// Blocks until the render queue and every in-flight render chunk are idle.
void wait_for_render_idle();

// At a host's exit that ends the process without the renderer's shutdown: the pictures handed to an extension are
// taken from the GPU and written first. False when the render thread did not answer within `limit_ms`.
bool finish_pictures(std::uint32_t limit_ms);
// At the same exit: the pipelines made since the start's set written to the driver cache's file, so the next start loads
// them (ray tracing turned on in play: its passes take a cold driver half a minute). False when not done in `limit_ms`.
bool save_pipelines_at_exit(std::uint32_t limit_ms);


// The services' registries and texture store; any thread.
[[nodiscard]] core::Registries& registries() noexcept;
// The pipelines made, and those the settings in use still want; warm: every one the start wants is in the driver's cache
// from an earlier run (a load, not a compile), so nothing need wait for them.
struct PipelineProgress {
    std::uint32_t done = 0u, left = 0u;
    // Forms the start's set left out (the narrow scene's motion forms, texture target forms no run has drawn): made out of play, before
    // the first scene's picture and beside what a scene's load waits for. No load waits for these: a draw that needs one first asks for it.
    std::uint32_t later = 0u;
    std::uint32_t traced = 0u;                     // of `left`: the forms the tracer alone draws, while it does not draw yet
    std::uint32_t passes_done = 0u, passes = 0u;  // the tracer's passes made, and being made
    bool warm = false;
    bool compiles = false;  // the driver's cache does not hold the start's set: made from nothing (galaxy::start_wait_phase)

    // What the first start's screen waits for: all of it, so the next start has nothing to compile.
    [[nodiscard]] constexpr std::uint32_t left_for_start() const noexcept { return passes + (warm ? 0u : left + later); }
    // What the benchmark waits for before it measures: not the forms left for later, which are made out of play alone, and its whole run is play.
    [[nodiscard]] constexpr std::uint32_t left_for_benchmark() const noexcept { return passes + (warm ? 0u : left); }
    // What a loaded scene waits for: its raster's. The tracer starts when its own are made, the raster drawing until then.
    [[nodiscard]] constexpr std::uint32_t left_for_load() const noexcept { return left - traced; }
    // How far it is, in 10,000ths. A pass counts as the pipelines a thread makes meanwhile (measured: 6 s against 23 ms).
    [[nodiscard]] constexpr std::uint32_t share() const noexcept {
        const std::uint64_t made = done + std::uint64_t{passes_done} * 256u;
        const std::uint64_t all = made + left + later + std::uint64_t{passes} * 256u;
        return all != 0u ? static_cast<std::uint32_t>(made * 10000u / all) : 0u;
    }
};
[[nodiscard]] PipelineProgress pipeline_progress() noexcept;
// While a scene's load waits for its pipelines: the pipeline workers at the normal priority, not the lowest. Any thread.
void set_pipelines_hurried(bool hurried) noexcept;
// A phone writes its pipeline cache seldom in play (pipeline_workers.h): at a load's end and a menu's opening it is asked
// for what is new. Elsewhere nothing. Any thread.
void request_pipeline_save() noexcept;
// The first start's preparing screen is over. With ray tracing off on a device that can trace, a first start (or the first after an
// update or a new driver) makes the tracer's pipelines behind it too, so turning it on later finds them in the driver's cache.
void set_start_prepared() noexcept;
// Deterministic runs, at a scene's load gate: the render thread makes every pipeline registered so far and every form left
// for a load before its next picture (the workers hurried, the render thread waiting), so the scene's pictures find them made. Any thread.
void drain_pipelines() noexcept;
// The start check (P-346): the walks count their draws from here on, and the draws drawn so far (read once the render
// thread is idle).
void count_every_draw(bool on) noexcept;
[[nodiscard]] std::uint64_t draws_counted() noexcept;
[[nodiscard]] TextureStore& textures() noexcept;
// The list the next render_frame hands over.
void attach_frame_list(NebulaFrameList* list) noexcept;
// svc.display (galaxy/render/display_outputs.h): `list` is output `output`'s picture, after the step's own; it is released,
// shown or not. Simulation thread; never waits for the render thread.
void submit_display(std::uint32_t output, const NebulaOutputPicture& picture, NebulaFrameList* list);
// Any thread: an output's surface is there or has to go (Manager::set_wake).
void wake_displays() noexcept;
// Simulation thread: how the game's bloom goes through the renderer (NEBULA_OPTION_BLOOM: 0 not at all, 1 its scene
// kept, 2 drawn by it; galaxy/render/game_bloom.h).
[[nodiscard]] unsigned bloom_route() noexcept;
// Simulation thread: the movie frame the game draws (movie_playback.h); every later submission carries it until the
// next. `data`: the cooked movie (null keeps the one given).
void attach_movie_frame(const char* name, std::int32_t frame, float frame_rate, const void* data, std::uint64_t size,
                        std::uint32_t width, std::uint32_t height);



// Pumps window messages; the host's main loop calls it periodically.
void pump_messages();
[[nodiscard]] bool quit_requested() noexcept;

// The window is minimised: the renderer presents nothing of its own (no repeated pictures, no generated frames) and waits for
// work without polling. The host sets it together with the game's own suspension. A covered window is not this: the game
// goes on and the renderer stops presenting by itself. `window_occluded` is the OS's own word that the whole window is covered
// (Direct3D 12's present status; Vulkan on Windows reports none, so false there).
void set_window_hidden(bool hidden) noexcept;
[[nodiscard]] bool window_occluded() noexcept;
// A window in sight but not in front (another program is, or its own dialog is not the active one) is played and shown as in
// front, in-between pictures included (PW4): a game on a second monitor is watched while the player works on the first. Only
// minimised (set_window_hidden) or covered (window_occluded) stops the renderer's own pictures.

// The latest pointer state of the native window, from its client-area mouse messages and the OS cursor position.
[[nodiscard]] HostPointerState poll_host_pointer_state() noexcept;
[[nodiscard]] host::HostPointerTransitionPoll poll_host_pointer_transition(
    std::uint64_t after_sequence) noexcept;

// Native settings overlay, drawn after the display picture blit and before Present. F1 toggles it whenever the native window
// has focus; every change arrives through the window thread's key messages.
struct NativeSettingsOverlaySnapshot {
    bool visible = false;
    bool dirty = false;
    bool save_error = false;
    unsigned tab = 0;
    unsigned row = 0;
    unsigned tab_count = 0;
    unsigned row_count = 0;
    // Draft changes not yet applied, and a display change awaiting "keep".
    unsigned pending_changes = 0;
    bool confirming_display = false;
};
struct DisplayPresentStats {
    std::uint64_t presented = 0;
    // Game-timed presents of a new DisplayTexture::picture_number, each counted once at most.
    // Frame-rate-decoupling re-presents and replays of an older copy do not count.
    std::uint64_t new_pictures_shown = 0;
    std::uint64_t pictures_shown_again = 0;
    std::uint64_t last_presented_frame_stamp = 0;
    std::uint64_t last_presented_picture = 0;
    std::uint32_t last_presented_slot = 0;
};

[[nodiscard]] bool native_settings_overlay_visible() noexcept;
// Nebula's screens with small text (the settings menu, the achievement board) ask for the 2D layer at the window's
// resolution while they show, whatever the HUD's (the game module's sharp_2d).
// The renderer's start, step by step ("[boot] renderer ..." lines: milliseconds since the step before).
void boot_step(const char* step) noexcept;
// One part of such a step (a log line alone): how long since `from`. Parts on two threads may lie beside each other.
void boot_part(const char* part, std::chrono::steady_clock::time_point from) noexcept;
void request_sharp_2d(bool on) noexcept;
[[nodiscard]] bool sharp_2d_requested() noexcept;
// The scale the 2D layer was last drawn at (the scene target in use as the scene ended: the output scene target, else the render scene target),
// in lines; 0 before the first scene ends. Any thread.
[[nodiscard]] unsigned layer_2d_lines() noexcept;
// The mouse wheel's turn since the last call, in 120ths of a notch, positive away from the player (host_window's
// pointer_wheel: the settings menu takes the wheel itself while it shows). Any thread.
[[nodiscard]] std::int32_t take_pointer_wheel() noexcept;

// The native game's HOME Menu with its choices, taking the keyboard and controllers while open: return
// to the game, reset, or leave it, the last two after "are you sure?". The game opens it
// (home_menu_open) and polls each frame: -1 nothing chosen yet, 0 return to the game, 1 leave the game, 2 reset. The game
// draws it from home_menu_view (NEBULA_HOME_MENU_VIEW) and sends the pointer's answers.
void home_menu_open() noexcept;
[[nodiscard]] int home_menu_poll() noexcept;
void home_menu_close() noexcept;
[[nodiscard]] bool home_menu_visible() noexcept;
[[nodiscard]] int home_menu_view() noexcept;
void home_menu_point(unsigned answer) noexcept;
void home_menu_choose(unsigned answer) noexcept;
[[nodiscard]] bool native_window_input_captured() noexcept;
// `was_down` is Win32 LPARAM bit 30. Repeated F1 messages are consumed without
// toggling so keyboard autorepeat cannot flap the overlay. `shift`: a Shift key was held (Shift+Tab turns the
// settings back a page). `modified`: Ctrl, Alt, Windows or Command was held (no screenshot then: F2 alone takes one).
// The window lost the keyboard: a CONTROLS row that waits for a press waits no longer.
void native_settings_focus_lost() noexcept;
[[nodiscard]] bool native_settings_handle_window_key(
    std::uintptr_t virtual_key,
    bool was_down,
    std::uint32_t normalized = 0u,
    bool shift = false,
    bool modified = false);
// A key from a controller.
bool native_settings_pad_key(std::uintptr_t virtual_key);
// A mouse button while a binding waits for its input: true when it took it.
[[nodiscard]] bool native_settings_capture_mouse(galaxy::input::MouseButton button);
// The wheel's turn in 120ths of a notch; false while the menu is closed.
[[nodiscard]] bool native_settings_wheel(int delta);
// Text typed while a mod's text option is being typed in (UTF-8: WM_CHAR, SDL's text input). False: none is.
[[nodiscard]] bool native_settings_handle_window_text(std::string_view utf8);
// A text option is being typed in: the host shows its on-screen keyboard (SDL_StartTextInput).
[[nodiscard]] bool native_settings_text_wanted() noexcept;
void native_settings_files_dropped(std::vector<std::filesystem::path> files);
// The files this start was given to import (--import: Open with, a file's association), once: the window hands them to
// native_settings_files_dropped. From then on a restart of this start leaves them out (--imports-taken), so an import
// that restarts the game is not made again.
[[nodiscard]] std::vector<std::filesystem::path> native_settings_take_launch_imports();
[[nodiscard]] bool native_settings_launch_imports_taken() noexcept;
// The player dragged the window to `width` x `height` on `monitor` (the device name the settings keep; empty: unknown):
// the windowed size and the monitor, saved.
void native_settings_window_resized(unsigned width, unsigned height, const char* monitor);
// The system took the window into or out of full screen (macOS's green button, Window menu, Escape): DISPLAY MODE is
// `mode` (kDisplayWindowed or kDisplayBorderless), saved (P-105).
void native_settings_display_mode_changed(unsigned mode);
// The graphics device lost at the renderer's next frame, as a driver reset loses it (an extension's lose_gpu_device).
void lose_gpu_device() noexcept;
// True while the renderer makes a new graphics device after a loss (a test run's stall watchdog leaves that time out).
[[nodiscard]] bool device_rebuilding() noexcept;
// The graphics devices made after a loss since the start: what was drawn once and kept (a Mii's face) went with the last one.
[[nodiscard]] std::uint32_t devices_remade() noexcept;
// The pipelines made while a preparation waited for them (the stall watchdog takes each as progress).
[[nodiscard]] std::uint64_t pipelines_prepared() noexcept;
// Delivers an overlay key to the window thread (controller navigation).
void native_settings_post_key(std::uintptr_t virtual_key) noexcept;
// Delivers a keyboard key to the window thread, as the keyboard gives it (a harness's `key` step): a keyboard binding
// waiting for its key takes it, which a controller's key never does.
void native_settings_post_keyboard_key(std::uintptr_t virtual_key) noexcept;
// How many keys the window thread has given the menu and the menu is done with: a harness's `key` step with fixed steps
// waits for its own.
[[nodiscard]] std::uint64_t native_settings_window_keys_done() noexcept;
// The bit the SDL and Apple hosts' menu-key queues mark a keyboard key with (above every key code).
inline constexpr std::uintptr_t kMenuKeyKeyboard = std::uintptr_t{1} << 30;
// The bit a controller's menu key carries when it is a held direction's repeat (native_settings_pad_step), not a press.
inline constexpr std::uintptr_t kMenuKeyRepeat = std::uintptr_t{1} << 29;
// The mods saved differ from the ones this run started with.
[[nodiscard]] bool native_settings_mods_changed();

// The settings menu as it stands, for the native game's own menu (NebulaSettingsMenu) and the overlay alike: the
// pages, the open page's rows (the overlay's English), the selection and what the line under the page says.
struct NativeSettingsViewRow {
    std::string label;
    std::string value;
    bool heading = false;  // a section's title, never selected
    bool changes = false;  // left and right change it
    bool name = false;     // its value is a name (a monitor, a controller, a graphics card): shown as is
    bool inputs = false;   // its value lists inputs (keys, buttons, sticks), each named on its own
    bool active = false;   // its value is the controller in use
    bool label_name = false;  // its label is a name (a mod's, its option's): shown as is
    bool buttons = false;     // its value is its buttons' words, '|' between them
    unsigned mod_list = 0u;   // the MODS page's lists: 1 off, 2 on (a mod, or the list's title)
    bool held = false;        // a mod picked up to move
    bool shared = false;      // shown red: a binding with an input another control is bound to as well (both act
                              // together), or a mod on the MODS page's lists with errors
    bool changed = false;     // the player changed it and has not applied it
    bool off = false;         // disabled: dimmed
    bool swatch = false;      // its button's word is a colour, shown beside it
    bool card = false;        // a choice with a picture, laid in a grid of cards
    bool chosen = false;      // the card of the value the option has
    std::string mii;          // a Mii's ID whose face is shown beside its button; "" none
    std::shared_ptr<const struct NativeSettingsPicture> thumb;  // a card's picture (NativeSettingsPicture)
    unsigned slider_steps = 0u;  // a setting along a range: its steps, and the one it is at
    unsigned slider_at = 0u;
};
enum class NativeSettingsStatus : unsigned {
    Help,             // the selected row's description
    CaptureKey,       // a binding waits for a key or mouse button
    CapturePad,       // a binding waits for a button, stick or trigger
    Message,          // a message for a moment (status_text)
    DlssAsk,          // download DLSS? (yes: Apply, its license: Revert, no: Close)
    DlssInstalling,   // DLSS downloads (status_number percent; Close stops it)
    DlssRestart,      // DLSS installed: restart now? (yes: Apply, later: Close)
    DlssFailed,       // DLSS was not installed
    KeepDisplay,      // keep the new display? (status_number seconds left)
    SaveFailed,       // the settings could not be written
    Pending,          // status_number changes wait to be applied
    Applied,          // just applied
    LanguageRestart,  // the new language applies at the next start
    ModsRestart,      // the mod changes apply at the next start
    GpuRestart,       // the new graphics card applies at the next start
    Leave,            // leaving with changes not applied: apply or discard them first? status_number: how many, its page
                      // of the list << 16, the list's pages << 24; long_text: the page (ui/settings_diff.h changes_text)
    ModsRestartAsk,   // mod changes applied: restart now? (yes: Apply, later: Close)
    JoyCon,           // Pair Joy-Con: status_number has the halves (kJoyCon* bits); Close leaves
    DiagnosticsAsk,   // restart and record a diagnostics run? (yes: Apply, no: Close)
    ModsCodeAsk,      // a mod turned on brings code: allow it? (status_text: its name; yes: Apply, no: Close)
    XessAsk,          // download XeSS? (yes: Apply, its license: Revert, no: Close)
    XessInstalling,   // XeSS downloads (status_number percent; Close stops it)
    XessRestart,      // XeSS installed: restart now? (yes: Apply, later: Close)
    XessFailed,       // XeSS was not installed
    License,          // the maker's license: long_text a page (next: Apply, before: Revert, back: Close)
    Preparing,        // pipelines the settings in use want are still being made (status_number percent)
    Arrange,          // the phone's on-screen controls are dragged where they go (save: Apply, the game's places: Revert,
                      // cancel: Close)
    ModAbout,         // a mod's description and pictures, a page at a time: long_text and picture, status_number the
                      // page's from 1, or -(page * 4 + 1 loading, 2 unreadable, 3 missing) for a picture not shown
                      // (next: Apply, before: Revert, back: Close)
    ModRemoveAsk,     // remove the mod whose page is open? status_number 1: to the recycle bin; 2 more: the modpack it is a
                      // member of, with all its members (yes: Apply, no: Close)
    ModForgetAsk,     // forget what a removed mod kept? (status_text: its id), or, status_number 1, delete the profile
                      // status_text names? (yes: Apply, no: Close)
    BenchmarkAsk,     // restart and run the benchmark? (yes: Apply, no: Close)
    BenchmarkResults, // the benchmark's results, a page at a time: status_text the title, long_text the table
                      // (settings_benchmark_page.h), status_number page << 8 | pages, the summary's picture its graph
                      // (next: Apply, before: Revert, back: Close)
    BenchmarkSendAsk, // send the last result? status_number 1: Revert shows the report (yes: Apply, no: Close)
    RendererRestart,  // the new renderer applies at the next start
    BenchmarkSending, // the report is being sent (no answer until it ends)
    BenchmarkSent,    // the report reached the developer (OK: Apply or Close)
    BenchmarkSendFailed, // the report was not sent: status_number's low byte why (benchmark_menu::SendOutcome),
                         // status_text the error (OK: Apply or Close)
    HdrCalibration,      // the HDR calibration (ui/hdr_calibration.h): status_number its step, the slider's place and its
                         // last place, status_text the level (next or save: Apply, back: Revert, cancel: Close; the
                         // slider: Change, SetValue)
    KeepInput,           // keep this input mode? status_number the seconds left (yes: Apply, no: Close)
    DenoiserAsk,         // ray tracing needs its denoiser, NVIDIA NRD: download it? status_number megabytes (yes: Apply, its
                         // license: Revert, no: Close)
    DenoiserInstalling,  // it downloads (status_number percent; Close stops it)
    DenoiserRestart,     // it is installed: restart now? (yes: Apply, later: Close)
    DenoiserNotInstalled, // it is not, and nothing was applied: status_number 1 without an internet connection (OK: Apply or
                          // Close)
    ModResetAsk,         // reset a mod's settings to their defaults? status_text the mod (yes: Apply, no: Close)
    ModColor,            // a mod's colour picker: status_text the option's name and value, long_text the pick's state
                         // (native/include/nebula_color_wheel.h); keep: Apply, put back: Close
    RetroPhone,          // sign in to RetroAchievements with a phone: long_text what to do, the picture the QR code
                         // (back: Close)
};
// A picture the menu shows (a mod's icon or one of its pictures): RGBA8 rows, tightly packed, straight alpha.
struct NativeSettingsPicture {
    unsigned width = 0u;
    unsigned height = 0u;
    std::vector<std::uint8_t> rgba;
};
// The Pair Joy-Con screen's status_number (nebula_game_api.h's NEBULA_JOYCON_*, checked alike in host_main.cpp).
inline constexpr int kJoyConLeftBit = 1;       // a left half is connected
inline constexpr int kJoyConRightBit = 2;      // a right half is connected
inline constexpr int kJoyConLeftHeldBit = 4;   // its L is held
inline constexpr int kJoyConRightHeldBit = 8;  // its R is held
inline constexpr int kJoyConPairedBit = 16;    // a pair was just made
inline constexpr int kJoyConLeftPressesShift = 8;    // 4 bits: the left halves' button presses, counted round
inline constexpr int kJoyConRightPressesShift = 12;  // 4 bits: the right halves'
// The benchmark's frames as the results' summary draws them (nebula_game_api.h graph_*, bench::FrameGraph): each column's
// mean and longest frame time in milliseconds, the column where each stage starts. Empty on any other page.
struct NativeSettingsGraph {
    std::vector<float> mean_ms, longest_ms;
    std::vector<unsigned> stage_starts;
    bool operator==(const NativeSettingsGraph&) const = default;
};
// The footer's buttons (nebula_game_api.h NEBULA_SETTINGS_FOOTER_*).
enum class NativeSettingsFooter : unsigned {
    Page,  // Apply and Back
    Done,  // one button with Apply's key (Apply): an import's result
    Back,  // one button with Back's key (Close): back from a screen, or a question's safe no
    None,  // none: the answer is on the screen's rows, or nothing is answered (a save being written)
};
inline constexpr std::size_t kNativeSettingsCrumbsMax = 3u;
struct NativeSettingsView {
    bool open = false;
    unsigned page = 0u;
    std::vector<std::string> pages;
    unsigned controls_page = 0u;
    unsigned input = 0u;  // what the player last used: 0 keyboard, 1 Xbox-style, 2 Nintendo, 3 PlayStation
    std::vector<NativeSettingsViewRow> rows;
    unsigned selected = 0u;
    unsigned selected_button = 0u;  // the selected row's, when it has buttons
    std::string help;
    bool help_as_is = false;  // the help is already in the played language (a mod's refusal): not translated
    NativeSettingsStatus status = NativeSettingsStatus::Help;
    int status_number = 0;
    std::string status_text;
    std::string long_text;
    std::shared_ptr<const NativeSettingsPicture> picture;
    bool picture_header = false;  // the picture goes over the page's text (a mod's banner on its first ABOUT page)
    NativeSettingsGraph graph;
    // A question or a screen of its own is up (settings_subflow_locked): no page is turned, by key, button or swipe.
    bool locked = false;
    bool pending = false;  // changes wait to be applied
    // A screen of its own: where it is, in parts shown in the pages' buttons' place (host words, "MODS", "LOG"; at most
    // kNativeSettingsCrumbsMax); the last one a name shown as is when crumb_last_name. Empty on a page.
    std::vector<std::string> crumbs;
    bool crumb_last_name = false;
    bool crumb_name_middle = false;  // the name is the one before the last
    NativeSettingsFooter footer = NativeSettingsFooter::Page;
    std::string footer_word;  // Done's or Back's word (a host word); empty: Apply's or Back's own
};
// The menu as it stands. The first call hands the drawing to the game: the overlay draws nothing of its own after.
[[nodiscard]] NativeSettingsView native_settings_view();
// What mods set with set_option and mods.ini does not have yet, written now (the game's end, a restart, a phone's going to
// the background). Nothing to write: nothing done.
void save_mod_option_writes();
// What the hints name now (NativeSettingsView::input): the button style chosen, else what the player last used.
[[nodiscard]] unsigned native_settings_hint_input();
// The pointer's input to the menu (the game's own menu takes the pointer; the window thread the keyboard and pads).
// CloseUnseen is the host's own: the game's close where it shows no menu (before its first 3D scene, the boot). It
// closes a menu that asks nothing; one that asks is hidden as it stands, nothing answered, until
// native_settings_reopen_held at the game's first 3D scene opens it again (asked at each scene frame: the first one no
// host extension holds, galaxy::extensions::holds_menus).
enum class NativeSettingsInput : unsigned { Open = 1, Close, SelectPage, SelectRow, Change, Apply, Revert, Press, MoveMod, SetValue, CloseUnseen, Pick, Grid };
void native_settings_input(NativeSettingsInput input, int arg);
void native_settings_reopen_held();

// GPU time by pass (the settings overlay's SYSTEM page): off at every start; while it is on, the renderer writes a timestamp at
// each pass boundary of every frame and reads them back a frame later; while it is off it records and reads nothing. A pass's
// time is a running average (about ten frames) over the frames that ran it, in milliseconds.
struct GpuPassTime {
    const char* name;  // static text
    float ms;
};
void set_gpu_timing(bool on) noexcept;
[[nodiscard]] bool gpu_timing_on() noexcept;
// The passes that have a time, at most `capacity`; how many.
[[nodiscard]] std::size_t gpu_pass_times(GpuPassTime* out, std::size_t capacity) noexcept;

// The process's use of the GPU's memory and the system's budget for it, in bytes (false before the renderer starts or where
// the device cannot say). The render thread: the renderer keeps its last reading unguarded.
[[nodiscard]] bool video_memory(std::uint64_t& usage, std::uint64_t& budget) noexcept;

// What the renderer runs now, whatever the settings ask (the benchmark's result says both). The render thread: the scene
// targets' samples a pixel; what cleans the traced light's noise: "ray reconstruction", "metalfx denoised", "built-in" (the
// tracer's own filters), or "none" where nothing is traced; and the temporal upscaler (RenderConfig::upscaler's numbering, 0
// none).
[[nodiscard]] unsigned running_scene_samples() noexcept;
[[nodiscard]] const char* running_denoiser() noexcept;
[[nodiscard]] unsigned running_temporal_upscaler() noexcept;

// The frames the game has shown (display copies) and how the presents met them.
[[nodiscard]] std::uint64_t pictures_made() noexcept;
[[nodiscard]] DisplayPresentStats display_present_stats() noexcept;

}  // namespace galaxy::render
