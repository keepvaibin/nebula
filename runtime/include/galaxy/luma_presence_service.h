// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The host's side of LumaCore's presence service (docs/modding/reference/services/presence.md): a mod's status on
// Discord (galaxy/discord_presence.h).
#pragma once

#include <luma_service_provider.h>

#include <span>

namespace galaxy::luma_presence {

// The provider, for luma_services::provide_all (game thread, once, before the first mod).
[[nodiscard]] std::span<const LumaServiceProvider* const> providers() noexcept;

}  // namespace galaxy::luma_presence
