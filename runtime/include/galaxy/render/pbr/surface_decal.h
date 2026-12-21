// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// A surface's decals for C++ (W4d): the shader's own text (runtime/shaders/pbr/surface_decal_core.hlsli), and the game's
// record of one (nebula_frame_list.h NebulaSurfaceDecal) as the programs read it.
#pragma once

#include <cstring>

#include <nebula_frame_list.h>

#include "galaxy/render/pbr/shader_words.h"

namespace galaxy::pbr {
#include "../../../../shaders/pbr/surface_decal_core.hlsli"

static_assert(sizeof(PbrDecal) == kPbrDecalBytes && sizeof(NebulaSurfaceDecal) == kPbrDecalBytes, "a decal is four rows of sixteen bytes");
static_assert(kPbrDecalsMost == NEBULA_SURFACE_DECALS_MOST, "the frame list's decals and the programs' are as many");

// The game's record as the programs' words: the same four rows.
inline PbrDecal pbr_decal_of(const NebulaSurfaceDecal& r) {
    PbrDecal d;
    std::memcpy(&d, &r, sizeof d);
    return d;
}

}  // namespace galaxy::pbr
