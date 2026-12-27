#pragma once

// LumaCore's `achievements` service (docs/modding/reference/services/achievements.md). Game thread.

#include <luma_service_provider.h>

namespace luma {
    namespace achievements {
        // No achievement of the game's unlocks and nothing is counted toward one: a mod holds them (hold_vanilla), or a
        // session save is on (save.session).
        bool held();

        const LumaServiceProvider* provider();
    }  // namespace achievements
}  // namespace luma
