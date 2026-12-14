#pragma once

// What the enhanced and traced looks draw in place of the console's own draws (W4b), one decision each, from the look
// (NebulaHost::option(NEBULA_OPTION_LOOK): 0 original, 1 enhanced, 2 traced). Only draw and view code asks: a game step
// never reads the look. The original look always draws as the console did.

#include <nebula_types.h>

namespace LookChoices {
    inline constexpr u32 cOriginal = 0;
    inline constexpr u32 cEnhanced = 1;
    inline constexpr u32 cTraced = 2;

    // MarioActor::drawReflectModel's ice reflection through the screen box (a copy of the frame, his body drawn into
    // it, the box laid back): the traced picture mirrors his traced body in the ice itself, so it draws none of it.
    inline bool reflectScreenBox(u32 look) {
        return look != cTraced;
    }

    // A black hole's core and range (BlackHole): their indirect textures read the "Indirect" copy of the frame, which the
    // raster warps about the hole. The traced picture bends the rays about the core itself (rt_apply.hlsl rt_lens) and
    // leaves the core out of the raster, so in the traced look they read the file's own images and ask for no copy.
    inline bool blackHoleReadsFrame(u32 look) {
        return look < cTraced;
    }
}  // namespace LookChoices
