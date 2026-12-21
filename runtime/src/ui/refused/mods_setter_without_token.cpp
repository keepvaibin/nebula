// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// Refused: the Mods page's list set without Apply.
#include "galaxy/mods.h"

void mod_turned_on(const galaxy::mods::ModSettings& settings) { galaxy::mods::set_mods(settings); }
