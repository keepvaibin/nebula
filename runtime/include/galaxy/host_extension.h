// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The host's extensions (nebula_host_extension.h, --extension): attached at start, before any other thread, and asked at
// fixed points. Without one each question is a load and a branch.
#pragma once

#include <luma_service_provider.h>
#include <nebula_host_extension.h>

#include <cstdint>
#include <filesystem>
#include <span>
#include <string>

namespace galaxy::extensions {

// Loads and attaches each file in order. False, with the reason in `error`, when one cannot load or declines.
[[nodiscard]] bool attach(std::span<const std::filesystem::path> files, const NebulaHostForExtension& host, std::string& error);

// Every extension's NEBULA_EXT_* flags together.
[[nodiscard]] std::uint32_t flags() noexcept;
// Whether any extension is attached (a test's harness): the game shows nothing of the player's own then (the frame
// counter).
[[nodiscard]] bool attached() noexcept;

// Game thread, once a game frame.
void frame(const NebulaExtensionFrame& frame) noexcept;

// Game thread, at each sample: the controls the extensions hold, together. False when none gives controls.
[[nodiscard]] bool controls(const NebulaExtensionFrame& frame, NebulaExtensionControls& controls) noexcept;
// Game thread, at each sample: the controllers and the mouse the first extension that gives them gives. False when none.
[[nodiscard]] bool devices(const NebulaExtensionFrame& frame, NebulaExtensionDevices& devices) noexcept;
// Game thread: the motor of the controller `number` of `devices`.
void pad_motor(std::uint32_t number, std::uint8_t strength) noexcept;
// Game thread, at each sample: player 1's motor strength now, given to the extensions that take it when it changes.
void motor(std::uint8_t strength) noexcept;

// Render thread: whether any extension keeps pictures, and the file the first one names for this present (null: none).
[[nodiscard]] bool keeps_pictures() noexcept;
[[nodiscard]] const char* picture_path(std::uint64_t game_frame, std::uint32_t kind) noexcept;
// Game thread: the switch's setting for the lists of `game_frame` (NEBULA_EXT_PATHS_*, the first extension that gives one
// other than the default), the groups on the new path in `new_groups`.
[[nodiscard]] std::uint32_t render_paths(std::uint64_t game_frame, std::uint32_t& new_groups) noexcept;

// Sound thread: whether any extension takes the mix, and the mix.
[[nodiscard]] bool hears_sound() noexcept;
void sound(const float* samples, std::uint32_t frames, std::uint32_t channels, std::uint32_t rate) noexcept;

// Game thread: an extension takes the mods as changed.
[[nodiscard]] bool mods_changed() noexcept;
// Game thread: an extension prepares the game unseen (a test's setup), so a menu waiting since the boot stays hidden.
[[nodiscard]] bool holds_menus() noexcept;

// The process ends now (`again`: the game starts again after it): each extension's `ending`, once.
void ending(bool again) noexcept;

// The extensions' graphics memory budget in bytes (0: the card's own), wait before each file read and before each save
// file write, in microseconds.
[[nodiscard]] std::uint64_t vram_budget_bytes() noexcept;
[[nodiscard]] std::uint32_t disc_read_delay_us() noexcept;
// The extensions' latency of a read ahead (asset_read_async), in game steps (0: none).
[[nodiscard]] std::uint32_t read_ahead_delay_steps() noexcept;
[[nodiscard]] std::uint32_t save_write_delay_us() noexcept;
// An extension asks for the wide scene targets of HDR output (NebulaHostExtension.wide_scene).
[[nodiscard]] bool wide_scene() noexcept;
// The OpenXR runtime an extension names (NebulaHostExtension.xr_runtime); empty: none.
[[nodiscard]] const char* xr_runtime() noexcept;
// Whether the extensions make the game's file `name` unreadable (NebulaHostExtension.unreadable_files); any thread.
[[nodiscard]] bool unreadable(const char* name) noexcept;
// Nonzero: the worker threads an extension asks for, plus one (NebulaHostExtension.worker_threads).
[[nodiscard]] std::uint32_t worker_threads() noexcept;
// Nonzero: the bytes all save states together may take, as an extension asks (NebulaHostExtension.state_budget_mb).
[[nodiscard]] std::uint64_t state_budget_bytes() noexcept;
// Nonzero: an extension asks for G5's switch on, every actor running (NebulaHostExtension.run_all).
[[nodiscard]] std::uint32_t run_all() noexcept;
// The extensions' added time to make a new graphics device after a loss, in milliseconds.
[[nodiscard]] std::uint32_t device_rebuild_delay_ms() noexcept;
// Each line the host logs, to every extension that listens ("<tag> <text>").
void log_line(const char* tag, const char* text) noexcept;
// Whether any extension takes the achievements' events (on_achievement_unlocked, on_achievements_catalog), and each
// event's line to every one that does (achievement_hook.h's thread).
[[nodiscard]] bool takes_achievements() noexcept;
void achievement_unlocked(const char* event_json) noexcept;
void achievements_catalog(const char* catalog_json) noexcept;
// A service an extension offers to mods by name, or null.
[[nodiscard]] const void* service(const char* name, std::uint32_t major, std::uint32_t minor) noexcept;
// The extensions' LumaCore service providers ("test." services, checked at attach), in attach order: `give` is called
// once for each.
void luma_providers(void (*give)(const LumaServiceProvider* provider, void* user), void* user) noexcept;

}  // namespace galaxy::extensions
