// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
#include "galaxy/ui/settings_retro_page.h"

#include <cstdio>

namespace galaxy::ui {
namespace {

using retro::Connection;

struct Words {
    const char* value;
    const char* help;
};

Words connection_words(const retro::View& view) {
    switch (view.connection) {
    case Connection::SigningIn: return {"SIGNING IN", "ASKING RETROACHIEVEMENTS.ORG"};
    case Connection::LoadingSet: return {"LOADING", "THE ACHIEVEMENTS OF THIS GAME ARE BEING LOADED"};
    case Connection::Ready:
        if (view.offline) return {"OFFLINE", "UNLOCKS ARE KEPT ON THIS DEVICE AND SENT WHEN THERE IS A CONNECTION AGAIN"};
        return {"CONNECTED", "UNLOCKS GO TO YOUR ACCOUNT IN CASUAL MODE"};
    case Connection::NoDiscHash:
        return {"NOT AVAILABLE", "NEBULA DOES NOT KNOW THE RETROACHIEVEMENTS HASH OF THIS DISC. IMPORT THE GAME AGAIN"};
    case Connection::UnknownDisc: return {"DISC NOT RECOGNIZED", "RETROACHIEVEMENTS HAS NO ACHIEVEMENTS FOR THIS COPY OF THE DISC"};
    case Connection::BadCredentials: return {"SIGN-IN REFUSED", "THE USER NAME, PASSWORD OR TOKEN WAS NOT ACCEPTED"};
    case Connection::TokenExpired: return {"SIGN-IN EXPIRED", "SIGN IN AGAIN"};
    case Connection::NoConnection: return {"NO CONNECTION", "RETROACHIEVEMENTS.ORG DID NOT ANSWER. NEBULA TRIES AGAIN"};
    case Connection::ServerError: return {"SERVER ERROR", "RETROACHIEVEMENTS.ORG ANSWERED WITH AN ERROR"};
    case Connection::TestRun: return {"OFF IN A TEST RUN", "TEST RUNS AND BENCHMARKS NEVER CONNECT"};
    default: return {"NOT SIGNED IN", "SIGN IN WITH YOUR RETROACHIEVEMENTS ACCOUNT"};
    }
}

SettingsRow text_row(std::string key, const char* label, std::string value, std::string help) {
    SettingsRow row{label, std::move(value), nullptr, std::move(help)};
    row.key = std::move(key);
    return row;
}

}  // namespace

void add_retro_rows(std::vector<SettingsRow>& rows, const RetroPageHost& host) {
    const RetroPageState state = host.query();
    const retro::View& view = state.view;
    rows.push_back({"ACHIEVEMENTS", {}, nullptr, {}, true});
    {
        SettingsRow row{"RETROACHIEVEMENTS", view.enabled ? "ON" : "OFF",
                        [&host, on = view.enabled](RenderConfig&, int delta) {
                            if (delta != 0) host.set_enabled(!on);
                        },
                        "THE ORIGINAL GAME'S ACHIEVEMENTS ON RETROACHIEVEMENTS.ORG, IN CASUAL MODE. NOTHING IS SENT WHILE THIS IS OFF"};
        row.key = "retro.on";
        rows.push_back(std::move(row));
    }
    if (!view.enabled) return;

    if (state.field != RetroField::None) {
        const bool user = state.field == RetroField::PasswordUser || state.field == RetroField::TokenUser;
        SettingsRow row = text_row("retro.typing",
                                   user ? "USER NAME" : state.field == RetroField::Password ? "PASSWORD" : "TOKEN",
                                   state.typed + '_', state.typing_help);
        row.names = 6u;  // what is typed, and a help already in the played language
        rows.push_back(std::move(row));
        return;
    }

    const bool signed_in = !view.user.empty() && view.connection != Connection::BadCredentials &&
                           view.connection != Connection::TokenExpired;
    if (!view.user.empty()) {
        SettingsRow row = text_row("retro.account", "ACCOUNT", view.user, {});
        row.names = 2u;
        rows.push_back(std::move(row));
    }
    {
        const Words words = connection_words(view);
        rows.push_back(text_row("retro.status", "STATUS", words.value, words.help));
    }
    if (view.total != 0u) {
        char text[48];
        std::snprintf(text, sizeof(text), "%u OF %u", view.supported, view.total);
        rows.push_back(text_row("retro.count", "CAN BE TRACKED", text,
                                "ACHIEVEMENTS OF THE ORIGINAL GAME THAT NEBULA CAN TRACK. THE OTHERS CANNOT UNLOCK HERE"));
    }
    if (view.unsent != 0u) {
        char text[16];
        std::snprintf(text, sizeof(text), "%u", view.unsent);
        rows.push_back(text_row("retro.unsent", "WAITING TO BE SENT", text, "UNLOCKS KEPT ON THIS DEVICE"));
    }
    if (!signed_in) {
        SettingsRow row = button_row("SIGN IN", {"PASSWORD", "TOKEN", "PHONE"},
                                     [&host](RenderConfig&, unsigned index) {
                                         if (index == 2u) host.phone();
                                         else host.type(index == 0u ? RetroField::PasswordUser : RetroField::TokenUser);
                                     },
                                     "ONLY THE SIGN-IN TOKEN IS KEPT, NEVER YOUR PASSWORD");
        row.key = "retro.signin";
        rows.push_back(std::move(row));
    }
    if (!view.user.empty()) {
        SettingsRow row =
            state.asking_sign_out
                ? button_row("SIGN OUT", {"KEEP UNLOCKS", "DELETE UNLOCKS", "CANCEL"},
                             [&host](RenderConfig&, unsigned index) {
                                 if (index == 2u) host.ask_sign_out(false);
                                 else host.sign_out(index == 1u);
                             },
                             "SOME UNLOCKS WERE NOT SENT YET. KEEP THEM FOR THE NEXT SIGN-IN, OR DELETE THEM")
                : button_row("SIGN OUT", {"SIGN OUT"},
                             [&host, unsent = view.unsent](RenderConfig&, unsigned) {
                                 if (unsent != 0u) host.ask_sign_out(true);
                                 else host.sign_out(false);
                             },
                             "FORGETS THE ACCOUNT ON THIS DEVICE");
        row.key = "retro.signout";
        rows.push_back(std::move(row));
    }
}

}  // namespace galaxy::ui
