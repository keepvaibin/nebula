// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The update core's rules (update.h) with a stand-in transport and platform: versions and channels, listing selection
// and malformed answers, notes, SHA-256 and RSA against known vectors, the release key's copy, the check's timing
// (a fresh answer within the budget, a late answer at the next start, offline without waiting, no request within the
// hour, a future-dated answer checked again), Skip this version, and the install's signed-manifest rules (the package
// installed, a replayed older manifest refused, a corrupt download refused). Usage: galaxy_update_tests [key.xml]
// (installer/release-public-key.xml: the built-in key must be its modulus).
#include "update_internal.h"
#include "galaxy/render/host_window.h"
#include "galaxy/test_files.h"
#include "galaxy/test_wait.h"
#include "galaxy/ui/launcher.h"
#include "galaxy/ui/launcher_model.h"

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <mutex>
#include <sstream>
#include <thread>
#include <utility>

namespace {

int g_checks = 0;
int g_failures = 0;

void check(bool ok, const std::string& what) {
    ++g_checks;
    if (!ok) ++g_failures;
    std::printf("%s: %s\n", ok ? "PASS" : "FAILED", what.c_str());
}

using namespace galaxy::update;
using Clock = std::chrono::steady_clock;

long long ms_since(Clock::time_point start) {
    return std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - start).count();
}

// A budget to wait for an answer with that a busy machine does not run out (the product's own is kFreshBudgetMs).
constexpr int kLongBudgetMs = 60000;

constexpr std::string_view kTestModulus =
    "821RhhEolsNN7/9RB0ukYjEsDwzpJ7Lzy2QJut9jY98ZVIPm8oep6jn5Q8dMAerkQ1Y5ZWVcSJnzpGfv9X9uvhSZYnVhdz3I95UvOGA1w1XrrH9nUyTFP59NOV"
    "CMmnCmC1j8vap3C1x1jQDEas73Tfix8tJ6e+4sIsRajE67SFPFAd0UA18HCne2KIPYu1shHY/WuMc1DA8rRhMVyBReiRysBxyCq2ZF48L3I3AekOUclSehfYru1"
    "Dzw8jmXFpjOcfgI2V+V3wFR3IE271zHRXUsh9oDLAQXe+IJOS3vCrqYukBBG1O9R+fSisdanxa5ma+9WCESrtheYT2Fxn8S2Q==";
// RSACryptoServiceProvider.SignData(SHA256) with the test key over kSignedText.
constexpr std::string_view kSignedText = "version=9.9.9-beta.1\nsha256=x\nsize=1\n";
constexpr std::string_view kSignedTextSignature =
    "gn1fApWMKI4NB/CjhV2NYUyXLtdHIIM+aWjvRvmz1jEUsEEdiE8xh3xjppWHf06Wl9akEc0W5HIAMbUOmGRsXArPWubRVjX+l22gnsw5Gzx8H3VJ4aCasyhT8D"
    "u+/8/fcYtPRRn0eSDGrNyx2lPutBb1XmqAP3IsiCNR5M361+9eUnY6FJ5oYeNIbXvkHADjhqhHWbYLMwuFxDB1u6+H4K/c9E0aggLLG/LdDAN9Io7zKSzzrMeF"
    "4/Si79mSkFmF4tXcjckBxV12rM+qKzZhVOT9kRmJKaesVGZq9790Zd0ZuqSYQ4hk/twTezP/NCQXglLAlmJt13TWIh9z19GKdg==";
constexpr std::string_view kPackage = "nebula package 9.9.9-beta.1";
constexpr std::string_view kPackageSha = "06a6d2b2f0b8ec784d400a288149a8e496516e0bff6e144415723d0714830419";
// The same signing over "version=9.9.9-beta.1\nsha256=<kPackageSha>\nsize=27\n", a manifest that names no asset.
constexpr std::string_view kManifestNoAssetSignature =
    "7Dd/s+Xh8rS2GjX7YlX7PLLMlQxJqMZeJQeeIwfUyHjM02nNGVDNKPFoKx4zvxGm+inm+u7mUy+F7c3kEksJ6lbhPmuXgdHSp5uiwD67dFuvja+bCmjWLjJKEG"
    "6d49tM6z7SKDvJLAGm1JV2DBDWyXhTSMnGhiMine9ph6hlfNI0LBXSsd6N/2RXMPEhb6PiVbg62lSFwQGckM0HAsP8mjrfwbmK7qCHKRu+rzFPrlUezO7QsVP"
    "c1p8IDMZ4205PQSsgqo1bOcPG1/hAwYu/wEaDhA35wbWnqR9SdHD6KY8Fp8YC3SNJTTIm7+wWBWMIdl74G1OVxxUR5I+RZsVS7A==";
// Over "version=9.9.9-beta.1\nsha256=<kPackageSha>\nsize=27\nasset=Nebula-Beta-Test.pkg\n".
constexpr std::string_view kManifestSignature =
    "g59Hoaw7lp7cGCKt1Mu/cEB5vpERTbwM6LroFoauqTUyNM6HCQoI1o6HEQ53/qqHplY2Eo0tB3R1fa/IF1zGB19tB2GFz/jwG8GDnonMv8XGljmCFgBSA7Dw"
    "dUiMeNMD5rb5MCz3570tqZeGu3oeu6MFgbijceHVgn81oLOEl3UIhTend4J6swp7ka4EuBCQFELKnl5aWg16S0wbL1s3h5Es1RBQFTra2CuZ36MLyh4AcP5c"
    "BwTlsfRYXHTHb/S4TcsA7zTIDroEs4VIi/fbUk8NP8UANQ2B4oN23HU1iFe09cm0D7ynfsSMfGVQlz64kllwFrvZLt9xhn0QJJgicA==";
// Over "version=2.0.1-beta.1\nsha256=<kPackageSha>\nsize=27\nasset=Nebula-Beta-Test.pkg\n": an older release's manifest.
constexpr std::string_view kReplayedSignature =
    "heBgoFtzkdzQ/vIaNjp0hi1JLERjoBhdg/cPZNz9h9wKVoqb61NvNHNQBzCvU+l84GjNUlXJzN3az07tRvUJ68NcaYy7NZaT2FZwx/r9SGP8o0UgygTsXDNH"
    "9Sy5HR2H/hK2ruRO4XC3gJCZgFOp8zVqY3wO6t+2cS9m5Jf0BhJZcvNo2z/mZL0QQbPJPLjVsQpCHsXbV1bjEysM9FQRoeRS5HY0po66WmUzqxL1HlvQtUGq"
    "DHz4p/cbg2N7IELusDnMNsos7ikcqBKSTu5BGHgLVLIDtjpZvurk39zKVhNl7rjBISmOh+625rCyaU3YNdzttujVPPuaASPXL+f41g==";

constexpr std::string_view kAsset = "Nebula-Beta-Test.pkg";
constexpr std::string_view kRelease = "Nebula-Test.pkg";

std::string listing(const std::string& version, const std::string& notes, const std::string& asset = std::string(kAsset)) {
    const std::string base = "https://example.org/" + version + "/";
    return "[{\"tag_name\": \"v" + version + "\", \"draft\": false, \"prerelease\": true, \"body\": \"" + notes +
           "\", \"assets\": [{\"name\": \"" + asset + "\", \"size\": " + std::to_string(kPackage.size()) +
           ", \"browser_download_url\": \"" + base + "pkg\"}, {\"name\": \"" + asset + ".manifest\", \"browser_download_url\": \"" +
           base + "manifest\"}, {\"name\": \"" + asset + ".manifest.sig\", \"browser_download_url\": \"" + base + "sig\"}]}]";
}

// What the stand-in server answers, set per case.
class FakeTransport final : public detail::Transport {
public:
    std::mutex mutex;
    std::string releases = "[]";
    // A held listing is answered only when released: a slow server whose answer comes after the budget, with no clock in
    // it (a busy machine cannot make the answer early). A hold that is never released ends at the test's deadline.
    bool held = false;
    std::condition_variable released;
    bool offline = false;
    int requests = 0;
    std::string manifest, signature, package;

    int get(const std::string& url, std::string& body, std::size_t max_bytes, int) override {
        std::string answer;
        bool listing_request = false;
        {
            std::lock_guard lock(mutex);
            if (offline) return -1;
            if (url.find("api.github.com") != std::string::npos) {
                ++requests;
                answer = releases;
                listing_request = true;
            } else if (url.ends_with("/manifest")) {
                answer = manifest;
            } else if (url.ends_with("/sig")) {
                answer = signature;
            } else {
                return 404;
            }
        }
        if (listing_request) {
            std::unique_lock lock(mutex);
            released.wait_for(lock, galaxy::kTestWaitDeadline, [this] { return !held; });
        }
        if (answer.size() > max_bytes) return -2;
        body = answer;
        return 200;
    }
    void hold_listing(bool on) {
        {
            std::lock_guard lock(mutex);
            held = on;
        }
        released.notify_all();
    }
    // A line that breaks: each download gives at most this many bytes, then no answer; after `line_gone` bytes in all, none.
    std::size_t breaks_after = SIZE_MAX;
    std::size_t line_gone = SIZE_MAX;
    std::size_t served = 0;
    int downloads = 0;
    int refuses = 0;  // the status every download is answered with; 0 for none

    int download(const std::string&, const std::filesystem::path& file, std::uint64_t max_bytes, const std::atomic_bool&,
                 const std::function<void(std::uint64_t)>& progress) override {
        {
            std::lock_guard lock(mutex);
            ++downloads;
            if (refuses != 0) return refuses;
            if (breaks_after != SIZE_MAX) {
                std::error_code none;
                std::size_t have = std::filesystem::exists(file, none) ? static_cast<std::size_t>(std::filesystem::file_size(file, none)) : 0u;
                if (have == package.size()) return 416;
                const std::size_t give = std::min({breaks_after, package.size() - have, line_gone - std::min(line_gone, served)});
                std::ofstream out(file, std::ios::binary | std::ios::app);
                out << package.substr(have, give);
                out.close();
                served += give;
                progress(have + give);
                return have + give == package.size() ? 206 : -1;
            }
        }
        std::string bytes;
        {
            std::lock_guard lock(mutex);
            bytes = package;
        }
        if (bytes.size() > max_bytes) return -2;
        std::ofstream out(file, std::ios::binary | std::ios::trunc);
        out << bytes;
        out.close();
        progress(bytes.size());
        return 200;
    }
    bool unreachable(const std::string&) override {
        std::lock_guard lock(mutex);
        return offline;
    }
};

FakeTransport g_transport;
std::filesystem::path g_installed_package;

void write_cache(const std::filesystem::path& data, const std::string& text) {
    std::ofstream out(data / "update-check.json", std::ios::binary | std::ios::trunc);
    out << text;
}

std::string read_file(const std::filesystem::path& path) {
    std::ifstream in(path, std::ios::binary);
    return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}

}  // namespace

// The stand-in platform.
namespace galaxy::update::detail {
Transport& platform_transport() { return g_transport; }
std::string platform_asset(bool beta) { return beta ? std::string(kAsset) : std::string("Nebula-Test.pkg"); }
bool platform_can_install() noexcept { return true; }
bool platform_install(const std::filesystem::path& package, std::string&) {
    g_installed_package = package;
    return true;
}
}  // namespace galaxy::update::detail

// The home screen's Settings (launcher.cpp), which no test here chooses.
void galaxy::render::host_window::open_native_settings(unsigned) {}

int main(int argc, char** argv) {
    // Versions and channels (Updater.CompareVersions' order).
    check(compare_versions("2.0.10", "2.0.9") > 0 && compare_versions("2.1.0", "2.1.0-beta.9") > 0 &&
              compare_versions("2.1.0-beta.10", "2.1.0-beta.9") > 0 && compare_versions("2.0.1", "2.0.1") == 0 &&
              compare_versions("", "0.0.0") < 0,
          "versions: numbers, a release after its betas, beta numbers");
    check(is_beta("2.1.0-beta.3") && is_beta("2.1.0-BETA.3") && !is_beta("2.1.0"), "beta channel by its -beta. label");
    check(is_beta("2.1.0-rc.1") && is_beta("2.1.0-alpha.1") && !takes("2.0.0", "2.1.0-rc.1") && takes("2.1.0-beta.1", "2.1.0-rc.1"),
          "any label after the numbers is a pre-release, which a release install is not offered");
    // The 2.0.0 beta (tag v2.0.0-beta.1): a compare of the three numbers alone would call it 2.0.0.
    check(compare_versions("2.0.0", "2.0.0-beta.1") > 0 && compare_versions("2.0.0-beta.1", "2.0.0") < 0 &&
              compare_versions("2.0.0-beta.2", "2.0.0-beta.1") > 0 && compare_versions("2.0.0-beta.1", "1.0.2") > 0 &&
              is_beta("2.0.0-beta.1") && !is_beta("2.0.0"),
          "2.0.0-beta.1 is a beta, below 2.0.0 and above 1.0.2");

    // The package file takes a download's own bytes only (P-307): a resume's 206 after what it holds, a 200 to a resume
    // from the start, an error page nothing.
    {
        using detail::BodyPlace;
        using detail::package_body_place;
        check(package_body_place(206, 1000u) == BodyPlace::Append && package_body_place(200, 0u) == BodyPlace::Append &&
                  package_body_place(200, 1000u) == BodyPlace::FromStart,
              "a resume's rest appended, a whole file from the start");
        check(package_body_place(404, 0u) == BodyPlace::Nothing && package_body_place(503, 1000u) == BodyPlace::Nothing &&
                  package_body_place(416, 1000u) == BodyPlace::Nothing && package_body_place(302, 0u) == BodyPlace::Nothing,
              "an error page reaches no package file");
    }

    // Listing selection.
    bool is_list = false;
    auto found = select_newer(listing("9.9.9-beta.1", "## News\\n\\n* One **fix**, [notes](https://example.org/n)."), "2.0.8-beta.1", kRelease, kAsset, is_list);
    check(is_list && found && found->version == "9.9.9-beta.1" && found->package_bytes == kPackage.size() &&
              found->manifest_url.ends_with("/manifest") && found->manifest_signature_url.ends_with("/sig"),
          "a newer beta with its package, manifest and signature is selected");
    check(found && found->notes == "News\n\n- One fix, notes (https://example.org/n).", "its notes as plain text: " + (found ? found->notes : ""));
    // P-092: a beta install is offered the final release after it, with the release's package.
    found = select_newer(listing("9.9.9", "x", std::string(kRelease)), "2.0.8-beta.1", kRelease, kAsset, is_list);
    check(is_list && found && found->version == "9.9.9" && found->manifest_url.ends_with("/manifest"),
          "a release after a beta install is offered to it");
    check(!select_newer(listing("9.9.9", "x"), "2.0.8-beta.1", kRelease, kAsset, is_list),
          "a release is offered only with the release's package");
    check(!select_newer(listing("9.9.9-beta.1", "x"), "2.0.8", kRelease, kAsset, is_list) && is_list,
          "a beta is not offered to a release install");
    check(takes("2.0.8-beta.1", "2.0.8") && takes("2.0.8-beta.1", "2.0.9-beta.1") && takes("2.0.8", "2.0.9") &&
              !takes("2.0.8", "2.0.9-beta.1"),
          "channels: a beta takes betas and releases, a release takes releases");
    check(!select_newer(listing("2.0.7-beta.1", "x"), "2.0.8-beta.1", kRelease, kAsset, is_list), "an older beta is not offered");
    // The beta's player is later offered the true 2.0.0 (with the release's package); a 1.0.2 player is not offered the beta, and
    // a beta is not offered again to the player of that beta.
    found = select_newer(listing("2.0.0", "x", std::string(kRelease)), "2.0.0-beta.1", kRelease, kAsset, is_list);
    check(is_list && found && found->version == "2.0.0", "a 2.0.0-beta.1 install is offered 2.0.0");
    check(!select_newer(listing("2.0.0-beta.1", "x"), "1.0.2", kRelease, kAsset, is_list) && is_list && !takes("1.0.2", "2.0.0-beta.1"),
          "a 1.0.2 install is not offered 2.0.0-beta.1");
    found = select_newer(listing("2.0.0", "x", std::string(kRelease)), "1.0.2", kRelease, kAsset, is_list);
    check(is_list && found && found->version == "2.0.0", "a 1.0.2 install is offered 2.0.0");
    check(!select_newer(listing("2.0.0-beta.1", "x"), "2.0.0-beta.1", kRelease, kAsset, is_list), "a beta is not offered to its own install");
    check(!select_newer("{\"message\": \"API rate limit exceeded\"}", "2.0.8-beta.1", kRelease, kAsset, is_list) && !is_list,
          "a rate limit's message is no listing");
    check(!select_newer("<html>Sign in to the network</html>", "2.0.8-beta.1", kRelease, kAsset, is_list) && !is_list, "a captive portal's page is no listing");
    check(!select_newer("[1, \"text\", null, {\"tag_name\": 5, \"assets\": [7, null]}]", "2.0.8-beta.1", kRelease, kAsset, is_list) && is_list,
          "items that are not releases are passed over");
    std::string plain = listing("9.9.9-beta.1", "x");
    for (std::size_t at; (at = plain.find("https://example.org")) != std::string::npos;) plain.replace(at, 5, "http");
    check(!select_newer(plain, "2.0.8-beta.1", kRelease, kAsset, is_list), "a release not served over HTTPS is not offered");
    check(plain_notes(std::string(3000, 'a'), 1500).size() <= 1500u + 4u, "notes are cut at their limit");

    // The notes in the game's notice. With a summary block: that block alone, whole, to its last line.
    {
        const std::string support = "Nebula will always be free. If you'd like to support keepvaibin, you can do so at https://keepvaibin.com/donate";
        std::string changes, shown;
        for (int i = 1; i <= 20; ++i) {
            changes += "* **Change " + std::to_string(i) + "** mends something that players of Nebula saw.\n";
            shown += "- Change " + std::to_string(i) + " mends something that players of Nebula saw.\n";
        }
        const std::string intro = "> ## Join the Nebula Discord\n> **https://discord.gg/2fJEdhAw2f**\n\nA long introduction.\n\n";
        const std::string block = "<!-- nebula-summary -->\n" + changes + "\n" + support + "\n<!-- /nebula-summary -->\n";
        const std::string wanted = shown + "\n" + support;
        check(wanted.size() > 1000u && wanted.size() <= 1500u, "the summary is longer than the old 400 characters and 8 lines");
        const auto in_game = [](const std::string& body) {
            using namespace galaxy::ui;
            const std::string notes = plain_notes(body, kNotesUnits);
            const std::u32string code_points =
                notice_code_points(notice_notes(notes, kNotesUnits, kNotesLines), kNotesUnits, kNotesLines);  // launcher_offer_update
            std::string shown_text;
            for (const char32_t code : code_points) shown_text += static_cast<char>(code);  // the body is plain ASCII
            return std::pair(notes, shown_text);
        };
        auto [notes, game] = in_game(intro + block + "\n## Downloads\n\nMore.\n");
        check(notes == wanted, "a body's summary block is its notes, whole: " + notes);
        check(game == wanted, "and reaches the notice whole, the support line at its end: " + game);
        check(plain_notes(block + intro, 1500) == wanted, "a block at the very top");
        std::string windows = intro + block;
        for (std::size_t at = 0; (at = windows.find('\n', at)) != std::string::npos; at += 2u) windows.insert(at, 1u, '\r');
        check(plain_notes(windows, 1500) == wanted, "Windows line ends");
        check(plain_notes("A<!--nebula-summary-->B<!--   /nebula-summary\t-->C", 1500) == "B", "the marks' inner spaces do not matter");
        check(plain_notes("<!-- nebula-summary -->One<!-- /nebula-summary --><!-- nebula-summary -->Two<!-- /nebula-summary -->", 1500) == "One",
              "the first block counts");
        check(plain_notes("Top\n<!-- nebula-summary -->\nRest", 1500) == plain_notes("Top\n\nRest", 1500),
              "a block without its end is no block, and its mark is not shown: " + plain_notes("Top\n<!-- nebula-summary -->\nRest", 1500));
        check(plain_notes("Top <!-- /nebula-summary -->end<!-- nebula-summary --> tail", 1500) == "Top end tail", "nor is an end before its start");
        check(plain_notes("Top<!-- nebula-summary-old -->x<!-- /nebula-summary -->", 1500) == "Topx", "another name is another comment");
        check(plain_notes("Top<!-- nebula-summary --> \n<!-- /nebula-summary -->", 1500).empty(), "an empty block has no notes");
        check(plain_notes("<!-- nebula-summary -->See [the page](https://example.org/n).<!-- /nebula-summary -->", 1500) ==
                  "See the page (https://example.org/n).",
              "a link in the block is shown as text");
        check(plain_notes("One<!-- a\nnote -->\nTwo <!-- open", 1500) == "One\nTwo <!-- open", "a comment is never shown");
    }
    // Without a block and past the limit: ended after a line or a sentence, never inside a word.
    {
        const std::string sentence = "This release mends the water of the seventh galaxy. ";
        std::string text;
        while (text.size() < 4000u) text += sentence;
        const std::string cut = plain_notes(text, 1500);
        const std::string kept = cut.substr(0, cut.rfind('\n'));
        check(cut.ends_with("\n\xE2\x80\xA6") && kept.size() > 1500u - sentence.size() - 2u && kept.size() <= 1498u && text.starts_with(kept) &&
                  kept.ends_with("galaxy."),
              "long notes end after a sentence: " + kept.substr(kept.size() > 40u ? kept.size() - 40u : 0u));
        std::string words;
        while (words.size() < 4000u) words += "seven words that never end a sentence ";
        const std::string worded = plain_notes(words, 1500);
        const std::string whole = worded.substr(0, worded.rfind('\n'));
        check(words.starts_with(whole) && words[whole.size()] == ' ' && whole.size() > 1480u, "and without a sentence's end after a word");
        std::string list;
        for (int i = 0; i < 100; ++i) list += "* Item " + std::to_string(i) + " of the list\n";
        const std::string listed = plain_notes(list, 1500);
        check(listed.substr(0, listed.rfind('\n')).ends_with(" of the list"), "a list ends after a whole item");
    }

    // Crypto.
    {
        detail::Sha256 sha;
        sha.update("abc", 3);
        const auto d = sha.finish();
        check(d[0] == 0xbau && d[1] == 0x78u && d[31] == 0xadu, "SHA-256 of abc (FIPS 180-4 vector)");
        detail::Sha256 empty;
        const auto e = empty.finish();
        check(e[0] == 0xe3u && e[1] == 0xb0u && e[31] == 0x55u, "SHA-256 of nothing");
    }
    detail::set_release_key_for_tests(kTestModulus);
    check(verify_signature(kSignedText, kSignedTextSignature), "an RSA SHA-256 signature made by .NET verifies");
    check(!verify_signature(std::string(kSignedText) + " ", kSignedTextSignature), "a changed text does not");
    std::string bad(kSignedTextSignature);
    bad[10] = bad[10] == 'A' ? 'B' : 'A';
    check(!verify_signature(kSignedText, bad) && !verify_signature(kSignedText, "not base64!"), "a changed or malformed signature does not");
    if (argc > 1) {
        const std::string xml = read_file(argv[1]);
        const std::size_t a = xml.find("<Modulus>"), b = xml.find("</Modulus>");
        check(a != std::string::npos && b != std::string::npos && xml.substr(a + 9, b - a - 9) == detail::release_key_modulus(),
              "the built-in release key is installer/release-public-key.xml's");
    }

    // The service.
    const std::filesystem::path data = std::filesystem::temp_directory_path() / ("nebula-update-tests-" + std::to_string(std::rand()));
    std::filesystem::remove_all(data);  // what a run that was ended left there
    std::filesystem::create_directories(data);
    detail::set_data_directory_for_tests(data);
    detail::set_transport_for_tests(&g_transport);
    const std::string installed = "2.0.8-beta.1";

    g_transport.releases = listing("9.9.9-beta.1", "fresh");
    galaxy::update::begin(installed);
    auto start = Clock::now();
    // The budget is the product's own (kFreshBudgetMs); here the answer is waited for with a budget no busy machine
    // runs out, and what is asked is that the answer is offered when it comes.
    auto offer_now = offer(kLongBudgetMs);
    long long waited = ms_since(start);
    check(offer_now && offer_now->notes == "fresh", "a fresh answer inside the budget is offered at this start");
    finish();
    check(g_transport.requests == 1, "one start, one request");
    detail::reset_for_tests();
    galaxy::update::begin(installed);
    start = Clock::now();
    offer_now = offer(kLongBudgetMs);
    waited = ms_since(start);
    check(g_transport.requests == 1 && offer_now && offer_now->notes == "fresh" && waited < kLongBudgetMs / 2,
          "within the hour after an answer no request is made; the kept answer at once, not after the budget (" +
              std::to_string(waited) + " ms of " + std::to_string(kLongBudgetMs) + ")");
    detail::reset_for_tests();

    write_cache(data, "{\"checkedUtc\": \"2020-01-01T00:00:00.0000000Z\"}");
    g_transport.releases = listing("9.9.9-beta.1", "late");
    g_transport.hold_listing(true);
    galaxy::update::begin(installed);
    start = Clock::now();
    offer_now = offer(kFreshBudgetMs);
    waited = ms_since(start);
    // The answer is held, so it cannot have come: the offer is empty if it waited its budget and no longer. How much
    // later than the budget it returned is no verdict (a busy machine runs the waiter late).
    check(!offer_now && waited >= kFreshBudgetMs - 20,
          "an answer after the budget is not waited for (" + std::to_string(waited) + " ms)");
    g_transport.hold_listing(false);
    finish();
    detail::reset_for_tests();
    const int before_late = g_transport.requests;
    galaxy::update::begin(installed);
    offer_now = poll();
    check(offer_now && offer_now->notes == "late" && g_transport.requests == before_late,
          "the late answer is offered at the next start, with no request");
    detail::reset_for_tests();

    std::string kept = read_file(data / "update-check.json");
    const std::size_t stamp = kept.find("\"checkedUtc\": \"") + 15;
    kept.replace(stamp, 20, "2020-01-01T00:00:00Z");
    write_cache(data, kept);
    g_transport.offline = true;
    galaxy::update::begin(installed);
    start = Clock::now();
    offer_now = offer(kLongBudgetMs);
    waited = ms_since(start);
    check(offer_now && offer_now->notes == "late" && waited < kLongBudgetMs / 2,
          "offline the wait ends at once, not after the budget, and the kept answer is offered (" + std::to_string(waited) +
              " ms of " + std::to_string(kLongBudgetMs) + ")");
    finish();
    check(read_file(data / "update-check.json").find("2020-01-01T00:00:00Z") != std::string::npos,
          "a failed check keeps the last answer and its time");
    g_transport.offline = false;
    detail::reset_for_tests();

    kept = read_file(data / "update-check.json");
    kept.replace(kept.find("2020-01-01T00:00:00Z"), 20, "2099-01-01T00:00:00Z");
    write_cache(data, kept);
    const int before_future = g_transport.requests;
    galaxy::update::begin(installed);
    finish();
    check(g_transport.requests == before_future + 1, "an answer dated after now is checked again");

    check(skip("9.9.9-beta.1") && !poll(), "a skipped version is not offered");
    detail::reset_for_tests();
    galaxy::update::begin(installed);
    check(!poll(), "nor at the next start");
    detail::reset_for_tests();
    write_cache(data, "{\"checkedUtc\": \"2099-01-01T00:00:00Z\", \"update_check\": false}");
    galaxy::update::begin(installed);
    check(!poll() && g_transport.requests == before_future + 1, "the check turned off offers nothing and asks nothing");

    // Held by another program at the start: not read as the defaults (check on, nothing skipped), and so not written over by
    // them once the other program has let go.
    detail::reset_for_tests();
    write_cache(data, "{\"checkedUtc\": \"2020-01-01T00:00:00Z\", \"update_check\": false, \"skipped\": \"9.9.9-beta.1\"}");
    bool held_it = false;
    {
        const galaxy::test::Held held(data / "update-check.json");
        held_it = held.ok();
        if (held_it) {
            galaxy::update::begin(installed);
            finish();
            check(g_transport.requests == before_future + 1 && !check_enabled(), "a held update-check.json is not read as check on");
            check(!skip("9.9.9-beta.2"), "a skip is not kept while update-check.json is held, and says so");
        }
    }
    if (held_it) {
        check(skip("9.9.9-beta.2"), "a skip is kept once update-check.json is free");
        const std::string after = galaxy::test::bytes_of(data / "update-check.json");
        check(after.find("\"update_check\": false") != std::string::npos && after.find("9.9.9-beta.2") != std::string::npos,
              "what a held update-check.json said is not written over with the defaults");
    }
    detail::reset_for_tests();
    write_cache(data, "{\"checkedUtc\": \"2099-01-01T00:00:00Z\", \"update_check\": false}");
    galaxy::update::begin(installed);

    // The notice's answers as the player gives them: a key or the pointer (launcher.cpp), and what the next starts offer.
    {
        using galaxy::ui::launcher_choose;
        using galaxy::ui::launcher_key;
        using galaxy::ui::launcher_offer_update;
        using galaxy::ui::launcher_open_notice;
        using galaxy::ui::launcher_poll;
        using galaxy::ui::launcher_visible;
        using galaxy::ui::LauncherModel;
        constexpr std::uintptr_t kEscape = 0x1Bu, kReturn = 0x0Du, kRight = 0x27u;
        const std::filesystem::path file = data / "update-check.json";
        const auto skipped = [&file] { return read_file(file).find("\"skipped\"") != std::string::npos; };
        // A start of 2.0.1 with `newest` released; `checked`: the last answer is over an hour old.
        const auto start_offers = [&](const std::string& newest, bool checked) {
            detail::reset_for_tests();
            g_transport.releases = listing(newest, "n", std::string(kRelease));
            if (checked) {
                std::string text = read_file(file);
                text.replace(text.find("\"checkedUtc\": \"") + 15, 20, "2020-01-01T00:00:00Z");
                write_cache(data, text);
            }
            galaxy::update::begin("2.0.1");
            const auto release = offer(kLongBudgetMs);
            finish();
            if (release) launcher_offer_update(release->version, release->notes, true);
            return release ? release->version : std::string("nothing");
        };
        const auto press = [](std::uintptr_t key) { return launcher_key(key, false, false); };
        const auto closed = [] { return !launcher_visible() && launcher_poll() == LauncherModel::kChoicePlay; };

        write_cache(data, "{\"checkedUtc\": \"2020-01-01T00:00:00Z\"}");
        check(start_offers("2.0.2", false) == "2.0.2" && launcher_open_notice() && press(kEscape) && closed() && !skipped(),
              "Escape closes the notice and skips nothing");
        check(start_offers("2.0.2", false) == "2.0.2" && launcher_open_notice() && press(kRight) && press(kRight) && press(kReturn) &&
                  closed() && !skipped(),
              "Later closes the notice and skips nothing");
        check(start_offers("2.0.2", false) == "2.0.2" && launcher_open_notice(), "the next start offers it again");
        launcher_choose(LauncherModel::NoticeLater);
        check(closed() && !skipped(), "Later by the pointer as well");
        check(launcher_open_notice() && press(kReturn) && launcher_poll() == LauncherModel::kChoiceUpdate && !skipped(), "Update skips nothing");

        // Held as the player skips: the notice closes, the log says why the next start asks again.
        bool holds = false;
        {
            const std::string before = galaxy::test::bytes_of(file);
            std::ostringstream log;
            std::streambuf* const console = std::cerr.rdbuf(log.rdbuf());
            {
                const galaxy::test::Held held(file);
                holds = held.ok();
                if (holds && launcher_open_notice()) launcher_choose(LauncherModel::NoticeSkip);
            }
            std::cerr.rdbuf(console);
            if (holds) {
                check(closed(), "a skip that cannot be kept closes the notice too");
                check(galaxy::test::bytes_of(file) == before && log.str().find("the next start offers it again") != std::string::npos,
                      "nothing is written, and the log says that the next start asks again");
                check(start_offers("2.0.2", false) == "2.0.2", "which it does");
            }
        }

        check(launcher_open_notice() && press(kRight) && press(kReturn) && closed(), "Skip this version closes the notice as Later does");
        check(read_file(file).find("\"skipped\": \"2.0.2\"") != std::string::npos, "and update-check.json keeps the version");
        check(!poll() && start_offers("2.0.2", false) == "nothing" && start_offers("2.0.2", true) == "nothing",
              "no later start offers a skipped 2.0.2, from the kept answer or a new one");
        check(check_now("2.0.1"), "Check for updates by hand");
        finish();
        const auto by_hand = galaxy::update::found();
        check(check_state() == CheckState::Available && by_hand && by_hand->version == "2.0.2" && !poll(),
              "shows a skipped 2.0.2 as available, and a start still does not offer it");
        check(start_offers("2.0.3", true) == "2.0.3", "a start offers 2.0.3");
        check(launcher_open_notice(), "in its notice");
        launcher_choose(LauncherModel::NoticeSkip);
        check(closed() && read_file(file).find("\"skipped\": \"2.0.3\"") != std::string::npos && start_offers("2.0.3", false) == "nothing",
              "Skip this version by the pointer skips 2.0.3");
        check(start_offers("2.0.4", true) == "2.0.4" && launcher_open_notice() && press(kRight) && launcher_key(0u, false, true) && closed() &&
                  read_file(file).find("\"skipped\": \"2.0.4\"") != std::string::npos,
              "and by a controller's A 2.0.4");
        detail::reset_for_tests();
        write_cache(data, "{\"checkedUtc\": \"2099-01-01T00:00:00Z\", \"update_check\": false}");
        galaxy::update::begin(installed);
    }

    // The settings: the switch, CHECK NOW and the state they show.
    check(!check_enabled(), "the switch reads update-check.json");
    set_check_enabled(true);
    check(check_enabled() && read_file(data / "update-check.json").find("update_check") == std::string::npos,
          "turned on, update-check.json leaves the key out");
    set_check_enabled(false);
    check(!check_enabled() && read_file(data / "update-check.json").find("\"update_check\": false") != std::string::npos,
          "turned off, update-check.json says so");
    g_transport.releases = listing("9.9.9-beta.1", "now");
    const int before_now = g_transport.requests;
    check(check_now(installed), "CHECK NOW starts a check with the switch off and the answer under an hour old");
    finish();
    const auto now_offer = poll();
    check(g_transport.requests == before_now + 1 && check_state() == CheckState::Available && now_offer && now_offer->notes == "now",
          "its answer is offered");
    g_transport.releases = "[]";
    check(check_now(installed), "CHECK NOW again once the first has ended");
    finish();
    check(check_state() == CheckState::UpToDate && !poll(), "nothing newer: up to date");
    g_transport.offline = true;
    check(check_now(installed), "CHECK NOW offline");
    finish();
    check(check_state() == CheckState::Failed, "no listing: the check failed");
    g_transport.offline = false;
    g_transport.hold_listing(true);
    check(check_now(installed) && check_state() == CheckState::Checking && !check_now(installed),
          "a running check shows as checking and is not started twice");
    g_transport.hold_listing(false);
    finish();
    detail::reset_for_tests();

    // The signed manifest's rules without a signature (detail::manifest_takes): the asset ties it to this build.
    {
        const std::string sha(kPackageSha);
        const std::string ok_text = "version=9.9.9-beta.1\r\nsha256=" + sha + "\r\nsize=27\r\nasset=Nebula-Beta-Test.pkg\r\n";
        const detail::Manifest ok = detail::parse_manifest(ok_text);
        check(ok.version == "9.9.9-beta.1" && ok.sha256 == sha && ok.size == 27u && ok.asset == kAsset,
              "a manifest's version, SHA-256, size and asset are read (CR LF lines)");
        check(detail::manifest_takes(ok, "9.9.9-beta.1", installed, kAsset), "a manifest of this release and this build's asset is taken");
        check(!detail::manifest_takes(ok, "9.9.9-beta.1", installed, "Nebula-Test.pkg"),
              "a manifest signed for another asset (platform or channel) is refused");
        check(!detail::manifest_takes(detail::parse_manifest("version=9.9.9-beta.1\nsha256=" + sha + "\nsize=27\n"), "9.9.9-beta.1", installed, kAsset),
              "a manifest without an asset is refused");
        check(!detail::manifest_takes(ok, "9.9.9-beta.1", installed, ""), "no asset for this build takes no manifest");
        check(!detail::manifest_takes(ok, "9.9.9-beta.2", installed, kAsset) && !detail::manifest_takes(ok, "9.9.9-beta.1", "9.9.9-beta.1", kAsset),
              "a manifest of another or a not newer version is refused");
    }

    // The install: the signed manifest decides.
    write_cache(data, "{\"checkedUtc\": \"2020-01-01T00:00:00Z\"}");
    g_transport.releases = listing("9.9.9-beta.1", "notes");
    galaxy::update::begin(installed);
    const auto release = offer(kLongBudgetMs);
    const auto wait_install = [] {
        InstallState state = InstallState::Idle;
        // The install's end is waited for itself; a state that is not an end is returned only when it never came.
        (void)galaxy::test_wait(
            [&] {
                state = install_progress().state;
                return state == InstallState::Restart || state == InstallState::Failed || state == InstallState::Canceled;
            },
            std::chrono::milliseconds(10));
        return state;
    };
    const std::string asset_line = "asset=" + std::string(kAsset) + "\n";
    g_transport.manifest = "version=9.9.9-beta.1\nsha256=" + std::string(kPackageSha) + "\nsize=" + std::to_string(kPackage.size()) + "\n";
    g_transport.signature = std::string(kManifestNoAssetSignature) + "\n";
    g_transport.package = std::string(kPackage);
    check(release && start_install(*release) && wait_install() == InstallState::Failed && g_installed_package.empty(),
          "a validly signed manifest that names no asset is refused");
    g_transport.manifest += asset_line;
    g_transport.signature = std::string(kManifestSignature) + "\n";
    check(release && start_install(*release) && wait_install() == InstallState::Restart && read_file(g_installed_package) == kPackage,
          "a package matching its signed manifest is installed");
    g_installed_package.clear();
    g_transport.manifest =
        "version=2.0.1-beta.1\nsha256=" + std::string(kPackageSha) + "\nsize=" + std::to_string(kPackage.size()) + "\n" + asset_line;
    g_transport.signature = std::string(kReplayedSignature);
    check(release && start_install(*release) && wait_install() == InstallState::Failed && g_installed_package.empty(),
          "a signed manifest of an older version under this release is refused (replay, downgrade)");
    g_transport.manifest = "version=9.9.9-beta.1\nsha256=" + std::string(kPackageSha) + "\nsize=" + std::to_string(kPackage.size()) + "\n" + asset_line;
    g_transport.signature = std::string(kManifestSignature);
    // I-10: a line that breaks again and again goes on from what came; one that goes for good keeps it for the next try.
    detail::set_install_waits_for_tests({1u, 1u, 1u});
    g_installed_package.clear();
    std::error_code gone;
    std::filesystem::remove_all(data / "update-staging", gone);
    g_transport.breaks_after = 5;
    check(release && start_install(*release) && wait_install() == InstallState::Restart && read_file(g_installed_package) == kPackage,
          "a line that breaks every five bytes still brings the whole package");
    check(g_transport.served == kPackage.size(), "and no byte is read twice");
    g_installed_package.clear();
    std::filesystem::remove_all(data / "update-staging", gone);
    g_transport.served = 0;
    g_transport.line_gone = 12;
    check(release && start_install(*release) && wait_install() == InstallState::Failed &&
              install_progress().error.find("the connection broke") != std::string::npos,
          "a line that goes for good is said as offline, not as a wrong file");
    check(read_file(data / "update-staging" / "update-9.9.9-beta.1.partial") == kPackage.substr(0, 12), "what came is kept");
    g_transport.line_gone = SIZE_MAX;
    check(release && start_install(*release) && wait_install() == InstallState::Restart && g_transport.served == kPackage.size() &&
              read_file(g_installed_package) == kPackage,
          "the next try goes on from it");
    // The server's file ends short of the signed size: a try brings what there is and the next one is told that there is no more.
    g_installed_package.clear();
    std::filesystem::remove_all(data / "update-staging", gone);
    g_transport.package = std::string(kPackage.substr(0, kPackage.size() - 1u));
    g_transport.breaks_after = kPackage.size();
    g_transport.served = 0;
    g_transport.downloads = 0;
    check(release && start_install(*release) && wait_install() == InstallState::Failed && g_installed_package.empty() &&
              install_progress().error.find("does not match") != std::string::npos && g_transport.served == 2u * g_transport.package.size(),
          "a server's file that is shorter than the signed one is a wrong file, after two whole downloads (" +
              std::to_string(g_transport.downloads) + " tries)");
    g_transport.package = std::string(kPackage);
    g_transport.breaks_after = SIZE_MAX;
    g_installed_package.clear();
    std::filesystem::remove_all(data / "update-staging", gone);
    g_transport.refuses = 404;
    g_transport.downloads = 0;
    check(release && start_install(*release) && wait_install() == InstallState::Failed &&
              install_progress().error.find("the server answered 404") != std::string::npos && g_transport.downloads == 1,
          "a refusal is said at once");
    g_transport.refuses = 0;
    g_transport.downloads = 0;
    detail::set_free_space_for_tests(10);
    check(release && start_install(*release) && wait_install() == InstallState::Failed &&
              install_progress().error.find("not enough room") != std::string::npos && g_transport.downloads == 0,
          "too little room is said before the download");
    detail::set_free_space_for_tests(UINT64_MAX);
    g_transport.package = "nebula package 9.9.9-beta.X";
    check(release && start_install(*release) && wait_install() == InstallState::Failed && g_installed_package.empty(),
          "a package that is not the signed bytes is refused");
    check(install_progress().error.find("does not match") != std::string::npos && g_transport.downloads == 2,
          "as a wrong file, after one more try from the start");
    g_transport.manifest += "extra=1\n";
    check(release && start_install(*release) && wait_install() == InstallState::Failed, "a manifest changed after signing is refused");
    detail::reset_for_tests();
    detail::set_release_key_for_tests({});
    check(!verify_signature(kSignedText, kSignedTextSignature), "the release key does not take the test key's signature");

    // The copy of the player's files before an update (Nebula Setup makes the same one on Windows).
    {
        namespace fs = std::filesystem;
        const fs::path root = data / "player";
        const auto write = [](const fs::path& file, std::string_view text) {
            std::error_code made;
            fs::create_directories(file.parent_path(), made);
            std::ofstream(file, std::ios::binary) << text;
        };
        std::error_code missing;
        write(root / "saves" / "GameData.bin", "a save");
        write(root / "settings" / "config.ini", "look=original");
        write(root / "stats.ini", "time=1");
        write(root / "content" / "game.pak", "the game");
        write(root / "mods" / "one" / "options.json", "{}");
        write(root / "mods" / "one" / "big.bin", std::string((1u << 20u) + 1u, 'x'));
        // The copies, newest first; `age` makes one look `hours` old.
        const auto copies = [&] {
            std::vector<std::pair<fs::file_time_type, fs::path>> found;
            for (const fs::directory_entry& entry : fs::directory_iterator(root / "update-backup")) found.emplace_back(entry.last_write_time(), entry.path());
            std::sort(found.begin(), found.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
            std::vector<fs::path> paths;
            for (const auto& [time, path] : found) paths.push_back(path);
            return paths;
        };
        const auto age = [&](const fs::path& copy, int hours) {
            fs::last_write_time(copy, fs::file_time_type::clock::now() - std::chrono::hours(hours), missing);
        };
        detail::keep_player_data(root, "2.0.0");
        check(copies().size() == 1u && copies()[0].filename().string().rfind("2.0.0_", 0) == 0, "a copy named for the running version and the time");
        const fs::path aside = copies().empty() ? root / "none" : copies()[0];
        check(read_file(aside / "saves" / "GameData.bin") == "a save" && read_file(aside / "settings" / "config.ini") == "look=original" &&
                  read_file(aside / "stats.ini") == "time=1" && read_file(aside / "mods" / "one" / "options.json") == "{}",
              "the saves, the settings and the mods' small files are copied");
        check(!fs::exists(aside / "content", missing) && !fs::exists(aside / "mods" / "one" / "big.bin", missing) && copies().size() == 1u,
              "the prepared game and large files are not, and no half copy is left");
        write(root / "saves" / "GameData.bin", "a later save");
        age(aside, 48);
        detail::keep_player_data(root, "2.0.0");
        check(copies().size() == 2u && read_file(copies()[0] / "saves" / "GameData.bin") == "a later save" &&
                  read_file(aside / "saves" / "GameData.bin") == "a save",
              "a second update from the same version keeps a copy of the later saves too, and the first");
        const fs::path second = copies()[0];
        age(second, 47);
        detail::keep_player_data(root, "2.0.0");
        check(copies().size() == 2u && !fs::exists(second, missing) && fs::exists(aside, missing),
              "with nothing changed the new copy takes the place of the one before, not of an older one");
        age(copies()[0], 46);
        write(root / "update-backup" / "my copy" / "GameData.bin", "the player's own");
        write(root / "update-backup" / "1.9.0" / "saves" / "GameData.bin", "from before the times in the names");
        age(root / "update-backup" / "1.9.0", 100);
        age(root / "update-backup" / "my copy", 200);
        write(root / "saves" / "GameData.bin", "a third save");
        detail::keep_player_data(root, "2.1.0");
        check(!fs::exists(root / "update-backup" / "1.9.0", missing) && fs::exists(aside, missing) && copies().size() == 4u &&
                  fs::exists(root / "update-backup" / "my copy", missing),
              "the three newest copies stay; a folder of the player's own is left");
        detail::keep_player_data(root, "../out");
        check(!fs::exists(root / "out", missing), "a version is never a path");
        detail::keep_player_data(data / "nothing-here", "2.0.0");
        check(!fs::exists(data / "nothing-here", missing), "no data folder, no copy");
    }

    // P-125: install.sh's folder updated in place by the game (the Linux update outside an AppImage).
    {
        namespace fs = std::filesystem;
        std::error_code ignored;
        const fs::path root = data / "folder-install";
        const auto write = [](const fs::path& file, std::string_view text) {
            std::error_code made;
            fs::create_directories(file.parent_path(), made);
            std::ofstream(file, std::ios::binary) << text;
        };
        const auto make_install = [&] {
            std::error_code gone;
            fs::remove_all(root, gone);
            write(root / "versions" / "2.0.0" / "nebula", "old program");
            write(root / "versions" / "1.9.0" / "nebula", "older program");
            write(root / "current.json", "{\n  \"version\": \"2.0.0\",\n  \"previous\": \"1.9.0\"\n}\n");
            write(root / "nebula-launch", "old launcher");
            write(root / "uninstall.sh", "old uninstaller");
            write(root / "content" / "game.pak", "the game");
        };
        const fs::path package = data / "folder-package" / "Nebula-2.1.0-Linux-x86_64";
        write(package / "support" / "VERSION", "2.1.0\n");
        write(package / "support" / "nebula-launch", "new launcher");
        write(package / "support" / "uninstall.sh", "new uninstaller");
        write(package / "files" / "nebula", "new program");
        write(package / "files" / "luma" / "mods" / "kit.luma", "a mod");
        make_install();
        check(detail::versioned_root(root / "versions" / "2.0.0") == root, "a program in versions/<version> beside current.json is a folder install");
        check(detail::versioned_root(data / "elsewhere").empty(), "a program in no such folder is not one");
        std::string why;
        check(restart_launcher(root / "versions" / "2.0.0").empty(), "no update: a restart is the same program again");
        // What the player put under versions/: a folder of their own, and a file beside an old version's program.
        write(root / "versions" / "1.9.0" / "nebula-import", "older importer");
        write(root / "versions" / "1.9.0" / "my notes.txt", "the player's");
        write(root / "versions" / "screenshots" / "star.png", "a picture");
        write(package / "files" / "README.md", "read me");
        write(package / "files" / "nebula-import", "new importer");
        const bool took = detail::install_versioned(root, package, "2.0.0", why);
        check(took, "the folder install takes the package (" + why + ")");
        check(restart_launcher(root / "versions" / "2.0.0") == root / "nebula-launch",
              "after the update a restart of the running program goes through nebula-launch, which starts the new version");
        check(restart_launcher(root / "versions" / "2.1.0").empty() && restart_launcher(data / "elsewhere").empty(),
              "the new version itself, and a program in no folder install, restart as they are");
        check(read_file(root / "versions" / "2.1.0" / "nebula") == "new program" &&
                  read_file(root / "versions" / "2.1.0" / "luma" / "mods" / "kit.luma") == "a mod",
              "the new version's files are in versions/2.1.0");
        check(read_file(root / "current.json") == "{\n  \"version\": \"2.1.0\",\n  \"previous\": \"2.0.0\"\n}\n",
              "current.json names the new version, the running one as previous (nebula-launch starts the new one)");
        check(read_file(root / "versions" / "2.0.0" / "nebula") == "old program", "the running version stays");
        check(!fs::exists(root / "versions" / "1.9.0" / "nebula", ignored) && !fs::exists(root / "versions" / "1.9.0" / "nebula-import", ignored),
              "an older version's files go, as install.sh's update removes them");
        check(read_file(root / "versions" / "1.9.0" / "my notes.txt") == "the player's" &&
                  read_file(root / "versions" / "screenshots" / "star.png") == "a picture",
              "what the player put under versions/ stays");
        check(read_file(root / "versions" / "2.1.0" / "nebula-files.txt").find("luma/mods/kit.luma\n") != std::string::npos,
              "the new version has the list of its files");
        check(read_file(root / "nebula-launch") == "new launcher" && read_file(root / "uninstall.sh") == "new uninstaller",
              "the launcher and the uninstaller are the new package's");
        check(read_file(root / "content" / "game.pak") == "the game", "the game is kept");
        check(!fs::exists(root / "versions" / "2.1.0.new", ignored), "no half-made version is left");

        // The same folder install updated again from the older version, the newer one's folder still there with a file of the player's.
        write(root / "versions" / "2.1.0" / "mine" / "kept.txt", "kept");
        write(root / "current.json", "{\n  \"version\": \"2.0.0\",\n  \"previous\": \"2.1.0\"\n}\n");
        check(detail::install_versioned(root, package, "2.0.0", why) && read_file(root / "versions" / "2.1.0" / "mine" / "kept.txt") == "kept" &&
                  read_file(root / "versions" / "2.1.0" / "nebula") == "new program" && !fs::exists(root / "versions" / "2.1.0.old", ignored),
              "a version put in again keeps what else lay in its folder (" + why + ")");

        // A package without its program: nothing changes, the running version still the one started.
        make_install();
        fs::remove_all(package / "files", ignored);
        check(!detail::install_versioned(root, package, "2.0.0", why) &&
                  read_file(root / "current.json").find("\"version\": \"2.0.0\"") != std::string::npos &&
                  read_file(root / "nebula-launch") == "old launcher" && !fs::exists(root / "versions" / "2.1.0", ignored),
              "a package that is not whole changes nothing");
        // A package of the running version, or one whose version is a path: refused.
        write(package / "files" / "nebula", "new program");
        write(package / "support" / "VERSION", "2.0.0\n");
        check(!detail::install_versioned(root, package, "2.0.0", why), "a package of the running version is refused");
        write(package / "support" / "VERSION", "../2.1.0\n");
        check(!detail::install_versioned(root, package, "2.0.0", why) && !fs::exists(root / "2.1.0", ignored),
              "a version that names a path out of versions/ is refused");
    }

    std::error_code ignored;
    std::filesystem::remove_all(data, ignored);
    std::printf("%s: %d update core checks, %d failed\n", g_failures == 0 ? "PASS" : "FAILED", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
