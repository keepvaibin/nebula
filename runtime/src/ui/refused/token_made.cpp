// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// Refused: a token made outside Apply and the start's loader.
#include "galaxy/render/render_config.h"

void row_changed(const galaxy::render::RenderConfig& config) {
    galaxy::render::set_render_config(config, galaxy::ui::CommitToken{});
}
