// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// A one-click link's download (galaxy/mod_fetch.h) over a stand-in server: where it may be sent on to, what file it may be,
// and that nothing stays behind when it does not work out.
#include "galaxy/mod_fetch.h"

#include "galaxy/test_temp.h"
#include "update/update_internal.h"

#include <cstdio>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

namespace fs = std::filesystem;

namespace {

int failures = 0;
void check(bool ok, const std::string& what) {
    if (!ok) {
        std::printf("FAIL: %s\n", what.c_str());
        ++failures;
    }
}

// Answers as the systems' own transports do: `hops` are the addresses the server sends the request on to.
class StandIn final : public galaxy::update::detail::Transport {
public:
    std::vector<std::string> hops;
    std::vector<std::string> asked;  // every address contacted
    int status = 200;
    std::string body = "PK a mod";
    std::function<void()> during;  // while it reads

    int get(const std::string&, std::string&, std::size_t, int) override { return -1; }
    int download(const std::string&, const fs::path&, std::uint64_t, const std::atomic_bool&, const std::function<void(std::uint64_t)>&) override { return -1; }
    bool unreachable(const std::string&) override { return false; }
    int fetch(const std::string& url, const fs::path& file, std::uint64_t most, const std::function<bool(const std::string&)>& allowed,
              const std::atomic_bool& cancel, const std::function<void(std::uint64_t)>& progress) override {
        std::ofstream out(file, std::ios::binary);
        asked = {url};
        for (const std::string& next : hops) {
            if (!allowed(next)) return galaxy::update::detail::kRedirectRefused;
            asked.push_back(next);
        }
        if (status != 200) return status;
        if (body.size() > most) return -2;
        if (during) during();
        progress(1u);
        if (cancel.load()) return -1;
        out << body;
        progress(body.size());
        return cancel.load() ? -1 : 200;
    }
};
StandIn server;

}  // namespace

galaxy::update::detail::Transport& galaxy::update::detail::platform_transport() { return server; }

int main() {
    const fs::path mods = galaxy::test_temp_path("nebula_mod_fetch") / "mods";
    std::error_code error;
    fs::remove_all(mods, error);
    const auto left = [&] {
        std::error_code walk;
        return !fs::exists(mods, walk) || fs::is_empty(mods, walk);
    };
    const galaxy::mod_link::Link banana = *galaxy::mod_link::parse("nebula:https://gamebanana.com/mmdl/1234567,Mod,1");
    const galaxy::mod_link::Link github =
        *galaxy::mod_link::parse("nebula:https://github.com/keepvaibin/NebulaFreeCam/releases/download/v1.0.0/nebula-free-cam-1.0.0.luma");
    const auto fetch = [&](const galaxy::mod_link::Link& link, std::vector<std::string> hops, int status = 200) {
        server.hops = std::move(hops);
        server.status = status;
        std::atomic_bool cancel{false};
        return galaxy::mods::fetch_mod(link, mods, cancel, {});
    };

    const galaxy::mods::Fetched zip = fetch(banana, {"https://files.gamebanana.com/mods/cool%20mod_1a2b.zip"});
    check(zip.message.empty() && zip.file.filename() == "cool mod_1a2b.zip" && fs::exists(zip.file) && server.asked.size() == 2u &&
              server.asked[0] == "https://gamebanana.com/mmdl/1234567",
          "GameBanana's file, under the name its server gives: " + zip.message);
    {
        std::ifstream in(zip.file, std::ios::binary);
        check(std::string(std::istreambuf_iterator<char>(in), {}) == "PK a mod", "its bytes");
    }
    check(zip.file.parent_path().parent_path() == mods && zip.file.parent_path().filename().string().rfind(".importing-", 0) == 0,
          "in a hidden folder a later start removes");
    galaxy::mods::drop_fetched(zip.file);
    check(left(), "removed after the import, with its folder");
    const galaxy::mods::Fetched luma = fetch(github, {"https://release-assets.githubusercontent.com/github-production/1?sig=x"});
    check(luma.message.empty() && luma.file.filename() == "nebula-free-cam-1.0.0.luma", "a release's file keeps the link's name: " + luma.message);
    galaxy::mods::drop_fetched(luma.file);

    const std::string site = "THIS LINK LEADS TO A SITE NEBULA DOES NOT DOWNLOAD FROM";
    const std::string kind = "THIS LINK LEADS TO A FILE THAT IS NOT A MOD";
    struct Case {
        const galaxy::mod_link::Link& link;
        std::vector<std::string> hops;
        int status;
        std::string message;
        std::size_t asked;  // the addresses contacted
    };
    for (const Case& one : std::vector<Case>{{banana, {"https://evil.example/mods/a.zip"}, 200, site, 1u},
                                             {banana, {"http://files.gamebanana.com/mods/a.zip"}, 200, site, 1u},
                                             {banana, {"https://files.gamebanana.com/mods/a.zip", "https://evil.example/a.zip"}, 200, site, 2u},
                                             {banana, {"https://release-assets.githubusercontent.com/a.zip"}, 200, site, 1u},
                                             {github, {"https://files.gamebanana.com/mods/a.luma"}, 200, site, 1u},
                                             {banana, {"https://files.gamebanana.com/mods/setup.exe"}, 200, kind, 1u},
                                             {banana, {}, 200, kind, 1u},
                                             {banana, {}, 403, "THIS FILE IS NO LONGER AVAILABLE", 1u},
                                             {github, {}, 404, "THIS FILE IS NO LONGER AVAILABLE", 1u},
                                             {banana, {}, -2, "THIS DOWNLOAD IS TOO LARGE", 1u},
                                             {banana, {}, -1, "THE DOWNLOAD FAILED. CHECK YOUR INTERNET CONNECTION AND TRY AGAIN", 1u},
                                             {banana, {}, 500, "THE DOWNLOAD FAILED. CHECK YOUR INTERNET CONNECTION AND TRY AGAIN", 1u}}) {
        const galaxy::mods::Fetched got = fetch(one.link, one.hops, one.status);
        const std::string what = one.link.host + " " + (one.hops.empty() ? std::string("answers") : one.hops.back()) + " " + std::to_string(one.status);
        check(got.file.empty() && got.message == one.message, what + ": " + got.message);
        check(server.asked.size() == one.asked, what + ": no address is contacted that is not allowed");
        check(left(), what + ": nothing stays behind");
    }

    // The player's CANCEL.
    std::atomic_bool cancel{false};
    server.hops = {"https://files.gamebanana.com/mods/a.zip"};
    server.status = 200;
    server.during = [&] { cancel.store(true); };
    std::uint64_t told = 0u;
    const galaxy::mods::Fetched stopped = galaxy::mods::fetch_mod(banana, mods, cancel, [&](std::uint64_t bytes) { told = bytes; });
    check(stopped.file.empty() && stopped.message == "THE DOWNLOAD WAS STOPPED" && told == 1u && left(), "a download stopped: " + stopped.message);
    server.during = {};

    // Only a downloaded file's own folder is ever removed.
    fs::create_directories(mods / "My Mod");
    std::ofstream(mods / "My Mod" / "a.zip") << "x";
    galaxy::mods::drop_fetched(mods / "My Mod" / "a.zip");
    galaxy::mods::drop_fetched({});
    check(fs::exists(mods / "My Mod" / "a.zip"), "another file is left alone");
    fs::remove_all(mods.parent_path(), error);
    if (failures == 0) std::puts("mod_fetch_tests: pass");
    return failures == 0 ? 0 : 1;
}
