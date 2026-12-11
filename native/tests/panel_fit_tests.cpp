// A mods' corner panel row's texts in the panel's width (NebulaPanelFit.hpp, MODQA-026): for many widths, a row's
// label, value, gaps and bar never pass the panel's inner width; texts that fit are whole; a value keeps its share; a
// text is narrowed no further than cLeastSqueeze before it is cut; keycaps too.
#include "Game/Screen/NebulaPanelFit.hpp"

#include <cstdint>
#include <cstdio>

namespace {
    int sFailures = 0;

    // A small generator (xorshift32): the standard ones take more stack than the game build allows a frame.
    std::uint32_t sState = 26u;
    float widthUpTo(float most) {
        sState ^= sState << 13;
        sState ^= sState >> 17;
        sState ^= sState << 5;
        return most * static_cast< float >(sState >> 8) / 16777216.0f;
    }

    void expect(bool ok, const char* pWhat, float a = 0.0f, float b = 0.0f, float c = 0.0f) {
        if (!ok) {
            sFailures++;
            if (sFailures < 20) {
                std::fprintf(stderr, "FAIL: %s (%g %g %g)\n", pWhat, a, b, c);
            }
        }
    }
}  // namespace

int main() {
    using namespace NebulaPanelFit;
    const float gap = 14.0f;

    // Whole when it fits.
    Rooms r = rooms(300.0f, 100.0f, 60.0f, gap, 0.0f, 0.5f);
    expect(r.label >= 100.0f && r.value == 60.0f, "a row that fits is whole", r.label, r.value);
    r = rooms(300.0f, 100.0f, 0.0f, gap, 0.0f, 0.5f);
    expect(r.label == 300.0f && r.value == 0.0f, "a row with no value has the whole width", r.label, r.value);
    r = rooms(300.0f, 100.0f, 40.0f, gap, 70.0f, 0.5f);
    expect(r.label + r.value + 70.0f + 2.0f * gap <= 300.0f && r.value == 40.0f, "a bar that fits", r.label, r.value);

    // A long label beside a short value: the value whole, the label the rest (MODQA-026's "Save bookmark 1 (1 to 5)").
    r = rooms(200.0f, 400.0f, 30.0f, gap, 0.0f, 0.5f);
    expect(r.value == 30.0f && r.label == 200.0f - gap - 30.0f, "a long label gives way to its value", r.label, r.value);
    // A long value: its share.
    r = rooms(200.0f, 50.0f, 400.0f, gap, 0.0f, 0.5f);
    expect(r.value == 200.0f - gap - 50.0f && r.label == 50.0f, "a long value takes what the label leaves", r.label, r.value);
    r = rooms(200.0f, 150.0f, 400.0f, gap, 0.0f, 0.5f);
    expect(r.value == 100.0f && r.label == 200.0f - gap - 100.0f, "both long: the value its share", r.label, r.value);

    for (int i = 0; i < 100000; i++) {
        const float inner = widthUpTo(600.0f);
        const float label = widthUpTo(600.0f);
        const float value = (i % 4 == 0) ? 0.0f : widthUpTo(600.0f);
        const float middle = (i % 3 == 0) ? 70.0f : 0.0f;
        const Rooms got = rooms(inner, label, value, gap, middle, 0.5f);
        const float middleSpan = middle > 0.0f ? middle + gap : 0.0f;
        const float used = got.label + (value > 0.0f ? gap + got.value : 0.0f) + middleSpan;
        const float space = inner - middleSpan > 0.0f ? inner - middleSpan : 0.0f;
        expect(got.label >= 0.0f && got.value >= 0.0f, "no room below 0", got.label, got.value);
        expect(got.value <= value, "a value never gets more than it needs", got.value, value);
        expect(used <= inner + 0.001f || inner < middleSpan + gap, "nothing past the inner edge", used, inner, middle);
        if (label + (value > 0.0f ? gap + value : 0.0f) + middleSpan <= inner) {
            expect(got.label >= label && got.value == value, "a row that fits is whole", got.label, label, got.value);
        }
        if (value > 0.0f && space - gap > 0.0f) {
            const float share = inner * 0.5f < space - gap ? inner * 0.5f : space - gap;
            expect(got.value >= (value < share ? value : share) - 0.001f, "a value keeps its share", got.value, value, inner);
        }

        const Squeeze s = squeeze(label, inner);
        expect(s.scale >= cLeastSqueeze && s.scale <= 1.0f, "the narrowing is at least cLeastSqueeze", s.scale);
        expect(s.cut == (label > inner && (inner <= 0.0f || label * cLeastSqueeze > inner)), "cut only past cLeastSqueeze", label, inner);
        if (!s.cut) {
            expect(label * s.scale <= inner + 0.001f, "a narrowed text fits", label, s.scale, inner);
        }
        const float caps = capsScale(label, inner);
        expect(caps >= cLeastSqueeze && caps <= 1.0f && (label > inner || caps == 1.0f), "keycaps narrow only when they must", caps, label, inner);
    }

    if (sFailures != 0) {
        std::fprintf(stderr, "panel fit tests FAILED (%d)\n", sFailures);
        return 1;
    }
    std::printf("panel fit tests passed\n");
    return 0;
}
