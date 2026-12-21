// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The reports of one raw device (input.dev) on their way from its reader thread to its mod, and the end of them. A mod may close the device
// from inside its own event, the last one above all, and a mod stopped by a fault in its event is closed there too: the device is then
// still in use by `deliver`, with its node idle (C-13, A-30). So close, deliver and drop ask here whether the device may be freed, and
// exactly one of them is told so.
#pragma once

#include <luma_input.h>
#include <luma_service_provider.h>

#include <cstddef>
#include <cstdint>
#include <deque>
#include <mutex>
#include <utility>
#include <vector>

namespace galaxy::input {

struct RawReports {
    static constexpr std::size_t kKept = 64u;

    LumaEventNode node{};  // first: the kernel hands it back
    const LumaMod* mod = nullptr;
    LumaHandle handle = 0;
    LumaEventFn fn = nullptr;
    void* user = nullptr;

    // Reader thread: a report of `got` bytes, the oldest dropped when the game does not keep up.
    void push(const std::uint8_t* data, std::size_t got) {
        const std::size_t keep = got < LUMA_INPUT_REPORT_MOST ? got : LUMA_INPUT_REPORT_MOST;
        const std::lock_guard<std::mutex> lock(mutex_);
        if (reports_.size() == kKept) {
            reports_.pop_front();
            ++dropped_;
        }
        reports_.push_back({std::vector<std::uint8_t>(data, data + keep), keep < got});
    }

    // Reader thread: the device went away. Its mod is told once, after the reports before it.
    void push_gone() {
        const std::lock_guard<std::mutex> lock(mutex_);
        gone_ = true;
    }

    // Game thread, with the reader stopped. True: free it now. False: the deliver that runs, or the one or the drop its queued node still
    // gets, frees it.
    [[nodiscard]] bool close() {
        closing_ = true;
        return !delivering_ && node.state == 0u;
    }

    // Game thread: the events waiting, at most kKept a frame (what came after waits for the next). True: free it now.
    [[nodiscard]] bool deliver(const LumaServiceKernel* kernel) {
        delivering_ = true;
        bool heard = true;
        for (std::size_t n = 0; n < kKept && heard && !closing_; ++n) {
            Report report;
            LumaEvent event{};
            event.size = sizeof(LumaEvent);
            event.kind = LUMA_INPUT_EVENT_REPORT;
            event.handle = handle;
            {
                const std::lock_guard<std::mutex> lock(mutex_);
                if (!reports_.empty()) {
                    report = std::move(reports_.front());
                    reports_.pop_front();
                    event.status = LUMA_OK;
                    event.flags = report.cut ? 1u : 0u;
                    event.value = std::exchange(dropped_, 0u);
                } else if (gone_ && !gone_told_) {
                    gone_told_ = true;
                    event.status = LUMA_E_CLOSED;
                } else {
                    break;
                }
            }
            event.data = report.bytes.empty() ? nullptr : report.bytes.data();
            event.data_size = static_cast<decltype(event.data_size)>(report.bytes.size());
            heard = kernel->call(mod, LUMA_INPUT_DEV_NAME, fn, user, &event) == LUMA_OK;
        }
        delivering_ = false;
        if (closing_) return node.state == 0u;
        if (!heard) return false;
        const std::lock_guard<std::mutex> lock(mutex_);
        if (!reports_.empty() || (gone_ && !gone_told_)) (void)kernel->post(&node);
        return false;
    }

    // Game thread: the kernel gave its queued node up. True: free it now.
    [[nodiscard]] bool drop() const { return closing_ && !delivering_; }

private:
    struct Report {
        std::vector<std::uint8_t> bytes;
        bool cut = false;
    };
    std::mutex mutex_;  // the reports (the reader thread and the game thread)
    std::deque<Report> reports_;
    std::uint64_t dropped_ = 0;  // reports dropped since the last delivered
    bool gone_ = false;
    bool gone_told_ = false;
    bool closing_ = false;     // game thread
    bool delivering_ = false;  // game thread
};

}  // namespace galaxy::input
