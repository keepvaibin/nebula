// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// How the radiance cache's table takes a new cell (rt_sharc.hlsli) while every thread of the update writes into it, by 32-bit atomics: not every card
// has 64-bit ones. A key is two halves, neither ever 0, and a cell stands in the first slot of its run (kSharcProbes) that was free when it came.
// C++ compiles this file too (rt_reuse_tests.cpp): threads in every order a step at a time, on g_sharc_hash_rw's own words.
#ifndef NEBULA_RT_SHARC_TAKE_HLSLI
#define NEBULA_RT_SHARC_TAKE_HLSLI

#ifndef RT_OUT
#define RT_OUT(type) out type
#endif

static const uint kSharcProbes = 8u;  // slots a key may take, from its first half's on

uint rt_sharc_slot(uint2 key, uint probe) {
    return (key.x + probe) & (kSharcCells - 1u);
}

#if defined(NEBULA_RT_SHARC_WRITE)
// The cell of `key`, taken where it is not yet anywhere; false where every slot of its run holds another key (its light is not kept: the table is
// full there).
// Looked for whole first: a slot before the key's own may have come free since (rt_sharc.hlsl sharc_resolve). Then from the first slot not yet
// settled on, the first half claims a slot and the second settles whose it is. A slot whose first half stands alone is another thread's between the two
// steps, and it may be this very key: passed over as another's, the key took a second cell, and the two shared its light until one went stale.
// So the walk begins there, and who comes second writes the other half itself. No slot before that one can become the key's any more, so a key has one
// cell whatever the order, and no thread waits for another (NVIDIA's SHaRC, HashGridCommon.h, waits on a lock where it has no 64-bit atomics).
bool rt_sharc_take(uint2 key, RT_OUT(uint) slot) {
    slot = 0u;
    uint open = kSharcProbes;
    for (uint p = 0u; p < kSharcProbes; ++p) {
        const uint at = rt_sharc_slot(key, p);
        const uint2 held = g_sharc_hash_rw.Load2(at * 8u);
        if (held.x == key.x && held.y == key.y) {
            slot = at;
            return true;
        }
        if (open == kSharcProbes && (held.x == 0u || held.y == 0u)) {
            open = p;
        }
    }
    for (uint q = open; q < kSharcProbes; ++q) {
        const uint at = rt_sharc_slot(key, q);
        uint first, second;
        g_sharc_hash_rw.InterlockedCompareExchange(at * 8u, 0u, key.x, first);
        if (first == 0u || first == key.x) {
            g_sharc_hash_rw.InterlockedCompareExchange(at * 8u + 4u, 0u, key.y, second);
            if (second == 0u || second == key.y) {
                slot = at;
                return true;
            }
        }
    }
    return false;
}
#endif

#endif
