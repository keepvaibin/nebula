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

#include <mutex>
#include <vector>
#elif defined(__APPLE__)
#include <mach/mach.h>
#else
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
    }
    return bytes;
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
