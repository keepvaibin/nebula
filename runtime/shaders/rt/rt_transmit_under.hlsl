// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The clear layer's water seen from under its surface (the camera in the water: g_more.z bit 12): rt_transmit.hlsl's
// Snell's window and total internal reflection, built apart from transmit's other paths so that neither build is the
// size a cold driver cache takes a minute to compile (RTQA-051). The walk dispatches it after transmit, with its binds,
// on frames with the camera under water; transmit leaves these pixels to it.
#define RT_TRANSMIT_PIXELS 2
#include "rt_transmit.hlsl"
