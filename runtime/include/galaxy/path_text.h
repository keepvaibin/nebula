// A path as text, UTF-8 on every host: path.string() is the system's code page on Windows and throws on a name it cannot hold.
#pragma once

#include <filesystem>
#include <string>
#include <string_view>

namespace galaxy {

[[nodiscard]] inline std::string path_text(const std::filesystem::path& path) {
    const std::u8string text = path.u8string();
    return std::string(reinterpret_cast<const char*>(text.data()), text.size());
}

// The same with '/' between the parts on every host (generic_string() throws on Windows as string() does).
[[nodiscard]] inline std::string generic_path_text(const std::filesystem::path& path) {
    const std::u8string text = path.generic_u8string();
    return std::string(reinterpret_cast<const char*>(text.data()), text.size());
}

// The path in a file address (RFC 8089: file:///home/a/my%20mod.luma), as a file manager may hand a file over: a Linux menu
// entry that also opens links gets every file so (%u). Empty for any other text: a link, another computer's file, an address
// with a broken escape or one that hides an end of text. Windows' form has a '/' before the drive, which is no part of it.
[[nodiscard]] inline std::string file_address_path(std::string_view text) {
    const auto lower = [](char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; };
    constexpr std::string_view kScheme = "file:";
    if (text.size() < kScheme.size()) return {};
    for (std::size_t i = 0; i < kScheme.size(); ++i) {
        if (lower(text[i]) != kScheme[i]) return {};
    }
    text.remove_prefix(kScheme.size());
    if (text.starts_with("//")) {
        text.remove_prefix(2u);
        const std::size_t slash = text.find('/');
        const std::string_view host = text.substr(0, slash);
        if (slash == std::string_view::npos || (!host.empty() && host != "localhost")) return {};
        text.remove_prefix(slash);
    }
    if (text.empty() || text.front() != '/') return {};
    const auto digit = [&lower](char c) { return c >= '0' && c <= '9' ? c - '0' : lower(c) >= 'a' && lower(c) <= 'f' ? lower(c) - 'a' + 10 : -1; };
    std::string path;
    for (std::size_t i = 0; i < text.size(); ++i) {
        if (text[i] != '%') {
            path += text[i];
            continue;
        }
        const int high = i + 2u < text.size() ? digit(text[i + 1u]) : -1;
        const int low = i + 2u < text.size() ? digit(text[i + 2u]) : -1;
        if (high < 0 || low < 0 || (high == 0 && low == 0)) return {};
        path += static_cast<char>(high * 16 + low);
        i += 2u;
    }
    if (path.size() > 2u && path[2] == ':' && lower(path[1]) >= 'a' && lower(path[1]) <= 'z') path.erase(0, 1u);
    return path;
}

[[nodiscard]] inline std::filesystem::path text_path(const std::string& text) {
    return std::filesystem::path(std::u8string(reinterpret_cast<const char8_t*>(text.data()), text.size()));
}

}  // namespace galaxy
