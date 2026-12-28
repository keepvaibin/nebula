// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// Every unit test has a data folder of its own (test_own_folder.cpp, linked into each by galaxy_test): what it saves, the
// settings above all, never reaches the player's.
#pragma once

#include <filesystem>

namespace galaxy {

// The player's data folder as the system names it for this account, whatever the environment says; empty when it gives none.
[[nodiscard]] std::filesystem::path test_players_folder();
// The data folder this test was given: in the system's temporary folder, made by the first who writes, gone at the end.
[[nodiscard]] const std::filesystem::path& test_own_folder();
// A test may write to `data`: known, not the player's folder nor inside it.
[[nodiscard]] bool test_may_write_to(const std::filesystem::path& data);

}  // namespace galaxy
