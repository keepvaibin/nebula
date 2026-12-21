// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// A fatal signal's report in the log (sdl_host.h, install_crash_log) on Linux, Android, macOS and iOS: the signal, the
// address it names, the thread, the registers that locate the fault, the stack as raw addresses (the faulting pc, the
// link register, then the frame records' return addresses), and the modules those addresses fall in, written straight
// to the log file before the system's own handler runs (Android's debuggerd, which writes its tombstone and resolves
// the symbols; elsewhere the default action). The log's reader thread is not relied on: a crash dump stops it.
// Windows has its own (host_main.cpp install_crash_reporter).
//
// The handler uses only what a signal handler may (P-280): write, open, read, close, mincore and the registers in the
// signal's context. Text is made by hand (no printf), no symbol is looked up (dladdr takes the loader's lock). All of
// that is written first. Then, on Linux (not Android), where an x86-64 build keeps no frame pointers and so leaves the
// frame records nothing to walk, the unwind tables give the stack (_Unwind_Backtrace, warmed at install so it loads
// nothing in the handler) under a three-second alarm: a fault taken inside the loader, whose lock the unwinder takes,
// ends the process by SIGALRM instead of hanging it. Android has debuggerd's tombstone, Apple's systems and aarch64 keep
// frame records. The module list is the system's own: /proc/self/maps on Linux and
// Android, read in the handler; on Apple's systems a table each image adds to when it loads (dyld's callback, outside
// any signal), read in the handler. A reader turns "module +offset" into a line with addr2line or atos.

#include "sdl_host.h"

#include "galaxy/mod_crash.h"
#include "galaxy/signal_stack.h"

#if defined(__linux__) || defined(__APPLE__)
#include <fcntl.h>
#include <pthread.h>
#include <signal.h>
#include <sys/mman.h>
#include <unistd.h>
#if defined(__APPLE__)
#include <dlfcn.h>
#include <mach-o/dyld.h>
#include <sys/ucontext.h>
#else
#include <sys/prctl.h>
#include <sys/syscall.h>
#include <ucontext.h>
#endif
#if defined(__ANDROID__)
#include <android/log.h>
#elif defined(__linux__)
#include <unwind.h>
#define NEBULA_CRASH_UNWIND_TABLES 1
#endif

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <iterator>
#endif

namespace galaxy::sdl {

#if defined(__linux__) || defined(__APPLE__)

namespace {

constexpr int kSignals[] = {SIGSEGV, SIGBUS, SIGILL, SIGFPE, SIGABRT, SIGTRAP};
struct sigaction g_previous[std::size(kSignals)];
int g_log_fd = -1;
std::atomic<bool> g_reporting{false};

// One line of the report, made in place: text, decimal and hexadecimal numbers. Never past its end.
class Line {
public:
    Line& text(const char* part) noexcept {
        while (part != nullptr && *part != '\0' && at_ < sizeof(bytes_) - 1u) bytes_[at_++] = *part++;
        return *this;
    }
    Line& hex(std::uintptr_t value) noexcept {
        char digits[2 * sizeof(value)];
        std::size_t count = 0;
        do {
            digits[count++] = "0123456789abcdef"[value & 0xFu];
            value >>= 4u;
        } while (value != 0u && count < sizeof(digits));
        text("0x");
        while (count != 0u && at_ < sizeof(bytes_) - 1u) bytes_[at_++] = digits[--count];
        return *this;
    }
    Line& number(long long value) noexcept {
        if (value < 0) {
            text("-");
            value = -value;
        }
        char digits[24];
        std::size_t count = 0;
        do {
            digits[count++] = static_cast<char>('0' + value % 10);
            value /= 10;
        } while (value != 0 && count < sizeof(digits));
        while (count != 0u && at_ < sizeof(bytes_) - 1u) bytes_[at_++] = digits[--count];
        return *this;
    }
    // To the log file (or stderr without one) and, on Android, to logcat.
    void put() noexcept {
        bytes_[at_] = '\0';
        const int fd = g_log_fd >= 0 ? g_log_fd : STDERR_FILENO;
        bytes_[at_] = '\n';
        if (::write(fd, bytes_, at_ + 1u) < 0) {
            // Nothing left to tell it to.
        }
        bytes_[at_] = '\0';
#if defined(__ANDROID__)
        __android_log_write(ANDROID_LOG_FATAL, "Nebula", bytes_);
#endif
        at_ = 0;
    }

private:
    char bytes_[512];
    std::size_t at_ = 0;
};

const char* signal_name(int signal) noexcept {
    switch (signal) {
    case SIGSEGV: return "SIGSEGV (a bad memory access)";
    case SIGBUS: return "SIGBUS (a misaligned or unmapped access)";
    case SIGILL: return "SIGILL (an illegal instruction)";
    case SIGFPE: return "SIGFPE (an arithmetic fault)";
    case SIGABRT: return "SIGABRT (abort)";
    case SIGTRAP: return "SIGTRAP (a trap)";
    default: return "a fatal signal";
    }
}

struct Registers {
    std::uintptr_t pc = 0, sp = 0, lr = 0, fp = 0;
};

Registers registers_of(const void* context) noexcept {
    if (context == nullptr) return {};
    const auto* uc = static_cast<const ucontext_t*>(context);
#if defined(__APPLE__) && defined(__x86_64__)
    return {uc->uc_mcontext->__ss.__rip, uc->uc_mcontext->__ss.__rsp, 0, uc->uc_mcontext->__ss.__rbp};
#elif defined(__APPLE__) && defined(__aarch64__)
    return {static_cast<std::uintptr_t>(uc->uc_mcontext->__ss.__pc), static_cast<std::uintptr_t>(uc->uc_mcontext->__ss.__sp),
            static_cast<std::uintptr_t>(uc->uc_mcontext->__ss.__lr), static_cast<std::uintptr_t>(uc->uc_mcontext->__ss.__fp)};
#elif defined(__x86_64__)
    return {static_cast<std::uintptr_t>(uc->uc_mcontext.gregs[REG_RIP]), static_cast<std::uintptr_t>(uc->uc_mcontext.gregs[REG_RSP]),
            0, static_cast<std::uintptr_t>(uc->uc_mcontext.gregs[REG_RBP])};
#elif defined(__aarch64__)
    return {static_cast<std::uintptr_t>(uc->uc_mcontext.pc), static_cast<std::uintptr_t>(uc->uc_mcontext.sp),
            static_cast<std::uintptr_t>(uc->uc_mcontext.regs[30]), static_cast<std::uintptr_t>(uc->uc_mcontext.regs[29])};
#else
    return {};
#endif
}

// Whether the 16 bytes at `at` are mapped: a frame record read past the stack would fault again inside the handler.
bool readable(std::uintptr_t at) noexcept {
    const auto page = static_cast<std::uintptr_t>(sysconf(_SC_PAGESIZE));
    if (page == 0u || at == 0u) return false;
    const std::uintptr_t first = at & ~(page - 1u);
    const std::uintptr_t last = (at + 15u) & ~(page - 1u);
#if defined(__APPLE__)
    char resident[2];
#else
    unsigned char resident[2];
#endif
    return mincore(reinterpret_cast<void*>(first), last + page - first, resident) == 0;
}

// The return addresses of the frame records from `regs` up, at most `most`: each record is the caller's record and the
// return address (aarch64: x29 and x30 as stp stores them; x86-64: rbp and the address the call pushed). A record
// outside the thread's stack, one that does not move up it, or one that cannot be read ends the walk.
std::size_t walk_records(const Registers& regs, std::uintptr_t* out, std::size_t most) noexcept {
    const signal_stack::Bounds bounds = signal_stack::bounds();
    const std::uintptr_t high = bounds.high != 0u && regs.sp >= bounds.low && regs.sp < bounds.high ? bounds.high
                                                                                                  : regs.sp + (1u << 20u);
    std::uintptr_t record = regs.fp;
    std::size_t count = 0;
    while (count < most) {
        if (record < regs.sp || record + 16u > high || (record & 7u) != 0u || !readable(record)) break;
        const std::uintptr_t ret = reinterpret_cast<const std::uintptr_t*>(record)[1];
        if (ret == 0u) break;
        out[count++] = ret;
        const std::uintptr_t next = reinterpret_cast<const std::uintptr_t*>(record)[0];
        if (next <= record) break;
        record = next;
    }
    return count;
}

#if defined(__APPLE__)
// The images loaded (dyld's callback, on the thread that loads each: never in a signal), for the report's module list.
struct Image {
    std::atomic<std::uintptr_t> base{0};
    char name[120]{};
};
constexpr std::size_t kImages = 512;
Image g_images[kImages];
std::atomic<std::size_t> g_image_count{0};

void on_image(const mach_header* header, intptr_t) {
    const std::size_t at = g_image_count.load(std::memory_order_relaxed);
    if (at >= kImages) return;
    Dl_info info{};
    const char* path = dladdr(header, &info) != 0 && info.dli_fname != nullptr ? info.dli_fname : "?";
    const char* file = std::strrchr(path, '/');
    std::strncpy(g_images[at].name, file != nullptr ? file + 1 : path, sizeof(g_images[at].name) - 1u);
    g_images[at].base.store(reinterpret_cast<std::uintptr_t>(header), std::memory_order_release);
    g_image_count.store(at + 1u, std::memory_order_release);
}

// Each image's load address and name: "module +offset" for atos -l.
void put_modules() noexcept {
    Line line;
    const std::size_t count = g_image_count.load(std::memory_order_acquire);
    for (std::size_t i = 0; i < count; ++i) {
        const std::uintptr_t base = g_images[i].base.load(std::memory_order_acquire);
        if (base != 0u) line.text("[crash] module ").hex(base).text(" ").text(g_images[i].name).put();
    }
}
#else
// /proc/self/maps' executable lines: each module's mapping, for "module +offset" (addr2line) or the tombstone's list.
void put_modules() noexcept {
    const int maps = open("/proc/self/maps", O_RDONLY | O_CLOEXEC);
    if (maps < 0) return;
    char buffer[4096];
    char row[512];
    std::size_t used = 0;
    Line line;
    for (;;) {
        const ssize_t got = read(maps, buffer, sizeof(buffer));
        if (got <= 0) break;
        for (ssize_t i = 0; i < got; ++i) {
            const char c = buffer[i];
            if (c != '\n') {
                if (used < sizeof(row) - 1u) row[used++] = c;
                continue;
            }
            row[used] = '\0';
            // "start-end perms offset dev inode path": the executable mappings that name a file.
            const char* perms = std::strchr(row, ' ');
            // Without its folder, which can name the player (the Mac's list has none either).
            char* const path = std::strchr(row, '/');
            if (perms != nullptr && perms[3] == 'x' && path != nullptr) {
                const char* const file = std::strrchr(row, '/') + 1;
                std::memmove(path, file, std::strlen(file) + 1u);
                line.text("[crash] map ").text(row).put();
            }
            used = 0;
        }
    }
    close(maps);
}
#endif

#if defined(NEBULA_CRASH_UNWIND_TABLES)
struct Unwound {
    std::uintptr_t frames[48];
    std::size_t count;
};

_Unwind_Reason_Code unwind_frame(_Unwind_Context* context, void* data) {
    auto* walk = static_cast<Unwound*>(data);
    if (walk == nullptr) return _URC_END_OF_STACK;  // the warm-up at install
    walk->frames[walk->count++] = static_cast<std::uintptr_t>(_Unwind_GetIP(context));
    return walk->count < std::size(walk->frames) ? _URC_NO_REASON : _URC_END_OF_STACK;
}

// The stack from the unwind tables, from the faulting pc on: this handler's frames and the signal trampoline's come
// first and are skipped. Written after everything the handler can write safely, under an alarm.
void put_unwound(std::uintptr_t pc) noexcept {
    alarm(3u);
    Unwound walk{};
    _Unwind_Backtrace(unwind_frame, &walk);
    alarm(0u);
    std::size_t first = walk.count;
    for (std::size_t i = 0; i < walk.count; ++i) {
        if (pc != 0u && walk.frames[i] + 1u >= pc && walk.frames[i] <= pc + 1u) {
            first = i;
            break;
        }
    }
    Line line;
    for (std::size_t i = first; i < walk.count; ++i) {
        line.text("[crash]   #").number(static_cast<long long>(i - first)).text(" ").hex(walk.frames[i]).put();
    }
}
#endif

void report(int signal, const siginfo_t* info, const void* context) noexcept {
    Line line;
    char thread[64]{};
#if defined(__APPLE__)
    (void)pthread_getname_np(pthread_self(), thread, sizeof(thread));
    std::uint64_t tid = 0;
    (void)pthread_threadid_np(nullptr, &tid);
#else
    prctl(PR_GET_NAME, thread, 0, 0, 0);
    const long long tid = static_cast<long long>(syscall(SYS_gettid));
#endif
    line.text("[crash] ").text(signal_name(signal)).text(", code ").number(info != nullptr ? info->si_code : 0);
    line.text(", address ").hex(info != nullptr ? reinterpret_cast<std::uintptr_t>(info->si_addr) : 0u);
    line.text(", thread \"").text(thread).text("\" (tid ").number(static_cast<long long>(tid)).text(")").put();
    const Registers regs = registers_of(context);
    line.text("[crash] pc ").hex(regs.pc).text(" lr ").hex(regs.lr).text(" sp ").hex(regs.sp).text(" fp ").hex(regs.fp);
    const signal_stack::Bounds bounds = signal_stack::bounds();
    if (bounds.high != 0u) line.text(" stack ").hex(bounds.low).text("-").hex(bounds.high);
    line.put();
    // At the stack's low end: the last 16 KB of it, or the guard pages below it. macOS on Apple silicon faults with the
    // stack pointer already in the guard page under the bounds pthread reports (sp and the address both below `low`).
    const auto near_low = [&bounds](std::uintptr_t at) {
        constexpr std::uintptr_t kAbove = 4096u * 4u, kGuard = 64u * 1024u;
        return at + kGuard >= bounds.low && at < bounds.low + kAbove;
    };
    const auto fault = info != nullptr ? reinterpret_cast<std::uintptr_t>(info->si_addr) : std::uintptr_t{0};
    if (bounds.high != 0u && (near_low(regs.sp) || (fault != 0u && near_low(fault)))) {
        line.text("[crash] the stack is used up (a stack overflow)").put();
    }
    // The modules before the walk: a record that faults on its read (one the checks let through) ends the report but
    // leaves what is needed to read the addresses above.
    put_modules();
    std::uintptr_t frames[48];
    std::size_t count = 0;
    frames[count++] = regs.pc;
    if (regs.lr != 0u) frames[count++] = regs.lr;
    count += walk_records(regs, frames + count, std::size(frames) - count);
#if defined(NEBULA_CRASH_UNWIND_TABLES)
    // The frame records, which a build without frame pointers leaves as whatever rbp held; the unwind tables' stack
    // below is the stack.
    for (std::size_t i = 0; i < count; ++i) {
        line.text("[crash]   record #").number(static_cast<long long>(i)).text(" ").hex(frames[i]).put();
    }
    put_unwound(regs.pc);
#else
    for (std::size_t i = 0; i < count; ++i) {
        line.text("[crash]   #").number(static_cast<long long>(i)).text(" ").hex(frames[i]).put();
    }
#endif
}

void on_fatal(int signal, siginfo_t* info, void* context) {
    if (!g_reporting.exchange(true)) {
        // While mods change the game, the record for the next start (mod_crash.h: open, write and close only); the
        // guard's handler, before this one, named the mod when it was a mod's fault.
        galaxy::mod_crash::write(nullptr);
        report(signal, info, context);
    }
    // The handler that was there before (debuggerd's on Android), as if this one had not been: it ends the process.
    for (std::size_t i = 0; i < std::size(kSignals); ++i) {
        if (kSignals[i] != signal) {
            continue;
        }
        const struct sigaction previous = g_previous[i];
        sigaction(signal, &previous, nullptr);
        if ((previous.sa_flags & SA_SIGINFO) != 0 && previous.sa_sigaction != nullptr) {
            previous.sa_sigaction(signal, info, context);
            return;
        }
        if (previous.sa_handler != SIG_DFL && previous.sa_handler != SIG_IGN) {
            previous.sa_handler(signal);
            return;
        }
        break;
    }
    // The default action: a fault comes again as the instruction runs again; a sent signal is raised again.
    if (info == nullptr || info->si_code <= 0) {
        raise(signal);
    }
}

}  // namespace

void install_crash_log(int fd) noexcept {
    g_log_fd = fd;
    // The starting thread's own stack for the handler; the host's other threads take theirs as they start.
    signal_stack::enter();
#if defined(NEBULA_CRASH_UNWIND_TABLES)
    _Unwind_Backtrace(unwind_frame, nullptr);  // the unwinder loaded and set up now, never first in a handler
#endif
#if defined(__APPLE__)
    static std::atomic<bool> watching{false};
    if (!watching.exchange(true)) _dyld_register_func_for_add_image(on_image);  // every image loaded so far, then each new one
#endif
    struct sigaction action {};
    action.sa_sigaction = on_fatal;
    action.sa_flags = SA_SIGINFO | SA_ONSTACK;
    sigemptyset(&action.sa_mask);
    for (std::size_t i = 0; i < std::size(kSignals); ++i) {
        sigaction(kSignals[i], &action, &g_previous[i]);
    }
}

void end_on_stop_signals() noexcept {
    struct sigaction action {};
    action.sa_handler = SIG_DFL;
    sigemptyset(&action.sa_mask);
    for (const int stop : {SIGTERM, SIGINT, SIGHUP}) {
        sigaction(stop, &action, nullptr);
    }
}

#else

void install_crash_log(int) noexcept {}
void end_on_stop_signals() noexcept {}

#endif

}  // namespace galaxy::sdl
