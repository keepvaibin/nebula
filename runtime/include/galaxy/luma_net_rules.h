// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// Two judgements of the net services, apart from their sockets so that tests ask them directly: which addresses are public
// (net.internet reaches those alone), and which of a request's headers follow it through a redirect.
#pragma once

#include "galaxy/luma_net_reach.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <iterator>
#include <string>
#include <string_view>

namespace galaxy::luma_net {

// An address of the public internet: no range of IANA's special-purpose registry (this machine, the local network,
// carrier NAT, protocol assignments, documentation, 6to4 relays, benchmarks, multicast, reserved, broadcast).
[[nodiscard]] inline bool public_v4(const in_addr& address) noexcept {
    struct Range {
        std::uint32_t base;
        unsigned bits;
    };
    static constexpr Range kSpecial[] = {
        {0x00000000u, 8},   // 0/8 this network
        {0x0A000000u, 8},   // 10/8 private
        {0x64400000u, 10},  // 100.64/10 carrier NAT
        {0x7F000000u, 8},   // 127/8 loopback
        {0xA9FE0000u, 16},  // 169.254/16 link-local
        {0xAC100000u, 12},  // 172.16/12 private
        {0xC0000000u, 24},  // 192.0.0/24 protocol assignments
        {0xC0000200u, 24},  // 192.0.2/24 documentation
        {0xC0586300u, 24},  // 192.88.99/24 6to4 relays
        {0xC0A80000u, 16},  // 192.168/16 private
        {0xC6120000u, 15},  // 198.18/15 benchmarks
        {0xC6336400u, 24},  // 198.51.100/24 documentation
        {0xCB007100u, 24},  // 203.0.113/24 documentation
        {0xE0000000u, 3},   // 224/4 multicast, 240/4 reserved and the broadcast
    };
    const std::uint32_t a = ntohl(address.s_addr);
    return std::none_of(std::begin(kSpecial), std::end(kSpecial),
                        [a](const Range& range) { return (a >> (32u - range.bits)) == (range.base >> (32u - range.bits)); });
}

// An IPv6 address of the public internet. One that carries an IPv4 address (mapped, NAT64's 64:ff9b::/96, 6to4's 2002::/16)
// is judged by that address: the network hands the packet to it. Otherwise global unicast (2000::/3) without the protocol
// assignments (2001::/23, Teredo among them) and the documentation ranges; everything outside 2000::/3 is refused, the
// local NAT64 range 64:ff9b:1::/48 and the old site-local fec0::/10 included. A NAT64 prefix of the network's own choice
// looks like any global address and cannot be told from one.
[[nodiscard]] inline bool public_v6(const in6_addr& address) noexcept {
    std::array<unsigned char, 16> b{};
    std::memcpy(b.data(), &address, b.size());
    const auto inner = [&b](std::size_t at) {
        in_addr v4{};
        std::memcpy(&v4.s_addr, b.data() + at, 4);
        return public_v4(v4);
    };
    static constexpr unsigned char kMapped[12] = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0xFF, 0xFF};
    static constexpr unsigned char kNat64[12] = {0x00, 0x64, 0xFF, 0x9B};
    if (std::memcmp(b.data(), kMapped, 12) == 0 || std::memcmp(b.data(), kNat64, 12) == 0) return inner(12);
    if (b[0] == 0x20u && b[1] == 0x02u) return inner(2);
    if ((b[0] & 0xE0u) != 0x20u) return false;
    if (b[0] == 0x20u && b[1] == 0x01u) {
        if (b[2] < 0x02u) return false;                    // 2001::/23
        if (b[2] == 0x0Du && b[3] == 0xB8u) return false;  // 2001:db8::/32
    }
    return !(b[0] == 0x3Fu && b[1] == 0xFFu && (b[2] & 0xF0u) == 0u);  // 3fff::/20
}

// The header lines ("Name: value\r\n" each) that follow a request through a redirect. To another place (scheme, host or
// port) only the headers of kCarried go: what a mod calls its secret (Authorization, Cookie, X-Api-Key, its own name) is
// its secret whatever it is named, so nothing unknown leaves the place it was meant for. When the body is dropped, what
// describes it goes too.
[[nodiscard]] inline std::string headers_after_redirect(std::string_view lines, bool another_place, bool body_dropped) {
    static constexpr std::string_view kCarried[] = {
        "accept",         "accept-charset",   "accept-language",  "cache-control", "content-encoding",    "content-language",
        "content-type",   "if-match",         "if-modified-since", "if-none-match", "if-range",            "if-unmodified-since",
        "pragma",         "range",            "user-agent",
    };
    static constexpr std::string_view kOfTheBody[] = {"content-encoding", "content-language", "content-location", "content-type"};
    const auto named = [](std::string_view name, const auto& list) {
        return std::any_of(std::begin(list), std::end(list), [name](std::string_view entry) {
            return entry.size() == name.size() && std::equal(entry.begin(), entry.end(), name.begin(), [](char a, char b) {
                       return a == (b >= 'A' && b <= 'Z' ? static_cast<char>(b - 'A' + 'a') : b);
                   });
        });
    };
    std::string out;
    while (!lines.empty()) {
        const std::size_t end = lines.find("\r\n");
        const std::string_view line = lines.substr(0, end == std::string_view::npos ? lines.size() : end + 2u);
        lines.remove_prefix(line.size());
        const std::string_view name = line.substr(0, line.find(':'));
        if ((another_place && !named(name, kCarried)) || (body_dropped && named(name, kOfTheBody))) continue;
        out.append(line);
    }
    return out;
}

}  // namespace galaxy::luma_net
