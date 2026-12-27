// SPDX-License-Identifier: GPL-3.0-only
// A camera cut's steps (Game/Camera/CutHold.hpp): a cutscene that places its figures and asks for its camera in one step
// shows no picture of that step nor of the camera's first view; a camera cut every step, a paused scene and an overlay
// asked for every step never stop the picture. Nor does any cut while the player steers Mario or a mod's camera is shown.
#include "Game/Camera/CutHold.hpp"

#include <stdio.h>

namespace {
    int sFailures;

    void expect(bool ok, const char* pWhat) {
        if (!ok) {
            printf("FAIL %s\n", pWhat);
            sFailures++;
        }
    }

    // The steps' pictures as a word: '.' its own picture, 'h' the one before it stays.
    void run(const CutHold::Step* pSteps, int count, char* pOut) {
        int inRow = 0;
        for (int i = 0; i < count; i++) {
            const bool holds = CutHold::holds(pSteps[i], inRow);
            inRow = holds ? inRow + 1 : 0;
            pOut[i] = holds ? 'h' : '.';
        }
        pOut[count] = '\0';
    }

    void expectRun(const CutHold::Step* pSteps, int count, const char* pWant, const char* pWhat) {
        char got[64];
        run(pSteps, count, got);
        for (int i = 0; i <= count; i++) {
            if (got[i] != pWant[i]) {
                printf("  %s: %s, not %s\n", pWhat, got, pWant);
                expect(false, pWhat);
                return;
            }
        }
    }
}  // namespace

int main() {
    //                                asked  moved  took   before owes   covered steered modsView
    const CutHold::Step plain = {false, true, false, false, false, false, false, false};
    const CutHold::Step after = {false, true, false, true, false, false, false, false};
    const CutHold::Step asks = {false, true, false, false, true, false, false, false};  // a cutscene's camera asked for, 0 blend steps
    const CutHold::Step cuts = {false, true, true, false, false, false, false, false};  // the camera takes it
    const CutHold::Step first = {false, true, true, false, true, false, false, false};  // a camera held to its target: cut and owed every step
    const CutHold::Step forced = {false, true, true, true, true, false, false, false};
    const CutHold::Step last = {false, true, true, true, false, false, false, false};
    const CutHold::Step overlay = {true, true, false, false, false, false, false, false};  // MR::overlayWithPreviousScreen alone
    const CutHold::Step both = {true, true, false, false, true, false, false, false};
    const CutHold::Step cutsCovered = {false, true, true, true, false, true, false, false};
    const CutHold::Step cutsAndAsks = {false, true, true, false, true, true, false, false};  // the view between two cutscene cameras
    const CutHold::Step paused = {false, false, false, false, true, false, false, false};

    // Major Burrows: figures placed and the camera asked for in the second step, its cut in the third, whose view is of where
    // he stood before the second.
    const CutHold::Step burrows[] = {plain, asks, cuts, after, plain};
    expectRun(burrows, 5, ".hh..", "the asking step and the cut's have no picture, the one after has");
    // Dino Piranha: the overlay and the camera in one step.
    const CutHold::Step dino[] = {plain, both, cuts, after, plain};
    expectRun(dino, 5, ".hh..", "an overlay with its camera holds the same two");
    // The overlay a step before its camera.
    const CutHold::Step late[] = {plain, overlay, asks, cuts, after, plain};
    expectRun(late, 6, ".hhh..", "an overlay a step before its camera holds until after the cut");
    // The grand star's return: its camera ended with the overlay, the result's asked for in the step the game's view shows.
    const CutHold::Step grand[] = {plain, both, cutsAndAsks, cutsCovered, after, plain};
    expectRun(grand, 6, ".hhh..", "the view between two cutscene cameras has no picture");
    // A camera cut in every step shows every picture but the asking one and its first.
    const CutHold::Step held[] = {plain, asks, first, forced, forced, last, after};
    expectRun(held, 7, ".hh....", "a camera cut every step keeps its pictures");
    // The pause menu opened in the asking step: the owed cut waits with the scene, the menu's pictures show.
    const CutHold::Step menu[] = {plain, asks, paused, paused, paused, cuts, after};
    expectRun(menu, 7, ".h...h.", "a paused scene never stops the picture");
    // The player steers Mario: a camera area without a blend and a camera reset cut with every picture shown.
    const CutHold::Step freeAsks = {false, true, false, false, true, false, true, false};
    const CutHold::Step freeCuts = {false, true, true, false, false, false, true, false};
    const CutHold::Step area[] = {plain, freeAsks, freeCuts, after, plain};
    expectRun(area, 5, ".....", "a camera's cut in play never stops the picture");
    // An overlay asked for in that step begins a cutscene all the same, and holds until after its cut.
    const CutHold::Step freeOverlay = {true, true, false, false, true, false, true, false};
    const CutHold::Step freeCovered = {false, true, true, false, false, true, true, false};
    const CutHold::Step begins[] = {plain, freeOverlay, freeCovered, after, plain};
    expectRun(begins, 5, ".hh..", "a cutscene that begins in play holds its two steps");
    // A mod's camera on the screen: the game's own camera cuts below it.
    const CutHold::Step modAsks = {true, true, false, false, true, false, false, true};
    const CutHold::Step modCuts = {false, true, true, false, false, true, false, true};
    const CutHold::Step mods[] = {plain, modAsks, modCuts, modCuts, plain};
    expectRun(mods, 5, ".....", "a mod's camera never loses a picture to the game's cuts");
    // An overlay asked for in every step: three steps in a row at the most.
    const CutHold::Step always[] = {overlay, overlay, overlay, overlay, overlay, overlay, overlay};
    expectRun(always, 7, "hhh.hhh", "no more than three steps in a row");
    expect(CutHold::cMostInRow == 3, "three steps, what the console's overlay of two held");

    if (sFailures != 0) {
        printf("%d checks failed\n", sFailures);
        return 1;
    }
    printf("ok\n");
    return 0;
}
