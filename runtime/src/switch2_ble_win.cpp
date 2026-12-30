// The Bluetooth LE side of switch2_ble.h, through Windows' GATT API.
#include "galaxy/switch2_ble.h"
#include "galaxy/windows_power.h"
#include "galaxy/windows_later.h"

#include "galaxy/windows_api.h"

// Its error reports would otherwise carry the SDK headers' paths on the machine that built this into the program.
#define WINRT_NO_SOURCE_LOCATION
#include <winrt/Windows.Devices.Bluetooth.Advertisement.h>
#include <winrt/Windows.Devices.Bluetooth.GenericAttributeProfile.h>
#include <winrt/Windows.Devices.Bluetooth.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Storage.Streams.h>

#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstring>
#include <deque>
#include <iostream>
#include <map>
#include <mutex>
#include <thread>

namespace galaxy::input::switch2_ble {

namespace {

namespace sw = switch_hid;
using namespace winrt::Windows::Devices::Bluetooth;
using namespace winrt::Windows::Devices::Bluetooth::Advertisement;
using namespace winrt::Windows::Devices::Bluetooth::GenericAttributeProfile;
using winrt::Windows::Storage::Streams::Buffer;
using winrt::Windows::Storage::Streams::IBuffer;

constexpr winrt::guid kControllerService{"ab7de9be-89fe-49ad-828f-118f09df7fd0"};
constexpr winrt::guid kCommonInput{"ab7de9be-89fe-49ad-828f-118f09df7fd2"};
constexpr winrt::guid kCommandWrite{"649d4ac9-8eb7-4e6c-af44-1ea54fe5f005"};
constexpr winrt::guid kCommandReply{"c765a961-d9d8-4d36-a20a-5315b111836a"};
constexpr winrt::guid kMotorLeft{"289326cb-a471-485d-a8f4-240c14f18241"};
constexpr winrt::guid kMotorRight{"fa19b0fb-cd1f-46a7-84a1-bbb09e00c149"};
constexpr winrt::guid kMotorPro{"cc483f51-9258-427d-a939-630c31f72b05"};

// A GATT call's longest wait, a command reply's, and the time a late reply may still come in. Each wait is bounded, so
// a set-up that hangs ends and stop() returns (P-287).
constexpr std::chrono::seconds kGattWait{3};
constexpr std::chrono::milliseconds kReplyWait{200};
constexpr std::chrono::milliseconds kLateReply{500};
// Set by stop(): a set-up ends at its next call.
std::atomic<bool> gStopping{false};

// An asynchronous call's result within kGattWait; one that does not finish then is cancelled and is an error.
template <typename Async>
auto bounded(const Async& call) {
    if (gStopping.load(std::memory_order_acquire)) throw winrt::hresult_error(E_ABORT);
    using winrt::Windows::Foundation::AsyncStatus;
    const AsyncStatus status = call.wait_for(kGattWait);
    if (status == AsyncStatus::Started) {
        try {
            call.Cancel();
        } catch (...) {
        }
        throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_TIMEOUT));
    }
    if (status == AsyncStatus::Canceled) throw winrt::hresult_error(E_ABORT);
    return call.GetResults();  // an error's own code, thrown
}

IBuffer to_buffer(std::span<const std::uint8_t> bytes) {
    Buffer buffer(static_cast<std::uint32_t>(bytes.size()));
    std::memcpy(buffer.data(), bytes.data(), bytes.size());
    buffer.Length(static_cast<std::uint32_t>(bytes.size()));
    return buffer;
}

class WinLink final : public Link {
public:
    // Connected and set up, or an exception or null.
    static std::shared_ptr<WinLink> connect(std::uint64_t address, std::uint16_t product, HANDLE changed) {
        auto link = std::make_shared<WinLink>();
        link->changed_ = changed;
        link->device_ = bounded(BluetoothLEDevice::FromBluetoothAddressAsync(address));
        if (link->device_ == nullptr) return nullptr;
        const auto services = bounded(link->device_.GetGattServicesForUuidAsync(kControllerService, BluetoothCacheMode::Uncached));
        if (services.Status() != GattCommunicationStatus::Success || services.Services().Size() == 0u) return nullptr;
        const auto characteristics = bounded(services.Services().GetAt(0).GetCharacteristicsAsync(BluetoothCacheMode::Uncached));
        if (characteristics.Status() != GattCommunicationStatus::Success) return nullptr;
        const winrt::guid motor = product == sw::kJoyCon2LeftProductId    ? kMotorLeft
                                  : product == sw::kJoyCon2RightProductId ? kMotorRight
                                                                          : kMotorPro;
        for (const auto& characteristic : characteristics.Characteristics()) {
            const winrt::guid id = characteristic.Uuid();
            if (id == kCommonInput) link->input_ = characteristic;
            else if (id == kCommandWrite) link->write_ = characteristic;
            else if (id == kCommandReply) link->reply_ = characteristic;
            else if (id == motor) link->motor_ = characteristic;
        }
        if (link->input_ == nullptr || link->write_ == nullptr || link->reply_ == nullptr) return nullptr;
        const std::weak_ptr<WinLink> weak = link;
        link->status_token_ = link->device_.ConnectionStatusChanged([weak](const BluetoothLEDevice& device, const auto&) {
            if (const auto self = weak.lock(); self && device.ConnectionStatus() == BluetoothConnectionStatus::Disconnected) self->lose();
        });
        link->reply_token_ = link->reply_.ValueChanged([weak](const GattCharacteristic&, const GattValueChangedEventArgs& args) {
            if (const auto self = weak.lock()) self->take_reply(args.CharacteristicValue());
        });
        if (bounded(link->reply_.WriteClientCharacteristicConfigurationDescriptorAsync(GattClientCharacteristicConfigurationDescriptorValue::Notify)) !=
            GattCommunicationStatus::Success) {
            return nullptr;
        }
        link->read_calibration(product);
        for (const auto& command : set_up_commands()) link->exchange(command);
        link->input_token_ = link->input_.ValueChanged([weak](const GattCharacteristic&, const GattValueChangedEventArgs& args) {
            if (const auto self = weak.lock()) self->take_report(args.CharacteristicValue());
        });
        if (bounded(link->input_.WriteClientCharacteristicConfigurationDescriptorAsync(GattClientCharacteristicConfigurationDescriptorValue::Notify)) !=
            GattCommunicationStatus::Success) {
            return nullptr;
        }
        return link;
    }

    ~WinLink() override {
        try {
            if (device_ != nullptr) device_.ConnectionStatusChanged(status_token_);
            if (reply_ != nullptr) reply_.ValueChanged(reply_token_);
            if (input_ != nullptr) input_.ValueChanged(input_token_);
            if (device_ != nullptr) device_.Close();
        } catch (...) {
        }
    }

    const Calibration& calibration() const noexcept override { return calibration_; }

    void set_wake(Wake wake, void* context) noexcept override {
        const std::lock_guard lock(lock_);
        wake_ = wake;
        wake_context_ = context;
        if (wake_ != nullptr && (!reports_.empty() || lost_)) wake_(wake_context_);
    }

    bool next_report(std::array<std::uint8_t, 64>& report) noexcept override {
        const std::lock_guard lock(lock_);
        if (reports_.empty()) return false;
        report = reports_.front();
        reports_.pop_front();
        return true;
    }

    bool lost() const noexcept override { return lost_.load(std::memory_order_acquire); }

    void send_motor(std::span<const std::uint8_t, kMotorBytes> value) noexcept override {
        if (motor_ == nullptr || lost()) return;
        try {
            (void)motor_.WriteValueAsync(to_buffer(value), GattWriteOption::WriteWithoutResponse);
        } catch (...) {
        }
    }

private:
    void lose() {
        lost_.store(true, std::memory_order_release);
        const std::lock_guard lock(lock_);
        if (wake_ != nullptr) wake_(wake_context_);
        SetEvent(changed_);
    }

    void take_report(const IBuffer& value) {
        const auto report = usb_report(std::span<const std::uint8_t>(value.data(), value.Length()));
        if (!report) return;
        const std::lock_guard lock(lock_);
        if (reports_.size() >= 32u) reports_.pop_front();
        reports_.push_back(*report);
        if (wake_ != nullptr) wake_(wake_context_);
    }

    void take_reply(const IBuffer& value) { replies_.deliver(std::span<const std::uint8_t>(value.data(), value.Length())); }

    // A command and its reply: empty if none came (a late one is dropped: ReplySlot).
    std::vector<std::uint8_t> exchange(std::span<const std::uint8_t> bytes) {
        replies_.open();
        (void)bounded(write_.WriteValueAsync(to_buffer(bytes), GattWriteOption::WriteWithoutResponse));
        return replies_.wait(kReplyWait);
    }

    void read_calibration(std::uint16_t product) {
        const auto read = [this](std::uint32_t address) { return exchange(flash_read(address)); };
        const auto stick = [](std::span<const std::uint8_t> block, std::size_t at) {
            return sw::parse_switch2_stick_cal(std::span<const std::uint8_t, 9>(block.data() + at, 9));
        };
        auto reply = read(0x13040);
        auto block = flash_block(reply);
        if (!block.empty()) {
            std::array<float, 3> bias{};
            std::memcpy(bias.data(), block.data() + 4, sizeof(bias));
            for (std::size_t i = 0; i < bias.size(); ++i) calibration_.gyro_bias[i] = std::isfinite(bias[i]) ? bias[i] : 0.0f;
        }
        reply = read(0x13080);
        block = flash_block(reply);
        if (!block.empty()) calibration_.left = stick(block, 0x28);
        reply = read(0x130c0);
        block = flash_block(reply);
        if (!block.empty()) calibration_.right = stick(block, 0x28);
        reply = read(0x1fc040);
        block = flash_block(reply);
        if (!block.empty() && block[0] == 0xb2 && block[1] == 0xa1) calibration_.left = stick(block, 2);
        reply = read(0x1fc080);
        block = flash_block(reply);
        if (!block.empty() && block[0] == 0xb2 && block[1] == 0xa1) calibration_.right = stick(block, 2);
        if (product == sw::kGameCubeProductId) {
            reply = read(0x13140);
            block = flash_block(reply);
            if (!block.empty()) calibration_.gamecube_zero = {block[0], block[1]};
        }
    }

    HANDLE changed_ = nullptr;
    BluetoothLEDevice device_{nullptr};
    GattCharacteristic input_{nullptr};
    GattCharacteristic write_{nullptr};
    GattCharacteristic reply_{nullptr};
    GattCharacteristic motor_{nullptr};
    winrt::event_token status_token_{};
    winrt::event_token reply_token_{};
    winrt::event_token input_token_{};
    Calibration calibration_{};
    std::mutex lock_;
    Wake wake_ = nullptr;
    void* wake_context_ = nullptr;
    std::deque<std::array<std::uint8_t, 64>> reports_;
    std::atomic<bool> lost_{false};
    ReplySlot replies_{kLateReply};
};

struct Entry {
    std::uint64_t address = 0;
    std::uint16_t product = 0;
    std::shared_ptr<WinLink> link;
};

struct State {
    std::mutex lock;
    std::condition_variable wake;
    std::thread thread;
    bool stopping = false;
    HANDLE changed = nullptr;
    std::deque<std::pair<std::uint64_t, std::uint16_t>> waiting;
    std::map<std::wstring, Entry> connected;
    // A controller whose set-up failed is not tried again before this time: its advertisements would otherwise queue it
    // again at once, and every try is a full GATT discovery.
    std::map<std::uint64_t, std::chrono::steady_clock::time_point> retry_after;
};
constexpr std::chrono::seconds kRetryAfterFailure{5};
State& state() {
    static State s;
    return s;
}

std::wstring path_of(std::uint64_t address) { return L"ble:" + std::to_wstring(address); }

void run() {
    winrt::init_apartment(winrt::apartment_type::multi_threaded);
    State& s = state();
    std::uint64_t host = 0;
    try {
        const auto adapter = bounded(BluetoothAdapter::GetDefaultAsync());
        if (adapter == nullptr || !adapter.IsLowEnergySupported()) return;
        host = adapter.BluetoothAddress();
    } catch (const winrt::hresult_error&) {
        return;
    }
    BluetoothLEAdvertisementWatcher watcher;
    BluetoothLEManufacturerData filter;
    filter.CompanyId(kManufacturerId);
    watcher.AdvertisementFilter().Advertisement().ManufacturerData().Append(filter);
    watcher.ScanningMode(BluetoothLEScanningMode::Passive);
    watcher.Received([&s, host](const BluetoothLEAdvertisementWatcher&, const BluetoothLEAdvertisementReceivedEventArgs& args) {
        for (const auto& item : args.Advertisement().GetManufacturerDataByCompanyId(kManufacturerId)) {
            const IBuffer data = item.Data();
            const auto advert = parse_advert(std::span<const std::uint8_t>(data.data(), data.Length()), host);
            if (!advert) continue;
            const std::lock_guard lock(s.lock);
            if (s.connected.count(path_of(args.BluetoothAddress())) != 0u) continue;
            if (const auto retry = s.retry_after.find(args.BluetoothAddress());
                retry != s.retry_after.end() && std::chrono::steady_clock::now() < retry->second) {
                continue;
            }
            bool queued = false;
            for (const auto& waiting : s.waiting) queued = queued || waiting.first == args.BluetoothAddress();
            if (!queued) {
                s.waiting.emplace_back(args.BluetoothAddress(), advert->product);
                s.wake.notify_all();
            }
        }
    });
    try {
        watcher.Start();
    } catch (const winrt::hresult_error& error) {
        std::cerr << "[controller] bluetooth LE watcher: 0x" << std::hex << static_cast<std::uint32_t>(error.code()) << std::dec << '\n';
        return;
    }
    std::unique_lock lock(s.lock);
    while (!s.stopping) {
        s.wake.wait_for(lock, std::chrono::seconds(1), [&s] { return s.stopping || !s.waiting.empty(); });
        bool gone = false;
        for (auto it = s.connected.begin(); it != s.connected.end();) {
            if (it->second.link->lost()) {
                it = s.connected.erase(it);
                gone = true;
            } else {
                ++it;
            }
        }
        if (gone) SetEvent(s.changed);
        if (s.stopping || s.waiting.empty()) continue;
        const auto [address, product] = s.waiting.front();
        lock.unlock();
        std::shared_ptr<WinLink> link;
        try {
            link = WinLink::connect(address, product, s.changed);
        } catch (const winrt::hresult_error& error) {
            std::cerr << "[controller] bluetooth LE controller: 0x" << std::hex << static_cast<std::uint32_t>(error.code()) << std::dec << '\n';
        }
        lock.lock();
        s.waiting.pop_front();
        if (link) {
            s.retry_after.erase(address);
            s.connected[path_of(address)] = Entry{address, product, link};
            SetEvent(s.changed);
        } else {
            s.retry_after[address] = std::chrono::steady_clock::now() + kRetryAfterFailure;
        }
    }
    lock.unlock();
    try {
        watcher.Stop();
    } catch (...) {
    }
    lock.lock();
    s.connected.clear();
}

// The Windows Runtime the C++/WinRT calls need (both libraries are delay-loaded, CMakeLists.txt
// nebula_host_delay_loads): RoGetActivationFactory is Windows 8's, RoOriginateLanguageException (every hresult_error)
// Windows 8.1's. Windows 7 has neither, and no Bluetooth LE controllers then.
bool windows_runtime_present() {
    static const bool present =
        ::galaxy::win::system_function<FARPROC>(L"combase.dll", "RoGetActivationFactory") != nullptr &&
        ::galaxy::win::system_function<FARPROC>(L"combase.dll", "RoOriginateLanguageException") != nullptr;
    return present;
}

}  // namespace

void start(void* changed) {
    if (!windows_runtime_present()) return;
    State& s = state();
    const std::lock_guard lock(s.lock);
    if (s.thread.joinable()) return;
    s.changed = changed;
    s.stopping = false;
    gStopping.store(false, std::memory_order_release);
    s.thread = std::thread([] {
        (void)::galaxy::host::set_thread_stack_guarantee();  // ST4: room left for a stack overflow's report
        ::galaxy::win::set_thread_description(GetCurrentThread(), L"nebula-controller-ble");
        run();
    });
}

void stop() {
    State& s = state();
    {
        const std::lock_guard lock(s.lock);
        s.stopping = true;
        gStopping.store(true, std::memory_order_release);
        s.wake.notify_all();
    }
    // Every GATT wait is bounded and a set-up ends at its next call: the worker ends within one wait.
    if (s.thread.joinable()) s.thread.join();
}

std::vector<Found> found() {
    State& s = state();
    const std::lock_guard lock(s.lock);
    std::vector<Found> out;
    for (const auto& [path, entry] : s.connected) out.push_back({path, entry.product});
    return out;
}

std::shared_ptr<Link> link(const std::wstring& path) {
    State& s = state();
    const std::lock_guard lock(s.lock);
    const auto it = s.connected.find(path);
    return it != s.connected.end() ? it->second.link : nullptr;
}

}  // namespace galaxy::input::switch2_ble
