// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// Refused: a member of a settings struct with no line in the list (the check render_config.cpp, runtime_settings.cpp and
// settings_transaction.cpp hold their structs to).
#include "galaxy/ui/settings_schema.h"

#include <array>
#include <string_view>

struct Choices {
    unsigned size = 0u;
    bool shown = true;
    float added = 0.0f;
};
constexpr auto kDescribed = std::to_array<std::string_view>({"size", "shown"});
static_assert(galaxy::settings::named_members(kDescribed, "") == galaxy::settings::member_count<Choices>(),
              "Choices has a member with no SETTING");
