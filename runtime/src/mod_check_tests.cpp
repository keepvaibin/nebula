// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The validator as the game calls it (mod_check.h): what it is given when the game's own tables are there, are not expected,
// or are missing from an install, which refuses every mod instead of leaving rules unchecked (M-19).
#include "mod_check.h"
#include "galaxy/test_temp.h"

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace {

namespace fs = std::filesystem;
namespace check = galaxy::modlog::check;

int g_failures = 0;

void expect(bool ok, const char* what) {
    if (!ok) ++g_failures;
    std::printf("%s: %s\n", ok ? "PASS" : "FAILED", what);
}

void write(const fs::path& path, std::string_view text) {
    std::error_code error;
    fs::create_directories(path.parent_path(), error);
    std::ofstream(path, std::ios::binary) << text;
}

// A validator that keeps the names it was given and answers that it could not finish.
std::optional<std::string> g_names;
check::Validator stand_in() {
    check::Validator v;
    v.validate = [](const LumaValidateInput* input) -> LumaReport* {
        g_names = input->names == nullptr ? std::nullopt
                                          : std::optional<std::string>(std::string(input->names, static_cast<std::size_t>(input->names_size)));
        return nullptr;
    };
    v.state = [](const LumaReport*) -> std::int32_t { return -2; };
    v.invalid = [](const LumaReport*) -> const char* { return "the test's"; };
    v.count = [](const LumaReport*) -> std::uint32_t { return 0; };
    v.release = [](LumaReport*) {};
    return v;
}

// What the validator is given as the game's names with this description.
std::optional<std::string> given(const check::Description& self) {
    const check::Validator v = stand_in();
    check::Game game;
    game.platform = "windows-x64";
    game.self = &self;
    std::string kept;
    (void)check::validate_package(&v, "a", "a", game, {}, 0u, {}, kept, nullptr);
    return g_names;
}

}  // namespace

int main() {
    const fs::path root = galaxy::test_temp_path("nebula_mod_check");
    std::error_code error;
    fs::remove_all(root, error);
    constexpr std::string_view row = "fn\tvoid ()\thook\t1\n";
    const auto whole = [&](const fs::path& package) {
        write(package / "luma" / "a.rows", row);
        write(package / "luma" / "luma_types.json", "{}");
        write(package / "luma" / "luma_services.json", "{}");
        write(package / "luma" / "smg_game.luma-placement.json", "{}");
        write(package / "luma" / "target.json", "{}");
        write(package / "luma" / "mods" / "kit.luma", "kit");
    };
    const fs::path installed = root / "versions" / "2.0.0";
    whole(installed);
    const check::Description good = check::read_tables(installed);
    expect(good.problem.empty() && good.names == row && good.key.size() == 64u, "an install's tables are read");
    expect(given(good) == std::string(row), "and the validator gets its rows");

    fs::create_directories(root / "bins", error);
    const check::Description bare = check::read_tables(root / "bins");
    expect(bare.problem.empty() && bare.names.empty() && bare.key == "-" && given(bare) == std::nullopt, "a build without tables: not checked, no fault");
    write(root / "bins" / "luma" / "mods" / "kit.luma", "kit");
    expect(check::read_tables(root / "bins").problem.empty(), "nor one that holds the shipped mods alone");
    expect(check::read_tables({}).problem.empty(), "nor a program whose folder is not known");

    for (const char* name : {"a.rows", "luma_types.json", "luma_services.json", "smg_game.luma-placement.json"}) {
        fs::remove(installed / "luma" / name, error);
        const check::Description missing = check::read_tables(installed);
        const std::optional<std::string> names = given(missing);
        expect(!missing.problem.empty() && missing.names.empty(), (std::string("an install without ") + name + " is not whole").c_str());
        expect(names == missing.problem && names->find('\t') == std::string::npos, "and the validator is given a line that is no row, so it refuses every mod");
        whole(installed);
    }
    fs::remove_all(installed / "luma", error);
    expect(!check::read_tables(installed).problem.empty(), "an install without the folder is not whole");
    write(root / "bins" / "luma" / "luma_types.json", "{}");
    expect(!check::read_tables(root / "bins").problem.empty(), "a build with tables and no rows is not whole either");
    write(root / "bins" / "luma" / "a.rows", row);
    write(root / "bins" / "luma" / "more" / "luma_types.json", "{}");
    expect(check::read_tables(root / "bins").problem.find("a second luma_types.json") != std::string::npos, "nor one with two types files");

    // Many threads ask for the validator at once: one answer for all (the library is there in a game's folder, not here).
    std::vector<const check::Validator*> found(16, nullptr);
    std::vector<std::thread> threads;
    for (auto& one : found) threads.emplace_back([&one] { one = check::validator(); });
    for (std::thread& thread : threads) thread.join();
    bool same = true;
    for (const check::Validator* one : found) same = same && one == found[0];
    expect(same, "sixteen threads at once get one answer");
    fs::remove_all(root, error);
    std::printf("%s: mod check tests, %d failed\n", g_failures == 0 ? "PASS" : "FAILED", g_failures);
    return g_failures == 0 ? 0 : 1;
}
