// SPDX-License-Identifier: GPL-3.0-only
// The host's choice of game module by CPU level (host/cpu_level_x86.h): x86-64-v3 from the CPUID leaves only with every
// feature the level names and the OS saving the AVX state, else the x86-64-v2 build. On an x86-64 machine the answer
// for this CPU is checked too: when it says x86-64-v3, an instruction of each feature runs.
#include "../host/cpu_level_x86.h"

#include <stdio.h>

#if NEBULA_CPU_LEVEL_X86
#include <immintrin.h>
#endif

namespace {
    int sFailures = 0;

    void expect(bool ok, const char* pWhat) {
        if (!ok) {
            printf("FAIL: %s\n", pWhat);
            sFailures++;
        }
    }

    // A CPU with every x86-64-v3 feature and more (SSE3, SSSE3, SSE4.1, SSE4.2, POPCNT, AES and the like beside them),
    // its OS saving the x87, SSE and AVX state.
    constexpr uint32_t kLeaf1Others = (1u << 0) | (1u << 9) | (1u << 19) | (1u << 20) | (1u << 23) | (1u << 25);
    constexpr NebulaCpuidLeaves kFull = {
        0x16u,
        kLeaf1Others | (1u << 12) | (1u << 22) | (1u << 27) | (1u << 28) | (1u << 29),
        (1u << 0) | (1u << 3) | (1u << 5) | (1u << 8) | (1u << 9),
        0x80000008u,
        (1u << 0) | (1u << 5) | (1u << 8),
        0x7u,
    };

    void testLevelFromLeaves() {
        expect(nebula_x86_64_v3_from_cpuid(kFull), "a CPU with every x86-64-v3 feature runs the x86-64-v3 build");

        struct Missing {
            uint32_t NebulaCpuidLeaves::* mRegister;
            u32 mBit;
            const char* mName;
        };
        const Missing missing[] = {
            {&NebulaCpuidLeaves::leaf1_ecx, 12, "FMA"},    {&NebulaCpuidLeaves::leaf1_ecx, 22, "MOVBE"},
            {&NebulaCpuidLeaves::leaf1_ecx, 27, "OSXSAVE"}, {&NebulaCpuidLeaves::leaf1_ecx, 28, "AVX"},
            {&NebulaCpuidLeaves::leaf1_ecx, 29, "F16C"},   {&NebulaCpuidLeaves::leaf7_ebx, 3, "BMI1"},
            {&NebulaCpuidLeaves::leaf7_ebx, 5, "AVX2"},    {&NebulaCpuidLeaves::leaf7_ebx, 8, "BMI2"},
            {&NebulaCpuidLeaves::extended1_ecx, 5, "LZCNT"},
        };
        for (const Missing& rMissing : missing) {
            NebulaCpuidLeaves c = kFull;
            c.*rMissing.mRegister &= ~(1u << rMissing.mBit);
            char what[96];
            snprintf(what, sizeof(what), "a CPU without %s runs the x86-64-v2 build", rMissing.mName);
            expect(!nebula_x86_64_v3_from_cpuid(c), what);
        }

        NebulaCpuidLeaves noYmm = kFull;
        noYmm.xcr0 = 0x3u;
        expect(!nebula_x86_64_v3_from_cpuid(noYmm), "an OS that does not save the AVX registers runs the x86-64-v2 build");
        NebulaCpuidLeaves noXmm = kFull;
        noXmm.xcr0 = 0x5u;
        expect(!nebula_x86_64_v3_from_cpuid(noXmm), "an OS that does not save the SSE registers runs the x86-64-v2 build");
        NebulaCpuidLeaves oldLeaves = kFull;
        oldLeaves.max_leaf = 6u;
        expect(!nebula_x86_64_v3_from_cpuid(oldLeaves), "a CPU without leaf 7 runs the x86-64-v2 build");
        NebulaCpuidLeaves noExtended = kFull;
        noExtended.max_extended_leaf = 0x80000000u;
        expect(!nebula_x86_64_v3_from_cpuid(noExtended), "a CPU without leaf 0x80000001 runs the x86-64-v2 build");
        NebulaCpuidLeaves upperXcr0 = kFull;
        upperXcr0.xcr0 = 0xE7u;  // AVX-512's state as well
        expect(nebula_x86_64_v3_from_cpuid(upperXcr0), "more saved state than AVX's still runs the x86-64-v3 build");
    }

#if NEBULA_CPU_LEVEL_X86
    // One instruction of each x86-64-v3 feature, on values whose answers are known.
    __attribute__((target("avx2,fma,f16c,bmi,bmi2,lzcnt,movbe"))) bool runsLevelInstructions() {
        const __m256i a = _mm256_set1_epi32(3);
        const __m256i sum = _mm256_add_epi32(a, _mm256_set1_epi32(4));  // AVX2
        alignas(32) int sums[8];
        _mm256_store_si256(reinterpret_cast< __m256i* >(sums), sum);
        const __m128 fused = _mm_fmadd_ps(_mm_set1_ps(2.0f), _mm_set1_ps(3.0f), _mm_set1_ps(1.0f));  // FMA3
        const __m128i half = _mm_cvtps_ph(_mm_set1_ps(1.5f), 0);                                     // F16C
        const unsigned trailing = _tzcnt_u32(8u);                                                     // BMI1
        const unsigned deposited = _pdep_u32(0x3u, 0xF0u);                                            // BMI2
        const unsigned leading = _lzcnt_u32(1u);                                                      // LZCNT
        unsigned word = 0x11223344u;
        unsigned swapped = 0;
        __asm__ volatile("movbe %1, %0" : "=r"(swapped) : "m"(word));  // MOVBE
        return sums[7] == 7 && _mm_cvtss_f32(fused) == 7.0f && (_mm_cvtsi128_si32(half) & 0xFFFF) == 0x3E00 && trailing == 3u &&
               deposited == 0x30u && leading == 31u && swapped == 0x44332211u;
    }

    void testThisCpu() {
        const bool v3 = cpu_runs_x86_64_v3();
        printf("this CPU runs the %s build\n", v3 ? "x86-64-v3" : "x86-64-v2");
        if (v3) {
            expect(runsLevelInstructions(), "a CPU said to run x86-64-v3 runs an instruction of each of its features");
        }
    }
#endif
}  // namespace

int main() {
    testLevelFromLeaves();
#if NEBULA_CPU_LEVEL_X86
    testThisCpu();
#endif
    if (sFailures != 0) {
        printf("%d failed\n", sFailures);
        return 1;
    }
    printf("cpu level: all passed\n");
    return 0;
}
