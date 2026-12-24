// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// Which groups of 8 x 8 pixels show a surface (core/rt_walk.h RtRes::SurfaceGroups): a texel each, the last frame in which one of the group's pixels did (g_more.y).
// The surface pass, which runs anyway, writes it (rt_surface.hlsl); every pass of the denoiser, in both its forms, and the pass that holds the raw signals for
// another one read it first, one word a group, and leave the sky's and the background's groups there: nothing is read for them and nothing written.
// A group is left once both images of each pair hold what an empty pixel has (rt_denoise_packed.hlsli rt_group_left), so a surface that comes into it finds in
// the frame before's nothing, as it did when every empty pixel was written in every frame. The images that live for one frame alone then hold anything there: a pass
// reads them only at a pixel that shows a surface.
// A group round which others show surfaces is left as well: what stands beside an empty pixel changes nothing that is written there.
// Pass constants: g_pass.y 1 where groups may be left (RtWalk::frame: the passes ran in the two frames before, in these images).
// Needs rt_frame.hlsli and rt_denoise_packed.hlsli before it.
#ifndef NEBULA_RT_SURFACE_GROUPS_HLSLI
#define NEBULA_RT_SURFACE_GROUPS_HLSLI

Texture2D<uint> g_surface_groups : register(t36);
bool surface_group(uint2 group) {
    return !rt_group_left(g_more.y, g_surface_groups.Load(int3(int2(group), 0)), g_pass.y != 0u);
}

#endif  // NEBULA_RT_SURFACE_GROUPS_HLSLI
