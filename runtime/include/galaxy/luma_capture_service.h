// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The host's side of LumaCore's capture services (docs/modding/reference/services/audio.md): the
// providers of `audio.microphone` and `capture.camera`.
#pragma once

#include <luma_service_provider.h>

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace galaxy::luma_capture {

// The providers, in catalog order, for luma_services::provide_all (game thread, once, before the first mod).
[[nodiscard]] std::span<const LumaServiceProvider* const> providers(void (*log)(const char*)) noexcept;

// The capture permissions this build cannot serve: both names when it has no backend for this system (every open
// answers LUMA_E_ABSENT), else none. The host gives them to mods::set_absent_permissions at its start, so the player is
// never asked for a permission that cannot work here.
[[nodiscard]] std::vector<std::string> absent_permissions();

// A device a mod has open now, for the sign on the picture and the Mods page: the player always sees who listens or watches.
struct DeviceInUse {
    std::string mod;  // its id
    bool camera = false;
    bool operator==(const DeviceInUse&) const = default;
};
// Those whose device is open, in the order they were opened; one let go while the window is hidden is not. Any thread.
[[nodiscard]] std::vector<DeviceInUse> devices_in_use();

// The game's window is minimised (or the app behind another on a phone), or is back. While it is hidden every device is let
// go, and opened again as the window comes back, unless the player allowed them to go on (RuntimeSettings::
// capture_while_hidden, which the caller passes). Any thread.
void set_window_hidden(bool hidden, bool player_allows) noexcept;

// What a device's run sees of its item, for a test's stand-in: whether to let the device go, and the frames it heard.
struct TestDevice {
    void* item;
    [[nodiscard]] const char* id() const noexcept;  // the microphone asked for by open_device, "" the default
    [[nodiscard]] bool leave() const noexcept;
    void opened() const noexcept;
    void heard(const float* samples, std::size_t frames, std::uint32_t channels, std::uint32_t rate) const;
};
// A test's device in the place of this computer's: run on the item's thread until `leave`, its answer a run's (LUMA_OK let
// go as asked, LUMA_E_ABSENT, LUMA_E_IO). Null: this computer's own. Set with nothing open.
void set_test_device(std::int32_t (*run)(const TestDevice& device)) noexcept;
// A test's microphones in the place of this computer's, for devices(). Null: this computer's own.
struct ListedDevice {
    std::string id;
    std::string name;
    bool is_default = false;
    std::uint32_t kind = 0;
};
void set_test_device_list(const std::vector<ListedDevice>* list) noexcept;

}  // namespace galaxy::luma_capture
