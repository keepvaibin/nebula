// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The process's own memory, and its resident memory, read the same way on every system (P-302).
//
// own_memory_bytes: memory the process holds that no file and no other process backs, the figure a leak grows and the
// one the soak judges (tools/gate/soak.py, P-343): Windows' private bytes (PROCESS_MEMORY_COUNTERS_EX::PrivateUsage),
// Apple's physical footprint (TASK_VM_INFO phys_footprint, what the system's memory limit counts, the GPU's memory of
// the process included), Linux's and Android's resident anonymous memory (/proc/self/status RssAnon).
//
// resident_memory_bytes: every page the process has in memory now, a mapped file's included: Windows' working set,
// Apple's resident size (TASK_VM_INFO resident_size, what Activity Monitor's and ps's resident columns show), Linux's
// VmRSS. The game reads its pak through a view of the whole file (asset_store.cpp), so this grows by the pak's pages as
// stages read them, up to the pak's size, and the system takes them back under pressure: a rise of it alone is no leak.
// The M1 Max lab's 4.0 to 9.3 GB over 15 stages was this figure (LAB-SIGNOFF.md, the 4.0 GB pak mapped).
//
// None where the system does not say. Header only: the benchmark, the harness and the unit tests read the same code.
#pragma once

#include <cstdint>
#include <optional>

#if defined(_WIN32)
#include "galaxy/windows_api.h"
#include <psapi.h>
#elif defined(__APPLE__)
#include <mach/mach.h>
#else
#include <cstdio>
#include <cstring>
#endif

namespace galaxy {

namespace own_memory_detail {

#if defined(_WIN32)
inline bool counters(PROCESS_MEMORY_COUNTERS_EX& out) noexcept {
    out = PROCESS_MEMORY_COUNTERS_EX{};
    out.cb = sizeof(out);
    return K32GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&out), sizeof(out)) != 0;
}
#elif defined(__APPLE__)
inline bool vm_info(task_vm_info_data_t& out) noexcept {
    out = task_vm_info_data_t{};
    mach_msg_type_number_t count = TASK_VM_INFO_COUNT;
    return task_info(mach_task_self(), TASK_VM_INFO, reinterpret_cast<task_info_t>(&out), &count) == KERN_SUCCESS;
}
#else
// A "<name>: <n> kB" line of /proc/self/status, in bytes.
inline std::optional<std::uint64_t> status_kb(const char* name) noexcept {
    std::FILE* const status = std::fopen("/proc/self/status", "r");
    if (status == nullptr) {
        return std::nullopt;
    }
    const std::size_t length = std::strlen(name);
    char line[256];
    std::optional<std::uint64_t> bytes;
    while (std::fgets(line, sizeof(line), status) != nullptr) {
        unsigned long long kb = 0;
        if (std::strncmp(line, name, length) == 0 && line[length] == ':' && std::sscanf(line + length + 1, "%llu", &kb) == 1) {
            bytes = static_cast<std::uint64_t>(kb) * 1024u;
            break;
        }
    }
    std::fclose(status);
    return bytes;
}
#endif

}  // namespace own_memory_detail

inline std::optional<std::uint64_t> own_memory_bytes() noexcept {
#if defined(_WIN32)
    PROCESS_MEMORY_COUNTERS_EX c;
    return own_memory_detail::counters(c) ? std::optional<std::uint64_t>(c.PrivateUsage) : std::nullopt;
#elif defined(__APPLE__)
    task_vm_info_data_t info;
    return own_memory_detail::vm_info(info) ? std::optional<std::uint64_t>(info.phys_footprint) : std::nullopt;
#else
    return own_memory_detail::status_kb("RssAnon");
#endif
}

inline std::optional<std::uint64_t> resident_memory_bytes() noexcept {
#if defined(_WIN32)
    PROCESS_MEMORY_COUNTERS_EX c;
    return own_memory_detail::counters(c) ? std::optional<std::uint64_t>(c.WorkingSetSize) : std::nullopt;
#elif defined(__APPLE__)
    task_vm_info_data_t info;
    return own_memory_detail::vm_info(info) ? std::optional<std::uint64_t>(info.resident_size) : std::nullopt;
#else
    return own_memory_detail::status_kb("VmRSS");
#endif
}

// A soak's judge of a series of readings (luma_test.py rise_of, the harness's rises_at_most): the lowest of the last
// quarter less the lowest of the first quarter, each at least `ends` readings. A reading taken in a passing peak counts
// for nothing; growth through the whole series shows. 0 when the series is shorter than two ends or falls.
template <typename Series>
std::uint64_t memory_rise(const Series& readings, std::size_t ends = 3u) noexcept {
    const std::size_t count = static_cast<std::size_t>(readings.size());
    const std::size_t k = count / 4u > ends ? count / 4u : ends;
    if (count < 2u * ends) {
        return 0u;
    }
    std::uint64_t first = ~std::uint64_t{0}, last = ~std::uint64_t{0};
    for (std::size_t i = 0; i < k; ++i) {
        first = readings[i] < first ? static_cast<std::uint64_t>(readings[i]) : first;
        last = readings[count - 1u - i] < last ? static_cast<std::uint64_t>(readings[count - 1u - i]) : last;
    }
    return last > first ? last - first : 0u;
}

}  // namespace galaxy
