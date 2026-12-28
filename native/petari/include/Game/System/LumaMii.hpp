#pragma once

// LumaCore's `mii` service (docs/modding/reference/services/mii.md): the library's Miis, heads on actors, faces as
// pictures. Game thread. No cost while no mod has a head or watches.

#include <luma_service_provider.h>

namespace luma {
    namespace mii {
        // GameSystem::update: blinks, heads whose actor went, the library's changes. One load while there is nothing.
        void frame();
        // GameScene::draw, with the game's own Mii heads: heads and faces that wait to be made (target passes).
        void prepare();
        // SceneExecutor's opaque list, with the game's own Mii heads: the mods' heads.
        void draw();
        // GameScene::drawMirror, between its opaque and translucent lists: the heads as the mirror's camera sees them.
        void drawMirror();
        // svc.state (LumaState.cpp): the newest handle so far; before a restore end what is newer; after it match the game to the table.
        u64 stateMark();
        void stateRewinding(u64 mark);
        // NebulaArena::destroy: the heads of actors in [pStart, pEnd) end.
        void released(const void* pStart, const void* pEnd);
        const LumaServiceProvider* provider();
    }  // namespace mii
}  // namespace luma
