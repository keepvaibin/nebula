// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The process's own memory (process_memory.h).
#include "process_memory.h"

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <psapi.h>
#include <dxgi1_4.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <vector>
#elif defined(__APPLE__)
#include <mach/mach.h>
#include <malloc/malloc.h>
#else
#include <malloc.h>

#include <cstdio>
#include <cstring>
#endif

namespace harness {

std::optional<std::uint64_t> process_private_bytes() {
#if defined(_WIN32)
    PROCESS_MEMORY_COUNTERS_EX counters{};
    counters.cb = sizeof(counters);
    if (!K32GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&counters),
                                 sizeof(counters))) {
        return std::nullopt;
    }
    return static_cast<std::uint64_t>(counters.PrivateUsage);
#elif defined(__APPLE__)
    task_vm_info_data_t info{};
    mach_msg_type_number_t count = TASK_VM_INFO_COUNT;
    if (task_info(mach_task_self(), TASK_VM_INFO, reinterpret_cast<task_info_t>(&info), &count) != KERN_SUCCESS) {
        return std::nullopt;
    }
    return static_cast<std::uint64_t>(info.phys_footprint);
#else
    std::FILE* status = std::fopen("/proc/self/status", "r");
    if (status == nullptr) {
        return std::nullopt;
    }
    char line[256];
    std::optional<std::uint64_t> bytes;
    while (std::fgets(line, sizeof(line), status) != nullptr) {
        unsigned long long kb = 0;
        if (std::strncmp(line, "RssAnon:", 8) == 0 && std::sscanf(line + 8, "%llu", &kb) == 1) {
            bytes = static_cast<std::uint64_t>(kb) * 1024u;
            break;
        }
    }
    std::fclose(status);
    return bytes;
#endif
}

#if defined(_WIN32)
namespace {

// The hardware adapters, found once: dxgi.dll is loaded here, so nothing that links this file links it. Kept for the
// process's life (the fact is read every few seconds).
struct Adapters {
    std::vector<IDXGIAdapter3*> list;
    bool found = false;
};

Adapters& adapters() {
    static Adapters a;
    static std::once_flag once;
    std::call_once(once, [] {
        const HMODULE dxgi = LoadLibraryW(L"dxgi.dll");
        if (dxgi == nullptr) return;
        using Create = HRESULT(WINAPI*)(REFIID, void**);
        const auto create = reinterpret_cast<Create>(reinterpret_cast<void*>(GetProcAddress(dxgi, "CreateDXGIFactory1")));
        IDXGIFactory1* factory = nullptr;
        if (create == nullptr || FAILED(create(__uuidof(IDXGIFactory1), reinterpret_cast<void**>(&factory)))) return;
        IDXGIAdapter1* adapter = nullptr;
        for (UINT i = 0; factory->EnumAdapters1(i, &adapter) != DXGI_ERROR_NOT_FOUND; ++i) {
            DXGI_ADAPTER_DESC1 desc{};
            IDXGIAdapter3* three = nullptr;
            if (SUCCEEDED(adapter->GetDesc1(&desc)) && (desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) == 0 &&
                SUCCEEDED(adapter->QueryInterface(__uuidof(IDXGIAdapter3), reinterpret_cast<void**>(&three)))) {
                a.list.push_back(three);
            }
            adapter->Release();
        }
        factory->Release();
        a.found = true;
    });
    return a;
}

}  // namespace
#endif

std::optional<HeapBytes> process_heap_bytes() {
#if defined(_WIN32)
    // HeapSummary (Windows 10 and later) gives a heap's committed bytes without walking it, so the fact stays cheap at
    // any heap's size; it is looked up, so a system without it gives none.
    struct Summary {
        DWORD cb;
        SIZE_T allocated;
        SIZE_T committed;
        SIZE_T reserved;
        SIZE_T max_reserve;
    };
    using SummaryCall = BOOL(WINAPI*)(HANDLE, DWORD, Summary*);
    static const SummaryCall summary = reinterpret_cast<SummaryCall>(
        reinterpret_cast<void*>(GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "HeapSummary")));
    if (summary == nullptr) return std::nullopt;
    std::vector<HANDLE> heaps(64);
    for (;;) {
        const DWORD count = GetProcessHeaps(static_cast<DWORD>(heaps.size()), heaps.data());
        if (count == 0) return std::nullopt;
        if (count <= heaps.size()) {
            heaps.resize(count);
            break;
        }
        heaps.resize(count + 16u);  // heaps made since: asked again
    }
    const HANDLE own = GetProcessHeap();
    HeapBytes bytes;
    for (const HANDLE heap : heaps) {
        Summary s{};
        s.cb = sizeof(s);
        if (!summary(heap, 0, &s)) continue;  // a heap destroyed since the list was taken
        (heap == own ? bytes.own : bytes.other) += static_cast<std::uint64_t>(s.committed);
        if (heap == own) bytes.own_allocated = static_cast<std::uint64_t>(s.allocated);
    }
    return bytes;
#elif defined(__APPLE__)
    // Every malloc zone together: what they took from the system and what their blocks in use hold.
    malloc_statistics_t s{};
    malloc_zone_statistics(nullptr, &s);
    HeapBytes bytes;
    bytes.own = static_cast<std::uint64_t>(s.size_allocated);
    bytes.own_allocated = static_cast<std::uint64_t>(s.size_in_use);
    return bytes;
#elif defined(__ANDROID__)
    // Bionic's mallinfo (its fields are size_t): the allocator's bytes from the system and its blocks in use.
    const struct mallinfo m = mallinfo();
    HeapBytes bytes;
    bytes.own = static_cast<std::uint64_t>(m.arena) + static_cast<std::uint64_t>(m.hblkhd);
    bytes.own_allocated = static_cast<std::uint64_t>(m.uordblks);
    return bytes;
#elif defined(__GLIBC__) && (__GLIBC__ > 2 || (__GLIBC__ == 2 && __GLIBC_MINOR__ >= 33))
    // glibc's mallinfo2: the main and other arenas' bytes from the system and the blocks in use, mapped blocks in both.
    const struct mallinfo2 m = mallinfo2();
    HeapBytes bytes;
    bytes.own = static_cast<std::uint64_t>(m.arena) + static_cast<std::uint64_t>(m.hblkhd);
    bytes.own_allocated = static_cast<std::uint64_t>(m.uordblks) + static_cast<std::uint64_t>(m.hblkhd);
    return bytes;
#else
    return std::nullopt;
#endif
}

std::optional<std::string> process_vm_census() {
#if defined(_WIN32)
    struct Bucket {
        std::uint64_t reservations = 0;
        std::uint64_t committed = 0;
    };
    Bucket buckets[48]{};
    const auto add = [&buckets](std::uint64_t reserved, std::uint64_t committed) {
        if (reserved == 0u) return;
        unsigned bucket = 0;
        while (bucket + 1u < 48u && (std::uint64_t{1} << (bucket + 1u)) <= reserved) ++bucket;
        buckets[bucket].reservations++;
        buckets[bucket].committed += committed;
    };
    const void* base = nullptr;  // the reservation being added up
    std::uint64_t reserved = 0, committed = 0;
    bool is_private = false;
    MEMORY_BASIC_INFORMATION info{};
    for (auto* at = static_cast<const std::uint8_t*>(nullptr);
         VirtualQuery(at, &info, sizeof(info)) == sizeof(info); at = static_cast<const std::uint8_t*>(info.BaseAddress) + info.RegionSize) {
        if (info.State == MEM_FREE) {
            continue;
        }
        if (info.AllocationBase != base) {
            if (is_private) add(reserved, committed);
            base = info.AllocationBase;
            reserved = committed = 0;
            is_private = info.Type == MEM_PRIVATE;
        }
        reserved += info.RegionSize;
        if (info.State == MEM_COMMIT) committed += info.RegionSize;
        if (static_cast<const std::uint8_t*>(info.BaseAddress) + info.RegionSize < static_cast<const std::uint8_t*>(info.BaseAddress)) break;
    }
    if (is_private) add(reserved, committed);
    std::string out = "[";
    bool comma = false;
    for (unsigned b = 0; b < 48u; ++b) {
        if (buckets[b].reservations == 0u) continue;
        out += std::string(comma ? ",[" : "[") + std::to_string(b) + "," + std::to_string(buckets[b].reservations) + "," +
               std::to_string(buckets[b].committed) + "]";
        comma = true;
    }
    return out + "]";
#else
    return std::nullopt;
#endif
}

std::optional<std::string> process_heap_census() {
#if defined(_WIN32)
    // The loaded modules' image ranges, to tell a first word that points into code or constant data.
    struct Image {
        std::uintptr_t start = 0;
        std::uintptr_t end = 0;
        std::string name;
    };
    std::vector<Image> images;
    {
        std::vector<HMODULE> modules(512);
        DWORD needed = 0;
        if (!K32EnumProcessModules(GetCurrentProcess(), modules.data(), static_cast<DWORD>(modules.size() * sizeof(HMODULE)),
                                   &needed)) {
            return std::nullopt;
        }
        modules.resize(std::min<std::size_t>(needed / sizeof(HMODULE), modules.size()));
        for (const HMODULE module : modules) {
            MODULEINFO info{};
            char name[MAX_PATH]{};
            if (!K32GetModuleInformation(GetCurrentProcess(), module, &info, sizeof(info)) ||
                K32GetModuleBaseNameA(GetCurrentProcess(), module, name, sizeof(name)) == 0) {
                continue;
            }
            const auto start = reinterpret_cast<std::uintptr_t>(info.lpBaseOfDll);
            images.push_back({start, start + info.SizeOfImage, name});
        }
        std::sort(images.begin(), images.end(), [](const Image& a, const Image& b) { return a.start < b.start; });
    }
    struct Tally {
        std::uint64_t count = 0;
        std::uint64_t bytes = 0;
    };
    Tally sizes[48]{};
    // The first words' tally: an open table in memory of its own, made before the walk (nothing may come from the heap
    // while it is walked); a word past its room is counted in `untallied`.
    struct Slot {
        std::uintptr_t first;
        Tally tally;
    };
    constexpr std::size_t kSlots = std::size_t{1} << 20;
    auto* const slots = static_cast<Slot*>(VirtualAlloc(nullptr, kSlots * sizeof(Slot), MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE));
    if (slots == nullptr) {
        return std::nullopt;
    }
    // Blocks of kBigBytes or more (few, and most of the bytes) by their first 8 bytes whatever they hold (a file's magic,
    // a header's size, zeros): what kind of data a large block is. Their own table, made before the walk too.
    constexpr std::uint64_t kBigBytes = 32u * 1024u;
    struct Big {
        std::uint64_t head;
        bool used;
        Tally tally;
    };
    constexpr std::size_t kBigSlots = std::size_t{1} << 14;
    auto* const bigs = static_cast<Big*>(VirtualAlloc(nullptr, kBigSlots * sizeof(Big), MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE));
    if (bigs == nullptr) {
        VirtualFree(slots, 0, MEM_RELEASE);
        return std::nullopt;
    }
    std::uint64_t untallied = 0;
    std::uint64_t blocks = 0, bytes = 0;
    const HANDLE heap = GetProcessHeap();
    if (!HeapLock(heap)) {
        VirtualFree(slots, 0, MEM_RELEASE);
        VirtualFree(bigs, 0, MEM_RELEASE);
        return std::nullopt;
    }
    PROCESS_HEAP_ENTRY entry{};
    while (HeapWalk(heap, &entry)) {
        if ((entry.wFlags & PROCESS_HEAP_ENTRY_BUSY) == 0) {
            continue;
        }
        const std::uint64_t size = entry.cbData;
        ++blocks;
        bytes += size;
        unsigned bucket = 0;
        while (bucket + 1u < 48u && (std::uint64_t{1} << (bucket + 1u)) <= size) {
            ++bucket;
        }
        sizes[bucket].count++;
        sizes[bucket].bytes += size;
        if (size >= kBigBytes) {
            std::uint64_t head = 0;
            std::memcpy(&head, entry.lpData, sizeof(head));
            std::size_t i = (head * 0x9E3779B97F4A7C15ull >> 50) & (kBigSlots - 1u);
            std::size_t probes = 0;
            while (bigs[i].used && bigs[i].head != head && ++probes < 64u) {
                i = (i + 1u) & (kBigSlots - 1u);
            }
            if (!bigs[i].used || bigs[i].head == head) {
                bigs[i].used = true;
                bigs[i].head = head;
                bigs[i].tally.count++;
                bigs[i].tally.bytes += size;
            } else {
                ++untallied;
            }
        }
        if (size >= sizeof(std::uintptr_t)) {
            std::uintptr_t first = 0;
            std::memcpy(&first, entry.lpData, sizeof(first));
            if (first != 0u) {
                std::size_t i = (first * 0x9E3779B97F4A7C15ull >> 40) & (kSlots - 1u);
                std::size_t probes = 0;
                while (slots[i].first != 0u && slots[i].first != first && ++probes < 64u) {
                    i = (i + 1u) & (kSlots - 1u);
                }
                if (slots[i].first == 0u || slots[i].first == first) {
                    slots[i].first = first;
                    slots[i].tally.count++;
                    slots[i].tally.bytes += size;
                } else {
                    ++untallied;
                }
            }
        }
    }
    HeapUnlock(heap);
    // The first words that point into a module, largest first.
    struct Found {
        std::size_t image;
        std::uintptr_t rva;
        Tally tally;
    };
    std::vector<Found> found;
    for (std::size_t s = 0; s < kSlots; ++s) {
        const std::uintptr_t first = slots[s].first;
        const Tally tally = slots[s].tally;
        if (first == 0u) continue;
        const auto at = std::upper_bound(images.begin(), images.end(), first,
                                         [](std::uintptr_t v, const Image& image) { return v < image.start; });
        if (at == images.begin()) continue;
        const Image& image = *(at - 1);
        if (first < image.end) {
            found.push_back({static_cast<std::size_t>(at - 1 - images.begin()), first - image.start, tally});
        }
    }
    VirtualFree(slots, 0, MEM_RELEASE);
    std::sort(found.begin(), found.end(), [](const Found& a, const Found& b) { return a.tally.bytes > b.tally.bytes; });
    if (found.size() > 48u) found.resize(48u);
    std::string out = "{\"blocks\":" + std::to_string(blocks) + ",\"bytes\":" + std::to_string(bytes) +
                      ",\"untallied\":" + std::to_string(untallied) + ",\"sizes\":{";
    bool comma = false;
    for (unsigned b = 0; b < 48u; ++b) {
        if (sizes[b].count == 0u) continue;
        out += (comma ? ",\"" : "\"") + std::to_string(b) + "\":[" + std::to_string(sizes[b].count) + "," +
               std::to_string(sizes[b].bytes) + "]";
        comma = true;
    }
    out += "},\"firsts\":[";
    comma = false;
    for (const Found& f : found) {
        char rva[32];
        std::snprintf(rva, sizeof(rva), "%llx", static_cast<unsigned long long>(f.rva));
        out += std::string(comma ? ",[\"" : "[\"") + images[f.image].name + "\",\"" + rva + "\"," +
               std::to_string(f.tally.count) + "," + std::to_string(f.tally.bytes) + "]";
        comma = true;
    }
    // The large blocks' first 8 bytes, largest first: in hex as they lie in memory, and as text with . for any byte
    // that is not printable.
    std::vector<Big> heads;
    for (std::size_t s = 0; s < kBigSlots; ++s) {
        if (bigs[s].used) heads.push_back(bigs[s]);
    }
    VirtualFree(bigs, 0, MEM_RELEASE);
    std::sort(heads.begin(), heads.end(), [](const Big& a, const Big& b) { return a.tally.bytes > b.tally.bytes; });
    if (heads.size() > 40u) heads.resize(40u);
    out += "],\"bigs\":[";
    comma = false;
    for (const Big& b : heads) {
        unsigned char raw[8];
        std::memcpy(raw, &b.head, sizeof(raw));
        char hex[17];
        char text[9];
        for (unsigned i = 0; i < 8u; ++i) {
            std::snprintf(hex + 2u * i, 3, "%02x", raw[i]);
            text[i] = raw[i] >= 0x20 && raw[i] < 0x7f && raw[i] != '"' && raw[i] != '\\' ? static_cast<char>(raw[i]) : '.';
        }
        text[8] = 0;
        out += std::string(comma ? ",[\"" : "[\"") + hex + "\",\"" + text + "\"," + std::to_string(b.tally.count) + "," +
               std::to_string(b.tally.bytes) + "]";
        comma = true;
    }
    out += "]}";
    return out;
#else
    return std::nullopt;
#endif
}

std::optional<std::uint64_t> process_video_bytes() {
#if defined(_WIN32)
    const Adapters& a = adapters();
    if (!a.found) return std::nullopt;
    std::uint64_t bytes = 0;
    for (IDXGIAdapter3* adapter : a.list) {
        for (const DXGI_MEMORY_SEGMENT_GROUP group : {DXGI_MEMORY_SEGMENT_GROUP_LOCAL, DXGI_MEMORY_SEGMENT_GROUP_NON_LOCAL}) {
            DXGI_QUERY_VIDEO_MEMORY_INFO info{};
            if (FAILED(adapter->QueryVideoMemoryInfo(0, group, &info))) return std::nullopt;
            bytes += info.CurrentUsage;
        }
    }
    return bytes;
#else
    return std::nullopt;
#endif
}

}  // namespace harness
