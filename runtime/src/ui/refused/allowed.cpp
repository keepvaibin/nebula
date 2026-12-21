// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// What the files beside this one are refused for, done the right way: this compiles, so a refusal there is the rule's and
// not a missing header's (CMakeLists.txt, galaxy_settings_refused_*).
#include "galaxy/mods.h"
#include "galaxy/render/render_config.h"
#include "galaxy/runtime_settings.h"
#include "galaxy/ui/settings_schema.h"
#include "galaxy/ui/settings_transaction.h"

#include <array>
#include <string_view>

namespace {

struct Choices {
    unsigned size = 0u;
    bool shown = true;
};
constexpr auto kDescribed = std::to_array<std::string_view>({"size", "shown"});
static_assert(galaxy::settings::named_members(kDescribed, "") == galaxy::settings::member_count<Choices>());

// A host is lent the token by Apply.
[[maybe_unused]] void publish(const galaxy::ui::SettingsValues& next, const galaxy::ui::CommitToken& token) {
    galaxy::render::set_render_config(next.config.render, token);
    galaxy::set_runtime_settings(next.runtime, token);
    galaxy::mods::set_mods(galaxy::mods::ModSettings{}, token);
}

}  // namespace
