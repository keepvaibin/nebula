// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
#include "galaxy/render/rt/rt_active.h"

#if !defined(NEBULA_GPU_D3D11) && !defined(__ANDROID__)

#include <atomic>
#include <cstdio>

namespace galaxy::render::rt {

namespace {

std::atomic<bool> s_wanted{false};
std::atomic<bool> s_ahead{false};
std::atomic<int> s_started{0};
std::atomic<bool> s_warming{false};
thread_local bool t_left_out = false;

}  // namespace

void set_rt_left_out(bool out) noexcept { t_left_out = out; }

void set_rt_wanted(bool wanted) noexcept { s_wanted.store(wanted, std::memory_order_relaxed); }

bool rt_wanted() noexcept { return s_wanted.load(std::memory_order_relaxed); }

void set_rt_ahead(bool ahead) noexcept { s_ahead.store(ahead, std::memory_order_relaxed); }

bool rt_active() noexcept {
    return !t_left_out && s_started.load(std::memory_order_relaxed) > 0 && !s_warming.load(std::memory_order_relaxed) && s_wanted.load(std::memory_order_relaxed) &&
           rt_capable(rt_caps());
}

void set_rt_warming(bool warming) noexcept { s_warming.store(warming, std::memory_order_relaxed); }

bool rt_warming() noexcept { return s_warming.load(std::memory_order_relaxed) && s_started.load(std::memory_order_relaxed) > 0; }

bool rt_makes_pipelines() noexcept {
    return rt_will_trace() || (s_ahead.load(std::memory_order_relaxed) && rt_capable(rt_caps()));
}

bool rt_will_trace() noexcept { return s_wanted.load(std::memory_order_relaxed) && rt_capable(rt_caps()); }

bool rt_start_allowed(const char* api) {
    const char* why = nullptr;
    if (!s_wanted.load(std::memory_order_relaxed) && !s_ahead.load(std::memory_order_relaxed)) {
        why = "the setting is off";
    } else {
        why = rt_refusal(rt_caps());
    }
    if (why != nullptr) {
        std::fprintf(stderr, "[rt] %s: not started (%s); nothing is allocated\n", api != nullptr ? api : "?", why);
        return false;
    }
    return true;
}

void note_backend_started() noexcept { s_started.fetch_add(1, std::memory_order_relaxed); }

void note_backend_stopped() noexcept {
    int now = s_started.load(std::memory_order_relaxed);
    while (now > 0 && !s_started.compare_exchange_weak(now, now - 1, std::memory_order_relaxed)) {
    }
}

}  // namespace galaxy::render::rt

#endif
