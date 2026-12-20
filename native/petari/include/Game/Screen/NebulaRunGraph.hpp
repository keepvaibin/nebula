#pragma once

#include "Game/Screen/NebulaSettingsPalette.hpp"

#include <cmath>
#include <nebula_game_api.h>
#include <nebula_types.h>

// What the benchmark's run panel draws beside its words: the frame rate of the last moments as a line, faster the higher,
// with 60 FPS across it, and a bar for each part of a frame's time, all bars to one scale. Rectangles and strips of plain
// colour, four corners each, in the panel's units (y up). native/tests/run_graph_tests.cpp works them out.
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

    const f32 cBudgetMs = 1000.0f / 60.0f;  // the bars' least scale
    const f32 cTargetFps = 60.0f;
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

    template < u32 Most >
    class QuadList {
    public:
        QuadList() : mCount(0) {}
        u32 count() const { return mCount; }
        void clear() { mCount = 0; }
        const Corner* corners() const { return mCorners; }

        // The corners round the quad in order.
        void add(const Corner& a, const Corner& b, const Corner& c, const Corner& d) {
            if (mCount >= Most) {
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
        Corner mCorners[Most * 4];
        u32 mCount;
    };
    typedef QuadList< cMostQuads > Quads;

    // Whether a piece of the line has a frame to show: none was shown at 0, and no other value is a time.
    inline bool known(f32 ms) { return std::isfinite(ms) && ms > 0.0f; }

    // The plot's height in frames a second: two times the target, twice that again and again while a frame was faster, so
    // that the line does not swell and shrink with every picture.
    inline f32 plotFps(const f32* pFrameMs, u32 count) {
        f32 fastest = 0.0f;
        for (u32 i = 0; i < count; i++) {
            const f32 fps = known(pFrameMs[i]) ? 1000.0f / pFrameMs[i] : 0.0f;
            fastest = fps > fastest ? fps : fastest;
        }
        f32 top = cTargetFps * 2.0f;
        while (top < fastest * 0.999f && top < cTargetFps * 64.0f) {
            top *= 2.0f;
        }
        return top;
    }

    // The height of a frame rate in a plot `top` frames a second high.
    inline f32 lineY(const Box& rPlot, f32 fps, f32 top) {
        const f32 share = fps / top;
        return rPlot.bottom() + rPlot.mHeight * (share < 0.0f ? 0.0f : share > 1.0f ? 1.0f : share);
    }

    // A piece of a line between two places: as thick as any other whatever its direction, its edges soft.
    template < u32 Most >
    inline void piece(QuadList< Most >& rOut, f32 x0, f32 y0, f32 x1, f32 y1, u32 color) {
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

    // The plot, 60 FPS across it, and the line, each piece at its frame's rate: red where a frame was a stutter, broken
    // where no frame was shown.
    inline void line(Quads& rOut, const Box& rPlot, const f32* pFrameMs, u32 count) {
        rOut.box(rPlot.mLeft, rPlot.mTop, rPlot.right(), rPlot.bottom(), cPlot);
        if (count < 2) {
            return;
        }
        const f32 top = plotFps(pFrameMs, count);
        const f32 step = rPlot.mWidth / static_cast< f32 >(count - 1);
        for (u32 i = 0; i + 1 < count; i++) {
            if (!known(pFrameMs[i]) || !known(pFrameMs[i + 1])) {
                continue;
            }
            const f32 x0 = rPlot.mLeft + step * static_cast< f32 >(i);
            const f32 x1 = x0 + step;
            const f32 y0 = lineY(rPlot, 1000.0f / pFrameMs[i], top);
            const f32 y1 = lineY(rPlot, 1000.0f / pFrameMs[i + 1], top);
            const u32 color = pFrameMs[i] > cStutterMs || pFrameMs[i + 1] > cStutterMs ? cSlow : cLine;
            rOut.add({x0, y0, cUnder}, {x1, y1, cUnder}, {x1, rPlot.bottom(), cUnder}, {x0, rPlot.bottom(), cUnder});
            piece(rOut, x0, y0, x1, y1, color);
        }
        const f32 target = lineY(rPlot, cTargetFps, top);
        rOut.box(rPlot.mLeft, target + 0.4f, rPlot.right(), target - 0.4f, cBudget);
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
