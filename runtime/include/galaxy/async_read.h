// The game's reads that do not wait (nebula_game_api.h asset_read_async): a request is queued from any thread without a
// lock or a wait, and one reader thread of the host's does the reads in the order they were made, each storing its
// result in the request's status with release ordering (the bytes read, or a negative NEBULA_READ_* error); until then
// the status stays NEBULA_READ_PENDING and the destination belongs to the reader. A full queue refuses at once
// (NEBULA_READ_BUSY): the caller asks again later. G6.5, P-225: a stream's blocks read ahead of its play.
#pragma once

#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <thread>

namespace galaxy::assets {

// The counters each have a cache line (alignas(64)): the padding is the point, so MSVC's note of it is off here.
#if defined(_MSC_VER)
#pragma warning(push)
#pragma warning(disable : 4324)
#endif
class AsyncReader {
public:
    // The read itself, on the reader's thread: the bytes read, or a negative error. `asked`: what the request was submitted
    // with (the host's game step, for a test's drive that answers a number of steps later).
    using Read = std::function<std::int32_t(std::int32_t file, std::uint64_t offset, std::uint32_t size, void* dst,
                                            std::uint64_t asked)>;

    static constexpr std::uint32_t kCapacity = 1024;  // requests waiting at once (a power of two)

    explicit AsyncReader(Read read);
    AsyncReader(const AsyncReader&) = delete;
    AsyncReader& operator=(const AsyncReader&) = delete;
    // Ends the reader: a read under way finishes; what still waits is never read (its status stays NEBULA_READ_PENDING, and
    // its destination is not touched: at the process's end the game's memory may be gone). Then its thread is joined.
    ~AsyncReader();

    // Queues a read and returns at once: *status is NEBULA_READ_PENDING until the reader stores the result, or
    // NEBULA_READ_BUSY now when the queue is full; the same is returned. Any thread; no lock, no wait.
    std::int32_t submit(std::int32_t file, std::uint64_t offset, std::uint32_t size, void* dst, std::int32_t* status,
                        std::uint64_t asked = 0);

    // Reads done so far (tests).
    [[nodiscard]] std::uint64_t done() const noexcept { return done_.load(std::memory_order_acquire); }

private:
    struct Request {
        std::int32_t file;
        std::uint64_t offset;
        std::uint32_t size;
        void* dst;
        std::int32_t* status;
        std::uint64_t asked;
    };
    // A bounded queue of many writers and the one reader (each cell's sequence says whose turn it is).
    struct Cell {
        std::atomic<std::uint64_t> sequence;
        Request request;
    };

    bool push(const Request& request);
    bool pop(Request& request);
    void run();

    Read read_;
    std::unique_ptr<Cell[]> cells_;
    alignas(64) std::atomic<std::uint64_t> head_{0};  // the next cell a writer takes
    alignas(64) std::atomic<std::uint64_t> tail_{0};  // the next cell the reader takes
    alignas(64) std::atomic<std::uint32_t> signal_{0};
    std::atomic<bool> stopping_{false};
    std::atomic<std::uint64_t> done_{0};
    std::thread thread_;
};
#if defined(_MSC_VER)
#pragma warning(pop)
#endif

}  // namespace galaxy::assets
