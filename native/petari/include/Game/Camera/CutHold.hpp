#pragma once

// The steps of a camera cut that have no picture. A cutscene puts its figures in place in the step it asks for its camera,
// and the camera takes the event at the start of the next step (SceneExecutor moves the camera first): the asking step's
// picture would be of figures placed for one view, seen from another. The cut's own step has its view from where the
// camera's target stood before the cutscene's first step moved it: Major Burrows' appearance began 65 degrees off. The
// console showed neither: MR::overlayWithPreviousScreen and every blend of 0 steps held the picture before them on the
// screen for 2 to 4 steps. Here these two steps have no picture of their own, and the one before them stays.
// A picture is never held back from a player who steers Mario (a camera area without a blend, a reset): the console froze
// play there. Nor while a mod's camera is what the screen shows: the game's cuts are not on it.
// Header only (native/tests/cut_hold_tests.cpp).
namespace CutHold {
    struct Step {
        bool asked;       // MR::overlayWithPreviousScreen in this step
        bool moved;       // the camera moved in this step (a paused scene's does not)
        bool took;        // and took its view without blending in it
        bool tookBefore;  // as it did in the step it moved before this one
        bool owes;        // what was asked since then makes the camera take its next view without blending
        bool covered;     // an overlay asked for in an earlier step still covers this one
        bool steered;     // the player has had Mario for longer than a cutscene's end takes (cMostInRow steps)
        bool modsView;    // the screen shows a mod's camera, not the game's
    };

    // The most steps in a row that have no picture: an overlay's own step, one that ends its camera and asks for the next
    // (the grand star's return), and that one's cut.
    const int cMostInRow = 3;

    // Whether the step has no picture of its own, after `inRow` steps before it that had none. A camera cut every step (one
    // held to its target) shows every picture but its first; under an overlay each cut is on the way to the cutscene's own.
    inline bool holds(const Step& rStep, int inRow) {
        const bool cuts = rStep.took ? !rStep.tookBefore || rStep.covered : rStep.owes;
        const bool cutscenes = rStep.covered || !rStep.steered;
        return !rStep.modsView && inRow < cMostInRow && (rStep.asked || (rStep.moved && cuts && cutscenes));
    }
}  // namespace CutHold
