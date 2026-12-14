#pragma once

#include "Game/Util/BlueNoise.hpp"

// The dark mask (MarioActor::drawDarkMask, a fall into darkness): the stencil marks where Mario is no longer drawn, a
// share of a tile that grows as the mask's steps pass (two a frame). The console set one random cell of an 8 x 8 tile
// a step, cells set again counting nothing: after `steps` steps 1 - (63/64)^steps of the tile, in blocks. Here the same
// share of a 64 x 64 blue-noise tile (BlueNoise) by a cut-off over its ranks: the same pace, spread evenly, a texel at a
// time.
namespace DarkMask {
    const u32 cSize = 64;
    const u32 cSeed = 0x4441524Bu;
    // The console's share after `steps` steps (its expected count of distinct cells over 64), by multiplying.
    inline f32 share(u32 steps) {
        f32 left = 1.0f;
        // 2048 steps leave less than a float holds next to 1.
        for (u32 i = 0; i < steps && i < 2048u; i++) {
            left *= 63.0f / 64.0f;
        }
        return 1.0f - left;
    }
    inline f32 reference(u32 steps) {
        return BlueNoise::referenceKeeping(share(steps));
    }
}  // namespace DarkMask
