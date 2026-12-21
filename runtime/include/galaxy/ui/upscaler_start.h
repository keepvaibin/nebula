// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// What the GRAPHICS page may say of an upscaler from the renderer's own account (render/upscaler_status.h, D-29): the account is of
// the setting in use, so a draft that chooses another one is only expected to run.
#pragma once

#include "galaxy/render/upscaler_status.h"
#include "galaxy/ui/settings_graphics_page.h"

#include <utility>

namespace galaxy::ui {

// `chosen`: RenderConfig::upscaler of the settings shown. The second: the engine of the picture on the screen (with Running).
[[nodiscard]] constexpr std::pair<UpscalerStart, unsigned> upscaler_start(const render::UpscalerStatus& status, unsigned chosen) noexcept {
    if (status.requested != chosen) return {UpscalerStart::Expected, 0u};
    switch (status.state) {
    case render::UpscalerState::Making: return {UpscalerStart::Preparing, 0u};
    case render::UpscalerState::Running: return {UpscalerStart::Running, status.engine};
    case render::UpscalerState::Failed: return {UpscalerStart::Failed, 0u};
    case render::UpscalerState::Off:
    case render::UpscalerState::Waiting: break;
    }
    return {UpscalerStart::Expected, 0u};
}

}  // namespace galaxy::ui
