#pragma once

// The scene's shared pools of actors (coins, star pieces, air and big bubbles, pressure bullets) are made at load
// (P-247). Every take asks its pool to grow; at the start of the next step (GameScene::update, before the step's play)
// each asked pool that has no dead member left makes one, so the step that takes a member makes none. A pool emptied
// within one step still makes the member it is asked for then, one at a time.
namespace ScenePools {
    // Makes one member of pPool if it has no dead member (or, for coins, fewer than its hosts declared).
    typedef void (*Grow)(void* pPool);

    void ask(void* pPool, Grow pGrow);
    // Grows nothing before the scene starts (its load reserves and starts its pools itself).
    void growAsked();
    void start();
    void clear();
};  // namespace ScenePools
