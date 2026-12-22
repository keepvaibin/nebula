#pragma once

// The player's body where a surface hides him (MarioActor::drawSilhouette, PlayerModel Pass_BehindMark), by look (W4d).
// The original look marks the stencil where his simple model lies behind what is drawn (depth GEQUAL, nothing written
// but the stencil) and MR::fillSilhouetteColor darkens the marked pixels half black over the whole screen. The enhanced
// and traced looks mark nothing: the same draw is a rim of light (materials/silhouette_rim.hlsl) strictly behind the
// frame's depth (GREATER; the host's reversed depth makes it LESS), its strength the Fresnel term of his own normals, so
// his outline is a soft edge and his facing parts nearly clear. It brightens what hides him by that share of itself
// (destination colour times the rim, added), so it follows the picture's exposure in a dark room and a bright one and is
// never more than twice the surface it lies on. The fill then finds no mark of his: it darkens only what the shadow
// volumes marked.

#include <nebula_game_api.h>
#include <nebula_types.h>

#include "Game/Render/LookChoices.hpp"

namespace SilhouetteRim {
    // The share of the surface's own light the rim adds (at most 1: twice that light), its strength at the very edge, the
    // Fresnel exponent and the share kept where the body faces the eye.
    inline constexpr f32 cColor[4] = {0.55f, 0.78f, 1.0f, 1.0f};
    inline constexpr f32 cExponent = 2.0f;
    inline constexpr f32 cCore = 0.04f;

    // The pass's fixed state, in PassState's fields (Game/Render/FrameList.hpp).
    struct BehindPass {
        u8 depth_test, depth_func, depth_write;
        u8 cull;
        u8 blend_op, blend_src, blend_dst;
        u8 color_write, alpha_write;
        u8 stencil_func, stencil_op;
    };

    // Whether the look draws the rim (and marks nothing) in place of the stencil mark the fill darkens.
    inline bool drawsRim(u32 look) {
        return look >= LookChoices::cEnhanced;
    }

    inline BehindPass behindPass(u32 look) {
        BehindPass pass;
        pass.depth_test = 1;
        pass.depth_write = 0;
        pass.cull = NEBULA_CULL_BACK;
        if (!drawsRim(look)) {
            // The console's mark: no colour, the stencil counted up where he is behind.
            pass.depth_func = NEBULA_COMPARE_GEQUAL;
            pass.blend_op = NEBULA_BLEND_REPLACE;
            pass.blend_src = NEBULA_FACTOR_ONE;
            pass.blend_dst = NEBULA_FACTOR_ZERO;
            pass.color_write = 0;
            pass.alpha_write = 0;
            pass.stencil_func = NEBULA_STENCIL_ALWAYS;
            pass.stencil_op = NEBULA_STENCIL_ADD;
            return pass;
        }
        // Strictly behind (a surface of his own at his own depth is not one that hides him), the surface brightened by the
        // rim's share of itself.
        pass.depth_func = NEBULA_COMPARE_GREATER;
        pass.blend_op = NEBULA_BLEND_ADD;
        pass.blend_src = NEBULA_FACTOR_DST_COLOR;
        pass.blend_dst = NEBULA_FACTOR_ONE;
        pass.color_write = 1;
        pass.alpha_write = 0;
        pass.stencil_func = NEBULA_STENCIL_OFF;
        pass.stencil_op = NEBULA_STENCIL_KEEP;
        return pass;
    }

    // The rim shader's two rows of constants: its share and edge strength, its exponent and core.
    inline void rows(f32 color[4], f32 shape[4]) {
        color[0] = cColor[0];
        color[1] = cColor[1];
        color[2] = cColor[2];
        color[3] = cColor[3];
        shape[0] = cExponent;
        shape[1] = cCore;
        shape[2] = 0.0f;
        shape[3] = 0.0f;
    }
}  // namespace SilhouetteRim
