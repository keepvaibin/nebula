// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The host's side of LumaCore's net services (docs/modding/reference/services/net.md): the provider of `net.local` (layer 1,
// TCP on this machine and the local network).
#pragma once

#include <luma_service_provider.h>

#include <span>

namespace galaxy::luma_net {

// The providers, in catalog order, for luma_services::provide_all (game thread, once, before the first mod). `log`
// says what goes wrong outside any mod's call (an I/O thread that cannot start).
[[nodiscard]] std::span<const LumaServiceProvider* const> providers(void (*log)(const char*)) noexcept;

namespace detail {
// Tests only: addresses (each a sockaddr_storage) that count as public beside the real ones, for the made-up NAT peers
// on loopback. Nothing in the game calls it.
void set_public_for_tests(bool (*also)(const void* address)) noexcept;
}  // namespace detail

}  // namespace galaxy::luma_net
