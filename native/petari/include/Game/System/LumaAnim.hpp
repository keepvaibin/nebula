#pragma once

// LumaCore's `anim` service (docs/modding/how-tos/adding-animations.md): a clip of an actor's model, or of a mod's
// attached model, played as the game plays its own, from a frame, at a rate, once or looping; its frame read; marks
// and its end as events. The harness facts anim.play, anim.frame, anim.mark, anim.end.

#include <luma_service_provider.h>
#include <luma_services.h>

namespace luma {
    namespace anim {
        // GameSystem::update, right after the services' frame start: plays whose clip ended, was replaced or whose
        // actor died end; marks the clips passed last frame are given. One load while no mod has a play going.
        void frame();
        // svc.state (LumaState.cpp): the newest handle so far; before a restore end what is newer; after it match the game to the table.
        u64 stateMark();
        void stateRewinding(u64 mark);
        // NebulaArena::destroy, before its memory goes: plays on actors in [pStart, pEnd) end ("scene"), never touched
        // again. One load while no play is going.
        void released(const void* pStart, const void* pEnd);
        // The service's provider, registered by luma::services::provideOwn.
        const LumaServiceProvider* provider();
    }
}
