// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// What a first start chose for the player by itself, told to the player once (P-364): an Intel Mac drawing with its
// integrated graphics draws the scene at the display's size in points and enlarges it with FSR 1
// (RendererMtl::choose_first_start_scale). The renderer marks the choice; the host tells it on the first frame after it
// whose picture is on the screen, and never again. The choice is made only when no settings file exists, so a later
// start has none to tell.
#pragma once

#include <atomic>

namespace galaxy {

class FirstStartNote {
public:
    // The renderer, as it writes the choice (any thread).
    void chosen() noexcept { chosen_.store(true, std::memory_order_release); }
    // The host, each frame (one thread): true once, on the first frame with a picture shown after the choice.
    [[nodiscard]] bool tell(bool picture_shown) noexcept {
        if (told_ || !picture_shown || !chosen_.load(std::memory_order_acquire)) {
            return false;
        }
        told_ = true;
        return true;
    }

private:
    std::atomic<bool> chosen_{false};
    bool told_ = false;
};

// The process's.
inline FirstStartNote g_first_start_note;

}  // namespace galaxy
