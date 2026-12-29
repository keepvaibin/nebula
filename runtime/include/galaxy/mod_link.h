// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// Links that install a mod with one click: GameBanana's 1-Click and Nebula's own releases, given to the nebula: protocol.
//
//   nebula:https://gamebanana.com/mmdl/<file>                      GameBanana, <file> a number
//   nebula:https://gamebanana.com/mmdl/<file>,<type>,<item>        <type> letters ("Mod"), <item> a number
//   nebula:https://github.com/keepvaibin/<repo>/releases/download/<tag>/<name>.luma
//
// Any page or program can send a link, so nothing else is taken: no other host, port, user name, query, fragment, percent
// sign, "..", backslash or space, and only https. A link never downloads by itself: the player is asked first
// (native_settings.cpp), with the host and file shown as they are here. Windows' starter reads the link with this file too
// (installer/native/common.cpp), so what it hands on and what the game takes are the same.
#pragma once

#include <algorithm>
#include <cstddef>
#include <optional>
#include <string>
#include <string_view>

namespace galaxy::mod_link {

inline constexpr std::string_view kScheme = "nebula:";
inline constexpr std::size_t kMost = 512u;  // a whole link

struct Link {
    std::string url;   // what is downloaded, made from the parts that were read (GameBanana's without type and item)
    std::string host;  // "gamebanana.com" or "github.com"
    std::string file;  // GitHub's file name; GameBanana's "mmdl/<file>", whose name is known once it answers
};

namespace detail {

constexpr char lower(char c) noexcept { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; }
constexpr bool digit(char c) noexcept { return c >= '0' && c <= '9'; }
constexpr bool letter(char c) noexcept { return lower(c) >= 'a' && lower(c) <= 'z'; }

// One to `most` characters, all of them `of`.
template <class Of>
constexpr bool all(std::string_view text, std::size_t most, Of of) noexcept {
    return !text.empty() && text.size() <= most && std::all_of(text.begin(), text.end(), of);
}
constexpr bool number(std::string_view text) noexcept { return all(text, 12u, digit) && text.front() != '0'; }
// A part of a GitHub address: letters, digits, - _ . and +, begun by a letter or digit (never "." or "..").
constexpr bool name(std::string_view text) noexcept {
    return all(text, 128u, [](char c) { return letter(c) || digit(c) || c == '-' || c == '_' || c == '.' || c == '+'; }) &&
           (letter(text.front()) || digit(text.front())) && text.find("..") == std::string_view::npos;
}
constexpr bool same(std::string_view text, std::string_view lowered) noexcept {
    return text.size() == lowered.size() &&
           std::equal(text.begin(), text.end(), lowered.begin(), [](char a, char b) { return lower(a) == b; });
}
constexpr bool ends(std::string_view text, std::string_view lowered) noexcept {
    return text.size() > lowered.size() && same(text.substr(text.size() - lowered.size()), lowered);
}
// `text` without `prefix` (ASCII letters in any case); nothing when it does not begin with it.
constexpr std::optional<std::string_view> after(std::string_view text, std::string_view prefix) noexcept {
    if (text.size() < prefix.size() || !same(text.substr(0u, prefix.size()), prefix)) return std::nullopt;
    return text.substr(prefix.size());
}
// The part up to the next '/', taken off `rest` with it.
constexpr std::string_view part(std::string_view& rest) noexcept {
    const std::size_t slash = rest.find('/');
    const std::string_view one = rest.substr(0u, slash);
    rest = slash == std::string_view::npos ? std::string_view() : rest.substr(slash + 1u);
    return one;
}

}  // namespace detail

// Whether `given` is a link to a web address: one of these, or one that is refused. Never a mod's own nebula:// link.
[[nodiscard]] constexpr bool names_a_web_address(std::string_view given) noexcept {
    std::optional<std::string_view> rest = detail::after(given, kScheme);
    if (!rest) return false;
    while (!rest->empty() && rest->front() == '/') rest->remove_prefix(1u);
    return detail::after(*rest, "http:").has_value() || detail::after(*rest, "https:").has_value();
}

// The link's download, or nothing when it is not exactly one of the forms above.
[[nodiscard]] inline std::optional<Link> parse(std::string_view given) {
    using namespace detail;
    if (given.size() > kMost) return std::nullopt;
    const std::optional<std::string_view> address = after(given, kScheme);
    if (!address) return std::nullopt;
    if (const auto path = after(*address, "https://gamebanana.com/mmdl/")) {
        std::string_view file = *path;
        if (const std::size_t comma = file.find(','); comma != std::string_view::npos) {
            const std::string_view rest = file.substr(comma + 1u);
            file = file.substr(0u, comma);
            const std::size_t second = rest.find(',');
            if (second == std::string_view::npos || !all(rest.substr(0u, second), 32u, letter) || !number(rest.substr(second + 1u))) {
                return std::nullopt;
            }
        }
        if (!number(file)) return std::nullopt;
        const std::string name = "mmdl/" + std::string(file);
        return Link{"https://gamebanana.com/" + name, "gamebanana.com", name};
    }
    if (const auto path = after(*address, "https://github.com/keepvaibin/")) {
        std::string_view rest = *path;
        const std::string_view repository = part(rest);
        if (!name(repository) || part(rest) != "releases" || part(rest) != "download") return std::nullopt;
        const std::string_view tag = part(rest);
        if (!name(tag) || !name(rest) || !ends(rest, ".luma")) return std::nullopt;
        return Link{"https://github.com/keepvaibin/" + std::string(repository) + "/releases/download/" + std::string(tag) + "/" +
                        std::string(rest),
                    "github.com", std::string(rest)};
    }
    return std::nullopt;
}

// The link as it is handed on: `given`'s own words where parse() took them, the scheme in small letters.
[[nodiscard]] inline std::string canonical(const Link& link) { return std::string(kScheme) + link.url; }

// Whether the download may go on to `to`, an address the server of `link` answered with: https, the usual port, and one of
// that site's own file servers (GameBanana's under gamebanana.com; GitHub's two for a release's files).
[[nodiscard]] inline bool follows(const Link& link, std::string_view to) {
    using namespace detail;
    const std::optional<std::string_view> rest = after(to, "https://");
    if (!rest || to.size() > 16384u) return false;
    const std::size_t slash = rest->find_first_of("/?#\\");
    if (slash == std::string_view::npos || (*rest)[slash] != '/') return false;
    const std::string_view host = rest->substr(0u, slash);
    // No user name, port or anything else a host's name does not have.
    if (!all(host, 253u, [](char c) { return letter(c) || digit(c) || c == '-' || c == '.'; })) return false;
    if (link.host == "gamebanana.com") return same(host, "gamebanana.com") || ends(host, ".gamebanana.com");
    return same(host, "github.com") || same(host, "release-assets.githubusercontent.com") || same(host, "objects.githubusercontent.com");
}

// A mod's file by its name: what Nebula's import reads (mod_archive_formats.h).
[[nodiscard]] constexpr bool mod_file(std::string_view name) noexcept {
    return detail::ends(name, ".luma") || detail::ends(name, ".zip") || detail::ends(name, ".rar") || detail::ends(name, ".7z");
}

// The file's name in an address: its last part, %XX read, fit for a file (letters, digits and " -_.()+[]", others '_'), at
// most 120 bytes; empty when no mod's file.
[[nodiscard]] inline std::string file_name(std::string_view address) {
    using namespace detail;
    address = address.substr(0u, address.find_first_of("?#"));
    const std::size_t slash = address.rfind('/');
    if (slash != std::string_view::npos) address.remove_prefix(slash + 1u);
    const auto hex = [](char c) { return digit(c) ? c - '0' : lower(c) >= 'a' && lower(c) <= 'f' ? lower(c) - 'a' + 10 : -1; };
    std::string out;
    for (std::size_t i = 0u; i < address.size(); ++i) {
        char c = address[i];
        if (c == '%' && i + 2u < address.size() && hex(address[i + 1u]) >= 0 && hex(address[i + 2u]) >= 0) {
            c = static_cast<char>(hex(address[i + 1u]) * 16 + hex(address[i + 2u]));
            i += 2u;
        }
        const bool plain = letter(c) || digit(c) || std::string_view(" -_.()+[]").find(c) != std::string_view::npos;
        out += plain ? c : '_';
    }
    while (!out.empty() && (out.front() == '.' || out.front() == ' ')) out.erase(out.begin());
    if (!mod_file(out)) return {};
    if (out.size() > 120u) {
        const std::string ending = out.substr(out.rfind('.'));
        out = out.substr(0u, 120u - ending.size()) + ending;
    }
    return out;
}

}  // namespace galaxy::mod_link
