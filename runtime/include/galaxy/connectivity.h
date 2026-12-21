// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
#pragma once

// Whether this device has a way to the internet, as its system already knows it: no name is looked up and nothing is sent.
// The settings menu offers Send to developer only then (ui/benchmark_menu.h); a send that finds no server says so itself.

#include <cstddef>
#include <string_view>

namespace galaxy {

// Windows: the network's connectivity level; Android: the active network, validated; macOS and iOS: the system's path
// monitor; Linux: a default route on an interface other than the loopback. True where the system does not say: an unknown
// answer hides nothing. Takes a few milliseconds at most but for the first call on macOS and iOS, which waits for the
// monitor's first answer (a second at most): call it off the menu's thread. Never throws.
[[nodiscard]] bool system_online() noexcept;

namespace connectivity {

// The next field of a line, its blanks skipped; empty at the line's end.
[[nodiscard]] inline std::string_view next_field(std::string_view& line) noexcept {
    std::size_t from = 0u;
    while (from < line.size() && (line[from] == ' ' || line[from] == '\t')) ++from;
    std::size_t to = from;
    while (to < line.size() && line[to] != ' ' && line[to] != '\t' && line[to] != '\r') ++to;
    const std::string_view field = line.substr(from, to - from);
    line.remove_prefix(to);
    return field;
}

// A route's flags: in use (RTF_UP), and not one that refuses (RTF_REJECT).
[[nodiscard]] inline bool route_leads(std::string_view flags) noexcept {
    if (flags.empty() || flags.size() > 8u) return false;
    unsigned value = 0u;
    for (const char c : flags) {
        const int digit = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
        if (digit < 0) return false;
        value = value << 4u | static_cast<unsigned>(digit);
    }
    return (value & 0x1u) != 0u && (value & 0x200u) == 0u;
}

[[nodiscard]] inline bool all_zero(std::string_view digits) noexcept {
    return !digits.empty() && digits.find_first_not_of('0') == std::string_view::npos;
}

// Whether a table of Linux's routes has a default one out of the device. `table` is the text of /proc/net/route (a heading,
// then interface, destination, gateway, flags, and more, the mask eighth) or, with `six`, of /proc/net/ipv6_route
// (destination, its length, source, its length, next hop, metric, references, use, flags, interface).
[[nodiscard]] inline bool has_default_route(std::string_view table, bool six) noexcept {
    bool heading = !six;
    while (!table.empty()) {
        const std::size_t end = table.find('\n');
        std::string_view line = table.substr(0u, end);
        table.remove_prefix(end == std::string_view::npos ? table.size() : end + 1u);
        if (heading) {
            heading = false;
            continue;
        }
        std::string_view fields[10];
        for (std::string_view& field : fields) field = next_field(line);
        const std::string_view interface_name = six ? fields[9] : fields[0];
        const std::string_view destination = six ? fields[0] : fields[1];
        const std::string_view length = six ? fields[1] : fields[7];  // the prefix's length, or the mask
        const std::string_view flags = six ? fields[8] : fields[3];
        if (!interface_name.empty() && interface_name != "lo" && all_zero(destination) && all_zero(length) && route_leads(flags)) return true;
    }
    return false;
}

}  // namespace connectivity
}  // namespace galaxy
