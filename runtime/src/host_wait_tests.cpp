// galaxy/host_wait.h (P-281): the event pump's block ends at a wake from another thread, never loses a wake that came
// before it, and runs to its bound with none; the display clock's sleep is tried again on EINTR only.
// galaxy/load_wait.h: a scene's load waits while pipelines are made, and gives up on a driver that makes none.
#include "galaxy/host_wait.h"
#include "galaxy/load_wait.h"
#include "galaxy/render_api.h"

#include <atomic>
#include <cerrno>
#include <chrono>
#include <cstdio>
#include <thread>

namespace {

bool expect(bool condition, const char* what) {
    if (!condition) std::printf("FAILED: %s\n", what);
    return condition;
}

}  // namespace

int main() {
    using namespace std::chrono_literals;
    using Clock = std::chrono::steady_clock;
    bool passed = true;

    // No wake: the block runs to its bound (8 ms, the pump's), and says it was not woken.
    {
        galaxy::WakeWait wait;
        const auto began = Clock::now();
        passed &= expect(!wait.wait_for(8ms), "a block with no wake is not woken");
        passed &= expect(Clock::now() - began >= 8ms, "and lasts its bound");
    }

    // A wake from another thread while blocked: the block ends long before its bound (the old pump slept it all out).
    {
        galaxy::WakeWait wait;
        std::atomic<bool> blocking{false};
        std::thread waker([&] {
            while (!blocking.load()) std::this_thread::yield();
            std::this_thread::sleep_for(20ms);
            wait.wake();
        });
        blocking.store(true);
        const auto began = Clock::now();
        const bool woken = wait.wait_for(10s);
        const auto took = Clock::now() - began;
        waker.join();
        passed &= expect(woken, "a wake ends the block");
        passed &= expect(took < 5s, "at once, not at the bound");
    }

    // A wake before the block (an event pushed between the pump's look and its block): kept, the block returns at once.
    {
        galaxy::WakeWait wait;
        wait.wake();
        const auto began = Clock::now();
        passed &= expect(wait.wait_for(10s), "a wake before the block is kept");
        passed &= expect(Clock::now() - began < 5s, "and the block does not wait");
        // Taken by that block: the next one waits again.
        passed &= expect(!wait.wait_for(1ms), "a wake is taken once");
    }

    // A wake cleared before the pump looks (it is about to see what the wake was for): the block waits its bound.
    {
        galaxy::WakeWait wait;
        wait.wake();
        wait.clear();
        passed &= expect(!wait.wait_for(1ms), "a cleared wake does not end the next block");
    }

    // The display clock's sleep: slept again after interruptions, until it sleeps.
    {
        int calls = 0;
        const bool slept = galaxy::sleep_through_interruptions([&] { return ++calls < 3 ? EINTR : 0; });
        passed &= expect(slept && calls == 3, "EINTR sleeps again until the sleep ends");
    }
    // Any other error ends it at once (the old loop slept again on every error: an EINVAL spun its thread for good).
    {
        int calls = 0;
        const bool slept = galaxy::sleep_through_interruptions([&] { ++calls; return EINVAL; });
        passed &= expect(!slept && calls == 1, "EINVAL is not slept again");
    }
    {
        int calls = 0;
        const bool slept = galaxy::sleep_through_interruptions([&] { return ++calls == 1 ? EINTR : EFAULT; });
        passed &= expect(!slept && calls == 2, "an interruption then another error ends at the error");
    }

    // A load's wait for its pipelines.
    {
        const Clock::time_point t0 = Clock::now();
        galaxy::LoadWait none;
        passed &= expect(!none.waits(0u, 5u, t0) && none.waited() == 0ms, "a scene with every pipeline made does not wait");

        // A cold driver cache on a slow PC: 40 passes, one done every 4 s, 160 s in all.
        galaxy::LoadWait slow;
        bool waited = true;
        for (std::uint32_t s = 0u; s < 160u; ++s) {
            waited &= slow.waits(40u - s / 4u, 100u + s / 4u, t0 + std::chrono::seconds(s));
        }
        passed &= expect(waited, "a load whose pipelines keep being made waits for all of them, past 60 s");
        passed &= expect(!slow.waits(0u, 140u, t0 + 160s) && slow.waited() == 160s,
                         "and ends with the last one, its length known");

        // Another load after it counts from its own start.
        passed &= expect(slow.waits(1u, 140u, t0 + 500s) && slow.waited() == 0ms && slow.waits(1u, 140u, t0 + 559s),
                         "the next load's wait begins anew");
        // A driver that never returns: none made for 60 s, whatever is asked for meanwhile.
        passed &= expect(!slow.waits(3u, 140u, t0 + 560s) && slow.waited() == 60s,
                         "with none made for 60 s the load goes on without them");
        galaxy::LoadWait late;
        passed &= expect(late.waits(2u, 0u, t0) && late.waits(1u, 1u, t0 + 59s) && late.waits(1u, 1u, t0 + 118s) &&
                             !late.waits(1u, 1u, t0 + 119s),
                         "one made late starts the 60 s again, once");
    }

    // The start's screen: at once while it compiles; a start that only loads what an earlier one made shows none, unless it takes long.
    {
        const Clock::time_point t0 = Clock::now();
        galaxy::LoadWait start;
        bool screen = false;
        for (std::uint32_t ms = 0u; ms < 620u; ms += 16u) {  // the tracer's 72 passes out of the driver's cache, as measured on the player's PC
            passed &= expect(start.waits(72u - ms / 9u, ms / 9u, t0 + std::chrono::milliseconds(ms)), "the start waits for the passes");
            screen |= galaxy::start_wait_phase(false, start.waited()) != 1u;
        }
        passed &= expect(!screen, "a start with everything in the driver's cache shows no screen, though the title waits");
        passed &= expect(galaxy::start_wait_phase(true, 0ms) == 2u && galaxy::start_wait_phase(true, 600ms) == 2u, "one that compiles shows it from the start");
        passed &= expect(galaxy::start_wait_phase(false, 2999ms) == 1u && galaxy::start_wait_phase(false, 3000ms) == 2u,
                         "and one whose loading takes long shows it after 3 s");
    }

    // What each wait is for, and how far it is.
    {
        galaxy::render::PipelineProgress cold{.done = 100u, .left = 60u, .later = 10u, .traced = 40u, .passes_done = 1u, .passes = 3u};
        passed &= expect(cold.left_for_start() == 73u && cold.left_for_load() == 20u,
                         "the first start waits for all of it, a scene neither for what the tracer alone draws nor for the forms left out");
        passed &= expect(cold.left_for_benchmark() == 63u, "the benchmark for all but the forms left out: none is made during its run");
        passed &= expect(cold.share() == (100u + 256u) * 10000u / (170u + 4u * 256u), "a pass counts as the pipelines made meanwhile");
        cold.warm = true;
        passed &= expect(cold.left_for_start() == 3u, "with every pipeline in the driver's cache it waits for the tracer's passes alone");
        passed &= expect(galaxy::render::PipelineProgress{}.share() == 0u && galaxy::render::PipelineProgress{.done = 5u}.share() == 10000u,
                         "nothing known yet is 0, all made is all");
    }

    if (!passed) return 1;
    std::printf("host wait tests passed\n");
    return 0;
}
