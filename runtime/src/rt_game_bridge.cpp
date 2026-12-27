// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The ray-tracing record of the game module (rt_game_bridge.h).
#include "rt_game_bridge.h"

#include "../../native/petari/include/Game/Util/RtRecord.hpp"

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <memory>
#include <mutex>
#include <thread>

#if defined(_M_X64) || defined(__x86_64__) || defined(_M_IX86) || defined(__i386__)
#include <immintrin.h>
#endif

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <dlfcn.h>
#endif

namespace galaxy {
namespace {

using ExportFn = const NebulaRtSignals* (*)(void);
using SetTracingFn = void (*)(std::uint32_t);
using PictureTakesFn = void (*)(std::uint32_t);

std::atomic<const NebulaRtSignals*> g_record{nullptr};
// The module's nebula_rt_set_tracing, kept only with an accepted record (null: the module has none, or none is bound).
std::atomic<SetTracingFn> g_set_tracing{nullptr};
// The module's nebula_picture_takes, kept as g_set_tracing is.
std::atomic<PictureTakesFn> g_picture_takes{nullptr};
// The bits last told to a module (~0: none yet), so the log shows each change once.
std::atomic<std::uint32_t> g_takes_told{~0u};
// Calls to rt_game_signals() while unbound: one in kRetryEvery looks for the module (the first too).
std::atomic<unsigned> g_unbound_calls{0};
constexpr unsigned kRetryEvery = 256u;

// The records taken as the game handed over its frame lists (rt_game_capture), by the list's game frame: more slots than
// lists the renderer can hold at once (the host's three, a picture's in-between ones read the same list) and a second of
// steps the renderer fell behind by: a list drawn late still reads its own step's record.
constexpr std::uint32_t kTakenSlots = 64u;
struct Taken {
    std::uint32_t game_frame = 0u;
    bool valid = false;
    NebulaRtSignals record;
};
std::mutex g_taken_lock;
std::unique_ptr<Taken[]> g_taken;

// The wait between two tries of rt_game_read: the processor's pause, more of them each try, then the rest of the thread's
// time given away. The game's publish takes some microseconds, which sixteen tries in a row did not last.
void wait_for_publish(int attempt) noexcept {
    constexpr int kSpins = 32;
    if (attempt >= kSpins) {
        std::this_thread::yield();
        return;
    }
    for (int n = 0; n <= attempt; ++n) {
#if defined(_M_X64) || defined(__x86_64__) || defined(_M_IX86) || defined(__i386__)
        _mm_pause();
#else
        std::atomic_signal_fence(std::memory_order_seq_cst);
#endif
    }
}

// The header and the counted parts of a record, as rt_game_read moves them.
void copy_record(NebulaRtSignals* out, const NebulaRtSignals& in) {
    constexpr std::size_t kHead = offsetof(NebulaRtSignals, lights);
    const std::uint32_t lights = in.light_count <= NEBULA_RT_MAX_LIGHTS ? in.light_count : NEBULA_RT_MAX_LIGHTS;
    const std::uint32_t drops = in.drop_shadow_count <= NEBULA_RT_MAX_DROP_SHADOWS ? in.drop_shadow_count : NEBULA_RT_MAX_DROP_SHADOWS;
    const std::uint32_t parts = in.dark_part_count <= NEBULA_RT_MAX_DARK_PARTS ? in.dark_part_count : NEBULA_RT_MAX_DARK_PARTS;
    std::memcpy(out, &in, kHead);
    out->light_count = lights;
    out->drop_shadow_count = drops;
    out->dark_part_count = parts;
    std::memcpy(out->lights, in.lights, sizeof(NebulaRtLight) * lights);
    std::memcpy(out->drop_shadows, in.drop_shadows, sizeof(NebulaRtDropShadow) * drops);
    std::memcpy(out->dark_parts, in.dark_parts, sizeof(NebulaRtDarkPart) * parts);
}

std::uint32_t load_sequence(const NebulaRtSignals* record, std::memory_order order) {
    // The game writes the field with an atomic store; a read of it is an atomic load of the same word.
#if defined(__cpp_lib_atomic_ref)
    return std::atomic_ref<std::uint32_t>(const_cast<std::uint32_t&>(record->sequence)).load(order);
#else  // libc++ without atomic_ref (Android NDK r28): the compiler's builtin, the same load.
    const std::uint32_t* const word = &record->sequence;
    return order == std::memory_order_relaxed ? __atomic_load_n(word, __ATOMIC_RELAXED) : __atomic_load_n(word, __ATOMIC_ACQUIRE);
#endif
}

#if defined(_WIN32)
void* find_in_loaded_module(const char* name) {
    static constexpr const wchar_t* kNames[] = {L"smg_game.dll", L"smg_game_plain.dll"};
    for (const wchar_t* module_name : kNames) {
        const HMODULE module = GetModuleHandleW(module_name);
        if (module == nullptr) continue;
        if (void* found = reinterpret_cast<void*>(GetProcAddress(module, name))) return found;
    }
    return nullptr;
}
#else
void* find_in_loaded_module(const char* name) {
    // Among everything the process has loaded (the game module is a library a mod's code and the host may have opened
    // global), then the two modules by name, only if already loaded (RTLD_NOLOAD: nothing is loaded here).
    if (void* found = dlsym(RTLD_DEFAULT, name)) return found;
#if defined(__APPLE__)
    constexpr const char* kNames[] = {"libsmg_game.dylib", "libsmg_game_plain.dylib", "smg_game.framework/smg_game",
                                       "smg_game_plain.framework/smg_game_plain"};
#else
    constexpr const char* kNames[] = {"libsmg_game.so", "libsmg_game_plain.so"};
#endif
    for (const char* module_name : kNames) {
        void* const library = dlopen(module_name, RTLD_LAZY | RTLD_NOLOAD);
        if (library == nullptr) continue;
        void* const found = dlsym(library, name);
        dlclose(library);  // NOLOAD added a reference only: the module stays loaded by its owner
        if (found != nullptr) return found;
    }
    return nullptr;
}
#endif

}  // namespace

bool rt_game_bind(RtSymbolResolver resolve) {
    g_set_tracing.store(nullptr, std::memory_order_release);
    g_picture_takes.store(nullptr, std::memory_order_release);
    g_record.store(nullptr, std::memory_order_release);
    if (resolve == nullptr) return false;
    void* const symbol = resolve(NEBULA_RT_SIGNALS_EXPORT);
    if (symbol == nullptr) return false;
    const NebulaRtSignals* const record = reinterpret_cast<ExportFn>(symbol)();
    if (record == nullptr || record->version != NEBULA_RT_SIGNALS_VERSION || record->size != sizeof(NebulaRtSignals)) {
        return false;
    }
    // The module's other export goes with the record: only a module whose record this build accepts is ever called. A
    // module without it is bound all the same (it only never hears about tracing).
    g_set_tracing.store(reinterpret_cast<SetTracingFn>(resolve(NEBULA_RT_SET_TRACING_EXPORT)), std::memory_order_release);
    g_picture_takes.store(reinterpret_cast<PictureTakesFn>(resolve(NEBULA_PICTURE_TAKES_EXPORT)), std::memory_order_release);
    g_record.store(record, std::memory_order_release);
    return true;
}

bool rt_game_bind_loaded() {
    return rt_game_bind(&find_in_loaded_module);
}

void rt_game_unbind() {
    {
        const std::lock_guard<std::mutex> hold(g_taken_lock);
        g_taken.reset();
    }
    g_set_tracing.store(nullptr, std::memory_order_release);
    g_picture_takes.store(nullptr, std::memory_order_release);
    g_takes_told.store(~0u, std::memory_order_relaxed);
    g_record.store(nullptr, std::memory_order_release);
}

const NebulaRtSignals* rt_game_signals() {
    if (const NebulaRtSignals* const record = g_record.load(std::memory_order_acquire)) return record;
    if (g_unbound_calls.fetch_add(1u, std::memory_order_relaxed) % kRetryEvery == 0u) {
        rt_game_bind_loaded();
        return g_record.load(std::memory_order_acquire);
    }
    return nullptr;
}

void rt_game_set_tracing(bool on) {
    (void)rt_game_signals();  // while unbound, now and then finds the loaded module
    if (const SetTracingFn set_tracing = g_set_tracing.load(std::memory_order_acquire)) set_tracing(on ? 1u : 0u);
}

void rt_game_set_picture_takes(std::uint32_t bits) {
    (void)rt_game_signals();
    const PictureTakesFn takes = g_picture_takes.load(std::memory_order_acquire);
    if (takes == nullptr) return;
    takes(bits);
    if (g_takes_told.exchange(bits, std::memory_order_relaxed) != bits) {
        std::fprintf(stderr, "[picture] footprints %s, screen effects %s, wall shade %s\n",
                     (bits & NEBULA_PICTURE_TAKES_DECALS) != 0u ? "as the picture's decals" : "drawn by the game",
                     (bits & NEBULA_PICTURE_TAKES_LENS) != 0u ? "by the picture's lens" : "drawn by the game",
                     (bits & kPictureTakesOcclusion) != 0u ? "the picture's own occlusion" : "drawn by the game");
    }
}

bool rt_game_read(NebulaRtSignals* out, int* tries) {
    const NebulaRtSignals* const src = rt_game_signals();
    if (src == nullptr || out == nullptr) return false;
    // The part of the header the game replaces at each publish: from `frame` to the arrays.
    constexpr std::size_t kHeader = offsetof(NebulaRtSignals, lights) - offsetof(NebulaRtSignals, frame);
    constexpr int kTries = 256;
    for (int attempt = 0; attempt < kTries; ++attempt) {
        if (attempt != 0) wait_for_publish(attempt - 1);
        if (tries != nullptr) *tries = attempt + 1;
        const std::uint32_t before = load_sequence(src, std::memory_order_acquire);
        if (before == 0u) return false;      // never published
        if ((before & 1u) != 0u) continue;  // the game is writing it
        // Relaxed atomic words, as the game writes them (RtRecord.hpp): a copy taken mid-write is thrown away below.
        RtRecord::loadWords(&out->frame, &src->frame, kHeader);
        // The counts may be torn while the game writes: past the capacity they are not read, and the try is lost.
        if (out->light_count > NEBULA_RT_MAX_LIGHTS || out->drop_shadow_count > NEBULA_RT_MAX_DROP_SHADOWS || out->dark_part_count > NEBULA_RT_MAX_DARK_PARTS) {
            continue;
        }
        RtRecord::loadWords(out->lights, src->lights, sizeof(NebulaRtLight) * out->light_count);
        RtRecord::loadWords(out->drop_shadows, src->drop_shadows, sizeof(NebulaRtDropShadow) * out->drop_shadow_count);
        RtRecord::loadWords(out->dark_parts, src->dark_parts, sizeof(NebulaRtDarkPart) * out->dark_part_count);
        std::atomic_thread_fence(std::memory_order_acquire);
        if (load_sequence(src, std::memory_order_relaxed) != before) continue;
        out->version = src->version;
        out->size = src->size;
        out->sequence = before;
        return true;
    }
    return false;
}

void rt_game_capture(std::uint32_t game_frame) {
    // On the game thread: no publish runs beside this read, so it holds at the first try once the game has published.
    thread_local std::unique_ptr<NebulaRtSignals> record;
    if (record == nullptr) record = std::make_unique<NebulaRtSignals>();
    const bool read = rt_game_read(record.get());
    const std::lock_guard<std::mutex> hold(g_taken_lock);
    if (g_taken == nullptr) g_taken = std::make_unique<Taken[]>(kTakenSlots);
    Taken& slot = g_taken[game_frame % kTakenSlots];
    slot.valid = read;
    slot.game_frame = game_frame;
    if (read) copy_record(&slot.record, *record);
}

bool rt_game_read_for(std::uint32_t game_frame, NebulaRtSignals* out, bool* taken, int* tries) {
    if (taken != nullptr) *taken = false;
    if (out == nullptr) return false;
    {
        const std::lock_guard<std::mutex> hold(g_taken_lock);
        if (g_taken != nullptr) {
            const Taken& slot = g_taken[game_frame % kTakenSlots];
            if (slot.valid && slot.game_frame == game_frame) {
                copy_record(out, slot.record);
                if (taken != nullptr) *taken = true;
                if (tries != nullptr) *tries = 0;
                return true;
            }
        }
    }
    return rt_game_read(out, tries);
}

bool RtSignalsReader::read(std::uint32_t game_frame, std::uint32_t stage, NebulaRtSignals* out, bool* taken, int* tries, bool* held) {
    if (held != nullptr) *held = false;
    if (out == nullptr) return false;
    if (stage != stage_) {
        stage_ = stage;
        good_ = false;
    }
    int count = 0;
    const bool whole = rt_game_read_for(game_frame, out, taken, &count);
    if (tries != nullptr) *tries = count;
    if (whole) {
        if (last_ == nullptr) last_ = std::make_unique<NebulaRtSignals>();
        copy_record(last_.get(), *out);
        good_ = true;
        return true;
    }
    if (count <= 1) {  // nothing bound, or nothing published (rt_game_read gives up at its first try): nothing to hold
        good_ = false;
        return false;
    }
    if (!good_) return false;
    copy_record(out, *last_);
    if (held != nullptr) *held = true;
    return true;
}

}  // namespace galaxy
