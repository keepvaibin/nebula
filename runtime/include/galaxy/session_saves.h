// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
#pragma once

// A mod's session save (save.session, docs/modding/reference/services/save.md): where the game's save requests go while
// one is on. Nothing here opens a file, so the player's Nebula.sav stays as it was whenever the process ends. The host
// calls it from the game thread, at the request, before a request is queued for the disk.

#include "memory_saves.h"

#include <atomic>
#include <cstdint>
#include <string_view>

namespace galaxy {

class SessionSaves {
public:
    // NEBULA_SAVE_SESSION_OFF, _MEMORY or _RESTORING. A change to _MEMORY starts from no files.
    void set_mode(std::uint32_t mode) noexcept {
        if (mode == NEBULA_SAVE_SESSION_MEMORY && mode_.load() != NEBULA_SAVE_SESSION_MEMORY) files_.clear();
        if (mode == NEBULA_SAVE_SESSION_OFF) files_.clear();
        mode_.store(mode);
    }

    [[nodiscard]] std::uint32_t mode() const noexcept { return mode_.load(); }

    // True: answered here, with the result in `result`. False: the request is the disk's.
    // A mod's own file across saves (save.global, "luma/<id>.bin") is no part of the game's save and stays on the disk.
    // While the session is restored the game reads the player's file again and may write none.
    [[nodiscard]] bool take(int op, std::string_view name, void* buffer, std::uint32_t size, std::uint32_t* length,
                            std::int32_t* result) noexcept {
        const std::uint32_t mode = mode_.load();
        if (mode == NEBULA_SAVE_SESSION_OFF) return false;
        if (name.starts_with("luma/") && !name.starts_with("luma/replaced/")) return false;
        if (mode == NEBULA_SAVE_SESSION_RESTORING) {
            if (op == NEBULA_SAVE_READ) return false;
            *result = NEBULA_SAVE_FAILED;
            return true;
        }
        *result = files_.request(op, name, buffer, size, length);
        return true;
    }

private:
    std::atomic<std::uint32_t> mode_{NEBULA_SAVE_SESSION_OFF};
    MemorySaves files_;
};

}  // namespace galaxy
