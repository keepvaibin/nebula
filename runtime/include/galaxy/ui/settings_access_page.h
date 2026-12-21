// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "galaxy/ui/settings_model.h"

#include <vector>

namespace galaxy::ui {

// The ACCESSIBILITY page (RuntimeSettings::access). The draft outlives the rows that refer to it.
std::vector<SettingsRow> access_page(const RuntimeSettings& runtime, RuntimeSettings& draft);

// The DISPLAY page's last rows: the corner displays' shape, size and margin and the controller's battery sign
// (RuntimeSettings::hud).
std::vector<SettingsRow> hud_rows(const RuntimeSettings& runtime, RuntimeSettings& draft);

}  // namespace galaxy::ui
