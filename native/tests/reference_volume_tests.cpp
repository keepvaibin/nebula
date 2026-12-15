// SPDX-License-Identifier: GPL-3.0-only
// The reference volume the rules' "seen" asks (G5, FRAME-MODEL 2.18): the picture of every offered shape, at every field
// of view, lies inside it, and it is no larger than the widest and the tallest of those pictures. The pictures are drawn
// as CameraContext::getRenderFovy draws them: from 16:9 up the height kept, below it 16:9's width kept.
#include "Game/LiveActor/ReferenceVolume.hpp"

#include <math.h>
#include <stdint.h>
#include <stdio.h>

namespace {
    int sFailures = 0;

    void expect(bool ok, const char* what) {
        if (!ok) {
            printf("FAILED: %s\n", what);
            sFailures++;
        }
    }

    uint32_t sSeed = 12345;

    // The offered shapes from the game's interface, not the volume's own constants: a narrower range there is refused.
    const f32 cWidest = static_cast< f32 >(NEBULA_DISPLAY_WIDEST_ASPECT);
    const f32 cNarrowest = static_cast< f32 >(NEBULA_DISPLAY_NARROWEST_ASPECT);

    f32 random01() {
        sSeed = sSeed * 1664525u + 1013904223u;
        return static_cast< f32 >(sSeed >> 8) / 16777216.0f;
    }

    // The picture's half tangents as the projection gives them: the render field of view (CameraContext::getRenderFovy's
    // arithmetic: the 16:9 picture's width kept below 16:9) and the aspect.
    void drawnTangents(f32 fovy, f32 aspect, double* pAcross, double* pUp) {
        double renderFovy = fovy;
        if (aspect < 16.0 / 9.0) {
            const double halfTan = tan(fovy * (0.5 * 3.14159265358979 / 180.0)) * (16.0 / 9.0) / aspect;
            renderFovy = 2.0 * atan(halfTan) * (180.0 / 3.14159265358979);
        }
        *pUp = tan(renderFovy * (3.14159265358979 / 360.0));
        *pAcross = aspect * *pUp;
    }

    void testInside() {
        u32 pictures = 0;
        u32 outside = 0;
        f32 mostAcross = 0.0f;
        f32 mostUp = 0.0f;
        for (int i = 0; i < 20000; i++) {
            const f32 fovy = 5.0f + 140.0f * random01();
            // The ends of the range too, and 16:9, where the drawing changes.
            const f32 pick = random01();
            const f32 aspect = pick < 0.05f   ? cWidest
                               : pick < 0.1f  ? cNarrowest
                               : pick < 0.15f ? 16.0f / 9.0f
                                              : cNarrowest + (cWidest - cNarrowest) * random01();
            f32 across = 0.0f;
            f32 up = 0.0f;
            ReferenceVolume::tangents(fovy, &across, &up);
            double drawnAcross = 0.0;
            double drawnUp = 0.0;
            drawnTangents(fovy, aspect, &drawnAcross, &drawnUp);
            pictures++;
            // A part in a hundred thousand: the float arithmetic against the double.
            if (drawnAcross > across * 1.00001 || drawnUp > up * 1.00001) {
                outside++;
                if (outside < 5) {
                    printf("  fov %f aspect %f: the picture's %f by %f is outside the reference %f by %f\n", fovy, aspect,
                           drawnAcross, drawnUp, across, up);
                }
            }
            if (fabs(fovy - 60.0f) < 0.5f) {
                const f32 a = static_cast< f32 >(drawnAcross / across);
                const f32 u = static_cast< f32 >(drawnUp / up);
                mostAcross = a > mostAcross ? a : mostAcross;
                mostUp = u > mostUp ? u : mostUp;
            }
        }
        printf("reference volume: %u pictures, %u outside it\n", pictures, outside);
        expect(outside == 0, "every offered shape's picture lies inside the reference volume");

        // No larger than it must be: the widest picture is as wide, the tallest as tall.
        for (int i = 0; i < 100; i++) {
            const f32 fovy = 5.0f + 140.0f * random01();
            f32 across = 0.0f;
            f32 up = 0.0f;
            ReferenceVolume::tangents(fovy, &across, &up);
            double wideAcross = 0.0;
            double wideUp = 0.0;
            double tallAcross = 0.0;
            double tallUp = 0.0;
            drawnTangents(fovy, cWidest, &wideAcross, &wideUp);
            drawnTangents(fovy, cNarrowest, &tallAcross, &tallUp);
            expect(fabs(wideAcross / across - 1.0) < 1e-4, "the reference is as wide as the widest picture, no wider");
            expect(fabs(tallUp / up - 1.0) < 1e-4, "the reference is as tall as the tallest picture, no taller");
        }
        expect(cWidest > 96.0f / 9.0f - 1e-4f && cNarrowest < 9.0f / 21.0f + 1e-4f,
               "the offered range is 9:21 to 96:9 (nebula_game_api.h)");
    }
}  // namespace

int main() {
    testInside();
    if (sFailures != 0) {
        printf("%d failed\n", sFailures);
        return 1;
    }
    printf("reference volume: ok\n");
    return 0;
}
