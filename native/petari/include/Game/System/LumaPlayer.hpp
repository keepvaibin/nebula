#pragma once

// LumaCore's `player` service: extra players, each a MarioActor of the game's own beside the
// scene's player, driven by the second controller or by nothing.

#include <nebula_types.h>

#include <luma_service_provider.h>

class MarioActor;
class NameObj;
class PlayerInput;

namespace luma {
    namespace player {
        // svc.state (LumaState.cpp): the extra players now, and the number of the newest make; before a restore end those made
        // since (a removed player's actor stands again for a later make, so the actor alone does not say which); after it
        // end again those removed since.
        void stateMark(void** pActors, u32* pCount, u64* pMade);
        void stateRewinding(u64 made);
        void stateRewound(void* const* pActors, u32 count);
        // NebulaArena::destroy, before its memory goes: extra players in [pStart, pEnd) are forgotten (their scene
        // went), and the second controller is the co-star's again. One load while no extra player stands.
        void released(const void* pStart, const void* pEnd);
        // The extra players standing, in no order (index below count()).
        u32 count();
        MarioActor* at(u32 index);
        // The extra player an object holds (a ride, a launch star, a pipe); null: none.
        MarioActor* heldBy(const NameObj* pObj);
        // A controller number from here on is one a mod fills (set_input); null: none.
        const s32 cVirtualChannel = 16;
        PlayerInput* virtualInput(s32 channel);
        // PlayerInputs::update, once a frame: the mods' controllers take their state. One load while none does.
        void updateInputs();
        // NebulaMods::stageFrame, before the objects move: players touch as set_pvp says. One load while no mod asks.
        void stageFrame();
        // The service's provider, registered by luma::services::provideOwn.
        const LumaServiceProvider* provider();
    }
}
