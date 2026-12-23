#pragma once

// The settings' per-file save import (nebula_save_import.h): the host's read of a save, answered on the game thread
// once the game reads and writes no save.
namespace NebulaSaveImport {
    void update();  // GameSystem::update, once a frame: one load while nothing waits
    // A read is asked and the game's own save reads are not done: the start's preload, which the boot scene begins, or a
    // write under way. The settings menu must not hold the scene meanwhile, or neither ever ends (row SI1).
    bool waitsForSaveRead();
};  // namespace NebulaSaveImport
