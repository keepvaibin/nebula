// The benchmark's run panel (NebulaRunGraph.hpp): the frame rate's line at its height, as thick wherever it goes, red at
// a stutter and broken where nothing was shown; its scale in whole steps; the bars to one scale, the processor's and the
// graphics card's apart; and everything inside its place and its room.
#include "Game/Screen/NebulaRunGraph.hpp"

#include <cmath>
#include <cstdio>
#include <limits>

namespace {
    int sFailures = 0;

    void expect(bool ok, const char* pWhat, double a = 0.0, double b = 0.0) {
        if (!ok) {
            sFailures++;
            std::fprintf(stderr, "FAIL: %s (%.3f, %.3f)\n", pWhat, a, b);
        }
    }
    bool near(f32 a, f32 b, f32 by = 0.01f) { return std::fabs(a - b) <= by; }

    double channel(u32 color, int shift) {
        const double c = static_cast< double >(color >> shift & 0xFF) / 255.0;
        return c <= 0.04045 ? c / 12.92 : std::pow((c + 0.055) / 1.055, 2.4);
    }
    double contrast(u32 a, u32 b) {
        const auto light = [](u32 c) { return 0.2126 * channel(c, 24) + 0.7152 * channel(c, 16) + 0.0722 * channel(c, 8) + 0.05; };
        return light(a) > light(b) ? light(a) / light(b) : light(b) / light(a);
    }
}  // namespace

int main() {
    using namespace NebulaRunGraph;
    const Box plot = {-100.0f, 50.0f, 190.0f, 40.0f};

    // A steady 60: the line flat at half the plot's height, where the 60 FPS line is.
    f32 frames[NEBULA_BENCHMARK_COLUMNS];
    for (f32& ms : frames) {
        ms = cBudgetMs;
    }
    expect(near(plotFps(frames, NEBULA_BENCHMARK_COLUMNS), 120.0f), "twice 60 FPS high");
    expect(lineY(plot, 30.0f, 120.0f) < lineY(plot, 60.0f, 120.0f) && lineY(plot, 60.0f, 120.0f) < lineY(plot, 120.0f, 120.0f),
           "a faster frame is higher");
    expect(near(lineY(plot, 120.0f, 120.0f), plot.mTop) && near(lineY(plot, 0.0f, 120.0f), plot.bottom()), "from 0 to the top");
    static Quads steady;
    line(steady, plot, frames, NEBULA_BENCHMARK_COLUMNS);
    expect(steady.count() == 2 + (NEBULA_BENCHMARK_COLUMNS - 1) * 4, "a whole line", steady.count());
    const Corner* pCorners = steady.corners();
    // The plot, then for each piece what lies under it, the line, its two soft edges; the 60 FPS line last.
    const Corner* pFirst = pCorners + 2 * 4;
    expect(near((pFirst[0].y + pFirst[3].y) * 0.5f, 30.0f), "the line at its rate's height", pFirst[0].y, pFirst[3].y);
    expect(near(pFirst[0].y - pFirst[3].y, cLineHalf * 2.0f), "as thick as it should be", pFirst[0].y - pFirst[3].y);
    expect(pFirst[0].color == cLine, "the line's colour");
    const Corner* pBudget = pCorners + (steady.count() - 1) * 4;
    expect(near((pBudget[0].y + pBudget[2].y) * 0.5f, 30.0f) && pBudget[0].color == cBudget, "the 60 FPS line at its height");
    expect(near(pBudget[0].x, plot.mLeft) && near(pBudget[1].x, plot.right()), "all the way across");
    const Corner* pLast = pCorners + (1 + (NEBULA_BENCHMARK_COLUMNS - 2) * 4) * 4;
    expect(near(pLast[1].x, plot.right()), "the newest piece ends at the plot's right", pLast[1].x);

    // A faster frame takes the scale up whole steps, and 60 FPS goes down with it; one at a step's own rate does not.
    frames[40] = 1000.0f / 120.0f;
    expect(near(plotFps(frames, NEBULA_BENCHMARK_COLUMNS), 120.0f), "120 FPS is the first step's top");
    frames[40] = 1000.0f / 144.0f;
    expect(near(plotFps(frames, NEBULA_BENCHMARK_COLUMNS), 240.0f), "a faster frame: the next step");
    expect(near(lineY(plot, cTargetFps, 240.0f), plot.bottom() + plot.mHeight * 0.25f), "60 FPS at 60 of the top");
    frames[40] = 0.0001f;
    expect(near(plotFps(frames, NEBULA_BENCHMARK_COLUMNS), 60.0f * 64.0f), "never past the last step");

    // A stutter: the scale stays, its point is low, the pieces at it are red and stay as thick as the flat ones.
    frames[40] = 48.0f;
    expect(near(plotFps(frames, NEBULA_BENCHMARK_COLUMNS), 120.0f), "a longer frame changes no scale");
    static Quads stutter;
    line(stutter, plot, frames, NEBULA_BENCHMARK_COLUMNS);
    const auto piece = [&](const Quads& rQuads, u32 i) { return rQuads.corners() + (1 + i * 4 + 1) * 4; };
    expect(piece(stutter, 39)[0].color == cSlow && piece(stutter, 40)[0].color == cSlow, "a stutter is red");
    expect(piece(stutter, 38)[0].color == cLine && piece(stutter, 41)[0].color == cLine, "the frames beside it are not");
    const Corner* pSteep = piece(stutter, 39);
    expect(near((pSteep[1].y + pSteep[2].y) * 0.5f, plot.bottom() + plot.mHeight * (1000.0f / 48.0f) / 120.0f), "a stutter goes down",
           pSteep[1].y, pSteep[2].y);
    const f32 dx = pSteep[0].x - pSteep[3].x;
    const f32 dy = pSteep[0].y - pSteep[3].y;
    expect(near(std::sqrt(dx * dx + dy * dy), cLineHalf * 2.0f), "a steep piece as thick as a flat one", dx, dy);
    expect((stutter.corners()[(1 + 39 * 4 + 2) * 4].color & 0xFF) == 0, "its edge fades to nothing");

    // Nothing shown for a while: no line over it, and never a line down to zero.
    for (u32 i = 10; i < 20; i++) {
        frames[i] = 0.0f;
    }
    // A value that is no time is the same: nothing to show.
    frames[12] = std::numeric_limits<f32>::infinity();
    frames[13] = std::numeric_limits<f32>::quiet_NaN();
    frames[14] = -3.0f;
    expect(near(plotFps(frames, NEBULA_BENCHMARK_COLUMNS), 120.0f), "what is no time has no say in the scale");
    static Quads broken;
    line(broken, plot, frames, NEBULA_BENCHMARK_COLUMNS);
    expect(broken.count() == 2 + (NEBULA_BENCHMARK_COLUMNS - 1 - 11) * 4, "broken where nothing was shown", broken.count());

    // Any frame, however long, stays in the plot.
    frames[60] = 5000.0f;
    static Quads longest;
    line(longest, plot, frames, NEBULA_BENCHMARK_COLUMNS);
    const f32 over = cLineHalf + cLineSoft + 0.01f;
    for (u32 i = 0; i < longest.count() * 4; i++) {
        const Corner& rCorner = longest.corners()[i];
        expect(rCorner.y <= plot.mTop + over && rCorner.y >= plot.bottom() - over && rCorner.x >= plot.mLeft - over &&
                   rCorner.x <= plot.right() + over,
               "inside the plot", rCorner.x, rCorner.y);
    }

    // The bars: to one scale, a 60 FPS frame or the longest part.
    f32 parts[NEBULA_BENCHMARK_BUCKETS] = {2.0f, 4.0f, 0.5f, 6.0f, 0.0f, 1.0f, -1.0f};
    expect(near(barsMs(parts), cBudgetMs), "the bars' scale is a 60 FPS frame");
    parts[NEBULA_BENCHMARK_BUCKET_SCENE] = 40.0f;
    expect(near(barsMs(parts), 40.0f), "or the longest part");
    const Box room = {10.0f, 5.0f, 100.0f, 4.0f};
    static Quads bars;
    bar(bars, room, 10.0f, 40.0f, true);
    expect(bars.count() == 2 && near(bars.corners()[5].x, 35.0f) && bars.corners()[4].color == cCpuBar, "a quarter of the room",
           bars.corners()[5].x);
    bar(bars, room, 90.0f, 40.0f, false);
    expect(bars.count() == 4 && near(bars.corners()[13].x, 110.0f) && bars.corners()[12].color == cGpuBar, "never past it");
    bar(bars, room, -1.0f, 40.0f, false);
    expect(bars.count() == 5, "a time that is not known: the track alone");

    // Two lists, every part once.
    u32 rows[2] = {0, 0};
    for (u32 i = 0; i < NEBULA_BENCHMARK_BUCKETS; i++) {
        expect(rowOf(i) == rows[isCpu(i) ? 0 : 1]++, "a part's row");
        expect(rowOf(i) < cRows, "inside the list");
    }
    expect(isCpu(NEBULA_BENCHMARK_BUCKET_AUDIO) && !isCpu(NEBULA_BENCHMARK_BUCKET_SCENE), "which is whose");

    // The most it can draw fits its room.
    for (f32& ms : frames) {
        ms = 20.0f;
    }
    static Quads all;
    line(all, plot, frames, NEBULA_BENCHMARK_COLUMNS);
    for (u32 i = 0; i < NEBULA_BENCHMARK_BUCKETS; i++) {
        bar(all, room, 5.0f, 20.0f, isCpu(i));
    }
    expect(all.count() == cMostQuads, "room for all of it and no more", all.count(), cMostQuads);

    // Marks that are no text: 3 to 1 against what they lie on.
    expect(contrast(cLine, cPlot) >= 3.0, "the line on the plot", contrast(cLine, cPlot));
    expect(contrast(cSlow, cPlot) >= 3.0, "a stutter on the plot", contrast(cSlow, cPlot));
    expect(contrast(cBudget, cPlot) >= 3.0, "the 60 FPS line on the plot", contrast(cBudget, cPlot));
    expect(contrast(cCpuBar, cTrack) >= 3.0, "a processor bar on its track", contrast(cCpuBar, cTrack));
    expect(contrast(cGpuBar, cTrack) >= 3.0, "a graphics card bar on its track", contrast(cGpuBar, cTrack));

    if (sFailures == 0) {
        std::printf("run graph: all passed\n");
    }
    return sFailures == 0 ? 0 : 1;
}
