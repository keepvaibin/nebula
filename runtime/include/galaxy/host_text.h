// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The host's own texts (its windows, menus, file dialogs, the Mac's setup) in the player's language: NebulaText.tsv's
// host rows ("C.", runtime/src/crash_text_table.inc), found by their English (P-106). The game's texts are NebulaText's
// own, in the game.
#pragma once

#include "galaxy/crash_report.h"
#include "galaxy/runtime_settings.h"

#include <string_view>

namespace galaxy {

// `english` in the host's language (host_text_language). The view is of a string that lives as long as the program,
// ended by a 0: the table's cell, or `english` itself, a literal, where the table has no row.
[[nodiscard]] inline std::string_view host_text(std::string_view english) {
    return crash::translated(english, host_text_language());
}

}  // namespace galaxy
