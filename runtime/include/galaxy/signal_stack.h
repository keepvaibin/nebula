// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// A thread's own stack for a fatal signal's handler, and the bounds of its stack for the handler's walk (P-017). A
// stack overflow leaves no room on the thread's stack for the handler: without a stack of its own (SA_ONSTACK asks for
// it), the report is never written and the process is killed with nothing said. Each host thread takes one when it
// starts (host_main.cpp name_thread, the render thread, the SDL host's main thread); a thread that has one of kBytes or
// more already (the mod guard's, luma_guard.cpp thread_enter) keeps it. A smaller one is replaced: Android gives every
// thread one of about 16 KB, which the guard's handler and the crash log's walk overran, so a mod's stack overflow
// ended the game with nothing said and no crash record (M-031). Windows has no signals: nothing there.
#pragma once

#include <cstddef>
#include <cstdint>

#if !defined(_WIN32)
#include <pthread.h>
#include <signal.h>
#include <sys/mman.h>
#endif

namespace galaxy::signal_stack {

// A thread's stack, lowest and highest address (both 0 when the system did not say).
struct Bounds {
    std::uintptr_t low = 0;
    std::uintptr_t high = 0;
};

#if !defined(_WIN32)

inline constexpr std::size_t kBytes = 64u * 1024u;

namespace detail {

// The alternate stack given back when its thread ends (the key's destructor): disabled if it is still the thread's, then
// unmapped.
inline void give_back(void* stack) noexcept {
    if (stack == nullptr) return;
    stack_t now{};
    if (sigaltstack(nullptr, &now) == 0 && now.ss_sp == stack) {
        stack_t off{};
        off.ss_flags = SS_DISABLE;
        (void)sigaltstack(&off, nullptr);
    }
    (void)munmap(stack, kBytes);
}

// The key whose value is the thread's alternate stack (made once).
inline pthread_key_t g_stack_key;
inline pthread_once_t g_stack_key_once = PTHREAD_ONCE_INIT;
inline bool g_stack_key_made = false;

inline void make_stack_key() noexcept {
    g_stack_key_made = pthread_key_create(&g_stack_key, [](void* stack) { give_back(stack); }) == 0;
}

// The thread's stack bounds. Trivially destructible and constant-initialized: no thread-local initialization routine
// is made for it in any file (Apple's linker takes the ones of an inline variable as duplicates).
struct Owned {
    Bounds bounds{};
};

inline thread_local Owned t_owned;

inline Bounds read_bounds() noexcept {
    Bounds bounds{};
#if defined(__APPLE__)
    const pthread_t self = pthread_self();
    const auto high = reinterpret_cast<std::uintptr_t>(pthread_get_stackaddr_np(self));  // the top: stacks grow down
    const std::size_t size = pthread_get_stacksize_np(self);
    if (high > size) bounds = {high - size, high};
#else
    pthread_attr_t attributes;
    if (pthread_getattr_np(pthread_self(), &attributes) == 0) {
        void* low = nullptr;
        std::size_t size = 0;
        if (pthread_attr_getstack(&attributes, &low, &size) == 0 && low != nullptr) {
            bounds = {reinterpret_cast<std::uintptr_t>(low), reinterpret_cast<std::uintptr_t>(low) + size};
        }
        (void)pthread_attr_destroy(&attributes);
    }
#endif
    return bounds;
}

}  // namespace detail

// The calling thread: its stack's bounds kept, and an alternate stack for the handler when it has none. Not from a
// signal handler; any number of times.
inline void enter() noexcept {
    detail::Owned& owned = detail::t_owned;
    owned.bounds = detail::read_bounds();
    stack_t now{};
    if (sigaltstack(nullptr, &now) == 0 && (now.ss_flags & SS_DISABLE) == 0 && now.ss_size >= kBytes) return;  // one already
    // Only a stack that is given back when the thread ends is taken.
    (void)pthread_once(&detail::g_stack_key_once, detail::make_stack_key);
    if (!detail::g_stack_key_made) return;
    void* const stack = mmap(nullptr, kBytes, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (stack == MAP_FAILED) return;
    stack_t alt{};
    alt.ss_sp = stack;
    alt.ss_size = kBytes;
    if (sigaltstack(&alt, nullptr) != 0 || pthread_setspecific(detail::g_stack_key, stack) != 0) {
        detail::give_back(stack);
        return;
    }
}

// The calling thread's stack bounds as enter() kept them (zero before it): a signal handler may read them.
inline Bounds bounds() noexcept {
    return detail::t_owned.bounds;
}

// Whether the calling thread has an alternate stack of kBytes or more now.
inline bool has_one() noexcept {
    stack_t now{};
    return sigaltstack(nullptr, &now) == 0 && (now.ss_flags & SS_DISABLE) == 0 && now.ss_size >= kBytes;
}

#else

inline void enter() noexcept {}
inline Bounds bounds() noexcept {
    return {};
}
inline bool has_one() noexcept {
    return false;
}

#endif

}  // namespace galaxy::signal_stack
