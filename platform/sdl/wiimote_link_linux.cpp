// SPDX-License-Identifier: GPL-3.0-only
// The real Wii Remote on Linux (wiimote_link.h): a remote paired with BlueZ, or on a DolphinBar (mode 4), through its
// /dev/hidrawN. hidraw carries reports with their report id first and without Bluetooth's 0xA1/0xA2 header, as
// Windows HID does.
//
// The kernel's own Wii Remote driver (hid-wiimote, "wiimote") must not be bound to the remote: it talks to the remote
// too (it sets the reporting mode again after every status report, polls the MotionPlus registers every 4 s on a
// remote without one built in, and turns an active MotionPlus off when it finds one it did not turn on). A remote
// bound to it is skipped; platform/linux/wiimote/ binds it to hid-generic instead (README.md there).
#include "galaxy/wiimote_link.h"

#include "galaxy/wiimote_hid.h"

#include <cerrno>
#include <fcntl.h>
#include <poll.h>
#include <sys/eventfd.h>
#include <sys/inotify.h>
#include <sys/resource.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <mutex>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace galaxy::host::wiimote_link {

namespace {

namespace wm = input::wiimote;
namespace fs = std::filesystem;

constexpr std::size_t kReportBytes = 64;  // a remote's input reports are 22 at most; a DolphinBar's no more than 64

struct State {
    std::once_flag started;
    int wake = -1;     // eventfd: wake()
    int arrival = -1;  // inotify on /dev: a hidraw node made, or its permissions changed (udev's ACL)
    std::mutex lock;
    std::set<std::string> warned;  // nodes already logged as unusable
};

// Never destroyed: the worker may still be blocked on the device when the process exits.
State& state() {
    static State* instance = new State;
    return *instance;
}

// Logs once per node and reason.
void warn_once(const std::string& key, const std::string& text) {
    State& s = state();
    const std::lock_guard<std::mutex> hold(s.lock);
    if (s.warned.insert(key).second) std::cerr << "[wiimote] " << text << '\n';
}

struct HidInfo {
    unsigned bus = 0;
    unsigned vendor = 0;
    unsigned product = 0;
    std::string name;
};

// /sys/class/hidraw/hidrawN/device/uevent: HID_ID=0005:0000057E:00000306, HID_NAME=Nintendo RVL-CNT-01.
bool read_hid_info(const fs::path& sys_node, HidInfo& info) {
    std::ifstream uevent(sys_node / "device" / "uevent");
    if (!uevent) return false;
    bool have_id = false;
    for (std::string line; std::getline(uevent, line);) {
        if (line.rfind("HID_ID=", 0) == 0) {
            have_id = std::sscanf(line.c_str() + 7, "%x:%x:%x", &info.bus, &info.vendor, &info.product) == 3;
        } else if (line.rfind("HID_NAME=", 0) == 0) {
            info.name = line.substr(9);
        }
    }
    return have_id;
}

std::string driver_name(const fs::path& sys_node) {
    std::error_code error;
    const fs::path driver = fs::read_symlink(sys_node / "device" / "driver", error);
    return error ? std::string() : driver.filename().string();
}

bool is_wii_u_pro(const std::string& name) {
    const std::wstring wide(name.begin(), name.end());  // the names are ASCII
    return wm::is_wii_u_pro_name(wide.c_str());
}

// One remote's hidraw node: reads after poll(), writes of exactly the report (hidraw sends what it is given).
class Remote final : public Link {
public:
    explicit Remote(int fd) : fd_(fd) {}
    ~Remote() override {
        if (fd_ >= 0) ::close(fd_);
    }
    Remote(const Remote&) = delete;
    Remote& operator=(const Remote&) = delete;

    bool send(std::span<const std::uint8_t> report) override {
        if (fd_ < 0 || report.empty()) return false;
        for (int attempt = 0; attempt < 3; ++attempt) {
            const ssize_t sent = ::write(fd_, report.data(), report.size());
            if (sent == static_cast<ssize_t>(report.size())) return true;
            if (sent < 0 && errno != EINTR && errno != EAGAIN) return false;
            if (sent >= 0) return false;  // a short write: hidraw takes reports whole or not at all
        }
        return false;
    }

    int receive(std::uint32_t timeout_ms, bool wakeable) override {
        State& s = state();
        std::array<pollfd, 2> fds{};
        fds[0] = {fd_, POLLIN, 0};
        fds[1] = {s.wake, POLLIN, 0};
        const nfds_t count = wakeable && s.wake >= 0 ? 2u : 1u;
        int ready;
        do {
            ready = ::poll(fds.data(), count, static_cast<int>(std::min<std::uint32_t>(timeout_ms, 0x7fffffffu)));
        } while (ready < 0 && errno == EINTR);
        if (ready < 0) return -1;
        if (ready == 0) return 0;
        if ((fds[0].revents & POLLIN) != 0) {
            const ssize_t got = ::read(fd_, in_.data(), in_.size());
            if (got > 0) return static_cast<int>(got);
            if (got < 0 && (errno == EAGAIN || errno == EINTR)) return 0;
            return -1;  // ENODEV, EIO: the remote is gone
        }
        if ((fds[0].revents & (POLLERR | POLLHUP | POLLNVAL)) != 0) return -1;
        if (count == 2u && (fds[1].revents & POLLIN) != 0) {
            std::uint64_t value = 0;
            (void)::read(s.wake, &value, sizeof(value));
        }
        return 0;
    }

    [[nodiscard]] std::span<const std::uint8_t> data(int size) const override {
        return {in_.data(), static_cast<std::size_t>(std::clamp<int>(size, 0, static_cast<int>(in_.size())))};
    }

private:
    int fd_;
    std::array<std::uint8_t, kReportBytes> in_{};
};

}  // namespace

void start() {
    State& s = state();
    std::call_once(s.started, [&s] {
        s.wake = ::eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK);
        s.arrival = ::inotify_init1(IN_CLOEXEC | IN_NONBLOCK);
        if (s.arrival >= 0 && ::inotify_add_watch(s.arrival, "/dev", IN_CREATE | IN_ATTRIB) < 0) {
            ::close(s.arrival);
            s.arrival = -1;  // scans stay on the worker's timer
        }
    });
}

void each_remote(const std::function<bool(Link&)>& use) {
    std::vector<fs::path> nodes;
    std::error_code error;
    for (const fs::directory_entry& entry : fs::directory_iterator("/sys/class/hidraw", error)) nodes.push_back(entry.path());
    std::sort(nodes.begin(), nodes.end());
    for (const fs::path& sys_node : nodes) {
        HidInfo info;
        if (!read_hid_info(sys_node, info) || info.vendor != wm::kVendorId ||
            (info.product != wm::kProductId && info.product != wm::kProductIdTr)) {
            continue;
        }
        if (info.bus != 0x0005u && info.bus != 0x0003u) continue;  // Bluetooth, or USB (a DolphinBar)
        if (is_wii_u_pro(info.name)) continue;                     // a controller (SDL's), never offered
        const std::string node = sys_node.filename().string();
        const std::string driver = driver_name(sys_node);
        if (driver == "wiimote") {
            warn_once(node + ":driver", node + " (" + info.name +
                                            ") is bound to the kernel's hid-wiimote driver, which fights Nebula for the "
                                            "remote; skipped. See platform/linux/wiimote/README.md.");
            continue;
        }
        const std::string dev = "/dev/" + node;
        const int fd = ::open(dev.c_str(), O_RDWR | O_CLOEXEC | O_NONBLOCK);
        if (fd < 0) {
            warn_once(node + ":open", "cannot open " + dev + " (" + info.name + "): " + std::strerror(errno) +
                                          ". See platform/linux/wiimote/README.md for the udev rule.");
            continue;
        }
        Remote remote(fd);
        if (use(remote)) return;
    }
}

bool wait_arrival(std::uint32_t timeout_ms) {
    State& s = state();
    if (s.arrival < 0) {
        if (timeout_ms != 0u) ::usleep(timeout_ms * 1000u);
        return false;
    }
    pollfd fd{s.arrival, POLLIN, 0};
    int ready;
    do {
        ready = ::poll(&fd, 1, static_cast<int>(std::min<std::uint32_t>(timeout_ms, 0x7fffffffu)));
    } while (ready < 0 && errno == EINTR);
    if (ready <= 0) return false;
    bool arrived = false;
    alignas(inotify_event) std::array<char, 4096> buffer{};
    for (;;) {
        const ssize_t got = ::read(s.arrival, buffer.data(), buffer.size());
        if (got <= 0) break;
        for (ssize_t at = 0; at < got;) {
            const auto* event = reinterpret_cast<const inotify_event*>(buffer.data() + at);
            if (event->len != 0u && std::string_view(event->name).starts_with("hidraw")) arrived = true;
            at += static_cast<ssize_t>(sizeof(inotify_event) + event->len);
        }
    }
    return arrived;
}

void wake() {
    State& s = state();
    if (s.wake < 0) return;
    const std::uint64_t one = 1;
    (void)::write(s.wake, &one, sizeof(one));
}

void set_serving(bool serving) {
    // Raising it needs CAP_SYS_NICE or an RLIMIT_NICE allowance; without either the thread keeps its priority.
    (void)::setpriority(PRIO_PROCESS, static_cast<id_t>(::gettid()), serving ? -4 : 0);
}

}  // namespace galaxy::host::wiimote_link
