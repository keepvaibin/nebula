// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// MetalFX's guides (MTLFXTemporalDenoisedScaler, macOS 26 and later): rt_rr_guides.hlsl's, with the normal (rgb) and
// the roughness (u6) in their own images as MetalFX takes them. Reaches Metal as every tracer shader does: dxc's
// SPIR-V, translated by the Metal back end's tracer mode.
#define RT_GUIDES_METALFX 1
#include "rt_rr_guides.hlsl"
