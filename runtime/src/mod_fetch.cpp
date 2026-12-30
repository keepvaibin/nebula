// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// mod_fetch.h.
#include "galaxy/mod_fetch.h"

#include "galaxy/atomic_file.h"
#include "galaxy/mod_import.h"
#include "galaxy/mods.h"
#include "galaxy/path_text.h"
#include "update/update_internal.h"

#include <cstdio>
#include <string_view>

namespace galaxy::mods {

namespace fs = std::filesystem;

namespace {

constexpr std::string_view kFolder = "download";

}  // namespace

Fetched fetch_mod(const galaxy::mod_link::Link& link, const fs::path& mods_folder, std::atomic_bool& cancel,
                  const std::function<void(std::uint64_t)>& progress) {
    Fetched out;
    std::error_code error;
    if (mods_folder.empty()) {
        out.message = "NO MODS FOLDER";
        return out;
    }
    const fs::path folder = import_staging_folder(mods_folder, std::string(kFolder));
    fs::create_directories(folder, error);
    if (error) {
        out.message = "CANNOT WRITE TO THE MODS FOLDER: " + error.message();
        return out;
    }
    const fs::path part = folder / "part";
    const auto give_up = [&](const char* why) {
        std::error_code remove_error;
        fs::remove_all(folder, remove_error);
        out.file.clear();
        out.message = why;
        return out;
    };
    std::string name = link.host == "github.com" ? link.file : std::string();
    bool wrong_file = false;
    bool late = false;
    const auto end = std::chrono::steady_clock::now() + kFetchLongest;
    // Asked of each address the server sends the download on to, before it is contacted.
    const auto allowed = [&](const std::string& to) {
        if (cancel.load() || !galaxy::mod_link::follows(link, to)) return false;
        if (link.host == "gamebanana.com") {
            name = galaxy::mod_link::file_name(to);
            wrong_file = name.empty();
        }
        return !wrong_file;
    };
    const auto read = [&](std::uint64_t bytes) {
        // GameBanana answered with a page of its own and sent the download nowhere: nothing more of it is read.
        if (name.empty()) wrong_file = true;
        late = late || std::chrono::steady_clock::now() > end;
        if (wrong_file || late) cancel.store(true);
        if (progress) progress(bytes);
    };
    const int status = update::detail::platform_transport().fetch(link.url, part, kFetchMost, allowed, cancel, read);
    std::fprintf(stderr, "[mods] download %s: %d%s%s\n", link.url.c_str(), status, name.empty() ? "" : " ", name.c_str());
    if (wrong_file) return give_up("THIS LINK LEADS TO A FILE THAT IS NOT A MOD");
    if (late) return give_up("THE DOWNLOAD TOOK TOO LONG");
    if (cancel.load()) return give_up("THE DOWNLOAD WAS STOPPED");
    if (status == update::detail::kRedirectRefused) return give_up("THIS LINK LEADS TO A SITE NEBULA DOES NOT DOWNLOAD FROM");
    if (status == -2) return give_up("THIS DOWNLOAD IS TOO LARGE");
    if (status == 403 || status == 404 || status == 410) return give_up("THIS FILE IS NO LONGER AVAILABLE");
    if (status != 200 || name.empty()) return give_up("THE DOWNLOAD FAILED. CHECK YOUR INTERNET CONNECTION AND TRY AGAIN");
    const fs::path file = folder / galaxy::text_path(safe_path_part(name) ? name : "mod-" + name);
    galaxy::io::move_path(part, file, error);
    if (error) return give_up("CANNOT WRITE THE MOD TO THE DISK. IS THE DISK FULL?");
    out.file = file;
    return out;
}

void drop_fetched(const fs::path& file) noexcept {
    try {
        const fs::path folder = file.parent_path();
        const std::string name = galaxy::path_text(folder.filename());
        if (name.rfind(".importing-" + std::string(kFolder) + "-", 0) != 0) return;
        std::error_code error;
        fs::remove_all(folder, error);
    } catch (...) {
    }
}

}  // namespace galaxy::mods
