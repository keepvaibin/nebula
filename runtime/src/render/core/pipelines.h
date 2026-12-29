// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
#pragma once

// A pipeline is a registered pair of programs and a state word, for one kind of target and one set of aux targets. All of
// them are prepared in the background ahead of play; a draw only reads a table.

#include "galaxy/render/gpu_api.h"
#include "galaxy/render/program_table.h"
#include "render/core/frame_core.h"
#include "render/core/pipeline_cache_file.h"
#include "render/core/pipeline_crew.h"
#include "render/core/pipeline_workers.h"

#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <filesystem>
#include <unordered_map>
#include <unordered_set>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

namespace galaxy::render::core {

class Pipelines {
public:
#if defined(NEBULA_GPU_VULKAN) || defined(NEBULA_GPU_METAL) || defined(NEBULA_GPU_D3D11)
    using RootLayout = void*;  // Vulkan: a vk::RenderLayout; Metal: an mtl::RenderLayout; Direct3D 11: a d3d11::RenderLayout
#else
    using RootLayout = ID3D12RootSignature*;
#endif
    void initialize(gpu::Device* device, RootLayout root, void* backend = nullptr);
    void shutdown() noexcept;
    // The cache files written with what was made since they last were: at a host's exit, which ends the process without shutdown, and
    // on a worker as follow_saves asks. Any thread, the workers still running; bytes written, 0 when nothing new.
    std::size_t save() noexcept;
    // The render thread, each frame: whether a worker writes the files now (pipeline_save_due). `passes`: the tracer's made so far, which
    // join the same file.
    void follow_saves(std::uint32_t passes) noexcept;
    // On a phone: what is new is written now (a load's end, a menu). Elsewhere nothing. Any thread.
    void request_save() noexcept;
    // The last stop's parts (DUO1/F-003): the joins, the workers that were in a job as it began (a build in the driver,
    // which the stop waits out, on Vulkan for kStopPatience at the most), and the cache's write with the pipelines' release.
    struct StopTimes {
        std::int64_t joins_ms = 0, cache_ms = 0;
        std::int64_t lock_ms = 0, crew_ms = 0;  // of the joins: the queue's lock, then the workers' last words
        std::int64_t jobs_ms = 0;  // until the last job under way ended; the joins' rest is the threads' own end
        std::uint32_t in_jobs = 0u;
        std::uint32_t left = 0u;  // of them, those the stop went on without (pipeline_crew.h)
    };
    [[nodiscard]] StopTimes last_stop() const noexcept { return last_stop_; }

    // The pipeline of `id` for a target of `variant` (samples, HDR, a texture target) with `aux` beside the colour: 0 none,
    // 1 the motion, 2 the reactive mask, 3 the reactive mask and the effects layer, 4 the motion target there but not
    // written (a draw sharing the motion draws' pass).
    // A texture target's form is noted the first time a run draws it (note_target_drawn): the forms a target pass has drawn
    // are the ones prepared ahead (the targets file). A pipeline not made yet is never built here (missing): null, and the
    // draw is left out of this picture. `stands_in`: the draw shows another form until this one is made (one of the renderer's own of a
    // pipeline of the game's): it is asked for and never linked on the draw's thread, nor counted as missed.
    gpu::Pipeline* get(std::uint64_t id, const PipelineEntry& entry, unsigned variant, unsigned aux, bool stands_in = false) {
        const std::uint32_t key = key_of(variant, aux);
        const bool target = target_form(variant, aux);
        Page* page = page_of(id);
        if (page != nullptr) {
            if (page->seen[id & kPageMask].load(std::memory_order_relaxed) == 0u) {
                page->seen[id & kPageMask].store(1u, std::memory_order_relaxed);
            }
            gpu::Pipeline* found = page->rows[id & kPageMask][key].load(std::memory_order_acquire);
            if (found != nullptr) {
                if (target && page->drawn[id & kPageMask].load(std::memory_order_relaxed) == 0u) {
                    note_target_drawn(id, entry, variant, aux);
                }
                return found;
            }
        }
        gpu::Pipeline* made = missing(id, entry, variant, aux, stands_in);
        if (made != nullptr && target) {
            note_target_drawn(id, entry, variant, aux);
        }
        return made;
    }

    // The pipeline of `id` if it is made already, else null: nothing is asked for, noted or waited for.
    [[nodiscard]] gpu::Pipeline* made(std::uint64_t id, unsigned variant, unsigned aux) const noexcept {
        const Page* page = page_of(id);
        return page != nullptr ? page->rows[id & kPageMask][key_of(variant, aux)].load(std::memory_order_acquire) : nullptr;
    }

    // An entry to prepare: its id and a copy its jobs share.
    struct Prepared {
        std::uint32_t id = 0u;
        std::shared_ptr<const PipelineEntry> entry;
    };
    // Queues each entry for every target kind and aux set of the settings, for the background threads: with `motion`, the
    // aux a scene draw of its state can take (scene_aux; 4 for every other with `one_pass`, the shared pass's forms with `shared`, 3 only with `layer`), and while
    // the wide variant is listed the narrow variant's left out of the start's set (defer). The jobs are made before
    // the queue's lock is taken, and the queue takes them all at once.
    // The visibility forms (program_table.h aux 5 to 7, the motion pass's while the tracer reads the raster's visibility
    // buffer) are prepared beside the raster's own and behind them, so ray tracing goes on and off without a missing form.
    // Set before the frame's pipelines are queued (RenderCore::follow_vis_forms).
    void set_vis_forms(bool on) noexcept { vis_forms_.store(on, std::memory_order_relaxed); }
    [[nodiscard]] bool vis_forms() const noexcept { return vis_forms_.load(std::memory_order_relaxed); }
    // Of pending(), those the tracer alone draws.
    [[nodiscard]] std::uint32_t vis_left() const noexcept { return vis_left_.load(std::memory_order_acquire); }
    // Of vis_left(), those the tracer's start waits for. Turned on in play with every form in the driver's cache (warm), the forms of what
    // this run has drawn: they are loaded first, and the rest of the game's, thousands loaded two at a time, behind the tracer. Else all.
    [[nodiscard]] std::uint32_t vis_needed() const noexcept { return vis_needed_.load(std::memory_order_acquire); }
    // `all`: `entries` is every pipeline registered so far, not only those since the last list.
    void prepare(const std::vector<Prepared>& entries, const std::vector<unsigned>& variants, bool motion, bool layer,
                 bool one_pass, bool shared, bool all);
    [[nodiscard]] std::uint32_t pending() const noexcept { return pending_.load(std::memory_order_relaxed); }
    // The forms the start's set left out (left_jobs_): queued, and taken by a worker that has not finished them yet.
    [[nodiscard]] std::uint32_t later() const noexcept { return later_.load(std::memory_order_acquire); }
    // Whether the cache the driver took holds the start's whole set, made by an earlier run of these programs at these
    // settings (the targets file, decide_warm): each of its pipelines is then a load from the cache, not a compile, and
    // nothing need wait for the workers. False until the first worker has looked, and where the renderer keeps no cache
    // file of its own (Direct3D 11, Metal: the driver's or the system's own cache, which no file here describes).
    [[nodiscard]] bool warm() const noexcept { return warm_.load(std::memory_order_acquire); }
    // Looked at, and it does not: a first start, or the first after an update or a new driver.
    [[nodiscard]] bool cold() const noexcept { return warm_decided_.load(std::memory_order_acquire) && !warm(); }
    // cold(), and known from the renderer's own cache file: where it keeps none, the driver's own cache may still hold everything.
    [[nodiscard]] bool compiles() const noexcept { return compiles_.load(std::memory_order_acquire); }
    [[nodiscard]] std::uint64_t created() const noexcept { return created_.load(std::memory_order_relaxed); }
    // Pipelines a draw wanted before the workers had made them (missing): each form once, a timeline event each.
    [[nodiscard]] std::uint64_t misses() const noexcept { return misses_.load(std::memory_order_relaxed); }
    // While the game's load waits for its pipelines (the host's NEBULA_OPTION_SCENE_PIPELINES): the workers at the normal
    // priority, not the lowest, and the forms left out of the start's set (left_jobs_) taken, behind the queue. Any thread. A worker that
    // took a left form before the flag fell finishes it; the load does not wait for them (render_api.h left_for_load).
    void set_hurried(bool hurried) noexcept;
    // Runs of fixed steps (NEBULA_EXT_FIXED_STEPS): a draw whose pipeline is missing waits for the worker that makes it, so a
    // picture holds every draw whatever the workers' pace and two runs draw alike. The render thread, each frame.
    void set_wait_for_missing(bool wait) noexcept { wait_for_missing_.store(wait, std::memory_order_relaxed); }
    // The workers hurried until every queued job (pending()) and every left form (later()) is made, or the workers stop
    // (the render thread, drain_pipelines).
    void drain();
    // A pipeline the game registered, handed over once when the render thread first queues it. The cook's list
    // (NebulaData/Pipelines.bin) is registered at boot: one registered after the first picture with a scene is not in it, and
    // its record is logged for crates/nebula-import/data/site_pipelines.txt.
    void note_registered(const PipelineEntry& entry);
    [[nodiscard]] std::uint64_t failures() const noexcept { return failures_.load(std::memory_order_relaxed); }
    // Play begins at the first picture with a scene in it (scene_drawn from the walk that draws a scene, picture_shown from
    // each present): from then a registration or a miss is logged (note_registered, missing), and a Present that waits for a
    // creation (present_gate.h) while no load waits.
    void scene_drawn() noexcept { scene_drawn_.store(true, std::memory_order_relaxed); }
    void picture_shown() noexcept {
        if (!scene_shown_.load(std::memory_order_relaxed) &&
            play_begins(scene_drawn_.load(std::memory_order_relaxed), restored_, reported_.load(std::memory_order_relaxed))) {
            enter_play();
        }
    }

private:
    friend struct PipelinesTests;  // gpu_sampler_tests.cpp: a cell filled without a device
    static constexpr unsigned kPageBits = 8u;
    static constexpr std::uint32_t kPageMask = (1u << kPageBits) - 1u;
    static constexpr std::uint32_t kKeys = 256u;
    static constexpr unsigned kDirectoryBits = 12u;
    static constexpr unsigned kDirectorySize = 1u << kDirectoryBits;
    static constexpr unsigned kRootSize = 1u << (33u - kPageBits - kDirectoryBits);
    // Every aux by the variant: every key is under kKeys.
    static_assert(kAuxForms <= 16u, "the key holds four bits of the aux");
    [[nodiscard]] static constexpr std::uint32_t key_of(unsigned variant, unsigned aux) noexcept {
        return (variant & 15u) | (aux & 15u) << 4u;
    }
    struct Page {
        std::array<std::array<std::atomic<gpu::Pipeline*>, kKeys>, 1u << kPageBits> rows{};
        std::array<std::atomic<std::uint8_t>, 1u << kPageBits> drawn{};  // the id's texture target form has been drawn this run
        std::array<std::atomic<std::uint8_t>, 1u << kPageBits> seen{};   // a draw has asked for a form of the id this run (get)
        std::array<std::atomic<std::uint8_t>, 1u << kPageBits> left{};   // its texture target form was left in the driver's cache (defer)
        // A draw has found the cell empty (missing): one bit for each key, so a form is counted and queued once.
        std::array<std::array<std::atomic<std::uint32_t>, kKeys / 32u>, 1u << kPageBits> missed{};
    };
    // A texture target's form: the one kind of pipeline prepared ahead only when the targets file says it is used.
    [[nodiscard]] static constexpr bool target_form(unsigned variant, unsigned aux) noexcept {
        return variant == kSceneVariantTarget && aux == 0u;
    }
    struct Directory {
        std::array<std::atomic<Page*>, kDirectorySize> pages{};
    };
    [[nodiscard]] Page* page_of(std::uint64_t id) const noexcept {
        const auto root = static_cast<std::size_t>(id >> (kPageBits + kDirectoryBits));
        if (root >= directories_.size()) { return nullptr; }
        const Directory* directory = directories_[root].load(std::memory_order_acquire);
        if (directory == nullptr) { return nullptr; }
        const std::size_t at = (id >> kPageBits) & (kDirectorySize - 1u);
        return directory->pages[at].load(std::memory_order_acquire);
    }
    struct Job {
        std::uint32_t id;
        std::shared_ptr<const PipelineEntry> entry;  // shared by the entry's jobs
        unsigned variant, aux;
        bool optimize = false;  // a draw's quickly linked pipeline, to be replaced by the optimised link
        bool deferred = false;  // a form left out of the start's set, made out of play (defer)
        bool urgent = false;    // a draw's miss: at the queue's front, built at the normal priority (missing)
        bool vis = false;       // a form the tracer alone draws, counted in vis_left_ (prepare)
        bool needed = false;    // such a form the tracer's start waits for, counted in vis_needed_ too
    };
    // A form the start's set leaves out (a texture target form no run has drawn; any other kind a caller decides the same way):
    // queued in left_jobs_, made by a worker out of play (left_taken) once jobs_ is empty, or at the queue's front when a
    // draw needs it first (missing: the draw waits for it, a load; the deferred job then finds its cell filled). A deferred
    // job is not deferred again.
    void defer(const Job& job) noexcept;
    // Whether a worker may take a left form now: before the first picture with a scene, and while a load waits for its pipelines. In play
    // none is begun, so no creation of theirs is in flight when a Present comes (present_gate.h).
    [[nodiscard]] bool left_taken() const noexcept {
        return hurried_.load(std::memory_order_relaxed) || !scene_shown_.load(std::memory_order_relaxed);
    }
    // The first picture with a scene (picture_shown): scene_shown_, and the present gate's play (present_gate.h).
    void enter_play() noexcept;
    // A draw's pipeline that is not made: never built on the draw's thread. The first time a form is missed it is counted and
    // recorded (timeline PipelineMissed), and either linked at once from parts (build_fast: Vulkan with graphics pipeline
    // libraries, the optimised link queued behind) or queued at the front of the workers' queue as an urgent job. Null then,
    // and the draw is left out until a later picture finds the cell filled; with wait_for_missing_, before play (no
    // picture with a scene yet), and for a form left in the driver's cache (defer), the draw waits for the urgent job
    // instead. Refused forms are null at once.
    gpu::Pipeline* missing(std::uint64_t id, const PipelineEntry& entry, unsigned variant, unsigned aux, bool stands_in);
    // The first draw that missed `form` (its urgent_ entry made under lock_ with the bit): counted, recorded, logged once a
    // scene has been shown, then linked and published, or queued at the front. Erases the urgent_ entry when nothing is queued.
    void note_missed(std::uint64_t id, const PipelineEntry& entry, unsigned variant, unsigned aux, std::uint64_t form,
                     std::atomic<gpu::Pipeline*>& at, bool stands_in, bool waits, bool cached);
    std::atomic<gpu::Pipeline*>* cell(std::uint64_t id, unsigned variant, unsigned aux);
    void refuse(std::uint64_t id, const PipelineEntry& entry, unsigned variant, unsigned aux);
    // Why a build returned null: the driver refused the pipeline, the device ran out of memory, or the device was lost.
    enum class Failure : unsigned char { refused, memory, device_lost };
    // A build that returned null: refused; for lack of memory (pipeline_workers.h) the workers' wait and, below
    // kPipelineMemoryTries, a later try (`job`: a worker's, queued again behind the others); with the device lost,
    // nothing: the pipeline is not at fault, and the device made after the loss is asked for it (N-4024).
    void failed(std::uint64_t id, const PipelineEntry& entry, unsigned variant, unsigned aux, Failure why, const Job* job);
    // build(), and why it failed (note_pipeline_out_of_memory, note_pipeline_device_lost on this thread).
    gpu::Pipeline* build_noting(const PipelineEntry& entry, unsigned variant, unsigned aux, Failure& why);
    // Whether the form failed for memory and the wait after it is not over: its draw is left out until then.
    [[nodiscard]] bool waiting_for_memory(std::uint64_t key);
    // Whether the driver has refused this entry's program pair often enough that no state of it is asked for again.
    [[nodiscard]] bool pair_refused(const PipelineEntry& entry);
    gpu::Pipeline* publish(std::atomic<gpu::Pipeline*>& at, gpu::Pipeline* built) noexcept;
    gpu::Pipeline* build(const PipelineEntry& entry, unsigned variant, unsigned aux);  // per backend
    // A pipeline for a draw that cannot wait: linked at once from parts that exist (Vulkan with graphics pipeline libraries), or
    // null where the backend has no such thing (the caller then builds the whole pipeline). The workers replace it by build()'s.
    gpu::Pipeline* build_fast(const PipelineEntry& entry, unsigned variant, unsigned aux);  // per backend
#if defined(NEBULA_GPU_VULKAN)
    gpu::Pipeline* build_vk(const PipelineEntry& entry, unsigned variant, unsigned aux, bool fast);
#endif
    void destroy_all() noexcept;  // per backend; Vulkan's hands left_threads_ on (Context::retire_with)
    std::size_t save_cache() noexcept;  // per backend: the driver's pipelines to disk when they changed; bytes written
    // Per backend: the driver cache's file, opening the cache if it is not yet, and the hash of the data the driver took from
    // it at the start (0: none, refused, or no file of the renderer's own). False where the renderer keeps no file (Metal: the
    // system's own cache; a driver whose file is not written).
    bool cache_file_state(std::filesystem::path& file, std::uint64_t& accepted);
    // Per backend: the hash of the data the cache file now holds (0 when none), kept after destroy_all.
    std::uint64_t cache_file_hash() noexcept;
    void drained() noexcept;
    void raise_workers();  // to the normal priority, now, for whoever waits for them (pipelines.cpp)
    // Held by a draw while it waits for a pipeline: the workers run at the normal priority.
    class DrawWaits {
    public:
        explicit DrawWaits(Pipelines& pipelines);
        ~DrawWaits();
        DrawWaits(const DrawWaits&) = delete;
        DrawWaits& operator=(const DrawWaits&) = delete;

    private:
        Pipelines& pipelines_;
    };
    void worker(unsigned index, std::atomic<bool>& raised_outside);
    void wake_worker() noexcept;  // for one new job
    [[nodiscard]] std::uint64_t unsaved(std::uint32_t passes) const noexcept;  // made since the last write
    bool set_worker_priority(bool waited) noexcept;  // the calling worker's (pipelines.cpp)

    // The texture targets' forms (target_form). Every one prepared and published is in the driver cache, which a later run
    // loads; a form no target pass has drawn is then left out of the start's set and made out of play
    // (left_jobs_), or at the front of the queue when a draw needs it first, a load from the cache, not a compile. The file beside the cache keeps both sets and the hash of the cache data they go with: a cache
    // the driver refused, written by another run, or holding other programs names nothing, and every form is prepared.
    bool targets_open();
    // warm(): the targets file names the cache data the driver took and these programs (program_set_identity), and the
    // start's settings (start_settings_) are among those whose whole set that cache holds, whichever run made it. Decided
    // once, by the first worker to take a job after the first list (prepare) set the settings.
    void decide_warm() noexcept;
    void take_file_settings(std::uint64_t programs);
    void note_whole() noexcept;
    [[nodiscard]] std::uint64_t form_key(const PipelineEntry& entry, unsigned variant, unsigned aux);
    [[nodiscard]] bool left_to_cache(std::uint64_t form);
    void note_target_drawn(std::uint64_t id, const PipelineEntry& entry, unsigned variant, unsigned aux);
    void note_target_stored(std::uint64_t form) noexcept;
    [[nodiscard]] TargetsFile targets_now();
    void save_targets(TargetsFile targets) noexcept;
    std::mutex targets_lock_;
    bool targets_tried_ = false, targets_on_ = false, targets_unsaved_ = false;
    std::uint64_t targets_hash_ = 0u;  // the cache data the targets file names: written again when the cache file moves
    // The targets file as it was at the start (targets_open; its programs and settings), the hash of the data the driver took
    // then, whether the file names that data, and whether its settings joined whole_settings_ (take_file_settings).
    TargetsFile file_;
    std::uint64_t accepted_ = 0u;
    bool file_names_cache_ = false, file_taken_ = false;
    std::vector<std::uint64_t> whole_settings_;     // every settings whose start's set the cache holds whole, an earlier run's too
    std::vector<std::uint64_t> prepared_settings_;  // under lock_: whole lists queued since pending_ was last zero (note_whole)
    std::atomic<std::uint64_t> start_settings_{0u};
    std::atomic<bool> vis_forms_{false};  // set_vis_forms  // the first list's targets and passes (prepare); 0 before it
    std::atomic<std::uint32_t> vis_left_{0u}, vis_needed_{0u};
    std::atomic<bool> warm_{false}, warm_decided_{false}, compiles_{false};
    std::filesystem::path targets_file_;
    std::unordered_set<std::uint64_t> target_cached_;  // in the cache the driver took at the start
    std::unordered_set<std::uint64_t> target_stored_;  // put in the cache by this run, or there from the start
    std::unordered_set<std::uint64_t> target_drawn_;   // drawn by a target pass, this run or an earlier one
    std::unordered_map<const void*, std::uint64_t> program_hashes_;  // a program's bytes' hash, by its bytes' address
    std::atomic<std::uint64_t> left_{0u};  // forms left to the cache this run

    gpu::Device* device_ = nullptr;
    RootLayout root_{};
    void* backend_ = nullptr;
    std::array<std::atomic<Directory*>, kRootSize> directories_{};
    std::mutex lock_;
    std::condition_variable wake_;
    std::deque<Job> jobs_;
    // The forms left out of the start's set, taken by a worker only when jobs_ is empty and out of play (left_taken; under lock_). Not counted
    // in pending_: the first drain (drained) is the start's set alone. later_: queued there or taken and not finished (raised
    // under lock_ with each push, lowered when a deferred job ends).
    std::deque<Job> left_jobs_;
    std::atomic<std::uint32_t> later_{0u};
    std::atomic<bool> scene_drawn_{false}, scene_shown_{false};
    bool initialized_ = false, restored_ = false;  // restored_: this device was made after another (initialize; the render thread)
    std::atomic<bool> hurried_{false}, wait_for_missing_{false};
    // The forms (id << 9 | key) of the urgent jobs queued and not finished (under lock_); made_ is told when one finishes.
    std::unordered_set<std::uint64_t> urgent_;
    std::condition_variable made_;
    std::unordered_set<std::uint64_t> refused_;  // the driver said no: asked once
    // Program pairs (vertex and pixel ids mixed) the driver refused, and how often: a compiler that cannot take a pair's
    // code refuses it in every state, and each try is a whole compile (hundreds of milliseconds on a phone's draw).
    std::unordered_map<std::uint64_t, unsigned> refused_pairs_;
    // Forms whose builds failed for lack of memory, and how often (under lock_); the end of the workers' wait after the
    // latest such failure (steady_clock ticks); the failures this run.
    std::unordered_map<std::uint64_t, unsigned> memory_failed_;
    std::atomic<std::int64_t> memory_wait_until_{0};
    std::atomic<std::uint64_t> memory_failures_{0u};
    std::vector<std::thread> threads_;
    std::shared_ptr<PipelineCrew> crew_;      // this device's workers, as a stop sees them
    std::vector<std::thread> left_threads_;  // a stop's workers still in the driver: destroy_all hands them on with the device
    std::mutex raise_lock_;  // threads_ and their priorities, from outside: raise_workers and a stop
    std::unique_ptr<std::atomic<bool>[]> worker_raised_;  // one a worker: raise_workers raised it since its last job began
    std::atomic<std::uint32_t> draws_waiting_{0u};
    std::vector<gpu::PipelineRef> owned_;
    std::atomic<std::uint32_t> pending_{0u};
    std::atomic<std::uint64_t> created_{0u}, failures_{0u};
    std::atomic<std::uint64_t> misses_{0u};  // the draw's thread counts (missing), a worker reports (drained)
    unsigned workers_ = 0u;
    std::atomic<std::uint64_t> saved_{0u};  // the pipelines and the passes made when the cache was last written
    std::atomic<std::uint32_t> passes_{0u};  // the tracer's made so far (follow_saves)
    std::atomic<std::int64_t> saved_at_{0}, save_took_{0};  // steady_ticks() as that write began, and how many it took
    std::atomic<bool> save_asked_{false};    // a worker writes next
    std::atomic<bool> reported_{false};
    std::chrono::steady_clock::time_point started_{};
    bool quit_ = false;
    // From the start of a stop to its end: every worker is raised (shutdown), and none lowers itself again (worker).
    std::atomic<bool> stopping_{false};
    std::atomic<std::int64_t> last_job_end_{0};  // steady_ticks() at the last job's end once a stop began
    std::atomic<std::uint32_t> in_jobs_{0u};  // workers between taking a job and its end
    StopTimes last_stop_{};
};


// Which targets a draw of the 3D scene writes beside the colour: an opaque surface the motion, a blended draw the reactive
// mask, and in a layer window a blended draw whose factors never read the scene the effects layer too.
[[nodiscard]] std::uint8_t scene_aux(std::uint32_t state, bool layer_window) noexcept;

// For a back end's build: the driver refused a pipeline for lack of memory (pipeline_workers.h), on this thread.
void note_pipeline_out_of_memory() noexcept;
// For a back end's build: the device was lost (removed, reset, hung) while it built, on this thread: no refusal.
void note_pipeline_device_lost() noexcept;

// Writes `bytes` beside `file` and renames it over, so a crash mid-write leaves the old cache whole.
bool replace_file(const std::filesystem::path& file, const char* bytes, std::size_t size) noexcept;

}  // namespace galaxy::render::core
