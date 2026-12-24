#pragma once

// What the enhanced and traced looks draw in place of the console's own draws (W4b), one decision each, from the look
// (NebulaHost::option(NEBULA_OPTION_LOOK): 0 original, 1 enhanced, 2 traced). Only draw and view code asks: a game step
// never reads the look. The original look always draws as the console did.

#include <nebula_frame_list.h>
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

    // The player as the camera nears his head (first person: MarioActor::calc1stPersonView). The console blended him over the
    // frame by his opacity. A blended body is no surface of the traced picture: it lit the ground behind him from his own
    // depth, inside him, and showed a black cut-out of him in place of the fade. There he stays a solid (NEBULA_ITEM_FADE), so
    // his light, his shadow and his motion are his own as long as he is drawn.
    inline bool fadesPlayerSolid(u32 look) {
        return look == cTraced;
    }
    // His opacity (0 to 255) as the fade's steps: all of him until the eye is so near his head that the game takes him out
    // (calc1stPersonView, 300 units), never a share. A solid has no share that shows no pattern: drawn on some of his pixels he
    // was a stipple over half the screen for the seven pictures the camera takes from 1000 units to there. Nearer, his cap filled the
    // screen before it went; farther out he went while he stood in full view.
    inline u8 fadeSteps(u8 opacity) {
        return opacity != 0 ? static_cast< u8 >(NEBULA_ITEM_FADE_STEPS) : 0u;
    }
    // A draw's item flags at `steps` of them: none whole.
    inline u32 fadeFlags(u8 steps) {
        return steps >= NEBULA_ITEM_FADE_STEPS ? 0u : static_cast< u32 >(NEBULA_ITEM_FADE) | static_cast< u32 >(steps) << NEBULA_ITEM_FAR_NEAR_SHIFT;
    }

    // A black hole's core and range (BlackHole): their indirect textures read the "Indirect" copy of the frame, which the
    // raster warps about the hole. The traced picture bends the rays about the core itself (rt_apply.hlsl rt_lens) and
    // leaves the core out of the raster, so in the traced look they read the file's own images and ask for no copy.
    inline bool blackHoleReadsFrame(u32 look) {
        return look < cTraced;
    }

    // Sprites take the light of the place in the traced look (ParticleLighting). The others draw them as painted: with it the white spray over Gusty
    // Garden's fountain stood grey in the enhanced look.
    inline bool lightsSprites(u32 look) {
        return look == cTraced;
    }
}  // namespace LookChoices
