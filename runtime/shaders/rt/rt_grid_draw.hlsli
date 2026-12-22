// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// Which of a light grid cell's lamps each draw looks at (rt_shade.hlsli rt_grid_light_of; the host's test compiles this text too). The cell lists its
// strongest lamps first, as a heap (rt_emitters.cpp RtEmitterList::grid), and the draws' stretches of that list grow from one lamp or two to many: the
// strongest are looked at by nearly every ray and the faint many share the last draws (the least noise for as many draws; a stretch of its own for the
// very first, whatever the count, took it from the next few). In even stretches a cell of 57 lamps had its one bright lamp looked
// at by one bounce ray in fourteen, which then stood for all fourteen: a speck.
#ifndef NEBULA_RT_GRID_DRAW_HLSLI
#define NEBULA_RT_GRID_DRAW_HLSLI

// The first lamp of draw k's stretch, of `drawn` draws over `count` lamps (count at least drawn); at k = drawn the list's end.
uint rt_grid_first(uint k, uint drawn, uint count) {
    return k == 0u ? 0u : k >= drawn ? count : min(max(k, uint(pow(float(count), float(k) / float(drawn)) + 0.001f)), count);
}

#endif
