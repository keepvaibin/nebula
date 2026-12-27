// The HID pads' latches (controller_hid.h, P-075, CT7), and a controller that sends 1000 reports a second and more: none of its
// presses is lost, one controller's flood leaves the others and the window's own work their turns, and the worker that reads it
// neither starves the sound device nor falls behind (a player's 1000 Hz pad broke an older version's sound). The last is the real
// thing on Windows: the worker of controller_hid.cpp reads a DualSense's reports from a pipe while the real output plays silence and
// a game's thread reads the pads.

#include "galaxy/controller_hid.h"
#include "galaxy/input/event_slices.h"
#include "galaxy/input/report_burst.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <iostream>
#include <mutex>
#include <span>
#include <vector>

#if defined(_WIN32)
#include "galaxy/audio_device.h"
#include "galaxy/input/co_star.h"
#include "galaxy/wiimote_hid.h"
#include "galaxy/windows_api.h"
#include "galaxy/windows_later.h"

#include <atomic>
#include <chrono>
#include <cmath>
#include <cwchar>
#include <thread>
#include <tlhelp32.h>

// The worker asks these for a motor's stop, player 2's vibration and a seat: no Wii Remote, no second player and no mod here.
namespace galaxy::host {
bool real_wiimote_stop_rumble(std::uint32_t) noexcept {
    return false;
}
CoStarRumble co_star_rumble() noexcept {
    return {};
}
std::uint32_t seat_of(galaxy::input::DeviceKey, bool* in_use) noexcept {
    if (in_use != nullptr) {
        *in_use = false;
    }
    return 0u;
}
}  // namespace galaxy::host
#endif

namespace {

int g_failures = 0;

void expect(bool condition, const char* message) {
    if (!condition) {
        std::cerr << "FAILED: " << message << "\n";
        ++g_failures;
    }
}

using Bytes = std::vector<std::uint8_t>;

// CT7: a trigger pulled and let go between two reads of a pad is pulled for the next read: the digital triggers' bits
// and a normalised trigger's deepest pull are latched, and a read that consumes them starts afresh.
void test_trigger_latch() {
    galaxy::host::HidPadState state;
    state.decoded.left_trigger = false;
    state.trigger_pulled = {true, false};
    galaxy::host::HidPadState read = state;
    galaxy::host::apply_trigger_latch(read);
    expect(read.decoded.left_trigger && !read.decoded.right_trigger, "CT7: a digital trigger tapped between reads is pulled");
    galaxy::host::HidPadState normal;
    normal.decoded.normalized = true;
    normal.decoded.axes[static_cast<std::size_t>(galaxy::input::PadAxis::RightTrigger)] = 0.0f;  // let go by the read
    normal.trigger_peak = {0.1f, 0.8f};
    galaxy::host::apply_trigger_latch(normal);
    expect(normal.decoded.axes[static_cast<std::size_t>(galaxy::input::PadAxis::RightTrigger)] == 0.8f &&
               normal.decoded.axes[static_cast<std::size_t>(galaxy::input::PadAxis::LeftTrigger)] == 0.1f,
           "CT7: a normalised trigger reads its deepest pull since the last read");
    galaxy::host::HidPadState held;
    held.decoded.normalized = true;
    held.decoded.axes[static_cast<std::size_t>(galaxy::input::PadAxis::LeftTrigger)] = 0.9f;
    held.trigger_peak = {0.5f, 0.0f};
    galaxy::host::apply_trigger_latch(held);
    expect(held.decoded.axes[static_cast<std::size_t>(galaxy::input::PadAxis::LeftTrigger)] == 0.9f,
           "CT7: a trigger held deeper than its latch reads as held");
}

// The three ways to read a pad.
void test_reads() {
    using galaxy::host::HidRead;
    namespace pad = galaxy::input::pad;
    galaxy::host::HidPadState kept;
    kept.pressed = pad::bit(pad::kSouthBit);
    kept.trigger_pulled = {true, false};
    kept.gyro_x = 0.5f;
    const galaxy::host::HidPadState looked = galaxy::host::read_hid_pad(kept, HidRead::Look);
    expect(looked.decoded.buttons == 0u && !looked.decoded.left_trigger, "a look gives what is down now, not what was");
    expect(kept.pressed != 0u && kept.gyro_x == 0.5f, "a look takes nothing");
    galaxy::host::HidPadState played = kept;
    const galaxy::host::HidPadState taken = galaxy::host::read_hid_pad(played, HidRead::Take);
    expect(taken.decoded.buttons == pad::bit(pad::kSouthBit) && taken.decoded.left_trigger && taken.gyro_x == 0.5f,
           "P-075: a press between two reads is down for the next");
    expect(galaxy::host::read_hid_pad(played, HidRead::Take).decoded.buttons == 0u, "and once only");
    kept.decoded.buttons = pad::bit(pad::kEastBit);  // still held as the window comes back
    const galaxy::host::HidPadState back = galaxy::host::read_hid_pad(kept, HidRead::Restart);
    expect(back.decoded.buttons == pad::bit(pad::kEastBit) && !back.decoded.left_trigger && back.gyro_x == 0.0f,
           "a press made for another window is nobody's; one still held is held");
    expect(kept.pressed == 0u, "and it does not come later");
}

// 1000 reports a second read 60 times a second: a button or a trigger down in any one report is down for the read after it, once.
void test_flood_keeps_presses() {
    using galaxy::host::HidRead;
    namespace pad = galaxy::input::pad;
    constexpr int kReports = 6000;
    galaxy::host::HidPadState kept;
    int pressed = 0;
    int pulled = 0;
    int reads = 0;
    int read_presses = 0;
    int read_pulls = 0;
    int next_read = 0;
    for (int report = 0; report < kReports; ++report) {
        // A tap one report long, in turn at every place between two reads.
        const bool tap = report % 53 == 7;
        const bool pull = report % 71 == 11;
        galaxy::input::switch_hid::DecodedState decoded{};
        decoded.normalized = true;
        decoded.buttons = tap ? pad::bit(pad::kSouthBit) : 0u;
        decoded.axes[static_cast<std::size_t>(galaxy::input::PadAxis::RightTrigger)] = pull ? 0.75f : 0.0f;
        decoded.axes[0] = static_cast<float>(report) / kReports;
        galaxy::host::keep_hid_report(kept, decoded);
        pressed += tap ? 1 : 0;
        pulled += pull ? 1 : 0;
        if (report * 60 / 1000 >= next_read || report + 1 == kReports) {
            next_read = report * 60 / 1000 + 1;
            ++reads;
            const galaxy::host::HidPadState read = galaxy::host::read_hid_pad(kept, HidRead::Take);
            read_presses += (read.decoded.buttons & pad::bit(pad::kSouthBit)) != 0u ? 1 : 0;
            read_pulls += read.decoded.axes[static_cast<std::size_t>(galaxy::input::PadAxis::RightTrigger)] == 0.75f ? 1 : 0;
            expect(read.decoded.axes[0] == decoded.axes[0], "a read has the newest report's stick");
        }
    }
    expect(reads >= 359 && reads <= 361, "the reads are 60 a second");
    expect(pressed > 100 && read_presses == pressed, "1000 Hz: every one-report press is down for one read");
    expect(pulled > 80 && read_pulls == pulled, "1000 Hz: every one-report trigger pull is there for one read");
}

// A controller whose reports never end gives its turn up after a burst; one with a few is read to the end.
void test_burst() {
    int taken = 0;
    expect(galaxy::input::take_report_burst([&] { ++taken; return taken < 100000; }) && taken == galaxy::input::kReportBurst,
           "a flood stops at the burst and is come back for");
    int left = 3;
    expect(!galaxy::input::take_report_burst([&] { return left-- > 0; }) && left == -1, "a few reports are read to the end");
}

// The SDL host's pump (event_slices.h) with a queue that a 1000 Hz pad keeps filling.
void test_event_slices() {
    struct Event {
        int number;
        bool text;
    };
    std::mutex lock;
    const auto pump = [&lock](int waiting, int text_every, std::vector<int>& seen, std::size_t& longest, bool& locked_ask, bool& kept_text) {
        int next = 1;
        const bool more = galaxy::input::drain_events(
            Event{0, false},
            [&](Event& event) {
                // The game reads the input here: the lock must be free.
                locked_ask = locked_ask || !lock.try_lock();
                if (!locked_ask) lock.unlock();
                if (next >= waiting) return false;
                event = {next, text_every != 0 && next % text_every == 0};
                ++next;
                return true;
            },
            [](const Event& event) { return event.text; },
            [&](std::span<const Event> events) {
                const std::lock_guard<std::mutex> hold(lock);
                longest = std::max(longest, events.size());
                for (std::size_t i = 0; i < events.size(); ++i) {
                    kept_text = kept_text && (!events[i].text || i + 1 == events.size());
                    seen.push_back(events[i].number);
                }
            });
        return more;
    };
    const auto in_order = [](const std::vector<int>& seen) {
        for (std::size_t i = 0; i < seen.size(); ++i) {
            if (seen[i] != static_cast<int>(i)) return false;
        }
        return true;
    };
    for (const int text_every : {0, 7}) {
        for (const int waiting : {1, 2, 63, 64, 65, 200, 1000}) {
            std::vector<int> seen;
            std::size_t longest = 0;
            bool locked = false;
            bool text = true;
            expect(!pump(waiting, text_every, seen, longest, locked, text), "a pump that found the queue's end says so");
            expect(seen.size() == static_cast<std::size_t>(waiting) && in_order(seen), "every event is applied once, in order");
            expect(longest <= 64u && !locked, "the lock is held for a slice, and never while the queue is asked");
            expect(text, "a text is applied before the queue is asked again");
        }
    }
    std::vector<int> seen;
    std::size_t longest = 0;
    bool locked = false;
    bool text = true;
    expect(pump(1 << 30, 0, seen, longest, locked, text), "a flood ends the pump with events left");
    expect(seen.size() >= galaxy::input::kMostEventsAPump && seen.size() < galaxy::input::kMostEventsAPump + 64u && in_order(seen) && !locked,
           "a flood: at most what a pump takes, in order");
}

#if defined(_WIN32)
using Clock = std::chrono::steady_clock;

double ms_since(Clock::time_point start) {
    return std::chrono::duration<double, std::milli>(Clock::now() - start).count();
}

// A DualSense's USB report: its number in the left stick (0 to 65535, round), Cross, a slow turn and gravity.
std::array<std::uint8_t, 64> dualsense_report(std::uint32_t number, bool cross) {
    std::array<std::uint8_t, 64> report{};
    report[0] = 0x01;
    std::uint8_t* const p = report.data() + 1;
    p[0] = static_cast<std::uint8_t>(number);
    p[1] = static_cast<std::uint8_t>(number >> 8);
    p[2] = p[3] = 0x80;
    p[7] = static_cast<std::uint8_t>(0x08 | (cross ? 0x20 : 0x00));
    p[15] = 40;
    p[22] = 0x20;  // 8192: 1 g up the first axis
    const std::uint32_t clock = number * 3000u;
    for (int i = 0; i < 4; ++i) p[27 + i] = static_cast<std::uint8_t>(clock >> (8 * i));
    p[32] = 0x80;  // no finger
    return report;
}

std::uint32_t number_of(const galaxy::host::HidPadState& pad) {
    const auto raw = [](float value) { return static_cast<std::uint32_t>(std::lround(value * (value >= 0.0f ? 127.0f : 128.0f)) + 128) & 0xffu; };
    return raw(pad.decoded.axes[0]) | (raw(-pad.decoded.axes[1]) << 8);
}

// The CPU time the thread of this name has used, in milliseconds.
double thread_cpu_ms(const wchar_t* wanted) {
    double used = 0.0;
    const HANDLE list = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
    THREADENTRY32 entry{};
    entry.dwSize = sizeof(entry);
    for (BOOL more = Thread32First(list, &entry); more; more = Thread32Next(list, &entry)) {
        if (entry.th32OwnerProcessID != GetCurrentProcessId()) continue;
        const HANDLE thread = OpenThread(THREAD_QUERY_LIMITED_INFORMATION, FALSE, entry.th32ThreadID);
        if (thread == nullptr) continue;
        PWSTR name = nullptr;
        FILETIME made{}, ended{}, kernel{}, user{};
        if (SUCCEEDED(galaxy::win::get_thread_description(thread, &name)) && name != nullptr && std::wcscmp(name, wanted) == 0 &&
            GetThreadTimes(thread, &made, &ended, &kernel, &user)) {
            const auto ticks = [](const FILETIME& time) { return (static_cast<std::uint64_t>(time.dwHighDateTime) << 32) | time.dwLowDateTime; };
            used += static_cast<double>(ticks(kernel) + ticks(user)) / 1e4;
        }
        LocalFree(name);
        CloseHandle(thread);
    }
    CloseHandle(list);
    return used;
}

// One report to the pipe, which never waits: false when the worker has left it full (512 reports).
bool send_report(HANDLE pad, const std::array<std::uint8_t, 64>& report) {
    DWORD wrote = 0;
    return WriteFile(pad, report.data(), static_cast<DWORD>(report.size()), &wrote, nullptr) && wrote == report.size();
}

struct FloodResult {
    std::uint64_t reports = 0;
    int dropped = 0;  // the pipe was full
    int taps = 0;
    int lost_taps = 0;
    double slowest_tap_ms = 0.0;  // from its report to the game's read of it
    std::uint32_t most_behind = 0;  // reports sent and not yet in what a read gave, at the worst
    double worker_cpu = 0.0;  // of one processor, 0 to 1
    std::uint64_t underruns = 0;
    double longest_render_gap_ms = 0.0;
    bool ended_on_last = false;
};

// `rate` reports a second for `seconds`, the game's thread reading 120 times a second and the output playing.
FloodResult flood(HANDLE pad, int rate, double seconds, galaxy::host::AudioDevice& device, const std::atomic<std::int64_t>& longest_gap_ns) {
    using galaxy::host::HidRead;
    namespace pad_bits = galaxy::input::pad;
    FloodResult result;
    std::atomic<std::uint32_t> sent{0};
    std::atomic<int> taps_taken{0};
    std::atomic<bool> game_down{false};  // the button as the game last read it
    std::atomic<bool> done{false};
    static std::uint32_t s_number = 0;  // goes on over the floods, so a stale state is never taken for a new one
    const std::uint32_t first = s_number;
    sent = first;
    std::uint32_t most_behind = 0;
    std::thread game([&] {
        std::vector<galaxy::host::HidPadState> pads;
        bool down = false;
        const Clock::time_point began = Clock::now();
        for (std::int64_t step = 1; !done.load(std::memory_order_acquire); ++step) {
            std::this_thread::sleep_until(began + std::chrono::microseconds(step * 8333));
            const std::uint32_t newest = sent.load(std::memory_order_acquire);
            if (galaxy::host::read_hid_pads(pads, HidRead::Take) != 1u) continue;
            const bool now_down = (pads[0].decoded.buttons & pad_bits::bit(pad_bits::kSouthBit)) != 0u;
            if (now_down && !down) taps_taken.fetch_add(1, std::memory_order_acq_rel);
            down = now_down;
            game_down.store(down, std::memory_order_release);
            const auto behind = static_cast<std::int16_t>(static_cast<std::uint16_t>(newest - number_of(pads[0])));
            most_behind = std::max(most_behind, static_cast<std::uint32_t>(std::max<int>(behind, 0)));
        }
    });
    const double cpu_before = thread_cpu_ms(L"nebula-controller-hid");
    const std::uint64_t underruns_before = device.report().underruns;
    const HANDLE timer = CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
    const Clock::time_point began = Clock::now();
    Clock::time_point tapped = began;
    bool waiting = false;
    const auto count = static_cast<std::uint32_t>(rate * seconds);
    for (std::uint32_t i = 1; i <= count;) {
        const auto due = std::min(count, static_cast<std::uint32_t>(ms_since(began) * rate / 1000.0));
        for (; i <= due; ++i) {
            // A tap is down for one report; the next one waits for the game to have had the last, or for it to be lost, and to
            // have read the button up since: two presses with no read between them are one to any game (its thread stood still
            // for longer than that on a full PC, and the second was counted as lost).
            if (waiting && taps_taken.load(std::memory_order_acquire) == result.taps - result.lost_taps) {
                waiting = false;
                result.slowest_tap_ms = std::max(result.slowest_tap_ms, ms_since(tapped));
            } else if (waiting && ms_since(tapped) > 700.0) {
                waiting = false;
                ++result.lost_taps;
            }
            const bool tap = !waiting && !game_down.load(std::memory_order_acquire) && ms_since(tapped) > 20.0 && i + 1 < count;
            result.dropped += send_report(pad, dualsense_report(++s_number, tap)) ? 0 : 1;
            sent.store(s_number, std::memory_order_release);
            if (tap) {
                waiting = true;
                ++result.taps;
                tapped = Clock::now();
            }
        }
        LARGE_INTEGER until{};
        until.QuadPart = -5'000;  // half a millisecond
        if (timer == nullptr || !SetWaitableTimerEx(timer, &until, 0, nullptr, nullptr, nullptr, 0)) {
            Sleep(1);
        } else {
            WaitForSingleObject(timer, 100);
        }
    }
    const double took_ms = ms_since(began);
    result.worker_cpu = (thread_cpu_ms(L"nebula-controller-hid") - cpu_before) / took_ms;
    // The last tap and the last report are there within a moment of the flood's end.
    std::vector<galaxy::host::HidPadState> pads;
    const Clock::time_point ended = Clock::now();
    do {
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
        result.ended_on_last = galaxy::host::read_hid_pads(pads, HidRead::Look) == 1u && number_of(pads[0]) == (s_number & 0xffffu) &&
                               taps_taken.load(std::memory_order_acquire) == result.taps - result.lost_taps;
    } while (!result.ended_on_last && ms_since(ended) < 700.0);
    done.store(true, std::memory_order_release);
    game.join();
    if (timer != nullptr) CloseHandle(timer);
    result.lost_taps += result.ended_on_last ? 0 : 1;
    result.reports = s_number - first;
    result.most_behind = most_behind;
    result.underruns = device.report().underruns - underruns_before;
    result.longest_render_gap_ms = static_cast<double>(longest_gap_ns.load()) / 1e6;
    return result;
}

void test_flood_beside_sound() {
    // The controller: a pipe that keeps whole reports, as the system's HID queue does.
    const std::wstring name = L"\\\\.\\pipe\\nebula-controller-flood-" + std::to_wstring(GetCurrentProcessId());
    const HANDLE pad = CreateNamedPipeW(name.c_str(), PIPE_ACCESS_DUPLEX, PIPE_TYPE_MESSAGE | PIPE_READMODE_MESSAGE | PIPE_NOWAIT | PIPE_REJECT_REMOTE_CLIENTS,
                                        1, 512 * 64, 512 * 64, 0, nullptr);
    const HANDLE reader = CreateFileW(name.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, FILE_FLAG_OVERLAPPED, nullptr);
    DWORD mode = PIPE_READMODE_MESSAGE;
    if (pad == INVALID_HANDLE_VALUE || reader == INVALID_HANDLE_VALUE || !SetNamedPipeHandleState(reader, &mode, nullptr, nullptr)) {
        expect(false, "the flood's pipe opens");
        return;
    }
    galaxy::host::detail::set_only_hid_pad_for_tests(reader);
    galaxy::host::ensure_controller_hid_started();

    // The sound: silence, made as the game's sound frame is, with a tenth of its time spent making it.
    std::atomic<std::int64_t> last_ns{0};
    std::atomic<std::int64_t> longest_gap_ns{0};
    std::atomic<std::uint64_t> frames{0};
    auto device = galaxy::host::open_audio_device();
    // By its address: device.reset() empties `device` first and only then waits for the last sound frame, which may be running.
    galaxy::host::AudioDevice* const output = device.get();
    device->start([&, output](float* out, std::uint32_t count, std::uint32_t rate) {
        const auto began = Clock::now();
        const std::int64_t now = std::chrono::duration_cast<std::chrono::nanoseconds>(began.time_since_epoch()).count();
        const std::int64_t last = last_ns.exchange(now);
        if (last != 0 && now - last > longest_gap_ns.load()) longest_gap_ns.store(now - last);
        std::fill_n(out, static_cast<std::size_t>(count) * output->speakers().size(), 0.0f);
        frames += count;
        while (ms_since(began) < 100.0 * count / rate) {
        }
    });
    std::this_thread::sleep_for(std::chrono::milliseconds(400));  // the output's own start

    // Without an endpoint (GitHub's machines) the host's clock pulls the sound and nobody hears it: a gap there is the shared
    // machine's own, up to 90 ms three times in a row, so only a long one counts.
    const double longest_gap_ms = device->report().opens != 0u ? 60.0 : 400.0;
    // No press may ever be lost. The times are of a shared machine: what the code is answerable for shows in the best of three.
    struct Case {
        int rate;
        double seconds;
        std::uint32_t most_behind;  // reports: 30 ms of them
        double most_cpu;
    };
    for (const Case& run : {Case{1000, 2.0, 30u, 0.10}, Case{8000, 1.0, 240u, 0.45}}) {
        bool good = false;
        for (int attempt = 0; attempt < 3 && !good; ++attempt) {
            longest_gap_ns = 0;
            const FloodResult result = flood(pad, run.rate, run.seconds, *device, longest_gap_ns);
            std::printf("%d reports a second: %llu reports, %d dropped, %d taps, %d lost, slowest %.1f ms, most behind %u, worker %.1f %% of a processor, "
                        "%llu under-runs, longest render gap %.1f ms\n",
                        run.rate, static_cast<unsigned long long>(result.reports), result.dropped, result.taps, result.lost_taps, result.slowest_tap_ms,
                        result.most_behind, result.worker_cpu * 100.0, static_cast<unsigned long long>(result.underruns),
                        result.longest_render_gap_ms);
            expect(result.dropped == 0, "a flood: the worker keeps up with the reports");
            expect(result.taps >= 10 && result.lost_taps == 0, "a flood: every press reaches the game");
            good = result.underruns == 0u && result.longest_render_gap_ms < longest_gap_ms && result.most_behind <= run.most_behind &&
                   result.slowest_tap_ms < 50.0 && result.worker_cpu < run.most_cpu;
        }
        expect(good, "a flood: no under-run, the game's reads up to date and the worker's cost bounded");
    }
    // A stall's backlog: many reports waiting at once are read to the last, a burst at a time.
    std::uint32_t last = 0;
    for (std::uint32_t i = 1; i <= 300; ++i) {
        last = 0x5000u + i;
        expect(send_report(pad, dualsense_report(last, false)), "a backlog of 300 reports is kept");
    }
    std::vector<galaxy::host::HidPadState> pads;
    bool read_all = false;
    for (const Clock::time_point sent = Clock::now(); !read_all && ms_since(sent) < 500.0;) {
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
        read_all = galaxy::host::read_hid_pads(pads, galaxy::host::HidRead::Look) == 1u && number_of(pads[0]) == last;
    }
    expect(read_all, "a backlog is read to its last report");
    expect(frames.load() > 0u, "the sound ran");
    device.reset();
}
#endif

}  // namespace

int main() {
    test_trigger_latch();
    test_reads();
    test_flood_keeps_presses();
    test_burst();
    test_event_slices();
#if defined(_WIN32)
    test_flood_beside_sound();
#endif
    if (g_failures != 0) {
        std::cerr << g_failures << " check(s) failed\n";
        return 1;
    }
    std::cout << "controller hid tests passed\n";
    return 0;
}
