#pragma once

// LumaCore's `time` service (docs/modding/reference/services/time.md): the frame and world step counts, the real clocks, the
// world clock's rate, hold and step with the sound following, timers as events, and the mods' frame and step handlers.

#include <luma_service_provider.h>
#include <nebula_types.h>

namespace luma {
    namespace time {
        // GameSystem::frameLoop, right after the frame's wait: the world steps this frame runs (services/time.md 3, 4).
        // 1 while no mod has set a rate, a hold or steps: one load.
        u32 beginFrame();
        // GameSystem::updateSceneController: false when this frame holds the world (its first update runs no step).
        bool isStepAllowed();
        // GameSystem::frameLoop, before each extra world step (a rate above real time): false once this frame's steps
        // changed what the game is doing (it holds the scene, a scene change or reset is asked, a movie or the skip
        // began): the rest of the frame's steps are dropped, as the clock is suspended there (services/time.md 4).
        bool canStepAgain();
        // PlayerInputs and InputStick, each read: true in a frame the world clock gives no step because of a rate below
        // real time (not a hold, not the game's own hold): its presses are carried to the next step (J22-3). One load.
        bool isStepWithheld();
        // GameSystem::updateSceneController, right before the scene's update: counts the world step and runs the mods'
        // step handlers. `isSceneStart`: the scene's first step.
        void beginStep(bool isSceneStart);
        // The steps the scene's world has moved since the scene's first: beginStep's, less those its pause menu or the
        // galaxy map held (the frame list's world_steps).
        u32 worldSteps();
        // The rate the game's sound follows now, in thousandths (1000 real time; 0 the world's sound held). Any thread
        // (the sound engine's tick reads it on the audio clock's thread).
        u32 soundRate();
        // Game thread: some mod holds the world clock (services/time.md 4). One load.
        bool isWorldHeld();

        // LumaServices' frame start: before the events, the due timers' events are posted; after them, the frame
        // handlers run (services/registry.md 6.1, services/time.md 3 step 3).
        void framePost();
        void frameHandlers();

        // The Mods page reaches the clocks by mod id through the exports
        // luma_time_clock_of and luma_time_let_go (any thread; the page writes the mod log's Note Time.LetGo).

        // The service's provider, registered by luma::services::provideOwn.
        const LumaServiceProvider* provider();

        // The host's UTC clock (the module export luma_services_facts, before the first mod): nanoseconds since 1970 UTC.
        void setUtcClock(int64_t (*pUtcNs)());
    }
}
