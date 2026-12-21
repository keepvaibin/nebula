// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
#pragma once

// How long every renderer waits for work it gave the graphics card before it takes the card for lost, on each queue. A
// system's own watchdog resets a card that hangs within seconds and that is seen at once; this is for a queue that never
// answers. The render core then makes the device again (RenderCore::bear_device_loss).

#include <cstdint>

namespace galaxy::render {

inline constexpr std::uint32_t kGpuLostAfterMs = 30'000u;
inline constexpr std::uint64_t kGpuLostAfterNs = std::uint64_t{kGpuLostAfterMs} * 1'000'000u;

}  // namespace galaxy::render
