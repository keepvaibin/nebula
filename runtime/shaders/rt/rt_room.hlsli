// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// A closed room's own light. Plain arithmetic: rt_reference_tests.cpp runs the same text.
#ifndef NEBULA_RT_ROOM_HLSLI
#define NEBULA_RT_ROOM_HLSLI

// Nothing shines in a cave, under a floor or inside a ball, and no ray from it finds the sky: a traced picture of it is black.
// The game lights it by its light area's ambient colour. Here the room's air carries that light (g_room.rgb, light over
// white): a ray brings more of it the farther it goes, so corners and what stands on the ground are darker by themselves
// (obscurances, by the 1 - e^(-t d) of Iones and others, 2003, as Kontkanen and Laine give it in "Ambient Occlusion Fields",
// 2005), and more from above than from below. `closed` how closed the place is the ray meets: the share of the ways on from there that meet a thing and no
// sky (rt_sharc.hlsli). Its sixth power is the chance that six of them all do, which the reference asks by rays: a cave's
// wall (0.97) takes five sixths of it, a valley's floor (0.6) a twentieth, open ground none.
static const float kRtRoomWay = 250.0f;   // units: the way on which a ray gathers two thirds of it
static const float kRtRoomAbove = 0.5f;   // so much more from straight above, so much less from below
static const uint kRtRoomAsks = 6u;
bool rt_room_lit() {
    return max(max(g_room.x, g_room.y), g_room.z) > 0.0f;
}
float3 rt_room_light(float3 dir, float far_, float closed) {
    const float two = closed * closed, share = two * two * two;  // kRtRoomAsks
    const float3 up = float3(g_up.x, g_up.y, g_up.z);
    const float l2 = dot(up, up);
    const float above = l2 > 0.25f ? dot(dir, up) / sqrt(l2) : 0.0f;
    return float3(g_room.x, g_room.y, g_room.z) * (share * (1.0f - exp(-max(far_, 0.0f) / kRtRoomWay)) * (1.0f + kRtRoomAbove * above));
}

#endif
