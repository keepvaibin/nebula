#include "Game/Sound/SoundLoss.hpp"
#include "Game/System/NebulaAtomic.hpp"
#include <nebula_module.h>

namespace {
    const char* const cWhat[SoundLoss::LOSS_KINDS] = {
        "a call or a loop of a Me phrase",
        "a track of a Me phrase",
        "a call or a loop of a sequence",
    };

    NebulaAtomic< unsigned int > sPlace[SoundLoss::LOSS_KINDS];
    NebulaAtomic< bool > sLost[SoundLoss::LOSS_KINDS];
    // The game thread's.
    bool sSaid[SoundLoss::LOSS_KINDS];
}  // namespace

void SoundLoss::noRoom(Kind kind, unsigned int place) {
    if (sLost[kind]) {
        return;
    }
    sPlace[kind] = place;
    sLost[kind] = true;
}

void SoundLoss::report() {
    for (int i = 0; i < LOSS_KINDS; i++) {
        if (sLost[i] && !sSaid[i]) {
            sSaid[i] = true;
            nebula_log("audio: no room for %s (at %#x of its program): notes are missing from it\n", cWhat[i],
                       static_cast< unsigned int >(sPlace[i]));
        }
    }
}
