// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// Nebula's update check and install on the desktop hosts (Windows, Linux, macOS): the check starts as the process
// starts, a start takes its answer within kFreshBudgetMs or else the last kept answer, offline ends the wait at once, within an
// hour of an answer no request is made, a start never offers a skipped version again, only a newer one (the settings show
// it still), a beta install takes betas only and a release releases only, and a package is installed only when its signed
// manifest (the release key) names this release's version, newer than the running one, and the package's size and SHA-256.
//
// Threading: every function may be called from any thread. begin, poll, found, skip, can_install, install_progress and
// cancel_install never block; offer blocks at most its budget; finish at most the check's timeout (15 s).
#pragma once

#include "galaxy/ui/commit_token.h"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>

namespace galaxy::update {

// A healthy GitHub release listing answers in about 150 to 350 ms (TLS set-up and the listing): 400 ms takes it and
// costs a slow network at most that.
inline constexpr int kFreshBudgetMs = 400;

struct Release {
    std::string version;  // "2.1.0" or "2.1.0-beta.3"
    std::string notes;    // plain text, UTF-8, at most 1500 UTF-16 units (plain_notes)
    std::string tag;
    std::string package_url;
    std::string manifest_url;
    std::string manifest_signature_url;
    std::uint64_t package_bytes = 0;
};

// Starts the check behind the caller unless the last answer is under an hour old (and not dated after now). Does
// nothing when the check is off ("update_check": false in update-check.json) or on a platform without a package of its
// own (Android, iOS: their stores).
void begin(std::string_view installed_version);

// The release to offer now: the check's answer if it comes within budget_ms (or the server proves unreachable first),
// else the last kept answer; nothing when it is not newer than this build, of the other channel, or no newer than the
// skipped version.
[[nodiscard]] std::optional<Release> offer(int budget_ms);

// As offer(0): never waits.
[[nodiscard]] std::optional<Release> poll();

// As poll, a skipped version too: what the settings show and install, where the player looks for an update themselves.
[[nodiscard]] std::optional<Release> found();

// Offers nothing up to and including `version` again. False when update-check.json is held by another program or cannot be
// written: the next start then offers it again.
[[nodiscard]] bool skip(std::string_view version);

// Whether a start checks for updates ("update_check" in update-check.json; on unless turned off). Turning it off
// leaves a check that runs to its end.
[[nodiscard]] bool check_enabled();
// As Apply sets it, once its file holds it.
void set_check_enabled(bool on, const ui::CommitToken&);
// Set and written at once: the engine's own files and the tests (galaxy/ui/commit_token.h).
void set_check_enabled(bool on, ui::EngineCaller = NEBULA_ENGINE_CALLER);
// update-check.json as it would be with that answer, for Apply to write with the other settings; an empty path where there
// is no data folder.
struct CheckFile {
    std::filesystem::path path;
    std::string text;
};
[[nodiscard]] CheckFile check_file_with(bool on);

// Checks now, whatever the last answer's age (the settings' CHECK NOW). False where this platform has no package of
// its own (Android, iOS) or a check runs already.
bool check_now(std::string_view installed_version);

enum class CheckState : unsigned { Unavailable, Idle, Checking, UpToDate, Available, Failed };
// The check as the settings show it: Available when found() has a release, Failed when this session's last check got
// no listing, UpToDate after a check (this session's or the kept one) that found nothing newer.
[[nodiscard]] CheckState check_state();

// False where the system updates Nebula (a store, a distribution's package, Flatpak, a build that is not an AppImage).
[[nodiscard]] bool can_install() noexcept;

enum class InstallState : unsigned { Idle, Downloading, Verifying, Installing, Restart, Failed, Canceled };
struct InstallProgress {
    InstallState state = InstallState::Idle;
    std::uint64_t bytes = 0;
    std::uint64_t total = 0;
    std::string error;  // English, for the log; the menu shows its own text per state
};

// Downloads, checks and installs `release` on a thread of its own; Restart when the new version is in place. False when
// an install runs already or this build cannot install.
bool start_install(const Release& release);
[[nodiscard]] InstallProgress install_progress();
void cancel_install();

// Linux, after an update: what a restart runs in place of the program it came from. A folder install (install.sh's, P-125) whose
// current.json names another version than `program_folder` holds: its nebula-launch, which starts that version and first prepares a
// game of the version's form. Empty: the same program again.
[[nodiscard]] std::filesystem::path restart_launcher(const std::filesystem::path& program_folder);

// Waits for a running check so its answer is kept for the next start; at once when none runs.
void finish();

#if defined(_WIN32)
// Windows, where Nebula Setup installs updates: starts the install folder's Setup to download, check and install the
// newest release (Update on the home screen's notice) and returns at once. False when this game is not an installed
// copy with its Setup, or the Setup could not start.
bool start_setup_update();
#endif

// The rules, shared with the platform files and the tests.
[[nodiscard]] int compare_versions(std::string_view a, std::string_view b) noexcept;
[[nodiscard]] bool is_beta(std::string_view version) noexcept;  // any label after the numbers is a pre-release
// The newest release in a GitHub release listing newer than `installed` that it takes (takes), with its package (a
// release's `release_asset`, a beta's `beta_asset`), the package's manifest and the manifest's signature served over
// HTTPS (HTTP to 127.0.0.1 only). is_list false: the answer is no release list (a rate limit's message, a captive
// portal's page).
[[nodiscard]] std::optional<Release> select_newer(std::string_view listing_json, std::string_view installed,
                                                  std::string_view release_asset, std::string_view beta_asset, bool& is_list);
// Whether an install of `installed` updates to `version`'s channel: a release takes releases; a beta takes betas and
// the releases after them (its final release among them).
[[nodiscard]] bool takes(std::string_view installed, std::string_view version) noexcept;
// RSA PKCS#1 v1.5 with SHA-256 over `data`, against the Nebula release key.
[[nodiscard]] bool verify_signature(std::string_view data, std::string_view signature_base64) noexcept;
// A release's body as GitHub holds it (Markdown) as plain text: its summary block, `<!-- nebula-summary -->` to
// `<!-- /nebula-summary -->`, or all of it without one; longer than `limit` UTF-16 units, cut as ui::notice_notes cuts.
[[nodiscard]] std::string plain_notes(std::string_view body, std::size_t limit);

}  // namespace galaxy::update
