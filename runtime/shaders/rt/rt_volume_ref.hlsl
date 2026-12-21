// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The reference's air: rt_volume.hlsl's light volume with the light every way at each froxel's point by the
// path tracer's own paths (rt_reference_paths.hlsli ref_path) in place of the real-time estimate of the sky's share,
// averaged over the walks while nothing moves. Dispatched in the path-traced plan (RtPlan::paths) where the stage has
// air; rt_scatter.hlsl integrates it as it does the real-time volume. Pass constants as rt_volume.hlsl's.
#define RT_VOLUME_REFERENCE 1
#include "rt_volume.hlsl"
