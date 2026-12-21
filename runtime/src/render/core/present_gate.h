// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// Direct3D 12: no pipeline creation spans a Present. NVIDIA's D3D12 driver (nvwgf2umx.dll, GeForce 610.88) trims a
// device-wide cache of compiled pipelines inside Present, and full dumps of cold starts show it freeing entries that a
// creation in flight on another thread still held (an access violation in the driver, with 10 to 30 creations in
// flight). Direct3D 12 documents both calls as free to overlap, so this is a guard against that driver, not a rule of
// the API: a Present waits for the creations already in flight and runs alone; a creation waits while a Present is
// due or running. The pipelines are made at the start and while a load waits for them (pipelines.h, set_hurried); in
// play none is in flight unless a draw missed one or a setting changed, and a Present only takes and drops one lock.
// A Present that waits raises the creations' workers to the normal priority first (P-333): they run at the lowest, and
// beside busy threads of the normal priority Windows runs such a thread only when it lifts it against starvation, about
// 4 s apart (Presents in play waited 4.5 to 7.1 s on a loaded PC). A raised worker lowers itself again at its next job.
// Only Direct3D 12's creations take the gate (pipelines_d3d12.cpp): Vulkan, Direct3D 11 and Metal have none.
#pragma once

#include "galaxy/frame_timeline.h"
#include "galaxy/windows_power.h"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <mutex>
#include <utility>
#include <vector>

namespace galaxy::render::core {

// Set on a creation's worker that a waiting Present raised, when its creation ends (take_present_raise).
inline thread_local bool tRaisedForPresent = false;
// Set by a pipeline worker around a job something waits for (a draw, a load, the start: Pipelines::worker): its creation
// is never held back by the in-play limit (PresentGate::kInPlayBackground).
inline thread_local bool tCreationWaitedFor = false;
struct CreationWaitedFor {
    explicit CreationWaitedFor(bool waited) noexcept : was_(std::exchange(tCreationWaitedFor, waited)) {}
    ~CreationWaitedFor() { tCreationWaitedFor = was_; }
    CreationWaitedFor(const CreationWaitedFor&) = delete;
    CreationWaitedFor& operator=(const CreationWaitedFor&) = delete;

private:
    bool was_;
};
// Whether a Present raised this thread since it last asked: it runs at the normal priority until it lowers itself.
[[nodiscard]] inline bool take_present_raise() noexcept {
    return std::exchange(tRaisedForPresent, false);
}

class PresentGate {
public:
    // In play no more than kInPlayBackground creations that nothing waits for are in flight at once (gold6 playtest: a
    // setting that changed the scene's pipelines in play, DLSS turned on, queued every pipeline again and the 30 workers'
    // creations held one Present 150 ms, then 71 ms, and the game dropped 268 ms of steps). A Present still waits for
    // every creation in flight and runs alone; it now finds a few, not the whole crew. A creation something waits for
    // (tCreationWaitedFor: a draw, a load) and every creation out of play takes no part in the limit.
    static constexpr unsigned kInPlayBackground = 2u;
    void begin_creation() {
        const unsigned long self = galaxy::host::current_thread_id();
        const bool background = !tCreationWaitedFor;
        std::unique_lock held(lock_);
        turn_.wait(held, [this, background] {
            return presents_ == 0u &&
                   !(background && in_play_.load(std::memory_order_relaxed) && background_ >= kInPlayBackground);
        });
        creators_.push_back({self, false, background});
        background_ += background ? 1u : 0u;
        ++creations_;
        if (in_play_.load(std::memory_order_relaxed)) {
            most_in_play_ = creations_ > most_in_play_ ? creations_ : most_in_play_;
            most_background_ = background_ > most_background_ ? background_ : most_background_;
        }
    }
    // The most creations in flight at once in play since the last call, all of them and those nothing waited for: what a
    // Present in play would have waited for at worst (a hidden run makes no Present: the gold6 playtest's proof).
    [[nodiscard]] std::pair<unsigned, unsigned> take_most_in_play() {
        const std::lock_guard held(lock_);
        return {std::exchange(most_in_play_, 0u), std::exchange(most_background_, 0u)};
    }
    void end_creation() {
        const unsigned long self = galaxy::host::current_thread_id();
        bool raised = false;
        {
            const std::lock_guard held(lock_);
            --creations_;
            for (std::size_t i = 0; i < creators_.size(); ++i) {
                if (creators_[i].thread == self) {
                    raised = creators_[i].raised;
                    background_ -= creators_[i].background ? 1u : 0u;
                    creators_[i] = creators_.back();
                    creators_.pop_back();
                    break;
                }
            }
        }
        if (raised) {
            tRaisedForPresent = true;
        }
        // The last one lets a Present run; any one lets a background creation held by the in-play limit start.
        turn_.notify_all();
    }
    // The creations nothing waits for in flight now (the tests).
    [[nodiscard]] unsigned background_in_flight() {
        const std::lock_guard held(lock_);
        return background_;
    }
    // presents_ counts the Present due and the one running: new creations wait from the moment one is due.
    // A wait is a timeline event (--diagnostics timeline): a tour's timeline names each Present a creation held. A wait in
    // play (after the first picture with a scene, no load waiting for its pipelines: set_in_play) is also a log line.
    void begin_present() {
        std::unique_lock held(lock_);
        ++presents_;
        if (creations_ == 0u) {
            return;
        }
        const unsigned creations = creations_;
        const auto began = std::chrono::steady_clock::now();
        // No new creation starts now: the ones in flight are all there are to raise.
        for (Creator& creator : creators_) {
            creator.raised = creator.raised || galaxy::host::raise_thread_for_wait(creator.thread);
        }
        ::galaxy::timeline::record(::galaxy::timeline::Event::GateWaitBegin, creations);
        turn_.wait(held, [this] { return creations_ == 0u; });
        ::galaxy::timeline::record(::galaxy::timeline::Event::GateWaitEnd);
        held.unlock();
        if (in_play_.load(std::memory_order_relaxed) && play_waits_.fetch_add(1u, std::memory_order_relaxed) < kPlayWaitLines) {
            const auto us = std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - began).count();
            std::fprintf(stderr, "[present] a Present in play waited %lld us for %u pipeline creations in flight\n",
                         static_cast<long long>(us), creations);
        }
    }
    // Out of play (set_in_play false: a load waits for its pipelines, no scene shown yet, a new device), a Present waits
    // for the creations in flight `most` at longest; past it the Present is not made (false: the picture before stays,
    // the frame goes on), and the creations it held go on. One creation may be long: a tracer's pass on a cold driver
    // cache, transmit's 16 s, held rt-arrival's Present and so the render and game threads at frame 9, read as NEB-N05
    // (TO-PEER 33). The scene's load waits for those passes (RenderCore::pipeline_progress), so play begins with none.
    // True: the Present may run now; end_present follows it.
    [[nodiscard]] bool begin_present_within(std::chrono::milliseconds most) {
        std::unique_lock held(lock_);
        ++presents_;
        if (creations_ == 0u) {
            return true;
        }
        const unsigned creations = creations_;
        for (Creator& creator : creators_) {
            creator.raised = creator.raised || galaxy::host::raise_thread_for_wait(creator.thread);
        }
        ::galaxy::timeline::record(::galaxy::timeline::Event::GateWaitBegin, creations);
        const bool turn = turn_.wait_for(held, most, [this] { return creations_ == 0u; });
        ::galaxy::timeline::record(::galaxy::timeline::Event::GateWaitEnd);
        if (turn) {
            return true;
        }
        --presents_;
        held.unlock();
        turn_.notify_all();
        if (const unsigned skipped = skipped_.fetch_add(1u, std::memory_order_relaxed); skipped < kSkipLines || skipped % 600u == 0u) {
            std::fprintf(stderr, "[present] out of play, a Present not made: %u pipeline creations in flight past %lld ms (%u so far)\n",
                         creations, static_cast<long long>(most.count()), skipped + 1u);
        }
        return false;
    }
    [[nodiscard]] bool in_play() const noexcept { return in_play_.load(std::memory_order_relaxed); }
    [[nodiscard]] unsigned presents_skipped() const noexcept { return skipped_.load(std::memory_order_relaxed); }
    // The pipelines (Pipelines::picture_shown, set_hurried, initialize): true from the first picture with a scene, false
    // while a load waits for its pipelines and on a new device.
    void set_in_play(bool in_play) noexcept {
        {
            // Under the lock: a creation held by the in-play limit sees the change at its next look.
            const std::lock_guard held(lock_);
            in_play_.store(in_play, std::memory_order_relaxed);
        }
        turn_.notify_all();
    }
    [[nodiscard]] unsigned play_waits() const noexcept { return play_waits_.load(std::memory_order_relaxed); }
    // A Present is held by a creation in flight now.
    [[nodiscard]] bool present_held() {
        const std::lock_guard held(lock_);
        return presents_ != 0u && creations_ != 0u;
    }
    void end_present() {
        {
            const std::lock_guard held(lock_);
            --presents_;
        }
        turn_.notify_all();
    }

private:
    static constexpr unsigned kPlayWaitLines = 100u;  // then counted only (play_waits, the timeline)
    static constexpr unsigned kSkipLines = 4u;        // then every 600th (presents_skipped)
    struct Creator {
        unsigned long thread;
        bool raised;      // by a waiting Present (begin_present)
        bool background;  // nothing waited for it (tCreationWaitedFor false): counted in background_
    };
    std::mutex lock_;
    std::condition_variable turn_;
    std::vector<Creator> creators_;  // the creations in flight, by thread
    unsigned creations_ = 0u;
    unsigned background_ = 0u;  // of creations_, those nothing waits for
    unsigned most_in_play_ = 0u;
    unsigned most_background_ = 0u;
    unsigned presents_ = 0u;
    std::atomic<bool> in_play_{false};
    std::atomic<unsigned> play_waits_{0u};
    std::atomic<unsigned> skipped_{0u};
};

// The one gate of the process: the device's pipeline workers and the render thread's Present.
inline PresentGate gPresentGate;

struct CreationScope {
    CreationScope() { gPresentGate.begin_creation(); }
    ~CreationScope() { gPresentGate.end_creation(); }
    CreationScope(const CreationScope&) = delete;
    CreationScope& operator=(const CreationScope&) = delete;
};

struct PresentScope {
    PresentScope() { gPresentGate.begin_present(); }
    ~PresentScope() { gPresentGate.end_present(); }
    PresentScope(const PresentScope&) = delete;
    PresentScope& operator=(const PresentScope&) = delete;
};

}  // namespace galaxy::render::core
