// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// A reading of the disk a menu page shows (the mods folder's scan), made on a thread of its own: the page draws what it has
// and takes the new one when it is there, so no page waits for a disk under its own lock (C-15).
//
// ask() makes every reading begun before it worthless: one that was running may have read the files as they were before a
// change. Its result is dropped and the folder is read again.
#pragma once

#include "galaxy/guarded_steps.h"

#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <thread>
#include <utility>

namespace galaxy::ui {

template <class T>
class BackgroundRead {
public:
    // `read`: the reading; called on one thread at a time but for read_now's. `hold` (may be empty): what a reading keeps
    // until it ends, made when it is asked for (a BackgroundWriters::Run: the game's end waits for it).
    explicit BackgroundRead(std::function<T()> read, std::function<std::shared_ptr<void>()> hold = {})
        : state_(std::make_shared<State>(std::move(read))), hold_(std::move(hold)) {}

    // A new reading, after the one that runs when one does.
    void ask() {
        const std::shared_ptr<void> hold = hold_ ? hold_() : nullptr;
        {
            const std::lock_guard<std::mutex> lock(state_->mutex);
            state_->wanted = true;
            void_readings_locked();
            if (std::exchange(state_->running, true)) return;
        }
        const bool started = guarded_step("a page's reading", [&] { std::thread([state = state_, hold] { run(*state); }).detach(); });
        if (!started) {
            const std::lock_guard<std::mutex> lock(state_->mutex);
            state_->running = false;  // the next ask tries again
        }
    }

    // The newest finished reading, once; empty while there is none.
    [[nodiscard]] std::optional<T> take() {
        const std::lock_guard<std::mutex> lock(state_->mutex);
        return std::exchange(state_->result, std::nullopt);
    }

    // The reading made now by the caller (a thread that may wait), in place of any other.
    [[nodiscard]] T read_now() {
        {
            const std::lock_guard<std::mutex> lock(state_->mutex);
            state_->wanted = false;
            void_readings_locked();
        }
        return state_->read();
    }

    [[nodiscard]] bool running() const {
        const std::lock_guard<std::mutex> lock(state_->mutex);
        return state_->running;
    }

private:
    struct State {
        explicit State(std::function<T()> r) : read(std::move(r)) {}
        const std::function<T()> read;
        mutable std::mutex mutex;
        bool running = false;
        bool wanted = false;
        unsigned long long begun = 0;       // the readings begun, each its number
        unsigned long long first_good = 1;  // the first whose result counts
        std::optional<T> result;
    };

    void void_readings_locked() {
        state_->first_good = state_->begun + 1u;
        state_->result.reset();
    }

    static void run(State& s) {
        for (;;) {
            unsigned long long number = 0;
            {
                const std::lock_guard<std::mutex> lock(s.mutex);
                if (!s.wanted) {
                    s.running = false;
                    return;
                }
                s.wanted = false;
                number = ++s.begun;
            }
            guarded_step("a page's reading", [&] {
                T made = s.read();
                const std::lock_guard<std::mutex> lock(s.mutex);
                if (number >= s.first_good) s.result = std::move(made);
            });
        }
    }

    std::shared_ptr<State> state_;
    std::function<std::shared_ptr<void>()> hold_;
};

}  // namespace galaxy::ui
