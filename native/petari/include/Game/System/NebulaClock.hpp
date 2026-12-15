#pragma once

#include "Game/System/NebulaHost.hpp"

// The host's steady clock: nanoseconds from an arbitrary start, never 0, so 0 can mean "never".
namespace NebulaClock {
    inline s64 nowNs() {
        return static_cast< s64 >(NebulaHost::clockNs());
    }
}  // namespace NebulaClock

