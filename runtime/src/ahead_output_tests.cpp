// GH/84: the sound made ahead of the device (ahead_output.h). A device and a maker on a clock of the test's own: the
// device takes 64, 128, 256 or 512 frames at 44.1 and 48 kHz, in uneven amounts, in bursts, with stalls of the maker put
// in and with its clock off the maker's; what it plays is checked frame by frame. Then the same two sides on real
// threads, without a clock. No sound is played.
#include "galaxy/ahead_output.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <new>
#include <random>
#include <thread>
#include <vector>

#if defined(__SANITIZE_ADDRESS__) || defined(__SANITIZE_THREAD__)
#define NEBULA_SANITIZER_OWNS_NEW 1
#elif defined(__has_feature)
#if __has_feature(address_sanitizer) || __has_feature(thread_sanitizer)
#define NEBULA_SANITIZER_OWNS_NEW 1
#endif
#endif
#ifndef NEBULA_SANITIZER_OWNS_NEW
#define NEBULA_SANITIZER_OWNS_NEW 0
#endif

namespace {
std::atomic<std::uint64_t> g_allocations{0u};
}
#if !NEBULA_SANITIZER_OWNS_NEW
void* operator new(std::size_t size) {
    g_allocations.fetch_add(1u, std::memory_order_relaxed);
    if (void* const p = std::malloc(size != 0u ? size : 1u)) {
        return p;
    }
    throw std::bad_alloc();
}
void operator delete(void* p) noexcept { std::free(p); }
void operator delete(void* p, std::size_t) noexcept { std::free(p); }
#endif

namespace {

using galaxy::host::AheadOutput;
using galaxy::host::AheadPolicy;

int g_failures = 0;

void expect(bool ok, const char* what, double value) {
    if (!ok) {
        ++g_failures;
        std::printf("FAIL %s (%g)\n", what, value);
    }
}

constexpr std::int64_t kMs = 1'000'000;
constexpr std::int64_t kSecond = 1'000'000'000;

// The maker and the device of one output on the test's clock. The maker makes a block as soon as one is wanted, each
// taking `cost(now)`; the device takes `ask(n)` frames at its n-th pull, `gap(n)` after the one before. A frame's value is
// its number, so what is played says which frames were heard, in what order and at what gain.
struct Scene {
    std::uint32_t rate = 48000u;
    std::uint32_t device_frames = 256u;  // SDL's buffer, as the device names it
    std::uint32_t system_frames = 0u;    // what the system plays while the next round is taken (0: device_frames)
    std::function<std::uint32_t(std::uint64_t)> ask;
    std::function<std::int64_t(std::uint64_t)> gap;  // ns to the next pull; unset: the time the frames last
    std::function<std::int64_t(std::int64_t)> cost = [](std::int64_t) { return 300'000; };
    std::function<bool(std::uint64_t)> takes;  // whether the stream takes the n-th pull's frames; unset: it does
    double drift = 1.0;                        // the device's clock against the maker's
    std::int64_t first_pull_ns = 0;            // the device starts this long after the maker
};

struct Played {
    std::uint64_t frames = 0u;       // taken by the device
    std::uint64_t silent = 0u;       // of them, played as silence for want of frames, after the first sound
    std::uint64_t shorts_late = 0u;  // cuts in the second half
    std::uint64_t lost = 0u;         // frames made and never heard, but those of a refused write
    std::uint64_t repeated = 0u;
    float largest_step = 0.0f;       // between neighbouring frames' gains
    std::uint32_t most_held = 0u;
    double most_latency_ms = 0.0;    // the ring's part, after the start
    double latency_error = 0.0;      // queued() against when the frame was heard, in frames, the largest
    std::int64_t first_ns = -1;      // the first sound
};

Played run(AheadOutput& out, const Scene& scene, std::int64_t length_ns) {
    out.open(scene.rate, scene.device_frames);
    Played played;
    std::int64_t now = scene.first_pull_ns, maker_free = 0;
    std::uint64_t made = 0u, next = 0u, pulls = 0u, shorts_half = 0u;
    float last_gain = 0.0f;
    std::vector<std::int64_t> heard_claim;  // for each block, when queued() says it is heard
    const std::uint32_t block = std::max(scene.rate / 200u, 1u);
    bool building = false;
    const auto ns = [&](double frames) { return static_cast<std::int64_t>(frames * 1e9 / scene.rate); };
    // The device's buffer ends: it takes the next one while this one still plays.
    std::int64_t plays_until = now + ns(scene.system_frames != 0u ? scene.system_frames : scene.device_frames);
    while (now < length_ns) {
        // The maker's time up to this pull. A block counts as made when its cost has passed.
        while (true) {
            if (!building) {
                if (out.held() >= out.target()) {
                    maker_free = std::max(maker_free, now);
                    break;
                }
                heard_claim.push_back(std::max(maker_free, std::int64_t{0}) + ns(out.queued(maker_free)));
                maker_free += scene.cost(maker_free);
                building = true;
            }
            if (maker_free > now) {
                break;
            }
            const bool one = out.make_block([&](float* to, std::uint32_t frames) {
                for (std::uint32_t i = 0u; i < frames; ++i, ++made) {
                    to[i * 2u] = 1.0f;
                    to[i * 2u + 1u] = static_cast<float>(made % 4096u);
                }
                return 2u;
            });
            building = false;
            if (!one) {
                // Wanted, but there is no room for a whole block until the device has taken more of the oldest.
                expect(out.held() + block > out.capacity(), "a block wanted is made", static_cast<double>(made));
                heard_claim.pop_back();
                maker_free = std::max(maker_free, now);
                break;
            }
        }
        played.most_held = std::max(played.most_held, out.held());
        if (played.first_ns >= 0) {
            played.most_latency_ms = std::max(played.most_latency_ms, out.held() * 1e3 / scene.rate);
        }
        const std::uint32_t frames = scene.ask(pulls);
        const bool takes = !scene.takes || scene.takes(pulls);
        const std::uint64_t shorts = out.shorts();
        std::uint32_t got = 0u;
        out.pull(now, frames, 0u, frames, [&](const float* samples, std::uint32_t count, std::uint32_t channels) {
            expect(channels == 2u, "the layout it was made in", channels);
            for (std::uint32_t i = 0u; i < count; ++i, ++got) {
                const float gain = samples[i * 2u];
                // The frame's number, where the gain lets it be read.
                if (gain > 0.05f) {
                    const auto number = static_cast<std::uint32_t>(std::lround(samples[i * 2u + 1u] / gain)) % 4096u;
                    const std::uint32_t wanted = static_cast<std::uint32_t>(next % 4096u);
                    if (number != wanted) {
                        ((number + 4096u - wanted) % 4096u < 2048u ? played.lost : played.repeated) += 1u;
                    }
                }
                if (takes) {
                    played.largest_step = std::max(played.largest_step, std::fabs(gain - last_gain));
                    last_gain = gain;
                }
                if (next % block == 0u && takes) {
                    const std::int64_t heard = std::max(plays_until, now) + ns(got);
                    const double error = static_cast<double>(heard - heard_claim[static_cast<std::size_t>(next / block)]) * scene.rate / 1e9;
                    // The frames made before the output first played, and after a cut, wait for a target: not told ahead.
                    if (played.first_ns >= 0 && out.shorts() == 0u && now - played.first_ns > 500 * kMs) {
                        played.latency_error = std::max(played.latency_error, std::fabs(error));
                    }
                }
                ++next;
            }
            return takes;
        });
        if (got != 0u && played.first_ns < 0) {
            played.first_ns = now;
        }
        if (got < frames) {
            if (played.first_ns >= 0) {
                played.silent += frames - got;
                played.largest_step = std::max(played.largest_step, last_gain);  // to silence
                last_gain = 0.0f;
            }
        }
        if (!takes) {
            played.largest_step = std::max(played.largest_step, 0.0f);
            last_gain = 0.0f;
        }
        plays_until = std::max(plays_until, now) + ns(frames / scene.drift);
        played.frames += frames;
        if (now < length_ns / 2) {
            shorts_half = out.shorts();
        }
        (void)shorts;
        const std::int64_t step = scene.gap ? scene.gap(pulls) : ns(frames / scene.drift);
        now += step;
        ++pulls;
    }
    played.shorts_late = out.shorts() - shorts_half;
    return played;
}

// What the callback did before: each pull's frames made inside it. The pulls the sound came too late for.
std::uint64_t late_inside_the_callback(const Scene& scene, std::int64_t length_ns) {
    std::uint64_t late = 0u, pulls = 0u;
    for (std::int64_t now = 0; now < length_ns; ++pulls) {
        const std::uint32_t frames = scene.ask(pulls);
        const std::int64_t lasts = static_cast<std::int64_t>(frames) * kSecond / scene.rate;
        const std::int64_t took = scene.cost(now);
        late += took > lasts ? 1u : 0u;
        now += std::max(lasts, took);
    }
    return late;
}

const std::uint32_t kAsks[] = {64u, 128u, 256u, 512u};
const std::uint32_t kRates[] = {44100u, 48000u};

// A sound frame slower than the device's buffer ten times a second: 15 ms.
std::function<std::int64_t(std::int64_t)> slow_frames() {
    return [next = std::int64_t{100 * kMs}](std::int64_t now) mutable {
        if (now < next) {
            return std::int64_t{300'000};
        }
        next += 100 * kMs;
        return 15 * kMs;
    };
}

void test_steady() {
    for (const std::uint32_t rate : kRates) {
        for (const std::uint32_t ask : kAsks) {
            Scene scene;
            scene.rate = rate;
            scene.device_frames = ask;
            scene.ask = [ask](std::uint64_t) { return ask; };
            AheadOutput out;
            const Played played = run(out, scene, 20 * kSecond);
            expect(out.shorts() == 0u && played.silent == 0u, "steady: nothing missing", static_cast<double>(played.silent));
            expect(played.lost == 0u && played.repeated == 0u, "steady: every frame once, in order", static_cast<double>(played.lost));
            expect(played.largest_step <= 1.0f / static_cast<float>(rate / 200u) + 1e-4f, "steady: no step", played.largest_step);
            // Over what the device takes at once, 10 ms and at most a block of 5 ms.
            expect(played.most_latency_ms <= ask * 1e3 / rate + 15.1, "steady: no more kept than the cover", played.most_latency_ms);
            expect(out.asked() == ask, "steady: what the device takes at once, measured", out.asked());
            expect(out.lowest() >= rate / 200u && out.lowest() <= rate / 50u, "steady: the low water, measured", out.lowest());
            expect(played.latency_error <= 4.0, "steady: queued() says when a frame is heard", played.latency_error);
            expect(played.first_ns >= 0 && played.first_ns < 60 * kMs, "steady: the first sound within 60 ms", played.first_ns / 1e6);
        }
    }
}

void test_slow_frames() {
    for (const std::uint32_t rate : kRates) {
        for (const std::uint32_t ask : kAsks) {
            Scene scene;
            scene.rate = rate;
            scene.device_frames = ask;
            scene.ask = [ask](std::uint64_t) { return ask; };
            scene.cost = slow_frames();
            AheadOutput out;
            const Played played = run(out, scene, 60 * kSecond);
            expect(out.shorts() <= 2u, "slow frames: at most the first two cut the sound", static_cast<double>(out.shorts()));
            expect(played.shorts_late == 0u, "slow frames: then none", static_cast<double>(played.shorts_late));
            expect(played.lost == 0u && played.repeated == 0u, "slow frames: every frame once, in order", static_cast<double>(played.lost));
            expect(played.largest_step <= 1.0f / static_cast<float>(rate / 200u) + 1e-4f, "slow frames: no step", played.largest_step);
            expect(out.target() <= ask + rate / 25u, "slow frames: 40 ms of cover at most", out.target());
            // The same frames made inside the callback, as they were.
            scene.cost = slow_frames();
            const std::uint64_t before = late_inside_the_callback(scene, 60 * kSecond);
            expect(before > 550u, "slow frames: made in the callback, they were late", static_cast<double>(before));
        }
    }
}

void test_uneven_and_bursts() {
    for (const std::uint32_t rate : kRates) {
        // 32 to 1024 frames at a time.
        std::mt19937 random(7u);
        Scene uneven;
        uneven.rate = rate;
        uneven.device_frames = 512u;
        uneven.ask = [&random](std::uint64_t) { return 32u + static_cast<std::uint32_t>(random() % 993u); };
        AheadOutput out;
        Played played = run(out, uneven, 60 * kSecond);
        expect(out.shorts() <= 1u && played.shorts_late == 0u, "uneven: filled for the most it takes", static_cast<double>(out.shorts()));
        expect(played.lost == 0u && played.repeated == 0u, "uneven: every frame once, in order", static_cast<double>(played.lost));
        // Three at once, then nothing for as long as they last (a PipeWire quantum larger than SDL's buffer).
        Scene bursts;
        bursts.rate = rate;
        bursts.device_frames = 256u;
        bursts.system_frames = 768u;
        bursts.ask = [](std::uint64_t) { return 256u; };
        bursts.gap = [rate](std::uint64_t n) { return n % 3u == 2u ? 3ll * 256 * kSecond / rate : 0ll; };
        played = run(out, bursts, 60 * kSecond);
        expect(out.shorts() == 0u && out.asked() == 768u, "bursts: three takes at once are one, known before the first sound", out.asked());
        expect(out.target() == 768u + rate / 100u, "bursts: no more cover than a steady device's", out.target());
        expect(played.latency_error <= 4.0, "bursts: queued() says when a frame is heard", played.latency_error);
        expect(played.lost == 0u && played.repeated == 0u, "bursts: every frame once, in order", static_cast<double>(played.lost));
        // The ring filled for one buffer before the device starts, as at every open: the first round is not cut either.
        // Four at once, a quantum of 1024.
        bursts.system_frames = 1024u;
        bursts.gap = [rate](std::uint64_t n) { return n % 4u == 3u ? 4ll * 256 * kSecond / rate : 0ll; };
        bursts.first_pull_ns = 100 * kMs;
        played = run(out, bursts, 5 * kSecond);
        expect(out.shorts() == 0u, "bursts: the first round of a filled ring is not cut", static_cast<double>(out.shorts()));
    }
}

// A stall no cover is meant for: the sound ends in a fall, comes back in a rise, and nothing made is lost.
void test_long_stall() {
    Scene scene;
    scene.device_frames = 128u;
    scene.ask = [](std::uint64_t) { return 128u; };
    bool stalled = false;
    scene.cost = [&stalled](std::int64_t now) {
        if (now > 2 * kSecond && !stalled) {
            stalled = true;
            return 200 * kMs;
        }
        return std::int64_t{300'000};
    };
    AheadOutput out;
    const Played played = run(out, scene, 5 * kSecond);
    expect(out.shorts() == 1u, "a long stall: one cut, not one a pull", static_cast<double>(out.shorts()));
    expect(played.silent > 48u * 150u && played.silent < 48u * 260u, "a long stall: silence while it lasts", static_cast<double>(played.silent));
    expect(played.largest_step <= 1.0f / 240.0f + 1e-4f, "a long stall: a fall and a rise, no step", played.largest_step);
    expect(played.lost == 0u && played.repeated == 0u, "a long stall: nothing made is lost", static_cast<double>(played.lost));
    expect(out.target() > 128u + 720u && out.target() <= 128u + 1920u, "a long stall: more cover after it", out.target());
}

// The cover comes back down: two minutes without trouble a step, ten after a cut.
void test_cover_comes_down() {
    AheadPolicy policy;
    policy.open(48000u, 128u);
    expect(policy.target() == 128u + 480u, "cover: 10 ms to start", policy.target());
    std::int64_t now = 0;
    const auto take = [&policy](std::int64_t at, std::uint32_t frames, std::uint32_t held) {
        policy.take(at, frames);
        policy.served(held);
    };
    take(now, 128u, 608u);
    take(now += 3 * kMs, 128u, 128u + 120u);  // 7.5 ms of the 10 used
    expect(policy.cover() == 600u, "cover: what was used and 5 ms more", policy.cover());
    take(now += 3 * kMs, 128u, 728u);
    take(now += 121 * kSecond, 128u, 728u);
    expect(policy.cover() == 480u, "cover: down after two quiet minutes", policy.cover());
    take(now += 3 * kMs, 128u, 40u);  // cut
    const std::uint32_t raised = policy.cover();
    expect(raised > 720u && raised <= 1920u, "cover: more after a cut", raised);
    take(now += 300 * kSecond, 128u, 128u + raised);
    expect(policy.cover() == raised, "cover: kept five minutes after a cut", policy.cover());
    take(now += 301 * kSecond, 128u, 128u + raised);
    expect(policy.cover() < raised, "cover: down after ten", policy.cover());
    // A device that took 4096 once and takes 128 since is not filled for 4096 for ever.
    policy.open(48000u, 128u);
    take(now, 4096u, 4600u);
    expect(policy.ask() == 4096u, "ask: the most it took", policy.ask());
    for (int i = 0; i < 25; ++i) {
        take(now += kSecond, 128u, 4600u);
    }
    expect(policy.ask() == 128u, "ask: the most of late", policy.ask());
}

// The device's clock half a percent fast, then slow, for ten minutes: the maker follows the device, so nothing builds up
// and nothing runs out.
void test_drift() {
    for (const double drift : {1.005, 0.995}) {
        Scene scene;
        scene.drift = drift;
        scene.device_frames = 256u;
        scene.ask = [](std::uint64_t) { return 256u; };
        AheadOutput out;
        const Played played = run(out, scene, 600 * kSecond);
        expect(out.shorts() == 0u, "drift: nothing missing", static_cast<double>(out.shorts()));
        expect(played.lost == 0u && played.repeated == 0u, "drift: every frame once, in order", static_cast<double>(played.lost));
        expect(played.most_held <= 256u + 480u + 240u, "drift: nothing builds up", played.most_held);
    }
}

// A pause: no pulls, so nothing is made past the target; the sound goes on from the frame it stopped at, rising.
void test_pause() {
    AheadOutput out;
    out.open(48000u, 256u);
    std::uint64_t made = 0u;
    const auto fill = [&] {
        int blocks = 0;
        while (out.make_block([&](float* to, std::uint32_t frames) {
            for (std::uint32_t i = 0u; i < frames; ++i, ++made) {
                to[i * 2u] = 1.0f;
                to[i * 2u + 1u] = static_cast<float>(made);
            }
            return 2u;
        })) {
            ++blocks;
        }
        return blocks;
    };
    std::int64_t now = 0;
    float gain = 0.0f, number = 0.0f;
    const auto put = [&](const float* samples, std::uint32_t count, std::uint32_t) {
        gain = samples[(count - 1u) * 2u];
        number = samples[(count - 1u) * 2u + 1u];
        return true;
    };
    for (int i = 0; i < 100; ++i, now += 5'333'333) {
        (void)fill();
        out.pull(now, 256u, 0u, 256u, put);
    }
    (void)fill();
    const std::uint32_t held = out.held();
    expect(fill() == 0 && out.held() == held, "pause: nothing made past the target", out.held());
    const float before = number;
    now += 60 * kSecond;
    expect(out.queued(now) == held, "pause: what waits is what the ring holds", out.queued(now));
    out.rise();
    float first = -1.0f, first_number = -1.0f;
    out.pull(now, 256u, 0u, 256u, [&](const float* samples, std::uint32_t count, std::uint32_t channels) {
        if (first < 0.0f) {
            first = samples[0];
            first_number = samples[1] / samples[0];
        }
        return put(samples, count, channels);
    });
    expect(first > 0.0f && first < 0.01f && gain == 1.0f, "pause: the sound rises from silence after it", first);
    expect(std::fabs(first_number - (before + 1.0f)) < 0.5f, "pause: from the frame after the last heard", first_number - before);
    // Opened again (another endpoint): empty, at the new rate, silent until filled.
    out.open(44100u, 512u);
    expect(out.held() == 0u && out.target() == 512u + 441u, "open again: from nothing", out.target());
    bool called = false;
    out.pull(now, 512u, 0u, 512u, [&](const float*, std::uint32_t, std::uint32_t) { return called = true; });
    expect(!called, "open again: silent with nothing made", 0.0);
    (void)out.make_block([](float* to, std::uint32_t frames) { std::fill(to, to + frames * 2u, 1.0f); return 2u; });
    expect(out.held() != 0u && out.held() < out.target(), "open again: one block is less than the target", out.held());
    now += 20 * kMs;
    out.pull(now, 64u, 0u, 512u, [&](const float*, std::uint32_t, std::uint32_t) { return called = true; });
    expect(!called, "open again: silent until the target is made", 0.0);
}

// The stream refuses a write: a gap of that length, told, the next sound rising; the game's sound goes on.
void test_refused_write() {
    Scene scene;
    scene.device_frames = 256u;
    scene.ask = [](std::uint64_t) { return 256u; };
    scene.takes = [](std::uint64_t n) { return n < 400u || n >= 410u; };
    AheadOutput out;
    const Played played = run(out, scene, 5 * kSecond);
    expect(out.refused() >= 10u, "a refused write is told", static_cast<double>(out.refused()));
    expect(out.shorts() == 0u, "a refused write is not want of sound", static_cast<double>(out.shorts()));
    expect(played.lost == 0u && played.repeated == 0u, "a refused write: the sound goes on by its length", static_cast<double>(played.lost));
    // For ever: the maker is still asked for sound (the game's clock is in it), and the ring does not fill up.
    Scene never = scene;
    never.takes = [](std::uint64_t) { return false; };
    const Played none = run(out, never, 5 * kSecond);
    expect(none.frames > 48000u * 4u && out.held() <= out.target() + 240u && out.shorts() == 0u, "refused for ever: the maker goes on",
           out.held());
}

// The layout changes under way: each block goes on in the layout it was made in, none lost.
void test_layout_change() {
    AheadOutput out;
    out.open(48000u, 256u);
    std::uint64_t made = 0u, heard = 0u;
    std::uint32_t last = 2u, changes = 0u;
    for (int pull = 0; pull < 400; ++pull) {
        const std::uint32_t channels = pull < 200 ? 2u : 6u;
        while (out.make_block([&](float* to, std::uint32_t frames) {
            for (std::uint32_t i = 0u; i < frames; ++i, ++made) {
                for (std::uint32_t c = 0u; c < channels; ++c) {
                    to[i * channels + c] = static_cast<float>(made * 8u + c);
                }
            }
            return channels;
        })) {
        }
        out.pull(pull * 5'333'333ll, 256u, 0u, 256u, [&](const float* samples, std::uint32_t count, std::uint32_t got) {
            changes += got != last ? 1u : 0u;
            last = got;
            for (std::uint32_t i = 0u; i < count; ++i, ++heard) {
                if (heard >= 240u) {  // past the first rise
                    expect(samples[i * got + got - 1u] == static_cast<float>(heard * 8u + got - 1u), "layout: the last channel's own sample",
                           samples[i * got + got - 1u]);
                }
            }
            return true;
        });
    }
    expect(changes == 1u && last == 6u, "layout: one change, at a block's end", changes);
}

// A device that takes more at once than the ring can hold still plays, and nothing waits for ever.
void test_larger_than_the_ring() {
    Scene scene;
    scene.device_frames = 256u;
    scene.ask = [](std::uint64_t) { return 40000u; };
    AheadOutput out;
    const Played played = run(out, scene, 20 * kSecond);
    expect(played.first_ns >= 0 && played.silent < played.frames, "more than the ring: what there is is played", static_cast<double>(played.silent));
    expect(out.held() <= out.capacity(), "more than the ring: never past it", out.held());
    // Once as much, then a thousand at a time: the target is the whole ring, its oldest block taken in part.
    Scene once = scene;
    once.ask = [](std::uint64_t n) { return n == 3u ? 40000u : 1000u; };
    const Played after = run(out, once, 20 * kSecond);
    expect(after.most_held > out.capacity() - 480u && after.most_held <= out.capacity(), "once more than the ring: filled, never past it",
           after.most_held);
    expect(after.lost == 0u && after.repeated == 0u, "once more than the ring: every frame once, in order", static_cast<double>(after.lost));
    expect(after.silent < 48000u * 2u, "once more than the ring: the sound comes back", static_cast<double>(after.silent));
    expect(played.lost == 0u && played.repeated == 0u, "more than the ring: every frame once, in order", static_cast<double>(played.lost));
}

// A device that takes without a pause between (no clock of its own): it is played, and what it takes at once has an end.
void test_no_pause_between_takes() {
    Scene scene;
    scene.device_frames = 256u;
    scene.ask = [](std::uint64_t) { return 256u; };
    scene.gap = [](std::uint64_t) { return 100'000ll; };  // 5.3 ms of sound every 0.1 ms
    scene.cost = [](std::int64_t) { return 10'000ll; };
    AheadOutput out;
    const Played played = run(out, scene, 2 * kSecond);
    expect(played.first_ns >= 0 && played.first_ns < 200 * kMs, "no pause: played", played.first_ns / 1e6);
    expect(out.asked() <= 48000u / 5u + 256u, "no pause: a round has an end", out.asked());
    expect(played.lost == 0u && played.repeated == 0u, "no pause: every frame once, in order", static_cast<double>(played.lost));
}

// Two threads and no clock: ten million frames in blocks of every size. Nothing is lost, doubled or torn, and the
// taker allocates nothing.
void test_threads() {
    AheadOutput out;
    out.open(48000u, 512u);
    std::atomic<bool> stop{false};
    std::thread maker([&] {
        std::uint32_t made = 0u;
        while (!stop.load(std::memory_order_relaxed)) {
            if (!out.make_block([&](float* to, std::uint32_t frames) {
                    for (std::uint32_t i = 0u; i < frames; ++i, ++made) {
                        const auto value = static_cast<float>(made & 0xFFFFFu);
                        to[i * 2u] = value;
                        to[i * 2u + 1u] = -value;
                    }
                    return 2u;
                })) {
                std::this_thread::yield();
            }
            (void)out.queued(0);
        }
    });
    std::mt19937 random(11u);
    std::uint32_t next = 0u;
    std::uint64_t heard = 0u, wrong = 0u;
    const std::uint64_t allocations = g_allocations.load(std::memory_order_relaxed);
    std::int64_t now = 0;
    while (heard < 10'000'000u) {
        // Taken only when it is there, so no gain is below one and every sample can be read. The device's clock stands while the
        // maker is waited for: over a wait of hours, on a PC that is busy, what it takes at once would rightly be forgotten.
        if (out.held() < out.target()) {
            std::this_thread::yield();
            continue;
        }
        const std::uint32_t frames = 1u + static_cast<std::uint32_t>(random() % 700u);
        now += static_cast<std::int64_t>(frames) * kSecond / 48000;
        out.pull(now, frames, 0u, 0u, [&](const float* samples, std::uint32_t count, std::uint32_t) {
            for (std::uint32_t i = 0u; i < count; ++i, ++heard, ++next) {
                if (heard >= 240u && (samples[i * 2u] != static_cast<float>(next & 0xFFFFFu) || samples[i * 2u + 1u] != -samples[i * 2u])) {
                    ++wrong;
                }
            }
            return true;
        });
    }
    const std::uint64_t during = g_allocations.load(std::memory_order_relaxed) - allocations;
    stop.store(true, std::memory_order_relaxed);
    maker.join();
    expect(wrong == 0u, "threads: every sample whole and in order", static_cast<double>(wrong));
    expect(out.shorts() == 0u, "threads: none cut", static_cast<double>(out.shorts()));
#if NEBULA_SANITIZER_OWNS_NEW
    (void)during;
    std::printf("threads: allocations not counted (a sanitizer owns operator new)\n");
#else
    expect(during == 0u, "threads: neither side allocates", static_cast<double>(during));
#endif
}

}  // namespace

int main() {
    test_steady();
    test_slow_frames();
    test_uneven_and_bursts();
    test_long_stall();
    test_cover_comes_down();
    test_drift();
    test_pause();
    test_refused_write();
    test_layout_change();
    test_larger_than_the_ring();
    test_no_pause_between_takes();
    test_threads();
    if (g_failures != 0) {
        std::printf("%d failures\n", g_failures);
        return 1;
    }
    std::printf("ahead output tests: all pass\n");
    return 0;
}
