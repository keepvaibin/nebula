#pragma once

// A real Wii Remote (RVL-CNT-01 and RVL-CNT-01-TR, with or without a Nunchuk): paired with Windows or on a DolphinBar
// (Windows HID), or on a DolphinBar plugged into an Android device (its USB host); wiimote_link.h. Its input reports,
// EEPROM calibration and Nunchuk calibration go to the host's input thread, which reads them into the player's input
// (input/wiimote_input.h); the report format, IR camera and motor are set from there. Protocol per WiiBrew's Wiimote pages; this file is an independent implementation.

#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <span>

namespace galaxy::input::wiimote {

inline constexpr std::uint16_t kVendorId = 0x057e;
inline constexpr std::uint16_t kProductId = 0x0306;    // RVL-CNT-01
inline constexpr std::uint16_t kProductIdTr = 0x0330;  // RVL-CNT-01-TR (Wii MotionPlus inside)

// Input reports (from the report id; Windows drops Bluetooth's 0xA1 header).
inline constexpr std::uint8_t kStatus = 0x20;
inline constexpr std::uint8_t kReadReply = 0x21;
inline constexpr std::uint8_t kAck = 0x22;
// Output reports. Every one's second byte carries the motor in its lowest bit.
inline constexpr std::uint8_t kOutRumble = 0x10;
inline constexpr std::uint8_t kOutLeds = 0x11;
inline constexpr std::uint8_t kOutReportMode = 0x12;
inline constexpr std::uint8_t kOutIrClock = 0x13;
inline constexpr std::uint8_t kOutStatusRequest = 0x15;
inline constexpr std::uint8_t kOutWrite = 0x16;
inline constexpr std::uint8_t kOutRead = 0x17;
inline constexpr std::uint8_t kOutIrLogic = 0x1a;
inline constexpr std::size_t kOutputBytes = 22;
// Address spaces of reads and writes.
inline constexpr std::uint8_t kEeprom = 0x00;
inline constexpr std::uint8_t kRegisters = 0x04;
// The remote's calibration (IR, then the accelerometer's 0 g and 1 g, each twice with checksums), as the game reads it.
inline constexpr std::uint32_t kCalibrationAddress = 0x0000;
inline constexpr std::uint16_t kCalibrationBytes = 0x2a;
// The extension: unencrypted setup, its id and its calibration (two 16-byte blocks).
inline constexpr std::uint32_t kExtensionSetup1 = 0xa400f0;
inline constexpr std::uint32_t kExtensionSetup2 = 0xa400fb;
inline constexpr std::uint32_t kExtensionId = 0xa400fa;
inline constexpr std::uint32_t kExtensionCalibration = 0xa40020;
inline constexpr std::uint16_t kExtensionCalibrationBytes = 32;
// Wii MotionPlus (docs/using-nebula/using-a-wii-remote.md): inactive at 0xA6, then in the extension's place at 0xA4 once a mode is written.
inline constexpr std::uint32_t kMotionPlusInactiveId = 0xa600fa;
inline constexpr std::uint32_t kMotionPlusInit = 0xa600f0;
inline constexpr std::uint32_t kMotionPlusMode = 0xa600fe;
inline constexpr std::uint32_t kMotionPlusActiveMode = 0xa400fe;
// 0x55 written here turns an active MotionPlus off (the extension in its port comes back at 0xA4).
inline constexpr std::uint32_t kMotionPlusOff = 0xa400f0;
// The Nunchuk's calibration as an active MotionPlus keeps it (16 bytes).
inline constexpr std::uint32_t kPassthroughCalibration = 0xa40040;
inline constexpr std::uint16_t kPassthroughCalibrationBytes = 16;
inline constexpr std::uint8_t kMotionPlusAlone = 0x04;
inline constexpr std::uint8_t kMotionPlusNunchuk = 0x05;
// Buttons, accelerometer, 16 extension bytes: the MotionPlus's report (no IR).
inline constexpr std::uint8_t kMotionPlusReport = 0x35;

// Output reports, report id first; each returns the bytes used (0 when `out` is too small). The rest of `out` is
// zeroed, so the whole buffer can be sent at the device's output report length.
std::size_t build_rumble(bool rumble, std::span<std::uint8_t> out) noexcept;

// CT1: whether the remote's motor runs. Only while the game's (or a mod's) motor bit is on and was set within
// kMotorStallUs (a stalled game never leaves the remote buzzing), the game plays with the remote (switched away: off),
// the window has focus, no pause or HOME menu is open and the process is not exiting or crashing.
inline constexpr std::uint64_t kMotorStallUs = 100'000;
struct MotorGate {
    bool asked = false;
    std::uint64_t asked_us = 0;  // when the motor bit was last set (a steady clock)
    std::uint64_t now_us = 0;
    bool active = false;
    bool focused = true;
    bool paused = false;
    bool stopping = false;
};
[[nodiscard]] constexpr bool motor_wanted(const MotorGate& gate) noexcept {
    return gate.asked && gate.active && gate.focused && !gate.paused && !gate.stopping && gate.now_us >= gate.asked_us &&
           gate.now_us - gate.asked_us <= kMotorStallUs;
}

// CT1: the remote's motor as the worker drives it: the state the remote was last told (its motor bit rides on every
// report sent to it), a change sent at once as a rumble report. A report that does not go is sent again at the next call.
class RemoteMotor {
public:
    [[nodiscard]] bool on() const noexcept { return on_; }
    // `wanted` against what the remote has; returns whether a report went. `send(span)` sends one output report.
    template <class Send>
    bool apply(bool wanted, Send&& send) {
        if (wanted == on_) return false;
        std::array<std::uint8_t, kOutputBytes> out{};
        const std::size_t used = build_rumble(wanted, out);
        if (used == 0u || !send(std::span<const std::uint8_t>(out.data(), used))) return false;
        on_ = wanted;
        return true;
    }
    // The remote let go (the input switched away, the remote set up again, the worker leaving it): its motor off.
    template <class Send>
    bool release(Send&& send) {
        return apply(false, send);
    }
    // A new connection: a remote starts with its motor off.
    void reset() noexcept { on_ = false; }

private:
    bool on_ = false;
};
std::size_t build_leds(std::uint8_t leds, bool rumble, std::span<std::uint8_t> out) noexcept;  // bit 0: LED 1
std::size_t build_report_mode(std::uint8_t report, bool continuous, bool rumble, std::span<std::uint8_t> out) noexcept;
// kOutIrClock or kOutIrLogic.
std::size_t build_enable(std::uint8_t output, bool on, bool rumble, std::span<std::uint8_t> out) noexcept;
std::size_t build_status_request(bool rumble, std::span<std::uint8_t> out) noexcept;
std::size_t build_write(std::uint8_t space, std::uint32_t address, std::span<const std::uint8_t> data, bool rumble,
                        std::span<std::uint8_t> out) noexcept;  // at most 16 bytes
std::size_t build_read(std::uint8_t space, std::uint32_t address, std::uint16_t size, bool rumble,
                       std::span<std::uint8_t> out) noexcept;

// The IR camera's data for a report: 1 basic (0x36, 0x37), 3 extended (0x33), 5 full (0x3e, 0x3f), 0 none.
[[nodiscard]] std::uint8_t ir_mode_for_report(std::uint8_t report) noexcept;
// The camera's register writes after its two enables, in order: WiiBrew's sequence with the Wii's sensitivity level 3.
struct RegisterWrite {
    std::uint32_t address = 0;
    std::array<std::uint8_t, 9> data{};
    std::uint8_t size = 0;
};
[[nodiscard]] std::array<RegisterWrite, 5> ir_setup(std::uint8_t mode) noexcept;

[[nodiscard]] constexpr bool is_data_report(std::uint8_t id) noexcept {
    return id >= 0x30 && id <= 0x3f;
}
struct Status {
    bool valid = false;
    bool extension = false;
    bool ir = false;
    std::uint8_t battery = 0;
};
[[nodiscard]] Status parse_status(std::span<const std::uint8_t> report) noexcept;
struct ReadReply {
    bool valid = false;
    std::uint8_t error = 0;     // 0 read; 7 or 8 nothing there
    std::uint16_t address = 0;  // the low 16 bits of the first byte's address
    std::span<const std::uint8_t> data;
};
[[nodiscard]] ReadReply parse_read_reply(std::span<const std::uint8_t> report) noexcept;
struct Ack {
    bool valid = false;
    std::uint8_t report = 0;  // the output report acknowledged
    std::uint8_t error = 0;
};
[[nodiscard]] Ack parse_ack(std::span<const std::uint8_t> report) noexcept;
// The Wii U Pro Controller: a Wii Remote's product id and protocol under its own name.
[[nodiscard]] bool is_wii_u_pro_name(const wchar_t* product_string) noexcept;
// A Nunchuk's 6 id bytes end a4 20 00 00.
[[nodiscard]] bool is_nunchuk(std::span<const std::uint8_t> id) noexcept;
// A MotionPlus not yet on: xx xx a6 20 0m 05 at 0xA600FA (m 0, or a mode it was left in; the first two bytes differ
// between the attachment, the RVL-CNT-01-TR's built-in one and other makers'). Read only after 0x55 is written to
// 0xA600F0 (probe_motion_plus). One on: a4 20 0m 05 at 0xA400FA, m its mode (4 alone, 5 Nunchuk, 7 Classic Controller).
[[nodiscard]] bool is_inactive_motion_plus(std::span<const std::uint8_t> id) noexcept;
[[nodiscard]] bool is_active_motion_plus(std::span<const std::uint8_t> id) noexcept;
// The status report's battery byte (0xc8 full) as a level, 0 (empty) to 4, by the SDK's thresholds.
[[nodiscard]] std::uint8_t battery_level(std::uint8_t battery) noexcept;

// A remote's registers as the setup steps below use them: a write acknowledged without error, a read answered without
// error, and a wait that reads (and keeps) whatever reports come meanwhile.
class RegisterBus {
public:
    virtual ~RegisterBus() = default;
    virtual bool write(std::uint32_t address, std::span<const std::uint8_t> data) = 0;
    virtual bool read(std::uint32_t address, std::span<std::uint8_t> out) = 0;
    virtual void settle(std::uint32_t ms) = 0;
};

// Whether a MotionPlus is there, not yet on. Its registers at 0xA6 answer only once 0x55 is written to 0xA600F0: the
// RVL-CNT-01-TR's built-in MotionPlus refuses a read of 0xA600FA before that, so the order is init, then the id (as the
// Linux kernel's hid-wiimote reads it, wiimote_cmd_read_mp). A refused write is no MotionPlus; a refused read is tried
// once more after 50 ms (a remote just woken).
[[nodiscard]] bool probe_motion_plus(RegisterBus& bus);
// The MotionPlus on, alone or passing a Nunchuk's reports on (`nunchuk`): init, its mode, 400 ms for it to take the
// extension's place, then its id at 0xA400FA (true when it reads as an active MotionPlus).
[[nodiscard]] bool activate_motion_plus(RegisterBus& bus, bool nunchuk);

}  // namespace galaxy::input::wiimote

namespace galaxy::host {

// What the game takes at a remote's connection (NebulaWiimoteConnection).
struct RealWiimoteConnection {
    std::array<std::uint8_t, input::wiimote::kCalibrationBytes> eeprom{};
    std::array<std::uint8_t, input::wiimote::kExtensionCalibrationBytes> extension_calibration{};
    bool nunchuk = false;
    // An active MotionPlus (the motion pointer mode): its calibration; the Nunchuk then shares its reports.
    bool motion_plus = false;
    std::array<std::uint8_t, 32> motion_plus_calibration{};
    // The remote has a MotionPlus (active or not): the settings say whether the motion pointer can work.
    bool has_motion_plus = false;
    std::uint8_t battery = 0;  // a level (battery_level)
};

enum class RealWiimoteEvent : std::uint8_t { None, Report, Connected, Disconnected, Battery };

// The remote's state and data reports from the worker to the host's remote thread. `serial` counts state changes; the
// host is told the newest state it has not seen (a quick connect and disconnect can never leave it on a remote that
// is gone). Data reports pass only while connected, and only those of the current connection, oldest first; a host
// a whole ring behind loses the oldest.
class RealWiimoteHandoff {
public:
    void connected(const RealWiimoteConnection& connection);
    void disconnected();
    void battery(std::uint8_t level);
    void report(std::span<const std::uint8_t> bytes);
    [[nodiscard]] RealWiimoteEvent wait(std::chrono::milliseconds timeout, std::span<std::uint8_t, 22> report,
                                        std::size_t& size, RealWiimoteConnection& connection);
    // The host plays with the remote (its reports reach the game), or with the keyboard, mouse and controllers.
    void set_active(bool active) noexcept {
        active_.store(active, std::memory_order_release);
    }
    [[nodiscard]] bool in_use() const noexcept {
        return connected_flag_.load(std::memory_order_acquire) && active_.load(std::memory_order_acquire);
    }

private:
    struct Report {
        std::array<std::uint8_t, 22> bytes{};
        std::size_t size = 0;
        std::uint64_t serial = 0;
    };
    bool pending();  // under lock_
    std::mutex lock_;
    std::condition_variable wake_;
    std::array<Report, 32> ring_{};
    std::size_t head_ = 0;
    std::size_t tail_ = 0;
    std::uint64_t serial_ = 0;
    std::uint64_t seen_serial_ = 0;
    std::uint64_t battery_serial_ = 0;
    std::uint64_t seen_battery_serial_ = 0;
    bool connected_ = false;
    RealWiimoteConnection connection_{};
    std::atomic<bool> connected_flag_{false};
    std::atomic<bool> active_{false};
};

// Starts the worker on first use. It reads a remote while the input mode is Auto or Wii Remote, never in hidden test
// runs (a test never takes the player's remote).
void ensure_real_wiimote_started() noexcept;
// The host's input thread plays with the remote: in Auto mode from its first button press until another input device
// is used; in Wii Remote mode while it is connected.
void real_wiimote_set_active(bool active) noexcept;
// What the game asks of the remote: its data report (0x30, 0x31, 0x33, 0x37), the IR camera and the motor.
void real_wiimote_set_report(std::uint8_t report) noexcept;
void real_wiimote_set_ir(bool on) noexcept;
// The motor bit, set every game read (its time is the stall gate's: a game that stops setting it stops the motor).
void real_wiimote_set_rumble(bool on) noexcept;
// CT1: the window's focus and an open pause or HOME menu gate the motor as they do a pad's (wm::motor_wanted).
void real_wiimote_set_focused(bool focused) noexcept;
void real_wiimote_set_paused(bool paused) noexcept;
// CT1: exit or crash: the motor off for good, and the worker's rumble-off waited for up to `wait_ms` (never blocks
// longer: the worker may be the thread that crashed). True when the remote's motor is known off.
bool real_wiimote_stop_rumble(std::uint32_t wait_ms) noexcept;
// The next event, waiting up to `timeout_ms`: the remote's state when it changed since the last call (connected, with
// `connection` filled; disconnected; or its battery level in `connection`), else its next data report from its id (at
// most `report`'s size, `size` its length), in the order the remote sent them, only while it is connected.
[[nodiscard]] RealWiimoteEvent real_wiimote_wait(std::uint32_t timeout_ms, std::span<std::uint8_t, 22> report,
                                                 std::size_t& size, RealWiimoteConnection& connection) noexcept;
// A remote is connected and in use (its reports reach the game).
[[nodiscard]] bool real_wiimote_in_use() noexcept;
// A data report's core buttons are pressed (from its id).
[[nodiscard]] bool real_wiimote_buttons_held(std::span<const std::uint8_t> report) noexcept;

}  // namespace galaxy::host
