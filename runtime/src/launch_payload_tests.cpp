// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// What an invitation or a link hands a mod (galaxy/launch_payload.h): another program's text, so its form is checked.
#include "galaxy/launch_payload.h"

#include <cstdio>
#include <string>

namespace {
int failures = 0;
void check(bool ok, const char* what) {
    if (!ok) {
        std::printf("FAIL: %s\n", what);
        ++failures;
    }
}
}  // namespace

int main() {
    using namespace galaxy::launch_payload;
    using namespace std::string_literals;
    check(!take(), "nothing waits at the start");
    check(!keep("C:/mods/a.luma") && !keep("https://example.org") && !keep("nebul") && !keep(""), "a file or another link is none");
    check(keep("nebula:invite/room 7") && take() == "room 7", "an --invite's text arrives without its prefix");
    check(keep("nebula://join?room=7") && take() == "nebula://join?room=7", "a link arrives whole");
    check(!keep("nebula:invite/"), "an empty invitation is none");
    check(!keep("nebula:invite/a\0b"s), "a NUL is refused");
    check(keep("nebula:invite/" + std::string(kBytesMost, 'a')) && take()->size() == kBytesMost, "4096 bytes are taken");
    check(!keep("nebula:invite/" + std::string(kBytesMost + 1u, 'a')) && !take(), "4097 are not");
    for (int i = 0; i < 10; ++i) check(keep("nebula:invite/" + std::to_string(i)), "kept");
    check(take() == "2", "eight wait, the oldest left first");
    for (int i = 3; i < 10; ++i) check(take() == std::to_string(i), "in the order they came");
    check(!take(), "each once");
    std::printf(failures == 0 ? "launch payload: all passed\n" : "launch payload: %d failed\n", failures);
    return failures == 0 ? 0 : 1;
}
