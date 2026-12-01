// SPDX-License-Identifier: GPL-3.0-only
#pragma once

namespace galaxy::render {
// The parts of finish_settings_threads (native_settings.cpp).
void finish_settings_save(unsigned save_wait_ms) noexcept;
void finish_drop_worker() noexcept;
}  // namespace galaxy::render

namespace galaxy::ui {

// The settings menu's own threads as the game ends (host_main finish_and_exit): the settings still unsaved asked of the
// save's thread and waited for at most `save_wait_ms`, that thread joined (left to the process when the drive does not
// answer); the dropped files' worker and the benchmark results' reader joined (P-306).
void finish_settings_threads(unsigned save_wait_ms) noexcept;

}  // namespace galaxy::ui
