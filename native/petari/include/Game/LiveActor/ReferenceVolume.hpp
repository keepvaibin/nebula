#pragma once

#include <math.h>
#include <nebula_game_api.h>
#include <nebula_types.h>
#include <nebula_view_policy.h>

/// @brief The size of the one view volume the game's rules ask "is it seen" of (G5, FRAME-MODEL 2.18): as wide as the
/// widest picture offered and as tall as the tallest, each as CameraContext::getRenderFovy draws it (nebula_view::viewFit:
/// from 16:9 to about 25.9:9 the view keeps its height and widens; below 16:9 it keeps 16:9's width and grows taller; above
/// 25.9:9 it keeps that shape's width and grows shorter). Its numbers are the offered shapes, one place
/// (nebula_game_api.h), never the window's: a screen added later widens no rule unless that range does.
namespace ReferenceVolume {
    const f32 cWidestAspect = static_cast< f32 >(NEBULA_DISPLAY_WIDEST_ASPECT);
    const f32 cNarrowestAspect = static_cast< f32 >(NEBULA_DISPLAY_NARROWEST_ASPECT);
    // The one shape the camera's wall ball is sized from on every screen (CameraViewInterpolator::calcBinder): 16:9 at the
    // camera's own field of view, the near plane the ball was sized from on a 16:9 screen, so where the camera stands is
    // the same on every screen and on 16:9 as before (P-256). A wider or taller picture's near plane is kept out of walls by
    // the renderer's own near plane.
    const f32 cWallBallAspect = 16.0f / 9.0f;

    // The tangents of the half angles of the picture of `aspect` (width / height) drawn with the camera's vertical field
    // of view `fovyDegrees`.
    inline void pictureTangents(f32 fovyDegrees, f32 aspect, f32* pAcross, f32* pUp) {
        const f32 up = tanf(fovyDegrees * (3.14159265358979f / 360.0f)) * static_cast< f32 >(nebula_view::viewFit(aspect));
        *pAcross = aspect * up;
        *pUp = up;
    }

    // The reference volume's: the widest picture's across (it grows with the aspect) and the tallest's up (it grows as
    // the aspect falls below 16:9).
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
