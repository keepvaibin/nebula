#include "galaxy/controller_hid.h"
#include "galaxy/windows_power.h"
#include "galaxy/windows_later.h"
#include "galaxy/launch_args.h"
#include "galaxy/input/report_burst.h"
#include "galaxy/input/rumble_route.h"
#include "galaxy/input/co_star.h"
#include "galaxy/input/device_presence.h"
#include "galaxy/input/haptics_bus.h"
#include "galaxy/content_viewport.h"
#include "galaxy/generic_hid.h"
#include "galaxy/hid_output_queue.h"
#include "galaxy/playstation_controller.h"
#include "galaxy/simple_pads.h"
#include "galaxy/switch2_ble.h"
#include "galaxy/wiimote_hid.h"
#include "galaxy/rumble.h"
#include "galaxy/steam_controller.h"

#include "galaxy/windows_api.h"
#include <Xinput.h>
#include <cfgmgr32.h>
#include <hidsdi.h>
#include <hidpi.h>
#include <SetupAPI.h>
#include <winusb.h>
#include <objbase.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cwchar>
#include <deque>
#include <iostream>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

#pragma comment(lib, "cfgmgr32.lib")
#pragma comment(lib, "winusb.lib")

namespace galaxy::host {

namespace {

namespace sw = input::switch_hid;
namespace ps = input::playstation;
namespace simple = input::simple_pads;
namespace ble = input::switch2_ble;
namespace wm = input::wiimote;
namespace sv = input::steam;
namespace gh = input::generic_hid;
using input::ControlScheme;
using input::ControllerLink;

std::uint64_t steady_us() noexcept {
    return static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::microseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count());
}

struct HandleCloser {
    void operator()(HANDLE h) const noexcept {
        if (h != nullptr && h != INVALID_HANDLE_VALUE) CloseHandle(h);
    }
};
using UniqueHandle = std::unique_ptr<void, HandleCloser>;

struct PreparsedFree {
    void operator()(_HIDP_PREPARSED_DATA* data) const noexcept {
        if (data != nullptr) HidD_FreePreparsedData(data);
    }
};
using UniquePreparsed = std::unique_ptr<_HIDP_PREPARSED_DATA, PreparsedFree>;

bool contains_ci(const std::wstring& text, const wchar_t* needle) {
    std::wstring a = text;
    std::wstring b = needle;
    std::transform(a.begin(), a.end(), a.begin(), ::towlower);
    std::transform(b.begin(), b.end(), b.begin(), ::towlower);
    return a.find(b) != std::wstring::npos;
}

// Synchronous helpers over an overlapped handle, used only while a device
// is being initialised (on the worker thread, before its read loop starts).
class OverlappedIo {
public:
    explicit OverlappedIo(HANDLE handle) : handle_(handle), event_(CreateEventW(nullptr, TRUE, FALSE, nullptr)) {}
    bool write(const std::uint8_t* data, DWORD size, DWORD timeout_ms) {
        OVERLAPPED ov{};
        ov.hEvent = event_.get();
        ResetEvent(ov.hEvent);
        DWORD done = 0;
        if (!WriteFile(handle_, data, size, nullptr, &ov) && GetLastError() != ERROR_IO_PENDING) {
            return false;
        }
        return finish(ov, timeout_ms, done);
    }
    // Reads one report; false on timeout or error.
    bool read(std::uint8_t* data, DWORD size, DWORD timeout_ms, DWORD& got) {
        OVERLAPPED ov{};
        ov.hEvent = event_.get();
        ResetEvent(ov.hEvent);
        got = 0;
        if (!ReadFile(handle_, data, size, nullptr, &ov) && GetLastError() != ERROR_IO_PENDING) {
            return false;
        }
        return finish(ov, timeout_ms, got);
    }

private:
    bool finish(OVERLAPPED& ov, DWORD timeout_ms, DWORD& done) {
        if (WaitForSingleObject(ov.hEvent, timeout_ms) != WAIT_OBJECT_0) {
            CancelIoEx(handle_, &ov);
            GetOverlappedResult(handle_, &ov, &done, TRUE);
            return false;
        }
        return GetOverlappedResult(handle_, &ov, &done, FALSE) != FALSE;
    }
    HANDLE handle_;
    UniqueHandle event_;
};

struct WinUsbPipes {
    UniqueHandle file;
    WINUSB_INTERFACE_HANDLE usb = nullptr;
    UCHAR out_pipe = 0;
    UCHAR in_pipe = 0;
    ~WinUsbPipes() {
        if (usb != nullptr) WinUsb_Free(usb);
    }
    bool send(const sw::Switch2Command& cmd) {
        ULONG written = 0;
        return WinUsb_WritePipe(usb, out_pipe, const_cast<UCHAR*>(cmd.bytes.data()),
                                static_cast<ULONG>(cmd.size), &written, nullptr) != FALSE;
    }
    // Reads up to `size` bytes in 64-byte packets until a short packet.
    std::size_t receive(std::uint8_t* data, std::size_t size) {
        std::size_t total = 0;
        while (total < size) {
            ULONG got = 0;
            const ULONG chunk = static_cast<ULONG>(std::min<std::size_t>(64u, size - total));
            if (!WinUsb_ReadPipe(usb, in_pipe, data + total, chunk, &got, nullptr)) break;
            total += got;
            if (got < chunk) break;
        }
        return total;
    }
};

// The worker waits on one completion port (P-077): every pad handle is bound to it, so a read or a write that completes
// queues its OVERLAPPED there and the worker takes a batch of completions in one wake (GetQueuedCompletionStatusEx), with
// no wait registered per report. The keys:
constexpr ULONG_PTR kKeyIo = 0;      // a pad's read or write (lpOverlapped: its read_ov or post_ov)
constexpr ULONG_PTR kKeySetup = 1;   // the setup thread has devices or a scan for the worker
constexpr ULONG_PTR kKeyRumble = 2;  // the game's vibration changed

struct Device {
    std::wstring path;
    USHORT vendor = 0;
    USHORT product = 0;
    ControlScheme scheme = ControlScheme::SwitchPro;
    const char* model_name = "";
    std::shared_ptr<ble::Link> ble;  // over Bluetooth LE: no handle
    simple::Layout simple = simple::Layout::None;
    simple::ReportState simple_state{};
    bool simple_started = false;
    bool no_motion = false;
    // The GameCube pad's triggers at rest and its motor's pulse train.
    bool gamecube = false;
    std::array<std::uint8_t, 2> gamecube_zero{};
    std::uint16_t gamecube_error = 0;
    ControllerLink link = ControllerLink::Unknown;
    bool bluetooth = false;
    // Visible to the input consumer. A Steam Controller puck interface stays
    // hidden until a controller connects to it.
    bool published = false;
    bool puck = false;
    bool needs_driver = false;
    UniqueHandle handle;
    UniqueHandle read_event;
    OVERLAPPED read_ov{};
    bool read_ready = false;  // its completion came to the port
    bool read_pending = false;
    bool resume = false;   // read_event set by hand to continue a burst
    bool failed = false;   // read error (or `gone`): the worker drops it; the setup thread opens it again
    bool gone = false;     // no longer listed
    std::vector<std::uint8_t> buffer;
    USHORT output_length = 64;
    sw::StickCal left{};
    sw::StickCal right{};
    sw::ImuCal imu{};
    sw::Switch2ImuState switch2_imu{};
    sw::SwitchMotion motion{};
    sw::ReportModeWatch mode_watch{};
    bool mode_lost_logged = false;
    std::uint8_t mode_commands_left = 0;
    std::uint64_t mode_command_us = 0;
    std::uint64_t last_report_us = 0;
    std::uint64_t imu_reports = 0;
    // Motion since the last [controller-motion] line (log_motion): peak acceleration away from 1 g, peak turn
    // rate, shakes started.
    std::uint64_t motion_logged_us = 0;
    float motion_peak_g = 0.0f;
    float motion_peak_rate = 0.0f;
    std::uint32_t motion_shakes = 0;
    std::uint32_t motion_shakes_logged = 0;
    std::unique_ptr<WinUsbPipes> winusb;
    std::size_t slot = kMaxHidPads;  // given when the worker takes it in
    // Output packet number after initialisation (0x10 rumble reports).
    std::uint8_t packet = 0;
    // PlayStation.
    ps::Model ps_model = ps::Model::DualShock4;
    ps::Transport ps_transport = ps::Transport::Usb;
    ps::ImuCal ps_cal{};
    ps::Capabilities ps_caps{};
    ps::SensorClock ps_clock{};
    bool ps_full_range_rumble = true;
    // Steady-clock microsecond of the light bar write (0: none pending).
    std::uint64_t ps_led_due_us = 0;
    bool ps_led_released = false;
    std::array<std::uint8_t, 3> ps_led_shown = input::haptics::kNeutralLight;  // the light bar's colour as last queued
    std::uint64_t ps_led_retry_us = 0;  // a colour that did not arrive, or was refused, is sent again then (0: none)
    bool ps_refused_logged = false;     // the report that does not fit this connection: said once
    // Bluetooth: the short report is still arriving; the calibration feature
    // report that switches it to full reports is asked for again, a few times.
    unsigned ps_mode_attempts = 0;
    std::uint64_t ps_mode_next_us = 0;
    // DualSense Bluetooth output report sequence.
    std::uint8_t ps_sequence = 0;
    // Steam controllers: which one, the 2026 one's sensor clock, the 2015 one's shared axes, and the settings that
    // turn their keyboard and mouse off (the Deck's watchdog after its first).
    sv::Model steam_model = sv::Model::Controller;
    sv::SensorClock steam_clock{};
    sv::ClassicState steam_classic{};
    std::uint64_t steam_settings_due_us = 0;
    bool steam_configured = false;
    // Joy-Con: its side (a charging grip's by the controller's own report), the half it is paired with (a pair
    // publishes in its right half's slot), its last state and whether its shoulder (L or R) is held.
    sw::JoyConSide joycon = sw::JoyConSide::None;
    bool grip = false;
    Device* partner = nullptr;
    sw::DecodedState joycon_state{};
    bool joycon_shoulder = false;
    std::uint32_t joycon_buttons = 0;  // held at its last report
    std::uint8_t joycon_presses = 0;
    // The touch surface's finger at its last report.
    bool touch_down = false;
    float touch_x = 0.0f;
    float touch_y = 0.0f;
    // Generic HID controller: the parser's description, the layout taken from
    // it and the last values (a device may spread them over several reports).
    UniquePreparsed preparsed;
    gh::Layout generic_layout{};
    gh::Raw generic_raw{.unread = (1u << (gh::kAxisCount + 1u)) - 1u};
    std::array<USAGE, gh::kMaxButtons> generic_usages{};
    // Vibration last sent to this controller.
    bool rumble_on = false;
    bool rumble_waiting = false;  // CT5: a motor change held for the write gap
    std::uint8_t rumble_level = 0;
    std::uint8_t rumble_strength = 0;
    MotorRun split{};       // the run asked for, with rumble_ex's two motors
    MotorRun split_sent{};  // the one the last report carried
    std::uint16_t rumble_value = 0;  // PlayStation and Steam motor speed
    std::uint8_t ps_rumble_left = 0;  // a PlayStation pad's heavy motor (rumble_value: the light one)
    std::uint8_t rumble_sequence = 0;
    std::uint64_t rumble_sent_us = 0;
    UniqueHandle write_event;
    // Output sent without waiting (queue_output): the reports waiting and what was lost of them, and the one in flight. A
    // feature report's reply goes to take_playstation_feature.
    HidOutputQueue outputs;
    std::vector<std::uint8_t> post_buffer;
    OVERLAPPED post_ov{};
    UniqueHandle post_event;
    bool post_pending = false;
    bool post_ready = false;     // its completion came to the port
    std::uint8_t post_get = 0;   // the feature report read in flight (its id), else 0
    HidOutput post_kind = HidOutput::Plain;  // what is in flight
    std::uint64_t post_started_us = 0;
    std::uint64_t post_limit_us = 0;  // past this it is cancelled
    std::uint64_t reading_since_us = 0;

    input::PadBattery battery{};  // as its last report said it
    Device() = default;
    Device(const Device&) = delete;
    Device& operator=(const Device&) = delete;
    // A Bluetooth LE link may outlive its device: its wake (wake_ble_device) no longer points here.
    ~Device() {
        if (ble) ble->set_wake(nullptr, nullptr);
    }
};

struct Published {
    bool connected = false;
    HidPadState state{};
    input::ControllerInfo info{};
};

// What a crashing process sends to stop a controller's motor.
enum class OffKind : std::uint8_t {
    None,
    SwitchPro,
    SwitchPro2,
    JoyCon2,
    GameCube,
    Stadia,
    LunaBluetooth,
    Sixaxis,
    WiiUPro,
    DualShock4Usb,
    DualShock4Bluetooth,
    DualShock4Licensed,  // takes one report for everything
    DualShock4LicensedBluetooth,
    DualSenseUsb,
    DualSenseBluetooth,
    Steam,
    SteamDeck,
};

struct Hub {
    std::mutex lifecycle;
    std::thread worker;
    UniqueHandle stop_event;
    UniqueHandle rescan_event;
    HCMNOTIFICATION notification = nullptr;
    SRWLOCK lock = SRWLOCK_INIT;
    std::array<Published, kMaxHidPads> pads{};
    std::atomic<bool> started{false};
    // Vibration: the game's state from the game thread, and the motors running
    // on the devices (read without locks by stop_all_rumble).
    SRWLOCK rumble_lock = SRWLOCK_INIT;
    RumbleRequest rumble_request{};
    std::uint64_t rumble_published_us = 0;
    RumbleRequest co_star_rumble_request{};  // player 2 (co-star), the same way
    std::uint64_t co_star_rumble_published_us = 0;
    RumbleRequest seat_rumble_request[2]{};  // players 3 and 4 (input.seats)
    std::uint64_t seat_rumble_published_us[2] = {};
    // The worker's completion port: created once and never replaced. publish_rumble_request posts a change to it from
    // the game thread, once until the worker has taken it (rumble_posted).
    UniqueHandle port;
    std::atomic<bool> rumble_posted{false};
    // Set by stop_all_rumble (exit, crash): no motor starts again.
    std::atomic<bool> rumble_shutdown{false};
    std::atomic<std::uint8_t> xinput_rumbling{0};  // bit per XInput user index
    // A HID controller's handle while its motor may run; cleared under
    // rumble_device_lock (exclusive) before the handle closes.
    SRWLOCK rumble_device_lock = SRWLOCK_INIT;
    std::array<std::atomic<HANDLE>, kMaxHidPads> hid_rumble_handles{};
    std::array<std::atomic<std::uint16_t>, kMaxHidPads> hid_rumble_lengths{};
    std::array<std::atomic<std::uint8_t>, kMaxHidPads> hid_rumble_off{};
    // CT4: a Switch 2 controller over Bluetooth LE while its motor may run (its link, owned by the device; cleared under
    // rumble_device_lock, exclusive, before the device lets it go), and the motor packet's sequence it last sent.
    std::array<std::atomic<ble::Link*>, kMaxHidPads> ble_rumble_links{};
    std::array<std::atomic<std::uint8_t>, kMaxHidPads> ble_rumble_sequence{};
    // Joy-Con halves and pairs (under `lock`) and the Pair Joy-Con screen.
    JoyConStatus joycon{};
    std::atomic<bool> joycon_pairing{false};
    // A test's one controller (detail::set_only_hid_pad_for_tests), null in the game: the setup thread takes it in place of a scan.
    std::atomic<HANDLE> only_pad{nullptr};
};

// Never destroyed: the worker may still be blocked when the process exits.
Hub& hub() {
    static Hub* instance = new Hub;
    return *instance;
}

// A Bluetooth LE controller's report or loss (ble::Link's wake): its read completes at the worker's port.
void wake_ble_device(void* device) noexcept {
    PostQueuedCompletionStatus(hub().port.get(), 0, kKeyIo, &static_cast<Device*>(device)->read_ov);
}

// Every controller attached or let go (galaxy/input/device_presence.h): the presence thread's lists and the worker's
// pads, counted once their change is readable.
std::atomic<std::uint32_t> g_controllers_generation{0u};
void controllers_changed() noexcept {
    g_controllers_generation.fetch_add(1u, std::memory_order_release);
}

DWORD CALLBACK on_device_change(HCMNOTIFICATION, PVOID context, CM_NOTIFY_ACTION action,
                                PCM_NOTIFY_EVENT_DATA, DWORD) {
    if (action == CM_NOTIFY_ACTION_DEVICEINTERFACEARRIVAL ||
        action == CM_NOTIFY_ACTION_DEVICEINTERFACEREMOVAL) {
        SetEvent(static_cast<HANDLE>(context));
    }
    return ERROR_SUCCESS;
}

// A controller's product name for ControllerInfo::model: each distinct name is kept for the process (a deque's
// elements stay where they are), so the pointer outlives the device.
const char* intern_model_name(const char* name) noexcept {
    static std::mutex mutex;
    static std::deque<std::string> names;
    const std::lock_guard<std::mutex> lock(mutex);
    for (const std::string& known : names) {
        if (known == name) return known.c_str();
    }
    names.emplace_back(name);
    return names.back().c_str();
}

// The HID product string in printable ASCII (the overlay's character set),
// spaces collapsed; "Game controller" when the device has none.
const char* generic_model_name(HANDLE handle) noexcept {
    std::array<wchar_t, 127> wide{};
    char name[40]{};
    std::size_t used = 0;
    if (HidD_GetProductString(handle, wide.data(), static_cast<ULONG>((wide.size() - 1u) * sizeof(wchar_t)))) {
        for (const wchar_t c : wide) {
            if (c == L'\0' || used + 1u >= sizeof(name)) break;
            const bool space = c == L' ' || c == L'\t';
            if (space && (used == 0u || name[used - 1u] == ' ')) continue;
            if (space || (c > 0x20 && c < 0x7f)) name[used++] = space ? ' ' : static_cast<char>(c);
        }
        while (used != 0u && name[used - 1u] == ' ') --used;
        name[used] = '\0';
    }
    return intern_model_name(used != 0u ? name : "Game controller");
}

// A supported HID controller by vendor and product id.
struct ProductInfo {
    ControlScheme scheme = ControlScheme::SwitchPro;
    const char* name = "";
    ps::Model ps_model = ps::Model::DualShock4;
    simple::Layout simple = simple::Layout::None;
    bool bluetooth_only = false;  // over USB it charges and says nothing
    bool no_motion = false;
};

// Pads speaking the Pro Controller's protocol.
struct SwitchProtocolPad {
    USHORT vendor;
    USHORT product;
    const char* name;
    bool bluetooth_only;
    bool no_motion;
};
constexpr SwitchProtocolPad kSwitchProtocolPads[] = {
    {sw::kNintendoVendorId, 0x2017, "SNES Controller", false, true},
    {sw::kNintendoVendorId, sw::kN64ProductId, "N64 Controller", false, true},
    {sw::kNintendoVendorId, 0x201e, "Genesis Controller", false, true},
    {0x0f0d, 0x00f6, "HORI Wireless Switch Pad", true, false},
    {0x0e6f, 0x0186, "PDP Afterglow Wireless", true, false},
    {0x0e6f, 0x018b, "PDP Afterglow Wave Wireless", true, false},
    {0x0e6f, 0x018c, "PDP REALMz Wireless", true, true},
};

std::optional<ProductInfo> find_product(USHORT vendor, USHORT product) noexcept {
    for (const SwitchProtocolPad& pad : kSwitchProtocolPads) {
        if (pad.vendor == vendor && pad.product == product) {
            ProductInfo info{ControlScheme::SwitchPro, pad.name, {}};
            info.bluetooth_only = pad.bluetooth_only;
            info.no_motion = pad.no_motion;
            return info;
        }
    }
    if (const auto pad = simple::find_product(vendor, product)) {
        ProductInfo info{pad->scheme, pad->name, {}};
        info.simple = pad->layout;
        return info;
    }
    if (vendor == sw::kNintendoVendorId) {
        if (product == sw::kProControllerProductId) return ProductInfo{ControlScheme::SwitchPro, "Switch Pro Controller", {}};
        // Joy-Con: one controller per pair, read as a Pro Controller's halves.
        if (product == sw::kJoyConLeftProductId) return ProductInfo{ControlScheme::SwitchPro, "Joy-Con (L)", {}};
        if (product == sw::kJoyConRightProductId) return ProductInfo{ControlScheme::SwitchPro, "Joy-Con (R)", {}};
        if (product == sw::kChargingGripProductId) return ProductInfo{ControlScheme::SwitchPro, "Joy-Con", {}};
        if (product == sw::kPro2ControllerProductId) {
            return ProductInfo{ControlScheme::SwitchPro2, "Switch 2 Pro Controller", {}};
        }
        if (product == sw::kJoyCon2LeftProductId) return ProductInfo{ControlScheme::SwitchPro2, "Joy-Con 2 (L)", {}};
        if (product == sw::kJoyCon2RightProductId) return ProductInfo{ControlScheme::SwitchPro2, "Joy-Con 2 (R)", {}};
        if (product == sw::kJoyCon2GripProductId) return ProductInfo{ControlScheme::SwitchPro2, "Joy-Con 2", {}};
        if (product == sw::kGameCubeProductId) {
            ProductInfo info{ControlScheme::SwitchPro2, "GameCube Controller", {}};
            info.no_motion = true;
            return info;
        }
        return std::nullopt;
    }
    if (const auto model = ps::model_for_product(vendor, product)) {
        return ProductInfo{ControlScheme::PlayStation, ps::model_name(*model), *model};
    }
    if (vendor == sv::kValveVendorId) {
        if (const auto model = sv::model_of_product(product)) {
            return ProductInfo{ControlScheme::Steam,
                               *model == sv::Model::Deck      ? "Steam Deck"
                               : *model == sv::Model::Classic ? "Steam Controller (2015)"
                                                              : "Steam Controller",
                               {}};
        }
    }
    return std::nullopt;
}

// A Joystick or Game Pad collection no other path reads (generic_hid.h).
std::optional<ProductInfo> find_generic(HANDLE probe, USHORT vendor, const std::wstring& path) noexcept {
    if (gh::claimed_elsewhere(vendor, path.c_str())) return std::nullopt;
    PHIDP_PREPARSED_DATA preparsed = nullptr;
    if (!HidD_GetPreparsedData(probe, &preparsed)) return std::nullopt;
    HIDP_CAPS caps{};
    const bool read = HidP_GetCaps(preparsed, &caps) == HIDP_STATUS_SUCCESS;
    HidD_FreePreparsedData(preparsed);
    if (!read || !gh::is_game_controller(caps.UsagePage, caps.Usage)) return std::nullopt;
    return ProductInfo{ControlScheme::Generic, generic_model_name(probe), {}};
}

// The axes, hat and buttons a generic controller's input reports carry.
gh::Layout generic_layout(PHIDP_PREPARSED_DATA preparsed) {
    gh::Layout layout{};
    HIDP_CAPS caps{};
    if (HidP_GetCaps(preparsed, &caps) != HIDP_STATUS_SUCCESS) return layout;
    std::vector<HIDP_VALUE_CAPS> values(caps.NumberInputValueCaps);
    USHORT value_count = caps.NumberInputValueCaps;
    if (value_count != 0u && HidP_GetValueCaps(HidP_Input, values.data(), &value_count, preparsed) == HIDP_STATUS_SUCCESS) {
        for (USHORT i = 0; i < value_count; ++i) {
            const HIDP_VALUE_CAPS& value = values[i];
            if (value.IsRange || value.ReportCount > 1u) continue;
            const USAGE usage = value.NotRange.Usage;
            gh::ValueRange range{true, value.LogicalMin, value.LogicalMax, value.BitSize};
            // A field whose logical maximum overflows LONG reads as negative: take its bit range.
            if (range.max < range.min && value.BitSize > 0u && value.BitSize < 32u) {
                range.min = 0;
                range.max = static_cast<std::int32_t>((1u << value.BitSize) - 1u);
            }
            if (value.UsagePage == gh::kUsagePageGenericDesktop) {
                switch (usage) {
                case gh::kUsageX: layout.axes[static_cast<std::size_t>(gh::Axis::X)] = range; break;
                case gh::kUsageY: layout.axes[static_cast<std::size_t>(gh::Axis::Y)] = range; break;
                case gh::kUsageZ: layout.axes[static_cast<std::size_t>(gh::Axis::Z)] = range; break;
                case gh::kUsageRx: layout.axes[static_cast<std::size_t>(gh::Axis::Rx)] = range; break;
                case gh::kUsageRy: layout.axes[static_cast<std::size_t>(gh::Axis::Ry)] = range; break;
                case gh::kUsageRz: layout.axes[static_cast<std::size_t>(gh::Axis::Rz)] = range; break;
                case gh::kUsageHatSwitch: layout.hat = range; break;
                default: break;
                }
            } else if (value.UsagePage == gh::kUsagePageSimulation) {
                if (usage == gh::kUsageAccelerator) layout.axes[static_cast<std::size_t>(gh::Axis::Accelerator)] = range;
                if (usage == gh::kUsageBrake) layout.axes[static_cast<std::size_t>(gh::Axis::Brake)] = range;
            }
        }
    }
    std::vector<HIDP_BUTTON_CAPS> buttons(caps.NumberInputButtonCaps);
    USHORT button_count = caps.NumberInputButtonCaps;
    if (button_count != 0u &&
        HidP_GetButtonCaps(HidP_Input, buttons.data(), &button_count, preparsed) == HIDP_STATUS_SUCCESS) {
        for (USHORT i = 0; i < button_count; ++i) {
            if (buttons[i].UsagePage != gh::kUsagePageButton) continue;
            const USAGE last = buttons[i].IsRange ? buttons[i].Range.UsageMax : buttons[i].NotRange.Usage;
            layout.buttons = std::max<std::uint16_t>(layout.buttons, static_cast<std::uint16_t>(last));
        }
    }
    return layout;
}

// One report through the HID parser: values it carries replace the held ones.
bool decode_generic(Device& device, std::span<const std::uint8_t> report, sw::DecodedState& decoded) noexcept {
    _HIDP_PREPARSED_DATA* const preparsed = device.preparsed.get();
    if (preparsed == nullptr || report.empty()) return false;
    auto* const bytes = reinterpret_cast<PCHAR>(const_cast<std::uint8_t*>(report.data()));
    const auto size = static_cast<ULONG>(report.size());
    bool any = false;
    ULONG held = static_cast<ULONG>(device.generic_usages.size());
    const NTSTATUS buttons = HidP_GetUsages(HidP_Input, gh::kUsagePageButton, 0, device.generic_usages.data(), &held,
                                            preparsed, bytes, size);
    if (buttons == HIDP_STATUS_SUCCESS || buttons == HIDP_STATUS_BUFFER_TOO_SMALL) {
        std::uint32_t mask = 0;
        for (ULONG i = 0; i < std::min<ULONG>(held, static_cast<ULONG>(device.generic_usages.size())); ++i) {
            const USAGE number = device.generic_usages[i];
            if (number >= 1u && number <= gh::kMaxButtons) mask |= 1u << (number - 1u);
        }
        device.generic_raw.buttons = mask;
        any = true;
    }
    const auto read = [&](USAGE page, USAGE usage, std::uint32_t& out, std::size_t at) {
        ULONG value = 0;
        if (HidP_GetUsageValue(HidP_Input, page, 0, usage, &value, preparsed, bytes, size) == HIDP_STATUS_SUCCESS) {
            out = value;
            device.generic_raw.unread &= ~(1u << at);
            any = true;
        }
    };
    constexpr std::array<std::pair<USAGE, USAGE>, gh::kAxisCount> kAxisUsages{{
        {gh::kUsagePageGenericDesktop, gh::kUsageX},
        {gh::kUsagePageGenericDesktop, gh::kUsageY},
        {gh::kUsagePageGenericDesktop, gh::kUsageZ},
        {gh::kUsagePageGenericDesktop, gh::kUsageRx},
        {gh::kUsagePageGenericDesktop, gh::kUsageRy},
        {gh::kUsagePageGenericDesktop, gh::kUsageRz},
        {gh::kUsagePageSimulation, gh::kUsageAccelerator},
        {gh::kUsagePageSimulation, gh::kUsageBrake},
    }};
    for (std::size_t i = 0; i < gh::kAxisCount; ++i) {
        if (device.generic_layout.axes[i].present) read(kAxisUsages[i].first, kAxisUsages[i].second, device.generic_raw.axes[i], i);
    }
    if (device.generic_layout.hat.present) {
        read(gh::kUsagePageGenericDesktop, gh::kUsageHatSwitch, device.generic_raw.hat, gh::kAxisCount);
    }
    if (!any) return false;
    gh::map_report(device.generic_layout, device.generic_raw, decoded);
    return true;
}

struct HidCandidate {
    std::wstring path;
    USHORT vendor = 0;
    USHORT product = 0;
    ProductInfo info{};
};

// The icons a pad has of its own: the Sixaxis's, the GameCube pad's, every Steam controller's and the DualSense Edge's.
input::ButtonIconModel icon_model(ControlScheme scheme, simple::Layout layout, bool gamecube,
                                  ps::Model ps_model) noexcept {
    if (layout == simple::Layout::Sixaxis) return input::ButtonIconModel::Sixaxis;
    if (gamecube) return input::ButtonIconModel::GameCube;
    if (scheme == ControlScheme::Steam) return input::ButtonIconModel::Steam;
    if (scheme == ControlScheme::PlayStation && ps_model == ps::Model::DualSenseEdge) {
        return input::ButtonIconModel::DualSenseEdge;
    }
    return input::ButtonIconModel::Standard;
}

// USB interface number from "&mi_NN" in a device path (-1: not a composite device).
int interface_number(const std::wstring& path) {
    std::wstring lower = path;
    std::transform(lower.begin(), lower.end(), lower.begin(), ::towlower);
    const std::size_t at = lower.find(L"&mi_");
    if (at == std::wstring::npos || at + 6u > lower.size()) return -1;
    return static_cast<int>(std::wcstol(lower.substr(at + 4u, 2u).c_str(), nullptr, 16));
}

bool bluetooth_path(const std::wstring& path) {
    // HID over classic Bluetooth, and HID over GATT.
    return contains_ci(path, L"{00001124-0000-1000-8000-00805f9b34fb}") ||
           contains_ci(path, L"{00001812-0000-1000-8000-00805f9b34fb}");
}

ControllerLink link_of(const HidCandidate& candidate) {
    if (ble::is_path(candidate.path)) return ControllerLink::Bluetooth;
    if (candidate.info.scheme == ControlScheme::Steam) {
        if (sv::is_receiver_product(candidate.product)) return ControllerLink::Wireless;
        return candidate.product == sv::kControllerBleProductId || candidate.product == sv::kClassicBleProductId ||
                       candidate.product == sv::kClassicBleBootloaderlessProductId
                   ? ControllerLink::Bluetooth
                   : ControllerLink::Usb;
    }
    return bluetooth_path(candidate.path) ? ControllerLink::Bluetooth : ControllerLink::Usb;
}

// A HID collection's compatible ids name its top-level usage
// ("HID_DEVICE_SYSTEM_GAME", "HID_DEVICE_UP:0001_U:0005"): a joystick or game
// pad is found without opening the device.
bool game_collection(HDEVINFO set, SP_DEVINFO_DATA& info) {
    std::array<wchar_t, 1024> ids{};
    if (!SetupDiGetDeviceRegistryPropertyW(set, &info, SPDRP_COMPATIBLEIDS, nullptr,
                                           reinterpret_cast<PBYTE>(ids.data()),
                                           static_cast<DWORD>((ids.size() - 2u) * sizeof(wchar_t)), nullptr)) {
        return false;
    }
    for (const wchar_t* id = ids.data(); *id != L'\0'; id += std::wcslen(id) + 1u) {
        const std::wstring text = id;
        if (contains_ci(text, L"HID_DEVICE_SYSTEM_GAME") || contains_ci(text, L"HID_DEVICE_UP:0001_U:0004") ||
            contains_ci(text, L"HID_DEVICE_UP:0001_U:0005")) {
            return true;
        }
    }
    return false;
}

// Every HID interface present: `visit(path, set, info)` for each (the set's device info gives its compatible ids).
template <class Visit>
void for_each_hid_interface(Visit visit) {
    GUID hid_guid{};
    HidD_GetHidGuid(&hid_guid);
    const HDEVINFO set = SetupDiGetClassDevsW(&hid_guid, nullptr, nullptr, DIGCF_PRESENT | DIGCF_DEVICEINTERFACE);
    if (set == INVALID_HANDLE_VALUE) return;
    SP_DEVICE_INTERFACE_DATA iface{};
    iface.cbSize = sizeof(iface);
    for (DWORD index = 0; SetupDiEnumDeviceInterfaces(set, nullptr, &hid_guid, index, &iface); ++index) {
        DWORD needed = 0;
        SetupDiGetDeviceInterfaceDetailW(set, &iface, nullptr, 0, &needed, nullptr);
        if (needed == 0) continue;
        std::vector<std::uint8_t> storage(needed);
        auto* detail = reinterpret_cast<SP_DEVICE_INTERFACE_DETAIL_DATA_W*>(storage.data());
        detail->cbSize = sizeof(SP_DEVICE_INTERFACE_DETAIL_DATA_W);
        SP_DEVINFO_DATA info{};
        info.cbSize = sizeof(info);
        if (!SetupDiGetDeviceInterfaceDetailW(set, &iface, detail, needed, nullptr, &info)) continue;
        visit(std::wstring(detail->DevicePath), set, info);
    }
    SetupDiDestroyDeviceInfoList(set);
}

// A HID interface's attributes, opened without access (attributes and the top-level collection only); the probe
// handle in `probe` when asked for.
std::optional<HIDD_ATTRIBUTES> hid_attributes(const std::wstring& path, UniqueHandle* probe = nullptr) {
    UniqueHandle handle(CreateFileW(path.c_str(), 0, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0,
                                    nullptr));
    if (handle.get() == INVALID_HANDLE_VALUE) return std::nullopt;
    HIDD_ATTRIBUTES attributes{};
    attributes.Size = sizeof(attributes);
    if (!HidD_GetAttributes(handle.get(), &attributes)) return std::nullopt;
    if (probe != nullptr) *probe = std::move(handle);
    return attributes;
}

// The controllers Steam Input reads for this game (SDL_GAMECONTROLLER_IGNORE_DEVICES, set when Steam starts it):
// read here too, each press would come twice.
const std::string& steam_input_devices() {
    static const std::string list = [] {
        std::array<char, 1024> value{};
        const DWORD length = GetEnvironmentVariableA("SDL_GAMECONTROLLER_IGNORE_DEVICES", value.data(),
                                                     static_cast<DWORD>(value.size()));
        std::string text = length != 0u && length < value.size() ? std::string(value.data(), length) : std::string{};
        if (!text.empty()) std::cerr << "[controller] left to Steam Input: " << text << '\n';
        return text;
    }();
    return list;
}

bool is_wii_u_pro(HANDLE handle) noexcept {
    std::array<wchar_t, 64> name{};
    return HidD_GetProductString(handle, name.data(), static_cast<ULONG>((name.size() - 1u) * sizeof(wchar_t))) &&
           wm::is_wii_u_pro_name(name.data());
}

std::vector<HidCandidate> enumerate_hid_pads() {
    std::vector<HidCandidate> found;
    for_each_hid_interface([&](const std::wstring& path, HDEVINFO set, SP_DEVINFO_DATA& info) {
        // Only the vendors with their own drivers and game collections are opened.
        const bool known_vendor = contains_ci(path, L"057e") || contains_ci(path, L"054c") ||
                                  contains_ci(path, L"28de");
        if (!known_vendor && !game_collection(set, info)) return;
        UniqueHandle probe;
        const std::optional<HIDD_ATTRIBUTES> attributes = hid_attributes(path, &probe);
        if (!attributes) return;
        if (sv::listed_device(steam_input_devices(), attributes->VendorID, attributes->ProductID)) return;
        // A Wii U Pro Controller shares a Wii Remote's product id; its name differs.
        const bool wii_u_pro = attributes->VendorID == wm::kVendorId && attributes->ProductID == wm::kProductIdTr &&
                               is_wii_u_pro(probe.get());
        // PDP's id for a wireless pad on its charging cable.
        if (attributes->VendorID == 0x0e6f && attributes->ProductID == 0x018a) return;
        auto product = find_product(attributes->VendorID, attributes->ProductID);
        if (wii_u_pro) {
            product = ProductInfo{ControlScheme::SwitchPro, "Wii U Pro Controller", {}};
            product->simple = simple::Layout::WiiUPro;
        }
        if (!product) product = find_generic(probe.get(), attributes->VendorID, path);
        if (!product) return;
        // A Steam controller's other interfaces are its keyboard and mouse (a receiver's, its unused ones).
        if (attributes->VendorID == sv::kValveVendorId &&
            !sv::is_controller_interface(attributes->ProductID, interface_number(path))) {
            return;
        }
        const HidCandidate candidate{path, attributes->VendorID, attributes->ProductID, *product};
        if (product->bluetooth_only && link_of(candidate) != ControllerLink::Bluetooth) return;
        found.push_back(candidate);
    });
    return found;
}

// The Pro Controller 2's vendor interface (USB interface 1) bound to WinUSB:
// read the interface GUID WinUSB registered for that device instance.
std::unique_ptr<WinUsbPipes> open_switch2_vendor_interface(USHORT product) {
    wchar_t wanted[32]{};
    swprintf(wanted, 32, L"VID_057E&PID_%04X&MI_01", static_cast<unsigned>(product));
    const HDEVINFO set = SetupDiGetClassDevsW(nullptr, L"USB", nullptr, DIGCF_ALLCLASSES | DIGCF_PRESENT);
    if (set == INVALID_HANDLE_VALUE) return nullptr;
    std::unique_ptr<WinUsbPipes> result;
    SP_DEVINFO_DATA info{};
    info.cbSize = sizeof(info);
    for (DWORD index = 0; !result && SetupDiEnumDeviceInfo(set, index, &info); ++index) {
        wchar_t instance[MAX_DEVICE_ID_LEN]{};
        if (CM_Get_Device_IDW(info.DevInst, instance, MAX_DEVICE_ID_LEN, 0) != CR_SUCCESS) continue;
        const std::wstring id = instance;
        if (!contains_ci(id, wanted)) continue;
        HKEY key = SetupDiOpenDevRegKey(set, &info, DICS_FLAG_GLOBAL, 0, DIREG_DEV, KEY_READ);
        if (key == INVALID_HANDLE_VALUE) continue;
        wchar_t guids[512]{};
        DWORD bytes = sizeof(guids) - sizeof(wchar_t);
        DWORD type = 0;
        LSTATUS status = RegQueryValueExW(key, L"DeviceInterfaceGUIDs", nullptr, &type,
                                          reinterpret_cast<LPBYTE>(guids), &bytes);
        if (status != ERROR_SUCCESS) {
            bytes = sizeof(guids) - sizeof(wchar_t);
            status = RegQueryValueExW(key, L"DeviceInterfaceGUID", nullptr, &type,
                                      reinterpret_cast<LPBYTE>(guids), &bytes);
        }
        RegCloseKey(key);
        if (status != ERROR_SUCCESS) continue;
        GUID guid{};
        if (CLSIDFromString(guids, &guid) != NOERROR) continue;
        ULONG length = 0;
        if (CM_Get_Device_Interface_List_SizeW(&length, &guid, instance, CM_GET_DEVICE_INTERFACE_LIST_PRESENT) !=
                CR_SUCCESS ||
            length <= 1) {
            continue;
        }
        std::vector<wchar_t> list(length);
        if (CM_Get_Device_Interface_ListW(&guid, instance, list.data(), length,
                                          CM_GET_DEVICE_INTERFACE_LIST_PRESENT) != CR_SUCCESS) {
            continue;
        }
        auto pipes = std::make_unique<WinUsbPipes>();
        pipes->file.reset(CreateFileW(list.data(), GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE,
                                      nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OVERLAPPED, nullptr));
        if (pipes->file.get() == INVALID_HANDLE_VALUE) continue;
        if (!WinUsb_Initialize(pipes->file.get(), &pipes->usb)) {
            pipes->usb = nullptr;
            continue;
        }
        USB_INTERFACE_DESCRIPTOR descriptor{};
        if (WinUsb_QueryInterfaceSettings(pipes->usb, 0, &descriptor)) {
            for (UCHAR p = 0; p < descriptor.bNumEndpoints; ++p) {
                WINUSB_PIPE_INFORMATION pipe{};
                if (!WinUsb_QueryPipe(pipes->usb, 0, p, &pipe) || pipe.PipeType != UsbdPipeTypeBulk) continue;
                if (USB_ENDPOINT_DIRECTION_IN(pipe.PipeId)) pipes->in_pipe = pipe.PipeId;
                else pipes->out_pipe = pipe.PipeId;
            }
        }
        if (pipes->in_pipe == 0 || pipes->out_pipe == 0) continue;
        ULONG timeout = 500;
        WinUsb_SetPipePolicy(pipes->usb, pipes->in_pipe, PIPE_TRANSFER_TIMEOUT, sizeof(timeout), &timeout);
        WinUsb_SetPipePolicy(pipes->usb, pipes->out_pipe, PIPE_TRANSFER_TIMEOUT, sizeof(timeout), &timeout);
        result = std::move(pipes);
    }
    SetupDiDestroyDeviceInfoList(set);
    return result;
}

bool flash_read_switch2(WinUsbPipes& pipes, std::uint32_t address, std::array<std::uint8_t, 0x40>& out) {
    if (!pipes.send(sw::switch2_flash_read(address))) return false;
    std::array<std::uint8_t, 0x50> reply{};
    if (pipes.receive(reply.data(), reply.size()) < 0x50) return false;
    std::memcpy(out.data(), reply.data() + 0x10, out.size());
    return true;
}

void init_switch2(Device& device) {
    device.winusb = open_switch2_vendor_interface(device.product);
    if (!device.winusb) {
        device.needs_driver = true;
        std::cerr << "[controller] " << device.model_name << " (usb): interface 1 has no WinUSB driver; "
                     "input needs the vendor init command (docs/using-nebula/keyboard-and-controller-controls.md)\n";
        return;
    }
    WinUsbPipes& pipes = *device.winusb;
    std::array<std::uint8_t, 0x40> block{};
    if (flash_read_switch2(pipes, 0x13040, block)) {
        float bias[3]{};
        std::memcpy(bias, block.data() + 4, sizeof(bias));
        for (int i = 0; i < 3; ++i) {
            device.switch2_imu.gyro_bias[static_cast<std::size_t>(i)] = std::isfinite(bias[i]) ? bias[i] : 0.0f;
        }
    }
    if (flash_read_switch2(pipes, 0x13080, block)) {
        device.left = sw::parse_switch2_stick_cal(std::span<const std::uint8_t, 9>(block.data() + 0x28, 9));
    }
    if (flash_read_switch2(pipes, 0x130c0, block)) {
        device.right = sw::parse_switch2_stick_cal(std::span<const std::uint8_t, 9>(block.data() + 0x28, 9));
    }
    if (flash_read_switch2(pipes, 0x1fc040, block) && block[0] == 0xb2 && block[1] == 0xa1) {
        device.left = sw::parse_switch2_stick_cal(std::span<const std::uint8_t, 9>(block.data() + 2, 9));
    }
    if (flash_read_switch2(pipes, 0x1fc080, block) && block[0] == 0xb2 && block[1] == 0xa1) {
        device.right = sw::parse_switch2_stick_cal(std::span<const std::uint8_t, 9>(block.data() + 2, 9));
    }
    if (device.gamecube && flash_read_switch2(pipes, 0x13140, block)) {
        device.gamecube_zero = {block[0], block[1]};
    }
    std::array<std::uint8_t, 64> reply{};
    for (const sw::Switch2Command& cmd : sw::switch2_init_sequence()) {
        if (!pipes.send(cmd)) {
            std::cerr << "[controller] " << device.model_name << ": init command failed\n";
            return;
        }
        (void)pipes.receive(reply.data(), reply.size());
    }
    if (pipes.send(sw::switch2_player_led(0x01))) (void)pipes.receive(reply.data(), 8);
}

// Sends one subcommand and waits for its acknowledged 0x21 reply.
bool subcommand(Device& device, OverlappedIo& io, std::uint8_t& packet, std::uint8_t id,
                std::span<const std::uint8_t> data, std::uint32_t spi_address,
                std::vector<std::uint8_t>* reply_data) {
    std::vector<std::uint8_t> out(std::max<std::size_t>(device.output_length, 64u));
    std::vector<std::uint8_t> in(std::max<std::size_t>(device.buffer.size(), 64u));
    for (int attempt = 0; attempt < 3; ++attempt) {
        std::size_t size = 0;
        if (id == sw::kSubcommandSpiRead) {
            size = sw::build_spi_read(packet++, spi_address, data.empty() ? 0 : data[0], out);
        } else {
            size = sw::build_subcommand(packet++, id, data, out);
        }
        if (device.vendor == sw::kNintendoVendorId && device.product == sw::kN64ProductId) {
            sw::silence_neutral_rumble(out);
        }
        if (size == 0 || !io.write(out.data(), device.output_length, 200)) continue;
        const std::uint64_t deadline = GetTickCount64() + 150u;
        while (GetTickCount64() < deadline) {
            DWORD got = 0;
            if (!io.read(in.data(), static_cast<DWORD>(in.size()), 60, got)) continue;
            const auto reply = sw::match_subcommand_reply(std::span<const std::uint8_t>(in.data(), got), id, spi_address);
            if (reply.matched) {
                if (reply_data != nullptr) reply_data->assign(reply.data.begin(), reply.data.end());
                return true;
            }
        }
    }
    return false;
}

bool usb_command(Device& device, OverlappedIo& io, std::uint8_t command, bool wait,
                 std::vector<std::uint8_t>* reply = nullptr) {
    std::vector<std::uint8_t> out(std::max<std::size_t>(device.output_length, 64u));
    std::vector<std::uint8_t> in(std::max<std::size_t>(device.buffer.size(), 64u));
    (void)sw::build_usb_command(command, out);
    if (!io.write(out.data(), device.output_length, 200)) return false;
    if (!wait) return true;
    const std::uint64_t deadline = GetTickCount64() + 150u;
    while (GetTickCount64() < deadline) {
        DWORD got = 0;
        if (io.read(in.data(), static_cast<DWORD>(in.size()), 60, got) && got >= 2u &&
            in[0] == sw::kReportUsbAck && in[1] == command) {
            if (reply != nullptr) reply->assign(in.begin(), in.begin() + got);
            return true;
        }
    }
    return false;
}

void init_switch_pro(Device& device) {
    OverlappedIo io(device.handle.get());
    std::uint8_t packet = 0;
    std::vector<std::uint8_t> data;
    // A Joy-Con names its side (a charging grip's interface holds whichever is in it): by USB status before the
    // handshake, else by the device info subcommand after it. An interface that names none (an empty grip slot) stays
    // no controller.
    bool joycon = device.grip || device.joycon != sw::JoyConSide::None;
    sw::JoyConSide side = sw::JoyConSide::None;
    if (joycon && !device.bluetooth && usb_command(device, io, sw::kUsbStatus, true, &data) && data.size() >= 4u) {
        side = sw::joycon_side_of_type(data[3]);
    }
    if (device.grip && side == sw::JoyConSide::None) {
        return;  // an empty rail (the setup thread asks again)
    }
    if (!device.bluetooth) {
        if (usb_command(device, io, sw::kUsbHandshake, true)) {
            (void)usb_command(device, io, sw::kUsbHighSpeed, true);
            (void)usb_command(device, io, sw::kUsbHandshake, true);
            (void)usb_command(device, io, sw::kUsbForceHid, false);
        } else {
            device.bluetooth = true;  // no USB acknowledgement
        }
    }
    if (joycon && side == sw::JoyConSide::None &&
        subcommand(device, io, packet, sw::kSubcommandDeviceInfo, {}, 0, &data) && data.size() >= 3u) {
        side = sw::joycon_side_of_type(data[2]);
        if (sw::is_famicom_type(data[2]) || sw::is_nes_type(data[2])) {
            joycon = false;
            device.joycon = sw::JoyConSide::None;
            device.no_motion = true;
            device.model_name = sw::is_nes_type(data[2]) ? "NES Controller" : "Famicom Controller";
        }
    }
    if (joycon) {
        device.joycon = side != sw::JoyConSide::None ? side : device.joycon;
        device.model_name = device.joycon == sw::JoyConSide::Left ? "Joy-Con (L)" : "Joy-Con (R)";
    }
    bool user_left = false;
    bool user_right = false;
    const std::uint8_t user_length = 22;
    if (subcommand(device, io, packet, sw::kSubcommandSpiRead, std::span(&user_length, 1), sw::kSpiUserStickCal, &data) &&
        data.size() >= 22u) {
        if (data[0] == 0xb2 && data[1] == 0xa1) {
            device.left = sw::parse_left_stick_cal(std::span<const std::uint8_t, 9>(data.data() + 2, 9));
            user_left = true;
        }
        if (data[11] == 0xb2 && data[12] == 0xa1) {
            device.right = sw::parse_right_stick_cal(std::span<const std::uint8_t, 9>(data.data() + 13, 9));
            user_right = true;
        }
    }
    const std::uint8_t factory_length = 18;
    if ((!user_left || !user_right) &&
        subcommand(device, io, packet, sw::kSubcommandSpiRead, std::span(&factory_length, 1), sw::kSpiFactoryStickCal,
                   &data) &&
        data.size() >= 18u) {
        if (!user_left) device.left = sw::parse_left_stick_cal(std::span<const std::uint8_t, 9>(data.data(), 9));
        if (!user_right) device.right = sw::parse_right_stick_cal(std::span<const std::uint8_t, 9>(data.data() + 9, 9));
    }
    const std::uint8_t imu_length = 24;
    if (subcommand(device, io, packet, sw::kSubcommandSpiRead, std::span(&imu_length, 1), sw::kSpiFactoryImuCal, &data) &&
        data.size() >= 24u) {
        device.imu = sw::parse_imu_cal(std::span<const std::uint8_t, 24>(data.data(), 24));
    }
    const std::uint8_t user_imu_length = 26;
    if (subcommand(device, io, packet, sw::kSubcommandSpiRead, std::span(&user_imu_length, 1), sw::kSpiUserImuCal,
                   &data) &&
        data.size() >= 26u && data[0] == 0xb2 && data[1] == 0xa1) {
        device.imu = sw::parse_imu_cal(std::span<const std::uint8_t, 24>(data.data() + 2, 24));
    }
    const std::uint8_t full_mode = sw::kReportFullState;
    const std::uint8_t on = 1;
    const std::uint8_t player_one = 0x01;
    // Vibration is enabled so the game's motor can be mirrored; the motor
    // stays silent until the game turns it on (worker service_rumble).
    const std::uint8_t vibration = rumble_output_disabled() ? 0 : 1;
    const bool mode_ok = subcommand(device, io, packet, sw::kSubcommandSetReportMode, std::span(&full_mode, 1), 0, nullptr);
    const bool imu_ok = subcommand(device, io, packet, sw::kSubcommandEnableImu, std::span(&on, 1), 0, nullptr);
    (void)subcommand(device, io, packet, sw::kSubcommandEnableVibration, std::span(&vibration, 1), 0, nullptr);
    (void)subcommand(device, io, packet, sw::kSubcommandPlayerLights, std::span(&player_one, 1), 0, nullptr);
    device.packet = packet;
    std::cerr << "[controller] " << (device.joycon == sw::JoyConSide::Left    ? "joy-con (l)"
                                     : device.joycon == sw::JoyConSide::Right ? "joy-con (r)"
                                                                              : device.model_name)
              << " (" << (device.bluetooth ? "bluetooth" : "usb")
              << ") report 0x30 " << (mode_ok ? "on" : "unconfirmed") << ", imu "
              << (imu_ok ? "on" : "unconfirmed") << '\n';
}

// One output report on an overlapped device handle, waiting at most
// `timeout_ms`; a stuck write is cancelled.
bool write_report(HANDLE handle, HANDLE event, const std::uint8_t* data, DWORD size, DWORD timeout_ms) noexcept {
    if (handle == nullptr || handle == INVALID_HANDLE_VALUE || event == nullptr) return false;
    OVERLAPPED ov{};
    ov.hEvent = event;
    ResetEvent(event);
    DWORD done = 0;
    if (!WriteFile(handle, data, size, nullptr, &ov)) {
        if (GetLastError() != ERROR_IO_PENDING) return false;
        if (WaitForSingleObject(event, timeout_ms) != WAIT_OBJECT_0) {
            CancelIoEx(handle, &ov);
            GetOverlappedResult(handle, &ov, &done, TRUE);
            return false;
        }
    }
    return GetOverlappedResult(handle, &ov, &done, FALSE) != FALSE;
}

constexpr DWORD kIoctlHidGetFeature = 0x000b0192;  // IOCTL_HID_GET_FEATURE

// A feature report read on an overlapped handle (IOCTL_HID_GET_FEATURE, as
// HidD_GetFeature cannot wait on one): buffer[0] is the report id. Returns the
// bytes received including the id, 0 on failure or timeout.
DWORD get_feature_report(HANDLE handle, HANDLE event, std::uint8_t* buffer, DWORD size, DWORD timeout_ms) noexcept {
    if (handle == nullptr || handle == INVALID_HANDLE_VALUE || event == nullptr) return 0;
    OVERLAPPED ov{};
    ov.hEvent = event;
    ResetEvent(event);
    DWORD done = 0;
    if (!DeviceIoControl(handle, kIoctlHidGetFeature, buffer, size, buffer, size, nullptr, &ov)) {
        if (GetLastError() != ERROR_IO_PENDING) return 0;
        if (WaitForSingleObject(event, timeout_ms) != WAIT_OBJECT_0) {
            CancelIoEx(handle, &ov);
            GetOverlappedResult(handle, &ov, &done, TRUE);
            return 0;
        }
    }
    return GetOverlappedResult(handle, &ov, &done, FALSE) != FALSE ? done : 0;
}

constexpr std::size_t kLargestOutputReport = HidOutputQueue::kLargest;

// The DualShock 3 sends nothing until asked, by reading these features.
void init_sixaxis(Device& device) {
    if (device.bluetooth) {
        std::array<std::uint8_t, 5> start{0xf4, 0x42, 0x03, 0x00, 0x00};
        (void)HidD_SetFeature(device.handle.get(), start.data(), static_cast<ULONG>(start.size()));
        return;
    }
    std::array<std::uint8_t, 64> feature{};
    feature[0] = simple::kSixaxisFeatureInit;
    if (get_feature_report(device.handle.get(), device.read_event.get(), feature.data(), 18, 200) == 0u) {
        std::cerr << "[controller] " << device.model_name << ": no answer to its start request\n";
        return;
    }
    feature = {};
    feature[0] = simple::kSixaxisFeatureAddress;
    (void)get_feature_report(device.handle.get(), device.read_event.get(), feature.data(), 9, 200);
}

// Its extension awake, reporting extension bytes alone without being asked.
void init_wii_u_pro(Device& device) {
    std::array<std::uint8_t, wm::kOutputBytes> out{};
    const auto send = [&](std::size_t used) {
        std::vector<std::uint8_t> report(std::max<std::size_t>(device.output_length, out.size()), 0);
        std::copy_n(out.begin(), used, report.begin());
        (void)write_report(device.handle.get(), device.write_event.get(), report.data(), device.output_length, 200);
        Sleep(20);
    };
    const std::uint8_t first = 0x55;
    const std::uint8_t second = 0x00;
    send(wm::build_write(wm::kRegisters, wm::kExtensionSetup1, std::span(&first, 1), false, out));
    send(wm::build_write(wm::kRegisters, wm::kExtensionSetup2, std::span(&second, 1), false, out));
    send(wm::build_leds(0x01, false, out));
    send(wm::build_report_mode(simple::kWiiUProReport, true, false, out));
}

// The motor-off report for a HID controller in `report`: its meaningful bytes (0: none). `feature`: a feature report of
// those bytes, else an output report that goes out at the handle's full length.
std::size_t build_rumble_off(OffKind kind, std::uint16_t output_length,
                             std::array<std::uint8_t, kLargestOutputReport>& report, bool& feature) noexcept {
    feature = false;
    const std::size_t length = std::min<std::size_t>(output_length, report.size());
    const std::span<std::uint8_t> out(report.data(), length);
    std::size_t built = 0;
    ps::Effects stop;
    stop.apply_rumble = true;
    switch (kind) {
    case OffKind::SwitchPro:
        built = input::rumble::build_switch_pro_rumble_report(0, input::rumble::switch_pro_motor_rumble(0, 0), out);
        break;
    case OffKind::SwitchPro2:
        built = input::rumble::build_switch2_rumble_report(0, 0, 0, out);
        break;
    case OffKind::JoyCon2:
        built = input::rumble::build_joycon2_rumble_report(0, 0, 0, out);
        break;
    case OffKind::GameCube: {
        std::uint16_t error = 0;
        built = input::rumble::build_gamecube_rumble_report(0, 0, 0, error, out);
        break;
    }
    case OffKind::Stadia:
        built = simple::build_motor_report(simple::Layout::Stadia, 0, out);
        break;
    case OffKind::LunaBluetooth:
        built = simple::build_motor_report(simple::Layout::LunaBluetooth, 0, out);
        break;
    case OffKind::Sixaxis:
        built = simple::build_motor_report(simple::Layout::Sixaxis, 0, out);
        break;
    case OffKind::WiiUPro:
        built = simple::build_motor_report(simple::Layout::WiiUPro, 0, out);
        break;
    case OffKind::DualShock4Usb:
        built = ps::build_output_report(ps::Model::DualShock4, ps::Transport::Usb, stop, out);
        break;
    case OffKind::DualShock4Bluetooth:
        built = ps::build_output_report(ps::Model::DualShock4, ps::Transport::Bluetooth, stop, out);
        break;
    case OffKind::DualShock4Licensed:
    case OffKind::DualShock4LicensedBluetooth: {
        ps::Capabilities licensed;
        licensed.official = false;
        built = ps::build_pad_report(ps::Model::DualShock4, kind == OffKind::DualShock4Licensed ? ps::Transport::Usb : ps::Transport::Bluetooth,
                                     licensed, stop, out);
        break;
    }
    case OffKind::DualSenseUsb:
        built = ps::build_output_report(ps::Model::DualSense, ps::Transport::Usb, stop, out);
        break;
    case OffKind::DualSenseBluetooth:
        built = ps::build_output_report(ps::Model::DualSense, ps::Transport::Bluetooth, stop, out);
        break;
    case OffKind::Steam:
        built = sv::build_rumble_report(0, 0, out);
        break;
    case OffKind::SteamDeck: {
        static_assert(sv::kValveFeatureBytes <= kLargestOutputReport);
        std::array<std::uint8_t, sv::kValveFeatureBytes> deck{};
        if (sv::build_deck_rumble_report(0, 0, deck) == 0) return 0;
        std::copy(deck.begin(), deck.end(), report.begin());
        feature = true;
        return deck.size();
    }
    case OffKind::None:
        break;
    }
    return built;
}

// The motor-off report sent now, waiting at most 30 ms: a crash or the process's exit (stop_all_rumble).
bool write_rumble_off(HANDLE handle, HANDLE event, std::uint16_t output_length, OffKind kind) noexcept {
    std::array<std::uint8_t, kLargestOutputReport> report{};
    bool feature = false;
    const std::size_t built = build_rumble_off(kind, output_length, report, feature);
    if (built == 0) return false;
    if (feature) return HidD_SetFeature(handle, report.data(), static_cast<ULONG>(built)) != FALSE;
    const std::size_t length = std::min<std::size_t>(output_length, report.size());
    return write_report(handle, event, report.data(), static_cast<DWORD>(length), 30);
}

OffKind off_kind_of(const Device& device) noexcept {
    switch (device.simple) {
    case simple::Layout::None: break;
    case simple::Layout::Stadia: return OffKind::Stadia;
    case simple::Layout::LunaBluetooth: return OffKind::LunaBluetooth;
    case simple::Layout::Sixaxis: return OffKind::Sixaxis;
    case simple::Layout::WiiUPro: return OffKind::WiiUPro;
    default: return OffKind::None;
    }
    switch (device.scheme) {
    case ControlScheme::SwitchPro: return OffKind::SwitchPro;
    case ControlScheme::SwitchPro2:
        return device.gamecube                         ? OffKind::GameCube
               : device.joycon != sw::JoyConSide::None ? OffKind::JoyCon2
                                                       : OffKind::SwitchPro2;
    case ControlScheme::Steam:
        return device.steam_model == sv::Model::Deck      ? OffKind::SteamDeck
               : device.steam_model == sv::Model::Classic ? OffKind::None  // its pulses end by themselves
                                                          : OffKind::Steam;
    case ControlScheme::PlayStation: {
        const bool bluetooth = device.ps_transport == ps::Transport::Bluetooth;
        if (device.ps_model == ps::Model::DualShock4 && !device.ps_caps.official) {
            return bluetooth ? OffKind::DualShock4LicensedBluetooth : OffKind::DualShock4Licensed;
        }
        if (device.ps_model == ps::Model::DualShock4) {
            return bluetooth ? OffKind::DualShock4Bluetooth : OffKind::DualShock4Usb;
        }
        return bluetooth ? OffKind::DualSenseBluetooth : OffKind::DualSenseUsb;
    }
    default: return OffKind::None;
    }
}

// The 0..255 speeds of a PlayStation controller's two motors, as the Xbox motors are driven: the light (right) motor
// carries the Wii Remote's buzz, the heavy (left) one joins it by strength (rumble.cpp, A2.2).
struct PlayStationMotors {
    std::uint8_t left = 0;
    std::uint8_t right = 0;
};
PlayStationMotors playstation_motors(std::uint8_t level, std::uint8_t strength) noexcept {
    const input::rumble::XInputMotors speeds = input::rumble::xinput_motor_speeds(level, strength);
    return {static_cast<std::uint8_t>(speeds.left >> 8), static_cast<std::uint8_t>(speeds.right >> 8)};
}

// The light bar's colour for this controller (haptics_bus.h): its player's light; in co-star mode the player colours.
std::array<std::uint8_t, 3> wanted_light(const Device& device) noexcept {
    const CoStarRumble co_star = co_star_rumble();
    const input::DeviceKey key{device.scheme, static_cast<std::uint32_t>(device.slot)};
    const bool second = co_star.on && co_star.device == key;
    bool seats = false;
    const std::uint32_t seat = seat_of(key, &seats);
    const std::uint32_t player = second ? 1u : seat;
    return input::haptics::light_of(player, input::haptics::bus().read(player), co_star.on || seats);
}
// A DualSense ignores its light bar until the pairing animation is over.
constexpr std::uint64_t kDualSenseBluetoothLightDelayUs = 4'000'000;

// Output sent without waiting for it (the motors, a Steam controller's settings): the worker never stalls on a busy
// radio, so every controller's reports keep arriving as they come. A device's reports go out in order, one in flight
// (the worker waits on its event and sends the next); a motor report replaces one still waiting; one stuck past
// kPostStuckUs is cancelled.
constexpr std::uint64_t kPostStuckUs = 100'000;
// A feature report read is given as long as the setup thread's (get_feature_report's 200 ms).
constexpr std::uint64_t kFeatureReadStuckUs = 200'000;
constexpr DWORD kIoctlHidSetFeature = 0x000b0191;  // IOCTL_HID_SET_FEATURE
// A light bar's colour that did not arrive waits this long before it is sent again.
constexpr std::uint64_t kLightRetryUs = 250'000;

void take_playstation_feature(Device& device, std::uint8_t id, std::span<const std::uint8_t> reply);

// Before a controller's motor is looked at: a stop that did not reach it leaves the motor running, so it counts as on.
void resend_lost_stop(Device& device) noexcept {
    if (device.outputs.take_lost_motor(!device.rumble_on && !device.failed)) device.rumble_on = true;
}

// The write or read in flight: taken when done; cancelled when `wait`, or once past its limit.
void finish_post(Device& device, bool wait) {
    if (!device.post_pending) return;
    DWORD done = 0;
    bool ok = GetOverlappedResult(device.handle.get(), &device.post_ov, &done, FALSE) != FALSE;
    if (!ok && GetLastError() == ERROR_IO_INCOMPLETE) {
        if (!wait && steady_us() - device.post_started_us < device.post_limit_us) return;
        CancelIoEx(device.handle.get(), &device.post_ov);
        ok = GetOverlappedResult(device.handle.get(), &device.post_ov, &done, TRUE) != FALSE;
    }
    device.post_pending = false;
    device.outputs.done(std::exchange(device.post_kind, HidOutput::Plain), ok);
    if (const std::uint8_t get = std::exchange(device.post_get, std::uint8_t{0}); get != 0u) {
        const std::size_t got = ok ? std::min<std::size_t>(done, device.post_buffer.size()) : 0u;
        take_playstation_feature(device, get, std::span<const std::uint8_t>(device.post_buffer.data(), got));
    }
}

void pump_output(Device& device) {
    finish_post(device, false);
    if (!device.post_event && !device.outputs.empty()) device.post_event.reset(CreateEventW(nullptr, TRUE, FALSE, nullptr));
    while (!device.post_pending && !device.outputs.empty() && device.post_event) {
        HidOutputQueue::Report next = *device.outputs.take();
        device.post_buffer = std::move(next.bytes);
        device.post_ov = OVERLAPPED{};
        device.post_ov.hEvent = device.post_event.get();
        ResetEvent(device.post_event.get());
        const DWORD size = static_cast<DWORD>(device.post_buffer.size());
        BOOL done = FALSE;
        if (next.get != 0u) {
            done = DeviceIoControl(device.handle.get(), kIoctlHidGetFeature, device.post_buffer.data(), size,
                                   device.post_buffer.data(), size, nullptr, &device.post_ov);
        } else if (next.feature) {
            done = DeviceIoControl(device.handle.get(), kIoctlHidSetFeature, device.post_buffer.data(), size, nullptr, 0,
                                   nullptr, &device.post_ov);
        } else {
            done = WriteFile(device.handle.get(), device.post_buffer.data(), size, nullptr, &device.post_ov);
        }
        if (!done && GetLastError() == ERROR_IO_PENDING) {
            device.post_pending = true;
            device.post_get = next.get;
            device.post_kind = next.kind;
            device.post_started_us = steady_us();
            device.post_limit_us = next.get != 0u ? kFeatureReadStuckUs : kPostStuckUs;
        } else if (next.get != 0u) {
            // Done at once, or refused: the reply (none when refused) is taken now.
            DWORD got = 0;
            const bool ok = done && GetOverlappedResult(device.handle.get(), &device.post_ov, &got, FALSE);
            const std::size_t taken = ok ? std::min<std::size_t>(got, device.post_buffer.size()) : 0u;
            take_playstation_feature(device, next.get, std::span<const std::uint8_t>(device.post_buffer.data(), taken));
        } else {
            device.outputs.done(next.kind, done != FALSE);
        }
    }
}

// `report` (`built` bytes; an output report goes out at the handle's full length) after the device's others
// (HidOutputQueue::add). False: it does not fit the handle and is not sent.
[[nodiscard]] bool queue_output(Device& device, const std::uint8_t* report, std::size_t built, bool feature, HidOutput kind,
                                bool replace = true) {
    if (!device.outputs.add(report, built, device.output_length, feature, kind, replace)) return false;
    pump_output(device);
    return true;
}

// A feature report read sent without waiting (P-083): `size` bytes asked for, the reply taken by
// take_playstation_feature when it comes.
void queue_feature_read(Device& device, std::uint8_t id, std::size_t size) {
    device.outputs.add_read(id, size);
    pump_output(device);
}

// The motor-off report queued like any write (P-083): after the writes waiting, in place of their motor reports.
void queue_rumble_off(Device& device) {
    if (device.ble) {
        // CT4: Bluetooth LE takes no queued write: an explicit zero motor packet now (a write without response).
        device.ble->send_motor(ble::motor_value(device.rumble_sequence++, 0u, 0u));
        return;
    }
    std::array<std::uint8_t, kLargestOutputReport> report{};
    bool feature = false;
    const std::size_t built = build_rumble_off(off_kind_of(device), device.output_length, report, feature);
    if (built != 0) (void)queue_output(device, report.data(), built, feature, HidOutput::Motor);
}

// A PlayStation pad's report queued; false when the pad takes no such report or it does not fit its handle: nothing was
// sent, and the caller keeps what it knew the pad to show.
[[nodiscard]] bool queue_playstation(Device& device, ps::Effects effects, HidOutput kind) {
    effects.sequence = device.ps_sequence;
    std::array<std::uint8_t, kLargestOutputReport> report{};
    const std::size_t built = ps::build_pad_report(device.ps_model, device.ps_transport, device.ps_caps, effects, report);
    if (!queue_output(device, report.data(), built, false, kind)) {
        if (!std::exchange(device.ps_refused_logged, true)) {
            std::cerr << "[controller] " << device.model_name << ": a report of " << built << " bytes does not fit its "
                      << device.output_length << ": no light and no vibration\n";
        }
        return false;
    }
    ++device.ps_sequence;
    return true;
}

[[nodiscard]] bool send_playstation_effects(Device& device, const ps::Effects& effects) {
    if (!device.ps_caps.effects || (effects.apply_led && !device.ps_caps.lightbar) ||
        (effects.apply_rumble && !device.ps_caps.vibration)) {
        return false;
    }
    return queue_playstation(device, effects, effects.apply_led ? HidOutput::Light : HidOutput::Plain);
}

// Reads the calibration (and a DualSense's firmware version); over Bluetooth
// this is also what switches the controller from short to full input reports.
// The feature reports, in order. A licensed pad's own calibration is not read: it states its scales, if it has sensors
// at all. Over Bluetooth a DualShock 4's first read (the USB calibration) is what switches it to full reports.
std::size_t playstation_feature_ids(const Device& device, std::array<std::uint8_t, 2>& ids) noexcept {
    if (!device.ps_caps.official) {
        ids[0] = ps::kFeatureCapabilities;
        return 1;
    }
    if (device.ps_model == ps::Model::DualShock4) {
        ids[0] = ps::kFeatureDualShock4CalibrationUsb;
        ids[1] = ps::kFeatureDualShock4CalibrationBluetooth;
        return device.ps_transport == ps::Transport::Bluetooth ? 2u : 1u;
    }
    ids[0] = ps::kFeatureDualSenseCalibration;
    ids[1] = ps::kFeatureDualSenseFirmware;
    return 2;
}

// A feature report's reply (empty: none came).
void take_playstation_feature(Device& device, std::uint8_t id, std::span<const std::uint8_t> reply) {
    const bool bluetooth = device.ps_transport == ps::Transport::Bluetooth;
    if (!device.ps_caps.official) {
        if (id != ps::kFeatureCapabilities) return;
        device.ps_caps = ps::capabilities_of_product(device.vendor, device.product);
        ps::apply_capability_report(device.ps_model, device.vendor, device.product, reply, device.ps_caps, device.ps_cal);
        return;
    }
    if (device.ps_model == ps::Model::DualShock4) {
        const std::uint8_t calibration =
            bluetooth ? ps::kFeatureDualShock4CalibrationBluetooth : ps::kFeatureDualShock4CalibrationUsb;
        if (id != calibration || reply.empty()) return;
        // The USB adapter orders them as Bluetooth does.
        device.ps_cal = ps::parse_calibration(reply, bluetooth || device.ps_caps.dongle);
        return;
    }
    if (id == ps::kFeatureDualSenseCalibration) {
        if (!reply.empty()) device.ps_cal = ps::parse_calibration(reply, false);
    } else if (id == ps::kFeatureDualSenseFirmware) {
        const std::uint16_t version = !reply.empty() ? ps::dualsense_firmware(reply) : 0;
        device.ps_full_range_rumble = ps::dualsense_full_range_rumble(device.ps_model, version);
    }
}

// Read on the setup thread before the device is handed over (up to 200 ms each).
void read_playstation_features(Device& device) {
    device.ps_caps = ps::capabilities_of_product(device.vendor, device.product);
    std::array<std::uint8_t, 2> ids{};
    const std::size_t count = playstation_feature_ids(device, ids);
    std::array<std::uint8_t, 64> feature{};
    for (std::size_t i = 0; i < count; ++i) {
        feature.fill(0);
        feature[0] = ids[i];
        const DWORD size = get_feature_report(device.handle.get(), device.write_event.get(), feature.data(),
                                              static_cast<DWORD>(feature.size()), 200);
        take_playstation_feature(device, ids[i], std::span<const std::uint8_t>(feature.data(), size));
    }
}

// Asked again by the worker without waiting (P-083): a Bluetooth controller still sending short reports.
void queue_playstation_features(Device& device) {
    std::array<std::uint8_t, 2> ids{};
    const std::size_t count = playstation_feature_ids(device, ids);
    for (std::size_t i = 0; i < count; ++i) queue_feature_read(device, ids[i], 64);
}

// The way the pad is connected, by what it sends and takes rather than by its path's name.
void use_playstation_transport(Device& device, ps::Transport transport) {
    device.ps_transport = transport;
    device.bluetooth = transport == ps::Transport::Bluetooth;
    device.link = device.bluetooth ? ControllerLink::Bluetooth : ControllerLink::Usb;
    device.ps_refused_logged = false;  // its reports are another length now
}

void init_playstation(Device& device) {
    read_playstation_features(device);
    std::cerr << "[controller] " << device.model_name << " ("
              << (device.ps_transport == ps::Transport::Bluetooth ? "bluetooth" : "usb") << ") calibration "
              << (device.ps_cal.hardware ? "read" : "default") << '\n';
}

// The light bar, once the first full report has arrived.
void schedule_light_bar(Device& device, std::uint64_t now) {
    if (device.ps_led_due_us != 0u || device.ps_led_released) return;
    const bool slow = device.ps_model != ps::Model::DualShock4 && device.ps_transport == ps::Transport::Bluetooth;
    device.ps_led_due_us = now + (slow ? kDualSenseBluetoothLightDelayUs : 0u) + 1u;
}

// The light bar set to `want`. One that was refused, or that does not arrive, is due again after kLightRetryUs.
void show_light(Device& device, const std::array<std::uint8_t, 3>& want) {
    ps::Effects effects;
    effects.led = want;
    effects.apply_led = true;
    effects.full_range_rumble = device.ps_full_range_rumble;
    // A licensed pad takes its motors and its light together: what the motors do now goes with it.
    if (!device.ps_caps.official && device.ps_caps.vibration) {
        effects.rumble_left = device.ps_rumble_left;
        effects.rumble_right = device.rumble_on ? static_cast<std::uint8_t>(device.rumble_value) : std::uint8_t{0};
        effects.apply_rumble = true;
    }
    if (send_playstation_effects(device, effects)) device.ps_led_shown = want;
}

void send_light_bar(Device& device) {
    device.ps_led_due_us = 0;
    device.ps_led_released = true;
    if (rumble_output_disabled()) return;
    if (device.ps_model != ps::Model::DualShock4) {
        ps::Effects effects;
        effects.release_led = true;
        (void)send_playstation_effects(device, effects);
    }
    if (device.ps_caps.lightbar) show_light(device, wanted_light(device));
}

// A light bar already set that should show another colour now (co-star began or ended, a light set on the bus), or whose
// last colour did not arrive. The time it is due again (0: none).
std::uint64_t refresh_light_bar(Device& device, std::uint64_t now) {
    if (!device.ps_led_released || !device.ps_caps.lightbar || !device.ps_caps.effects || device.ps_refused_logged ||
        rumble_output_disabled()) {
        return 0u;
    }
    const std::array<std::uint8_t, 3> want = wanted_light(device);
    if (device.outputs.light_lost()) {
        if (device.ps_led_retry_us == 0u) device.ps_led_retry_us = now + kLightRetryUs;
        if (want == device.ps_led_shown && now < device.ps_led_retry_us) return device.ps_led_retry_us;
        (void)device.outputs.take_lost_light();
    } else if (want == device.ps_led_shown) {
        device.ps_led_retry_us = 0u;
        return 0u;
    }
    device.ps_led_retry_us = 0u;
    show_light(device, want);
    return 0u;
}

// The settings a Steam controller needs from the host: its keyboard and mouse off, its sensors on. The 2026 one and
// the Deck fall back to them unless the settings come again (the Deck's watchdog, every sv::kDeckWatchdogMs); the
// 2015 one keeps them, sent again now and then for a controller that reconnects.
// A Valve feature report, a segment at a time over Bluetooth.
void queue_valve_feature(Device& device, std::span<const std::uint8_t> report, std::size_t built, bool motor, bool replace = true) {
    if (built == 0u) return;
    const HidOutput kind = motor ? HidOutput::Motor : HidOutput::Plain;
    if (device.scheme != ControlScheme::Steam || !device.bluetooth || device.steam_model != sv::Model::Classic) {
        (void)queue_output(device, report.data(), built, true, kind, replace);
        return;
    }
    std::array<std::uint8_t, sv::kClassicBleSegmentBytes> segment{};
    for (unsigned i = 0;; ++i) {
        const std::size_t size = sv::build_classic_ble_segment(report.first(built), i, segment);
        if (size == 0u) return;
        (void)queue_output(device, segment.data(), size, true, kind, replace);
    }
}

void send_steam_settings(Device& device, std::uint64_t now) {
    const bool deck = device.steam_model == sv::Model::Deck;
    device.steam_settings_due_us = now + static_cast<std::uint64_t>(deck ? sv::kDeckWatchdogMs : sv::kSettingsRefreshMs) * 1000u;
    if (rumble_output_disabled()) return;
    if (device.steam_model == sv::Model::Controller) {
        std::array<std::uint8_t, sv::kFeatureReportBytes> report{};
        const std::size_t built = sv::build_settings_report(report);
        (void)queue_output(device, report.data(), built, true, HidOutput::Plain);
        return;
    }
    std::array<std::uint8_t, sv::kValveFeatureBytes> report{};
    queue_valve_feature(device, report, sv::build_clear_mappings_report(report), false);
    const std::size_t built = deck && device.steam_configured ? sv::build_deck_watchdog_report(report)
                                                              : sv::build_valve_settings_report(device.steam_model, report);
    queue_valve_feature(device, report, built, false);
    device.steam_configured = true;
}

class Worker {
public:
    // The reports, the motors and the pairs, here; listing the controllers and setting up new ones (seconds on a slow
    // radio), on a setup thread of its own, so a controller connecting, a USB device plugged in or a busy radio never
    // holds back another controller's input.
    void run(HANDLE stop, HANDLE rescan, HANDLE port) {
        port_ = port;
        const HANDLE only_pad = hub().only_pad.load(std::memory_order_acquire);
        setup_ = std::thread([this, stop, rescan, only_pad] {
            (void)::galaxy::host::set_thread_stack_guarantee();  // ST4: room left for a stack overflow's report
            ::galaxy::win::set_thread_description(GetCurrentThread(), L"nebula-controller-setup");
            if (only_pad) {
                give_only_pad(only_pad);
            } else {
                setup_main(stop, rescan);
            }
        });
        // A test session (a hidden window) never takes the player's controllers over Bluetooth LE.
        const bool ble_wanted = !hidden_test_session() && !only_pad;
        if (ble_wanted) ble::start(rescan);
        service_device_timers();
        std::array<OVERLAPPED_ENTRY, 64> entries{};
        for (;;) {
            // One wait whatever the number of pads: every pad's completions, the setup thread's hand-overs and the game's
            // vibration changes come to the port, a batch of them in one wake. A timer only while a motor runs or device
            // work is due: it refreshes the motor, stops it when the game's state goes stale and sends deferred writes.
            ULONG taken = 0;
            if (!GetQueuedCompletionStatusEx(port_, entries.data(), static_cast<ULONG>(entries.size()), &taken,
                                             wait_timeout_ms(), FALSE)) {
                if (GetLastError() != WAIT_TIMEOUT) break;  // the port failed: leave rather than spin
                taken = 0;
            }
            bool setup = false;
            for (ULONG i = 0; i < taken; ++i) {
                if (entries[i].lpCompletionKey == kKeySetup) {
                    setup = true;
                } else if (entries[i].lpCompletionKey == kKeyRumble) {
                    hub().rumble_posted.store(false, std::memory_order_release);  // before the request is read
                } else {
                    mark_ready(entries[i].lpOverlapped);
                }
            }
            if (setup) take_setup();
            service_io();
            drop_failed();
            service_closing(false);
            service_rumble();
            service_device_timers();
        }
        SetEvent(stop);  // the setup thread too
        setup_.join();
        if (ble_wanted) ble::stop();
        stop_xinput_rumble();
        for (auto& device : devices_) begin_close(std::move(device));
        devices_.clear();
        setup_ready_.clear();  // set up, never read: nothing in flight on them
        // One bounded wait (P-083): the motor-off reports go out, else they are cancelled.
        const std::uint64_t deadline = steady_us() + kExitDrainUs;
        while (!closing_.empty()) {
            const std::uint64_t now = steady_us();
            if (now >= deadline) break;
            ULONG taken = 0;
            if (!GetQueuedCompletionStatusEx(port_, entries.data(), static_cast<ULONG>(entries.size()), &taken,
                                             static_cast<DWORD>((deadline - now + 999u) / 1000u), FALSE)) {
                if (GetLastError() != WAIT_TIMEOUT) break;
                taken = 0;
            }
            for (ULONG i = 0; i < taken; ++i) mark_ready(entries[i].lpOverlapped);
            service_closing(false);
        }
        service_closing(true);
    }

private:
    void refresh_config() {
        const std::uint64_t generation = input::controls_config_generation();
        if (generation != config_generation_) {
            config_ = input::get_controls_config();
            config_generation_ = generation;
        }
    }

    // The setup thread of a test (detail::set_only_hid_pad_for_tests): a DualSense on a cable that reads from `reader`.
    void give_only_pad(HANDLE reader) {
        auto device = std::make_unique<Device>();
        device->path = L"test";
        device->scheme = ControlScheme::PlayStation;
        device->model_name = "test";
        device->ps_model = ps::Model::DualSense;
        device->link = ControllerLink::Usb;
        device->handle.reset(reader);
        device->buffer.resize(64);
        device->read_event.reset(CreateEventW(nullptr, TRUE, FALSE, nullptr));
        device->write_event.reset(CreateEventW(nullptr, TRUE, FALSE, nullptr));
        AcquireSRWLockExclusive(&setup_lock_);
        setup_ready_.push_back(std::move(device));
        ReleaseSRWLockExclusive(&setup_lock_);
        PostQueuedCompletionStatus(port_, 0, kKeySetup, nullptr);
    }

    // The setup thread: at each device change (and every kGripProbeMs while a charging grip has an empty rail), the
    // controllers listed; the new ones opened and set up, then handed to the worker with the paths seen.
    void setup_main(HANDLE stop, HANDLE rescan) {
        std::vector<std::wstring> refused;      // could not be opened: reported once
        std::vector<std::wstring> empty_rails;  // a charging grip's interface with no Joy-Con: asked again
        std::uint64_t paused_until_us = 0;      // a controller waits for its pause (note_read_failure)
        for (bool first = true;; first = false) {
            if (!first) {
                const HANDLE waits[2] = {stop, rescan};
                DWORD wait = empty_rails.empty() ? INFINITE : kGripProbeMs;
                if (paused_until_us != 0u) {
                    const std::uint64_t now = steady_us();
                    const std::uint64_t left = paused_until_us > now ? paused_until_us - now : 0u;
                    wait = std::min(wait, static_cast<DWORD>(left / 1000u + 1u));
                }
                paused_until_us = 0;
                const DWORD result = WaitForMultipleObjects(2, waits, FALSE, wait);
                if (result != WAIT_OBJECT_0 + 1 && result != WAIT_TIMEOUT) return;
            }
            const std::uint64_t scan_start = steady_us();
            auto candidates = enumerate_hid_pads();
            for (const ble::Found& pad : ble::found()) {
                if (const auto product = find_product(sw::kNintendoVendorId, pad.product)) {
                    candidates.push_back({pad.path, sw::kNintendoVendorId, pad.product, *product});
                }
            }
            std::cerr << "[controller] scan " << candidates.size() << " controller interface(s) in "
                      << (steady_us() - scan_start) / 1000u << " ms\n";
            const auto listed = [&](const std::wstring& path) {
                return std::any_of(candidates.begin(), candidates.end(), [&](const HidCandidate& c) { return c.path == path; });
            };
            // A path missing from this scan is reported again when it returns.
            std::erase_if(refused, [&](const std::wstring& path) { return !listed(path); });
            std::erase_if(empty_rails, [&](const std::wstring& path) { return !listed(path); });
            for (const HidCandidate& candidate : candidates) {
                if (WaitForSingleObject(stop, 0) == WAIT_OBJECT_0) return;
                bool known = false;
                std::size_t open = 0;
                std::uint64_t again_us = 0;
                AcquireSRWLockShared(&setup_lock_);
                for (const ReadFailure& failure : read_failures_) {
                    if (failure.path == candidate.path) again_us = failure.again_us;
                }
                known = std::find(open_paths_.begin(), open_paths_.end(), candidate.path) != open_paths_.end();
                open = open_paths_.size();
                ReleaseSRWLockShared(&setup_lock_);
                if (known) continue;
                if (again_us > steady_us()) {
                    paused_until_us = paused_until_us == 0u ? again_us : std::min(paused_until_us, again_us);
                    continue;
                }
                if (open >= kMaxHidPads) {
                    static std::atomic<bool> told{false};
                    if (!told.exchange(true)) {
                        std::fprintf(stderr, "[controller] %zu controllers are open; the others are not read\n", kMaxHidPads);
                    }
                    break;
                }
                std::unique_ptr<Device> device = open_device(candidate, refused);
                if (!device) continue;
                const bool rail = std::find(empty_rails.begin(), empty_rails.end(), candidate.path) != empty_rails.end();
                if (device->grip && device->joycon == sw::JoyConSide::None) {
                    if (!rail) {
                        empty_rails.push_back(candidate.path);
                        std::cerr << "[controller] charging grip: a rail with no Joy-Con\n";
                    }
                    continue;  // closed; asked again
                }
                if (rail) std::erase(empty_rails, candidate.path);
                AcquireSRWLockExclusive(&setup_lock_);
                open_paths_.push_back(device->path);
                setup_ready_.push_back(std::move(device));
                ReleaseSRWLockExclusive(&setup_lock_);
            }
            AcquireSRWLockExclusive(&setup_lock_);
            setup_seen_.clear();
            for (const HidCandidate& candidate : candidates) setup_seen_.push_back(candidate.path);
            setup_seen_fresh_ = true;
            std::erase_if(read_failures_, [&](const ReadFailure& failure) { return !listed(failure.path); });
            ReleaseSRWLockExclusive(&setup_lock_);
            PostQueuedCompletionStatus(port_, 0, kKeySetup, nullptr);
        }
    }

    // What the setup thread found: the devices no longer listed go; the new ones each take a slot, then publish (a
    // Joy-Con half pairs instead), then read.
    void take_setup() {
        std::vector<std::unique_ptr<Device>> ready;
        std::vector<std::wstring> seen;
        bool fresh = false;
        AcquireSRWLockExclusive(&setup_lock_);
        ready.swap(setup_ready_);
        if (setup_seen_fresh_) {
            seen.swap(setup_seen_);
            setup_seen_fresh_ = false;
            fresh = true;
        }
        ReleaseSRWLockExclusive(&setup_lock_);
        if (fresh) {
            for (auto& device : devices_) {
                if (std::find(seen.begin(), seen.end(), device->path) == seen.end()) {
                    device->failed = true;
                    device->gone = true;
                }
            }
            drop_failed();
        }
        for (auto& device : ready) {
            device->slot = free_slot();
            if (device->slot >= kMaxHidPads) {
                forget_path(device->path);
                continue;  // nothing in flight on it yet: closed with `ready`
            }
            Device& ref = *device;
            // Its reads and writes complete at the port from now on; one done at once is taken where it is issued, with
            // nothing queued for it.
            if (!ref.ble) {
                if (CreateIoCompletionPort(ref.handle.get(), port_, kKeyIo, 0) == nullptr) {
                    std::cerr << "[controller] " << ref.model_name << ": cannot wait on the device (error "
                              << GetLastError() << ")\n";
                    forget_path(ref.path);
                    continue;
                }
                SetFileCompletionNotificationModes(ref.handle.get(), FILE_SKIP_COMPLETION_PORT_ON_SUCCESS);
            }
            devices_.push_back(std::move(device));
            if (ref.joycon == sw::JoyConSide::None && !ref.puck && !ref.grip) {
                publish_device(ref);
            }
            ref.reading_since_us = steady_us();
            issue_read(ref);
        }
        update_joycon_pairs();
    }

    // Devices whose reads failed or that are no longer listed: their pairs broken, closed and forgotten. A failed
    // read asks the setup thread to look again (a stack that reset opens it again).
    void drop_failed() {
        bool again = false;
        bool halves = false;
        for (auto it = devices_.begin(); it != devices_.end();) {
            Device& device = **it;
            if (!device.failed) {
                ++it;
                continue;
            }
            again = again || !device.gone;
            if (!device.gone) note_read_failure(device.path, device.reading_since_us);
            halves = halves || device.joycon != sw::JoyConSide::None;
            if (Device* partner = device.partner) {
                unpublish_device(*partner);
                partner->partner = nullptr;
                device.partner = nullptr;
            }
            forget_path(device.path);
            begin_close(std::move(*it));
            it = devices_.erase(it);
        }
        if (halves) update_joycon_pairs();
        if (again) SetEvent(rescan_handle_);
    }

    // A controller whose reads fail is opened again after a pause that grows while it goes on (kReopenPausesUs), and from
    // the first one again once it has been read for kReadWellUs.
    void note_read_failure(const std::wstring& path, std::uint64_t since_us) {
        const std::uint64_t now = steady_us();
        AcquireSRWLockExclusive(&setup_lock_);
        auto it = std::find_if(read_failures_.begin(), read_failures_.end(),
                               [&](const ReadFailure& failure) { return failure.path == path; });
        if (it == read_failures_.end()) it = read_failures_.insert(it, ReadFailure{path});
        if (since_us != 0u && now - since_us >= kReadWellUs) it->times = 0;
        it->again_us = now + kReopenPausesUs[std::min<std::size_t>(it->times, kReopenPausesUs.size() - 1u)];
        ++it->times;
        ReleaseSRWLockExclusive(&setup_lock_);
    }

    void forget_path(const std::wstring& path) {
        AcquireSRWLockExclusive(&setup_lock_);
        std::erase(open_paths_, path);
        ReleaseSRWLockExclusive(&setup_lock_);
    }

    std::size_t free_slot() const {
        for (std::size_t slot = 0; slot < kMaxHidPads; ++slot) {
            const bool used = std::any_of(devices_.begin(), devices_.end(),
                                          [slot](const auto& d) { return d->slot == slot; });
            if (!used) return slot;
        }
        return kMaxHidPads;
    }

    // On the setup thread: the device opened and set up for its kind (null: it could not be opened).
    static std::unique_ptr<Device> open_device(const HidCandidate& candidate, std::vector<std::wstring>& refused) {
        auto device = std::make_unique<Device>();
        device->path = candidate.path;
        device->scheme = candidate.info.scheme;
        device->model_name = candidate.info.name;
        device->ps_model = candidate.info.ps_model;
        device->link = link_of(candidate);
        device->vendor = candidate.vendor;
        device->product = candidate.product;
        device->puck = sv::is_receiver_product(candidate.product);
        device->steam_model = sv::model_of_product(candidate.product).value_or(sv::Model::Controller);
        const bool nintendo = candidate.vendor == sw::kNintendoVendorId;
        device->joycon = nintendo ? sw::joycon_side_of_product(candidate.product) : sw::JoyConSide::None;
        device->grip = nintendo && candidate.product == sw::kChargingGripProductId;
        device->gamecube = nintendo && candidate.product == sw::kGameCubeProductId;
        device->simple = candidate.info.simple;
        device->no_motion = candidate.info.no_motion;
        if (ble::is_path(candidate.path)) {
            device->ble = ble::link(candidate.path);
            if (!device->ble) return nullptr;
            const ble::Calibration& calibration = device->ble->calibration();
            device->left = calibration.left;
            device->right = calibration.right;
            device->switch2_imu.gyro_bias = calibration.gyro_bias;
            device->gamecube_zero = calibration.gamecube_zero;
            device->buffer.resize(sw::kSwitch2ReportBytes);
            device->output_length = sw::kSwitch2ReportBytes;
            device->bluetooth = true;
            device->write_event.reset(CreateEventW(nullptr, TRUE, FALSE, nullptr));
            device->ble->set_wake(wake_ble_device, device.get());
            return device;
        }
        device->handle.reset(CreateFileW(candidate.path.c_str(), GENERIC_READ | GENERIC_WRITE,
                                         FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING,
                                         FILE_FLAG_OVERLAPPED, nullptr));
        if (device->handle.get() == INVALID_HANDLE_VALUE) {
            const DWORD error = GetLastError();
            if (std::find(refused.begin(), refused.end(), candidate.path) == refused.end()) {
                refused.push_back(candidate.path);
                std::cerr << "[controller] " << device->model_name << ": cannot open the device (error " << error
                          << ")\n";
            }
            return nullptr;
        }
        PHIDP_PREPARSED_DATA preparsed = nullptr;
        HIDP_CAPS caps{};
        if (HidD_GetPreparsedData(device->handle.get(), &preparsed)) {
            (void)HidP_GetCaps(preparsed, &caps);
            if (device->scheme == ControlScheme::Generic) {
                device->generic_layout = generic_layout(preparsed);
                device->preparsed.reset(preparsed);
            } else {
                HidD_FreePreparsedData(preparsed);
            }
        }
        device->buffer.resize(std::max<USHORT>(caps.InputReportByteLength, 64));
        // The system keeps 32 reports for a reader by default, 32 ms of a 1000 Hz pad's, and drops the oldest past them: a
        // press among those would be lost. The most it keeps covers half a second.
        (void)HidD_SetNumInputBuffers(device->handle.get(), kInputReportsKept);
        device->output_length = std::max<USHORT>(caps.OutputReportByteLength, 2);
        device->bluetooth = device->link == ControllerLink::Bluetooth;
        device->read_event.reset(CreateEventW(nullptr, TRUE, FALSE, nullptr));
        device->write_event.reset(CreateEventW(nullptr, TRUE, FALSE, nullptr));
        if (device->simple != simple::Layout::None) {
            if (device->simple == simple::Layout::Sixaxis) init_sixaxis(*device);
            if (device->simple == simple::Layout::WiiUPro) init_wii_u_pro(*device);
            return device;
        }
        switch (device->scheme) {
        case ControlScheme::SwitchPro:
            init_switch_pro(*device);
            break;
        case ControlScheme::SwitchPro2:
            if (device->bluetooth) {
                std::cerr << "[controller] " << device->model_name << " over bluetooth is not a HID device on Windows; "
                             "connect it by USB\n";
            } else {
                init_switch2(*device);
            }
            break;
        case ControlScheme::PlayStation:
            device->ps_transport = ps::transport_of(device->vendor, device->bluetooth, caps.InputReportByteLength);
            if ((device->ps_transport == ps::Transport::Bluetooth) != device->bluetooth) use_playstation_transport(*device, device->ps_transport);
            init_playstation(*device);
            break;
        case ControlScheme::Generic:
            std::cerr << "[controller] generic " << device->model_name << ": "
                      << device->generic_layout.buttons << " buttons, axes"
                      << (device->generic_layout.axes[0].present ? " x" : "")
                      << (device->generic_layout.axes[1].present ? " y" : "")
                      << (device->generic_layout.axes[2].present ? " z" : "")
                      << (device->generic_layout.axes[3].present ? " rx" : "")
                      << (device->generic_layout.axes[4].present ? " ry" : "")
                      << (device->generic_layout.axes[5].present ? " rz" : "")
                      << (device->generic_layout.hat.present ? ", hat" : "") << '\n';
            break;
        default:
            break;
        }
        return device;
    }

    static const char* pair_name(const Device& device) noexcept {
        return device.scheme == ControlScheme::SwitchPro2 ? "Joy-Con 2 (L/R)" : "Joy-Con (L/R)";
    }

    void publish_device(Device& device) {
        const std::uint64_t now = steady_us();
        device.published = true;
        device.battery = {};
        device.last_report_us = 0;
        device.steam_clock = {};
        {
            AcquireSRWLockExclusive(&hub().lock);
            Published& published = hub().pads[device.slot];
            published = {};
            published.connected = true;
            published.state.connected = true;
            published.state.scheme = device.scheme;
            published.state.left = device.partner != nullptr ? device.partner->left : device.left;
            published.state.right = device.right;
            published.state.slot = static_cast<std::uint32_t>(device.slot);
            published.info.scheme = device.scheme;
            published.info.slot = static_cast<std::uint32_t>(device.slot);
            // A pair is Bluetooth when either half is.
            published.info.link = device.partner != nullptr && device.partner->link == ControllerLink::Bluetooth
                                      ? ControllerLink::Bluetooth
                                      : device.link;
            published.info.model = device.partner != nullptr ? pair_name(device) : device.model_name;
            published.info.note = device.needs_driver ? "needs WinUSB" : nullptr;
            const bool playstation = device.scheme == ControlScheme::PlayStation && device.simple == simple::Layout::None;
            published.info.sensors = !device.no_motion && (!playstation || device.ps_caps.sensors);
            published.info.gyro = published.info.sensors && simple::has_gyro(device.simple);
            published.info.touch = device.simple == simple::Layout::None && (!playstation || device.ps_caps.touchpad);
            published.info.icons = icon_model(device.scheme, device.simple, device.gamecube, device.ps_model);
            ReleaseSRWLockExclusive(&hub().lock);
        }
        controllers_changed();
        if (device.scheme == ControlScheme::Steam && device.simple == simple::Layout::None) {
            device.steam_settings_due_us = now;
            device.steam_configured = false;
        }
        std::cerr << "[controller] connected " << input::control_scheme_id(device.scheme) << ' '
                  << (device.partner != nullptr ? pair_name(device) : device.model_name)
                  << (device.bluetooth ? " bluetooth" : device.puck ? " wireless" : " usb") << '\n';
    }

    // Joy-Con halves pair (sw::pair_joycons): a pair publishes as one controller in its right half's slot; a half
    // without its partner publishes nothing. Then the status the Pair Joy-Con screen shows.
    void update_joycon_pairs() {
        std::vector<Device*> halves;
        for (auto& d : devices_) {
            if (d->joycon != sw::JoyConSide::None && !d->failed) halves.push_back(d.get());
        }
        const auto index_of = [&](const Device* d) {
            const auto it = std::find(halves.begin(), halves.end(), d);
            return it == halves.end() ? -1 : static_cast<int>(it - halves.begin());
        };
        std::vector<sw::JoyConHalf> state(halves.size());
        for (std::size_t i = 0; i < halves.size(); ++i) {
            state[i].side = halves[i]->joycon;
            state[i].partner = index_of(halves[i]->partner);
            state[i].shoulder = halves[i]->joycon_shoulder;
        }
        const bool screen = hub().joycon_pairing.load(std::memory_order_acquire);
        joycon_pairing_seen_ = screen;
        const sw::JoyConPairing pairing = sw::pair_joycons(state, screen);
        if (pairing.made) {
            ++joycon_paired_;
            std::cerr << "[controller] joy-con paired\n";
        }
        if (pairing.changed) {
            // Every half whose partner changed leaves its old pair, then the new pairs publish.
            for (std::size_t i = 0; i < halves.size(); ++i) {
                Device* now = state[i].partner >= 0 ? halves[static_cast<std::size_t>(state[i].partner)] : nullptr;
                if (now != halves[i]->partner) {
                    unpublish_device(*halves[i]);
                    halves[i]->partner = now;
                }
            }
            for (Device* half : halves) {
                if (half->joycon == sw::JoyConSide::Right && half->partner != nullptr && !half->published) {
                    publish_device(*half);
                }
            }
        }
        JoyConStatus status{};
        for (const Device* half : halves) {
            const bool left = half->joycon == sw::JoyConSide::Left;
            status.lefts = static_cast<std::uint8_t>(status.lefts + (left ? 1u : 0u));
            status.rights = static_cast<std::uint8_t>(status.rights + (left ? 0u : 1u));
            status.left_held = status.left_held || (left && half->joycon_shoulder);
            status.right_held = status.right_held || (!left && half->joycon_shoulder);
            status.pairs = static_cast<std::uint8_t>(status.pairs + (!left && half->partner != nullptr ? 1u : 0u));
            std::uint8_t& presses = left ? status.left_presses : status.right_presses;
            presses = static_cast<std::uint8_t>(presses + half->joycon_presses);
        }
        status.paired = joycon_paired_;
        AcquireSRWLockExclusive(&hub().lock);
        hub().joycon = status;
        ReleaseSRWLockExclusive(&hub().lock);
    }

    void unpublish_device(Device& device) {
        if (!device.published) return;
        device.published = false;
        stop_device_rumble(device);
        AcquireSRWLockExclusive(&hub().lock);
        hub().pads[device.slot] = {};
        ReleaseSRWLockExclusive(&hub().lock);
        controllers_changed();
        std::cerr << "[controller] disconnected " << input::control_scheme_id(device.scheme) << ' '
                  << device.model_name << '\n';
    }

    // Motor off on a device that goes away; its crash-stop entry retires first.
    void stop_device_rumble(Device& device) {
        if (device.slot < kMaxHidPads) {
            AcquireSRWLockExclusive(&hub().rumble_device_lock);
            hub().hid_rumble_handles[device.slot].store(nullptr);
            hub().ble_rumble_links[device.slot].store(nullptr);
            ReleaseSRWLockExclusive(&hub().rumble_device_lock);
        }
        if (device.rumble_on) {
            queue_rumble_off(device);  // never waited on (P-083)
            device.rumble_on = false;
        }
    }

    // A device leaving (P-083): its slot and its motor's crash-stop entry go now, its read is cancelled and its
    // motor-off report queued like any write. It stays open, off the pads, until its writes are out or stuck
    // (service_closing): the worker never waits on a device.
    void begin_close(std::unique_ptr<Device> owned) {
        Device& device = *owned;
        if (device.ble) device.ble->set_wake(nullptr, nullptr);
        stop_device_rumble(device);
        if (device.read_pending && !device.resume && !device.ble) CancelIoEx(device.handle.get(), &device.read_ov);
        if (device.slot < kMaxHidPads) {
            AcquireSRWLockExclusive(&hub().lock);
            hub().pads[device.slot] = {};
            ReleaseSRWLockExclusive(&hub().lock);
            controllers_changed();
        }
        if (device.published) {
            std::cerr << "[controller] disconnected " << input::control_scheme_id(device.scheme) << ' '
                      << device.model_name << '\n';
        }
        closing_.push_back(std::move(owned));
    }

    // The devices leaving: closed once their writes are out, or stuck past their limit and cancelled; `force`: now,
    // what is left cancelled.
    void service_closing(bool force) {
        for (auto it = closing_.begin(); it != closing_.end();) {
            Device& device = **it;
            device.post_ready = false;
            if (!force && !device.ble) {
                pump_output(device);
                if (device.post_pending || !device.outputs.empty()) {
                    ++it;
                    continue;
                }
            }
            device.outputs.clear();
            finish_post(device, true);
            if (device.read_pending && !device.resume && !device.ble) {
                DWORD done = 0;
                GetOverlappedResult(device.handle.get(), &device.read_ov, &done, TRUE);  // cancelled at begin_close
            }
            it = closing_.erase(it);
        }
    }

    // A completion at the port: the pad whose read or write it is. Pointers are compared, never read through: a
    // completion may come for a device already gone, or for a crash's synchronous motor-off report.
    void mark_ready(const OVERLAPPED* ov) {
        if (ov == nullptr) return;
        for (auto* list : {&devices_, &closing_}) {
            for (auto& device : *list) {
                if (ov == &device->read_ov) {
                    device->read_ready = true;
                    return;
                }
                if (ov == &device->post_ov) {
                    device->post_ready = true;
                    return;
                }
            }
        }
    }

    void issue_read(Device& device) {
        // The reports waiting are handled here, a burst of them at most (report_burst.h).
        device.read_pending = true;
        if (device.ble) {
            std::array<std::uint8_t, sw::kSwitch2ReportBytes> report{};
            const bool more = input::take_report_burst([&] {
                if (!device.ble->next_report(report)) return false;
                std::copy(report.begin(), report.end(), device.buffer.begin());
                handle_report(device, static_cast<DWORD>(report.size()));
                return true;
            });
            if (device.ble->lost()) {
                device.read_pending = false;
                device.failed = true;
                return;
            }
            if (!more) return;  // the next report wakes it (wake_ble_device)
        } else if (!input::take_report_burst([&] {
                       device.read_ov = OVERLAPPED{};
                       device.read_ov.hEvent = device.read_event.get();
                       ResetEvent(device.read_event.get());
                       DWORD got = 0;
                       if (ReadFile(device.handle.get(), device.buffer.data(), static_cast<DWORD>(device.buffer.size()), &got,
                                    &device.read_ov)) {
                           handle_report(device, got);
                           return true;
                       }
                       if (GetLastError() != ERROR_IO_PENDING) {
                           device.read_pending = false;
                           device.failed = true;
                       }
                       return false;
                   })) {
            return;
        }
        device.resume = true;
        PostQueuedCompletionStatus(port_, 0, kKeyIo, &device.read_ov);  // continue after the other completions waiting
    }

    // The pads whose reads or writes completed at the port since the last look. A completion may be stale (one taken
    // already where it was issued): the overlapped state is checked here.
    void service_io() {
        for (auto& entry : devices_) {
            Device& device = *entry;
            if (device.failed) continue;
            if (std::exchange(device.post_ready, false) && device.post_pending) pump_output(device);
            if (std::exchange(device.read_ready, false) && device.read_pending &&
                (device.ble || device.resume || HasOverlappedIoCompleted(&device.read_ov))) {
                complete_read(device);
            }
        }
    }

    void complete_read(Device& device) {
        device.read_pending = false;
        if (std::exchange(device.resume, false) || device.ble) {
            issue_read(device);
            return;
        }
        DWORD got = 0;
        if (!GetOverlappedResult(device.handle.get(), &device.read_ov, &got, FALSE)) {
            // Unplugged or the stack reset: dropped, then opened again if it is still listed.
            device.failed = true;
            return;
        }
        handle_report(device, got);
        issue_read(device);
    }

    // One command per kModeCommandGapUs: a Pro Controller drops one that follows another within a report or two.
    void ask_report_mode(Device& device, std::uint8_t report_id, std::size_t imu_count) {
        constexpr std::uint64_t kModeCommandGapUs = 30'000;
        const std::uint64_t now = steady_us();
        if (device.mode_watch.update(report_id, imu_count, !device.no_motion, now)) {
            device.mode_commands_left = 3u;
            if (!device.mode_lost_logged) {
                device.mode_lost_logged = true;
                std::cerr << "[controller] " << device.model_name << ": report mode or motion lost, asking again\n";
            }
        }
        if (device.mode_commands_left == 0u || now - device.mode_command_us < kModeCommandGapUs) return;
        const std::uint8_t vibration = rumble_output_disabled() ? 0 : 1;
        const std::array<std::pair<std::uint8_t, std::uint8_t>, 3> commands{{
            {sw::kSubcommandSetReportMode, sw::kReportFullState},
            {sw::kSubcommandEnableImu, std::uint8_t{1}},
            {sw::kSubcommandEnableVibration, vibration},
        }};
        const auto& [id, value] = commands[commands.size() - device.mode_commands_left];
        --device.mode_commands_left;
        device.mode_command_us = now;
        std::array<std::uint8_t, 128> report{};
        const std::size_t length = std::min<std::size_t>(device.output_length, report.size());
        const std::span<std::uint8_t> out(report.data(), length);
        const std::size_t built = sw::build_subcommand(device.packet++, id, std::span(&value, 1), out);
        if (device.vendor == sw::kNintendoVendorId && device.product == sw::kN64ProductId) {
            sw::silence_neutral_rumble(out);
        }
        (void)queue_output(device, report.data(), built, false, HidOutput::Plain);
    }

    // The [controller-motion] log line: after a shake starts (at most once a second), and every 10 s while the
    // controller moves, with the shake thresholds of the sensitivity set and the peaks seen. A log then shows
    // whether the controller's motion arrives and whether it starts shakes.
    static void log_motion(Device& device, std::uint64_t now, const sw::MotionSettings& motion) {
        const bool shook = device.motion_shakes != device.motion_shakes_logged;
        const bool due = now - device.motion_logged_us >= (shook ? 1'000'000ull : 10'000'000ull);
        if (!due || (!shook && device.motion_peak_g < 0.3f)) {
            return;
        }
        std::fprintf(stderr,
                     "[controller-motion] slot=%zu imu-reports=%llu shake=%s sensitivity=%u shakes=%u peak-g=%.2f "
                     "peak-rate=%.1f threshold-g=%.2f threshold-rate=%.1f\n",
                     device.slot, static_cast<unsigned long long>(device.imu_reports), motion.shake ? "on" : "off",
                     static_cast<unsigned>(motion.shake_sensitivity), device.motion_shakes, device.motion_peak_g,
                     device.motion_peak_rate, sw::SwitchMotion::shake_accel_threshold_g(motion.shake_sensitivity),
                     sw::SwitchMotion::shake_gyro_threshold(motion.shake_sensitivity));
        device.motion_logged_us = now;
        device.motion_shakes_logged = device.motion_shakes;
        device.motion_peak_g = 0.0f;
        device.motion_peak_rate = 0.0f;
    }

    // The battery a report names, published when it moves.
    static void note_battery(Device& device, input::PadBattery battery) noexcept {
        if (battery == device.battery || !device.published) return;
        device.battery = battery;
        AcquireSRWLockExclusive(&hub().lock);
        hub().pads[device.slot].info.battery = battery;
        ReleaseSRWLockExclusive(&hub().lock);
    }

    bool decode(Device& device, std::span<const std::uint8_t> report, sw::DecodedState& decoded) {
        if (device.simple != simple::Layout::None) {
            return simple::decode_report(device.simple, report, device.simple_state, decoded);
        }
        switch (device.scheme) {
        case ControlScheme::SwitchPro2:
            if (!sw::decode_switch2_report(report, device.switch2_imu, decoded)) return false;
            if (device.gamecube) sw::apply_gamecube_triggers(report, device.gamecube_zero, decoded);
            return true;
        case ControlScheme::PlayStation:
            // A path that does not name Bluetooth (another driver's, a bridge's) and a pad that sends Bluetooth's reports: the
            // reports say how it is connected, and what it is sent follows. Its sensors' limits are asked for again.
            if (device.ps_transport == ps::Transport::Usb && ps::is_bluetooth_report(device.ps_model, report)) {
                use_playstation_transport(device, ps::Transport::Bluetooth);
                std::cerr << "[controller] " << device.model_name << ": sends Bluetooth reports\n";
                if (device.published) {
                    AcquireSRWLockExclusive(&hub().lock);
                    hub().pads[device.slot].info.link = device.link;
                    ReleaseSRWLockExclusive(&hub().lock);
                    controllers_changed();
                }
                queue_playstation_features(device);
            }
            if (!ps::decode_report(device.ps_model, device.ps_transport, report, device.ps_cal, device.ps_clock, decoded,
                                   device.ps_caps)) {
                return false;
            }
            note_battery(device, ps::report_battery(device.ps_model, device.ps_transport, report));
            return true;
        case ControlScheme::Steam: {
            const bool classic = device.steam_model == sv::Model::Classic;
            if (classic && device.bluetooth) {
                if (!sv::decode_classic_ble_report(report, device.steam_classic, decoded)) return false;
                if (!device.published) publish_device(device);
                return true;
            }
            switch (classic ? sv::decode_classic_wireless_event(report) : sv::decode_wireless_event(report)) {
            case sv::WirelessEvent::Connected:
                if (!device.published) publish_device(device);
                return false;
            case sv::WirelessEvent::Disconnected:
                unpublish_device(device);
                device.steam_classic = {};
                return false;
            case sv::WirelessEvent::None:
                break;
            }
            const bool state = device.steam_model == sv::Model::Deck ? sv::decode_deck_report(report, decoded)
                               : classic ? sv::decode_classic_report(report, device.steam_classic, decoded)
                                         : sv::decode_report(report, device.steam_clock, decoded);
            if (!state) return false;
            if (!device.published) publish_device(device);  // a receiver's controller connected before the device opened
            return true;
        }
        case ControlScheme::Generic:
            return decode_generic(device, report, decoded);
        default:
            if (!sw::decode_pro_report(report, device.imu, decoded)) return false;
            note_battery(device, input::switch_battery(report));
            return true;
        }
    }

    void handle_report(Device& device, DWORD size) {
        const std::span<const std::uint8_t> report(device.buffer.data(), size);
        sw::DecodedState decoded{};
        if (!decode(device, report, decoded)) return;
        if (device.no_motion) decoded.imu_count = 0;
        if (device.scheme == ControlScheme::SwitchPro && device.simple == simple::Layout::None) {
            ask_report_mode(device, report[0], decoded.imu_count);
        }
        if (device.simple == simple::Layout::Sixaxis && !device.simple_started) {
            // Its first motor report also stops its lights blinking.
            device.simple_started = true;
            queue_simple_motor(device, 0u);
        }
        // A Joy-Con half keeps its state for its pair, which publishes in the right half's slot; the pointer and the
        // tilt follow the right half alone, a shake of either counts .
        Device* target = &device;
        bool pointing = true;
        sw::DecodedState moved = decoded;  // the motion this report carries (a Joy-Con half's own)
        if (device.joycon != sw::JoyConSide::None) {
            const bool left = device.joycon == sw::JoyConSide::Left;
            // A Joy-Con 2's sensors read the same way up on either side.
            if (!left && device.scheme == ControlScheme::SwitchPro) sw::turn_right_joycon_imu(decoded);
            device.joycon_state = decoded;
            const bool held =
                (decoded.buttons & input::pad::bit(left ? input::pad::kLeftShoulderBit : input::pad::kRightShoulderBit)) != 0u;
            // Pairs change by the shoulders only on the Pair Joy-Con screen; its status follows every press and
            // shoulder, so the screen opens on what is held and counted now.
            const bool screen = hub().joycon_pairing.load(std::memory_order_acquire);
            const bool shoulder_changed = held != device.joycon_shoulder;
            const bool pressed = (decoded.buttons & ~device.joycon_buttons) != 0u;
            device.joycon_shoulder = held;
            device.joycon_buttons = decoded.buttons;
            device.joycon_presses = static_cast<std::uint8_t>(device.joycon_presses + (pressed ? 1u : 0u));
            if (screen != joycon_pairing_seen_ || shoulder_changed || pressed) {
                update_joycon_pairs();
            }
            if (device.partner == nullptr) return;
            Device& right = left ? *device.partner : device;
            const Device& left_half = left ? device : *device.partner;
            moved = decoded;
            // The pair's state is the right half's motion (combine_joycons); each half's own feeds its shakes.
            decoded = sw::combine_joycons(left_half.joycon_state, right.joycon_state);
            target = &right;
            pointing = !left;
        }
        refresh_config();
        const input::SchemeTuning& tuning = config_.tune(device.scheme);
        const std::uint64_t now = steady_us();
        float dt_report = device.last_report_us != 0
                              ? static_cast<float>(now - device.last_report_us) * 1e-6f : 0.0f;
        dt_report = std::clamp(dt_report, 0.0f, 0.05f);
        device.last_report_us = now;
        if (device.scheme == ControlScheme::PlayStation && device.simple == simple::Layout::None) {
            if (device.ps_transport == ps::Transport::Usb || report[0] != ps::kReportState) {
                schedule_light_bar(device, now);
            } else if (device.ps_mode_attempts < kPlayStationModeAttempts && now >= device.ps_mode_next_us) {
                ++device.ps_mode_attempts;
                device.ps_mode_next_us = now + 1'000'000;
                queue_playstation_features(device);
            }
        }
        float gyro_x = 0.0f, gyro_y = 0.0f;
        bool shake_started = false;
        sw::MotionSettings motion{};
        motion.shake = tuning.motion_shake != input::MotionShake::Off;
        motion.shake_sensitivity = tuning.shake_sensitivity;
        motion.gyro_pointer = tuning.gyro_pointer && pointing;
        motion.gyro_sensitivity = tuning.gyro_sensitivity;
        std::copy_n(sw::pad_sample_from(decoded, target->scheme, target->partner != nullptr ? target->partner->left : target->left,
                                        target->right, 0.0f, 0.0f).axes.begin(), 4, motion.sticks.begin());
        for (std::size_t i = 0; i < moved.imu_count; ++i) {
            // Switch Pro: three samples 5 ms apart; the others one per report,
            // timed by the controller's clock where it has one.
            const bool pro = device.scheme == ControlScheme::SwitchPro;
            const float dt = pro ? 0.005f : moved.imu_dt > 0.0f ? moved.imu_dt : dt_report;
            const std::uint64_t t = pro ? now - static_cast<std::uint64_t>((moved.imu_count - 1u - i) * 5000u) : now;
            const sw::SwitchMotion::Output out = device.motion.feed(moved.imu[i], dt, t, motion);
            shake_started |= out.shake_started;
            const sw::ImuSample& s = moved.imu[i];
            const float g = std::sqrt(s.accel[0] * s.accel[0] + s.accel[1] * s.accel[1] + s.accel[2] * s.accel[2]);
            const float rate = std::sqrt(s.gyro[0] * s.gyro[0] + s.gyro[1] * s.gyro[1] + s.gyro[2] * s.gyro[2]);
            if (std::isfinite(g) && std::isfinite(rate)) {
                device.motion_peak_g = std::max(device.motion_peak_g, std::fabs(g - 1.0f));
                device.motion_peak_rate = std::max(device.motion_peak_rate, rate);
            }
            device.motion_shakes += out.shake_started ? 1u : 0u;
            gyro_x += out.pointer_x;
            gyro_y += out.pointer_y;
        }
        if (moved.imu_count != 0u) {
            ++device.imu_reports;
        }
        float touch_dx = 0.0f, touch_dy = 0.0f;
        if (decoded.touch_surface) {
            if (decoded.touch_down && device.touch_down) {
                touch_dx = decoded.touch_x - device.touch_x;
                touch_dy = decoded.touch_y - device.touch_y;
            }
            device.touch_down = decoded.touch_down;
            device.touch_x = decoded.touch_x;
            device.touch_y = decoded.touch_y;
        }
        log_motion(device, now, motion);
        AcquireSRWLockExclusive(&hub().lock);
        Published& published = hub().pads[target->slot];
        published.connected = true;
        HidPadState& state = published.state;
        state.connected = true;
        state.reported = true;
        state.scheme = target->scheme;
        keep_hid_report(state, decoded);
        state.left = target->partner != nullptr ? target->partner->left : target->left;
        state.right = target->right;
        if (shake_started) state.shake_until_us = now + sw::SwitchMotion::kShakeHoldUs;
        if (pointing) {
            state.gyro_x = std::clamp(state.gyro_x + gyro_x, -4.0f, 4.0f);
            state.gyro_y = std::clamp(state.gyro_y + gyro_y, -4.0f, 4.0f);
            state.imu_live = decoded.imu_count != 0u;
            state.gyro_missing = !simple::has_gyro(device.simple);
            state.gyro_rest_windows = device.motion.rest_windows();
            state.gravity = device.motion.gravity();
            state.gravity_valid = device.motion.gravity_ready();
        }
        if (moved.imu_count != 0u) {
            state.imu_sampled = true;
            state.imu_sample = moved.imu[moved.imu_count - 1u];
        }
        state.touch_x = decoded.touch_x;
        state.touch_y = decoded.touch_y;
        state.touch_live = decoded.touch_surface;
        state.touch_down = decoded.touch_surface && decoded.touch_down;
        state.touch_dx = std::clamp(state.touch_dx + touch_dx, -2.0f, 2.0f);
        state.touch_dy = std::clamp(state.touch_dy + touch_dy, -2.0f, 2.0f);
        state.slot = static_cast<std::uint32_t>(target->slot);
        ReleaseSRWLockExclusive(&hub().lock);
    }

    // Vibration: applies the game's published motor state (rumble::motor_should_run) to the controller in use
    // and turns every other motor off. Runs after every wake: a device report, a publication, the setup thread's
    // devices, a sent report or the motor timer.
    void service_rumble() {
        Hub& h = hub();
        AcquireSRWLockShared(&h.rumble_lock);
        const RumbleRequest requests[4] = {h.rumble_request, h.co_star_rumble_request, h.seat_rumble_request[0],
                                           h.seat_rumble_request[1]};
        const std::uint64_t published[4] = {h.rumble_published_us, h.co_star_rumble_published_us,
                                            h.seat_rumble_published_us[0], h.seat_rumble_published_us[1]};
        ReleaseSRWLockShared(&h.rumble_lock);
        const std::uint64_t now = steady_us();
        const bool output = !rumble_output_disabled() && !h.rumble_shutdown.load(std::memory_order_acquire);
        // Each player's motor through the gate (a stale, unfocused or paused one stops), then each controller at its
        // own player's level: player 1's controller, and in co-star mode player 2's (rumble_route.h).
        PlayerMotor players[4];
        for (std::size_t p = 0; p < 4u; ++p) {
            input::rumble::GateInputs gate{};
            gate.game_motor_on = requests[p].level != 0u;
            gate.now_us = now;
            gate.published_us = published[p];
            gate.focused = requests[p].focused;
            gate.paused = requests[p].paused;
            gate.strength = requests[p].strength;
            const bool run = output && published[p] != 0u && input::rumble::motor_should_run(gate);
            players[p] = {requests[p].target, run ? requests[p].level : std::uint8_t{0}, requests[p].strength};
            if (run) {
                players[p].low = requests[p].low;
                players[p].high = requests[p].high;
                players[p].low_hz = requests[p].low_hz;
                players[p].high_hz = requests[p].high_hz;
            }
        }
        // XInput motors hold their speed: one call per change. A call that
        // fails (no controller in that slot) is not repeated until the
        // wanted state changes, since XInput calls on empty slots are slow.
        std::array<MotorRun, XUSER_MAX_COUNT> want{};
        for (DWORD slot = 0; slot < XUSER_MAX_COUNT; ++slot) want[slot] = xinput_slot_run(players, slot);
        if (want != xinput_want_) {
            xinput_want_ = want;
            for (DWORD slot = 0; slot < XUSER_MAX_COUNT; ++slot) {
                const std::uint8_t bit = static_cast<std::uint8_t>(1u << slot);
                if (want[slot].level != 0u) {
                    const input::rumble::XInputMotors speeds = input::rumble::split_motor_speeds(
                        want[slot].level, want[slot].low, want[slot].high, want[slot].strength);
                    XINPUT_VIBRATION vibration{};
                    vibration.wLeftMotorSpeed = speeds.left;
                    vibration.wRightMotorSpeed = speeds.right;
                    // Marked before the call: stop_all_rumble may run at any time.
                    h.xinput_rumbling.fetch_or(bit, std::memory_order_acq_rel);
                    if (XInputSetState(slot, &vibration) == ERROR_SUCCESS) {
                        xinput_on_ |= bit;
                    } else {
                        h.xinput_rumbling.fetch_and(static_cast<std::uint8_t>(~bit), std::memory_order_acq_rel);
                    }
                } else if ((xinput_on_ & bit) != 0u) {
                    XINPUT_VIBRATION off{};
                    (void)XInputSetState(slot, &off);
                    xinput_on_ = static_cast<std::uint8_t>(xinput_on_ & ~bit);
                    h.xinput_rumbling.fetch_and(static_cast<std::uint8_t>(~bit), std::memory_order_acq_rel);
                }
            }
        }
        DWORD timer_ms = xinput_on_ != 0u ? 25u : 0u;
        for (auto& device : devices_) {
            // A Joy-Con pair is its right half's slot; its left half rumbles with it.
            const std::size_t slot = device->joycon == sw::JoyConSide::Left && device->partner != nullptr
                                         ? device->partner->slot
                                         : device->slot;
            const MotorRun run = hid_device_run(players, {device->scheme, static_cast<std::uint32_t>(slot)});
            device->split = run;
            if (service_hid_rumble(*device, run.level, run.level != 0u ? run.strength : requests[0].strength, now)) {
                // CT5: a change waiting for its gap is looked at again in 5 ms, not at the next 25 ms refresh.
                const DWORD period = device->rumble_waiting                            ? 5u
                                     : device->scheme == ControlScheme::SwitchPro2 ? 10u
                                                                                   : 25u;
                timer_ms = timer_ms == 0u ? period : std::min(timer_ms, period);
            }
        }
        rumble_timer_ms_ = timer_ms;
    }

    bool service_hid_rumble(Device& device, std::uint8_t level, std::uint8_t strength, std::uint64_t now) {
        resend_lost_stop(device);
        const bool runs = service_scheme_rumble(device, level, strength, now);
        // A stop refused at once is looked at again with the timer.
        return runs || (device.outputs.motor_lost() && !device.failed);
    }

    bool service_scheme_rumble(Device& device, std::uint8_t level, std::uint8_t strength, std::uint64_t now) {
        if (device.simple != simple::Layout::None) return service_simple_rumble(device, level, strength, now);
        switch (device.scheme) {
        case ControlScheme::PlayStation: return service_playstation_rumble(device, level, strength, now);
        case ControlScheme::Steam: return service_steam_rumble(device, level, strength, now);
        case ControlScheme::Generic: return false;  // no standard HID motor report
        default: return service_switch_rumble(device, level, strength, now);
        }
    }

    // Registers the handle for the crash-time stop while a motor may run.
    void arm_crash_stop(Device& device, std::size_t length, OffKind kind) {
        Hub& h = hub();
        h.hid_rumble_lengths[device.slot].store(static_cast<std::uint16_t>(length), std::memory_order_release);
        h.hid_rumble_off[device.slot].store(static_cast<std::uint8_t>(kind), std::memory_order_release);
        h.hid_rumble_handles[device.slot].store(device.handle.get(), std::memory_order_release);
    }

    // A motor report that did not fit its handle: the motor is as it was, and nothing is left for a crash to stop.
    bool motor_refused(Device& device) {
        device.rumble_on = false;
        hub().hid_rumble_handles[device.slot].store(nullptr, std::memory_order_release);
        return false;
    }

    bool queue_simple_motor(Device& device, std::uint16_t speed) {
        std::array<std::uint8_t, kLargestOutputReport> report{};
        const std::size_t built = simple::build_motor_report(device.simple, speed, report);
        if (built == 0u || built > device.output_length || device.output_length > report.size()) return false;
        return queue_output(device, report.data(), device.output_length, false, HidOutput::Motor);
    }

    // The pads of simple_pads.h run a motor until told otherwise; a held rumble is repeated now and then.
    bool service_simple_rumble(Device& device, std::uint8_t level, std::uint8_t strength, std::uint64_t now) {
        if (device.failed) level = 0u;
        const std::uint16_t speed = input::rumble::xinput_motor_speeds(level, strength).right;
        const bool want = speed != 0u;
        if (!want && !device.rumble_on) return false;
        const bool changed = want != device.rumble_on || (want && speed != device.rumble_value);
        const std::uint64_t since = now - device.rumble_sent_us;
        if (!changed && since < kPlayStationRumbleRefreshUs) return true;
        if (device.rumble_sent_us != 0u && since < kPlayStationRumbleGapUs) return true;
        if (want) arm_crash_stop(device, device.output_length, off_kind_of(device));
        if (!queue_simple_motor(device, speed)) return motor_refused(device);
        device.rumble_sent_us = now;
        device.rumble_on = want;
        device.rumble_value = speed;
        if (!want) hub().hid_rumble_handles[device.slot].store(nullptr, std::memory_order_release);
        return want;
    }

    // One Switch controller; true while its motor runs or a change waits for
    // the write gap (the worker keeps its timer).
    bool service_switch_rumble(Device& device, std::uint8_t level, std::uint8_t strength, std::uint64_t now) {
        const bool pro2 = device.scheme == ControlScheme::SwitchPro2;
        if (device.failed || (pro2 && device.bluetooth && !device.ble)) level = 0u;
        const bool want = level != 0u;
        if (!want && !device.rumble_on) return false;
        const bool changed = want != device.rumble_on ||
                             (want && (level != device.rumble_level || strength != device.rumble_strength ||
                                       !(device.split == device.split_sent)));
        const std::uint64_t since = now - device.rumble_sent_us;
        if (!changed && since < (pro2 ? kSwitch2RumbleRefreshUs : kSwitchRumbleRefreshUs)) return true;
        // CT5: a stop or a rise (the motor starting, or stronger) goes at once, one Pro Controller report interval
        // after the last write at the least; any other change (weaker, another strength) and the repeats keep the 30 ms
        // gap. The gap held stops too: short pulses were stretched or merged and a stop lagged 30 to 55 ms.
        const bool urgent = !want || !device.rumble_on || level > device.rumble_level;
        const std::uint64_t gap = urgent ? kSwitchRumbleUrgentGapUs : kSwitchRumbleGapUs;
        device.rumble_waiting = !pro2 && device.rumble_sent_us != 0u && since < gap;
        if (device.rumble_waiting) return true;
        if (device.ble) {
            const std::uint8_t sequence = device.rumble_sequence++;
            const auto value = ble::motor_value(sequence, level, strength);
            if (device.slot < kMaxHidPads) {
                // CT4: the crash-time stop knows this link while its motor may run.
                Hub& h = hub();
                h.ble_rumble_sequence[device.slot].store(sequence, std::memory_order_release);
                if (want) {
                    h.ble_rumble_links[device.slot].store(device.ble.get(), std::memory_order_release);
                }
            }
            device.ble->send_motor(value);
            if (!want && device.slot < kMaxHidPads) {
                AcquireSRWLockExclusive(&hub().rumble_device_lock);
                hub().ble_rumble_links[device.slot].store(nullptr);
                ReleaseSRWLockExclusive(&hub().rumble_device_lock);
            }
            device.rumble_sent_us = now;
            device.rumble_on = want;
            device.rumble_level = level;
            device.rumble_strength = strength;
            return want;
        }
        if (!device.write_event) device.write_event.reset(CreateEventW(nullptr, TRUE, FALSE, nullptr));
        std::array<std::uint8_t, 128> report{};
        const std::size_t length = std::min<std::size_t>(device.output_length, report.size());
        const std::span<std::uint8_t> out(report.data(), length);
        const std::size_t built =
            device.gamecube ? input::rumble::build_gamecube_rumble_report(device.rumble_sequence++, level, strength,
                                                                          device.gamecube_error, out)
            : pro2 && device.joycon != sw::JoyConSide::None
                ? input::rumble::build_joycon2_rumble_report(device.rumble_sequence++, level, strength, out)
            : pro2 ? input::rumble::build_switch2_rumble_report(device.rumble_sequence++, level, strength, out)
                 : input::rumble::build_switch_pro_rumble_report(
                       device.packet++,
                       want && (device.split.low != 0u || device.split.high != 0u)
                           ? input::rumble::switch_pro_split_rumble(device.split.low, device.split.high,
                                                                    device.split.low_hz, device.split.high_hz, strength)
                           : input::rumble::switch_pro_motor_rumble(level, strength),
                       out);
        if (built == 0u) {
            device.rumble_on = false;
            return false;
        }
        if (want) arm_crash_stop(device, length, off_kind_of(device));
        if (!queue_output(device, report.data(), built, false, HidOutput::Motor)) return motor_refused(device);
        device.rumble_sent_us = now;
        device.rumble_on = want;
        device.rumble_level = level;
        device.rumble_strength = strength;
        device.split_sent = device.split;
        if (!want && device.slot < kMaxHidPads) {
            hub().hid_rumble_handles[device.slot].store(nullptr, std::memory_order_release);
        }
        return want;
    }

    // PlayStation controllers keep a motor running until told otherwise; a held
    // rumble is repeated now and then, and changes are spaced for Bluetooth.
    bool service_playstation_rumble(Device& device, std::uint8_t level, std::uint8_t strength, std::uint64_t now) {
        if (device.failed) level = 0u;
        const input::rumble::XInputMotors speeds =
            level == 0u ? input::rumble::XInputMotors{}
                        : input::rumble::split_motor_speeds(level, device.split.low, device.split.high, strength);
        const PlayStationMotors motors{static_cast<std::uint8_t>(speeds.left >> 8),
                                       static_cast<std::uint8_t>(speeds.right >> 8)};
        const std::uint8_t motor = motors.right;
        const bool want = motor != 0u || motors.left != 0u;
        if (!want && !device.rumble_on) return false;
        // The light motor's speed stands for both: the heavy one follows from the same level and strength.
        const bool changed = want != device.rumble_on ||
                             (want && (motor != device.rumble_value || motors.left != device.ps_rumble_left));
        const std::uint64_t since = now - device.rumble_sent_us;
        if (!changed && since < kPlayStationRumbleRefreshUs) return true;
        if (device.rumble_sent_us != 0u && since < kPlayStationRumbleGapUs) return true;
        if (!device.ps_caps.effects || !device.ps_caps.vibration) return false;
        ps::Effects effects;
        effects.rumble_left = motors.left;
        effects.rumble_right = motor;
        effects.apply_rumble = true;
        // A licensed pad takes both or neither.
        if (!device.ps_caps.official && device.ps_caps.lightbar) {
            effects.led = device.ps_led_shown;
            effects.apply_led = true;
        }
        effects.full_range_rumble = device.ps_full_range_rumble;
        if (want) arm_crash_stop(device, device.output_length, off_kind_of(device));
        if (!queue_playstation(device, effects, HidOutput::Motor)) return motor_refused(device);
        device.rumble_sent_us = now;
        device.rumble_on = want;
        device.rumble_value = motor;
        device.ps_rumble_left = motors.left;
        if (!want) hub().hid_rumble_handles[device.slot].store(nullptr, std::memory_order_release);
        return want;
    }

    // The 2026 Steam Controller stops its motors about 50 ms after the last report, so a held rumble is repeated at
    // sv::kRumbleRepeatMs; the Deck's run until told otherwise (repeated now and then, as PlayStation's); the 2015
    // one pulses its pads' haptics for sv::kClassicPulseUs, repeated at sv::kClassicHapticRepeatMs. All on the light
    // (high-frequency) side.
    bool service_steam_rumble(Device& device, std::uint8_t level, std::uint8_t strength, std::uint64_t now) {
        if (device.failed || !device.published) level = 0u;
        const std::uint16_t speed = input::rumble::xinput_motor_speeds(level, strength).right;
        const bool want = speed != 0u;
        if (!want && !device.rumble_on) return false;
        const bool changed = want != device.rumble_on || (want && speed != device.rumble_value);
        const std::uint64_t since = now - device.rumble_sent_us;
        const std::uint64_t repeat = device.steam_model == sv::Model::Deck      ? kPlayStationRumbleRefreshUs
                                     : device.steam_model == sv::Model::Classic ? sv::kClassicHapticRepeatMs * 1000ull
                                                                                : sv::kRumbleRepeatMs * 1000ull;
        if (!changed && since < repeat) return true;
        if (device.rumble_sent_us != 0u && since < kSteamRumbleGapUs) return true;
        if (device.steam_model == sv::Model::Classic) {
            // No motor: while it runs, both pads pulse for longer the stronger it is; off, the pulses end.
            if (want) {
                std::array<std::uint8_t, sv::kValveFeatureBytes> report{};
                const std::uint16_t on_us = static_cast<std::uint16_t>(
                    300u + static_cast<std::uint32_t>(speed) * (sv::kClassicPulsePeriodUs - 1300u) / 65535u);
                for (std::uint8_t pad = 0; pad < 2; ++pad) {
                    queue_valve_feature(device, report, sv::build_classic_haptic_report(pad, on_us, report), true, pad == 0);
                }
            }
        } else if (device.steam_model == sv::Model::Deck) {
            std::array<std::uint8_t, sv::kValveFeatureBytes> report{};
            if (want) arm_crash_stop(device, report.size(), OffKind::SteamDeck);
            if (!queue_output(device, report.data(), sv::build_deck_rumble_report(0, speed, report), true, HidOutput::Motor)) {
                return motor_refused(device);
            }
        } else {
            std::array<std::uint8_t, kLargestOutputReport> report{};
            const std::size_t built = sv::build_rumble_report(0, speed, report);
            if (want) arm_crash_stop(device, device.output_length, OffKind::Steam);
            if (!queue_output(device, report.data(), built, false, HidOutput::Motor)) return motor_refused(device);
        }
        device.rumble_sent_us = now;
        device.rumble_on = want;
        device.rumble_value = speed;
        if (!want) hub().hid_rumble_handles[device.slot].store(nullptr, std::memory_order_release);
        return want;
    }

    // Deferred device writes: the PlayStation light bar and the Steam
    // Controller's settings refresh.
    void service_device_timers() {
        const std::uint64_t now = steady_us();
        std::uint64_t soonest = 0;
        const auto consider = [&soonest](std::uint64_t due) {
            if (soonest == 0u || due < soonest) soonest = due;
        };
        for (auto& device : devices_) {
            if (device->failed) continue;
            if (device->ps_led_due_us != 0u) {
                if (now >= device->ps_led_due_us) send_light_bar(*device);
                else consider(device->ps_led_due_us);
            } else if (device->scheme == ControlScheme::PlayStation) {
                if (const std::uint64_t again = refresh_light_bar(*device, now); again != 0u) consider(again);
            }
            if (device->scheme == ControlScheme::Steam && device->published && device->steam_settings_due_us != 0u) {
                if (now >= device->steam_settings_due_us) send_steam_settings(*device, now);
                consider(device->steam_settings_due_us);
            }
        }
        // A leaving device's write stuck past its limit is cancelled at its time (service_closing).
        for (const auto& device : closing_) {
            if (device->post_pending) consider(device->post_started_us + device->post_limit_us);
        }
        timer_due_us_ = soonest;
    }

    DWORD wait_timeout_ms() const {
        DWORD timeout = rumble_timer_ms_;
        if (timer_due_us_ != 0u) {
            const std::uint64_t now = steady_us();
            const DWORD until = timer_due_us_ > now ? static_cast<DWORD>((timer_due_us_ - now + 999u) / 1000u) : 1u;
            timeout = timeout == 0u ? until : std::min(timeout, until);
        }
        return timeout != 0u ? timeout : INFINITE;
    }

    void stop_xinput_rumble() {
        for (DWORD slot = 0; slot < XUSER_MAX_COUNT; ++slot) {
            const std::uint8_t bit = static_cast<std::uint8_t>(1u << slot);
            if ((xinput_on_ & bit) == 0u) continue;
            XINPUT_VIBRATION off{};
            (void)XInputSetState(slot, &off);
            hub().xinput_rumbling.fetch_and(static_cast<std::uint8_t>(~bit), std::memory_order_acq_rel);
        }
        xinput_on_ = 0u;
        xinput_want_ = {};
    }

public:
    HANDLE rescan_handle_ = nullptr;

private:
    // Switch output pacing: SDL's hidapi drivers space Pro Controller writes at
    // least ~30 ms apart (faster writes can drop a Bluetooth link) and repeat a
    // held rumble so it does not fade; the Pro Controller 2 takes a fresh motor
    // packet every 12 ms.
    static constexpr std::uint64_t kSwitchRumbleGapUs = 30'000;
    // CT5: a stop or a rise waits only for the Pro Controller's own report interval (15 ms, its full-mode rate): the
    // link takes one write a report.
    static constexpr std::uint64_t kSwitchRumbleUrgentGapUs = 15'000;
    static constexpr std::uint64_t kSwitchRumbleRefreshUs = 40'000;
    static constexpr std::uint64_t kSwitch2RumbleRefreshUs = 12'000;
    // PlayStation: Bluetooth reports take one write per 4 ms interval at most;
    // the motor value persists, so the repeat only guards against a lost write.
    static constexpr std::uint64_t kPlayStationRumbleGapUs = 16'000;
    static constexpr std::uint64_t kPlayStationRumbleRefreshUs = 250'000;
    static constexpr std::uint64_t kSteamRumbleGapUs = 10'000;
    static constexpr unsigned kPlayStationModeAttempts = 5;

    static constexpr DWORD kGripProbeMs = 2000;
    static constexpr std::array<std::uint64_t, 3> kReopenPausesUs{100'000, 1'000'000, 5'000'000};
    static constexpr std::uint64_t kReadWellUs = 5'000'000;
    static constexpr std::uint64_t kExitDrainUs = 100'000;
    static constexpr ULONG kInputReportsKept = 512;

    std::vector<std::unique_ptr<Device>> devices_;
    std::vector<std::unique_ptr<Device>> closing_;  // leaving: open until their writes are out (begin_close)
    // The setup thread and what it hands over (under setup_lock_): devices ready to read, the paths of the last scan,
    // and every path open here or handed over.
    std::thread setup_;
    HANDLE port_ = nullptr;  // hub().port: every pad's completions, the setup thread's hand-overs, the game's vibration
    SRWLOCK setup_lock_ = SRWLOCK_INIT;
    std::vector<std::unique_ptr<Device>> setup_ready_;
    std::vector<std::wstring> setup_seen_;
    bool setup_seen_fresh_ = false;
    std::vector<std::wstring> open_paths_;
    struct ReadFailure {
        std::wstring path;
        std::uint32_t times = 0;
        std::uint64_t again_us = 0;  // not opened before this
    };
    std::vector<ReadFailure> read_failures_;
    input::ControlsConfig config_ = input::default_controls_config();
    std::uint64_t config_generation_ = 0;
    DWORD rumble_timer_ms_ = 0;
    // Joy-Con: the Pair Joy-Con screen as the pairs last saw it, and the pairs made.
    bool joycon_pairing_seen_ = false;
    std::uint32_t joycon_paired_ = 0;
    std::uint64_t timer_due_us_ = 0;
    std::uint8_t xinput_on_ = 0;        // XInput motors this worker turned on
    std::array<MotorRun, XUSER_MAX_COUNT> xinput_want_{};  // each slot's motors as last set
};

}  // namespace

void ensure_controller_hid_started() noexcept {
    Hub& h = hub();
    if (h.started.load(std::memory_order_acquire)) return;
    const std::lock_guard<std::mutex> lock(h.lifecycle);
    if (h.started.load(std::memory_order_relaxed)) return;
    try {
        h.stop_event.reset(CreateEventW(nullptr, TRUE, FALSE, nullptr));
        h.rescan_event.reset(CreateEventW(nullptr, FALSE, FALSE, nullptr));
        // Created once and never replaced: publish_rumble_request posts to it from the game thread.
        if (!h.port) h.port.reset(CreateIoCompletionPort(INVALID_HANDLE_VALUE, nullptr, 0, 1));
        if (h.stop_event.get() == nullptr || h.rescan_event.get() == nullptr || h.port.get() == nullptr) {
            return;
        }
        CM_NOTIFY_FILTER filter{};
        filter.cbSize = sizeof(filter);
        filter.FilterType = CM_NOTIFY_FILTER_TYPE_DEVICEINTERFACE;
        HidD_GetHidGuid(&filter.u.DeviceInterface.ClassGuid);
        if (::galaxy::win::cm_register_notification(&filter, h.rescan_event.get(), on_device_change, &h.notification) !=
            CR_SUCCESS) {
            h.notification = nullptr;
        }
        HANDLE stop = h.stop_event.get();
        HANDLE rescan = h.rescan_event.get();
        HANDLE port = h.port.get();
        h.worker = std::thread([stop, rescan, port] {
            (void)::galaxy::host::set_thread_stack_guarantee();  // ST4: room left for a stack overflow's report
            ::galaxy::win::set_thread_description(GetCurrentThread(), L"nebula-controller-hid");
            Worker worker;
            worker.rescan_handle_ = rescan;
            worker.run(stop, rescan, port);
        });
        h.started.store(true, std::memory_order_release);
    } catch (...) {
    }
}

std::size_t read_hid_pads(std::vector<HidPadState>& out, HidRead how) noexcept {
    Hub& h = hub();
    out.clear();
    if (!h.started.load(std::memory_order_acquire)) return 0;
    const bool looks = how == HidRead::Look;
    out.reserve(kMaxHidPads);  // nothing is allocated under the lock the worker takes for every report
    if (looks) AcquireSRWLockShared(&h.lock); else AcquireSRWLockExclusive(&h.lock);
    for (Published& published : h.pads) {
        if (published.connected && published.state.reported) out.push_back(read_hid_pad(published.state, how));
    }
    if (looks) ReleaseSRWLockShared(&h.lock); else ReleaseSRWLockExclusive(&h.lock);
    return out.size();
}

void detail::set_only_hid_pad_for_tests(void* reader) noexcept {
    hub().only_pad.store(reader, std::memory_order_release);
}

std::uint64_t controller_hid_now_us() noexcept {
    return steady_us();
}

bool hidden_test_session() noexcept {
    return ::galaxy::launch_args().started_hidden;
}

bool rumble_output_disabled() noexcept {
    // Test sessions (hidden window) never drive a motor.
    return hidden_test_session();
}

std::vector<std::wstring> hid_interface_paths(std::uint16_t vendor, std::span<const std::uint16_t> products) {
    std::vector<std::wstring> found;
    try {
        wchar_t vendor_text[8];
        std::swprintf(vendor_text, std::size(vendor_text), L"%04x", vendor);
        for_each_hid_interface([&](const std::wstring& path, HDEVINFO, SP_DEVINFO_DATA&) {
            if (!contains_ci(path, vendor_text)) return;
            const std::optional<HIDD_ATTRIBUTES> attributes = hid_attributes(path);
            if (attributes && attributes->VendorID == vendor &&
                std::find(products.begin(), products.end(), attributes->ProductID) != products.end()) {
                found.push_back(path);
            }
        });
    } catch (...) {
    }
    return found;
}

namespace {
void publish_player_rumble(const RumbleRequest& request, RumbleRequest Hub::* slot, std::uint64_t Hub::* stamp) noexcept {
    Hub& h = hub();
    const std::uint64_t now = steady_us();
    AcquireSRWLockExclusive(&h.rumble_lock);
    const RumbleRequest previous = h.*slot;
    h.*slot = request;
    h.*stamp = now;
    ReleaseSRWLockExclusive(&h.rumble_lock);
    const bool changed = previous.level != request.level || previous.strength != request.strength ||
                         previous.low != request.low || previous.high != request.high ||
                         previous.low_hz != request.low_hz || previous.high_hz != request.high_hz ||
                         !(previous.target == request.target) || previous.focused != request.focused ||
                         previous.paused != request.paused;
    if (changed && h.started.load(std::memory_order_acquire) && h.port &&
        !h.rumble_posted.exchange(true, std::memory_order_acq_rel) &&
        !PostQueuedCompletionStatus(h.port.get(), 0, kKeyRumble, nullptr)) {
        h.rumble_posted.store(false, std::memory_order_release);
    }
}
}  // namespace

void publish_rumble_request(const RumbleRequest& request) noexcept {
    publish_player_rumble(request, &Hub::rumble_request, &Hub::rumble_published_us);
}

void publish_seat_rumble_request(std::uint32_t player, const RumbleRequest& request) noexcept {
    if (player < 2u || player > 3u) return;
    Hub& h = hub();
    const std::uint64_t now = steady_us();
    AcquireSRWLockExclusive(&h.rumble_lock);
    const RumbleRequest previous = h.seat_rumble_request[player - 2u];
    h.seat_rumble_request[player - 2u] = request;
    h.seat_rumble_published_us[player - 2u] = now;
    ReleaseSRWLockExclusive(&h.rumble_lock);
    if ((previous.level != request.level || !(previous.target == request.target)) &&
        h.started.load(std::memory_order_acquire) && h.port &&
        !h.rumble_posted.exchange(true, std::memory_order_acq_rel) &&
        !PostQueuedCompletionStatus(h.port.get(), 0, kKeyRumble, nullptr)) {
        h.rumble_posted.store(false, std::memory_order_release);
    }
}

void publish_co_star_rumble_request(const RumbleRequest& request) noexcept {
    publish_player_rumble(request, &Hub::co_star_rumble_request, &Hub::co_star_rumble_published_us);
}

void stop_all_rumble() noexcept {
    Hub& h = hub();
    h.rumble_shutdown.store(true, std::memory_order_release);
    const std::uint8_t xinput = h.xinput_rumbling.exchange(0u, std::memory_order_acq_rel);
    for (DWORD slot = 0; slot < XUSER_MAX_COUNT; ++slot) {
        if ((xinput & (1u << slot)) == 0u) continue;
        XINPUT_VIBRATION off{};
        (void)XInputSetState(slot, &off);
    }
    HANDLE event = nullptr;
    for (std::size_t slot = 0; slot < kMaxHidPads; ++slot) {
        if (h.hid_rumble_handles[slot].load(std::memory_order_acquire) == nullptr) continue;
        // Never blocks: the worker holds the lock only to retire a handle,
        // and a crash may have stopped it there.
        if (!TryAcquireSRWLockShared(&h.rumble_device_lock)) continue;
        const HANDLE handle = h.hid_rumble_handles[slot].load(std::memory_order_acquire);
        if (handle != nullptr) {
            if (event == nullptr) event = CreateEventW(nullptr, TRUE, FALSE, nullptr);
            (void)write_rumble_off(handle, event, h.hid_rumble_lengths[slot].load(std::memory_order_acquire),
                                   static_cast<OffKind>(h.hid_rumble_off[slot].load(std::memory_order_acquire)));
        }
        ReleaseSRWLockShared(&h.rumble_device_lock);
    }
    if (event != nullptr) CloseHandle(event);
    // CT4: Switch 2 controllers over Bluetooth LE: an explicit zero motor packet (a write without response, never waited
    // on), else the motor runs on until the firmware times it out.
    for (std::size_t slot = 0; slot < kMaxHidPads; ++slot) {
        if (h.ble_rumble_links[slot].load(std::memory_order_acquire) == nullptr) continue;
        if (!TryAcquireSRWLockShared(&h.rumble_device_lock)) continue;
        ble::Link* const link = h.ble_rumble_links[slot].load(std::memory_order_acquire);
        if (link != nullptr) {
            const std::uint8_t sequence =
                static_cast<std::uint8_t>(h.ble_rumble_sequence[slot].load(std::memory_order_acquire) + 1u);
            link->send_motor(ble::motor_value(sequence, 0u, 0u));
        }
        ReleaseSRWLockShared(&h.rumble_device_lock);
    }
    // CT1: the real Wii Remote: its worker sends the rumble-off, waited for at most 30 ms (the worker may be the thread
    // that crashed).
    (void)real_wiimote_stop_rumble(30u);
}

namespace {

// Which controllers are attached, found on a thread of its own: XInput's slots every kXInputProbeMs, and the HID list at
// the start and at each HID device change while the worker is not running (the worker keeps its own). Never destroyed:
// the thread may be waiting when the process exits.
struct Presence {
    std::once_flag start;
    std::atomic<bool> running{false};
    std::atomic<std::uint32_t> xinput{0u};
    std::array<std::atomic<std::uint16_t>, XUSER_MAX_COUNT> batteries{};  // pack(PadBattery), of the slots `xinput` has
    SRWLOCK lock = SRWLOCK_INIT;
    std::vector<input::ControllerInfo> hid;  // under `lock`
    UniqueHandle changed;
    HCMNOTIFICATION notification = nullptr;
};

Presence& presence() {
    static Presence* instance = new Presence;
    return *instance;
}

void probe_xinput(Presence& p) noexcept {
    bool changed = false;
    for (DWORD slot = 0; slot < XUSER_MAX_COUNT; ++slot) {
        XINPUT_STATE state{};
        const std::uint32_t bit = 1u << slot;
        const bool there = XInputGetState(slot, &state) == ERROR_SUCCESS;
        const std::uint32_t was = there ? p.xinput.fetch_or(bit, std::memory_order_acq_rel)
                                        : ~p.xinput.fetch_and(~bit, std::memory_order_acq_rel);
        // `was` holds the slot's old bit, inverted for a slot asked to go: a change when it was not as it is now.
        changed = changed || (was & bit) == 0u;
        if (there) {
            // The library this links (xinput9_1_0) has no battery call; the system's own XInput does.
            static const auto read_battery = [] {
                const HMODULE library = LoadLibraryExW(L"xinput1_4.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
                return library != nullptr ? reinterpret_cast<decltype(&XInputGetBatteryInformation)>(
                                                reinterpret_cast<void*>(GetProcAddress(library, "XInputGetBatteryInformation")))
                                          : nullptr;
            }();
            XINPUT_BATTERY_INFORMATION battery{};
            const bool told = read_battery != nullptr && read_battery(slot, BATTERY_DEVTYPE_GAMEPAD, &battery) == ERROR_SUCCESS;
            p.batteries[slot].store(input::pack(told ? input::xinput_battery(battery.BatteryType, battery.BatteryLevel) : input::PadBattery{}),
                                    std::memory_order_relaxed);
        }
    }
    if (changed) controllers_changed();
}

void list_hid(Presence& p) {
    std::vector<input::ControllerInfo> found;
    for (const HidCandidate& candidate : enumerate_hid_pads()) {
        input::ControllerInfo& info = found.emplace_back();
        info.scheme = candidate.info.scheme;
        info.slot = static_cast<std::uint32_t>(found.size() - 1u);
        info.link = link_of(candidate);
        info.model = candidate.info.name;
        info.icons = icon_model(candidate.info.scheme, candidate.info.simple,
                                candidate.vendor == sw::kNintendoVendorId && candidate.product == sw::kGameCubeProductId,
                                candidate.info.ps_model);
    }
    AcquireSRWLockExclusive(&p.lock);
    p.hid.swap(found);
    ReleaseSRWLockExclusive(&p.lock);
}

void ensure_presence_started() noexcept {
    Presence& p = presence();
    std::call_once(p.start, [&p] {
        try {
            p.changed.reset(CreateEventW(nullptr, FALSE, TRUE, nullptr));  // set: the first wake lists at once
            if (!p.changed) return;
            CM_NOTIFY_FILTER filter{};
            filter.cbSize = sizeof(filter);
            filter.FilterType = CM_NOTIFY_FILTER_TYPE_DEVICEINTERFACE;
            HidD_GetHidGuid(&filter.u.DeviceInterface.ClassGuid);
            if (::galaxy::win::cm_register_notification(&filter, p.changed.get(), on_device_change, &p.notification) != CR_SUCCESS) {
                p.notification = nullptr;
            }
            std::thread([&p] {
                (void)::galaxy::host::set_thread_stack_guarantee();  // ST4: room left for a stack overflow's report
                ::galaxy::win::set_thread_description(GetCurrentThread(), L"nebula-controller-presence");
                SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
                for (;;) {
                    probe_xinput(p);
                    const DWORD woke = WaitForSingleObject(p.changed.get(), kXInputProbeMs);
                    if (woke == WAIT_OBJECT_0 && !hub().started.load(std::memory_order_acquire)) {
                        try {
                            list_hid(p);
                        } catch (...) {
                        }
                        controllers_changed();
                    } else if (woke != WAIT_OBJECT_0 && woke != WAIT_TIMEOUT) {
                        return;  // WAIT_FAILED: leave rather than spin
                    }
                }
            }).detach();
            p.running.store(true, std::memory_order_release);
        } catch (...) {
        }
    });
}

}  // namespace

std::uint32_t xinput_present_mask() noexcept {
    ensure_presence_started();
    const Presence& p = presence();
    // Without the thread every slot is read (slow on empty ones, but no controller goes unseen).
    return p.running.load(std::memory_order_acquire) ? p.xinput.load(std::memory_order_acquire) : (1u << XUSER_MAX_COUNT) - 1u;
}

void xinput_slot_lost(std::uint32_t slot) noexcept {
    if (slot < XUSER_MAX_COUNT) presence().xinput.fetch_and(~(1u << slot), std::memory_order_acq_rel);
}

input::PadBattery xinput_battery(std::uint32_t slot) noexcept {
    if (slot >= XUSER_MAX_COUNT || (xinput_present_mask() & (1u << slot)) == 0u) return {};
    const Presence& p = presence();
    if (!p.running.load(std::memory_order_acquire)) return {};
    return input::unpack_battery(p.batteries[slot].load(std::memory_order_relaxed));
}

std::size_t hid_controllers(std::span<input::ControllerInfo> out) noexcept {
    std::size_t count = 0;
    Hub& h = hub();
    if (h.started.load(std::memory_order_acquire)) {
        AcquireSRWLockShared(&h.lock);
        for (const Published& published : h.pads) {
            if (published.connected && count < out.size()) out[count++] = published.info;
        }
        ReleaseSRWLockShared(&h.lock);
        return count;
    }
    ensure_presence_started();
    Presence& p = presence();
    AcquireSRWLockShared(&p.lock);
    for (const input::ControllerInfo& info : p.hid) {
        if (count >= out.size()) break;
        out[count++] = info;
    }
    ReleaseSRWLockShared(&p.lock);
    return count;
}

JoyConStatus joycon_status() noexcept {
    Hub& h = hub();
    AcquireSRWLockShared(&h.lock);
    const JoyConStatus status = h.joycon;
    ReleaseSRWLockShared(&h.lock);
    return status;
}

void set_joycon_pairing(bool on) noexcept {
    hub().joycon_pairing.store(on, std::memory_order_release);
}

}  // namespace galaxy::host

std::uint32_t galaxy::input::controllers_generation() noexcept {
    return galaxy::host::g_controllers_generation.load(std::memory_order_acquire);
}
