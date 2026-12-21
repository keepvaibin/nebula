// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// Whether this CPU runs code built for x86-64-v3: AVX, AVX2, FMA3, F16C, MOVBE, BMI1, BMI2, LZCNT, with the OS saving
// the AVX registers. The host loads the game module built for that level, else the x86-64-v2 build beside it (Windows:
// x86-64-v2\smg_game.dll; Linux: x86-64-v2/libsmg_game.so). Static: the AVX2 host's entry point (host_entry_win32.cpp,
// built without AVX) and host_main.cpp (built for the host's level) each keep their own copy, so the linker never gives
// the entry point an AVX2 one.
#pragma once

#include <stdint.h>

// The CPUID registers and XCR0 the decision reads: leaf 0's highest leaf, leaf 1's ECX, leaf 7 subleaf 0's EBX, leaf
// 0x80000000's highest extended leaf, leaf 0x80000001's ECX, and XCR0 (0 when leaf 1 says the OS has no XSAVE).
struct NebulaCpuidLeaves {
    uint32_t max_leaf;
    uint32_t leaf1_ecx;
    uint32_t leaf7_ebx;
    uint32_t max_extended_leaf;
    uint32_t extended1_ecx;
    uint64_t xcr0;
};

static inline bool nebula_x86_64_v3_from_cpuid(const NebulaCpuidLeaves& c) {
    // Leaf 1 ECX: FMA (12), MOVBE (22), OSXSAVE (27), AVX (28), F16C (29). XCR0: the OS saves XMM (1) and YMM (2).
    constexpr uint32_t kLeaf1 = (1u << 12) | (1u << 22) | (1u << 27) | (1u << 28) | (1u << 29);
    // Leaf 7 EBX: BMI1 (3), AVX2 (5), BMI2 (8). Leaf 0x80000001 ECX: LZCNT (5).
    constexpr uint32_t kLeaf7 = (1u << 3) | (1u << 5) | (1u << 8);
    return c.max_leaf >= 7u && (c.leaf1_ecx & kLeaf1) == kLeaf1 && (c.xcr0 & 0x6u) == 0x6u && (c.leaf7_ebx & kLeaf7) == kLeaf7 &&
           c.max_extended_leaf >= 0x80000001u && (c.extended1_ecx & (1u << 5)) != 0u;
}

#if (defined(_WIN32) && defined(_M_X64)) || (!defined(_WIN32) && defined(__x86_64__))
#define NEBULA_CPU_LEVEL_X86 1
#else
#define NEBULA_CPU_LEVEL_X86 0
#endif

#if NEBULA_CPU_LEVEL_X86
#if defined(_WIN32)
#include <intrin.h>
#else
#include <cpuid.h>
#endif

// This CPU's leaves. XGETBV runs only once leaf 1 says the OS enabled it (OSXSAVE): without it the instruction faults.
#if defined(__clang__) && defined(_WIN32)
__attribute__((target("xsave")))
#endif
static inline NebulaCpuidLeaves nebula_cpuid_leaves() {
    NebulaCpuidLeaves c{};
#if defined(_WIN32)
    int r[4]{};
    __cpuid(r, 0);
    c.max_leaf = static_cast<uint32_t>(r[0]);
    if (c.max_leaf >= 1u) {
        __cpuid(r, 1);
        c.leaf1_ecx = static_cast<uint32_t>(r[2]);
    }
    if (c.max_leaf >= 7u) {
        __cpuidex(r, 7, 0);
        c.leaf7_ebx = static_cast<uint32_t>(r[1]);
    }
    __cpuid(r, static_cast<int>(0x80000000u));
    c.max_extended_leaf = static_cast<uint32_t>(r[0]);
    if (c.max_extended_leaf >= 0x80000001u) {
        __cpuid(r, static_cast<int>(0x80000001u));
        c.extended1_ecx = static_cast<uint32_t>(r[2]);
    }
    if ((c.leaf1_ecx & (1u << 27)) != 0u) {
        c.xcr0 = _xgetbv(0);
    }
#else
    unsigned a = 0, b = 0, cx = 0, d = 0;
    c.max_leaf = __get_cpuid_max(0u, nullptr);
    if (c.max_leaf >= 1u) {
        __cpuid(1u, a, b, cx, d);
        c.leaf1_ecx = cx;
    }
    if (c.max_leaf >= 7u) {
        __cpuid_count(7u, 0u, a, b, cx, d);
        c.leaf7_ebx = b;
    }
    c.max_extended_leaf = __get_cpuid_max(0x80000000u, nullptr);
    if (c.max_extended_leaf >= 0x80000001u) {
        __cpuid(0x80000001u, a, b, cx, d);
        c.extended1_ecx = cx;
    }
    if ((c.leaf1_ecx & (1u << 27)) != 0u) {
        uint32_t low = 0, high = 0;
        __asm__ volatile("xgetbv" : "=a"(low), "=d"(high) : "c"(0u));
        c.xcr0 = (static_cast<uint64_t>(high) << 32) | low;
    }
#endif
    return c;
}

static inline bool cpu_runs_x86_64_v3() {
    return nebula_x86_64_v3_from_cpuid(nebula_cpuid_leaves());
}
#endif
