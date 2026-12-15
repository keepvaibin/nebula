/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once

/* What the game draws and how its picture fits the screen on a computer (W4 Pillar 3): the pure rules, one place, so the
   game's code and native/tests/view_policy_tests.cpp hold the same numbers.

   What runs stays the console's: the run volume (ClippingJudge) keeps the console's near clip, 500 units (100 in first
   person), and its far levels, so nothing runs that the levels did not expect. What is drawn is judged apart, by the
   draw volume: the camera's own near plane (MR::getNearZ) instead of 500, so a thing between the camera and 500 units
   (a coin by the lens, a wall the camera grazes) is drawn while the game holds it still, never cut away.

   A distance model (an actor's "<name>Low" archive) stands in only where the host allows it
   (NEBULA_OPTION_DISTANCE_MODELS): the far scenery governor on Auto at its last level, the console's picture. Off,
   and on Auto with room in the budget, every actor keeps its full model at every distance. */

#ifdef __cplusplus
namespace nebula_view {

    /* The run volume's near clip: the console's. */
    constexpr float cRunNearClip = 500.0f;
    constexpr float cRunNearClipSubjective = 100.0f;

    /* The draw volume's near clip: the camera's near plane, at least one unit. */
    inline float drawNearClip(float cameraNearZ) {
        return cameraNearZ > 1.0f ? cameraNearZ : 1.0f;
    }

    /* Whether an actor shows its distance model: the host allows it and the view group says far, not near. */
    inline bool showsDistanceModel(unsigned option, bool viewFar, bool viewNear) {
        return option != 0u && viewFar && !viewNear;
    }

    /* A point mirrored through the plane n . p + d = 0 (n of unit length): where the mirror camera sees it, as the main
       camera sees its image. */
    inline void mirrorPoint(const float p[3], const float n[3], float d, float out[3]) {
        const float twice = 2.0f * (n[0] * p[0] + n[1] * p[1] + n[2] * p[2] + d);
        out[0] = p[0] - n[0] * twice;
        out[1] = p[1] - n[1] * twice;
        out[2] = p[2] - n[2] * twice;
    }

    /* The shape the game's pictures and layouts are composed for. */
    constexpr double cDesignAspect = 16.0 / 9.0;
    /* The game's screen units across a 16:9 picture (NebulaFrameClock::cWideScreenWidth); 456 lines down on every shape. */
    constexpr double cDesignScreenUnits = 832.0;

    /* How much taller than a 16:9 picture's view a picture of `aspect` (width / height) shows, the 3D and the 2D alike:
       1 at 16:9 and wider (the view widens, Hor+); narrower, the 16:9 width is kept and the view grows taller (Vert+).
       The camera's drawn field of view (CameraContext::getRenderFovy) and the layouts' canvas (NebulaDisplay::vertical_fit)
       take this one number, so a 2D display over a 3D place stays over it on every shape. */
    inline double verticalFit(double aspect) {
        return aspect < cDesignAspect ? cDesignAspect / aspect : 1.0;
    }

    /* The widest shape whose picture still widens (about 25.9:9): there the camera's own 45 degrees spans 100 degrees
       across, tan(50) / tan(22.5). 32:9 stretched toward its edges at the 111.6 degrees it spanned (E2E P1-11). */
    constexpr double cWidestKeptAspect = 2.8771477;

    /* How tall the 3D view of a picture of `aspect` is against 16:9's, the one rule the drawn field of view
       (DisplayShape::drawnFovy) and the rules' view volume (ReferenceVolume) share: verticalFit up to cWidestKeptAspect; a
       wider picture keeps that shape's width and loses height. Another field of view keeps its own width at that shape, so a
       zoom still zooms. The canvas keeps its height there (verticalFit), so past that shape the 3D is larger than at 16:9
       under the 2D, by 1 / viewFit about the picture's centre. */
    inline double viewFit(double aspect) {
        return aspect > cWidestKeptAspect ? cWidestKeptAspect / aspect : verticalFit(aspect);
    }

    /* The game's screen width (MR::getScreenWidth) for a picture of `aspect`: 832 units at 16:9 and in proportion to the
       aspect on every other shape, an even number, so a screen unit is as wide on every picture (456 lines tall). The host's
       galaxy::make_display_aspect gives the same number. */
    inline int screenWidthUnits(double aspect) {
        const double half = cDesignScreenUnits * (aspect / cDesignAspect) * 0.5;
        return 2 * static_cast< int >(half + 0.5);
    }

    /* The screen's margin (MR::getScreenMargin), anchored to its height past 16:9 (Hor+): 4.5% of the width up to 16:9,
       4.5% of 16:9's width at the screen's height on a wider one, so an ultrawide screen's margin stays a 16:9 screen's
       and the HUD keeps its place beside the picture's middle, not out at its far edges. */
    inline float screenMargin(float width, float height) {
        const float wide = height * (16.0f / 9.0f);
        return 0.045f * (width < wide ? width : wide);
    }

}  // namespace nebula_view
#endif
