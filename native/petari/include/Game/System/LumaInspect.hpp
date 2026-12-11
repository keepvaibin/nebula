#pragma once

// LumaCore's `inspect` service (luma_inspect.h): what the game has loaded, read for tools, and two dev conveniences
// (start the scenario again, the Observatory's Grand Stars for the session).

#include <luma_service_provider.h>

namespace luma {
    namespace inspect {
        // The service's provider, registered by luma::services::provideOwn.
        const LumaServiceProvider* provider();
    }
}
