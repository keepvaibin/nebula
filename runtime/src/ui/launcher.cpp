// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
#include "galaxy/ui/launcher.h"

#include "galaxy/render/host_window.h"
#include "galaxy/render/render_config.h"
#include "galaxy/ui/launcher_model.h"
#if defined(NEBULA_UPDATE_CHECK)
#include "galaxy/update.h"
#endif

#include <atomic>
#include <cstddef>
#include <exception>
#include <filesystem>
#include <iostream>
#include <mutex>
#include <string>

namespace galaxy::ui {
namespace {

// The runtime's key numbers (Windows virtual keys on every platform, virtual_keys.h).
constexpr std::uintptr_t kKeyBack = 0x08u;
constexpr std::uintptr_t kKeyReturn = 0x0Du;
constexpr std::uintptr_t kKeyEscape = 0x1Bu;
constexpr std::uintptr_t kKeySpace = 0x20u;
constexpr std::uintptr_t kKeyLeft = 0x25u;
constexpr std::uintptr_t kKeyUp = 0x26u;
constexpr std::uintptr_t kKeyRight = 0x27u;
constexpr std::uintptr_t kKeyDown = 0x28u;

constexpr std::size_t kVersionUnits = 64u;

LauncherModel s_model;
std::atomic<bool> s_enabled{false};
std::atomic<bool> s_opened{false};
std::mutex s_text_mutex;
std::u32string s_version;
std::u32string s_notes;
std::string s_release;  // the offered version as the update check has it

// The notice's Skip this version. The notice is closed already: a skip that cannot be kept only means it is asked again.
void skip_release() {
#if defined(NEBULA_UPDATE_CHECK)
    std::string release;
    {
        const std::lock_guard<std::mutex> lock(s_text_mutex);
        release = s_release;
    }
    if (galaxy::update::skip(release)) {
        std::cerr << "[update] Nebula " << release << " is skipped: a start offers only a newer version\n";
    } else {
        std::cerr << "[update] Nebula " << release
                  << " could not be kept as skipped: update-check.json is held by another program or cannot be written; the "
                     "next start offers it again\n";
    }
#endif
}

void apply(LauncherModel::Effect effect) {
    switch (effect) {
    case LauncherModel::Effect::OpenSettings: galaxy::render::host_window::open_native_settings(0u); break;
    case LauncherModel::Effect::SkipVersion: skip_release(); break;
    case LauncherModel::Effect::None: break;
    }
}

}  // namespace

void launcher_enable(bool on) noexcept {
    s_enabled.store(on, std::memory_order_relaxed);
}

void launcher_offer_benchmark(bool on) noexcept {
    const std::lock_guard<std::mutex> lock(s_model.mutex);
    s_model.benchmark = on;
}

bool launcher_open() noexcept {
    const bool opened = s_enabled.load(std::memory_order_relaxed) && !s_opened.exchange(true, std::memory_order_relaxed);
    if (opened) {
        s_model.open();
    }
    return opened;
}

bool launcher_open_notice() noexcept {
    return s_model.open_notice();
}

bool launcher_visible() noexcept {
    return s_model.visible.load(std::memory_order_acquire);
}

int launcher_view() noexcept {
    return s_model.view();
}

int launcher_poll() noexcept {
    return s_model.poll();
}

void launcher_point(unsigned answer) noexcept {
    s_model.point(answer);
}

void launcher_choose(unsigned answer) noexcept {
    apply(s_model.click(answer));
}

bool launcher_key(std::uintptr_t key, bool was_down, bool accept) noexcept {
    if (!s_model.visible.load(std::memory_order_acquire)) {
        return false;
    }
    LauncherAction action = LauncherAction::Ignore;
    if (accept) {
        action = LauncherAction::Accept;
    } else {
        switch (key) {
        case kKeyUp: action = LauncherAction::Up; break;
        case kKeyDown: action = LauncherAction::Down; break;
        case kKeyLeft: action = LauncherAction::Previous; break;
        case kKeyRight: action = LauncherAction::Next; break;
        case kKeyReturn:
        case kKeySpace: action = LauncherAction::Accept; break;
        case kKeyEscape:
        case kKeyBack: action = LauncherAction::Back; break;
        default: break;
        }
    }
    apply(s_model.key(action, was_down));
    return true;
}

void launcher_offer_update(std::string_view version, std::string_view notes, bool installs) {
    {
        const std::lock_guard<std::mutex> lock(s_text_mutex);
        s_release = version;
        s_version = notice_code_points(version, kVersionUnits, 1u);
        s_notes = notice_code_points(notice_notes(notes, kNotesUnits, kNotesLines), kNotesUnits, kNotesLines);
    }
    s_model.offer_notice(installs);
}

unsigned launcher_text(unsigned which, unsigned index) noexcept {
    const std::lock_guard<std::mutex> lock(s_text_mutex);
    const std::u32string& text = which == 0u ? s_version : s_notes;
    return index < text.size() ? text[index] : 0u;
}

}  // namespace galaxy::ui
