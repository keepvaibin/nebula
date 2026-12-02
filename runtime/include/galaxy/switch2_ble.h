// Joy-Con 2, Switch 2 Pro and GameCube controllers over Bluetooth LE: custom GATT services, not HID. A controller in
// pairing mode advertises; the host connects, sends the set-up commands and subscribes to the common input report,
// which is the USB report 0x05 without its id.
#pragma once

#include "galaxy/switch_controller.h"

#include <array>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace galaxy::input::switch2_ble {

inline constexpr std::uint16_t kManufacturerId = 0x0553;
inline constexpr std::size_t kCommonReportBytes = 63;
inline constexpr std::size_t kMotorBytes = 17;

struct Advert {
    std::uint16_t product = 0;
    bool pairing = false;  // looking for any host
};
// A controller's manufacturer data. Empty for another vendor's or product's, or one paired with a different host.
[[nodiscard]] std::optional<Advert> parse_advert(std::span<const std::uint8_t> data, std::uint64_t host_address) noexcept;

// A command: `command, 0x91, 0x01, sub, 0x00, length, 0x00, 0x00`, then its payload.
[[nodiscard]] std::vector<std::uint8_t> command(std::uint8_t id, std::uint8_t sub, std::span<const std::uint8_t> payload);
// The commands that turn on a controller's reports, sensors and vibration, in order.
[[nodiscard]] std::vector<std::vector<std::uint8_t>> set_up_commands();
[[nodiscard]] std::vector<std::uint8_t> flash_read(std::uint32_t address);
// The flash block in a read's reply (0x40 bytes), empty if the reply is short.
[[nodiscard]] std::span<const std::uint8_t> flash_block(std::span<const std::uint8_t> reply) noexcept;

// The reply characteristic's one value per command. A command's wait is bounded; a reply that comes after its command
// was given up on is dropped, never taken as the next one's: after a wait that timed out, the next command goes out
// only once `late` has passed with nothing asked (P-287). Any thread delivers; one thread asks.
class ReplySlot {
public:
    explicit ReplySlot(std::chrono::milliseconds late) : late_(late) {}

    // Before a command goes out: waits out a late reply's time if the last wait timed out; from here a reply is its.
    void open() {
        std::unique_lock lock(lock_);
        if (std::chrono::steady_clock::now() < quiet_until_) {
            const auto until = quiet_until_;
            (void)ready_.wait_until(lock, until, [] { return false; });
        }
        asking_ = true;
        have_ = false;
    }
    // A value the controller sent: kept when a command is asking and has none yet, else dropped.
    void deliver(std::span<const std::uint8_t> value) {
        const std::lock_guard lock(lock_);
        if (!asking_ || have_) return;
        reply_.assign(value.begin(), value.end());
        have_ = true;
        ready_.notify_all();
    }
    // The command's reply, or empty when none came within `wait`.
    std::vector<std::uint8_t> wait(std::chrono::milliseconds wait) {
        std::unique_lock lock(lock_);
        (void)ready_.wait_for(lock, wait, [this] { return have_; });
        asking_ = false;
        if (have_) return reply_;
        quiet_until_ = std::chrono::steady_clock::now() + late_;
        return {};
    }

private:
    std::chrono::milliseconds late_;
    std::mutex lock_;
    std::condition_variable ready_;
    std::vector<std::uint8_t> reply_;
    bool asking_ = false;
    bool have_ = false;
    std::chrono::steady_clock::time_point quiet_until_{};
};

// The common report's GATT value as report 0x05.
[[nodiscard]] std::optional<std::array<std::uint8_t, 64>> usb_report(std::span<const std::uint8_t> value) noexcept;
// The vibration characteristic's value: 0x00, the sequence nibble, the motor's 5 bytes three times.
[[nodiscard]] std::array<std::uint8_t, kMotorBytes> motor_value(std::uint8_t sequence, std::uint8_t level, std::uint8_t strength) noexcept;

struct Calibration {
    switch_hid::StickCal left{};
    switch_hid::StickCal right{};
    std::array<float, 3> gyro_bias{};
    std::array<std::uint8_t, 2> gamecube_zero{};
};

// One connected controller.
class Link {
public:
    virtual ~Link() = default;
    [[nodiscard]] virtual const Calibration& calibration() const noexcept = 0;
    // `wake(context)` is called when a report arrives or the link is lost, and at once when one is waiting; never
    // after set_wake returns with another (null: none).
    using Wake = void (*)(void* context) noexcept;
    virtual void set_wake(Wake wake, void* context) noexcept = 0;
    [[nodiscard]] virtual bool next_report(std::array<std::uint8_t, 64>& report) noexcept = 0;
    [[nodiscard]] virtual bool lost() const noexcept = 0;
    virtual void send_motor(std::span<const std::uint8_t, kMotorBytes> value) noexcept = 0;
};

// The controllers connected, as device paths ("ble:" and the address). Looks for them from `start` until `stop`;
// `changed` is set when one connects or leaves.
struct Found {
    std::wstring path;
    std::uint16_t product = 0;
};
void start(void* changed);
void stop();
[[nodiscard]] std::vector<Found> found();
[[nodiscard]] std::shared_ptr<Link> link(const std::wstring& path);
[[nodiscard]] inline bool is_path(const std::wstring& path) noexcept { return path.rfind(L"ble:", 0) == 0; }

}  // namespace galaxy::input::switch2_ble
