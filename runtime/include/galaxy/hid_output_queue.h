// What waits to be written to one HID controller, and what became of it: kept apart from the handle that writes it
// (controller_hid.cpp), so its rules are tested without a controller. One thread's.
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <optional>
#include <utility>
#include <vector>

namespace galaxy::host {

enum class HidOutput : std::uint8_t {
    Plain,  // a setting
    Motor,  // a newer one replaces it while it waits; a stop that did not arrive is sent again
    Light,  // the light bar's colour: a newer one replaces it while it waits; one that did not arrive is sent again
    Read,   // a feature report asked for
};

class HidOutputQueue {
public:
    struct Report {
        std::vector<std::uint8_t> bytes;
        bool feature = false;  // a feature report, else an output report
        HidOutput kind = HidOutput::Plain;
        std::uint8_t get = 0;  // HidOutput::Read: its id
    };

    static constexpr std::size_t kMost = 8;
    // A DualShock 4 and a DualSense over Bluetooth take 547 bytes.
    static constexpr std::size_t kLargest = 600;
    static constexpr std::uint8_t kMostResends = 10;

    // `built` bytes of `report`; an output report goes out at `handle_length`, the handle's own (Windows takes no other),
    // the rest zero. A motor's or the light's takes the place of those waiting unless `replace` is false (the second of a
    // pair). False: it does not fit the handle, and nothing changed.
    [[nodiscard]] bool add(const std::uint8_t* report, std::size_t built, std::size_t handle_length, bool feature,
                           HidOutput kind, bool replace = true) {
        const std::size_t length = feature ? built : handle_length;
        if (report == nullptr || built == 0u || built > length || length > kLargest) return false;
        if (replace && (kind == HidOutput::Motor || kind == HidOutput::Light)) {
            std::erase_if(waiting_, [kind](const Report& waiting) { return waiting.kind == kind; });
        }
        Report queued;
        queued.bytes.assign(report, report + built);
        queued.bytes.resize(length, 0u);
        queued.feature = feature;
        queued.kind = kind;
        push(std::move(queued));
        return true;
    }

    // `size` bytes of feature report `id` asked for.
    void add_read(std::uint8_t id, std::size_t size) {
        Report queued;
        queued.bytes.assign(std::max<std::size_t>(size, 1u), 0u);
        queued.bytes[0] = id;
        queued.feature = true;
        queued.kind = HidOutput::Read;
        queued.get = id;
        push(std::move(queued));
    }

    [[nodiscard]] bool empty() const noexcept { return waiting_.empty(); }
    [[nodiscard]] std::size_t size() const noexcept { return waiting_.size(); }
    void clear() noexcept { waiting_.clear(); }

    // The next to write (none: nothing waits). Its end goes to done().
    [[nodiscard]] std::optional<Report> take() {
        if (waiting_.empty()) return std::nullopt;
        Report next = std::move(waiting_.front());
        waiting_.pop_front();
        return next;
    }

    // A report's write ended: `ok`, or refused, failed or cancelled.
    void done(HidOutput kind, bool ok) noexcept {
        if (kind == HidOutput::Motor) motor_.ended(ok);
        if (kind == HidOutput::Light) light_.ended(ok);
    }

    // The last motor report did not arrive, and may be sent again.
    [[nodiscard]] bool motor_lost() const noexcept { return motor_.lost && motor_.resends < kMostResends; }
    // The same, taken: true at most kMostResends times in a row. `send` false: the loss is forgotten.
    [[nodiscard]] bool take_lost_motor(bool send) noexcept { return motor_.take(send); }
    [[nodiscard]] bool light_lost() const noexcept { return light_.lost && light_.resends < kMostResends; }
    [[nodiscard]] bool take_lost_light() noexcept { return light_.take(true); }

private:
    struct Fate {
        bool lost = false;
        std::uint8_t resends = 0;

        void ended(bool ok) noexcept {
            lost = !ok;
            if (ok) resends = 0;
        }
        bool take(bool send) noexcept {
            if (!std::exchange(lost, false) || !send || resends >= kMostResends) return false;
            ++resends;
            return true;
        }
    };

    // Room for one more: the oldest goes, unwritten.
    void push(Report&& report) {
        if (waiting_.size() >= kMost) {
            done(waiting_.front().kind, false);
            waiting_.pop_front();
        }
        waiting_.push_back(std::move(report));
    }

    std::deque<Report> waiting_;
    Fate motor_;
    Fate light_;
};

}  // namespace galaxy::host
