// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The look of the melt and its crust (kThickLava, kThickLavaCrust of rt_thick.hlsli), read from the height its own picture
// gives: the cracks are its bright hollows, the plates its dark tops.
#ifndef NEBULA_RT_THICK_LAVA_HLSLI
#define NEBULA_RT_THICK_LAVA_HLSLI

#include "rt_thick.hlsli"

// What the look does to the surface's own numbers, after its maps are read at `l.uv`: colour and emission linear.
inline void thick_lava(uint word, ThickLook l, float seconds, inout float3 colour, inout float3 emission, inout float rough) {
}

#endif
