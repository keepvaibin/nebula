// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The C runtime heap's live blocks by the call stack that made them (heap_callers.h).
#include "heap_callers.h"

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <psapi.h>

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <vector>
#endif

namespace harness {

#if defined(_WIN32)
namespace {

constexpr unsigned kDepth = 12u;                                   // return addresses kept a stack
constexpr std::size_t kLiveSlots = std::size_t{1} << 22;           // live blocks (16 bytes each: 64 MiB)
constexpr std::size_t kLiveMost = kLiveSlots / 4u * 3u;            // past this, new blocks are not tallied
constexpr std::size_t kStackSlots = std::size_t{1} << 17;          // distinct stacks
constexpr std::size_t kStackMost = kStackSlots / 4u * 3u;

struct Live {
    std::uintptr_t block;  // 0: empty
    std::uint32_t size;    // clamped at 4 GiB - 1
    std::uint32_t stack;   // index in the stack table
};

struct Stack {
    std::uint64_t hash;  // 0: empty
    void* frames[kDepth];
    std::int64_t count;
    std::int64_t bytes;
};

using Malloc = void*(__cdecl*)(std::size_t);
using Calloc = void*(__cdecl*)(std::size_t, std::size_t);
using Realloc = void*(__cdecl*)(void*, std::size_t);
using Free = void(__cdecl*)(void*);
using AlignedMalloc = void*(__cdecl*)(std::size_t, std::size_t);
using AlignedRealloc = void*(__cdecl*)(void*, std::size_t, std::size_t);

struct Real {
    Malloc malloc_ = nullptr;
    Calloc calloc_ = nullptr;
    Realloc realloc_ = nullptr;
    Free free_ = nullptr;
    AlignedMalloc aligned_malloc_ = nullptr;
    AlignedRealloc aligned_realloc_ = nullptr;
    Free aligned_free_ = nullptr;
};

Real g_real;
Live* g_live = nullptr;
Stack* g_stacks = nullptr;
std::size_t g_live_count = 0;
std::size_t g_stack_count = 0;
std::uint64_t g_untallied = 0;  // blocks not tallied (a table full)
SRWLOCK g_lock = SRWLOCK_INIT;
std::atomic<bool> g_on{false};

std::size_t live_home(std::uintptr_t block) {
    return static_cast<std::size_t>((block >> 4u) * 0x9E3779B97F4A7C15ull >> 20u) & (kLiveSlots - 1u);
}

// The stack's index (an entry made for a new one), or kStackSlots when the table is full. Lock held.
std::size_t stack_of(void* const* frames, unsigned depth) {
    std::uint64_t hash = 1469598103934665603ull;
    for (unsigned i = 0; i < depth; ++i) {
        hash = (hash ^ reinterpret_cast<std::uintptr_t>(frames[i])) * 1099511628211ull;
    }
    hash |= 1u;
    std::size_t i = static_cast<std::size_t>(hash >> 17u) & (kStackSlots - 1u);
    for (;;) {
        Stack& s = g_stacks[i];
        if (s.hash == 0u) {
            if (g_stack_count >= kStackMost) return kStackSlots;
            s.hash = hash;
            std::memcpy(s.frames, frames, depth * sizeof(void*));
            ++g_stack_count;
            return i;
        }
        if (s.hash == hash && std::memcmp(s.frames, frames, depth * sizeof(void*)) == 0) return i;
        i = (i + 1u) & (kStackSlots - 1u);
    }
}

// A new block: its stack from the call of the heap function on (add and the tally above it skipped).
void add(void* block, std::size_t size) {
    if (block == nullptr) return;
    void* frames[kDepth]{};
    const unsigned depth = RtlCaptureStackBackTrace(2u, kDepth, frames, nullptr);
    AcquireSRWLockExclusive(&g_lock);
    const std::size_t stack = stack_of(frames, depth);
    if (stack == kStackSlots || g_live_count >= kLiveMost) {
        ++g_untallied;
        ReleaseSRWLockExclusive(&g_lock);
        return;
    }
    const auto key = reinterpret_cast<std::uintptr_t>(block);
    std::size_t i = live_home(key);
    while (g_live[i].block != 0u && g_live[i].block != key) i = (i + 1u) & (kLiveSlots - 1u);
    if (g_live[i].block == key) {  // a block freed where it was not seen: its old tally goes
        g_stacks[g_live[i].stack].count--;
        g_stacks[g_live[i].stack].bytes -= g_live[i].size;
    } else {
        ++g_live_count;
    }
    g_live[i] = {key, static_cast<std::uint32_t>(std::min<std::size_t>(size, 0xFFFFFFFFu)), static_cast<std::uint32_t>(stack)};
    g_stacks[stack].count++;
    g_stacks[stack].bytes += static_cast<std::int64_t>(g_live[i].size);
    ReleaseSRWLockExclusive(&g_lock);
}

// A block given back; one not tallied is passed over. Linear probing's deletion by moving the run after it back
// (no tombstones, so the table never fills with them).
void remove(void* block) {
    if (block == nullptr) return;
    const auto key = reinterpret_cast<std::uintptr_t>(block);
    AcquireSRWLockExclusive(&g_lock);
    std::size_t i = live_home(key);
    while (g_live[i].block != 0u && g_live[i].block != key) i = (i + 1u) & (kLiveSlots - 1u);
    if (g_live[i].block == key) {
        g_stacks[g_live[i].stack].count--;
        g_stacks[g_live[i].stack].bytes -= g_live[i].size;
        --g_live_count;
        std::size_t j = i;
        for (;;) {
            j = (j + 1u) & (kLiveSlots - 1u);
            if (g_live[j].block == 0u) break;
            const std::size_t home = live_home(g_live[j].block);
            // g_live[j] may move to i when its home is not cyclically in (i, j].
            const bool between = i <= j ? (i < home && home <= j) : (i < home || home <= j);
            if (!between) {
                g_live[i] = g_live[j];
                i = j;
            }
        }
        g_live[i].block = 0u;
    }
    ReleaseSRWLockExclusive(&g_lock);
}

void* __cdecl tallied_malloc(std::size_t size) {
    void* const block = g_real.malloc_(size);
    add(block, size);
    return block;
}

void* __cdecl tallied_calloc(std::size_t count, std::size_t size) {
    void* const block = g_real.calloc_(count, size);
    add(block, count * size);
    return block;
}

void* __cdecl tallied_realloc(void* old, std::size_t size) {
    void* const block = g_real.realloc_(old, size);
    if (block != nullptr || size == 0u) remove(old);
    add(block, size);
    return block;
}

void __cdecl tallied_free(void* block) {
    remove(block);
    g_real.free_(block);
}

void* __cdecl tallied_aligned_malloc(std::size_t size, std::size_t alignment) {
    void* const block = g_real.aligned_malloc_(size, alignment);
    add(block, size);
    return block;
}

void* __cdecl tallied_aligned_realloc(void* old, std::size_t size, std::size_t alignment) {
    void* const block = g_real.aligned_realloc_(old, size, alignment);
    if (block != nullptr || size == 0u) remove(old);
    add(block, size);
    return block;
}

void __cdecl tallied_aligned_free(void* block) {
    remove(block);
    g_real.aligned_free_(block);
}

// The module's import slots for the C runtime's heap calls, pointed at the tallies.
void patch_imports(HMODULE module) {
    auto* const base = reinterpret_cast<std::uint8_t*>(module);
    const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
    const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS*>(base + dos->e_lfanew);
    const IMAGE_DATA_DIRECTORY& dir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    if (dir.VirtualAddress == 0u) return;
    struct Pair {
        const char* name;
        void* tally;
    };
    const Pair pairs[] = {{"malloc", reinterpret_cast<void*>(&tallied_malloc)},
                          {"calloc", reinterpret_cast<void*>(&tallied_calloc)},
                          {"realloc", reinterpret_cast<void*>(&tallied_realloc)},
                          {"free", reinterpret_cast<void*>(&tallied_free)},
                          {"_aligned_malloc", reinterpret_cast<void*>(&tallied_aligned_malloc)},
                          {"_aligned_realloc", reinterpret_cast<void*>(&tallied_aligned_realloc)},
                          {"_aligned_free", reinterpret_cast<void*>(&tallied_aligned_free)}};
    for (auto* desc = reinterpret_cast<const IMAGE_IMPORT_DESCRIPTOR*>(base + dir.VirtualAddress); desc->Name != 0u; ++desc) {
        const char* const dll = reinterpret_cast<const char*>(base + desc->Name);
        if (_strnicmp(dll, "api-ms-win-crt-heap", 19) != 0 && _stricmp(dll, "ucrtbase.dll") != 0) continue;
        if (desc->OriginalFirstThunk == 0u) continue;
        const auto* names = reinterpret_cast<const IMAGE_THUNK_DATA*>(base + desc->OriginalFirstThunk);
        auto* slots = reinterpret_cast<IMAGE_THUNK_DATA*>(base + desc->FirstThunk);
        for (; names->u1.AddressOfData != 0u; ++names, ++slots) {
            if (IMAGE_SNAP_BY_ORDINAL(names->u1.Ordinal)) continue;
            const auto* by_name = reinterpret_cast<const IMAGE_IMPORT_BY_NAME*>(base + names->u1.AddressOfData);
            for (const Pair& pair : pairs) {
                if (std::strcmp(reinterpret_cast<const char*>(by_name->Name), pair.name) != 0) continue;
                DWORD was = 0;
                if (VirtualProtect(&slots->u1.Function, sizeof(slots->u1.Function), PAGE_READWRITE, &was)) {
                    slots->u1.Function = reinterpret_cast<ULONGLONG>(pair.tally);
                    VirtualProtect(&slots->u1.Function, sizeof(slots->u1.Function), was, &was);
                }
            }
        }
    }
}

}  // namespace

bool track_heap_callers() {
    static bool tried = false;
    static bool tracking = false;
    if (tried) return tracking;
    tried = true;
    const HMODULE ucrt = GetModuleHandleW(L"ucrtbase.dll");
    if (ucrt == nullptr) return false;
    const auto find = [ucrt](const char* name) { return reinterpret_cast<void*>(GetProcAddress(ucrt, name)); };
    g_real.malloc_ = reinterpret_cast<Malloc>(find("malloc"));
    g_real.calloc_ = reinterpret_cast<Calloc>(find("calloc"));
    g_real.realloc_ = reinterpret_cast<Realloc>(find("realloc"));
    g_real.free_ = reinterpret_cast<Free>(find("free"));
    g_real.aligned_malloc_ = reinterpret_cast<AlignedMalloc>(find("_aligned_malloc"));
    g_real.aligned_realloc_ = reinterpret_cast<AlignedRealloc>(find("_aligned_realloc"));
    g_real.aligned_free_ = reinterpret_cast<Free>(find("_aligned_free"));
    if (g_real.malloc_ == nullptr || g_real.calloc_ == nullptr || g_real.realloc_ == nullptr || g_real.free_ == nullptr ||
        g_real.aligned_malloc_ == nullptr || g_real.aligned_realloc_ == nullptr || g_real.aligned_free_ == nullptr) {
        return false;
    }
    g_live = static_cast<Live*>(VirtualAlloc(nullptr, kLiveSlots * sizeof(Live), MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE));
    g_stacks = static_cast<Stack*>(VirtualAlloc(nullptr, kStackSlots * sizeof(Stack), MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE));
    if (g_live == nullptr || g_stacks == nullptr) return false;
    HMODULE self = nullptr;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                       reinterpret_cast<LPCWSTR>(&track_heap_callers), &self);
    patch_imports(GetModuleHandleW(nullptr));
    if (self != nullptr && self != GetModuleHandleW(nullptr)) patch_imports(self);
    g_on.store(true);
    tracking = true;
    return true;
}

std::optional<std::string> heap_callers_census() {
    if (!g_on.load()) return std::nullopt;
    // The stacks with live blocks copied under the lock into memory of their own (a heap call made while the lock is held
    // would wait for it), then named.
    auto* const copy = static_cast<Stack*>(VirtualAlloc(nullptr, kStackSlots * sizeof(Stack), MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE));
    if (copy == nullptr) return std::nullopt;
    std::size_t n = 0;
    std::uint64_t untallied = 0;
    std::size_t live = 0;
    AcquireSRWLockShared(&g_lock);
    for (std::size_t i = 0; i < kStackSlots; ++i) {
        if (g_stacks[i].hash != 0u && g_stacks[i].count > 0) copy[n++] = g_stacks[i];
    }
    untallied = g_untallied;
    live = g_live_count;
    ReleaseSRWLockShared(&g_lock);

    struct Image {
        std::uintptr_t start = 0;
        std::uintptr_t end = 0;
        std::string name;
    };
    std::vector<Image> images;
    std::vector<HMODULE> modules(512);
    DWORD needed = 0;
    if (K32EnumProcessModules(GetCurrentProcess(), modules.data(), static_cast<DWORD>(modules.size() * sizeof(HMODULE)), &needed)) {
        modules.resize(std::min<std::size_t>(needed / sizeof(HMODULE), modules.size()));
        for (const HMODULE module : modules) {
            MODULEINFO info{};
            char name[MAX_PATH]{};
            if (K32GetModuleInformation(GetCurrentProcess(), module, &info, sizeof(info)) &&
                K32GetModuleBaseNameA(GetCurrentProcess(), module, name, sizeof(name)) != 0) {
                const auto start = reinterpret_cast<std::uintptr_t>(info.lpBaseOfDll);
                images.push_back({start, start + info.SizeOfImage, name});
            }
        }
    }
    std::vector<std::size_t> order(n);
    for (std::size_t i = 0; i < n; ++i) order[i] = i;
    std::vector<std::size_t> chosen;
    std::sort(order.begin(), order.end(), [copy](std::size_t a, std::size_t b) { return copy[a].bytes > copy[b].bytes; });
    chosen.insert(chosen.end(), order.begin(), order.begin() + static_cast<std::ptrdiff_t>(std::min<std::size_t>(48u, n)));
    std::sort(order.begin(), order.end(), [copy](std::size_t a, std::size_t b) { return copy[a].count > copy[b].count; });
    for (std::size_t i = 0; i < std::min<std::size_t>(48u, n); ++i) {
        if (std::find(chosen.begin(), chosen.end(), order[i]) == chosen.end()) chosen.push_back(order[i]);
    }
    std::sort(chosen.begin(), chosen.end(), [copy](std::size_t a, std::size_t b) { return copy[a].bytes > copy[b].bytes; });
    std::string out = "{\"live\":" + std::to_string(live) + ",\"stacks\":" + std::to_string(n) +
                      ",\"untallied\":" + std::to_string(untallied) + ",\"top\":[";
    bool comma = false;
    for (const std::size_t c : chosen) {
        const Stack& s = copy[c];
        out += std::string(comma ? ",[" : "[") + std::to_string(s.count) + "," + std::to_string(s.bytes) + ",[";
        bool inner = false;
        for (unsigned f = 0; f < kDepth && s.frames[f] != nullptr; ++f) {
            const auto at = reinterpret_cast<std::uintptr_t>(s.frames[f]);
            std::string module = "?";
            std::uintptr_t rva = at;
            for (const Image& image : images) {
                if (at >= image.start && at < image.end) {
                    module = image.name;
                    rva = at - image.start;
                    break;
                }
            }
            char hex[32];
            std::snprintf(hex, sizeof(hex), "%llx", static_cast<unsigned long long>(rva));
            out += std::string(inner ? ",[\"" : "[\"") + module + "\",\"" + hex + "\"]";
            inner = true;
        }
        out += "]]";
        comma = true;
    }
    VirtualFree(copy, 0, MEM_RELEASE);
    return out + "]}";
}

#else

bool track_heap_callers() {
    return false;
}

std::optional<std::string> heap_callers_census() {
    return std::nullopt;
}

#endif

}  // namespace harness
