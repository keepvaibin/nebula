// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
#pragma once

// Frame pipeline timeline, recorded with --diagnostics timeline, on every platform. Any thread appends a 32-byte
// record with one relaxed atomic increment and one clock read. Nothing is formatted during the run. At exit the
// records go to --timeline's file (default the diagnostics folder's timeline-<pid>.bin), analysed offline by
// tools/perf/timeline_digest.py. Timestamps are ticks of galaxy::qpc_now() (platform_time.h; the header gives the
// ticks a second): QueryPerformanceCounter on Windows, CLOCK_MONOTONIC nanoseconds on Linux and Android,
// CLOCK_UPTIME_RAW nanoseconds on Apple's systems. GPU timestamps and vblank times are in the same ticks.

#include "galaxy/platform_paths.h"
#include "galaxy/platform_time.h"

#if defined(_WIN32)
#include "galaxy/windows_api.h"
#elif defined(__APPLE__)
#include <pthread.h>
#else
#include <sys/syscall.h>
#include <unistd.h>
#endif

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

namespace galaxy::timeline {

enum class Event : std::uint16_t {
    SubmitBegin = 1,       // game: a frame's records handed to the renderer
    SubmitEnd = 2,         // game: handed over
    RenderBegin = 4,       // render: chunk dequeued
    RenderSubmitted = 6,   // render: command list executed and fence signaled. b=fence
    GpuBegin = 7,          // GPU timestamp at command-list start (QPC domain). a=fence
    GpuEnd = 8,            // GPU timestamp at command-list end (QPC domain). a=fence
    PresentBegin = 14,     // render: IDXGISwapChain::Present call. a=present ordinal, b=sync interval
    PresentEnd = 15,       // render: Present returned. a=present ordinal
    DisplayStats = 16,     // render: DXGI frame statistics. qpc=SyncQPCTime, a=PresentCount<<32|PresentRefreshCount
    DisplayCopy = 21,      // render: display picture copy executed. a=destination key
    SlotWaitBegin = 22,    // render: waiting for a frame slot's fence. a=fence
    SlotWaitEnd = 23,
    VBlank = 24,           // render: DWM composition timing. qpc=last vblank, a=refresh period (QPC ticks)
    DisplayPresented = 25, // render: display picture chosen for a present. a=slot, b=picture number
    GameFrame = 26,        // game: frame boundary marker. a=frame count
    ListOpsBegin = 27,     // render: a new list's queued registry and texture work begins. a=list serial
    ListOpsEnd = 28,
    WalkBegin = 29,        // render: a list walked for a picture. a=list serial, b=1 for a picture between game steps
    WalkEnd = 30,
    StepWaitBegin = 31,    // game: the step clock's wait for the next step begins. a=the step's due time (QPC)
    StepWaitEnd = 32,      // game: the wait returned
    ContentTime = 33,      // render: a picture of an interpolation sequence. qpc=the moment it shows, a=its list's game
                           // frame, b=t (0 the frame before, 1 this one) in millionths
    AcquireBegin = 34,     // render: waiting for a swap image (vkAcquireNextImageKHR, Metal's nextDrawable, Direct3D's
                           // frame latency object)
    AcquireEnd = 35,       // render: the wait returned. a=the image's index (Metal: 0), b=1 when it gave none
    GateWaitBegin = 36,    // render, Direct3D 12: a Present waits for pipeline creations in flight (core/present_gate.h).
                           // a=creations in flight
    GateWaitEnd = 37,
    PipelineMissed = 38,   // render: a draw found its pipeline not made yet (core/pipelines.cpp, missing): left out, or
                           // waited for with fixed steps, and made at the workers' queue's front. a=pipeline id, b=its key
    DisplayModel = 39,     // render, Direct3D and Vulkan: a present of a picture drawn for a refresh (dxgi_pacing.h; on
                           // Vulkan the refresh it asked for with present timing, renderer_vk.cpp). qpc=that refresh,
                           // a=the present's count (DisplayStats' PresentCount) or id, b=when it was ready to present
    QueueWaitBegin = 40,   // game: a frame waits for room in the render queue (render_core.cpp). a=chunks queued, b=limit
    QueueWaitEnd = 41,
    HistoryWaitBegin = 42, // render, Direct3D 12: a frame waits for a history slot's fence. a=fence
    HistoryWaitEnd = 43,
    RingMakeBegin = 44,    // render: an upload ring's buffer made on the render thread (gpu_upload_ring.cpp). b=bytes
    RingMakeEnd = 45,
    SlowFrame = 46,        // render: the gap since the last Present passed kSlowFrameMs. a=the gap in microseconds
};

// The rolling trace: the last kRollingRecords events, kept in every run (the full timeline off), and written to the
// diagnostics folder's slow-frame-<pid>-<n>.bin when a frame is slow (dump_rolling: a gap of kSlowFrameMs between
// Presents, or the host's watchdog before it reports a hang), at most kRollingDumps a run, the last of them the
// watchdog's alone, and the folder keeps the newest kRollingKept. The same format as dump()'s,
// version 2, its records oldest first: what led to a stall is on disk before the watchdog's 10 s.
inline constexpr std::uint64_t kRollingRecords = 16384u;  // 512 KB
inline constexpr unsigned kRollingDumps = 4u;
inline constexpr std::size_t kRollingKept = 8u;  // 4 MB, of every run together
inline constexpr unsigned kSlowFrameMs = 1000u;

struct Record {
    std::uint64_t qpc;
    std::uint64_t a;
    std::uint64_t b;
    std::uint32_t thread;
    std::uint16_t event;
    std::uint16_t valid;
};
static_assert(sizeof(Record) == 32);

struct State {
    Record* records = nullptr;
    std::uint64_t capacity = 0;
    std::atomic<std::uint64_t> next{0};
    bool enabled = false;
};

inline State g_state;

struct Rolling {
    Record* records = nullptr;  // kRollingRecords, written at next & (kRollingRecords - 1)
    std::atomic<std::uint64_t> next{0};
    std::atomic<unsigned> dumps{0};
    std::filesystem::path folder;  // where dump_rolling writes; empty: the diagnostics folder (a test sets its own)
};

inline Rolling g_rolling;

[[nodiscard]] inline bool enabled() noexcept { return g_state.enabled; }
// Whether an event is kept: the full timeline, or the rolling trace, on in every other run.
[[nodiscard]] inline bool recording() noexcept { return g_state.enabled || g_rolling.records != nullptr; }

[[nodiscard]] inline std::uint64_t now() noexcept { return static_cast<std::uint64_t>(::galaxy::qpc_now()); }

// The calling thread's id as the system's tools show it (32 bits; a record's thread).
[[nodiscard]] inline std::uint32_t thread_id() noexcept {
#if defined(_WIN32)
    return static_cast<std::uint32_t>(GetCurrentThreadId());
#else
    // One system call a thread, then a thread-local read (constant initialised: no guard, nothing run at load).
    thread_local std::uint32_t id = 0u;
    if (id == 0u) {
#if defined(__APPLE__)
        std::uint64_t tid = 0u;
        (void)pthread_threadid_np(nullptr, &tid);
        id = static_cast<std::uint32_t>(tid);
#else
        id = static_cast<std::uint32_t>(syscall(SYS_gettid));
#endif
    }
    return id;
#endif
}

inline void record_at(Event event, std::uint64_t qpc, std::uint64_t a = 0u,
                      std::uint64_t b = 0u) noexcept {
    Record* slot = nullptr;
    if (g_state.enabled) {
        const std::uint64_t index = g_state.next.fetch_add(1u, std::memory_order_relaxed);
        if (index >= g_state.capacity) return;
        slot = &g_state.records[index];
    } else if (g_rolling.records != nullptr) {
        slot = &g_rolling.records[g_rolling.next.fetch_add(1u, std::memory_order_relaxed) & (kRollingRecords - 1u)];
    } else {
        return;
    }
    Record& r = *slot;
    r.qpc = qpc;
    r.a = a;
    r.b = b;
    r.thread = thread_id();
    r.event = static_cast<std::uint16_t>(event);
    r.valid = 1u;
}

inline void record(Event event, std::uint64_t a = 0u, std::uint64_t b = 0u) noexcept {
    if (!g_state.enabled && g_rolling.records == nullptr) return;
    record_at(event, now(), a, b);
}

// A frame's time on the graphics card, as a renderer reads its two timestamps back (GpuBegin, GpuEnd): `ended` is its end in
// this clock where the renderer can tell (a calibrated clock), else 0 and the pair stands at the moment it is read; `ms` is
// the card's own measure either way.
inline void record_gpu(std::uint64_t ended, double ms, std::uint64_t fence) noexcept {
    if (!recording() || !(ms >= 0.0)) return;
    const std::uint64_t end = ended != 0u ? ended : now();
    const std::uint64_t length = static_cast<std::uint64_t>(ms * static_cast<double>(::galaxy::qpc_frequency()) / 1000.0);
    record_at(Event::GpuBegin, end > length ? end - length : 0u, fence);
    record_at(Event::GpuEnd, end, fence);
}

// Called once on the main thread before any worker thread starts.
inline void initialize() noexcept {
    if (!::galaxy::diagnosing(::galaxy::kDiagnoseTimeline)) {
        // The rolling trace instead (kRollingRecords): 512 KB, zeroed so an unwritten record reads as invalid.
        g_rolling.records = static_cast<Record*>(std::calloc(static_cast<std::size_t>(kRollingRecords), sizeof(Record)));
        return;
    }
    // Events: 128 MB of address space, its pages taken as records fill them; about four minutes of an uncapped run
    // at 2000 pictures a second (seven events a picture).
    constexpr std::uint64_t capacity = 4'000'000u;
    void* memory = std::malloc(static_cast<std::size_t>(capacity * sizeof(Record)));
    if (memory == nullptr) return;
    g_state.records = static_cast<Record*>(memory);
    g_state.capacity = capacity;
    g_state.enabled = true;
    std::fprintf(stderr, "[frame-timeline] enabled capacity=%llu\n",
                 static_cast<unsigned long long>(capacity));
}

// Writes the records once, at orderly exit, after the worker threads stopped.
inline void dump() noexcept {
    if (!g_state.enabled) return;
    g_state.enabled = false;
    std::filesystem::path path;
    try {
        if (!::galaxy::launch_args().timeline.empty()) {
            path = ::galaxy::launch_args().timeline;
        } else {
            const std::filesystem::path folder = ::galaxy::nebula_diagnostics_directory();
            if (folder.empty()) return;
            path = folder / ("timeline-" + std::to_string(::galaxy::current_process_id()) + ".bin");
        }
    } catch (...) {
        return;
    }
    // The path as UTF-8 for the log line (C++20's u8string is char8_t text).
    const std::u8string shown = path.generic_u8string();
    const char* const shown_text = reinterpret_cast<const char*>(shown.c_str());
    std::FILE* const file = ::galaxy::open_path(path, "wb");
    if (file == nullptr) {
        std::fprintf(stderr, "[frame-timeline] cannot create %s\n", shown_text);
        return;
    }
    const std::uint64_t written_count = g_state.next.load(std::memory_order_acquire);
    const std::uint64_t count = written_count < g_state.capacity ? written_count : g_state.capacity;
    std::uint64_t header[8]{};
    std::memcpy(&header[0], "NBTL0001", 8);
    header[1] = 1u;  // format version
    header[2] = static_cast<std::uint64_t>(::galaxy::qpc_frequency());
    header[3] = count;
    header[4] = written_count;
    header[5] = ::galaxy::current_process_id();
    bool ok = std::fwrite(header, sizeof(header), 1u, file) == 1u;
    if (ok && count != 0u) {
        ok = std::fwrite(g_state.records, sizeof(Record), static_cast<std::size_t>(count), file) == count;
    }
    ok = std::fclose(file) == 0 && ok;
    std::fprintf(stderr, "[frame-timeline] wrote %llu of %llu events to %s ok=%d\n",
                 static_cast<unsigned long long>(count), static_cast<unsigned long long>(written_count),
                 shown_text, ok ? 1 : 0);
}

// The folder's slow-frame files past the newest `count` removed. A file that cannot be read or removed stays.
inline void keep_newest_rolling(const std::filesystem::path& folder, std::size_t count) noexcept {
    try {
        std::vector<std::pair<std::filesystem::file_time_type, std::filesystem::path>> files;
        std::error_code error;
        for (std::filesystem::directory_iterator it(folder, error), end; !error && it != end; it.increment(error)) {
            const std::string name = it->path().filename().string();
            std::error_code unread;
            const auto written = it->last_write_time(unread);
            if (!unread && name.starts_with("slow-frame-") && name.ends_with(".bin")) files.emplace_back(written, it->path());
        }
        std::sort(files.begin(), files.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
        for (std::size_t i = count; i < files.size(); ++i) {
            std::error_code kept;
            (void)std::filesystem::remove(files[i].second, kept);
        }
    } catch (...) {
    }
}

// The rolling trace written now (a slow frame, a watchdog about to report a hang): its records oldest first, as long as
// this run has written fewer than `most` (a slow frame leaves the last for the watchdog). Records still being written by
// other threads may be torn: each carries `valid`, and a reader drops what it cannot place. Returns whether a file was
// written.
inline bool dump_rolling(const char* why, unsigned most = kRollingDumps) noexcept {
    if (g_rolling.records == nullptr) {
        return false;
    }
    unsigned before = g_rolling.dumps.load(std::memory_order_relaxed);
    do {
        if (before >= most) {
            return false;
        }
    } while (!g_rolling.dumps.compare_exchange_weak(before, before + 1u, std::memory_order_relaxed));
    std::filesystem::path path;
    try {
        const std::filesystem::path folder =
            g_rolling.folder.empty() ? ::galaxy::nebula_diagnostics_directory() : g_rolling.folder;
        if (folder.empty()) return false;
        // Room for this one first, so the folder never holds more than kRollingKept.
        keep_newest_rolling(folder, kRollingKept - 1u);
        path = folder / ("slow-frame-" + std::to_string(::galaxy::current_process_id()) + "-" + std::to_string(before + 1u) + ".bin");
    } catch (...) {
        return false;
    }
    const std::u8string shown = path.generic_u8string();
    const char* const shown_text = reinterpret_cast<const char*>(shown.c_str());
    std::FILE* const file = ::galaxy::open_path(path, "wb");
    if (file == nullptr) {
        std::fprintf(stderr, "[frame-timeline] cannot create %s\n", shown_text);
        return false;
    }
    const std::uint64_t written = g_rolling.next.load(std::memory_order_acquire);
    const std::uint64_t count = written < kRollingRecords ? written : kRollingRecords;
    const std::uint64_t first = written - count;
    std::uint64_t header[8]{};
    std::memcpy(&header[0], "NBTL0001", 8);
    header[1] = 2u;  // format version: the rolling trace
    header[2] = static_cast<std::uint64_t>(::galaxy::qpc_frequency());
    header[3] = count;
    header[4] = written;
    header[5] = ::galaxy::current_process_id();
    bool ok = std::fwrite(header, sizeof(header), 1u, file) == 1u;
    for (std::uint64_t i = 0; ok && i < count; ++i) {
        ok = std::fwrite(&g_rolling.records[(first + i) & (kRollingRecords - 1u)], sizeof(Record), 1u, file) == 1u;
    }
    ok = std::fclose(file) == 0 && ok;
    std::fprintf(stderr, "[frame-timeline] %s: the last %llu events written to %s ok=%d\n", why,
                 static_cast<unsigned long long>(count), shown_text, ok ? 1 : 0);
    return ok;
}

// Each Present, from the renderer, with whether the game is in play (core/present_gate.h): a gap between two Presents in
// play past kSlowFrameMs is a SlowFrame event, and the rolling trace is written (dump_rolling). Out of play (a load
// skips Presents while it waits for pipelines) no gap counts.
inline std::atomic<std::uint64_t> g_last_present_in_play{0};
inline void note_present(bool in_play) noexcept {
    const std::uint64_t at = in_play ? now() : 0u;
    const std::uint64_t before = g_last_present_in_play.exchange(at, std::memory_order_relaxed);
    if (at == 0u || before == 0u || at <= before) {
        return;
    }
    const auto frequency = static_cast<std::uint64_t>(::galaxy::qpc_frequency());
    const std::uint64_t gap_us = frequency != 0u ? (at - before) / frequency * 1'000'000u + (at - before) % frequency * 1'000'000u / frequency : 0u;
    if (gap_us >= std::uint64_t{kSlowFrameMs} * 1000u) {
        record_at(Event::SlowFrame, at, gap_us);
        (void)dump_rolling("a slow frame", kRollingDumps - 1u);
    }
}

}  // namespace galaxy::timeline
