// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
#include "galaxy/live_pause.h"

#include <algorithm>
#include <atomic>
#include <vector>

namespace galaxy::live_pause {
namespace {

std::vector<const void*>& holders() {  // game thread
    static std::vector<const void*>* list = new std::vector<const void*>;
    return *list;
}
std::atomic<std::uint32_t> g_count{0u};
std::atomic<bool (*)()> g_benchmark{nullptr};

void publish() {
    g_count.store(static_cast<std::uint32_t>(holders().size()), std::memory_order_release);
}

}  // namespace

Answer set(const void* owner, bool on) {
    std::vector<const void*>& list = holders();
    const auto it = std::find(list.begin(), list.end(), owner);
    if (!on) {
        if (it != list.end()) {
            list.erase(it);
            publish();
        }
        return Answer::Ok;
    }
    if (bool (*running)() = g_benchmark.load(std::memory_order_acquire); running != nullptr && running()) {
        return Answer::Busy;
    }
    if (it == list.end()) {
        list.push_back(owner);
        publish();
    }
    return Answer::Ok;
}

void forget(const void* owner) {
    (void)set(owner, false);
}

bool end_all() {
    std::vector<const void*>& list = holders();
    if (list.empty()) return false;
    list.clear();
    publish();
    return true;
}

bool active() noexcept {
    return g_count.load(std::memory_order_acquire) != 0u;
}

bool held_by(const void* owner) {
    const std::vector<const void*>& list = holders();
    return std::find(list.begin(), list.end(), owner) != list.end();
}

void set_benchmark_check(bool (*running)()) noexcept {
    g_benchmark.store(running, std::memory_order_release);
}

}  // namespace galaxy::live_pause
