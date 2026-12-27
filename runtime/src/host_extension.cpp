// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
#include "galaxy/host_extension.h"
#include "galaxy/path_text.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdio>
#include <cctype>
#include <cstring>
#include <string>
#include <string_view>
#include <vector>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include "galaxy/windows_paths.h"
#else
#include <dlfcn.h>
#endif

namespace galaxy::extensions {
namespace {

constexpr std::size_t kMostExtensions = 8u;

// Written by attach before any other thread starts, then only read. Each entry is the extension's structure as far as it
// gave one; the rest zero (absent).
std::array<NebulaHostExtension, kMostExtensions> g_extensions{};
std::size_t g_count = 0u;
std::uint32_t g_flags = 0u;
bool g_controls = false;
bool g_devices = false;
bool g_pictures = false;
bool g_sound = false;
bool g_motor = false;              // an extension takes the motor (NEBULA_EXT_CONTROLS_PAD and `motor`)
std::uint8_t g_motor_given = 0u;   // the strength it was last given
std::uint32_t g_vram_budget_mb = 0u;
std::uint32_t g_disc_read_delay_us = 0u;
std::uint32_t g_read_ahead_delay_steps = 0u;
// The ends of the names an extension makes unreadable (NebulaHostExtension.unreadable_files), in small letters; set while
// extensions attach, before any read, then only read.
std::vector<std::string> g_unreadable;
std::uint32_t g_save_write_delay_us = 0u;
std::uint32_t g_worker_threads = 0u;
std::uint32_t g_state_budget_mb = 0u;
std::uint32_t g_device_rebuild_delay_ms = 0u;
std::uint32_t g_run_all = 0u;
bool g_wide_scene = false;
std::string g_xr_runtime;

void* load_library(const std::filesystem::path& file, std::string& error) {
#if defined(_WIN32)
    // Its own folder first for what it loads, as a mod plugin's; a path of any length (library_path).
    HMODULE library = LoadLibraryExW(::galaxy::windows::library_path(file.wstring()).c_str(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
    if (library == nullptr) {
        error = "it did not load (error " + std::to_string(GetLastError()) + ")";
    }
    return library;
#else
    void* library = dlopen(file.c_str(), RTLD_NOW | RTLD_LOCAL);
    if (library == nullptr) {
        const char* why = dlerror();
        error = why != nullptr ? why : "it did not load";
    }
    return library;
#endif
}

NebulaExtensionAttach find_attach(void* library) {
#if defined(_WIN32)
    return reinterpret_cast<NebulaExtensionAttach>(
        reinterpret_cast<void*>(GetProcAddress(static_cast<HMODULE>(library), "nebula_extension_attach")));
#else
    return reinterpret_cast<NebulaExtensionAttach>(dlsym(library, "nebula_extension_attach"));
#endif
}

}  // namespace

bool attach(std::span<const std::filesystem::path> files, const NebulaHostForExtension& host, std::string& error) {
    for (const std::filesystem::path& file : files) {
        const std::string name = galaxy::path_text(file.filename());
        if (g_count == kMostExtensions) {
            error = name + ": more than " + std::to_string(kMostExtensions) + " extensions";
            return false;
        }
        std::string why;
        void* const library = load_library(file, why);
        if (library == nullptr) {
            error = name + ": " + why;
            return false;
        }
        const NebulaExtensionAttach attach_one = find_attach(library);
        if (attach_one == nullptr) {
            error = name + ": no nebula_extension_attach";
            return false;
        }
        const NebulaHostExtension* const given = attach_one(&host);
        if (given == nullptr) {
            error = name + ": it declined";
            return false;
        }
        if (given->version == 0u || given->version > NEBULA_HOST_EXTENSION_VERSION ||
            given->size < offsetof(NebulaHostExtension, flags) + sizeof(given->flags)) {
            error = name + ": an extension version this host does not know";
            return false;
        }
        NebulaHostExtension kept{};
        std::memcpy(&kept, given, std::min<std::size_t>(given->size, sizeof(kept)));
        // Its LumaCore providers: "test." services only, each whole (services/registry.md 14).
        if (kept.luma_provider_count != 0u && kept.luma_providers == nullptr) {
            error = name + ": it lists " + std::to_string(kept.luma_provider_count) + " LumaCore services and gives none";
            return false;
        }
        for (std::uint32_t i = 0; i < kept.luma_provider_count; ++i) {
            const LumaServiceProvider* const provider = kept.luma_providers[i];
            if (provider == nullptr || provider->name == nullptr || std::strncmp(provider->name, "test.", 5) != 0) {
                error = name + ": it provides the LumaCore service \"" +
                        std::string(provider != nullptr && provider->name != nullptr ? provider->name : "(none)") +
                        "\"; an extension provides only services named test.*";
                return false;
            }
        }
        g_extensions[g_count++] = kept;
        g_flags |= kept.flags;
        g_controls = g_controls || kept.controls != nullptr;
        g_devices = g_devices || kept.devices != nullptr;
        g_pictures = g_pictures || kept.picture_path != nullptr;
        g_sound = g_sound || kept.sound != nullptr;
        g_motor = g_motor || ((kept.flags & NEBULA_EXT_CONTROLS_PAD) != 0u && kept.motor != nullptr);
        if (kept.vram_budget_mb != 0u && (g_vram_budget_mb == 0u || kept.vram_budget_mb < g_vram_budget_mb)) {
            g_vram_budget_mb = kept.vram_budget_mb;
        }
        g_disc_read_delay_us = std::max(g_disc_read_delay_us, kept.disc_read_delay_us);
        g_read_ahead_delay_steps = std::max(g_read_ahead_delay_steps, kept.read_ahead_delay_steps);
        if (kept.unreadable_files != nullptr) {  // zero when the extension's struct ends before it
            std::string_view list(kept.unreadable_files);
            while (!list.empty()) {
                const std::size_t cut = list.find(';');
                std::string end(list.substr(0, cut));
                std::transform(end.begin(), end.end(), end.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
                if (!end.empty()) g_unreadable.push_back(std::move(end));
                list = cut == std::string_view::npos ? std::string_view{} : list.substr(cut + 1u);
            }
        }
        g_save_write_delay_us = std::max(g_save_write_delay_us, kept.save_write_delay_us);
        if (kept.worker_threads != 0u && (g_worker_threads == 0u || kept.worker_threads < g_worker_threads)) {
            g_worker_threads = kept.worker_threads;
        }
        if (kept.state_budget_mb != 0u && (g_state_budget_mb == 0u || kept.state_budget_mb < g_state_budget_mb)) {
            g_state_budget_mb = kept.state_budget_mb;
        }
        g_device_rebuild_delay_ms = std::max(g_device_rebuild_delay_ms, kept.device_rebuild_delay_ms);
        g_run_all = g_run_all != 0u || kept.run_all != 0u ? 1u : 0u;
        g_wide_scene = g_wide_scene || kept.wide_scene != 0u;
        if (g_xr_runtime.empty() && kept.xr_runtime != nullptr) g_xr_runtime = kept.xr_runtime;
    }
    return true;
}

void luma_providers(void (*give)(const LumaServiceProvider* provider, void* user), void* user) noexcept {
    for (std::size_t i = 0; i < g_count; ++i) {
        for (std::uint32_t k = 0; k < g_extensions[i].luma_provider_count; ++k) {
            give(g_extensions[i].luma_providers[k], user);
        }
    }
}

std::uint64_t vram_budget_bytes() noexcept {
    return std::uint64_t{g_vram_budget_mb} << 20u;
}

std::uint32_t disc_read_delay_us() noexcept {
    return g_disc_read_delay_us;
}

std::uint32_t read_ahead_delay_steps() noexcept {
    return g_read_ahead_delay_steps;
}

bool wide_scene() noexcept {
    return g_wide_scene;
}

const char* xr_runtime() noexcept {
    return g_xr_runtime.c_str();
}

bool unreadable(const char* name) noexcept {
    if (g_unreadable.empty() || name == nullptr) return false;
    const std::size_t length = std::strlen(name);
    for (const std::string& end : g_unreadable) {
        if (end.size() > length) continue;
        bool same = true;
        for (std::size_t i = 0; i < end.size() && same; ++i) {
            same = static_cast<char>(std::tolower(static_cast<unsigned char>(name[length - end.size() + i]))) == end[i];
        }
        if (same) return true;
    }
    return false;
}

std::uint32_t save_write_delay_us() noexcept {
    return g_save_write_delay_us;
}

std::uint64_t state_budget_bytes() noexcept {
    return std::uint64_t{g_state_budget_mb} << 20u;
}

std::uint32_t worker_threads() noexcept {
    return g_worker_threads;
}

std::uint32_t run_all() noexcept {
    return g_run_all;
}

std::uint32_t device_rebuild_delay_ms() noexcept {
    return g_device_rebuild_delay_ms;
}

void log_line(const char* tag, const char* text) noexcept {
    bool any = false;
    for (std::size_t i = 0; i < g_count; ++i) {
        any = any || g_extensions[i].log_line != nullptr;
    }
    if (!any) {
        return;
    }
    // Given as it is: a line of any length reaches the extension whole.
    for (std::size_t i = 0; i < g_count; ++i) {
        if (g_extensions[i].log_line != nullptr) {
            g_extensions[i].log_line(g_extensions[i].user, tag != nullptr ? tag : "", text != nullptr ? text : "");
        }
    }
}

const void* service(const char* name, std::uint32_t major, std::uint32_t minor) noexcept {
    if (name == nullptr) {
        return nullptr;
    }
    for (std::size_t i = 0; i < g_count; ++i) {
        if (g_extensions[i].service != nullptr) {
            if (const void* const table = g_extensions[i].service(g_extensions[i].user, name, major, minor)) {
                return table;
            }
        }
    }
    return nullptr;
}

std::uint32_t flags() noexcept {
    return g_flags;
}

bool attached() noexcept {
    return g_count != 0u;
}

bool takes_achievements() noexcept {
    for (std::size_t i = 0; i < g_count; ++i) {
        if (g_extensions[i].on_achievement_unlocked != nullptr || g_extensions[i].on_achievements_catalog != nullptr) {
            return true;
        }
    }
    return false;
}

void achievement_unlocked(const char* event_json) noexcept {
    for (std::size_t i = 0; i < g_count; ++i) {
        if (g_extensions[i].on_achievement_unlocked != nullptr) {
            g_extensions[i].on_achievement_unlocked(g_extensions[i].user, event_json);
        }
    }
}

void achievements_catalog(const char* catalog_json) noexcept {
    for (std::size_t i = 0; i < g_count; ++i) {
        if (g_extensions[i].on_achievements_catalog != nullptr) {
            g_extensions[i].on_achievements_catalog(g_extensions[i].user, catalog_json);
        }
    }
}

void frame(const NebulaExtensionFrame& frame) noexcept {
    for (std::size_t i = 0; i < g_count; ++i) {
        if (g_extensions[i].frame != nullptr) {
            g_extensions[i].frame(g_extensions[i].user, &frame);
        }
    }
}

void motor(std::uint8_t strength) noexcept {
    if (!g_motor || strength == g_motor_given) {
        return;
    }
    g_motor_given = strength;
    for (std::size_t i = 0; i < g_count; ++i) {
        if ((g_extensions[i].flags & NEBULA_EXT_CONTROLS_PAD) != 0u && g_extensions[i].motor != nullptr) {
            g_extensions[i].motor(g_extensions[i].user, strength);
        }
    }
}

bool controls(const NebulaExtensionFrame& frame, NebulaExtensionControls& controls) noexcept {
    controls = {};
    if (!g_controls) {
        return false;
    }
    for (std::size_t i = 0; i < g_count; ++i) {
        if (g_extensions[i].controls == nullptr) {
            continue;
        }
        NebulaExtensionControls one{};
        g_extensions[i].controls(g_extensions[i].user, &frame, &one);
        controls.buttons |= one.buttons;
        controls.shake = static_cast<std::uint8_t>(controls.shake | (one.shake != 0u ? 1u : 0u));
        if (one.has_stick != 0u) {
            controls.has_stick = 1u;
            controls.stick_x = one.stick_x;
            controls.stick_y = one.stick_y;
        }
        if (one.has_pointer != 0u) {
            controls.has_pointer = 1u;
            controls.pointer_x = one.pointer_x;
            controls.pointer_y = one.pointer_y;
        }
        if (one.has_look != 0u) {
            controls.has_look = 1u;
            controls.look_x = one.look_x;
            controls.look_y = one.look_y;
        }
    }
    return true;
}

bool devices(const NebulaExtensionFrame& frame, NebulaExtensionDevices& devices) noexcept {
    devices = {};
    if (!g_devices) {
        return false;
    }
    for (std::size_t i = 0; i < g_count; ++i) {
        if (g_extensions[i].devices != nullptr && g_extensions[i].devices(g_extensions[i].user, &frame, &devices) != 0u) {
            return true;
        }
        devices = {};
    }
    return false;
}

void pad_motor(std::uint32_t number, std::uint8_t strength) noexcept {
    for (std::size_t i = 0; i < g_count; ++i) {
        if (g_extensions[i].devices != nullptr && g_extensions[i].pad_motor != nullptr) {
            g_extensions[i].pad_motor(g_extensions[i].user, number, strength);
        }
    }
}

bool keeps_pictures() noexcept {
    return g_pictures;
}

const char* picture_path(std::uint64_t game_frame, std::uint32_t kind) noexcept {
    const char* path = nullptr;
    for (std::size_t i = 0; i < g_count; ++i) {
        if (g_extensions[i].picture_path == nullptr) {
            continue;
        }
        // Each is asked (each counts the presents); the first that names a file has it.
        const char* const named = g_extensions[i].picture_path(g_extensions[i].user, game_frame, kind);
        if (path == nullptr) {
            path = named;
        }
    }
    return path;
}

std::uint32_t render_paths(std::uint64_t game_frame, std::uint32_t& new_groups) noexcept {
    new_groups = 0u;
    for (std::size_t i = 0; i < g_count; ++i) {
        if (g_extensions[i].render_paths == nullptr) {
            continue;
        }
        std::uint32_t groups = 0u;
        const std::uint32_t mode = g_extensions[i].render_paths(g_extensions[i].user, game_frame, &groups);
        if (mode != NEBULA_EXT_PATHS_DEFAULT && mode <= NEBULA_EXT_PATHS_NEW) {
            new_groups = mode == NEBULA_EXT_PATHS_OLD ? 0u : groups;
            return mode;
        }
    }
    return NEBULA_EXT_PATHS_DEFAULT;
}

bool hears_sound() noexcept {
    return g_sound;
}

void sound(const float* samples, std::uint32_t frames, std::uint32_t channels, std::uint32_t rate) noexcept {
    for (std::size_t i = 0; i < g_count; ++i) {
        if (g_extensions[i].sound != nullptr) {
            g_extensions[i].sound(g_extensions[i].user, samples, frames, channels, rate);
        }
    }
}

bool mods_changed() noexcept {
    bool changed = false;
    for (std::size_t i = 0; i < g_count; ++i) {
        if (g_extensions[i].mods_changed != nullptr && g_extensions[i].mods_changed(g_extensions[i].user) != 0u) {
            changed = true;
        }
    }
    return changed;
}

bool holds_menus() noexcept {
    for (std::size_t i = 0; i < g_count; ++i) {
        if (g_extensions[i].holds_menus != nullptr && g_extensions[i].holds_menus(g_extensions[i].user) != 0u) {
            return true;
        }
    }
    return false;
}

std::atomic<bool> g_ended{false};

void ending(bool again) noexcept {
    if (g_ended.exchange(true)) return;
    for (std::size_t i = 0; i < g_count; ++i) {
        if (g_extensions[i].ending != nullptr) g_extensions[i].ending(g_extensions[i].user, again ? 1u : 0u);
    }
}

}  // namespace galaxy::extensions
