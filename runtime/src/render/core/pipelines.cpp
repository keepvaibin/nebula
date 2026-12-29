// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
#include "render/core/pipelines.h"
#include "render/core/fade_stencil.h"

#include "galaxy/thread_wait.h"
#include "galaxy/atomic_file.h"
#include "galaxy/cpu_count.h"
#include "galaxy/frame_timeline.h"
#include "galaxy/windows_power.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <string>

#include "galaxy/render/program_table.h"
#include "render/core/pipeline_cache_file.h"
#include "render/core/pipeline_workers.h"
#include "render/core/present_gate.h"

#if defined(__APPLE__)
#include <TargetConditionals.h>
#include <mach/mach.h>
#if TARGET_OS_IPHONE
#include <os/proc.h>
#endif
#elif !defined(_WIN32)
#include <string>
#endif
#include <new>

namespace galaxy::render::core {

namespace {
// The jobs finished while a drain waits for them, across devices (pipelines_prepared, the host's hang report).
std::atomic<std::uint32_t> g_draining{0u};
std::atomic<std::uint64_t> g_prepared{0u};

// The physical memory free now, bytes (0: not known): what the start's compiles may take a share of (pipeline_workers.h).
std::uint64_t available_physical_bytes() noexcept {
#if defined(_WIN32)
    MEMORYSTATUSEX status{};
    status.dwLength = sizeof(status);
    return GlobalMemoryStatusEx(&status) != FALSE ? static_cast<std::uint64_t>(status.ullAvailPhys) : 0u;
#elif defined(__APPLE__) && TARGET_OS_IPHONE
    return static_cast<std::uint64_t>(os_proc_available_memory());  // what this app may still take before the system ends it
#elif defined(__APPLE__)
    vm_statistics64_data_t vm{};
    mach_msg_type_number_t count = HOST_VM_INFO64_COUNT;
    if (host_statistics64(mach_host_self(), HOST_VM_INFO64, reinterpret_cast<host_info64_t>(&vm), &count) != KERN_SUCCESS) {
        return 0u;
    }
    return (static_cast<std::uint64_t>(vm.free_count) + vm.inactive_count + vm.purgeable_count) * vm_page_size;
#else
    // Linux and Android: the kernel's estimate of what can be had without swapping.
    std::ifstream meminfo("/proc/meminfo");
    std::string line;
    while (std::getline(meminfo, line)) {
        unsigned long long kib = 0u;
        if (std::sscanf(line.c_str(), "MemAvailable: %llu kB", &kib) == 1) {
            return static_cast<std::uint64_t>(kib) * 1024u;
        }
    }
    return 0u;
#endif
}

thread_local bool tl_out_of_memory = false;
thread_local bool tl_device_lost = false;
thread_local PipelineSeat tl_seat;

// How long a stop waits for a creation in the driver before it goes on without its worker (pipeline_crew.h). Most end within
// 20 ms once the workers are raised; those that did not took seconds.
constexpr std::chrono::milliseconds kStopPatience{100};

std::int64_t steady_ticks() noexcept {
    return std::chrono::steady_clock::now().time_since_epoch().count();
}

// An entry as Pipelines.bin's record (nebula_frame_list.h NEBULA_PIPELINE_RECORD_BYTES, then its inputs), in hexadecimal.
std::string record_hex(const PipelineEntry& entry) {
    unsigned char header[NEBULA_PIPELINE_RECORD_BYTES];
    std::memcpy(header, &entry.desc.vertex, 8u);
    std::memcpy(header + 8, &entry.desc.pixel, 8u);
    std::memcpy(header + 16, &entry.desc.state, 4u);
    const auto count = static_cast<std::uint32_t>(entry.inputs.size());
    std::memcpy(header + 20, &count, 4u);
    std::memcpy(header + 24, &entry.desc.position_stride, 4u);
    static constexpr char kDigits[] = "0123456789abcdef";
    std::string text;
    text.reserve((sizeof(header) + entry.inputs.size() * NEBULA_LAYOUT_INPUT_BYTES) * 2u);
    const auto add = [&text](const unsigned char* bytes, std::size_t size) {
        for (std::size_t i = 0; i < size; ++i) {
            text += kDigits[bytes[i] >> 4u];
            text += kDigits[bytes[i] & 15u];
        }
    };
    add(header, sizeof(header));
    for (const NebulaLayoutInput& input : entry.inputs) {
        unsigned char bytes[NEBULA_LAYOUT_INPUT_BYTES];
        std::memcpy(bytes, &input.semantic, 2u);
        bytes[2] = input.stream;
        bytes[3] = input.format;
        std::memcpy(bytes + 4, &input.offset, 4u);
        std::memcpy(bytes + 8, &input.stride, 4u);
        add(bytes, sizeof(bytes));
    }
    return text;
}

}  // namespace

PipelineSeat& pipeline_seat() noexcept {
    return tl_seat;
}

void note_pipeline_out_of_memory() noexcept {
    tl_out_of_memory = true;
}

void note_pipeline_device_lost() noexcept {
    tl_device_lost = true;
}

void Pipelines::initialize(gpu::Device* device, RootLayout root, void* backend) {
    device_ = device;
    root_ = root;
    backend_ = backend;
    quit_ = false;
    started_ = std::chrono::steady_clock::now();
    created_.store(0u, std::memory_order_relaxed);  // counts are this device's
    saved_.store(0u, std::memory_order_relaxed);
    saved_at_.store(steady_ticks(), std::memory_order_relaxed);
    failures_.store(0u, std::memory_order_relaxed);
    misses_.store(0u, std::memory_order_relaxed);
    reported_.store(false, std::memory_order_relaxed);
    scene_drawn_.store(false, std::memory_order_relaxed);  // a new device's play begins at its own first scene
    scene_shown_.store(false, std::memory_order_relaxed);
    restored_ = std::exchange(initialized_, true);
    gPresentGate.set_in_play(false);
    later_.store(0u, std::memory_order_relaxed);
    pending_.store(0u, std::memory_order_relaxed);  // the jobs a stop dropped were counted: kept, this device's set never drained
    in_jobs_.store(0u, std::memory_order_seq_cst);  // a worker the last stop left behind never counts itself out
    vis_left_.store(0u, std::memory_order_relaxed);
    vis_needed_.store(0u, std::memory_order_relaxed);
    // Workers at the lowest priority (worker()): the list is prepared by whatever the game and render threads leave idle,
    // and no frame waits for it. A stage's load waits for its pipelines with the workers raised (set_hurried); a draw whose
    // pipeline is not made yet is left out in play (before play it waits) and its job moved to the queue's front (missing),
    // never built on the draw's thread; idle workers cost nothing. How many: pipeline_workers.h, from the cores and the memory free now.
    memory_failed_.clear();
    memory_wait_until_.store(0, std::memory_order_relaxed);
    memory_failures_.store(0u, std::memory_order_relaxed);
    {
        std::lock_guard guard(lock_);
        prepared_settings_.clear();  // their jobs went with the stop: prepared again for this device
    }
    const unsigned cores = logical_cores();
    const std::uint64_t available = available_physical_bytes();
    const unsigned count = pipeline_worker_count(cores, available);
    std::fprintf(stderr, "[pipelines] %u workers (%u logical processors, %llu MB of memory free)\n", count, cores,
                 static_cast<unsigned long long>(available >> 20u));
    workers_ = count;
    worker_raised_ = std::make_unique<std::atomic<bool>[]>(count);
    crew_ = std::make_shared<PipelineCrew>(count);
    const std::lock_guard raising(raise_lock_);
    for (unsigned i = 0; i < count; ++i) {
        threads_.emplace_back([this, i, crew = crew_] {
            pipeline_seat() = PipelineSeat{crew.get(), i};
            worker(i, worker_raised_[i]);
            crew->ended(i);
        });
    }
}

// Someone waits for the workers (a draw, a load, the start): every one runs at the normal priority, the job it is in too.
// Raised only at their next job, beside busy threads of the normal priority those at the lowest stood in their builds, or
// waited idle to be run at all, until Windows lifted them seconds later: a start waited 14 s for its last 27 pipelines, and
// 62 draws waiting one after another held the picture after a second device loss for 10 s (DUO1/F-003). What is waited for
// is told first (draws_waiting_, hurried_): a worker that lowers itself meanwhile reads it after and raises itself again.
void Pipelines::raise_workers() {
    const std::lock_guard raising(raise_lock_);
    if (stopping_.load(std::memory_order_seq_cst)) {
        return;  // a stop has raised them higher
    }
    for (std::size_t i = 0; i < threads_.size(); ++i) {
        if (!worker_raised_[i].exchange(true, std::memory_order_seq_cst)) {
            galaxy::host::raise_waited_thread(threads_[i]);
        }
    }
}

Pipelines::DrawWaits::DrawWaits(Pipelines& pipelines) : pipelines_(pipelines) {
    pipelines_.draws_waiting_.fetch_add(1u, std::memory_order_seq_cst);
    pipelines_.raise_workers();
    if constexpr (kPipelinePhone) {
        { const std::lock_guard guard(pipelines_.lock_); }
        pipelines_.wake_.notify_all();
    }
}

Pipelines::DrawWaits::~DrawWaits() {
    pipelines_.draws_waiting_.fetch_sub(1u, std::memory_order_seq_cst);
}

void Pipelines::shutdown() noexcept {
    // A worker in a job finishes it at the normal priority: the caller (a device restore, the end) waits for it (N-1072).
    // Raised before the queue's lock is taken (P-333): a worker at the lowest preempted inside the lock by busy threads of
    // the normal priority holds it, and this thread with it, until Windows lifts it against starvation about 4 s later (a
    // second device loss while 6,544 jobs failed one after another: "pipeline workers stopped 4914").
    // Above the normal priority for the stop (DUO1/F-003): a worker in a build in the driver cannot be cut short (the call
    // holds the device the restore is about to release), and raised only to the normal priority it shared a CPU busy with
    // normal threads: one restore waited 8.2 s for its build. Above them it finishes at the driver's own pace.
    const auto stop_began = std::chrono::steady_clock::now();
    stopping_.store(true, std::memory_order_seq_cst);
    last_stop_ = StopTimes{};
    last_stop_.in_jobs = in_jobs_.load(std::memory_order_seq_cst);
    last_job_end_.store(0, std::memory_order_relaxed);
    const auto raise = [this] {
        const std::lock_guard raising(raise_lock_);
        for (std::thread& thread : threads_) {
            galaxy::host::raise_waited_thread(thread);
#if defined(_WIN32)
            (void)SetThreadPriority(static_cast<HANDLE>(thread.native_handle()), THREAD_PRIORITY_ABOVE_NORMAL);
#endif
        }
    };
    raise();
    {
        const std::unique_lock guard = lock_raising(lock_, raise);
        quit_ = true;
        jobs_.clear();
        later_.fetch_sub(static_cast<std::uint32_t>(left_jobs_.size()), std::memory_order_relaxed);  // a running one counts down
        left_jobs_.clear();
        urgent_.clear();
    }
    wake_.notify_all();
    made_.notify_all();
    const auto told = std::chrono::steady_clock::now();
    last_stop_.lock_ms = std::chrono::duration_cast<std::chrono::milliseconds>(told - stop_began).count();
    // On Vulkan a worker still in the driver after a moment is left to it (DUO1/F-003: raised as they are, the second of two
    // losses beside a busy CPU still waited 5 to 6 s for one call). Its thread goes with the lost device (destroy_all).
    const std::vector<std::size_t> left = crew_ != nullptr ? crew_->stop(kStopPatience, raise) : std::vector<std::size_t>{};
    last_stop_.crew_ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - told).count();
    for (std::size_t i = 0u, next = 0u; i < threads_.size(); ++i) {
        if (next < left.size() && left[next] == i) {
            ++next;
            // No more than any other thread now, but no less: it may hold a lock of the driver's that the new device needs.
            galaxy::host::raise_waited_thread(threads_[i]);
            left_threads_.push_back(std::move(threads_[i]));
        } else {
            threads_[i].join();
        }
    }
    last_stop_.left = static_cast<std::uint32_t>(left.size());
    {
        const std::lock_guard raising(raise_lock_);
        threads_.clear();
        stopping_.store(false, std::memory_order_relaxed);
    }
    const auto joined = std::chrono::steady_clock::now();
    last_stop_.joins_ms = std::chrono::duration_cast<std::chrono::milliseconds>(joined - stop_began).count();
    if (const std::int64_t ended = last_job_end_.load(std::memory_order_relaxed); ended != 0) {
        const auto at = std::chrono::steady_clock::time_point(std::chrono::steady_clock::duration(ended));
        last_stop_.jobs_ms = std::chrono::duration_cast<std::chrono::milliseconds>(at - stop_began).count();
    }
    // The forms stored before the cache's last write are the ones it holds.
    TargetsFile stored;
    try {
        stored = targets_now();
    } catch (...) {
    }
    destroy_all();
    save_targets(std::move(stored));
    // What the driver refused belongs to this device: the next one is asked again (N-4024).
    refused_.clear();
    refused_pairs_.clear();
    memory_failed_.clear();
    memory_wait_until_.store(0, std::memory_order_relaxed);
    for (auto& root : directories_) {
        if (Directory* directory = root.exchange(nullptr)) {
            for (auto& page : directory->pages) { delete page.load(); }
            delete directory;
        }
    }
    last_stop_.cache_ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - joined).count();
}

std::size_t Pipelines::save() noexcept {
    // The forms stored before the write are the ones the cache holds.
    TargetsFile stored;
    try {
        stored = targets_now();
    } catch (...) {
    }
    saved_.store(created_.load(std::memory_order_acquire) + passes_.load(std::memory_order_relaxed), std::memory_order_relaxed);
    saved_at_.store(steady_ticks(), std::memory_order_relaxed);
    const std::size_t written = save_cache();
    save_targets(std::move(stored));
    save_took_.store(steady_ticks() - saved_at_.load(std::memory_order_relaxed), std::memory_order_relaxed);
    return written;
}

void Pipelines::follow_saves(std::uint32_t passes) noexcept {
    passes_.store(passes, std::memory_order_relaxed);
    const std::int64_t since = steady_ticks() - saved_at_.load(std::memory_order_relaxed);
    if (!save_asked_.load(std::memory_order_relaxed) &&
        pipeline_save_due(kPipelinePhone, gPresentGate.in_play(), unsaved(passes), std::chrono::steady_clock::duration(since),
                          std::chrono::steady_clock::duration(save_took_.load(std::memory_order_relaxed)))) {
        {
            const std::lock_guard guard(lock_);  // a worker between its wait's test and its sleep sees it
            save_asked_.store(true, std::memory_order_relaxed);
        }
        wake_.notify_one();
    }
}

std::uint64_t Pipelines::unsaved(std::uint32_t passes) const noexcept {
    const std::uint64_t made = created_.load(std::memory_order_relaxed) + passes;
    const std::uint64_t saved = saved_.load(std::memory_order_relaxed);
    return made > saved ? made - saved : 0u;
}

void Pipelines::request_save() noexcept {
    if constexpr (kPipelinePhone) {
        if (unsaved(passes_.load(std::memory_order_relaxed)) == 0u) {
            return;
        }
        try {
            {
                const std::lock_guard guard(lock_);
                save_asked_.store(true, std::memory_order_relaxed);
            }
            wake_.notify_one();
        } catch (...) {
            // The lock failed: the next look asks again.
        }
    }
}

// Where only some workers take a job, waking one may wake one that does not.
void Pipelines::wake_worker() noexcept {
    if constexpr (kPipelinePhone) {
        wake_.notify_all();
    } else {
        wake_.notify_one();
    }
}

std::atomic<gpu::Pipeline*>* Pipelines::cell(std::uint64_t id, unsigned variant, unsigned aux) {
    const std::uint32_t key = key_of(variant, aux);
    Page* page = page_of(id);
    if (page == nullptr) {
        const auto root = static_cast<std::size_t>(id >> (kPageBits + kDirectoryBits));
        if (root >= directories_.size()) { throw std::out_of_range("pipeline ID outside the native namespaces"); }
        std::lock_guard guard(lock_);
        Directory* directory = directories_[root].load(std::memory_order_acquire);
        if (directory == nullptr) {
            directory = new Directory();
            directories_[root].store(directory, std::memory_order_release);
        }
        auto& at = directory->pages[(id >> kPageBits) & (kDirectorySize - 1u)];
        page = at.load(std::memory_order_acquire);
        if (page == nullptr) { page = new Page(); at.store(page, std::memory_order_release); }
    }
    return &page->rows[id & kPageMask][key];
}

gpu::Pipeline* Pipelines::publish(std::atomic<gpu::Pipeline*>& at, gpu::Pipeline* built) noexcept {
    gpu::Pipeline* expected = nullptr;
    if (at.compare_exchange_strong(expected, built, std::memory_order_acq_rel)) {
        created_.fetch_add(1u, std::memory_order_release);
        return built;
    }
    return expected;
}

namespace {

// Two refusals in different states: the pair's code is what the driver cannot take.
constexpr unsigned kPairRefusals = 2u;

std::uint64_t pair_key(const PipelineEntry& entry) noexcept {
    return entry.desc.vertex * 0x9E3779B97F4A7C15ull ^ entry.desc.pixel;
}

}  // namespace

void Pipelines::refuse(std::uint64_t id, const PipelineEntry& entry, unsigned variant, unsigned aux) {
    failures_.fetch_add(1u, std::memory_order_relaxed);
    std::lock_guard guard(lock_);
    refused_.insert(std::uint64_t{id} << 9u | key_of(variant, aux));
    if (++refused_pairs_[pair_key(entry)] == kPairRefusals) {
        std::fprintf(stderr, "[pipelines] programs %llx %llx refused twice: not asked for again\n",
                     static_cast<unsigned long long>(entry.desc.vertex), static_cast<unsigned long long>(entry.desc.pixel));
    }
}

void Pipelines::failed(std::uint64_t id, const PipelineEntry& entry, unsigned variant, unsigned aux, Failure why, const Job* job) {
    if (why == Failure::device_lost) {
        return;  // the device's loss, not the pipeline's: the renderer starts again on a new device
    }
    if (why == Failure::memory) {
        memory_failures_.fetch_add(1u, std::memory_order_relaxed);
        memory_wait_until_.store(steady_ticks() + std::chrono::duration_cast<std::chrono::steady_clock::duration>(
                                                      std::chrono::milliseconds(kPipelineMemoryWaitMs)).count(),
                                 std::memory_order_relaxed);
        bool again = false;
        {
            std::lock_guard guard(lock_);
            again = ++memory_failed_[std::uint64_t{id} << 9u | key_of(variant, aux)] < kPipelineMemoryTries;
            if (again && job != nullptr && !quit_) {
                Job later = *job;
                later.deferred = true;  // not counted in pending_ again: the start's drain does not wait for it
                later.vis = later.needed = false;
                left_jobs_.push_back(std::move(later));
                later_.fetch_add(1u, std::memory_order_relaxed);
            }
        }
        std::fprintf(stderr, "[pipelines] out of memory building %llx %llx variant %u aux %u: %s\n",
                     static_cast<unsigned long long>(entry.desc.vertex), static_cast<unsigned long long>(entry.desc.pixel), variant,
                     aux, again ? "the workers wait, then it is built again" : "refused");
        if (again) {
            return;
        }
        // The last try: refused, but not counted against the program pair (its code is not what failed).
        failures_.fetch_add(1u, std::memory_order_relaxed);
        std::lock_guard guard(lock_);
        refused_.insert(std::uint64_t{id} << 9u | key_of(variant, aux));
        return;
    }
    refuse(id, entry, variant, aux);
}

gpu::Pipeline* Pipelines::build_noting(const PipelineEntry& entry, unsigned variant, unsigned aux, Failure& why) {
    tl_out_of_memory = false;
    tl_device_lost = false;
    gpu::Pipeline* const built = build(entry, variant, aux);
    why = tl_device_lost ? Failure::device_lost : tl_out_of_memory ? Failure::memory : Failure::refused;
    tl_out_of_memory = false;
    tl_device_lost = false;
    return built;
}

bool Pipelines::waiting_for_memory(std::uint64_t key) {
    if (steady_ticks() >= memory_wait_until_.load(std::memory_order_relaxed)) {
        return false;
    }
    std::lock_guard guard(lock_);
    return memory_failed_.count(key) != 0u;
}

bool Pipelines::pair_refused(const PipelineEntry& entry) {
    std::lock_guard guard(lock_);
    const auto found = refused_pairs_.find(pair_key(entry));
    return found != refused_pairs_.end() && found->second >= kPairRefusals;
}

gpu::Pipeline* Pipelines::missing(std::uint64_t id, const PipelineEntry& entry, unsigned variant, unsigned aux, bool stands_in) {
    std::atomic<gpu::Pipeline*>* const at = cell(id, variant, aux);
    if (gpu::Pipeline* existing = at->load(std::memory_order_acquire); existing != nullptr) {
        return existing;
    }
    // Fixed steps, and before play (no picture with a scene yet: the start's set is being made and the start waits for it
    // anyway): the draw waits for its urgent job (made by a worker, not here), whatever it ends in. So does the first draw of a
    // form the start left in the driver's cache (defer): that is a short load, and the pictures until its end lacked the draw.
    const Page* const page = page_of(id);
    const bool cached = !stands_in && target_form(variant, aux) && page->left[id & kPageMask].load(std::memory_order_relaxed) != 0u;
    const bool waits = cached || wait_for_missing_.load(std::memory_order_relaxed) || !scene_shown_.load(std::memory_order_relaxed);
    const auto began = std::chrono::steady_clock::now();
    bool first = false;
    std::optional<DrawWaits> waiting;
    if (waits) {
        waiting.emplace(*this);  // before the queue's lock is asked for: a lowered worker stopped inside it would hold it
    }
    const std::uint32_t key = key_of(variant, aux);
    const std::uint64_t form = std::uint64_t{id} << 9u | key;
    std::atomic<std::uint32_t>& missed = page_of(id)->missed[id & kPageMask][key >> 5u];
    const std::uint32_t bit = 1u << (key & 31u);
    if ((missed.load(std::memory_order_relaxed) & bit) == 0u) {
        bool refused = false;
        {
            std::lock_guard guard(lock_);
            refused = refused_.count(form) != 0u;
        }
        refused = refused || pair_refused(entry);
        if (!refused && waiting_for_memory(form)) {
            return nullptr;  // asked again once the workers' wait is over (pipeline_workers.h)
        }
        {
            // The bit and the urgent entry under one lock: a draw on another record worker that finds the bit set and waits
            // (wait_for_missing_) finds the form in urgent_ until its pipeline is published or its job has ended.
            std::lock_guard guard(lock_);
            first = (missed.fetch_or(bit, std::memory_order_relaxed) & bit) == 0u;
            if (first && !refused && !quit_) {
                urgent_.insert(form);
            }
        }
        if (refused) {
            return nullptr;  // a refused form is not asked for again: the bit keeps later draws off the lock
        }
        if (first) {
            note_missed(id, entry, variant, aux, form, *at, stands_in, waits, cached);
        }
    }
    if (!waits) {
        return at->load(std::memory_order_acquire);
    }
    {
        std::unique_lock guard(lock_);
        const galaxy::NamedWait named("a pipeline being made");
        made_.wait(guard, [&] { return quit_ || at->load(std::memory_order_acquire) != nullptr || urgent_.count(form) == 0u; });
    }
    if (first && cached && scene_shown_.load(std::memory_order_relaxed)) {
        std::fprintf(stderr, "[pipelines] a texture target's pipeline came from the driver's cache at its first draw: programs %llx %llx, %.1f ms\n",
                     static_cast<unsigned long long>(entry.desc.vertex), static_cast<unsigned long long>(entry.desc.pixel),
                     std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - began).count());
    }
    return at->load(std::memory_order_acquire);
}

void Pipelines::note_missed(std::uint64_t id, const PipelineEntry& entry, unsigned variant, unsigned aux, std::uint64_t form,
                            std::atomic<gpu::Pipeline*>& at, bool stands_in, bool waits, bool cached) {
    if (!stands_in) {
        misses_.fetch_add(1u, std::memory_order_relaxed);
        ::galaxy::timeline::record(::galaxy::timeline::Event::PipelineMissed, id, key_of(variant, aux));
    }
    // Where pipelines link from parts, the draw gets a quick link now and a worker replaces it with the optimised one.
    gpu::Pipeline* const linked = stands_in ? nullptr : build_fast(entry, variant, aux);
    if (!stands_in && !cached && scene_shown_.load(std::memory_order_relaxed) &&
        !(vis_left() != 0u && (aux_vis(aux) || aux == kAuxFirstInterface))) {
        // (A visibility form still in the queue behind a tracer turned on in play, vis_needed, is one its list names; so is a form left
        // in the driver's cache.)
        // After a scene's first picture each load has waited for what it registered: a miss here is a form no load named.
        const char* const then = linked != nullptr ? "linked from parts at once"
                                 : waits           ? "the draw waits for its worker"
                                                   : "left out until it is made";
        // The record as a line of crates/nebula-import/data/site_pipelines.txt: the cook's list then names it, and every
        // load registers it before its first picture.
        std::fprintf(stderr, "[pipelines] missed by a draw in play: programs %llx %llx variant %u aux %u, %s; record %s\n",
                     static_cast<unsigned long long>(entry.desc.vertex), static_cast<unsigned long long>(entry.desc.pixel), variant,
                     aux, then, record_hex(entry).c_str());
    }
    if (linked != nullptr) {
        gpu::Pipeline* const published = publish(at, linked);
        bool queued = false;
        {
            std::lock_guard guard(lock_);
            urgent_.erase(form);  // the cell is filled: nothing is left to wait for
            if (published == linked && !quit_) {
                pending_.fetch_add(1u, std::memory_order_relaxed);
                Job better{static_cast<std::uint32_t>(id), std::make_shared<const PipelineEntry>(entry), variant, aux};
                better.optimize = true;
                jobs_.push_back(std::move(better));
                queued = true;
            }
        }
        made_.notify_all();
        if (queued) {
            wake_worker();
        }
        return;
    }
    {
        std::lock_guard guard(lock_);
        if (quit_) {
            urgent_.erase(form);
            return;
        }
        Job now{static_cast<std::uint32_t>(id), std::make_shared<const PipelineEntry>(entry), variant, aux};
        now.urgent = true;
        pending_.fetch_add(1u, std::memory_order_relaxed);
        jobs_.push_front(std::move(now));
    }
    wake_worker();
}

void Pipelines::set_hurried(bool hurried) noexcept {
    if (hurried_.exchange(hurried, std::memory_order_seq_cst) == hurried) {
        return;
    }
    // A Present that waits for a creation while a load waits for its pipelines is the load's, not play's.
    gPresentGate.set_in_play(!hurried && scene_shown_.load(std::memory_order_relaxed));
    if (hurried) {
        try {
            raise_workers();  // those in a build too, and before the queue's lock is asked for (shutdown)
            { std::lock_guard guard(lock_); }  // a worker between its wait's test and its sleep sees the flag
            wake_.notify_all();
        } catch (...) {
            // The lock failed: the workers see the flag at their next job.
        }
        request_save();  // a stage changes
    }
}

std::uint8_t scene_aux(std::uint32_t state, bool layer_window) noexcept {
    if ((state & NEBULA_STATE_COLOR_WRITE) == 0u) {
        return 0u;
    }
    const std::uint32_t op = state & 3u;
    if (op == NEBULA_BLEND_REPLACE) {
        return (state & (1u << 10u)) != 0u ? 1u : 0u;  // depth tested
    }
    const std::uint32_t src = (state >> 2u) & 15u;
    if (layer_window && (op == NEBULA_BLEND_SUBTRACT || (src != NEBULA_FACTOR_DST_COLOR && src != NEBULA_FACTOR_INV_DST_COLOR))) {
        return 3u;
    }
    return 2u;
}

void Pipelines::prepare(const std::vector<Prepared>& entries, const std::vector<unsigned>& variants, bool motion, bool layer,
                        bool one_pass, bool shared, bool all) {
    const bool vis = vis_forms();
    const bool drawn_first = vis && warm() && scene_shown_.load(std::memory_order_relaxed);  // (vis_needed)
    // The list's settings: its targets and passes. The first list's are the start's (decide_warm), set before its jobs are
    // queued, so the worker that takes one sees them; the targets file keeps every one whose whole list was made (note_whole).
    std::uint64_t settings = 14695981039346656037ull;
    {
        const auto add_word = [&settings](std::uint64_t word) {
            for (unsigned b = 0; b < 8u; ++b) {
                settings = (settings ^ ((word >> (8u * b)) & 0xFFu)) * 1099511628211ull;
            }
        };
        for (const unsigned variant : variants) {
            add_word(variant);
        }
        add_word((motion ? 1u : 0u) | (layer ? 2u : 0u) | (one_pass ? 4u : 0u) | (vis ? 8u : 0u) | (shared ? 16u : 0u));
        settings = settings != 0u ? settings : 1u;
        std::uint64_t none = 0u;
        (void)start_settings_.compare_exchange_strong(none, settings, std::memory_order_release);
    }
    std::vector<Job> now;
    std::vector<Job> later;
    for (const Prepared& prepared : entries) {
        const std::uint32_t id = prepared.id;
        const PipelineEntry& entry = *prepared.entry;
        const Page* const page = page_of(id);
        const bool needed = !drawn_first || (page != nullptr && page->seen[id & kPageMask].load(std::memory_order_relaxed) != 0u);
        // A form already made is asked for no more (settings turned back in play queue every entry again): a worker would pass
        // its job over. A draw's miss and the optimised link are jobs of their own (note_missed), never made here.
        const auto add = [&](unsigned variant, unsigned aux) {
            if (made(id, variant, aux) == nullptr) {
                now.push_back(Job{id, prepared.entry, variant, aux});
                now.back().vis = aux_vis(aux) || aux == kAuxFirstInterface;
                now.back().needed = now.back().vis && needed;
            }
        };
        const auto leave = [&](unsigned variant, unsigned aux) {
            if (made(id, variant, aux) == nullptr) {
                later.push_back(Job{id, prepared.entry, variant, aux, false, true});
            }
        };
        for (const unsigned variant : variants) {
            add(variant, 0u);
            const bool scene = (variant & kSceneVariantTarget) == 0u && (variant & kSceneVariantSamplesMask) == 0u;
            if ((!motion && !vis) || !scene) {
                continue;
            }
            // With the wide variant listed, walk_scene_begin draws every scene wide unless the wide targets cannot be
            // had (begin_wide_scene: memory, the camera pass): the narrow variant's motion forms are left out of the
            // start's set (left_jobs_), made out of play or for such a draw, and its visibility forms for such a draw.
            const bool left = (variant & kSceneVariantHdr) == 0u &&
                              std::any_of(variants.begin(), variants.end(),
                                          [](unsigned listed) { return (listed & kSceneVariantHdr) != 0u; });
            unsigned asked = 1u;  // one bit an aux: 0 is above
            const auto ask = [&](unsigned aux) {
                if (((asked >> aux) & 1u) == 0u) {
                    asked |= 1u << aux;
                    left ? leave(variant, aux) : add(variant, aux);
                }
            };
            // The motion forms a scene draw of this state can take (draw_walker: scene_aux, which one pass for the scene
            // turns into 4 unless it is the motion, and one with the motion and the mask bound into its own forms), out of a layer window and, with `layer`, in one.
            for (const bool in_window : {false, layer}) {
                const unsigned aux = scene_aux(entry.desc.state, in_window);
                const unsigned form = shared ? aux_with_shared(aux) : one_pass && aux != 1u ? 4u : aux;
                if (motion) {
                    ask(form);
                }
                if (vis && !left) {
                    ask(aux_with_vis(form));
                }
            }
            // The clear layer's first interface: which material is clear is the mesh's to say, so every program that names its draws.
            if (vis && !left && (entry.desc.state & NEBULA_STATE_COLOR_WRITE) != 0u &&
                program_variant(entry.desc.vertex, entry.desc.pixel, kAuxFirstInterface, 0u) == kProgramVis) {
                ask(kAuxFirstInterface);
            }
        }
    }
    const auto traced = std::stable_partition(now.begin(), now.end(), [](const Job& job) { return !job.vis; });
    const auto rest = std::stable_partition(traced, now.end(), [](const Job& job) { return job.needed; });
    {
        std::lock_guard guard(lock_);
        if (quit_) {
            return;
        }
        if (all && std::find(prepared_settings_.begin(), prepared_settings_.end(), settings) == prepared_settings_.end()) {
            prepared_settings_.push_back(settings);
        }
        pending_.fetch_add(static_cast<std::uint32_t>(now.size()), std::memory_order_relaxed);
        vis_left_.fetch_add(static_cast<std::uint32_t>(now.end() - traced), std::memory_order_relaxed);
        vis_needed_.fetch_add(static_cast<std::uint32_t>(rest - traced), std::memory_order_relaxed);
        // (Before the traced forms still queued: a load waits for the raster's alone while no tracer draws.)
        jobs_.insert(std::find_if(jobs_.begin(), jobs_.end(), [](const Job& job) { return job.vis; }), std::make_move_iterator(now.begin()),
                     std::make_move_iterator(traced));
        jobs_.insert(jobs_.end(), std::make_move_iterator(traced), std::make_move_iterator(now.end()));
        for (Job& job : later) {
            left_jobs_.push_back(std::move(job));
        }
        later_.fetch_add(static_cast<std::uint32_t>(later.size()), std::memory_order_relaxed);
    }
    if (now.empty()) {
        note_whole();  // every form was made already: no worker's last job says so
    }
    wake_.notify_all();
}

// The calling worker's priority: the normal one while someone waits for it, else the lowest; above both once a stop began
// (shutdown). Who waits is read again after it is set: a raise from outside may have come just before and been undone here.
// At a worker's start too: one a busy CPU had not yet run when the next stop raised it lowered itself after that, and the
// second of two device losses four frames apart waited 11 s for workers with no job (DUO1/F-003). True where raised.
bool Pipelines::set_worker_priority(bool waited) noexcept {
    // Asked before, so one already waited for never lowers itself: beside busy threads it would not run again to raise itself.
    // And asked after, for who began to wait in between; a stop raises again until all have ended (PipelineCrew::stop).
    const auto needed = [this] {
        return stopping_.load(std::memory_order_seq_cst) || hurried_.load(std::memory_order_seq_cst) ||
               draws_waiting_.load(std::memory_order_seq_cst) != 0u;
    };
    waited = waited || needed();
    galaxy::host::set_current_thread_waited_for(waited);
    if (!waited && needed()) {
        galaxy::host::set_current_thread_waited_for(true);
        waited = true;
    }
#if defined(_WIN32)
    if (stopping_.load(std::memory_order_seq_cst)) {
        (void)SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_ABOVE_NORMAL);
    }
#endif
    return waited;
}

void Pipelines::worker(unsigned index, std::atomic<bool>& raised_outside) {
    // Below the frame's threads on every platform (windows_power.h); on Windows, started on battery, it also asks for
    // efficiency, and on Apple what the compiler does in the system's service for this thread runs at the same class.
    bool raised = set_worker_priority(false);
    for (;;) {
        Job job;
        {
            std::unique_lock guard(lock_);
            // After a build failed for lack of memory no worker starts one until the wait is over (pipeline_workers.h).
            for (std::int64_t until = memory_wait_until_.load(std::memory_order_relaxed); !quit_ && steady_ticks() < until;
                 until = memory_wait_until_.load(std::memory_order_relaxed)) {
                (void)wake_.wait_until(guard, std::chrono::steady_clock::time_point(std::chrono::steady_clock::duration(until)),
                                       [this] { return quit_; });
            }
            // The left forms only once the queue is empty and out of play (left_taken).
            const auto left_ready = [this] { return left_taken() && !left_jobs_.empty(); };
            const auto job_ready = [this, index, &left_ready] {
                const bool in_play = scene_shown_.load(std::memory_order_relaxed) && !hurried_.load(std::memory_order_relaxed) &&
                                     draws_waiting_.load(std::memory_order_seq_cst) == 0u && vis_needed_.load(std::memory_order_relaxed) == 0u;
                return (!jobs_.empty() || left_ready()) &&
                       pipeline_worker_may_take(kPipelinePhone, index, in_play, !jobs_.empty() && jobs_.front().urgent);
            };
            wake_.wait(guard, [&] { return quit_ || save_asked_.load(std::memory_order_relaxed) || job_ready(); });
            if (quit_) {
                return;
            }
            if (save_asked_.exchange(false, std::memory_order_relaxed)) {
                guard.unlock();
                (void)save();
                continue;
            }
            const bool left = jobs_.empty();
            std::deque<Job>& from = left ? left_jobs_ : jobs_;
            job = std::move(from.front());
            from.pop_front();
            in_jobs_.fetch_add(1u, std::memory_order_seq_cst);
        }
        struct JobEnd {
            Pipelines& of;
            bool left = false;  // the stop went on without this worker: nothing here is its own any more
            ~JobEnd() {
                if (left) {
                    return;
                }
                of.in_jobs_.fetch_sub(1u, std::memory_order_seq_cst);
                if (of.stopping_.load(std::memory_order_relaxed)) {
                    of.last_job_end_.store(steady_ticks(), std::memory_order_relaxed);
                }
            }
        } job_end{*this};
        // A job someone waits for (a draw's, or any while the load waits) at the normal priority; else the lowest again.
        // Raised from outside since its last job (a Present that waited for its creation, present_gate.h; raise_workers), its
        // priority is not known here (it may have lowered itself after): set anew.
        const bool present_raised = take_present_raise();
        const bool unknown = raised_outside.exchange(false, std::memory_order_seq_cst) || present_raised;
        const bool waited = job.urgent || hurried_.load(std::memory_order_relaxed) || draws_waiting_.load(std::memory_order_seq_cst) != 0u;
        if (unknown || waited != raised) {
            raised = set_worker_priority(waited);
        }
        // A job nothing waits for takes its turn under the gate's in-play limit (present_gate.h kInPlayBackground).
        const CreationWaitedFor waited_for(waited);
        if (!warm_decided_.load(std::memory_order_acquire)) {
            decide_warm();
        }
        try {
            std::atomic<gpu::Pipeline*>* at = cell(job.id, job.variant, job.aux);
            // A texture target's form, where the targets file is kept: its key in the file's sets (0, prepared as any other,
            // when there is none or memory ran out finding it).
            std::uint64_t form = 0u;
            if (target_form(job.variant, job.aux)) {
                try {
                    form = targets_open() ? form_key(*job.entry, job.variant, job.aux) : 0u;
                } catch (...) {
                }
            }
            if (job.optimize) {
                // The draw's pipeline was linked quickly: the optimised link takes its place for the draws after it (frames in
                // flight keep the first, which lives until shutdown).
                if (at != nullptr && !pair_refused(*job.entry)) {
                    if (gpu::Pipeline* better = build(*job.entry, job.variant, job.aux); better != nullptr) {
                        at->store(better, std::memory_order_release);
                        note_target_stored(form);
                    }
                }
            } else if (at != nullptr && at->load(std::memory_order_acquire) == nullptr && !pair_refused(*job.entry)) {
                if (!job.deferred && !job.urgent && left_to_cache(form)) {
                    left_.fetch_add(1u, std::memory_order_relaxed);
                    defer(job);  // a load from the cache then, at this thread's priority, not the draw's
                } else {
                    Failure why = Failure::refused;
                    if (gpu::Pipeline* built = build_noting(*job.entry, job.variant, job.aux, why); built != nullptr) {
                        note_target_stored(form);
                        publish(*at, built);
                    } else {
                        failed(job.id, *job.entry, job.variant, job.aux, why, &job);
                    }
                }
            }
        } catch (const PipelineWorkerLeft&) {
            job_end.left = true;
            return;
        } catch (const std::bad_alloc&) {
            // Out of memory in our own code around the build: as the driver's (pipeline_workers.h).
            try {
                if (!job.optimize) {
                    failed(job.id, *job.entry, job.variant, job.aux, Failure::memory, &job);
                }
            } catch (...) {
            }
        } catch (...) {
            // A build that throws otherwise is a refusal of that pipeline; an exception out of a worker would end the process.
            try {
                if (!job.optimize) {
                    refuse(job.id, *job.entry, job.variant, job.aux);
                }
            } catch (...) {
            }
        }
        if (job.urgent) {
            // Its draw (wait_for_missing_) or the next picture finds the cell filled, or nothing more to wait for.
            try {
                {
                    std::lock_guard guard(lock_);
                    urgent_.erase(std::uint64_t{job.id} << 9u | key_of(job.variant, job.aux));
                }
                made_.notify_all();
            } catch (...) {
            }
        }
        if (g_draining.load(std::memory_order_relaxed) != 0u) {
            g_prepared.fetch_add(1u, std::memory_order_relaxed);
        }
        bool emptied = false;
        if (job.vis) {
            vis_left_.fetch_sub(1u, std::memory_order_acq_rel);
            if (job.needed) {
                vis_needed_.fetch_sub(1u, std::memory_order_acq_rel);
            }
        }
        if (job.deferred) {
            emptied = later_.fetch_sub(1u, std::memory_order_acq_rel) == 1u;
        } else if (pending_.fetch_sub(1u, std::memory_order_acq_rel) == 1u) {
            note_whole();
            drained();
            emptied = true;
        }
        if (emptied) {
            try {
                { std::lock_guard guard(lock_); }  // drain tests pending_ and later_ under the lock
                made_.notify_all();
            } catch (...) {
            }
        }
    }
}

void Pipelines::drain() {
    set_hurried(true);
    g_draining.fetch_add(1u, std::memory_order_relaxed);
    {
        // Told every kDrainToldS while it waits: how far it is (a cold driver cache makes thousands, and the host sees the
        // render thread make no frame meanwhile; RTQA-046).
        constexpr auto kDrainToldS = std::chrono::seconds(5);
        const auto began = std::chrono::steady_clock::now();
        const std::uint64_t made_before = created_.load(std::memory_order_relaxed);
        std::unique_lock guard(lock_);
        const auto done = [this] {
            return quit_ || (pending_.load(std::memory_order_acquire) == 0u && later_.load(std::memory_order_acquire) == 0u);
        };
        while (!made_.wait_for(guard, kDrainToldS, done)) {
            std::fprintf(stderr, "[pipelines] draining for %.0f s: %u queued, %u left for a load, %llu made since it began\n",
                         std::chrono::duration<double>(std::chrono::steady_clock::now() - began).count(),
                         pending_.load(std::memory_order_relaxed), later_.load(std::memory_order_relaxed),
                         static_cast<unsigned long long>(created_.load(std::memory_order_relaxed) - made_before));
        }
    }
    g_draining.fetch_sub(1u, std::memory_order_relaxed);
    set_hurried(false);
}

void Pipelines::note_registered(const PipelineEntry& entry) {
    // A form the renderer derives from a game pipeline (the fade's sides and the pattern's writes, state bits from 27,
    // fade_stencil.h) is never the cook's: it is asked when its draw is first walked, and its draw is drawn whole or
    // left out until it is made (draw_walker.cpp, G10.15).
    if (!scene_shown_.load(std::memory_order_relaxed) || (entry.desc.state & kStateRendererBits) != 0u) {
        return;
    }
    std::fprintf(stderr, "[pipelines] registered after the first picture, not in the cook's list: programs %llx %llx; record %s\n",
                 static_cast<unsigned long long>(entry.desc.vertex), static_cast<unsigned long long>(entry.desc.pixel),
                 record_hex(entry).c_str());
}

void Pipelines::defer(const Job& job) noexcept {
    if (Page* const page = page_of(job.id); page != nullptr) {
        page->left[job.id & kPageMask].store(1u, std::memory_order_relaxed);
    }
    try {
        std::lock_guard guard(lock_);
        if (!quit_) {
            Job later = job;
            later.deferred = true;
            left_jobs_.push_back(std::move(later));
            later_.fetch_add(1u, std::memory_order_relaxed);
        }
        // In play it waits for the next load; set_hurried wakes the workers.
    } catch (...) {
        // Out of memory for the entry: it stays to the draw that first needs it.
    }
    if (left_taken()) {
        wake_worker();
    }
}

void Pipelines::enter_play() noexcept {
    scene_shown_.store(true, std::memory_order_relaxed);
    gPresentGate.set_in_play(!hurried_.load(std::memory_order_relaxed));
}

// The cache files (the driver's pipeline library or cache, both back ends) are written on a worker, never on the render thread: when
// the first queue drains (here), as follow_saves asks after that and before, and at exit (save from a host's exit, which ends the
// process without shutdown; destroy_all where there is one). Each write is whole or absent: a temporary file renamed over
// (replace_file), one writer at a time.
void Pipelines::drained() noexcept {
    if (reported_.exchange(true, std::memory_order_relaxed)) {
        return;
    }
    const std::size_t written = save();
    {
        const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - started_).count();
        std::fprintf(stderr, "[pipelines] %llu prepared by %u workers at %lld ms (%llu missed by draws first, %llu refused, %llu texture "
                     "target forms left to the cache), cache %zu bytes written\n",
                     static_cast<unsigned long long>(created_.load(std::memory_order_relaxed)), workers_, static_cast<long long>(ms),
                     static_cast<unsigned long long>(misses_.load(std::memory_order_relaxed)), static_cast<unsigned long long>(failures_.load(std::memory_order_relaxed)),
                     static_cast<unsigned long long>(left_.load(std::memory_order_relaxed)), written);
        if (const std::uint64_t memory = memory_failures_.load(std::memory_order_relaxed); memory != 0u) {
            std::fprintf(stderr, "[pipelines] %llu builds failed for lack of memory (built again after a wait)\n",
                         static_cast<unsigned long long>(memory));
        }
    }
}

// ---- The texture targets' forms (pipelines.h, targets_open).

namespace {

std::uint64_t mix(std::uint64_t hash, const void* data, std::size_t size) noexcept {
    const auto* bytes = static_cast<const unsigned char*>(data);
    for (std::size_t i = 0; i < size; ++i) {
        hash = (hash ^ bytes[i]) * 1099511628211ull;
    }
    return hash;
}

}  // namespace

bool Pipelines::targets_open() {
    {
        std::lock_guard guard(targets_lock_);
        if (targets_tried_) {
            return targets_on_;
        }
    }
    // Opening the driver cache takes the backend's own locks: outside this one.
    std::filesystem::path file;
    std::uint64_t accepted = 0u;
    const bool kept = cache_file_state(file, accepted);
    std::lock_guard guard(targets_lock_);
    if (targets_tried_) {
        return targets_on_;
    }
    targets_tried_ = true;
    if (!kept || file.empty()) {
        return false;
    }
    targets_file_ = file;
    targets_file_ += ".targets";
    targets_on_ = true;
    std::ifstream in(targets_file_, std::ios::binary | std::ios::ate);
    if (!in) {
        return true;
    }
    std::vector<char> bytes(static_cast<std::size_t>(in.tellg()));
    in.seekg(0);
    in.read(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    TargetsFile targets;
    const int form = in ? read_targets_file(bytes, targets) : 0;
    if (form == 0) {
        return true;
    }
    // An older form is written again in the newest (save_targets: a hash it does not name).
    targets_hash_ = form == 3 ? targets.cache_hash : 0u;
    file_names_cache_ = accepted != 0u && targets.cache_hash == accepted;
    // What a target pass drew stands whatever the cache; what the cache holds only if it is the data the driver took.
    target_drawn_.insert(targets.drawn.begin(), targets.drawn.end());
    if (file_names_cache_) {
        target_cached_.insert(targets.stored.begin(), targets.stored.end());
        target_stored_.insert(targets.stored.begin(), targets.stored.end());
    }
    targets.stored.clear();
    targets.drawn.clear();
    accepted_ = accepted;
    file_ = std::move(targets);
    return true;
}

// Under targets_lock_: the settings the file names join this run's once the programs are known, when it speaks for this cache.
void Pipelines::take_file_settings(std::uint64_t programs) {
    if (programs == 0u || std::exchange(file_taken_, true) || !targets_name(file_, accepted_, programs)) {
        return;
    }
    std::vector<std::uint64_t> all = file_.settings;
    for (const std::uint64_t settings : whole_settings_) {
        remember_settings(all, settings);
    }
    whole_settings_ = std::move(all);
}

// pending_ at zero under lock_, where prepare raises it: every settings prepared so far is whole in the cache's next write.
void Pipelines::note_whole() noexcept {
    try {
        std::vector<std::uint64_t> whole;
        {
            std::lock_guard guard(lock_);
            if (pending_.load(std::memory_order_acquire) != 0u) {
                return;
            }
            whole.swap(prepared_settings_);
        }
        std::lock_guard guard(targets_lock_);
        for (const std::uint64_t settings : whole) {
            targets_unsaved_ = targets_unsaved_ || std::find(whole_settings_.begin(), whole_settings_.end(), settings) == whole_settings_.end();
            remember_settings(whole_settings_, settings);
        }
    } catch (...) {
        // Memory ran out: these settings are prepared before play once more.
    }
}

// Every field of the description and inputs, the target and aux, and the programs' bytes, so a program cooked again under the
// same id (a game update) is another form, which no cache of an earlier build holds. 0: no programs.
std::uint64_t Pipelines::form_key(const PipelineEntry& entry, unsigned variant, unsigned aux) {
    const NebulaPipelineDesc& desc = entry.desc;
    const unsigned samples_log2 = variant & kSceneVariantSamplesMask;
    const unsigned program =
        program_variant(desc.pixel, aux, (desc.state & NEBULA_STATE_PIXEL_SHADING) != 0u ? 0u : samples_log2);
    const ProgramBytes vs = program_bytes(desc.vertex, program, false);
    const ProgramBytes ps = program_bytes(desc.pixel, program, true);
    if (vs.size == 0u || ps.size == 0u) {
        return 0u;
    }
    // A program's bytes are hashed once a run: many pipelines share one.
    const auto program_hash = [this](const ProgramBytes& bytes) {
        {
            std::lock_guard guard(targets_lock_);
            if (const auto found = program_hashes_.find(bytes.data); found != program_hashes_.end()) {
                return found->second;
            }
        }
        const std::uint64_t hash = cache_bytes_hash(bytes.data, bytes.size);
        std::lock_guard guard(targets_lock_);
        program_hashes_.emplace(bytes.data, hash);
        return hash;
    };
    std::uint64_t hash = 14695981039346656037ull;
    hash = mix(hash, &desc.vertex, sizeof(desc.vertex));
    hash = mix(hash, &desc.pixel, sizeof(desc.pixel));
    hash = mix(hash, &desc.state, sizeof(desc.state));
    hash = mix(hash, &desc.input_count, sizeof(desc.input_count));
    hash = mix(hash, &desc.position_stride, sizeof(desc.position_stride));
    for (const NebulaLayoutInput& input : entry.inputs) {
        hash = mix(hash, &input.semantic, sizeof(input.semantic));
        hash = mix(hash, &input.stream, sizeof(input.stream));
        hash = mix(hash, &input.format, sizeof(input.format));
        hash = mix(hash, &input.offset, sizeof(input.offset));
        hash = mix(hash, &input.stride, sizeof(input.stride));
    }
    const std::uint64_t values[] = {program, variant, aux, program_hash(vs), program_hash(ps)};
    hash = mix(hash, values, sizeof(values));
    return hash != 0u ? hash : 1u;
}

void Pipelines::decide_warm() noexcept {
    try {
        const bool kept = targets_open();
        const std::uint64_t settings = start_settings_.load(std::memory_order_acquire);
        if (settings == 0u) {
            return;  // a draw's own job before the first list: the next job decides
        }
        std::lock_guard guard(targets_lock_);
        if (warm_decided_.load(std::memory_order_relaxed)) {
            return;
        }
        const std::uint64_t programs = program_set_identity();
        take_file_settings(programs);
        const bool warm = kept && targets_hold_start(file_, accepted_, programs, settings);
        if (!warm && kept) {
            targets_unsaved_ = true;  // written again for this run's programs and settings once its start's set drains
        }
        warm_.store(warm, std::memory_order_release);
        compiles_.store(kept && !warm, std::memory_order_release);
        warm_decided_.store(true, std::memory_order_release);
        std::fprintf(stderr, "[pipelines] %s\n",
                     warm ? "the driver's cache holds the start's set: loaded behind the game, nothing waits for it"
                          : !kept ? "no cache file of the renderer's own: the start's set is prepared before play"
                          : !file_names_cache_ ? "the driver's cache is new or was refused: the start's set is prepared before play"
                          : file_.programs != programs ? "the cache is another build's programs': the start's set is prepared before play"
                          : !file_.settings.empty() ? "the cache is other settings': the start's set is prepared before play"
                                                       : "the cache was written before the start's set was whole: prepared before play");
    } catch (...) {
        warm_decided_.store(true, std::memory_order_release);
    }
}

bool Pipelines::left_to_cache(std::uint64_t form) {
    if (form == 0u) {
        return false;
    }
    std::lock_guard guard(targets_lock_);
    return target_cached_.count(form) != 0u && target_drawn_.count(form) == 0u;
}

void Pipelines::note_target_drawn(std::uint64_t id, const PipelineEntry& entry, unsigned variant, unsigned aux) {
    Page* page = page_of(id);
    if (page == nullptr || page->drawn[id & kPageMask].exchange(1u, std::memory_order_relaxed) != 0u) {
        return;
    }
    try {
        if (!targets_open()) {
            return;
        }
        const std::uint64_t form = form_key(entry, variant, aux);
        if (form == 0u) {
            return;
        }
        std::lock_guard guard(targets_lock_);
        if (target_drawn_.insert(form).second) {
            targets_unsaved_ = true;
        }
    } catch (...) {
        // Memory ran out: the form is prepared again next run, as before.
    }
}

void Pipelines::note_target_stored(std::uint64_t form) noexcept {
    if (form == 0u) {
        return;
    }
    try {
        std::lock_guard guard(targets_lock_);
        if (target_stored_.insert(form).second) {
            targets_unsaved_ = true;
        }
    } catch (...) {
        // Memory ran out: the form is not named in the file, and is prepared next run.
    }
}

// What the cache's next write holds: the stored forms and the settings whose start's set is whole.
TargetsFile Pipelines::targets_now() {
    std::lock_guard guard(targets_lock_);
    TargetsFile now;
    if (targets_on_) {
        now.programs = program_set_identity();
        take_file_settings(now.programs);
        now.settings = whole_settings_;
        now.stored.assign(target_stored_.begin(), target_stored_.end());
    }
    return now;
}

// `targets` was taken (targets_now) before the cache's last write, so the data now on disk holds all it names.
void Pipelines::save_targets(TargetsFile targets) noexcept {
    try {
        std::filesystem::path file;
        {
            std::lock_guard guard(targets_lock_);
            // Written when a set grew or the cache file was written since: the file always names the data on disk.
            targets.cache_hash = targets_on_ ? cache_file_hash() : 0u;
            if (targets.cache_hash == 0u || (!targets_unsaved_ && targets.cache_hash == targets_hash_)) {
                return;
            }
            targets.drawn.assign(target_drawn_.begin(), target_drawn_.end());
            // What was stored or made whole since `targets` was taken waits for the next write.
            targets_unsaved_ = target_stored_.size() != targets.stored.size() || whole_settings_ != targets.settings;
            targets_hash_ = targets.cache_hash;
            file = targets_file_;
        }
        const std::vector<char> bytes = write_targets_file(targets);
        if (!replace_file(file, bytes.data(), bytes.size())) {
            std::lock_guard guard(targets_lock_);
            targets_unsaved_ = true;
            targets_hash_ = 0u;
        }
    } catch (...) {
    }
}

bool replace_file(const std::filesystem::path& file, const char* bytes, std::size_t size) noexcept {
    std::error_code error;
    std::filesystem::create_directories(file.parent_path(), error);
    return io::write_file_atomically(file, std::string_view(bytes, size));
}

}  // namespace galaxy::render::core

namespace galaxy::render {

std::uint64_t pipelines_prepared() noexcept {
    return core::g_prepared.load(std::memory_order_relaxed);
}

}  // namespace galaxy::render
