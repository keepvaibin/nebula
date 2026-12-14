#include "galaxy/async_read.h"
#include "galaxy/windows_power.h"

#include <nebula_game_api.h>

#include <utility>

namespace galaxy::assets {

namespace {

// A read's status, stored for the game's acquire load. libc++ without atomic_ref (Android NDK r28): the compiler's builtin,
// the same store (save_files.cpp's store_status does the same).
void store_status(std::int32_t* status, std::int32_t value, std::memory_order order) noexcept {
#if defined(__cpp_lib_atomic_ref)
    std::atomic_ref<std::int32_t>(*status).store(value, order);
#else
    __atomic_store_n(status, value, order == std::memory_order_release ? __ATOMIC_RELEASE : __ATOMIC_RELAXED);
#endif
}

}  // namespace

AsyncReader::AsyncReader(Read read) : read_(std::move(read)), cells_(new Cell[kCapacity]) {
    for (std::uint32_t i = 0; i < kCapacity; ++i) {
        cells_[i].sequence.store(i, std::memory_order_relaxed);
    }
    thread_ = std::thread([this] { run(); });
}

AsyncReader::~AsyncReader() {
    stopping_.store(true, std::memory_order_release);
    signal_.fetch_add(1u, std::memory_order_release);
    signal_.notify_one();
    if (thread_.joinable()) {
        thread_.join();
    }
}

bool AsyncReader::push(const Request& request) {
    std::uint64_t at = head_.load(std::memory_order_relaxed);
    for (;;) {
        Cell& cell = cells_[at & (kCapacity - 1u)];
        const std::uint64_t sequence = cell.sequence.load(std::memory_order_acquire);
        if (sequence == at) {
            if (head_.compare_exchange_weak(at, at + 1u, std::memory_order_relaxed)) {
                cell.request = request;
                cell.sequence.store(at + 1u, std::memory_order_release);
                return true;
            }
        } else if (sequence < at) {
            return false;  // the reader has not taken this cell's last request yet: full
        } else {
            at = head_.load(std::memory_order_relaxed);
        }
    }
}

bool AsyncReader::pop(Request& request) {
    const std::uint64_t at = tail_.load(std::memory_order_relaxed);
    Cell& cell = cells_[at & (kCapacity - 1u)];
    if (cell.sequence.load(std::memory_order_acquire) != at + 1u) {
        return false;
    }
    request = cell.request;
    cell.sequence.store(at + kCapacity, std::memory_order_release);
    tail_.store(at + 1u, std::memory_order_relaxed);
    return true;
}

std::int32_t AsyncReader::submit(std::int32_t file, std::uint64_t offset, std::uint32_t size, void* dst, std::int32_t* status,
                                 std::uint64_t asked) {
    store_status(status, NEBULA_READ_PENDING, std::memory_order_relaxed);
    if (!push(Request{file, offset, size, dst, status, asked})) {
        store_status(status, NEBULA_READ_BUSY, std::memory_order_release);
        return NEBULA_READ_BUSY;
    }
    signal_.fetch_add(1u, std::memory_order_release);
    signal_.notify_one();
    return NEBULA_READ_PENDING;
}

void AsyncReader::run() {
#if defined(_WIN32)
    (void)::galaxy::host::set_thread_stack_guarantee();  // ST4: room left for a stack overflow's report
#endif
    for (;;) {
        const std::uint32_t seen = signal_.load(std::memory_order_acquire);
        Request request{};
        bool any = false;
        while (!stopping_.load(std::memory_order_acquire) && pop(request)) {
            any = true;
            std::int32_t result = read_(request.file, request.offset, request.size, request.dst, request.asked);
            if (result < 0) {
                result = NEBULA_READ_FAILED;
            }
            store_status(request.status, result, std::memory_order_release);
            done_.fetch_add(1u, std::memory_order_release);
        }
        if (stopping_.load(std::memory_order_acquire)) {
            return;
        }
        if (!any) {
            signal_.wait(seen, std::memory_order_acquire);
        }
    }
}

}  // namespace galaxy::assets
