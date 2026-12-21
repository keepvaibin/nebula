// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// Refused: a row that sets a runtime setting itself.
#include "galaxy/runtime_settings.h"

void row_changed() {
    galaxy::RuntimeSettings settings = galaxy::get_runtime_settings();
    settings.text_speed = 4u;
    galaxy::set_runtime_settings(settings);
}
