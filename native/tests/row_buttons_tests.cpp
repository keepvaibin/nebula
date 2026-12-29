// A settings row's own buttons and its label (NebulaRowButtons.hpp, MODQA-012): laid as the menu lays them
// (placeRowButtons: right to left from the row's end), for many words and widths, the label's room ends before the
// first button with the gap a value has; a row without buttons keeps its room.
#include "Game/Screen/NebulaRowButtons.hpp"

#include <cstdint>
#include <cstdio>

namespace {
    int sFailures = 0;

    void expect(bool ok, const char* pWhat) {
        if (!ok) {
            sFailures++;
            std::fprintf(stderr, "FAIL: %s\n", pWhat);
        }
    }

    std::uint32_t sSeed = 0x2545F491u;
    float next(float most) {
        sSeed ^= sSeed << 13;
        sSeed ^= sSeed >> 17;
        sSeed ^= sSeed << 5;
        return static_cast< float >(sSeed % 100000u) / 100000.0f * most;
    }
}  // namespace

int main() {
    using namespace NebulaRowButtons;
    expect(width(10.0f) == cLeast && width(60.0f) == 100.0f, "a button is its word and pads wide, at least cLeast");
    expect(labelRoom(16.0f, 900.0f, 0.0f, 4000.0f) == 4000.0f, "a row without buttons keeps its room");

    expect(isKey(true, false), "the screenshot's key stands on a button, as the OPEN under it");
    expect(!isKey(true, true) && !isKey(false, false), "a control's inputs and a plain value do not");

    // Chosen, every button ends as far over its place as the least wide one does.
    {
        bool ends = true;
        for (float w = cLeast; w <= 300.0f; w += 7.0f) {
            const float over = w * 0.5f * 1.05f - stepBack(w, 1.05f) - w * 0.5f;
            ends = ends && over - cLeast * 0.5f * 0.05f < 0.001f && cLeast * 0.5f * 0.05f - over < 0.001f;
        }
        expect(ends, "a wide button chosen ends where a narrow one does, not on the row's ring");
    }

    // One OPEN on a Log row: the label ends 24 before it.
    {
        const float span = more(0.0f, 50.0f);
        const float room = labelRoom(16.0f, 892.0f, span, 4000.0f);
        expect(room == 892.0f - 90.0f - 24.0f - 16.0f, "a Log line's label ends a value's gap before OPEN");
    }

    bool always = true;
    for (int round = 0; round < 2000; round++) {
        const float labelX = 2.0f + next(40.0f);
        const float right = 300.0f + next(1500.0f);
        const int count = 1 + static_cast< int >(next(4.0f));
        float words[4];
        float span = 0.0f;
        for (int b = 0; b < count; b++) {
            words[b] = next(200.0f);
            span = more(span, words[b]);
        }
        // Laid as placeRowButtons lays them: each centred, right to left, cGap apart.
        float x = right;
        float firstLeft = right;
        for (int b = count - 1; b >= 0; b--) {
            const float w = width(words[b]);
            x -= w * 0.5f;
            firstLeft = x - w * 0.5f;
            x -= w * 0.5f + cGap;
        }
        const float room = labelRoom(labelX, right, span, 4000.0f);
        const float end = labelX + room;
        const bool before = room == 0.0f || end + cLabelGap <= firstLeft + 0.01f;
        const bool close = room == 0.0f || end + cLabelGap >= firstLeft - 0.01f;
        if (!before || !close || room < 0.0f) {
            always = false;
            std::fprintf(stderr, "  right %.1f, %d buttons: label to %.1f, first button from %.1f\n", right, count, end, firstLeft);
            break;
        }
    }
    expect(always, "the label always ends a value's gap before the first button, never past it");

    if (sFailures != 0) {
        std::fprintf(stderr, "row buttons tests FAILED (%d)\n", sFailures);
        return 1;
    }
    std::puts("row buttons tests passed");
    return 0;
}
