#pragma once

// What a sound program asked for and did not get: a call, a loop or a track that found no room, so notes are missing from the
// sound. The cook's bounds and the game's own cover every path of every program, so any is a fault, and never a silent one:
// the first goes to the log (each phrase of 2.0.0 was silent, and nothing said so).
namespace SoundLoss {
    enum Kind { LOSS_ME_STACK, LOSS_ME_TRACK, LOSS_SEQ_STACK, LOSS_KINDS };

    // A sound thread: `place` is where in the program it was asked for.
    void noRoom(Kind kind, unsigned int place);
    // The game thread, each frame: a kind's first loss to the log.
    void report();
}  // namespace SoundLoss
