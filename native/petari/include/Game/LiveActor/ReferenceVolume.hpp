#pragma once

#include <math.h>
#include <nebula_game_api.h>
#include <nebula_types.h>

/// @brief The size of the one view volume the game's rules ask "is it seen" of (G5, FRAME-MODEL 2.18): as wide as the
/// widest picture offered and as tall as the tallest, each as CameraContext::getRenderFovy draws it (from 4:3 up the view
/// keeps its height and widens, below it keeps 4:3's width and grows taller). Its numbers are the offered shapes, one
/// place (nebula_game_api.h), never the window's: a screen added later widens no rule unless that range does.
namespace ReferenceVolume {
    const f32 cWidestAspect = static_cast< f32 >(NEBULA_DISPLAY_WIDEST_ASPECT);
    const f32 cNarrowestAspect = static_cast< f32 >(NEBULA_DISPLAY_NARROWEST_ASPECT);

    // The tangents of the half angles of the picture of `aspect` (width / height) drawn with the camera's vertical field
    // of view `fovyDegrees`.
    inline void pictureTangents(f32 fovyDegrees, f32 aspect, f32* pAcross, f32* pUp) {
        const f32 up = tanf(fovyDegrees * (3.14159265358979f / 360.0f));
        const f32 tall = aspect < 4.0f / 3.0f ? up * (4.0f / 3.0f) / aspect : up;
        *pAcross = aspect * tall;
        *pUp = tall;
    }

    // The reference volume's: the widest picture's across (it grows with the aspect) and the tallest's up (it grows as
    // the aspect falls below 4:3).
    inline void tangents(f32 fovyDegrees, f32* pAcross, f32* pUp) {
        f32 wideAcross = 0.0f;
        f32 wideUp = 0.0f;
        f32 tallAcross = 0.0f;
        f32 tallUp = 0.0f;
        pictureTangents(fovyDegrees, cWidestAspect, &wideAcross, &wideUp);
        pictureTangents(fovyDegrees, cNarrowestAspect, &tallAcross, &tallUp);
        *pAcross = wideAcross > tallAcross ? wideAcross : tallAcross;
        *pUp = wideUp > tallUp ? wideUp : tallUp;
    }
}  // namespace ReferenceVolume
