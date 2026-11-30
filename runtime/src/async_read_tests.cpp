// Tests for galaxy/async_read.h (asset_read_async, G6.5): many reads in flight from several threads, each done with its
// bytes in place when its status is seen done (an acquire load of the release store: the thread sanitizer checks the
// pair); reads on one file finish in the order they were made; a missing file is an error status, never a crash; a full
// queue refuses at once and nothing is read for it.
#include "galaxy/async_read.h"

#include <nebula_game_api.h>

#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <mutex>
#include <thread>
#include <vector>

namespace {

int failures = 0;

void expect(bool condition, const char* message) {
    if (!condition) {
        std::cerr << "FAILED: " << message << '\n';
        ++failures;
    }
}

std::int32_t status_of(const std::int32_t& status) {
#if defined(__cpp_lib_atomic_ref)
    return std::atomic_ref<std::int32_t>(const_cast<std::int32_t&>(status)).load(std::memory_order_acquire);
#else  // libc++ without atomic_ref: the compiler's builtin, the same acquire load.
    return __atomic_load_n(&status, __ATOMIC_ACQUIRE);
#endif
}

// The reader's count of reads done reaches `count` (it is raised just after each status is stored).
bool reaches(const galaxy::assets::AsyncReader& reader, std::uint64_t count) {
    const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(20);
    while (reader.done() < count) {
        if (std::chrono::steady_clock::now() > until) {
            return false;
        }
        std::this_thread::yield();
    }
    return true;
}

// A file's byte at `at`: what the stand-in store holds.
std::uint8_t byte_at(std::int32_t file, std::uint64_t at) {
    return static_cast<std::uint8_t>(file * 31 + at * 7 + 3);
}

// The stand-in store: files 1 to 8 of 1 MiB; any other file is missing.
std::int32_t read_store(std::int32_t file, std::uint64_t offset, std::uint32_t size, void* dst, std::uint64_t) {
    constexpr std::uint64_t kLength = 1u << 20;
    if (file < 1 || file > 8 || offset > kLength || kLength - offset < size) {
        return -1;
    }
    auto* out = static_cast<std::uint8_t*>(dst);
    for (std::uint32_t i = 0; i < size; ++i) {
        out[i] = byte_at(file, offset + i);
    }
    return static_cast<std::int32_t>(size);
}

bool wait_done(const std::int32_t& status) {
    const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(20);
    while (status_of(status) == NEBULA_READ_PENDING) {
        if (std::chrono::steady_clock::now() > until) {
            return false;
        }
        std::this_thread::yield();
    }
    return true;
}

void many_in_flight() {
    galaxy::assets::AsyncReader reader(read_store);
    constexpr int kThreads = 4;
    constexpr int kEach = 200;
    constexpr std::uint32_t kSize = 512;
    std::vector<std::vector<std::uint8_t>> buffers(kThreads * kEach, std::vector<std::uint8_t>(kSize));
    std::vector<std::int32_t> statuses(kThreads * kEach, 0);
    std::vector<std::thread> threads;
    std::atomic<int> busy{0};
    for (int t = 0; t < kThreads; ++t) {
        threads.emplace_back([&, t] {
            for (int i = 0; i < kEach; ++i) {
                const int n = t * kEach + i;
                const std::int32_t file = 1 + (n % 8);
                for (;;) {
                    const std::int32_t asked = reader.submit(file, static_cast<std::uint64_t>(n) * 1000u, kSize, buffers[n].data(), &statuses[n]);
                    if (asked != NEBULA_READ_BUSY) {
                        expect(asked == NEBULA_READ_PENDING, "a queued read says pending");
                        break;
                    }
                    busy.fetch_add(1);
                    std::this_thread::yield();
                }
            }
        });
    }
    for (std::thread& thread : threads) {
        thread.join();
    }
    for (int n = 0; n < kThreads * kEach; ++n) {
        if (!wait_done(statuses[n])) {
            expect(false, "every read finishes");
            return;
        }
        expect(status_of(statuses[n]) == static_cast<std::int32_t>(kSize), "a done read's status is its bytes");
        const std::int32_t file = 1 + (n % 8);
        bool same = true;
        for (std::uint32_t i = 0; i < kSize; ++i) {
            same = same && buffers[n][i] == byte_at(file, static_cast<std::uint64_t>(n) * 1000u + i);
        }
        expect(same, "a done read's bytes are in place when its status is seen");
    }
    expect(reaches(reader, static_cast<std::uint64_t>(kThreads * kEach)) && reader.done() == static_cast<std::uint64_t>(kThreads * kEach),
           "each read was done once");
}

void in_order_on_one_file() {
    std::mutex lock;
    std::vector<std::uint64_t> order;
    std::vector<std::uint64_t> asks;
    galaxy::assets::AsyncReader reader([&](std::int32_t file, std::uint64_t offset, std::uint32_t size, void* dst, std::uint64_t asked) {
        {
            const std::lock_guard<std::mutex> guard(lock);
            order.push_back(offset);
            asks.push_back(asked);
        }
        return read_store(file, offset, size, dst, asked);
    });
    constexpr int kReads = 300;
    std::vector<std::int32_t> statuses(kReads, 0);
    std::vector<std::uint8_t> sink(kReads * 64u);
    for (int i = 0; i < kReads; ++i) {
        expect(reader.submit(3, static_cast<std::uint64_t>(i) * 64u, 64u, &sink[i * 64u], &statuses[i], 5000u + i) == NEBULA_READ_PENDING,
               "300 reads fit the queue");
    }
    for (int i = kReads - 1; i >= 0; --i) {
        expect(wait_done(statuses[i]), "every read of the file finishes");
    }
    // The last one's status was seen done, so every earlier one was done before it.
    bool ordered = order.size() == static_cast<std::size_t>(kReads);
    for (int i = 0; ordered && i < kReads; ++i) {
        ordered = order[i] == static_cast<std::uint64_t>(i) * 64u;
    }
    expect(ordered, "reads on one file finish in the order they were made");
    // Each read is given what it was submitted with (the host's step it was asked on, for a drive's latency in steps).
    bool given = asks.size() == static_cast<std::size_t>(kReads);
    for (int i = 0; given && i < kReads; ++i) {
        given = asks[i] == 5000u + static_cast<std::uint64_t>(i);
    }
    expect(given, "each read is given the step it was asked on");
}

void missing_and_past_the_end() {
    galaxy::assets::AsyncReader reader(read_store);
    std::uint8_t buffer[16] = {};
    std::int32_t missing = 0;
    std::int32_t past = 0;
    std::int32_t whole = 0;
    reader.submit(99, 0, sizeof(buffer), buffer, &missing);
    reader.submit(2, (1u << 20) - 8u, sizeof(buffer), buffer, &past);
    reader.submit(2, 0, 0, buffer, &whole);
    expect(wait_done(missing) && status_of(missing) == NEBULA_READ_FAILED, "a missing file is NEBULA_READ_FAILED");
    expect(wait_done(past) && status_of(past) == NEBULA_READ_FAILED, "a read past a file's end is NEBULA_READ_FAILED");
    expect(wait_done(whole) && status_of(whole) == 0, "a read of no bytes is done with 0");
}

void full_queue_refuses() {
    // A reader held in its first read: the queue fills behind it, and the next request is refused at once.
    std::atomic<bool> hold{true};
    std::atomic<bool> holding{false};
    galaxy::assets::AsyncReader reader([&](std::int32_t file, std::uint64_t offset, std::uint32_t size, void* dst, std::uint64_t) {
        holding.store(true);
        while (hold.load()) {
            std::this_thread::yield();
        }
        return read_store(file, offset, size, dst, 0);
    });
    std::vector<std::int32_t> statuses(galaxy::assets::AsyncReader::kCapacity + 2u, 0);
    std::uint8_t buffer[4] = {};
    reader.submit(1, 0, sizeof(buffer), buffer, &statuses[0]);
    while (!holding.load()) {
        std::this_thread::yield();
    }
    for (std::uint32_t i = 1; i <= galaxy::assets::AsyncReader::kCapacity; ++i) {
        expect(reader.submit(1, 0, sizeof(buffer), buffer, &statuses[i]) == NEBULA_READ_PENDING, "the queue takes its capacity");
    }
    const std::uint32_t last = galaxy::assets::AsyncReader::kCapacity + 1u;
    expect(reader.submit(1, 0, sizeof(buffer), buffer, &statuses[last]) == NEBULA_READ_BUSY, "one past the capacity is refused");
    expect(status_of(statuses[last]) == NEBULA_READ_BUSY, "a refused read's status says so");
    hold.store(false);
    for (std::uint32_t i = 0; i < last; ++i) {
        expect(wait_done(statuses[i]) && status_of(statuses[i]) == static_cast<std::int32_t>(sizeof(buffer)), "the queued reads finish");
    }
    expect(reaches(reader, last) && reader.done() == last, "the refused read was never read");
}

}  // namespace

int main() {
    many_in_flight();
    in_order_on_one_file();
    missing_and_past_the_end();
    full_queue_refuses();
    if (failures != 0) {
        std::cerr << failures << " failed\n";
        return 1;
    }
    std::cout << "async read: pass\n";
    return 0;
}
