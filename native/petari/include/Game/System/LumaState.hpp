#pragma once

// LumaCore's `state` service (docs/modding/reference/services/state.md): the mods' handles on save states of the running
// stage (NebulaState). The harness facts state.capture and state.restore.

#include <luma_service_provider.h>

namespace luma {
    namespace state {
        // GameSystem::frameLoop, before the frame begins: the captures and restores asked for. One load when none waits.
        void frameBoundary();
        // The service's provider, registered by luma::services::provideOwn.
        const LumaServiceProvider* provider();
    }  // namespace state
}  // namespace luma
