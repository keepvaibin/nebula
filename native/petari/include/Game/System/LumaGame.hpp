#pragma once

// LumaCore's `game` service (luma_game.h): a comet dome's schedule, a comet mission's time limit and the player's
// constants, set by name for the session.

#include <luma_service_provider.h>

namespace luma {
    namespace game {
        // The service's provider, registered by luma::services::provideOwn.
        const LumaServiceProvider* provider();
    }
}
