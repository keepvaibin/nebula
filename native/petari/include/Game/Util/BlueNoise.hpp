#pragma once

#include <NebulaGpuTypes.h>

// Blue-noise ranks (void and cluster, Ulichney 1993): every texel of a square that repeats its edges gets a rank from 0
// to size x size - 1, so that the texels under any rank are spread as evenly as they can be, with no clumps and no
// gaps, at every count. A cut-off over the ranks keeps that share of the texels in an even pattern: a dissolve that
// grows evenly everywhere instead of by random cells. The same seed gives the same ranks on every platform: the
// kernel is made by multiplying, never by a library's exp.
namespace BlueNoise {
    // `size` a power of two, 2 to 256. pWork: workFloats(size) floats. pRanks: size x size, row by row.
    u32 workFloats(u32 size);
    void ranks(u16* pRanks, u32 size, u32 seed, f32* pWork);
}  // namespace BlueNoise

namespace BlueNoise {
    // A rank as a texel's alpha, 255 for the first rank down to 1 for the last, for a cut-off over alphas: a draw that
    // keeps the texels whose alpha is above a reference (dd_texture.hlsl) keeps the first ranks, an even pattern.
    inline u8 alphaOfRank(u32 rank, u32 count) {
        return static_cast< u8 >(255u - (rank * 254u + (count - 1u) / 2u) / (count - 1u));
    }
    // The reference that keeps `share` (0 to 1) of the texels: none at 0, all at 1. alphaOfRank puts a rank's share
    // r / (count - 1) at alpha 255 - 254 r / (count - 1), rounded: the cut-off sits half a level under that.
    inline f32 referenceKeeping(f32 share) {
        if (!(share > 0.0f)) {
            return 255.0f;
        }
        const f32 kept = share > 1.0f ? 1.0f : share;
        return 254.5f - 254.0f * kept;
    }
}  // namespace BlueNoise
