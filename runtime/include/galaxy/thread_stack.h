// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// Where another thread is in the code, for the watchdog's line about a game that makes no frame (host_main.cpp): a phone
// leaves no dump, and the names of the waits (thread_wait.h) say nothing of a loop in the game's own code (GitHub report 152).
// Windows has its dump of every thread instead.
//
// The thread is sent one signal; its handler writes down the place it stopped at and the callers its frame records name
// (always there on aarch64; on x86-64 only in code built with frame pointers), and it goes on as before. The handler is in
// place only while thread_places asks. SIGURG is ignored where no handler takes it, so one that comes late does nothing,
// and one meant for the mods' guard (luma_guard.cpp) is handed on to it.
#pragma once

#if !defined(_WIN32)

#include <cerrno>
#include <chrono>
#include <csignal>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <atomic>
#include <string>
#include <thread>
#include <vector>

#include <dlfcn.h>
#include <pthread.h>
#if defined(__APPLE__)
#include <sys/ucontext.h>
#else
#include <ucontext.h>
#endif

namespace galaxy {
namespace thread_stack_detail {

inline constexpr unsigned kMost = 48;

struct Ask {
    std::uintptr_t low = 0;  // the thread's stack: no word outside it is read
    std::uintptr_t high = 0;
    std::uintptr_t places[kMost] = {};
    unsigned count = 0;
    std::atomic<unsigned> state{0};  // 0: nothing asked, 1: asked, 2: the handler writes, 3: written
    struct sigaction previous = {};
};
inline Ask g_ask;
static_assert(std::atomic<unsigned>::is_always_lock_free, "read in a signal handler");

inline void on_ask(int signal, siginfo_t* info, void* raw) noexcept {
    const int saved = errno;
    unsigned asked = 1;
    if (g_ask.state.compare_exchange_strong(asked, 2, std::memory_order_acq_rel)) {
        const auto* const context = static_cast<const ucontext_t*>(raw);
        std::uintptr_t pc = 0, lr = 0, fp = 0;
#if defined(__APPLE__) && defined(__aarch64__)
        pc = context->uc_mcontext->__ss.__pc, lr = context->uc_mcontext->__ss.__lr, fp = context->uc_mcontext->__ss.__fp;
#elif defined(__APPLE__) && defined(__x86_64__)
        pc = context->uc_mcontext->__ss.__rip, fp = context->uc_mcontext->__ss.__rbp;
#elif defined(__aarch64__)
        pc = context->uc_mcontext.pc, lr = context->uc_mcontext.regs[30], fp = context->uc_mcontext.regs[29];
#elif defined(__x86_64__)
        pc = static_cast<std::uintptr_t>(context->uc_mcontext.gregs[REG_RIP]);
        fp = static_cast<std::uintptr_t>(context->uc_mcontext.gregs[REG_RBP]);
#endif
        unsigned count = 0;
        g_ask.places[count++] = pc;
        if (lr != 0) g_ask.places[count++] = lr;  // a leaf's caller; in any other function a place it called from
        while (count < kMost && (fp & 7u) == 0 && fp >= g_ask.low && fp < g_ask.high && g_ask.high - fp >= 16) {
            const auto* const record = reinterpret_cast<const std::uintptr_t*>(fp);
            if (record[1] == 0) break;
            if (record[1] != g_ask.places[count - 1]) g_ask.places[count++] = record[1];
            if (record[0] <= fp) break;  // the stack's end, or no frame record
            fp = record[0];
        }
        g_ask.count = count;
        g_ask.state.store(3, std::memory_order_release);
    }
    if ((g_ask.previous.sa_flags & SA_SIGINFO) != 0 && g_ask.previous.sa_sigaction != nullptr) {
        g_ask.previous.sa_sigaction(signal, info, raw);
    }
    errno = saved;
}

inline bool stack_of(pthread_t thread, std::uintptr_t* low, std::uintptr_t* high) {
#if defined(__APPLE__)
    *high = reinterpret_cast<std::uintptr_t>(pthread_get_stackaddr_np(thread));
    *low = *high - pthread_get_stacksize_np(thread);
    return true;
#else
    pthread_attr_t attributes;
    if (pthread_getattr_np(thread, &attributes) != 0) return false;
    void* base = nullptr;
    std::size_t size = 0;
    const bool known = pthread_attr_getstack(&attributes, &base, &size) == 0;
    pthread_attr_destroy(&attributes);
    *low = reinterpret_cast<std::uintptr_t>(base);
    *high = *low + size;
    return known;
#endif
}

}  // namespace thread_stack_detail

// The code addresses the live thread `thread` is in, innermost first; empty when it did not answer in `wait`. One caller.
inline std::vector<std::uintptr_t> thread_places(pthread_t thread, std::chrono::milliseconds wait) {
    using namespace thread_stack_detail;
    std::uintptr_t low = 0, high = 0;
    if (g_ask.state.load(std::memory_order_acquire) == 2 || !stack_of(thread, &low, &high)) return {};
    g_ask.low = low;
    g_ask.high = high;
    g_ask.count = 0;
    struct sigaction action = {};
    action.sa_sigaction = on_ask;
    action.sa_flags = SA_SIGINFO | SA_RESTART | SA_ONSTACK;
    sigemptyset(&action.sa_mask);
    if (sigaction(SIGURG, nullptr, &g_ask.previous) != 0 || sigaction(SIGURG, &action, nullptr) != 0) return {};
    g_ask.state.store(1, std::memory_order_release);
    if (pthread_kill(thread, SIGURG) == 0) {
        const auto until = std::chrono::steady_clock::now() + wait;
        while (g_ask.state.load(std::memory_order_acquire) != 3 && std::chrono::steady_clock::now() < until) {
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
    }
    unsigned asked = 1;
    g_ask.state.compare_exchange_strong(asked, 0, std::memory_order_acq_rel);  // no answer: a late signal writes nothing
    sigaction(SIGURG, &g_ask.previous, nullptr);
    if (g_ask.state.load(std::memory_order_acquire) != 3) return {};
    std::vector<std::uintptr_t> places(g_ask.places, g_ask.places + g_ask.count);
    g_ask.state.store(0, std::memory_order_release);
    return places;
}

// "libsmg_game.so+0x1a2b (name) < ...": each address as its file and the place in it, with the name where the file has one.
inline std::string places_text(const std::vector<std::uintptr_t>& places) {
    std::string text;
    for (const std::uintptr_t place : places) {
        if (!text.empty()) text += " < ";
        Dl_info info = {};
        char part[320];
        if (dladdr(reinterpret_cast<const void*>(place), &info) != 0 && info.dli_fbase != nullptr) {
            const char* const path = info.dli_fname != nullptr ? info.dli_fname : "?";
            const char* const slash = std::strrchr(path, '/');
            std::snprintf(part, sizeof(part), "%.80s+0x%llx", slash != nullptr ? slash + 1 : path,
                          static_cast<unsigned long long>(place - reinterpret_cast<std::uintptr_t>(info.dli_fbase)));
            text += part;
            if (info.dli_sname != nullptr) {
                std::snprintf(part, sizeof(part), " (%.200s)", info.dli_sname);
                text += part;
            }
        } else {
            std::snprintf(part, sizeof(part), "0x%llx", static_cast<unsigned long long>(place));
            text += part;
        }
    }
    return text;
}

}  // namespace galaxy

#endif  // !_WIN32
