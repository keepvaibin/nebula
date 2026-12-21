// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The crash report (platform/sdl/crash_log.cpp, P-017, P-280) on Linux and the Mac: a child process installs it and
// faults. A null read on the main thread is reported with its address, the faulting pc, the frames and the modules; a
// stack overflow on a host thread that took its own signal stack (galaxy/signal_stack.h) is reported too, and said to
// be one. A thread with no stack of its own for the handler writes nothing there: the overflow case fails. A thread
// that comes with a small one (Android gives each thread about 16 KB) takes a larger one, as the handlers need (M-031):
// kept, the small one was overrun and the overflow ended the game with nothing written. Each child
// still ends by its signal (the handler before it runs, then the default action). Under a sanitizer, which owns the
// fault signals, the cases are not run. A stop signal (SIGTERM, SIGINT, SIGHUP) that SDL's handlers hold ends the
// process again after end_on_stop_signals(), as a fatal error's message box needs.
#include "sdl_host.h"
#include "galaxy/signal_stack.h"

#include <fcntl.h>
#include <pthread.h>
#include <signal.h>
#include <sys/wait.h>
#include <unistd.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <sstream>
#include <string>

#if defined(__has_feature)
#if __has_feature(address_sanitizer) || __has_feature(thread_sanitizer) || __has_feature(memory_sanitizer)
#define NEBULA_UNDER_SANITIZER 1
#endif
#endif
#if defined(__SANITIZE_ADDRESS__) || defined(__SANITIZE_THREAD__)
#define NEBULA_UNDER_SANITIZER 1
#endif

namespace galaxy::mod_crash {
// The mods' crash record is not this test's: nothing armed, nothing written.
void write(const char*) noexcept {}
}  // namespace galaxy::mod_crash

namespace {

int sFailures = 0;

void check(bool ok, const std::string& what) {
    if (!ok) {
        std::printf("FAIL %s\n", what.c_str());
        ++sFailures;
    }
}

volatile int* volatile sNothing = nullptr;

[[gnu::noinline]] int read_nothing() {
    return *sNothing;
}

[[gnu::noinline]] int deeper(int depth) {
    volatile char room[512];
    room[0] = static_cast<char>(depth);
    return deeper(depth + 1) + room[0];
}

void* overflow(void*) {
    galaxy::signal_stack::enter();  // as the host's threads do when they start (name_thread)
    return reinterpret_cast<void*>(static_cast<std::intptr_t>(deeper(0)));
}

// As Android starts its threads: a signal stack of 16 KB is the thread's before the host's enter() (M-031).
void* overflow_small_stack(void*) {
    constexpr std::size_t kSmall = 16u * 1024u;
    static char small[kSmall];
    stack_t alt{};
    alt.ss_sp = small;
    alt.ss_size = kSmall;
    (void)sigaltstack(&alt, nullptr);
    return overflow(nullptr);
}

// A child that holds SIGTERM, SIGINT and SIGHUP as SDL does (a handler that only notes them; SDL makes a quit event of
// them), lets them go by end_on_stop_signals() when `let_go`, then is sent `stop`: the signal that ended it, 0 when it
// lived on.
volatile sig_atomic_t sNoted = 0;
int stop_child(int stop, bool let_go) {
    const pid_t child = fork();
    if (child == 0) {
        struct sigaction held {};
        held.sa_handler = [](int) { sNoted = 1; };
        sigemptyset(&held.sa_mask);
        for (const int each : {SIGTERM, SIGINT, SIGHUP}) sigaction(each, &held, nullptr);
        if (let_go) galaxy::sdl::end_on_stop_signals();
        (void)raise(stop);
        _exit(sNoted != 0 ? 0 : 1);
    }
    int status = 0;
    (void)waitpid(child, &status, 0);
    return WIFSIGNALED(status) ? WTERMSIG(status) : 0;
}

// Runs `body` in a child with the report going to `log`; the child's end and the report's text.
template <typename Body>
std::string crash_child(const char* log, Body body, int& signal_out) {
    std::remove(log);
    const pid_t child = fork();
    if (child == 0) {
        const int fd = ::open(log, O_WRONLY | O_CREAT | O_TRUNC, 0644);
        galaxy::sdl::install_crash_log(fd);
        body();
        _exit(0);
    }
    int status = 0;
    (void)waitpid(child, &status, 0);
    signal_out = WIFSIGNALED(status) ? WTERMSIG(status) : 0;
    std::ifstream in(log);
    std::stringstream text;
    text << in.rdbuf();
    return text.str();
}

}  // namespace

int main() {
#if defined(NEBULA_UNDER_SANITIZER)
    std::printf("crash log: not run under a sanitizer\n");
    return 0;
#else
    const std::string folder = std::getenv("TMPDIR") != nullptr ? std::getenv("TMPDIR") : "/tmp";
    const std::string log = folder + "/nebula-crash-log-" + std::to_string(getpid()) + ".txt";

    // A thread that comes with a 16 KB signal stack (Android's) leaves enter() with one the handlers fit in (M-031).
    {
        pthread_t thread;
        std::size_t size = 0;
        pthread_create(&thread, nullptr, [](void* out) -> void* {
            static char small[16u * 1024u];
            stack_t alt{};
            alt.ss_sp = small;
            alt.ss_size = sizeof(small);
            (void)sigaltstack(&alt, nullptr);
            galaxy::signal_stack::enter();
            stack_t now{};
            (void)sigaltstack(nullptr, &now);
            *static_cast<std::size_t*>(out) = (now.ss_flags & SS_DISABLE) == 0 ? now.ss_size : 0u;
            return nullptr;
        }, &size);
        pthread_join(thread, nullptr);
        check(size >= galaxy::signal_stack::kBytes, "a 16 KB signal stack is replaced by one of 64 KB (" + std::to_string(size) + ")");
    }

    int signal = 0;
    std::string text = crash_child(log.c_str(), [] { (void)read_nothing(); }, signal);
    check(signal == SIGSEGV || signal == SIGBUS, "a null read ends the child by its signal");
    check(text.find("[crash] SIG") != std::string::npos && text.find("address 0x0,") != std::string::npos,
          "a null read is reported with its address:\n" + text);
    check(text.find("[crash] pc 0x") != std::string::npos && text.find("[crash]   #0 0x") != std::string::npos &&
              text.find("[crash]   #1 0x") != std::string::npos,
          "the faulting pc and the frames above it");
    {
        // Frame #0 is the faulting pc itself: the stack starts where the fault was, not in the handler.
        const std::size_t at = text.find("[crash] pc ");
        const std::string pc = at == std::string::npos ? std::string() : text.substr(at + 11u, text.find(' ', at + 11u) - at - 11u);
        check(!pc.empty() && text.find("[crash]   #0 " + pc + "\n") != std::string::npos, "frame #0 is the faulting pc:\n" + text);
    }
#if defined(__APPLE__)
    check(text.find("[crash] module 0x") != std::string::npos, "the modules, to read the addresses with");
#else
    check(text.find("[crash] map ") != std::string::npos, "the modules, to read the addresses with");
    for (std::size_t at = text.find("[crash] map "); at != std::string::npos; at = text.find("[crash] map ", at + 1u)) {
        const std::string row = text.substr(at, text.find('\n', at) - at);
        check(row.find('/') == std::string::npos && row.back() != ' ', "a module's file name, without its folder: " + row);
    }
#endif

    text = crash_child(log.c_str(), [] {
        pthread_attr_t attributes;
        pthread_attr_init(&attributes);
        pthread_attr_setstacksize(&attributes, 256u * 1024u);
        pthread_t thread;
        pthread_create(&thread, &attributes, overflow, nullptr);
        pthread_join(thread, nullptr);
    }, signal);
    check(signal == SIGSEGV || signal == SIGBUS, "a stack overflow ends the child by its signal");
    check(text.find("[crash] SIG") != std::string::npos && text.find("the stack is used up") != std::string::npos,
          "a stack overflow on a host thread is reported, as one:\n" + text);

    text = crash_child(log.c_str(), [] {
        pthread_attr_t attributes;
        pthread_attr_init(&attributes);
        pthread_attr_setstacksize(&attributes, 256u * 1024u);
        pthread_t thread;
        pthread_create(&thread, &attributes, overflow_small_stack, nullptr);
        pthread_join(thread, nullptr);
    }, signal);
    check(signal == SIGSEGV || signal == SIGBUS, "a stack overflow on a thread with a small signal stack ends by its signal");
    check(text.find("[crash] SIG") != std::string::npos && text.find("the stack is used up") != std::string::npos &&
              text.find("[crash]   #0 0x") != std::string::npos,
          "a thread that came with a 16 KB signal stack takes a larger one: its overflow is reported whole:\n" + text);

    // A fatal error's message box reads no events: a stop asked while it is up ends the game (end_on_stop_signals).
    // Held as SDL holds them, the stops are only noted and the child lives on (the case itself is sound).
    check(stop_child(SIGTERM, false) == 0, "a held SIGTERM is only noted");
    for (const int stop : {SIGTERM, SIGINT, SIGHUP}) {
        check(stop_child(stop, true) == stop,
              "after end_on_stop_signals, signal " + std::to_string(stop) + " ends the process");
    }

    std::remove(log.c_str());
    if (sFailures != 0) return 1;
    std::printf("crash log: all passed\n");
    return 0;
#endif
}
