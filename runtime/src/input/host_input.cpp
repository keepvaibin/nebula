// The host's controls: keyboard and mouse, controllers, the pointer and its sources, binding capture, button
// icons, vibration, and the scripted and replayed test input, as the input the game reads.
#include "galaxy/game_paths.h"
#include "galaxy/launch_args.h"

#include "galaxy/platform_time.h"
#include "galaxy/controller_hid.h"
#include "galaxy/wiimote_hid.h"
#include "galaxy/input_bindings.h"
#include "galaxy/native_input.h"
#include "galaxy/input/co_star.h"
#include "galaxy/luma_input_service.h"
#include "galaxy/input/controls_engine.h"
#include "galaxy/input/device_presence.h"
#include "galaxy/input/extension_devices.h"
#include "galaxy/input/input_sample_hook.h"
#include "galaxy/input/live_controls_engine.h"
#include "galaxy/input/raw_mouse_win32.h"
#include "galaxy/input/impulses.h"
#include "galaxy/input/pen.h"
#include <bit>
#include "galaxy/input/stick_shape.h"
#include "galaxy/input/key_positions.h"
#include "galaxy/input/key_positions_win32.h"
#include "galaxy/input/keyboard_state.h"
#include "galaxy/menu_pads.h"
#include "galaxy/native_settings_pad.h"
#include "galaxy/pointer_control.h"
#include "galaxy/input/rumble_route.h"
#include "galaxy/rumble.h"
#include "galaxy/tilt.h"
#include "galaxy/display_aspect.h"
#include "galaxy/render_api.h"
#include "galaxy/runtime_settings.h"
#include "galaxy/scope_exit.h"

#include "galaxy/windows_api.h"
#include "galaxy/windows_power.h"
#include "galaxy/render/display_windows_win32.h"
#include <Xinput.h>
#include <mmdeviceapi.h>
#include <wrl/client.h>
#include <xaudio2.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cctype>
#include <cerrno>
#include <chrono>
#include <condition_variable>
#include <cassert>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <sstream>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

namespace galaxy::host {
using namespace controls;

static std::atomic<HostPointerProvider> g_host_pointer_provider{nullptr};
static std::atomic<HostPointerTransitionProvider>
    g_host_pointer_transition_provider{nullptr};
static std::atomic<NativeKeyboardCaptureProvider>
    g_native_keyboard_capture_provider{nullptr};
static std::atomic<NativeSettingsVisibleProvider> g_native_settings_visible{nullptr};
static std::atomic<NativeSettingsKeySink> g_native_settings_key_sink{nullptr};
static galaxy::input::KeyboardEventState g_keyboard_events;
// Source of the latest window message per key and for the mouse: true when it came from SendInput
// rather than a device (GetCurrentInputMessageSource).
static std::array<std::atomic<bool>, 256> g_window_key_injected{};
static std::atomic<bool> g_pointer_move_injected{false};
static std::atomic<bool> g_pointer_button_injected{false};

// Controller binding capture (overlay CONTROLS page). State: 0 idle, else
// (slot << 8) | (1 + scheme) while armed. The result is (1 << 16) | kind << 8 | code.
static std::atomic<std::uint64_t> g_binding_capture_armed{0u};
static std::atomic<std::uint32_t> g_binding_capture_result{0u};
static std::atomic<HKL> g_keyboard_layout{nullptr};
// The device that last gave input, for the CONTROLS page: (scheme << 32) | slot.
constexpr std::uint64_t kLastInputNone = ~std::uint64_t{0};
constexpr std::uint64_t kLastInputKeyboard = ~std::uint64_t{0} - 1u;
static std::atomic<std::uint64_t> g_last_input{kLastInputNone};

// An armed capture holds the scheme as 1 + scheme in its low byte and the
// device slot above it.
constexpr input::ControlScheme capture_scheme_of(std::uint64_t armed) noexcept {
    return static_cast<input::ControlScheme>((std::max<std::uint64_t>(armed & 0xffu, 1u)) - 1u);
}

void arm_controller_binding_capture(input::ControlScheme scheme, std::uint32_t slot) noexcept {
    g_binding_capture_result.store(0u, std::memory_order_release);
    g_binding_capture_armed.store((static_cast<std::uint64_t>(slot) << 8u) | (1u + static_cast<std::uint64_t>(scheme)),
                                  std::memory_order_release);
    if (input::scheme_uses_hid(scheme)) {
        ensure_controller_hid_started();
    }
}

void cancel_controller_binding_capture() noexcept {
    g_binding_capture_armed.store(0u, std::memory_order_release);
}

std::optional<input::InputSource> take_controller_binding_capture() noexcept {
    const std::uint32_t result = g_binding_capture_result.exchange(0u, std::memory_order_acq_rel);
    if ((result & 0x10000u) == 0u) {
        return std::nullopt;
    }
    return input::InputSource{static_cast<input::SourceKind>((result >> 8u) & 0xffu),
                              static_cast<std::uint8_t>(result & 0xffu)};
}

namespace {
std::atomic<bool> g_input_missing_shown{false};
}  // namespace

void arrange_touch_controls() noexcept {}

bool touch_arranging() noexcept {
    return false;
}

void finish_arranging_touch_controls(bool) noexcept {}

void reset_arranged_touch_controls() noexcept {}

void input_mode_changed() noexcept {}

bool touch_controls_present() noexcept {
    return false;
}

TouchControlsSettings touch_controls_settings() noexcept {
    return {};
}

void set_touch_controls_settings(const TouchControlsSettings&) noexcept {}

void reset_touch_controls_places() noexcept {}

namespace {

// Whether the system lists an input device of either kind (RIM_TYPEKEYBOARD, RIM_TYPEMOUSE).
bool raw_input_lists(DWORD kind, DWORD other) noexcept {
    const auto holds = [kind, other](const RAWINPUTDEVICELIST* devices, UINT listed) {
        for (UINT i = 0; i < listed; ++i) {
            if (devices[i].dwType == kind || devices[i].dwType == other) {
                return true;
            }
        }
        return false;
    };
    RAWINPUTDEVICELIST devices[32];
    UINT count = static_cast<UINT>(std::size(devices));
    const UINT listed = GetRawInputDeviceList(devices, &count, sizeof(RAWINPUTDEVICELIST));
    if (listed != static_cast<UINT>(-1)) {
        return holds(devices, listed);
    }
    // No answer: nothing says they are gone.
    if (GetLastError() != ERROR_INSUFFICIENT_BUFFER) {
        return true;
    }
    // More devices than the first list holds: `count` says how many, and a few more may have arrived since.
    try {
        std::vector<RAWINPUTDEVICELIST> more(static_cast<std::size_t>(count) + 8u);
        UINT room = static_cast<UINT>(more.size());
        const UINT all = GetRawInputDeviceList(more.data(), &room, sizeof(RAWINPUTDEVICELIST));
        return all == static_cast<UINT>(-1) || holds(more.data(), all);
    } catch (...) {
        return true;
    }
}

}  // namespace

bool keyboard_or_mouse_attached() noexcept {
    return raw_input_lists(RIM_TYPEKEYBOARD, RIM_TYPEMOUSE);
}

bool mouse_attached() noexcept {
    return raw_input_lists(RIM_TYPEMOUSE, RIM_TYPEMOUSE);
}

void set_input_missing_shown(bool shown) noexcept {
    g_input_missing_shown.store(shown, std::memory_order_relaxed);
}

bool input_missing_shown() noexcept {
    return g_input_missing_shown.load(std::memory_order_relaxed);
}

// What the arrays that receive this list hold (input::kMaxControllers) covers every source.
static_assert(input::kMaxControllers >= XUSER_MAX_COUNT + kMaxHidPads);

// Published by the presence thread (xinput_present_mask, hid_controllers): no device is asked on the caller's thread.
std::size_t connected_controllers(std::span<input::ControllerInfo> out) noexcept {
    const std::uint32_t xinput = xinput_present_mask();
    std::size_t count = 0;
    for (DWORD slot = 0; slot < XUSER_MAX_COUNT && count < out.size(); ++slot) {
        if ((xinput & (1u << slot)) == 0u) continue;
        input::ControllerInfo& info = out[count++];
        info = {};
        info.scheme = input::ControlScheme::Xbox;
        info.slot = static_cast<std::uint32_t>(slot);
        info.model = "Xbox controller";
        info.battery = xinput_battery(static_cast<std::uint32_t>(slot));
    }
    return count + hid_controllers(out.subspan(count));
}

std::optional<input::DeviceKey> last_input_device() noexcept {
    const std::uint64_t key = g_last_input.load(std::memory_order_relaxed);
    if (key == kLastInputNone) return std::nullopt;
    if (key == kLastInputKeyboard) return input::DeviceKey{input::ControlScheme::Keyboard, input::kKeyboardSlot};
    return input::DeviceKey{static_cast<input::ControlScheme>((key >> 32u) & 0xffu),
                            static_cast<std::uint32_t>(key & 0xffffffffu)};
}

void note_keyboard_input() noexcept {
    g_last_input.store(kLastInputKeyboard, std::memory_order_relaxed);
}

// The style Auto shows now (button_icons sets it, the settings menu reads it).
std::atomic<input::ButtonIconStyle> g_auto_icon_style{input::ButtonIconStyle::Game};

input::ButtonIconStyle button_icons_auto_style() noexcept {
    return g_auto_icon_style.load(std::memory_order_relaxed);
}

const input::KeyPositionMap& keyboard_position_map(HKL layout) {
    return key_positions_for_win32_layout(reinterpret_cast<std::uintptr_t>(layout));
}

char16_t key_character(input::InputSource source) noexcept {
    HKL layout = g_keyboard_layout.load(std::memory_order_acquire);
    if (layout == nullptr) layout = GetKeyboardLayout(0u);
    const std::uint32_t vk = source.kind == input::SourceKind::KeyPosition ? keyboard_position_map(layout).source(source.code) : source.code;
    // Letters and the punctuation keys (VK_OEM_1 up) print what the layout says; digits and named keys keep their names.
    if (!((vk >= 'A' && vk <= 'Z') || vk >= 0xBAu)) return 0;
    return static_cast<char16_t>(MapVirtualKeyExW(vk, MAPVK_VK_TO_CHAR, layout) & 0xFFFFu);  // the top bit: a dead key
}

bool key_opens_home(std::uintptr_t virtual_key) noexcept {
    if (virtual_key == 0u || virtual_key > 0xFFu) return false;
    HKL layout = g_keyboard_layout.load(std::memory_order_acquire);
    if (layout == nullptr) layout = GetKeyboardLayout(0u);
    const input::BindingTable keys = input::key_position_labels(
        input::get_controls_config().table(input::ControlScheme::Keyboard), keyboard_position_map(layout));
    return input::bindings_take_key(keys[input::GameInput::Home], static_cast<std::uint8_t>(virtual_key));
}

// What the layout keys (input::key_icon_layout_key) print on the keyboard the game's window reads: each one's
// character alone (a dead key's too: a German keyboard's ^ and its acute accent), as a capital; 0 where it prints none.
// The layout is the one the input path saw on the focused window (g_keyboard_layout), else this thread's; the labels
// are looked up again only when it changes. The game thread's only.
std::array<std::uint16_t, input::kKeyIconLayoutCount> keyboard_layout_labels() noexcept {
    static std::array<std::uint16_t, input::kKeyIconLayoutCount> s_labels{};
    static HKL s_layout = nullptr;
    static bool s_looked = false;
    HKL layout = g_keyboard_layout.load(std::memory_order_acquire);
    if (layout == nullptr) layout = GetKeyboardLayout(0u);
    if (s_looked && layout == s_layout) return s_labels;
    s_looked = true;
    s_layout = layout;
    for (std::size_t i = 0; i < s_labels.size(); ++i) {
        // The top bit marks a dead key; the character is in the low word.
        wchar_t character[2] = {static_cast<wchar_t>(
                                    MapVirtualKeyExW(input::key_icon_layout_key(i), MAPVK_VK_TO_CHAR, layout) & 0xFFFFu),
                                L'\0'};
        if (character[0] != L'\0') CharUpperBuffW(character, 1u);
        s_labels[i] = static_cast<std::uint16_t>(character[0]);
    }
    return s_labels;
}

input::ButtonIconSpec button_icons(bool menu) noexcept {
    using input::ButtonIconStyle;
    using input::ControlScheme;
    // The game's thread asks each frame.
    // The pads attached: at once when a controller comes or goes or the last input's device changes, else once a second
    // (galaxy/input/device_presence.h; the presence thread's and the worker's lists).
    static input::PresenceWatch s_presence;
    static std::array<ControlScheme, input::kMaxControllers> s_attached{};
    static std::array<std::uint32_t, input::kMaxControllers> s_attached_slot{};
    static std::array<input::ButtonIconModel, input::kMaxControllers> s_attached_icons{};
    static std::size_t s_attached_count = 0u;
    static std::optional<input::DeviceKey> s_device;
    static std::optional<ControlScheme> s_pad;
    static std::uint32_t s_pad_slot = 0u;
    const std::optional<input::DeviceKey> device = last_input_device();
    const std::uint64_t now_ms = GetTickCount64();
    if (input::presence_stale(s_presence, input::controllers_generation(), device != s_device, now_ms)) {
        s_device = device;
        std::array<input::ControllerInfo, input::kMaxControllers> attached{};
        s_attached_count = connected_controllers(attached);
        for (std::size_t i = 0; i < s_attached_count; ++i) {
            s_attached[i] = attached[i].scheme;
            s_attached_slot[i] = attached[i].slot;
            s_attached_icons[i] = attached[i].icons;
        }
    }
    const auto attached = [](ControlScheme scheme) {
        return std::find(s_attached.begin(), s_attached.begin() + s_attached_count, scheme) !=
                   s_attached.begin() + s_attached_count;
    };
    // The pad in use while it is attached; else the family remembered while such a pad is attached, else the first
    // pad attached, else none.
    if (device.has_value() && input::scheme_is_gamepad(device->scheme) && attached(device->scheme)) {
        s_pad = device->scheme;
        s_pad_slot = device->slot;
    } else if (s_pad.has_value() && !attached(*s_pad)) {
        s_pad = s_attached_count != 0u ? std::optional<ControlScheme>(s_attached[0]) : std::nullopt;
        s_pad_slot = s_attached_slot[0];
    }
    const std::optional<ControlScheme> pad = s_pad;
    // That pad's own model, else that of the first of its family attached.
    input::ButtonIconModel model = input::ButtonIconModel::Standard;
    bool model_found = false;
    for (std::size_t i = 0; pad.has_value() && i < s_attached_count; ++i) {
        if (s_attached[i] == *pad && (!model_found || s_attached_slot[i] == s_pad_slot)) {
            model = s_attached_icons[i];
            model_found = true;
        }
    }
    // Auto's: a real Wii Remote's own while one is in use; the keyboard's while it is (a key or a mouse button pressed
    // since a controller's last input; with no controller attached and none used, from the start), and always in the
    // keyboard and mouse input mode, never in the controller one; else the controller's family. Moving the mouse alone
    // leaves them (a controller's player may aim with it).
    // (input::auto_icon_style; the keyboard is at hand while no controller is remembered.)
    const RuntimeInputMode mode = get_runtime_settings().input_mode;
    const input::LastInput last = !device.has_value()                     ? input::LastInput::None
                                  : device->scheme == ControlScheme::Keyboard ? input::LastInput::Keyboard
                                                                              : input::LastInput::Pad;
    const ButtonIconStyle auto_style =
        real_wiimote_in_use() ? ButtonIconStyle::Game
                              : input::auto_icon_style(last, pad, !pad.has_value(), mode == RuntimeInputMode::KeyboardMouse,
                                                       mode == RuntimeInputMode::Controller);
    g_auto_icon_style.store(auto_style, std::memory_order_relaxed);
    ButtonIconStyle style = auto_style;
    switch (get_runtime_settings().button_icons) {
    case ButtonIcons::Auto: break;
    case ButtonIcons::Game: style = ButtonIconStyle::Game; break;
    case ButtonIcons::Xbox: style = ButtonIconStyle::Xbox; break;
    case ButtonIcons::Nintendo: style = ButtonIconStyle::Nintendo; break;
    case ButtonIcons::PlayStation: style = ButtonIconStyle::PlayStation; break;
    case ButtonIcons::Keyboard: style = ButtonIconStyle::Keyboard; break;
    }
    // The bindings of the controller in use; a style chosen without one takes its own family's. A chosen style shows
    // the bound buttons by place (an 8BitDo pad seen as an Xbox one, with Nintendo's labels). The keyboard's are its own.
    const ControlScheme scheme = style == ButtonIconStyle::Keyboard  ? ControlScheme::Keyboard
                                 : pad.has_value()                   ? *pad
                                 : style == ButtonIconStyle::Nintendo    ? ControlScheme::SwitchPro
                                 : style == ButtonIconStyle::PlayStation ? ControlScheme::PlayStation
                                                                         : ControlScheme::Xbox;
    // Worked out again only when the bindings, the style, the controller or the context change.
    static std::uint64_t s_generation = ~std::uint64_t{0};
    static ButtonIconStyle s_style = ButtonIconStyle::Game;
    static ControlScheme s_scheme = ControlScheme::Keyboard;
    static input::ButtonIconModel s_model = input::ButtonIconModel::Standard;
    static bool s_menu = false;
    static HKL s_key_layout = nullptr;
    static input::ButtonIconSpec s_spec;
    const std::uint64_t generation = input::controls_config_generation();
    const HKL key_layout = g_keyboard_layout.load(std::memory_order_acquire);
    if (generation != s_generation || style != s_style || scheme != s_scheme || model != s_model || menu != s_menu ||
        key_layout != s_key_layout) {
        s_generation = generation;
        s_style = style;
        s_scheme = scheme;
        s_model = model;
        s_menu = menu;
        s_key_layout = key_layout;
        auto bindings = input::get_controls_config().table(scheme);
        if (scheme == ControlScheme::Keyboard)
            bindings = input::key_position_labels(bindings, keyboard_position_map(key_layout));
        s_spec = input::button_icon_spec(style, bindings, menu, model);
    }
    if (style == ButtonIconStyle::Keyboard) s_spec.layout = keyboard_layout_labels();
    return s_spec;
}

void publish_native_window_key_state(std::uint32_t key, bool down) noexcept {
    if (key <= 0xffu) g_keyboard_events.legacy_level(static_cast<std::uint8_t>(key), down);
}

void publish_native_window_key_event(std::uint32_t key, std::uintptr_t message_bits,
                                    bool down, bool repeat, bool injected) {
    if (key > 0xffu) return;
    const auto scan = static_cast<std::uint8_t>((message_bits >> 16u) & 0xffu);
    const bool extended = (message_bits & (std::uintptr_t{1} << 24u)) != 0;
    const std::uint32_t token = scan != 0 ? scan | (extended ? 0x100u : 0u) : 0x10000u | key;
    g_keyboard_events.event(token, static_cast<std::uint8_t>(key), key_position_from_win32_scan(scan, extended),
                            down, repeat, injected);
    g_window_key_injected[key].store(injected, std::memory_order_relaxed);
    if (down && !injected) note_keyboard_input();
}

void publish_native_window_input_origin(std::uint32_t key, bool injected) noexcept {
    if (key < g_window_key_injected.size()) {
        g_window_key_injected[key].store(injected, std::memory_order_relaxed);
        g_keyboard_events.legacy_origin(static_cast<std::uint8_t>(key), injected);
    }
    if (!injected) note_keyboard_input();
}

void publish_native_pointer_input_origin(bool button, bool injected) noexcept {
    (button ? g_pointer_button_injected : g_pointer_move_injected)
        .store(injected, std::memory_order_relaxed);
    if (button && !injected) note_keyboard_input();
}

bool native_window_key_injected(std::uint32_t key) noexcept {
    return key < g_window_key_injected.size() &&
           g_window_key_injected[key].load(std::memory_order_relaxed);
}

bool native_pointer_input_injected(bool button) noexcept {
    return (button ? g_pointer_button_injected : g_pointer_move_injected)
        .load(std::memory_order_relaxed);
}

void publish_native_window_key_press(std::uint32_t key) noexcept {
    if (key <= 0xffu) g_keyboard_events.legacy_press(static_cast<std::uint8_t>(key));
}

void clear_native_window_key_presses() noexcept {
    g_keyboard_events.clear();
}

struct HostPointerTransitionConsumerState {
    std::uint64_t cursor{};
    std::uint64_t focus_epoch{1};
    bool left_button{};
    bool right_button{};
};

static std::mutex g_host_pointer_transition_mutex;
static HostPointerTransitionConsumerState g_host_pointer_transition_state{};

void install_host_pointer_provider(HostPointerProvider provider) noexcept {
    g_host_pointer_provider.store(provider, std::memory_order_release);
}

void install_host_pointer_transition_provider(
    HostPointerTransitionProvider provider) noexcept {
    const std::lock_guard<std::mutex> lock(g_host_pointer_transition_mutex);
    g_host_pointer_transition_provider.store(provider, std::memory_order_release);
    g_host_pointer_transition_state = {};
}

void install_native_keyboard_capture_provider(
    NativeKeyboardCaptureProvider provider) noexcept {
    g_native_keyboard_capture_provider.store(
        provider,
        std::memory_order_release);
}

bool native_keyboard_capture_active() noexcept {
    const NativeKeyboardCaptureProvider provider =
        g_native_keyboard_capture_provider.load(std::memory_order_acquire);
    return provider != nullptr && provider();
}

void install_native_settings_pad_hooks(
    NativeSettingsVisibleProvider visible,
    NativeSettingsKeySink sink) noexcept {
    g_native_settings_visible.store(visible, std::memory_order_release);
    g_native_settings_key_sink.store(sink, std::memory_order_release);
}

namespace {

std::uint64_t host_pointer_now_ms() noexcept {
    return static_cast<std::uint64_t>(GetTickCount64());
}

struct HostPointerButtonSample {
    bool left_button{};
    bool right_button{};
    bool has_transition_coordinates{};
    HostPointerCoordinates transition_coordinates{};
    std::uint64_t transition_sequence{};
    std::uint64_t transition_absolute_acquired_ms{};
};

// A journal that breaks its own rules (P-288): logged, asserted in a debug build, and the buttons taken from the pointer's
// state now with the cursor at the newest edge, as after an overrun; never an exception on the live-controls path.
void resync_host_pointer_journal(const char* what, std::uint64_t latest_sequence, const HostPointerState& current) {
    std::cerr << "[input] pointer journal: " << what << " (cursor=" << g_host_pointer_transition_state.cursor
              << " latest=" << latest_sequence << "), buttons resynchronised\n";
    assert(!"host pointer journal invariant failed");
    g_host_pointer_transition_state.cursor = latest_sequence;
    g_host_pointer_transition_state.left_button = current.left_button;
    g_host_pointer_transition_state.right_button = current.right_button;
}

HostPointerButtonSample consume_host_pointer_button_transitions(
    const HostPointerState& current,
    bool preserve_each_edge) {
    const std::lock_guard<std::mutex> lock(g_host_pointer_transition_mutex);
    const HostPointerTransitionProvider provider =
        g_host_pointer_transition_provider.load(std::memory_order_acquire);
    if (provider == nullptr) {
        return HostPointerButtonSample{
            current.left_button,
            current.right_button,
            false,
            {},
            0,
            0};
    }

    HostPointerButtonSample sample{};
    constexpr std::size_t kMaximumDrain =
        kHostPointerTransitionCapacity + 1u;
    bool drain_completed = false;
    for (std::size_t drained = 0; drained < kMaximumDrain; ++drained) {
        const HostPointerTransitionPoll poll =
            provider(g_host_pointer_transition_state.cursor);
        if (poll.current_focus_epoch < g_host_pointer_transition_state.focus_epoch) {
            g_host_pointer_transition_state.focus_epoch = poll.current_focus_epoch;
            resync_host_pointer_journal("focus epoch went back", poll.latest_sequence, current);
            sample = {};
            drain_completed = true;
            break;
        }
        if (poll.current_focus_epoch > g_host_pointer_transition_state.focus_epoch) {
            // Focus cancellation is authoritative even while older edges are queued. Those edges retire
            // without replaying a click after focus has changed; every current-epoch edge is kept.
            g_host_pointer_transition_state.focus_epoch = poll.current_focus_epoch;
            g_host_pointer_transition_state.left_button = false;
            g_host_pointer_transition_state.right_button = false;
            sample = {};
        }
        if (poll.result == HostPointerTransitionReadResult::Overflow) {
            // The window thread published more edges than the journal holds while this reader was away (a stall
            // of seconds under a hammered button): the lost edges are dropped and the buttons are what the pointer
            // state reports now, as after a focus change.
            std::cerr << "[input] pointer journal overrun: cursor=" << g_host_pointer_transition_state.cursor
                      << " latest=" << poll.latest_sequence << ", buttons resynchronised\n";
            g_host_pointer_transition_state.cursor = poll.latest_sequence;
            g_host_pointer_transition_state.left_button = current.left_button;
            g_host_pointer_transition_state.right_button = current.right_button;
            sample = {};
            drain_completed = true;
            break;
        }
        if (poll.result == HostPointerTransitionReadResult::Empty) {
            drain_completed = true;
            break;
        }
        if (poll.result != HostPointerTransitionReadResult::Ready) {
            resync_host_pointer_journal("invalid read result", poll.latest_sequence, current);
            sample = {};
            drain_completed = true;
            break;
        }
        const HostPointerTransition& transition = poll.transition;
        if (transition.sequence !=
                g_host_pointer_transition_state.cursor + 1u ||
            transition.focus_epoch > poll.current_focus_epoch) {
            resync_host_pointer_journal("sequence gap or edge from a later focus", poll.latest_sequence, current);
            sample = {};
            drain_completed = true;
            break;
        }

        g_host_pointer_transition_state.cursor = transition.sequence;
        if (transition.focus_epoch < g_host_pointer_transition_state.focus_epoch) {
            continue;
        }
        switch (transition.kind) {
        case HostPointerTransitionKind::LeftDown:
            g_host_pointer_transition_state.left_button = true;
            break;
        case HostPointerTransitionKind::LeftUp:
            g_host_pointer_transition_state.left_button = false;
            break;
        case HostPointerTransitionKind::RightDown:
            g_host_pointer_transition_state.right_button = true;
            break;
        case HostPointerTransitionKind::RightUp:
            g_host_pointer_transition_state.right_button = false;
            break;
        case HostPointerTransitionKind::CancelAll:
            g_host_pointer_transition_state.left_button = false;
            g_host_pointer_transition_state.right_button = false;
            break;
        }
        sample.has_transition_coordinates =
            transition.coordinates.absolute_valid;
        sample.transition_coordinates = transition.coordinates;
        sample.transition_sequence = transition.sequence;
        sample.transition_absolute_acquired_ms =
            transition.absolute_acquired_ms;
        if (preserve_each_edge) {
            drain_completed = true;
            break;
        }
    }
    if (!drain_completed) {
        resync_host_pointer_journal("drain did not end", g_host_pointer_transition_state.cursor, current);
        sample = {};
    }

    sample.left_button = g_host_pointer_transition_state.left_button;
    sample.right_button = g_host_pointer_transition_state.right_button;
    return sample;
}

struct NativeHidControllerState {
    bool connected = false;
    DWORD slot = XUSER_MAX_COUNT;
    WORD buttons = 0;
    BYTE left_trigger = 0;
    BYTE right_trigger = 0;
    float left_x = 0.0f;
    float left_y = 0.0f;
    float right_x = 0.0f;
    float right_y = 0.0f;
};

// Runs the settings-overlay controller chord and navigation on one pad sample (live or replayed).
// `buttons` is what the game sees; true means sticks and triggers must read neutral too.
bool route_native_settings_pad(std::uint16_t& buttons, float stick_x, float stick_y, float right_y) {
    const NativeSettingsVisibleProvider visible =
        g_native_settings_visible.load(std::memory_order_acquire);
    const NativeSettingsKeySink sink =
        g_native_settings_key_sink.load(std::memory_order_acquire);
    if (visible == nullptr || sink == nullptr) {
        return false;
    }
    static galaxy::input::NativeSettingsPadState s_state{};
    const galaxy::input::NativeSettingsPadStep step =
        galaxy::input::native_settings_pad_step(
            s_state, buttons, stick_x, stick_y, visible(), GetTickCount64(), right_y);
    for (std::size_t i = 0; i < step.key_count; ++i) {
        sink(step.keys[i] | (((step.repeats >> i) & 1u) != 0u ? galaxy::render::kMenuKeyRepeat : 0u));
    }
    buttons = step.game_buttons;
    return step.game_neutral;
}

// Every connected XInput pad: the slots the presence thread found (xinput_present_mask), so no empty slot is asked
// here; a slot that stops answering is handed back to it. Sticks are normalised with the left stick shaped by
// `left_shape` (stick_shape.h: its dead zones and curve) and the right raw; the pointer applies a radial dead zone.
std::size_t poll_native_xinput_pads(
    galaxy::input::StickShape left_shape,
    std::array<NativeHidControllerState, XUSER_MAX_COUNT>& out) {
    const std::uint32_t present = xinput_present_mask();
    std::size_t count = 0;
    for (DWORD slot = 0; slot < XUSER_MAX_COUNT; ++slot) {
        if ((present & (1u << slot)) == 0u) {
            continue;
        }
        XINPUT_STATE state{};
        if (XInputGetState(slot, &state) != ERROR_SUCCESS) {
            xinput_slot_lost(slot);
            continue;
        }
        NativeHidControllerState& controller = out[count++];
        controller = {};
        controller.connected = true;
        controller.slot = slot;
        controller.buttons = state.Gamepad.wButtons;
        controller.left_trigger = state.Gamepad.bLeftTrigger;
        controller.right_trigger = state.Gamepad.bRightTrigger;
        // The stick shaped radially (P-073: a small push at an angle keeps its angle), with the player's outer dead zone
        // and curve.
        const galaxy::input::StickVector left = galaxy::input::shape_stick(
            galaxy::input::normalize_xinput_axis(state.Gamepad.sThumbLX, 0),
            galaxy::input::normalize_xinput_axis(state.Gamepad.sThumbLY, 0), left_shape);
        controller.left_x = left.x;
        controller.left_y = left.y;
        controller.right_x = galaxy::input::normalize_xinput_axis(state.Gamepad.sThumbRX, 0);
        controller.right_y = galaxy::input::normalize_xinput_axis(state.Gamepad.sThumbRY, 0);
    }
    return count;
}

// The remappable controls as the input consumer sees them: a cached copy
// refreshed when the published generation changes (one atomic load per
// sample). The window publishes keyboard events separately.
struct LiveControls {
    galaxy::input::ControlsConfig config = galaxy::input::default_controls_config();
    std::uint64_t generation = 0;
};

const LiveControls& live_controls() {
    static LiveControls s_live{};
    const std::uint64_t generation = galaxy::input::controls_config_generation();
    if (generation != s_live.generation) {
        s_live.config = galaxy::input::get_controls_config();
        s_live.generation = generation;
    }
    return s_live;
}

std::int16_t deadzone_counts(float fraction) {
    return static_cast<std::int16_t>(std::clamp(
        std::lround(static_cast<double>(fraction) * 32767.0), 0l, 32767l));
}

// Vibration (controller_hid.h): the controller in use, its strength setting and the window focus. The live input
// path sets these each sample and the game's motor state reads them when it is published. Game thread only; the
// replay path leaves it empty (no controller vibrates).
struct RumbleHost {
    RumbleTarget target{};
    std::uint8_t strength = 0;
    bool focused = false;
};
RumbleHost g_rumble_host{};
void publish_rumble_for_mode(std::uint8_t strength, std::optional<std::uint32_t> star_pointer_mode) noexcept;

// `right_deadzone` is radial (pointer_control.h); the right stick must arrive
// without a per-axis dead zone.
galaxy::input::PadSample pad_sample_from_xinput(const NativeHidControllerState& controller,
                                                float right_deadzone) {
    galaxy::input::PadSample sample{};
    sample.connected = controller.connected;
    sample.scheme = galaxy::input::ControlScheme::Xbox;
    sample.buttons = controller.buttons;
    sample.axes[0] = controller.left_x;
    sample.axes[1] = controller.left_y;
    const galaxy::input::StickVector right =
        galaxy::input::apply_radial_deadzone(controller.right_x, controller.right_y, right_deadzone);
    sample.axes[2] = right.x;
    sample.axes[3] = right.y;
    sample.axes[4] = static_cast<float>(controller.left_trigger) / 255.0f;
    sample.axes[5] = static_cast<float>(controller.right_trigger) / 255.0f;
    return sample;
}

std::size_t collect_hid_pads(const galaxy::input::ControlsConfig& config, HidRead how, std::vector<LivePad>& out) {
    static std::vector<HidPadState> pads;  // the game thread's, reused each frame
    const std::size_t count = read_hid_pads(pads, how);
    out.assign(count, LivePad{});
    const std::uint64_t now_us = controller_hid_now_us();
    for (std::size_t i = 0; i < count; ++i) {
        const galaxy::input::SchemeTuning& tuning = config.tune(pads[i].scheme);
        LivePad& live = out[i];
        live = {};
        live.sample = galaxy::input::switch_hid::pad_sample_from(
            pads[i].decoded, pads[i].scheme, pads[i].left, pads[i].right, 0.0f, 0.0f);
        // The move stick shaped once (stick_shape.h): the inner and outer dead zones and the curve.
        const galaxy::input::StickVector move = galaxy::input::shape_stick(
            live.sample.axes[0], live.sample.axes[1], {tuning.stick_deadzone, tuning.stick_outer, tuning.stick_curve});
        live.sample.axes[0] = move.x;
        live.sample.axes[1] = move.y;
        const galaxy::input::StickVector right = galaxy::input::apply_radial_deadzone(
            live.sample.axes[2], live.sample.axes[3], tuning.pointer_deadzone);
        live.sample.axes[2] = right.x;
        live.sample.axes[3] = right.y;
        live.imu_live = pads[i].imu_live;
        live.gyro_missing = pads[i].gyro_missing;
        const bool shaking = pads[i].shake_until_us != 0u && now_us < pads[i].shake_until_us;
        live.shake_remote = shaking && tuning.motion_shake == galaxy::input::MotionShake::Remote;
        live.shake_nunchuk = shaking && tuning.motion_shake == galaxy::input::MotionShake::Nunchuk;
        live.gyro_x = pads[i].gyro_x;
        live.gyro_y = pads[i].gyro_y;
        live.touch_live = pads[i].touch_live;
        live.touch_dx = pads[i].touch_dx;
        live.touch_dy = pads[i].touch_dy;
        live.raw_motion = pads[i].imu_sampled;
        for (std::size_t axis = 0; axis < 3u; ++axis) {
            live.gyro_rad[axis] = pads[i].imu_sample.gyro[axis];
            live.accel_g[axis] = pads[i].imu_sample.accel[axis];
        }
        live.touch_surface = pads[i].touch_live;
        live.touch_held = pads[i].touch_down;
        live.touch_at[0] = pads[i].touch_x;
        live.touch_at[1] = pads[i].touch_y;
        live.gravity_valid = pads[i].gravity_valid && pads[i].imu_live;
        live.gravity = pads[i].gravity;
        live.device_slot = pads[i].slot;
    }
    return count;
}

// The menu's side of the pads (menu_pads.h): one step for every host.
galaxy::input::MenuPads g_menu_pads;  // the game thread's
std::span<const galaxy::input::MenuPad> menu_pads_of(std::span<const LivePad> pads) {
    static std::vector<galaxy::input::MenuPad> s_pads;  // the game thread's, reused each frame
    s_pads.clear();
    for (const LivePad& pad : pads) {
        s_pads.push_back({pad.sample, pad.device_slot});
    }
    return s_pads;
}

bool route_native_settings_pads(std::span<LivePad> pads, bool capture_finished) {
    // A capture's press stays away from the overlay's navigation until it is released, and while capturing the pads reach
    // neither overlay nor game.
    const bool waiting = capture_finished || g_binding_capture_armed.load(std::memory_order_acquire) != 0u;
    const galaxy::input::MenuPadWord all = g_menu_pads.word(waiting, menu_pads_of(pads));
    if (waiting) {
        for (LivePad& pad : pads) {
            pad.sample.buttons = 0u;
            pad.sample.axes = {};
        }
        return true;
    }
    if (!all.connected) {
        return false;
    }
    std::uint16_t game_word = all.buttons;
    const bool neutral = route_native_settings_pad(game_word, all.stick_x, all.stick_y, all.right_y);
    const galaxy::input::MenuPadHold hold = galaxy::input::menu_pad_hold(all, game_word, neutral);
    for (LivePad& pad : pads) {
        if (!pad.sample.connected) {
            continue;
        }
        galaxy::input::hold_from_game(pad.sample, hold);
        if (hold.neutral) {
            pad.shake_remote = pad.shake_nunchuk = false;
            pad.gyro_x = pad.gyro_y = 0.0f;
            pad.touch_dx = pad.touch_dy = 0.0f;
        }
    }
    return hold.neutral;
}

// Returns true on the sample that completes a capture.
bool service_binding_capture(std::span<const LivePad> pads) {
    const std::uint64_t armed = g_binding_capture_armed.load(std::memory_order_acquire);
    std::optional<galaxy::input::MenuPadWait> wait;
    if (armed != 0u) {
        wait = galaxy::input::MenuPadWait{{capture_scheme_of(armed), static_cast<std::uint32_t>(armed >> 8u)}, armed};
    }
    const auto source = g_menu_pads.capture(wait, menu_pads_of(pads));
    if (!source) {
        return false;
    }
    std::uint64_t expected = armed;
    if (!g_binding_capture_armed.compare_exchange_strong(expected, 0u, std::memory_order_acq_rel)) {
        return false;
    }
    g_binding_capture_result.store(
        0x10000u | (static_cast<std::uint32_t>(source->kind) << 8u) | source->code,
        std::memory_order_release);
    const NativeSettingsKeySink sink = g_native_settings_key_sink.load(std::memory_order_acquire);
    if (sink != nullptr) {
        sink(kBindingCaptureKey);
    }
    return true;
}

bool current_process_runtime_window(HWND& window);

bool foreground_process_window(HWND& window) {
    window = GetForegroundWindow();
    if (window == nullptr || !IsWindow(window) || !IsWindowVisible(window)) {
        return false;
    }
    DWORD pid = 0;
    GetWindowThreadProcessId(window, &pid);
    if (pid != GetCurrentProcessId()) {
        return false;
    }
    // A mod's display in front: keys and controllers are the game's, and its window is the one the mouse is read on.
    return !galaxy::display::is_display_window(window) || current_process_runtime_window(window);
}

bool current_process_window_under_cursor(POINT& cursor, HWND& window) {
    if (!GetCursorPos(&cursor)) {
        window = nullptr;
        return false;
    }
    HWND hovered = WindowFromPoint(cursor);
    if (hovered == nullptr) {
        window = nullptr;
        return false;
    }
    if (HWND root = GetAncestor(hovered, GA_ROOT); root != nullptr) {
        hovered = root;
    }
    if (!IsWindow(hovered) || !IsWindowVisible(hovered) || galaxy::display::is_display_window(hovered)) {
        window = nullptr;
        return false;
    }
    DWORD pid = 0;
    GetWindowThreadProcessId(hovered, &pid);
    if (pid != GetCurrentProcessId()) {
        window = nullptr;
        return false;
    }
    window = hovered;
    return true;
}

bool current_process_runtime_window(HWND& window) {
    // The runtime's own window once found: a search walks every top-level window of the desktop, and this is asked
    // each frame while the pointer is elsewhere. It is searched for again when that window is gone or has no client area.
    static std::atomic<HWND> s_runtime_window{nullptr};
    if (const HWND known = s_runtime_window.load(std::memory_order_relaxed); known != nullptr) {
        DWORD known_pid = 0;
        RECT known_client{};
        if (IsWindow(known) && IsWindowVisible(known) && GetWindowThreadProcessId(known, &known_pid) != 0u &&
            known_pid == GetCurrentProcessId() && GetClientRect(known, &known_client) &&
            known_client.right > known_client.left && known_client.bottom > known_client.top) {
            window = known;
            return true;
        }
        s_runtime_window.store(nullptr, std::memory_order_relaxed);
    }
    struct SearchState {
        DWORD pid = GetCurrentProcessId();
        HWND window = nullptr;
        HWND fallback_window = nullptr;
        std::int64_t fallback_area = 0;
    } state{};

    EnumWindows(
        [](HWND candidate, LPARAM user) -> BOOL {
            auto* search = reinterpret_cast<SearchState*>(user);
            if (candidate == nullptr || !IsWindow(candidate)) {
                return TRUE;
            }
            DWORD pid = 0;
            GetWindowThreadProcessId(candidate, &pid);
            if (pid != search->pid) {
                return TRUE;
            }
            if (!IsWindowVisible(candidate)) {
                return TRUE;
            }
            RECT client{};
            if (!GetClientRect(candidate, &client) ||
                client.right <= client.left ||
                client.bottom <= client.top) {
                return TRUE;
            }
            const std::int64_t area =
                static_cast<std::int64_t>(client.right - client.left) *
                static_cast<std::int64_t>(client.bottom - client.top);
            if (area > search->fallback_area) {
                search->fallback_window = candidate;
                search->fallback_area = area;
            }
            wchar_t class_name[64]{};
            if (GetClassNameW(candidate, class_name,
                              static_cast<int>(
                                  sizeof(class_name) /
                                  sizeof(class_name[0]))) == 0 ||
                lstrcmpW(class_name, L"NebulaRuntimeWndR") != 0) {
                return TRUE;
            }
            search->window = candidate;
            return FALSE;
        },
        reinterpret_cast<LPARAM>(&state));

    if (state.window != nullptr) {
        s_runtime_window.store(state.window, std::memory_order_relaxed);
    }
    window = state.window != nullptr ? state.window : state.fallback_window;
    return window != nullptr;
}

galaxy::input::NativeMousePointerProjection project_client_mouse_pointer(
    bool window_focused,
    bool absolute_valid,
    bool inside_client,
    int client_x,
    int client_y,
    int client_width,
    int client_height,
    float fraction_x = 0.0f,
    float fraction_y = 0.0f) {
    const auto actual = galaxy::render::current_host_client_extent();
    if (actual.width > 1 && actual.height > 1 &&
        (actual.width != client_width ||
         actual.height != client_height)) {
        // A mouse sample from before a resize is not projected through the new window shape while the game's
        // aspect is being latched.
        return {};
    }
    const auto content=galaxy::g_presentation_content.read();
    if (!content || content->surface_width!=client_width ||
        content->surface_height!=client_height) return {};
    const auto viewport=content->viewport;
    return galaxy::input::project_native_mouse_pointer({
        window_focused,
        absolute_valid,
        inside_client,
        client_x,
        client_y,
        client_width,
        client_height,
        viewport,
        fraction_x,
        fraction_y,
    });
}

class WindowLiveControlsHost final : public LiveControlsHost {
public:
    WindowLiveControlsHost(HWND window, bool focused, const PointerSample* given)
        : window_(window), focused_(focused), given_(given) {}
    std::uint64_t now_ms() override { return host_pointer_now_ms(); }
    std::uint64_t now_us() override { return controller_hid_now_us(); }
    bool injected(bool button) override { return native_pointer_input_injected(button); }
    PresentCursor present_cursor() override { return given_ != nullptr ? nullptr : &::galaxy::host::present_cursor; }
    PresentCursor present_gyro() override { return &::galaxy::host::present_gyro; }
    PointerSample pointer(bool buttons_allowed, bool check_hover) override {
        if (given_ != nullptr) return *given_;
        const auto provider = g_host_pointer_provider.load(std::memory_order_acquire);
        if (provider == nullptr) return {};
        auto position = provider();
        const auto buttons = consume_host_pointer_button_transitions(position, buttons_allowed);
        position.left_button = buttons.left_button;
        position.right_button = buttons.right_button;
        if (buttons.has_transition_coordinates) {
            position.absolute_valid = buttons.transition_coordinates.absolute_valid;
            position.inside_client = buttons.transition_coordinates.inside_client;
            position.client_x = buttons.transition_coordinates.client_x;
            position.client_y = buttons.transition_coordinates.client_y;
            position.client_width = buttons.transition_coordinates.client_width;
            position.client_height = buttons.transition_coordinates.client_height;
            position.fraction_x = buttons.transition_coordinates.fraction_x;
            position.fraction_y = buttons.transition_coordinates.fraction_y;
        }
        const auto projected = project_client_mouse_pointer(position.window_focused, position.absolute_valid,
            position.inside_client, position.client_x, position.client_y, position.client_width, position.client_height,
            position.fraction_x, position.fraction_y);
        bool deliver = false;
        if (check_hover && (position.left_button || position.right_button)) {
            POINT cursor{};
            HWND hovered_window = nullptr;
            HWND game_window = reinterpret_cast<HWND>(position.debug_window);
            if (game_window != nullptr) {
                if (HWND root = GetAncestor(game_window, GA_ROOT); root != nullptr) game_window = root;
            }
            const bool under_cursor = game_window != nullptr &&
                current_process_window_under_cursor(cursor, hovered_window) && hovered_window == game_window;
            deliver = select_host_pointer_mouse_button_delivery(position.window_focused, position.absolute_valid,
                position.inside_client, projected.visible, under_cursor);
        }
        // The pointer is the window's cursor position (WM_MOUSEMOVE, one OS pointer curve): no raw device motion is read.
        return {true, position.window_focused, position.absolute_valid, position.inside_client,
                position.left_button, position.right_button, deliver, buttons.has_transition_coordinates,
                position.absolute_sequence, buttons.transition_sequence, projected,
                false};
    }
    LookSample look() override {
        // The mouse's own counts since the last sample (WM_INPUT), asked only while a mod's look is on; they are counted
        // only while the window holds the mouse for it (raw input is registered then alone).
        const galaxy::input::RawMouseMotion motion = sample_native_raw_mouse();
        LookSample sample;
        sample.mouse_x = static_cast<float>(motion.x);
        sample.mouse_y = static_cast<float>(motion.y);
        return sample;
    }
    galaxy::input::NativeMousePointerProjection cursor() override {
        if (given_ != nullptr) return given_->projected;
        if (galaxy::display::cursor_on_display()) return {};
        POINT position{};
        HWND window = window_;
        bool active = focused_ && window != nullptr;
        if (!active) active = current_process_window_under_cursor(position, window);
        else if (!GetCursorPos(&position)) active = false;
        if (!active && current_process_runtime_window(window) && GetCursorPos(&position)) active = true;
        RECT client{};
        if (!active || !ScreenToClient(window, &position) || !GetClientRect(window, &client)) return {};
        const int width = client.right - client.left, height = client.bottom - client.top;
        if (width > 1 && height > 1 &&
            (position.x < 0 || position.y < 0 || position.x >= width || position.y >= height)) active = false;
        return project_client_mouse_pointer(active, active && width > 1 && height > 1, active,
            static_cast<int>(position.x), static_cast<int>(position.y), width, height);
    }
private:
    HWND window_;
    bool focused_;
    const PointerSample* given_;  // an extension's mouse, in place of the window's; none: null
};

// A mod's first-person look holds the mouse (LiveControlsResult::mouse_look). The game's thread only says whether the
// look wants it; the window's thread holds and gives it back (host_window_win32.cpp apply_mouse_look), at its own
// messages too, so a minimised or held game, a hang or a quit never leaves the cursor clipped (M-061).
void hold_mouse_for_look(HWND window, bool hold) {
    want_native_mouse_look(hold && window != nullptr);
}

// The live controls as the player's input: the bindings of every connected controller and of the keyboard and mouse,
// the pointer from whichever source moved last, tilt, shake and the scripted test input.
galaxy::input::PlayerInput build_live_input(
    std::uint64_t current_frame,
    const galaxy::RuntimeInputModeState& input_mode_state,
    galaxy::input::PlayContext play_context,
    galaxy::input::tilt::Section tilt_section) {
    const NativeInputScriptOverlay script = extension_controls(current_frame);
    // A hidden start (a test) is no keyboard or mouse source: no focus, key or cursor calls are made, while controllers
    // and extensions still work.
    const bool host_window_input_enabled = !::galaxy::launch_args().started_hidden;
    HWND focused_window = nullptr;
    const bool window_focused =
        host_window_input_enabled &&
        foreground_process_window(focused_window);
    const bool native_keyboard_captured =
        host_window_input_enabled && native_keyboard_capture_active();
    if (!window_focused || native_keyboard_captured) {
        clear_native_window_key_presses();
    }
    const LiveControls& controls = live_controls();
    // A test's controllers and mouse, in place of the machine's own (extension_devices.h).
    ExtensionDevices given = extension_devices(current_frame, controls.config);
    input::KeyboardSnapshot keyboard_sample;
    if (window_focused && !native_keyboard_captured) keyboard_sample = g_keyboard_events.sample();
    if (window_focused) {
        g_keyboard_layout.store(keyboard_sample.positions_available
            ? GetKeyboardLayout(GetWindowThreadProcessId(focused_window, nullptr)) : nullptr,
            std::memory_order_release);
    }
    auto keyboard_levels = keyboard_sample.all;
    // Older window dispatchers supply logical keys only; keep their existing behavior until scan events arrive.
    if (!keyboard_sample.positions_available)
        keyboard_levels = input::project_key_positions(keyboard_levels, input::KeyPositionMap{});

    const galaxy::RuntimeInputMode input_mode = input_mode_state.mode;
    // Auto: keyboard, mouse and controllers together. The two overrides keep
    // one source; the real Wii Remote mode uses neither.
    const bool use_keyboard = input_mode == galaxy::RuntimeInputMode::Auto ||
                              input_mode == galaxy::RuntimeInputMode::KeyboardMouse;
    const std::uint64_t capture_armed = g_binding_capture_armed.load(std::memory_order_acquire);
    const galaxy::input::ControlScheme capture_scheme = capture_scheme_of(capture_armed);
    const bool capturing = capture_armed != 0u;
    const bool controller_mode_polls =
        (input_mode == galaxy::RuntimeInputMode::Controller ||
         input_mode == galaxy::RuntimeInputMode::Auto) &&
        (window_focused || given.given);
    const bool poll_controller =
        controller_mode_polls || (capturing && capture_scheme == galaxy::input::ControlScheme::Xbox);
    const galaxy::input::SchemeTuning& xbox_tuning =
        controls.config.tune(galaxy::input::ControlScheme::Xbox);
    // Every XInput pad is read; the right stick arrives raw and the pointer
    // takes a radial dead zone.
    std::array<NativeHidControllerState, XUSER_MAX_COUNT> xinput_pads{};
    const std::size_t xinput_count = poll_controller && !given.given
        ? poll_native_xinput_pads({xbox_tuning.stick_deadzone, xbox_tuning.stick_outer, xbox_tuning.stick_curve}, xinput_pads)
        : 0u;
    const float xinput_pointer_deadzone_fraction =
        static_cast<float>(deadzone_counts(xbox_tuning.pointer_deadzone)) / 32767.0f;
    static std::vector<LivePad> pads;  // the game thread's, reused each frame
    pads.clear();
    for (std::size_t i = 0; i < std::max<std::size_t>(xinput_count, 1u); ++i) {
        LivePad& pad = pads.emplace_back();
        pad.device_slot = i < xinput_count ? static_cast<std::uint32_t>(xinput_pads[i].slot) : galaxy::input::kKeyboardSlot;
        pad.sample = pad_sample_from_xinput(
            i < xinput_count ? xinput_pads[i] : NativeHidControllerState{},
            xinput_pointer_deadzone_fraction);
    }
    // The worker keeps the presses made since the last read; those made while the game did not listen are nobody's.
    static bool hid_was_read = false;
    const bool read_hid =
        !given.given && (controller_mode_polls || (capturing && galaxy::input::scheme_uses_hid(capture_scheme)));
    if (read_hid) {
        ensure_controller_hid_started();
        static std::vector<LivePad> hid_pads;
        collect_hid_pads(controls.config, hid_was_read ? HidRead::Take : HidRead::Restart, hid_pads);
        pads.insert(pads.end(), hid_pads.begin(), hid_pads.end());
    }
    hid_was_read = read_hid;
    if (given.given) pads.assign(given.live().begin(), given.live().end());
    const std::span<LivePad> live_pads(pads.data(), pads.size());
    // A binding row takes its press from any controller, player 2's too, so before player 2 takes its own away.
    const bool capture_finished = service_binding_capture(live_pads);
    // Player 2 (co-star mode): the controller attached last, or the mouse beside one controller. The list's own order says
    // nothing (XInput's users, then the HID slots, and a slot let go is used again).
    CoStarRoute co_star;
    if (controller_mode_polls && !capturing) {
        static PadArrivals arrivals;
        const bool menu = galaxy::render::native_settings_overlay_visible() || galaxy::render::home_menu_visible();
        const bool allowed = (host_window_input_enabled || given.given) && !menu;
        co_star = take_co_star(live_pads, arrivals.newest(live_pads), {allowed, given.given ? &extension_mouse_attached : &mouse_attached});
    }
    const bool mouse_for_co_star = co_star.by == PlayerTwo::Mouse;
    // input 1.6: players 3 and 4 (and 2 without co-star) take their controllers out of player 1's, when a mod asked.
    static Seats seats;
    static PadArrivals seat_arrivals;
    static std::vector<LivePad> every_pad;  // as sampled, for the mods' hardware reads
    every_pad.clear();
    SeatPads seat_pads{};
    const std::size_t seats_wanted = galaxy::luma_input::seats_wanted();
    if (galaxy::luma_input::hardware_wanted()) every_pad.assign(live_pads.begin(), live_pads.end());
    if (co_star.by == PlayerTwo::Controller && !every_pad.empty()) every_pad.push_back(co_star.pad);
    if (controller_mode_polls && !capturing && (seats_wanted >= 2u || seats.gave[1] || seats.gave[2] || seats.gave[3])) {
        (void)seat_arrivals.newest(live_pads);
        const bool menu = galaxy::render::native_settings_overlay_visible() || galaxy::render::home_menu_visible();
        if (!menu) seat_pads = take_seats(live_pads, seat_arrivals.order(), seats_wanted,
                                          co_star.by != PlayerTwo::Nobody, seats);
    }
    // Before the overlay takes the pads: the controller the player is using, for the CONTROLS page. A gyro counts at a
    // hand's turn (gyro_takes_icons: 1 rad/s), not a resting pad's drift; its motion is summed since the last read.
    static std::uint64_t last_icon_read_us = 0u;
    const std::uint64_t icon_read_us = controller_hid_now_us();
    const float icon_seconds = last_icon_read_us != 0u && icon_read_us > last_icon_read_us
                                   ? std::clamp(static_cast<float>(icon_read_us - last_icon_read_us) * 1e-6f, 0.001f, 0.1f)
                                   : 1.0f / 60.0f;
    last_icon_read_us = icon_read_us;
    const auto content_aspect = static_cast<float>(galaxy::latched_content_aspect());
    for (const LivePad& pad : live_pads) {
        if (!pad.sample.connected) continue;
        if (pad_has_input(pad.sample) || pad.shake_remote || pad.shake_nunchuk ||
            gyro_takes_icons(pad.gyro_x, pad.gyro_y, controls.config.tune(pad.sample.scheme).gyro_sensitivity, content_aspect,
                             icon_seconds) ||
            std::fabs(pad.touch_dx) + std::fabs(pad.touch_dy) > 0.0005f) {
            g_last_input.store((static_cast<std::uint64_t>(pad.sample.scheme) << 32u) | pad.device_slot,
                               std::memory_order_relaxed);
        }
    }
    (void)route_native_settings_pads(live_pads, capture_finished);
    if (!controller_mode_polls) {
        for (LivePad& pad : live_pads) {
            pad = {};
        }
    }
    const bool controller_connected = std::any_of(live_pads.begin(), live_pads.end(),
        [](const LivePad& pad) { return pad.sample.connected; });
    const bool use_pads = controller_mode_polls && controller_connected;
    // With a controller attached, keys and mouse input synthesised by SendInput would double every
    // press and drag the pointer: Steam's desktop controller layout turns the same buttons and right
    // stick into keys and mouse motion. Only physical keyboard and mouse input counts then.
    const bool drop_injected = use_pads && input_mode == galaxy::RuntimeInputMode::Auto;
    if (drop_injected) {
        keyboard_levels = keyboard_sample.physical;
        if (!keyboard_sample.positions_available)
            keyboard_levels = input::project_key_positions(keyboard_levels, input::KeyPositionMap{});
    }
    if (given.given) {
        keyboard_levels = {};
        keyboard_levels.mouse = given.mouse_buttons;
    }
    if (keyboard_levels.key(VK_MBUTTON)) keyboard_levels.mouse |= 1u << 2u;
    if (keyboard_levels.key(VK_XBUTTON1)) keyboard_levels.mouse |= 1u << 3u;
    if (keyboard_levels.key(VK_XBUTTON2)) keyboard_levels.mouse |= 1u << 4u;
    // IN3: player 2's mouse is out of player 1's controls.
    const bool host_menu = galaxy::render::native_settings_overlay_visible() || galaxy::render::home_menu_visible();
    if (mouse_for_co_star) keyboard_levels.mouse = 0u;
    const bool allow_absolute_pointer =
        (host_window_input_enabled || given.mouse) && use_keyboard && !mouse_for_co_star &&
        !galaxy::is_wii_remote_mode(input_mode);

    LiveControlsFrame frame{controls.config};
    frame.pads = live_pads;
    frame.keyboard_levels = keyboard_levels;
    frame.script = script;
    frame.game_frame = current_frame;
    frame.script_pointer_grace_ms = 250u;
    frame.window_focused = window_focused || given.given;
    frame.use_keyboard = use_keyboard;
    frame.use_pads = use_pads;
    frame.allow_absolute_pointer = allow_absolute_pointer;
    frame.drop_injected = drop_injected;
    frame.context = play_context;
    frame.host_menu = host_menu;
    frame.tilt_section = tilt_section;
    // The wheel's turn and the pointer's moves since the last read (input/impulses.h); player 2's mouse keeps its own, and
    // a test's devices are not the machine's.
    static std::array<input::PointerMove, input::PointerTrail::kCapacity> moves;
    const std::int32_t wheel = input::g_binding_wheel.exchange(0, std::memory_order_relaxed);
    const std::size_t move_count = input::g_pointer_trail.take(moves);
    if (!mouse_for_co_star && !given.given) {
        frame.wheel = wheel;
        frame.pointer_moves = std::span<const input::PointerMove>(moves.data(), move_count);
    }
    static LiveControlsEngine engine;
    WindowLiveControlsHost host(focused_window, window_focused, given.given ? &given.pointer : nullptr);
    auto result = engine.sample(frame, host);
    play_co_star(co_star, controls.config, mouse_for_co_star ? host.pointer(true, false) : PointerSample{});
    {
        PublishFrame publish{};
        publish.pads = every_pad;
        publish.co_star = &co_star;
        publish.seats = &seat_pads;
        publish.config = &controls.config;
        publish.keys = &keyboard_levels;
        static std::array<input::ControllerInfo, input::kMaxControllers> infos;
        if (galaxy::luma_input::hardware_wanted()) {
            publish.infos = std::span<const input::ControllerInfo>(infos.data(), connected_controllers(infos));
        }
        const std::optional<input::DeviceKey> last = last_input_device();
        if (last && last->scheme != input::ControlScheme::Keyboard) publish.main = last;
        publish.focused = window_focused;
        publish.menu = host_menu;
        publish.motors = !rumble_output_disabled();
        publish.lights = true;
        publish_players(publish, seats);
    }
    g_gestures_by_motion.store(result.gestures_by_motion, std::memory_order_relaxed);
    hold_mouse_for_look(focused_window, result.mouse_look && window_focused);
    g_rumble_host = {};
    g_rumble_host.focused = result.rumble.focused;
    g_rumble_host.strength = result.rumble.strength;
    if (result.rumble.device) {
        const auto [scheme, slot] = *result.rumble.device;
        if (scheme == galaxy::input::ControlScheme::Xbox && slot < XUSER_MAX_COUNT) {
            g_rumble_host.target = {RumbleTarget::Kind::XInput, slot};
        } else if (galaxy::input::scheme_uses_hid(scheme) && slot < kMaxHidPads) {
            g_rumble_host.target = {RumbleTarget::Kind::Hid, slot, scheme};
        }
    }
    return result.input;
}

}  // namespace

galaxy::input::PlayerInput native_game_input(
    std::uint64_t current_frame,
    std::int32_t star_pointer_mode,
    std::uint8_t tilt_section) {
    const galaxy::input::PlayContext context =
        star_pointer_mode >= 0 && static_cast<std::uint32_t>(star_pointer_mode) < galaxy::input::kStarPointerModeCount
        ? galaxy::input::play_context_from_star_pointer_mode(static_cast<std::uint32_t>(star_pointer_mode))
        : galaxy::input::PlayContext::Play;
    galaxy::input::PlayerInput input = build_live_input(current_frame, galaxy::get_runtime_input_mode_state(), context,
                                                        galaxy::input::tilt::section_of(tilt_section));
    // The pads, the mouse and the motion sensors are read: the low latency vendor's input sample (A2.1).
    galaxy::input::note_input_sampled();
    return input;
}

void native_game_rumble(std::uint8_t strength, std::int32_t star_pointer_mode) noexcept {
    publish_rumble_for_mode(
        strength, star_pointer_mode >= 0 ? std::optional<std::uint32_t>(static_cast<std::uint32_t>(star_pointer_mode))
                                         : std::nullopt);
}

namespace {

void publish_rumble_for_mode(std::uint8_t strength, std::optional<std::uint32_t> star_pointer_mode) noexcept {
    RumbleRequest request{};
    request.motor_on = strength != 0u;
    request.level = galaxy::input::rumble::quantize_level(static_cast<float>(strength) / 255.0f);
    request.target = g_rumble_host.target;
    request.strength = g_rumble_host.strength;
    request.focused = g_rumble_host.focused;
    const std::optional<std::uint32_t>& mode = star_pointer_mode;
    const bool menu = mode.has_value() && (*mode == 0u || *mode == 2u || *mode == 7u);
    const NativeSettingsVisibleProvider overlay = g_native_settings_visible.load(std::memory_order_acquire);
    request.paused = menu || (overlay != nullptr && overlay());
    // input.rumble_ex: a mod's two motors, while they are at least as strong as what the game asks.
    const auto apart = [](RumbleRequest& motor, std::uint32_t player, std::uint8_t level) {
        const galaxy::luma_input::SplitRumble split = galaxy::luma_input::split_rumble(player);
        const std::uint8_t strongest = std::max(split.low, split.high);
        if (strongest == 0u || strongest < level) return;
        motor.low = split.low;
        motor.high = split.high;
        motor.low_hz = split.low_hz;
        motor.high_hz = split.high_hz;
    };
    apart(request, 0u, strength);
    publish_rumble_request(request);
    // The motor of a player of their own controller: `level` from the game or a mod at the controller's strength, a mod's
    // two apart over it; held by the same menus and focus.
    const auto on_own = [&](std::uint32_t player, const galaxy::input::DeviceKey& device, std::uint8_t level, std::uint8_t percent) {
        RumbleRequest motor{};
        if (device.scheme == galaxy::input::ControlScheme::Xbox && device.slot < XUSER_MAX_COUNT) {
            motor.target = {RumbleTarget::Kind::XInput, device.slot};
        } else if (galaxy::input::scheme_uses_hid(device.scheme) && device.slot < kMaxHidPads) {
            motor.target = {RumbleTarget::Kind::Hid, device.slot, device.scheme};
        }
        motor.motor_on = level != 0u;
        motor.level = galaxy::input::rumble::quantize_level(static_cast<float>(level) / 255.0f);
        motor.strength = percent;
        apart(motor, player, level);
        return motor;
    };
    // input.seats: players 3 and 4, on their own controllers.
    galaxy::input::DeviceKey device{};
    std::uint8_t percent = 0;
    for (std::uint32_t player = 2u; player < 4u; ++player) {
        RumbleRequest seat{};
        if (seat_motor(player, &device, &percent)) seat = on_own(player, device, galaxy::luma_input::mod_rumble(player), percent);
        seat.focused = request.focused;
        seat.paused = request.paused;
        publish_seat_rumble_request(player, seat);
    }
    // Player 2 at the same moment: the co-star's, or without one the second seat's.
    const CoStarRumble co_star = co_star_rumble();
    RumbleRequest second{};
    if (co_star.on) {
        second = on_own(1u, co_star.device, co_star.level, co_star.strength);
    } else if (seat_motor(1u, &device, &percent)) {
        second = on_own(1u, device, galaxy::luma_input::mod_rumble(1u), percent);
    }
    second.focused = request.focused;
    second.paused = request.paused;
    publish_co_star_rumble_request(second);
}

}  // namespace

// The pointer drawn at the picture's moment (G2.6, host_input.h): the cursor read now, through the same projection the
// controls' sample takes.
bool present_cursor(float& x, float& y) noexcept {
    const std::uint64_t pen = input::g_pen_place.load(std::memory_order_acquire);
    POINT position{};
    HWND window = nullptr;
    if (!current_process_runtime_window(window) || window == nullptr || galaxy::display::cursor_on_display() ||
        !GetCursorPos(&position)) {
        return false;
    }
    RECT client{};
    if (!ScreenToClient(window, &position) || !GetClientRect(window, &client)) {
        return false;
    }
    const int width = client.right - client.left, height = client.bottom - client.top;
    float fraction_x = 0.0f, fraction_y = 0.0f;
    if (pen != input::kNoPen) {  // the pen's own place, with its fraction (input/pen.h)
        const float pen_x = std::bit_cast<float>(static_cast<std::uint32_t>(pen >> 32u));
        const float pen_y = std::bit_cast<float>(static_cast<std::uint32_t>(pen));
        position = {static_cast<LONG>(std::floor(pen_x)), static_cast<LONG>(std::floor(pen_y))};
        fraction_x = pen_x - std::floor(pen_x);
        fraction_y = pen_y - std::floor(pen_y);
    }
    if (width <= 1 || height <= 1 || position.x < 0 || position.y < 0 || position.x >= width || position.y >= height) {
        return false;
    }
    const galaxy::input::NativeMousePointerProjection projected = project_client_mouse_pointer(
        true, true, true, static_cast<int>(position.x), static_cast<int>(position.y), width, height, fraction_x, fraction_y);
    if (!projected.visible) {
        return false;
    }
    x = projected.x;
    y = projected.y;
    return true;
}

// The controllers' gyro turns since the controls last took them, read without taking them.
bool present_gyro(float& x, float& y) noexcept {
    thread_local std::vector<HidPadState> pads = [] {
        std::vector<HidPadState> room;
        room.reserve(8);
        return room;
    }();
    pads.clear();
    (void)read_hid_pads(pads, HidRead::Look);
    bool any = false;
    x = 0.0f;
    y = 0.0f;
    for (const HidPadState& pad : pads) {
        if (pad.imu_live && !pad.gyro_missing) {
            x += pad.gyro_x;
            y += pad.gyro_y;
            any = true;
        }
    }
    return any;
}

}  // namespace galaxy::host
