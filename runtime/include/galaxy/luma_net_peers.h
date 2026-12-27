// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// What a mod may send over UDP to the open internet (net.internet 1.5, udp_open): a socket hears only the addresses it
// has sent to, and a peer that has not answered gets little. Apart from the sockets, with the time given, so that tests
// ask it directly. The caller holds the lock the sockets hold (luma_net.cpp g_lock).
#pragma once

#include "galaxy/luma_net_reach.h"

#include <luma_net.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <map>
#include <utility>
#include <vector>

namespace galaxy::luma_net {

// An address without its port: IPv6, an IPv4 address as its IPv4-mapped form.
using PeerIp = std::array<std::uint8_t, 16>;

inline PeerIp peer_ip(const sockaddr_storage& address) noexcept {
    PeerIp out{};
    if (address.ss_family == AF_INET) {
        out[10] = out[11] = 0xFFu;
        std::memcpy(out.data() + 12, &reinterpret_cast<const sockaddr_in&>(address).sin_addr, 4);
    } else if (address.ss_family == AF_INET6) {
        std::memcpy(out.data(), &reinterpret_cast<const sockaddr_in6&>(address).sin6_addr, 16);
    }
    return out;
}

inline std::uint16_t peer_port_of(const sockaddr_storage& address) noexcept {
    if (address.ss_family == AF_INET) return ntohs(reinterpret_cast<const sockaddr_in&>(address).sin_port);
    if (address.ss_family == AF_INET6) return ntohs(reinterpret_cast<const sockaddr_in6&>(address).sin6_port);
    return 0u;
}

// `rate` a second, at most one second's worth at once.
class Bucket {
public:
    // Takes `n` when they are there.
    bool take(std::uint64_t n, std::uint64_t rate, std::uint64_t now_ms) noexcept {
        refill(rate, now_ms);
        if (n * 1000u > milli_) return false;
        milli_ -= n * 1000u;
        return true;
    }
    [[nodiscard]] bool has(std::uint64_t n, std::uint64_t rate, std::uint64_t now_ms) noexcept {
        refill(rate, now_ms);
        return n * 1000u <= milli_;
    }

private:
    void refill(std::uint64_t rate, std::uint64_t now_ms) noexcept {
        const std::uint64_t most = rate * 1000u;
        if (!started_) {
            started_ = true;
            milli_ = most;
        } else if (now_ms > at_ms_) {
            milli_ = std::min<std::uint64_t>(most, milli_ + std::min<std::uint64_t>(now_ms - at_ms_, 1000u) * rate);
        }
        at_ms_ = std::max(at_ms_, now_ms);
    }
    std::uint64_t milli_ = 0;  // thousandths
    std::uint64_t at_ms_ = 0;
    bool started_ = false;
};

enum class Send : std::uint8_t {
    Ok,
    TooLarge,  // more than a probe may be, to a peer that has not answered
    Busy,      // a rate of this second or minute: later
    Full       // LUMA_NET_PEERS_MOST addresses known already
};

// One mod's account over all its sockets.
class UdpBudget {
public:
    // A datagram to a peer of a udp_open socket. Ok: counted.
    Send to_peer(const sockaddr_storage& to, std::uint64_t bytes, std::uint64_t now_ms) {
        const PeerIp ip = peer_ip(to);
        const auto found = peers_.find(ip);
        if (found != peers_.end() && answered(found->second, peer_port_of(to))) {
            return bytes_.take(bytes, LUMA_NET_UDP_SECOND_BYTES_MOST, now_ms) ? Send::Ok : Send::Busy;
        }
        if (bytes > LUMA_NET_PROBE_BYTES_MOST) return Send::TooLarge;
        if (found == peers_.end()) {
            if (peers_.size() >= LUMA_NET_PEERS_MOST) return Send::Full;
            std::uint32_t unanswered = 0;
            for (const auto& [other, peer] : peers_) {
                if (peer.ports.empty() && now_ms - peer.first_ms < 60000u) ++unanswered;
            }
            if (unanswered >= LUMA_NET_NEW_PEERS_MINUTE_MOST) return Send::Busy;
        }
        Bucket fresh;
        Bucket& one = found != peers_.end() ? found->second.probes : fresh;
        if (!one.has(1u, LUMA_NET_PEER_PROBES_SECOND, now_ms) || !probes_.has(1u, LUMA_NET_PROBES_SECOND_MOST, now_ms) ||
            !bytes_.has(bytes, LUMA_NET_UDP_SECOND_BYTES_MOST, now_ms)) {
            return Send::Busy;
        }
        (void)one.take(1u, LUMA_NET_PEER_PROBES_SECOND, now_ms);
        (void)probes_.take(1u, LUMA_NET_PROBES_SECOND_MOST, now_ms);
        (void)bytes_.take(bytes, LUMA_NET_UDP_SECOND_BYTES_MOST, now_ms);
        if (found == peers_.end()) peers_.emplace(ip, Peer{now_ms, fresh, {}});
        return Send::Ok;
    }
    // A datagram of a udp_connect socket (one host luma.json names): the byte cap alone.
    bool tied(std::uint64_t bytes, std::uint64_t now_ms) noexcept {
        return bytes_.take(bytes, LUMA_NET_UDP_SECOND_BYTES_MOST, now_ms);
    }
    // A datagram came from `from`, which the mod had sent to: that port of it is no stranger from now on.
    void heard(const sockaddr_storage& from) {
        const auto found = peers_.find(peer_ip(from));
        if (found == peers_.end()) return;
        const std::uint16_t port = peer_port_of(from);
        if (!answered(found->second, port) && found->second.ports.size() < 8u) found->second.ports.push_back(port);
    }

private:
    struct Peer {
        std::uint64_t first_ms = 0;
        Bucket probes;
        std::vector<std::uint16_t> ports;  // it has answered from these
    };
    static bool answered(const Peer& peer, std::uint16_t port) noexcept {
        return std::find(peer.ports.begin(), peer.ports.end(), port) != peer.ports.end();
    }
    std::map<PeerIp, Peer> peers_;
    Bucket probes_;
    Bucket bytes_;
};

}  // namespace galaxy::luma_net
