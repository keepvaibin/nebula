// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// connectivity.h: Linux's tables of routes as they are written with and without a way out, and the system's answer taken
// quickly and without a failure whatever it is.
#include "galaxy/connectivity.h"

#include <chrono>
#include <cstdio>
#include <string>

namespace {
int s_failures = 0;
void expect(bool ok, const char* what) {
    if (!ok) {
        std::fprintf(stderr, "FAIL: %s\n", what);
        ++s_failures;
    }
}

const std::string kHeading = "Iface\tDestination\tGateway \tFlags\tRefCnt\tUse\tMetric\tMask\t\tMTU\tWindow\tIRTT\n";
std::string route(const char* name, const char* destination, const char* flags, const char* mask) {
    return std::string(name) + "\t" + destination + "\t0101A8C0\t" + flags + "\t0\t0\t100\t" + mask + "\t0\t0\t0\n";
}
std::string route6(const char* name, const char* destination, const char* length, const char* flags) {
    return std::string(destination) + " " + length + " 00000000000000000000000000000000 00 fe800000000000000000000000000001 00000400 00000001 00000000 " +
           flags + "     " + name + "\n";
}
const char* const kAll = "00000000000000000000000000000000";
}  // namespace

int main() {
    using galaxy::connectivity::has_default_route;
    const std::string local = route("eth0", "0001A8C0", "0001", "00FFFFFF");
    expect(has_default_route(kHeading + route("eth0", "00000000", "0003", "00000000") + local, false), "a default route");
    expect(has_default_route(kHeading + local + route("wlan0", "00000000", "0003", "00000000"), false), "a default route last");
    expect(!has_default_route(kHeading + local, false), "the local network alone is no way out");
    expect(!has_default_route(kHeading, false) && !has_default_route("", false), "no routes");
    expect(!has_default_route(kHeading + route("lo", "00000000", "0003", "00000000"), false), "the loopback is no way out");
    expect(!has_default_route(kHeading + route("eth0", "00000000", "0002", "00000000"), false), "a route not in use");
    expect(!has_default_route(kHeading + route("eth0", "00000000", "0201", "00000000"), false), "a route that refuses");
    expect(!has_default_route(kHeading + route("tun0", "00000000", "0001", "00000080"), false), "half of all addresses is no default");
    expect(!has_default_route(kHeading + route("eth0", "0101A8C0", "0003", "00000000"), false), "one address is no default, whatever its mask");
    expect(!has_default_route(route6("eth0", "fe800000000000000000000000000000", "00", "00000001"), true), "nor is one IPv6 address");
    expect(!has_default_route(kHeading + "eth0\t00000000\n", false) && !has_default_route(kHeading + "\n\n", false), "a line cut short");
    expect(!has_default_route(route("eth0", "00000000", "0003", "00000000"), false), "the first line is the heading");

    expect(has_default_route(route6("eth0", kAll, "00", "00450003"), true), "an IPv6 default route, on the first line");
    expect(!has_default_route(route6("lo", kAll, "00", "00200200"), true), "Linux's own refusing default on the loopback");
    expect(!has_default_route(route6("eth0", "fe800000000000000000000000000000", "40", "00000001"), true), "the link's own addresses");
    expect(!has_default_route(route6("eth0", kAll, "01", "00000001"), true), "half of all IPv6 addresses");
    expect(!has_default_route(route6("eth0", kAll, "00", "00000201"), true), "an IPv6 route that refuses");

    // The system itself: an answer, again and again, and fast once it has answered.
    const bool first = galaxy::system_online();
    const auto before = std::chrono::steady_clock::now();
    bool last = first;
    for (int i = 0; i < 20; ++i) last = galaxy::system_online();
    const auto spent = std::chrono::steady_clock::now() - before;
    expect(spent < std::chrono::seconds(1), "twenty answers in well under a second");
    std::printf("the system says it is %s\n", last ? "online" : "offline");

    if (s_failures == 0) std::printf("connectivity: all passed\n");
    return s_failures == 0 ? 0 : 1;
}
