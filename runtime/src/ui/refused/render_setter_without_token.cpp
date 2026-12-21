// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// Refused: a page, a dialog or a finished download that sets the graphics settings itself.
#include "galaxy/render/render_config.h"

void download_finished() {
    galaxy::render::RenderConfig config = galaxy::render::get_render_config_chosen();
    config.chosen.upscaler = galaxy::render::UpscalerChoice::Dlss;
    galaxy::render::set_render_config(config);
}
