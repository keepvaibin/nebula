// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// RetroAchievements in the running game (docs/using-nebula/retroachievements.md): off until the player turns it on, and
// then casual mode alone. Off means no thread, no connection and nothing read of the game. Safe from any thread.
#pragma once

#include <nebula_game_api.h>

#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>

namespace galaxy::retro {

struct Config {
    std::filesystem::path folder;  // the settings folder; empty: nothing is read, written or sent
    std::string disc_id;           // "RMGE01"
    std::filesystem::path pak;     // the hash the import wrote lies beside it
    std::string user_agent;        // "Nebula/<version> (<system>)"
    bool test_run = false;         // a hidden, timed or benchmark start: never connects
    std::function<void(const std::string&)> log;
};

enum class Connection {
    Off,
    SignedOut,
    SigningIn,
    LoadingSet,
    Ready,
    NoDiscHash,
    UnknownDisc,
    BadCredentials,
    TokenExpired,
    NoConnection,
    ServerError,
    TestRun,
};

struct View {
    bool enabled = false;
    Connection connection = Connection::Off;
    bool offline = false;
    std::string user;  // signed in, or with a token kept
    unsigned supported = 0u;
    unsigned total = 0u;
    unsigned unsent = 0u;
};

struct PhonePage {
    std::string language;
    std::string title, intro, user, password, button, sent, failed, expired, warning;
};

void configure(Config config);
void set_enabled(bool on);
[[nodiscard]] View view();

// The secret is overwritten and emptied.
void sign_in_password(const std::string& user, std::string& password);
void sign_in_token(const std::string& user, std::string& token);
void sign_out(bool drop_unsent);

// The phone's page: its address for the QR code, empty when it could not be opened.
[[nodiscard]] std::string phone_start(const PhonePage& texts);
// True while the page still takes a sign-in; a sign-in that arrived is used.
[[nodiscard]] bool phone_waiting();
// Whether the last page ended with a sign-in.
[[nodiscard]] bool phone_arrived();
void phone_stop();

// The game thread: whether each step's state is wanted, the state, and an unlock not shown yet.
[[nodiscard]] bool wanted();
void frame(const NebulaRetroState& state);
[[nodiscard]] bool take_unlock(std::string& title);

// Waits until what is to be written is on the disk (at most two seconds).
void flush();

// The QR code of `text` as grey pixels, `scale` a module, with its quiet border; empty when the text is too long.
struct QrPicture {
    std::uint32_t width = 0u;
    std::string rgba;
};
[[nodiscard]] QrPicture qr_picture(const std::string& text, std::uint32_t scale);

}  // namespace galaxy::retro
