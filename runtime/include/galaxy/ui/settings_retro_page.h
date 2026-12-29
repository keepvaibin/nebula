// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The RetroAchievements rows under ACHIEVEMENTS on the GENERAL page. What they change applies at once (it is an account,
// not a setting of the picture), so none of it waits for APPLY.
#pragma once

#include "galaxy/retro_achievements.h"
#include "galaxy/ui/settings_model.h"

#include <string>
#include <vector>

namespace galaxy::ui {

enum class RetroField { None, PasswordUser, Password, TokenUser, Token };

struct RetroPageState {
    galaxy::retro::View view;
    RetroField field = RetroField::None;  // being typed
    std::string typed;                    // as it is to show: a password or token in asterisks
    std::string typing_help;              // the keyboard's or the pad's, in the played language
    bool asking_sign_out = false;         // with unlocks not sent yet
};

class RetroPageHost {
public:
    virtual ~RetroPageHost() = default;
    virtual RetroPageState query() const = 0;
    virtual void set_enabled(bool on) const = 0;
    virtual void type(RetroField first) const = 0;  // PasswordUser or TokenUser
    virtual void phone() const = 0;
    virtual void ask_sign_out(bool asking) const = 0;
    virtual void sign_out(bool drop_unsent) const = 0;
};

void add_retro_rows(std::vector<SettingsRow>& rows, const RetroPageHost& host);

}  // namespace galaxy::ui
