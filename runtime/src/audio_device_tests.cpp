#include "galaxy/audio_device.h"

#include <cstdio>

namespace {
bool passed = true;

void expect(bool condition, const char* what) {
    if (!condition) {
        std::printf("FAILED: %s\n", what);
        passed = false;
    }
}
}  // namespace

int main() {
    using galaxy::host::lowered_fill;
    // A low-latency stream (issue #89's log): a period of 128 frames, a buffer of 280, the fill raised to the buffer.
    expect(lowered_fill(280u, 128u) == 152u, "a quiet spell lowers the fill by a period");
    expect(lowered_fill(152u, 128u) == 128u,
           "never under one period: 24 frames run dry at each pass, 75 of the game's 400 ticks a second");
    expect(lowered_fill(128u, 128u) == 128u, "one period stays");
    // A plain stream: whole periods.
    expect(lowered_fill(1440u, 480u) == 960u, "a period less on a 10 ms stream");
    expect(lowered_fill(960u, 480u) == 480u, "down to one period on a 10 ms stream");

    std::puts(passed ? "Audio device checks passed" : "Audio device checks FAILED");
    return passed ? 0 : 1;
}
