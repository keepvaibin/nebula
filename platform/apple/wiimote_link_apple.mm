// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The real Wii Remote on a Mac (wiimote_link.h) through IOKit's HID manager: a remote on a DolphinBar (a USB HID
// device in its Wii Remote mode), or one paired over Bluetooth where macOS's HID driver passes its output reports.
// Public IOKit only (IOHIDManager, IOHIDDevice); no Bluetooth channel of its own. The manager, each open remote's
// input reports and the devices' arrivals live on one thread of their own with its run loop; every open, close,
// schedule and unschedule runs there, so that no report callback is ever in flight on a remote being closed.
// Reports cross with their report id first, as IOKit's report callback and IOHIDDeviceSetReport both carry them.
#include "galaxy/wiimote_link.h"

#include "galaxy/wiimote_hid.h"

#import <CoreFoundation/CoreFoundation.h>
#import <IOKit/hid/IOHIDKeys.h>
#import <IOKit/hid/IOHIDManager.h>

#include <pthread.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <span>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace galaxy::host::wiimote_link {

namespace {

namespace wm = input::wiimote;

// The HID thread: its run loop, the manager, and the arrivals the manager saw (all under `lock`).
struct Hid {
    std::mutex lock;
    std::condition_variable changed;
    CFRunLoopRef loop = nullptr;
    IOHIDManagerRef manager = nullptr;
    bool arrived = false;
    bool woken = false;  // wake(): the next wakeable receive returns
};

// Never destroyed: the worker may still wait on it when the process exits.
Hid& hid() {
    static Hid* instance = new Hid;
    return *instance;
}

// `work` on the HID thread, waited for. Without the thread (it did not start): run here.
void on_hid_thread(void (^work)()) {
    Hid& h = hid();
    CFRunLoopRef loop = nullptr;
    {
        std::lock_guard<std::mutex> lock(h.lock);
        loop = h.loop;
    }
    if (loop == nullptr || loop == CFRunLoopGetCurrent()) {
        work();
        return;
    }
    auto done = std::make_shared<std::pair<std::mutex, std::condition_variable>>();
    auto finished = std::make_shared<bool>(false);
    CFRunLoopPerformBlock(loop, kCFRunLoopDefaultMode, ^{
      work();
      std::lock_guard<std::mutex> lock(done->first);
      *finished = true;
      done->second.notify_all();
    });
    CFRunLoopWakeUp(loop);
    std::unique_lock<std::mutex> lock(done->first);
    done->second.wait(lock, [&] { return *finished; });
}

void device_matched(void*, IOReturn, void*, IOHIDDeviceRef) {
    Hid& h = hid();
    std::lock_guard<std::mutex> lock(h.lock);
    h.arrived = true;
    h.changed.notify_all();
}

CFMutableDictionaryRef matching(std::uint16_t vendor, std::uint16_t product) {
    CFMutableDictionaryRef dictionary =
        CFDictionaryCreateMutable(kCFAllocatorDefault, 2, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
    const int vendor_id = vendor;
    const int product_id = product;
    CFNumberRef vendor_number = CFNumberCreate(kCFAllocatorDefault, kCFNumberIntType, &vendor_id);
    CFNumberRef product_number = CFNumberCreate(kCFAllocatorDefault, kCFNumberIntType, &product_id);
    CFDictionarySetValue(dictionary, CFSTR(kIOHIDVendorIDKey), vendor_number);
    CFDictionarySetValue(dictionary, CFSTR(kIOHIDProductIDKey), product_number);
    CFRelease(vendor_number);
    CFRelease(product_number);
    return dictionary;
}

// The HID thread's body: the manager matched to the two remotes' ids, then its run loop for good.
void hid_thread() {
    pthread_setname_np("Nebula Wii Remote HID");
    Hid& h = hid();
    IOHIDManagerRef manager = IOHIDManagerCreate(kCFAllocatorDefault, kIOHIDOptionsTypeNone);
    if (manager != nullptr) {
        CFMutableDictionaryRef plain = matching(wm::kVendorId, wm::kProductId);
        CFMutableDictionaryRef plus = matching(wm::kVendorId, wm::kProductIdTr);
        const void* both[] = {plain, plus};
        CFArrayRef list = CFArrayCreate(kCFAllocatorDefault, both, 2, &kCFTypeArrayCallBacks);
        IOHIDManagerSetDeviceMatchingMultiple(manager, list);
        CFRelease(list);
        CFRelease(plain);
        CFRelease(plus);
        IOHIDManagerRegisterDeviceMatchingCallback(manager, &device_matched, nullptr);
        IOHIDManagerScheduleWithRunLoop(manager, CFRunLoopGetCurrent(), kCFRunLoopDefaultMode);
        const IOReturn opened = IOHIDManagerOpen(manager, kIOHIDOptionsTypeNone);
        if (opened != kIOReturnSuccess) {
            std::fprintf(stderr, "[wiimote] the HID manager did not open (0x%08x): no remote is looked for\n",
                         static_cast<unsigned>(opened));
        }
    }
    {
        std::lock_guard<std::mutex> lock(h.lock);
        h.manager = manager;
        h.loop = CFRunLoopGetCurrent();
        h.changed.notify_all();
    }
    // A source that never fires keeps the run loop running with no device scheduled yet.
    CFRunLoopSourceContext context{};
    CFRunLoopSourceRef keep = CFRunLoopSourceCreate(kCFAllocatorDefault, 0, &context);
    CFRunLoopAddSource(CFRunLoopGetCurrent(), keep, kCFRunLoopDefaultMode);
    for (;;) {
        CFRunLoopRunInMode(kCFRunLoopDefaultMode, 60.0, false);
    }
}

[[nodiscard]] long device_number(IOHIDDeviceRef device, CFStringRef key, long fallback) {
    CFTypeRef value = IOHIDDeviceGetProperty(device, key);
    long number = fallback;
    if (value != nullptr && CFGetTypeID(value) == CFNumberGetTypeID()) {
        (void)CFNumberGetValue(static_cast<CFNumberRef>(value), kCFNumberLongType, &number);
    }
    return number;
}

// A Wii U Pro Controller carries a remote's ids under its own name: a controller, never a remote here.
[[nodiscard]] bool is_wii_u_pro(IOHIDDeviceRef device) {
    CFTypeRef value = IOHIDDeviceGetProperty(device, CFSTR(kIOHIDProductKey));
    if (value == nullptr || CFGetTypeID(value) != CFStringGetTypeID()) {
        return false;
    }
    char text[128] = {};
    if (!CFStringGetCString(static_cast<CFStringRef>(value), text, sizeof(text), kCFStringEncodingUTF8)) {
        return false;
    }
    const std::wstring name(text, text + std::char_traits<char>::length(text));
    return wm::is_wii_u_pro_name(name.c_str());
}

// One remote, open: its input reports queued by the HID thread's callback, read by the worker.
class Remote final : public Link {
public:
    explicit Remote(IOHIDDeviceRef device) : device_(device) {
        CFRetain(device_);
        in_.assign(static_cast<std::size_t>(std::clamp(device_number(device_, CFSTR(kIOHIDMaxInputReportSizeKey), 22), 22L, 64L)), 0);
    }
    ~Remote() override {
        close();
        CFRelease(device_);
    }
    Remote(const Remote&) = delete;
    Remote& operator=(const Remote&) = delete;

    bool open() {
        __block bool ok = false;
        IOHIDDeviceRef device = device_;
        Remote* self = this;
        on_hid_thread(^{
          if (IOHIDDeviceOpen(device, kIOHIDOptionsTypeNone) != kIOReturnSuccess) {
              return;
          }
          IOHIDDeviceRegisterInputReportCallback(device, self->in_.data(), static_cast<CFIndex>(self->in_.size()),
                                                 &Remote::input_report, self);
          IOHIDDeviceRegisterRemovalCallback(device, &Remote::removed, self);
          IOHIDDeviceScheduleWithRunLoop(device, CFRunLoopGetCurrent(), kCFRunLoopDefaultMode);
          ok = true;
        });
        open_ = ok;
        return ok;
    }

    void close() {
        if (!open_) {
            return;
        }
        open_ = false;
        IOHIDDeviceRef device = device_;
        Remote* self = this;
        on_hid_thread(^{
          IOHIDDeviceRegisterInputReportCallback(device, self->in_.data(), static_cast<CFIndex>(self->in_.size()), nullptr, nullptr);
          IOHIDDeviceRegisterRemovalCallback(device, nullptr, nullptr);
          IOHIDDeviceUnscheduleFromRunLoop(device, CFRunLoopGetCurrent(), kCFRunLoopDefaultMode);
          (void)IOHIDDeviceClose(device, kIOHIDOptionsTypeNone);
        });
    }

    // IOHIDDeviceSetReport waits for the device's answer (a DolphinBar's control endpoint, or the Bluetooth driver);
    // a remote whose link is waking refuses for a moment, so a refusal is tried twice more.
    bool send(std::span<const std::uint8_t> report) override {
        if (!open_ || report.empty()) {
            return false;
        }
        for (int attempt = 0; attempt < 3; ++attempt) {
            const IOReturn result = IOHIDDeviceSetReport(device_, kIOHIDReportTypeOutput, report[0], report.data(),
                                                         static_cast<CFIndex>(report.size()));
            if (result == kIOReturnSuccess) {
                return true;
            }
            if (result == kIOReturnNoDevice || result == kIOReturnNotAttached) {
                return false;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
        }
        return false;
    }

    int receive(std::uint32_t timeout_ms, bool wakeable) override {
        Hid& h = hid();
        std::unique_lock<std::mutex> lock(h.lock);
        const auto ready = [&] { return gone_ || !queue_.empty() || (wakeable && h.woken); };
        (void)h.changed.wait_for(lock, std::chrono::milliseconds(timeout_ms), ready);
        if (!queue_.empty()) {
            last_ = std::move(queue_.front());
            queue_.pop_front();
            return static_cast<int>(last_.size());
        }
        if (gone_) {
            return -1;
        }
        if (wakeable && h.woken) {
            h.woken = false;
        }
        return 0;
    }

    [[nodiscard]] std::span<const std::uint8_t> data(int size) const override {
        return {last_.data(), std::min(static_cast<std::size_t>(std::max(size, 0)), last_.size())};
    }

private:
    // On the HID thread: a report, its id first, queued (the worker reads every one in order; a worker far behind loses
    // the oldest past 64).
    static void input_report(void* context, IOReturn result, void*, IOHIDReportType, uint32_t, uint8_t* report, CFIndex length) {
        auto* const self = static_cast<Remote*>(context);
        if (result != kIOReturnSuccess || report == nullptr || length <= 0) {
            return;
        }
        Hid& h = hid();
        std::lock_guard<std::mutex> lock(h.lock);
        if (self->queue_.size() >= 64u) {
            self->queue_.pop_front();
        }
        self->queue_.emplace_back(report, report + length);
        h.changed.notify_all();
    }

    static void removed(void* context, IOReturn, void*) {
        auto* const self = static_cast<Remote*>(context);
        Hid& h = hid();
        std::lock_guard<std::mutex> lock(h.lock);
        self->gone_ = true;
        h.changed.notify_all();
    }

    IOHIDDeviceRef device_;
    bool open_ = false;
    std::vector<std::uint8_t> in_;  // IOKit's buffer for the callback
    std::deque<std::vector<std::uint8_t>> queue_;  // under hid().lock
    bool gone_ = false;  // under hid().lock
    std::vector<std::uint8_t> last_;
};

}  // namespace

void start() {
    static std::once_flag once;
    std::call_once(once, [] {
        std::thread(hid_thread).detach();
        Hid& h = hid();
        std::unique_lock<std::mutex> lock(h.lock);
        h.changed.wait_for(lock, std::chrono::seconds(2), [&] { return h.loop != nullptr; });
    });
}

void each_remote(const std::function<bool(Link&)>& use) {
    start();
    Hid& h = hid();
    IOHIDManagerRef manager = nullptr;
    {
        std::lock_guard<std::mutex> lock(h.lock);
        manager = h.manager;
    }
    if (manager == nullptr) {
        return;
    }
    __block std::vector<IOHIDDeviceRef> devices;
    on_hid_thread(^{
      CFSetRef set = IOHIDManagerCopyDevices(manager);
      if (set == nullptr) {
          return;
      }
      const CFIndex count = CFSetGetCount(set);
      std::vector<const void*> values(static_cast<std::size_t>(count));
      CFSetGetValues(set, values.data());
      for (const void* value : values) {
          auto device = static_cast<IOHIDDeviceRef>(const_cast<void*>(value));
          CFRetain(device);
          devices.push_back(device);
      }
      CFRelease(set);
    });
    bool answered = false;
    for (IOHIDDeviceRef device : devices) {
        if (!answered && !is_wii_u_pro(device)) {
            Remote remote(device);
            if (remote.open()) {
                answered = use(remote);
            }
        }
        CFRelease(device);
    }
}

bool wait_arrival(std::uint32_t timeout_ms) {
    start();
    Hid& h = hid();
    std::unique_lock<std::mutex> lock(h.lock);
    h.changed.wait_for(lock, std::chrono::milliseconds(timeout_ms), [&] { return h.arrived; });
    return std::exchange(h.arrived, false);
}

void wake() {
    Hid& h = hid();
    std::lock_guard<std::mutex> lock(h.lock);
    h.woken = true;
    h.changed.notify_all();
}

void set_serving(bool serving) {
    (void)pthread_set_qos_class_self_np(serving ? QOS_CLASS_USER_INTERACTIVE : QOS_CLASS_UTILITY, 0);
}

}  // namespace galaxy::host::wiimote_link
