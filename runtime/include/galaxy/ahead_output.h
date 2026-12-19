// GH/84: the sound kept made ahead of a device whose thread may not wait for it (SDL's callback: PipeWire's realtime
// thread on a Steam Deck, which asks for as little as 64 frames at a time). The game's whole sound frame was made inside
// that callback, so each one slower than the device's buffer was heard as a gap. Now a thread of the host's makes the
// sound (make_block) into a bounded ring, and the callback only takes it (pull): it waits for nothing, locks nothing and
// allocates nothing.
//
// One thread makes and one takes. How much is kept made is measured, not guessed: what the device takes at once, and over
// it a cover for a slow sound frame, which grows by how far the ring was seen to fall (AheadPolicy).
// The device's thread, its wake and the stream are the device's own (platform/sdl/audio_device_sdl.cpp), so these rules
// are tested without one (ahead_output_tests.cpp).
#pragma once

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace galaxy::host {

// Interleaved frames in blocks of one length, each block with its own channel count: what was made before the device
// changed keeps the layout it was made in. One maker, one taker, no lock.
class AheadRing {
public:
    static constexpr std::uint32_t kMostChannels = 8u;

    // Room for at least `frames` in blocks of `block`. With neither thread running.
    void open(std::uint32_t frames, std::uint32_t block) {
        block_ = std::max(block, 1u);
        blocks_ = std::max((frames + block_ - 1u) / block_, 2u);
        samples_.assign(static_cast<std::size_t>(blocks_) * block_ * kMostChannels, 0.0f);
        channels_.assign(blocks_, 2u);
        made_.store(0u, std::memory_order_relaxed);
        taken_.store(0u, std::memory_order_relaxed);
    }

    [[nodiscard]] std::uint32_t block() const noexcept { return block_; }
    [[nodiscard]] std::uint32_t capacity() const noexcept { return blocks_ * block_; }
    // Frames made, and frames taken, since open().
    [[nodiscard]] std::uint64_t made_count() const noexcept { return made_.load(std::memory_order_acquire); }
    [[nodiscard]] std::uint64_t taken_count() const noexcept { return taken_.load(std::memory_order_acquire); }
    // The frames made and not taken. Any thread: never more than there are for the taker, nor fewer for the maker.
    [[nodiscard]] std::uint32_t held() const noexcept {
        const std::uint64_t taken = taken_.load(std::memory_order_acquire);
        const std::uint64_t made = made_.load(std::memory_order_acquire);
        return static_cast<std::uint32_t>(made - std::min(taken, made));
    }

    // The maker: where the next block goes, or null when the ring has no room for a whole one; then made().
    [[nodiscard]] float* room() noexcept {
        const std::uint64_t made = made_.load(std::memory_order_relaxed);
        if (made - taken_.load(std::memory_order_acquire) + block_ > capacity()) {
            return nullptr;
        }
        return at(made);
    }
    void made(std::uint32_t channels) noexcept {
        const std::uint64_t made = made_.load(std::memory_order_relaxed);
        channels_[static_cast<std::size_t>(made / block_ % blocks_)] = std::clamp(channels, 1u, kMostChannels);
        made_.store(made + block_, std::memory_order_release);
    }

    // The taker: the next frames, at most `frames` and as many as lie together in one layout. They are the taker's, to
    // change in place, until took(). `count` 0: the ring is empty.
    struct Run {
        float* samples = nullptr;
        std::uint32_t count = 0u;
        std::uint32_t channels = 2u;
    };
    [[nodiscard]] Run front(std::uint32_t frames) noexcept {
        const std::uint64_t taken = taken_.load(std::memory_order_relaxed);
        const std::uint64_t held = made_.load(std::memory_order_acquire) - taken;
        const auto in_block = static_cast<std::uint32_t>(taken % block_);
        const std::uint32_t channels = held != 0u ? channels_[static_cast<std::size_t>(taken / block_ % blocks_)] : 2u;
        const auto count = static_cast<std::uint32_t>(std::min<std::uint64_t>(std::min(frames, block_ - in_block), held));
        return {at(taken - in_block) + static_cast<std::size_t>(in_block) * channels, count, channels};
    }
    void took(std::uint32_t frames) noexcept {
        taken_.store(taken_.load(std::memory_order_relaxed) + frames, std::memory_order_release);
    }

private:
    [[nodiscard]] float* at(std::uint64_t frame) noexcept {
        return samples_.data() + static_cast<std::size_t>(frame / block_ % blocks_) * block_ * kMostChannels;
    }

    std::uint32_t block_ = 1u;
    std::uint32_t blocks_ = 0u;
    std::vector<float> samples_;
    std::vector<std::uint32_t> channels_;
    std::atomic<std::uint64_t> made_{0u};   // whole blocks; the maker writes it
    std::atomic<std::uint64_t> taken_{0u};  // frames; the taker writes it
};

// How much is kept made: what the device takes at once, and a cover over it. What is left after a take is the cover not
// used; the rest is how far the maker fell behind. A cover more than half used grows to what was used and a step more, 40 ms
// at most. With no trouble it comes down a step after two minutes, or ten if the sound was cut short. The taker's thread.
//
// Takes right after each other are one: SDL asks for its buffer again and again until the system's is full (a PipeWire
// quantum of 1024 frames and a buffer of 256: four at once, then nothing for 21 ms). Past 200 ms of sound it is another
// round: a device that never pauses between its takes is played like any other.
class AheadPolicy {
public:
    static constexpr std::int64_t kStartNs = 10'000'000;           // 10 ms
    static constexpr std::int64_t kMostNs = 40'000'000;            // 40 ms
    static constexpr std::int64_t kStepNs = 5'000'000;             // 5 ms
    static constexpr std::int64_t kQuietNs = 120'000'000'000;      // two minutes
    static constexpr std::int64_t kShortQuietNs = 600'000'000'000; // ten minutes
    static constexpr std::int64_t kAskWindowNs = 10'000'000'000;   // the device's most in ten seconds

    void open(std::uint32_t rate, std::uint32_t ask) noexcept {
        *this = AheadPolicy{};
        rate_ = std::max(rate, 1u);
        ask_ = std::max(ask, 1u);
    }

    // The device takes `frames` at `now_ns`.
    void take(std::int64_t now_ns, std::uint32_t frames) noexcept {
        if (rounds_ == 0u) {
            rounds_ = 1u;
            trouble_ns_ = window_ns_ = now_ns;
        } else if (now_ns - last_ns_ >= to_ns(last_) / 2 || round_ >= rate_ / 5u) {
            rounds_ = 2u;
            round_before_ = round_;
            round_ = 0u;
        }
        last_ns_ = now_ns;
        last_ = frames;
        round_ += frames;
        larger_ = round_ > ask_;
        window_ask_ = std::max(window_ask_, round_);
        ask_ = std::max(ask_, round_);
        if (now_ns - window_ns_ > kAskWindowNs) {
            ask_ = window_ask_;
            window_ask_ = round_;
            window_ns_ = now_ns;
        }
    }

    // The take just told of was served from `held` frames.
    void served(std::uint32_t held) noexcept {
        const std::int64_t left = static_cast<std::int64_t>(held) - static_cast<std::int64_t>(last_);
        const std::int64_t used = cover_ns_ - to_ns(left);
        if (left < 0) {
            quiet_ns_ = kShortQuietNs;
            trouble_ns_ = last_ns_;
        }
        // More at once than ever before is no fault of the maker's: the ring is filled for it from now on.
        if (used > cover_ns_ / 2 && !larger_) {
            trouble_ns_ = last_ns_;
            cover_ns_ = std::clamp(used + kStepNs, cover_ns_, kMostNs);
        } else if (last_ns_ - trouble_ns_ > quiet_ns_) {
            cover_ns_ = std::max(cover_ns_ - kStepNs, kStartNs);
            trouble_ns_ = last_ns_;
            quiet_ns_ = kQuietNs;
        }
    }

    // A whole round was seen, so what the device takes at once is known.
    [[nodiscard]] bool knows_ask() const noexcept { return rounds_ > 1u; }
    [[nodiscard]] std::uint32_t ask() const noexcept { return ask_; }
    // The takes of this round before the last, and the whole round before it.
    [[nodiscard]] std::uint32_t earlier_this_round() const noexcept { return round_ - last_; }
    [[nodiscard]] std::uint32_t round_before() const noexcept { return round_before_; }
    [[nodiscard]] std::uint32_t cover() const noexcept {
        return static_cast<std::uint32_t>(cover_ns_ * static_cast<std::int64_t>(rate_) / 1'000'000'000);
    }
    [[nodiscard]] std::uint32_t target() const noexcept { return ask_ + cover(); }

private:
    [[nodiscard]] std::int64_t to_ns(std::int64_t frames) const noexcept {
        return frames * 1'000'000'000 / static_cast<std::int64_t>(rate_);
    }

    std::uint32_t rate_ = 48000u;
    std::uint32_t ask_ = 1u;
    std::uint32_t window_ask_ = 0u;
    std::uint32_t last_ = 0u;          // the last take
    std::uint32_t round_ = 0u;         // the takes since the last pause between them
    std::uint32_t round_before_ = 0u;
    std::uint32_t rounds_ = 0u;        // 0, 1, or more
    bool larger_ = false;
    std::int64_t cover_ns_ = kStartNs;
    std::int64_t quiet_ns_ = kQuietNs;
    std::int64_t trouble_ns_ = 0;
    std::int64_t window_ns_ = 0;
    std::int64_t last_ns_ = 0;
};

// The ring, its policy and what the device was given: everything of the output but the threads and the stream.
class AheadOutput {
public:
    // With neither thread running. `device_frames`: the device's buffer as it says (0: it names none).
    void open(std::uint32_t rate, std::uint32_t device_frames) {
        rate_ = std::max(rate, 1u);
        const std::uint32_t ask = device_frames != 0u ? device_frames : rate_ / 100u;
        // Half a second, or four of the device's buffers: a device after this one may take more at once.
        ring_.open(std::max(rate_ / 2u, ask * 4u), std::max(rate_ / 200u, 1u));
        policy_.open(rate_, ask);
        fall_ = std::max(rate_ / 200u, 1u);
        gain_ = 0.0f;
        waits_ = true;
        publish_target();
        origin_ns_.store(kNoOrigin, std::memory_order_relaxed);
        asked_.store(ask, std::memory_order_relaxed);
        lowest_.store(UINT32_MAX, std::memory_order_relaxed);
    }

    // ---- The maker's thread ----

    // One block, when fewer frames are made than are to be: `render(samples, frames)` makes them and answers the channels
    // it made. False: enough is made, wait for the next take.
    template <class Render>
    bool make_block(Render&& render) {
        if (ring_.held() >= target_.load(std::memory_order_acquire)) {
            return false;
        }
        float* const to = ring_.room();
        if (to == nullptr) {
            return false;
        }
        ring_.made(render(to, ring_.block()));
        return true;
    }

    // The frames ahead of the block being made, not yet heard: what the ring holds, and what the device was handed, less
    // what it has played since. Told from one number, the moment frame 0 was (or would have been) heard, so a pull under
    // way is never seen half done and no frame is counted twice or missed.
    [[nodiscard]] std::uint32_t queued(std::int64_t now_ns) const noexcept {
        const std::uint32_t held = ring_.held();
        const std::int64_t origin = origin_ns_.load(std::memory_order_acquire);
        if (origin == kNoOrigin) {
            return held;
        }
        const std::int64_t ahead_ns = origin + to_ns(static_cast<std::int64_t>(ring_.made_count())) - now_ns;
        // Never fewer than the ring holds (the device stands still), nor more than it and a second.
        const std::int64_t ahead = std::clamp<std::int64_t>(ahead_ns, 0, 2'000'000'000) * static_cast<std::int64_t>(rate_) / 1'000'000'000;
        return std::max(held, static_cast<std::uint32_t>(ahead));
    }

    // ---- The device's thread ----

    // The next pull rises from silence (a pause ended). Any thread.
    void rise() noexcept { rise_.store(true, std::memory_order_release); }

    // The device takes `frames` at `now_ns`. `waiting`: the frames handed before that its stream still holds; `playing`:
    // SDL's buffer for the device, playing while this one is filled. `put(samples, frames, channels)` hands frames on and answers whether the
    // stream took them. Frames it refused are gone, as a gap of that length: the game's sound goes on by them.
    // Nothing is put for what is missing: the device plays silence there.
    template <class Put>
    void pull(std::int64_t now_ns, std::uint32_t frames, std::uint32_t waiting, std::uint32_t playing, Put&& put) {
        if (frames == 0u) {
            return;
        }
        const std::uint32_t held = ring_.held();
        if (rise_.exchange(false, std::memory_order_acquire)) {
            gain_ = 0.0f;
        }
        policy_.take(now_ns, frames);
        std::uint32_t given = 0u;
        if (waits_) {
            // At the start, and after the sound was cut short, until as much is made as is to be kept: what the device took
            // in between says nothing of the maker. A ring too small for that plays when it is full (a cut empties it at a
            // block's end, so whole blocks fill it).
            publish_target();
            if (policy_.knows_ask() && held >= target_.load(std::memory_order_relaxed)) {
                waits_ = false;
                gain_ = 0.0f;
            }
        }
        if (!waits_) {
            policy_.served(held);
            const bool cut = held < frames;
            if (cut) {
                shorts_.fetch_add(1u, std::memory_order_relaxed);
            }
            lowest_.store(std::min(lowest_.load(std::memory_order_relaxed), held - std::min(held, frames)), std::memory_order_relaxed);
            given = hand_on(std::min(held, frames), held, put);
            if (cut) {
                waits_ = true;
            }
            publish_target();
        }
        // The frames taken end this far from now: behind the buffer playing (the system's is the whole round before, when that
        // was more than SDL's own) and what this round already took.
        const std::int64_t handed = static_cast<std::int64_t>(waiting) + given + std::max(playing, policy_.round_before()) +
                                    policy_.earlier_this_round();
        origin_ns_.store(now_ns - to_ns(static_cast<std::int64_t>(ring_.taken_count()) - handed), std::memory_order_release);
        asked_.store(policy_.ask(), std::memory_order_relaxed);
    }

    // ---- What it measured. Any thread ----

    [[nodiscard]] std::uint32_t asked() const noexcept { return asked_.load(std::memory_order_relaxed); }
    [[nodiscard]] std::uint32_t target() const noexcept { return target_.load(std::memory_order_relaxed); }
    [[nodiscard]] std::uint32_t cover() const noexcept { return cover_.load(std::memory_order_relaxed); }
    [[nodiscard]] std::uint32_t lowest() const noexcept { return lowest_.load(std::memory_order_relaxed); }  // left by a take
    [[nodiscard]] std::uint64_t shorts() const noexcept { return shorts_.load(std::memory_order_relaxed); }
    [[nodiscard]] std::uint64_t refused() const noexcept { return refused_.load(std::memory_order_relaxed); }  // writes
    [[nodiscard]] std::uint32_t held() const noexcept { return ring_.held(); }
    [[nodiscard]] std::uint32_t capacity() const noexcept { return ring_.capacity(); }

private:
    // `frames` of the `held` in the ring to the stream.
    template <class Put>
    std::uint32_t hand_on(std::uint32_t frames, std::uint32_t held, Put& put) {
        std::uint32_t done = 0u;
        std::uint32_t given = 0u;
        while (done < frames) {
            const AheadRing::Run run = ring_.front(frames - done);
            if (run.count == 0u) {
                break;
            }
            shape(run, held - done);
            if (put(run.samples, run.count, run.channels)) {
                given += run.count;
            } else {
                refused_.fetch_add(1u, std::memory_order_relaxed);
                gain_ = 0.0f;
            }
            ring_.took(run.count);
            done += run.count;
        }
        return given;
    }

    // The sound rises from silence in 5 ms (the start, a pause ended, after a gap), and falls with the last 5 ms the ring
    // holds, so when nothing follows it has come to nothing, never to a step. `held`: the frames from this run on. With
    // more than that held, at full gain, the samples are left alone.
    void shape(const AheadRing::Run& run, std::uint32_t held) noexcept {
        if (gain_ == 1.0f && held - run.count >= fall_) {
            return;
        }
        const float step = 1.0f / static_cast<float>(fall_);
        for (std::uint32_t i = 0u; i < run.count; ++i) {
            const std::uint32_t after = held - i - 1u;
            gain_ = std::min(gain_ + step, after >= fall_ ? 1.0f : static_cast<float>(after) * step);
            for (std::uint32_t c = 0u; c < run.channels; ++c) {
                run.samples[static_cast<std::size_t>(i) * run.channels + c] *= gain_;
            }
        }
    }

    void publish_target() noexcept {
        cover_.store(policy_.cover(), std::memory_order_relaxed);
        target_.store(std::min(policy_.target(), ring_.capacity()), std::memory_order_release);
    }
    // Whole seconds apart, so no product overflows however long the game runs.
    [[nodiscard]] std::int64_t to_ns(std::int64_t frames) const noexcept {
        const auto rate = static_cast<std::int64_t>(rate_);
        return frames / rate * 1'000'000'000 + frames % rate * 1'000'000'000 / rate;
    }

    static constexpr std::int64_t kNoOrigin = INT64_MIN;  // nothing pulled yet

    AheadRing ring_;
    AheadPolicy policy_;  // the device's thread
    float gain_ = 0.0f;   // the device's thread
    std::uint32_t fall_ = 240u;  // the frames a whole rise or fall takes: 5 ms
    bool waits_ = true;   // the device's thread: nothing is taken until the ring holds its target
    std::uint32_t rate_ = 48000u;
    std::atomic<bool> rise_{false};
    std::atomic<std::uint32_t> target_{0u};
    std::atomic<std::uint32_t> cover_{0u};
    std::atomic<std::int64_t> origin_ns_{kNoOrigin};  // when frame 0 is heard, as of the last pull
    std::atomic<std::uint32_t> asked_{0u};
    std::atomic<std::uint32_t> lowest_{UINT32_MAX};
    std::atomic<std::uint64_t> shorts_{0u};
    std::atomic<std::uint64_t> refused_{0u};
};

}  // namespace galaxy::host
