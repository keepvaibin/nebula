#pragma once

// LumaCore's `save.session` service (docs/modding/reference/services/save.md): a save kept in memory only, for a mod's
// game. While one is on, nothing the game saves reaches Nebula.sav. Game thread.

namespace luma {
    namespace save {
        // True exactly while the save in the game's memory is a session's: what the game holds and writes now is not the
        // player's. A function that changes progress may then do so without the player's save being at stake.
        bool sessionOn();
    }  // namespace save
}  // namespace luma
