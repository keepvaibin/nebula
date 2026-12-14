#pragma once

#include "Game/Screen/NebulaSettingsPalette.hpp"

#include <cmath>
#include <nebula_game_api.h>
#include <nebula_types.h>

// What the benchmark's run panel draws beside its words: the frame times of the last moments as a line over the height of
// a 60 FPS frame, and a bar for each part of a frame, all bars to one scale. Rectangles and strips of plain colour, four
// corners each, in the panel's units (y up). native/tests/run_graph_tests.cpp works them out.
namespace NebulaRunGraph {
    struct Corner {
        f32 x, y;
        u32 color;  // 0xRRGGBBAA
    };
    struct Box {
        f32 mLeft, mTop, mWidth, mHeight;
        f32 right() const { return mLeft + mWidth; }
        f32 bottom() const { return mTop - mHeight; }
    };

    // A corner as a pane draws it. Panes are placed y up, but what a pane draws itself is y down from its place
    // (Ui::Pane::LoadMtx turns the axis over): drawn as it stands, the panel's graph is upside down about its middle, over
    // the words of other rows.
    inline Corner toPane(const Corner& rCorner) { return {rCorner.x, -rCorner.y, rCorner.color}; }

    const f32 cBudgetMs = 1000.0f / 60.0f;
    const f32 cStutterMs = 25.0f;  // the result file's stutter (galaxy/benchmark_stats.h kStutterMs)
    const f32 cLineHalf = 0.7f;    // half the line's thickness, and its soft edge outside that
    const f32 cLineSoft = 0.6f;

    const u32 cPlot = 0xE4EBF7FF;
    const u32 cUnder = 0x3F73C440;
    const u32 cLine = NebulaSettingsPalette::cAccent;
    const u32 cSlow = NebulaSettingsPalette::cWarning;
    const u32 cBudget = 0x2A7A4AFF;
    const u32 cTrack = 0xCBD6EBu << 8 | 0xFF;
    const u32 cCpuBar = NebulaSettingsPalette::cThumb;
    const u32 cGpuBar = 0x2A7A4AFF;

    const u32 cMostQuads = 2 + (NEBULA_BENCHMARK_COLUMNS - 1) * 4 + NEBULA_BENCHMARK_BUCKETS * 2;

    class Quads {
    public:
        Quads() : mCount(0) {}
        u32 count() const { return mCount; }
        const Corner* corners() const { return mCorners; }

        // The corners round the quad in order.
        void add(const Corner& a, const Corner& b, const Corner& c, const Corner& d) {
            if (mCount >= cMostQuads) {
                return;
            }
            Corner* const pTo = mCorners + mCount++ * 4;
            pTo[0] = a;
            pTo[1] = b;
            pTo[2] = c;
            pTo[3] = d;
        }
        void box(f32 left, f32 top, f32 right, f32 bottom, u32 color) {
            add({left, top, color}, {right, top, color}, {right, bottom, color}, {left, bottom, color});
        }

    private:
        Corner mCorners[cMostQuads * 4];
        u32 mCount;
    };

    // The plot's height in milliseconds: two 60 FPS frames, more in whole steps when a frame was longer, so that the
    // line does not swell and shrink with every picture.
    inline f32 plotMs(const f32* pFrameMs, u32 count) {
        f32 longest = 0.0f;
        for (u32 i = 0; i < count; i++) {
            longest = pFrameMs[i] > longest ? pFrameMs[i] : longest;
        }
        const f32 steps[] = {cBudgetMs * 2.0f, cBudgetMs * 4.0f, cBudgetMs * 8.0f};
        for (const f32 step : steps) {
            if (longest <= step) {
                return step;
            }
        }
        return cBudgetMs * 16.0f;
    }

    inline f32 lineY(const Box& rPlot, f32 ms, f32 most) {
        const f32 share = ms / most;
        return rPlot.bottom() + rPlot.mHeight * (share < 0.0f ? 0.0f : share > 1.0f ? 1.0f : share);
    }

    // The plot, the height of a 60 FPS frame across it, and the line: red where a frame was a stutter, broken where no
    // frame was shown.
    inline void line(Quads& rOut, const Box& rPlot, const f32* pFrameMs, u32 count) {
        rOut.box(rPlot.mLeft, rPlot.mTop, rPlot.right(), rPlot.bottom(), cPlot);
        if (count < 2) {
            return;
        }
        const f32 most = plotMs(pFrameMs, count);
        const f32 step = rPlot.mWidth / static_cast< f32 >(count - 1);
        for (u32 i = 0; i + 1 < count; i++) {
            if (pFrameMs[i] <= 0.0f || pFrameMs[i + 1] <= 0.0f) {
                continue;
            }
            const f32 x0 = rPlot.mLeft + step * static_cast< f32 >(i);
            const f32 x1 = x0 + step;
            const f32 y0 = lineY(rPlot, pFrameMs[i], most);
            const f32 y1 = lineY(rPlot, pFrameMs[i + 1], most);
            const u32 color = pFrameMs[i] > cStutterMs || pFrameMs[i + 1] > cStutterMs ? cSlow : cLine;
            rOut.add({x0, y0, cUnder}, {x1, y1, cUnder}, {x1, rPlot.bottom(), cUnder}, {x0, rPlot.bottom(), cUnder});
            // Across the piece's own direction, so that a steep piece is as thick as a flat one.
            const f32 length = std::sqrt((x1 - x0) * (x1 - x0) + (y1 - y0) * (y1 - y0));
            const f32 nx = -(y1 - y0) / length;
            const f32 ny = (x1 - x0) / length;
            const f32 in = cLineHalf;
            const f32 out = cLineHalf + cLineSoft;
            const u32 clear = color & 0xFFFFFF00;
            rOut.add({x0 + nx * in, y0 + ny * in, color}, {x1 + nx * in, y1 + ny * in, color}, {x1 - nx * in, y1 - ny * in, color},
                     {x0 - nx * in, y0 - ny * in, color});
            rOut.add({x0 + nx * out, y0 + ny * out, clear}, {x1 + nx * out, y1 + ny * out, clear}, {x1 + nx * in, y1 + ny * in, color},
                     {x0 + nx * in, y0 + ny * in, color});
            rOut.add({x0 - nx * in, y0 - ny * in, color}, {x1 - nx * in, y1 - ny * in, color}, {x1 - nx * out, y1 - ny * out, clear},
                     {x0 - nx * out, y0 - ny * out, clear});
        }
        const f32 budget = lineY(rPlot, cBudgetMs, most);
        rOut.box(rPlot.mLeft, budget + 0.4f, rPlot.right(), budget - 0.4f, cBudget);
    }

    // The bars' scale: a 60 FPS frame, or the longest part when one takes more.
    inline f32 barsMs(const f32* pBucketMs) {
        f32 most = cBudgetMs;
        for (u32 i = 0; i < NEBULA_BENCHMARK_BUCKETS; i++) {
            most = pBucketMs[i] > most ? pBucketMs[i] : most;
        }
        return most;
    }

    // One part's bar in `rRoom`: its track, and as much of it as `ms` is of `most`. Nothing known: the track alone.
    inline void bar(Quads& rOut, const Box& rRoom, f32 ms, f32 most, bool cpu) {
        rOut.box(rRoom.mLeft, rRoom.mTop, rRoom.right(), rRoom.bottom(), cTrack);
        if (ms <= 0.0f || most <= 0.0f) {
            return;
        }
        const f32 share = ms / most < 1.0f ? ms / most : 1.0f;
        rOut.box(rRoom.mLeft, rRoom.mTop, rRoom.mLeft + rRoom.mWidth * share, rRoom.bottom(), cpu ? cCpuBar : cGpuBar);
    }

    // The parts as two lists side by side: which list, and the place in it.
    inline bool isCpu(u32 bucket) { return bucket < NEBULA_BENCHMARK_CPU_BUCKETS; }
    inline u32 rowOf(u32 bucket) { return isCpu(bucket) ? bucket : bucket - NEBULA_BENCHMARK_CPU_BUCKETS; }
    const u32 cRows = NEBULA_BENCHMARK_BUCKETS - NEBULA_BENCHMARK_CPU_BUCKETS;
    static_assert(cRows >= NEBULA_BENCHMARK_CPU_BUCKETS, "the graphics card's list is the longer one");
}  // namespace NebulaRunGraph
