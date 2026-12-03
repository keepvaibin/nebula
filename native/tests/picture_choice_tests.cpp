// SPDX-License-Identifier: GPL-3.0-only
// The choices a step made from its one camera, made for every picture between two steps (G5.3, P-248): a surface hidden
// over a pair of steps is hidden in every picture between them (a camera direction between the two), and a pair with one
// end that shows it is drawn.
#include "Game/LiveActor/PictureChoice.hpp"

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

    uint32_t sSeed = 4242;

    f32 random01() {
        sSeed = sSeed * 1664525u + 1013904223u;
        return static_cast< f32 >(sSeed >> 8) / 16777216.0f;
    }

    void normalize(f32* v) {
        const f32 length = sqrtf(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
        v[0] /= length;
        v[1] /= length;
        v[2] /= length;
    }

    void randomDirection(f32* v) {
        do {
            v[0] = random01() * 2.0f - 1.0f;
            v[1] = random01() * 2.0f - 1.0f;
            v[2] = random01() * 2.0f - 1.0f;
        } while (v[0] * v[0] + v[1] * v[1] + v[2] * v[2] < 0.01f);
        normalize(v);
    }

    f32 dot(const f32* a, const f32* b) {
        return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
    }

    // The shark's limit (SkeletalFishBoss::calcAnim): cos 105 degrees.
    const f32 cCosLimit = cosf(1.8325958f);

    // Pairs of camera directions and the pictures between them (the direction blended and made whole again, as the
    // picture's camera is): a pair hidden is hidden in every picture; a pair with an end that shows the surface is drawn.
    void pairsCoverTheirPictures() {
        const f32 axis[3] = {0.0f, -1.0f, 0.0f};
        int hiddenPairs = 0;
        int shownPairs = 0;
        bool everyPictureHidden = true;
        bool oneEndShows = true;
        for (int pair = 0; pair < 200000; pair++) {
            f32 before[3];
            f32 now[3];
            randomDirection(before);
            // Mostly a step's turn of the camera; some far apart.
            if (pair % 4 == 0) {
                randomDirection(now);
            } else {
                f32 turn[3];
                randomDirection(turn);
                for (int i = 0; i < 3; i++) {
                    now[i] = before[i] + 0.2f * turn[i];
                }
                normalize(now);
            }
            if (dot(before, now) < -0.99f) {
                continue;  // opposite directions: no one picture between them
            }
            const bool hidden = PictureChoice::isHiddenOverPair(now, before, axis, cCosLimit);
            if (hidden) {
                hiddenPairs++;
                for (int k = 1; k < 16; k++) {
                    const f32 t = static_cast< f32 >(k) / 16.0f;
                    f32 picture[3];
                    for (int i = 0; i < 3; i++) {
                        picture[i] = before[i] + (now[i] - before[i]) * t;
                    }
                    normalize(picture);
                    if (!(dot(picture, axis) < cCosLimit)) {
                        everyPictureHidden = false;
                    }
                }
            } else if (dot(now, axis) < cCosLimit || dot(before, axis) < cCosLimit) {
                shownPairs++;
                if (dot(now, axis) >= cCosLimit || dot(before, axis) >= cCosLimit) {
                    continue;
                }
                oneEndShows = false;  // both ends hide it, yet the pair draws it
            }
        }
        expect(hiddenPairs > 1000 && shownPairs > 1000, "both kinds of pair are tried");
        expect(everyPictureHidden, "a pair hidden is hidden in every picture between its steps");
        expect(oneEndShows, "a pair is drawn only when one end shows it");
    }

    // The bubble's level: with the switch on the finest whatever its size on the screen; with it off the game's table.
    void bubbleLevels() {
        bool finest = true;
        for (f32 radius = -1.0f; radius < 2000.0f; radius += 0.5f) {
            finest = finest && PictureChoice::bubbleDivideLevel(true, radius) == 6;
        }
        expect(finest, "the switch on: the finest level at every size");
        expect(PictureChoice::bubbleDivideLevel(false, 60.0f) == 6 && PictureChoice::bubbleDivideLevel(false, 40.0f) == 5 &&
                   PictureChoice::bubbleDivideLevel(false, 20.0f) == 4 && PictureChoice::bubbleDivideLevel(false, 10.0f) == 3 &&
                   PictureChoice::bubbleDivideLevel(false, 5.0f) == 2 && PictureChoice::bubbleDivideLevel(false, 1.0f) == 1 &&
                   PictureChoice::bubbleDivideLevel(false, -1.0f) == 0,
               "the switch off: the game's levels by size");
    }

    // A boss part: with the switch on never hidden by the step's view; with it off as the game hid it.
    void partShown() {
        expect(!PictureChoice::isPartHiddenByStep(true, true) && !PictureChoice::isPartHiddenByStep(true, false),
               "the switch on: no part hidden by the step's view");
        expect(PictureChoice::isPartHiddenByStep(false, true) && !PictureChoice::isPartHiddenByStep(false, false),
               "the switch off: hidden outside the view, as before");
    }
}  // namespace

int main() {
    pairsCoverTheirPictures();
    bubbleLevels();
    partShown();
    if (sFailures != 0) {
        printf("%d failed\n", sFailures);
        return 1;
    }
    printf("picture choice tests passed\n");
    return 0;
}
