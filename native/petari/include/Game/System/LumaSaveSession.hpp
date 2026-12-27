#pragma once

// LumaCore's `save.session` service (docs/modding/reference/services/save.md): a save kept in memory only, for a mod's
// game. While one is on, nothing the game saves reaches Nebula.sav. Game thread.

#include <luma_service_provider.h>

namespace luma {
    namespace save {
        // True exactly while the save in the game's memory is a session's: what the game holds and writes now is not the
        // player's. A function that changes progress may then do so without the player's save being at stake.
        bool sessionOn();

        // The service's provider, registered by luma::services::provideOwn.
        const LumaServiceProvider* sessionProvider();

        // A session is wanted, on, or being left: nothing may write to the player's save beside the game itself
        // (the settings' save import, save.game's offer).
        bool sessionChanging();

        // GameSystemRestartProcess's half. A session is entered, changed and left by the application reset that reads the
        // save again. takeSessionReset: true once, when such a reset is wanted now. sessionReady: nothing is on its way
        // to the drive, so where saves go may change. applySession: changes it, right before the save is read again.
        // sessionRead: the save has been read.
        bool takeSessionReset();
        bool sessionReady();
        void applySession();
        void sessionRead();
    }  // namespace save
}  // namespace luma
