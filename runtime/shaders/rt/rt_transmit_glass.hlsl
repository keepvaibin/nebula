// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The clear layer's glass, crystals and bubbles: rt_transmit.hlsl's walk for those classes alone (RT_TRANSMIT_PIXELS 3),
// built apart from the water's paths so that neither build is the one a cold driver cache takes over 10 s to compile
// (RTQA-051). The walk dispatches it after transmit, with its binds, on every frame with a clear layer; transmit leaves
// these pixels to it.
#define RT_TRANSMIT_PIXELS 3
#include "rt_transmit.hlsl"
