// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The surface pass with the waves in it (rt_surface.hlsl): the clear layer's, and the opaque layer's where that layer is off and water the
// game draws opaque stays among its surfaces (core/rt_walk.h rt_node_shader).
#define NEBULA_RT_SURFACE_CLEAR 1
#include "rt_surface.hlsl"
