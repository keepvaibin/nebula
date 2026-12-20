#pragma once

#include "Game/Screen/NebulaRunGraph.hpp"

// The benchmark results' summary: where its two graphs and its figures stand for a room of any shape, and what the graphs
// draw. The graphs are the run's frame rate over its frame time, both along the same moments; the figures are lines of a
// name and a value. Wide rooms have the graphs in one column and the figures in the other, of one width and one height, the
// first and last figure level with the graphs' first and last words, the whole on the room's middle when the figures' lines
// at their most apart reach less than its height. Places are in the menu's units round the room's middle, y up. native/tests/benchmark_summary_tests.cpp works them out.
namespace NebulaBenchmarkSummary {
    using NebulaRunGraph::Box;
    using NebulaRunGraph::Corner;

    const u32 cColumnsMost = 256;  // the host sends 240 (galaxy/ui/settings_benchmark_page.h kBenchmarkGraphColumns)
    const u32 cStagesMost = 24;
    const u32 cTicksMost = 5;      // 0 and up to four steps over it
    const u32 cReferences = 2;

    const f32 cGutter = 28.0f;       // between the two columns
    const f32 cPanelGap = 14.0f;     // between a graph and the next, or the figures
    const f32 cHeadRow = 14.0f;      // a graph's name, and what its broken lines mean
    const f32 cHeadGap = 7.0f;       // to its plot
    const f32 cStageGap = 3.0f;      // the plot to the stages' numbers
    const f32 cStageRow = 11.0f;
    const f32 cTickGap = 5.0f;       // a value to its plot
    const f32 cPlotLeast = 40.0f;    // a plot's least height, and its least width
    const f32 cPlotLeastWidth = 130.0f;
    const f32 cPanelLeast = cHeadRow + cHeadGap + cPlotLeast + cStageGap + cStageRow;
    const f32 cPanelMost = 190.0f;   // and the most a graph over the figures takes
    const f32 cRowPitch = 18.5f;     // a figure's line at its full size
    const f32 cRowPitchMost = cRowPitch * 2.0f;  // and at most twice that apart
    const f32 cFavour = 1.12f;       // an arrangement is taken over the ones before it when its figures are this much larger

    // What a line of the graphs is measured against: 60 and 30 pictures a second.
    const f32 cReferenceFps[cReferences] = {60.0f, 30.0f};

    const u32 cGrid = 0xBFCCE4FF;
    const u32 cStageLine = 0x9FB0D0FF;
    const u32 cRule = 0x3F476828;                   // between two figures
    const u32 cBand = 0x3F73C470;                   // from a moment's mean to its longest frame
    const u32 cSlowBand = 0xA8281AC0;               // the same where that frame was a stutter
    const u32 cReferenceInk[cReferences] = {NebulaRunGraph::cBudget, 0x8A4B00FF};
    const f32 cDash[cReferences] = {7.0f, 2.5f};    // each line's dashes are its own, so that colour is not all that tells them
    const f32 cDashGap[cReferences] = {3.0f, 2.5f};

    enum Shape {
        ShapeColumns,  // the graphs, one over the other, beside the figures
        ShapeAbove,    // the graphs side by side over the figures
        ShapeStacked,  // the graphs one over the other, over the figures
        ShapeTable     // no room for a graph, or none: the figures alone
    };

    struct Room {
        f32 mWidth, mHeight;
        f32 mAxis;      // the widest value beside a plot, or the stages' word
        u32 mRows;      // the figures' lines
        f32 mRowWidth;  // the widest line, its name, a gap and its value, at full size
    };

    struct Places {
        Shape mShape;
        Box mPanels[2];  // frame rate, frame time
        Box mPlots[2];
        Box mTable;      // the figures
        f32 mScale;      // the figures' size of their full one
        f32 mFirst;      // the first figure's middle
        f32 mPitch;      // and how far down each next one's is
    };

    inline f32 least(f32 a, f32 b) { return a < b ? a : b; }
    inline f32 most(f32 a, f32 b) { return a > b ? a : b; }

    // The figures' size in a box: as large as the widest line and the lines' number leave, never over the full one.
    inline f32 tableScale(const Room& rRoom, f32 width, f32 height) {
        f32 scale = 1.0f;
        if (rRoom.mRowWidth > 0.0f) {
            scale = least(scale, width / rRoom.mRowWidth);
        }
        if (rRoom.mRows > 0) {
            scale = least(scale, height / (cRowPitch * static_cast< f32 >(rRoom.mRows)));
        }
        return most(scale, 0.05f);
    }

    inline Box plotOf(const Box& rPanel, f32 axis) {
        const f32 gutter = axis + cTickGap;
        return {rPanel.mLeft + gutter, rPanel.mTop - cHeadRow - cHeadGap, rPanel.mWidth - gutter,
                rPanel.mHeight - cHeadRow - cHeadGap - cStageGap - cStageRow};
    }

    // One arrangement in the room; false when its graphs would be too small to read.
    inline bool tryShape(const Room& rRoom, Shape shape, Places* pOut) {
        const f32 left = -rRoom.mWidth * 0.5f;
        const f32 top = rRoom.mHeight * 0.5f;
        const f32 half = (rRoom.mWidth - cGutter) * 0.5f;
        const f32 rows = cRowPitch * static_cast< f32 >(rRoom.mRows);
        Places& r = *pOut;
        r.mShape = shape;
        for (u32 i = 0; i < 2; i++) {
            r.mPanels[i] = {0.0f, 0.0f, 0.0f, 0.0f};
            r.mPlots[i] = r.mPanels[i];
        }
        if (shape == ShapeTable) {
            r.mTable = {left, top, rRoom.mWidth, rRoom.mHeight};
        } else if (shape == ShapeColumns) {
            // As high as the figures' lines reach at their most apart, never under two graphs of their least height.
            const f32 reach = rRoom.mRows > 1 ? cRowPitchMost * static_cast< f32 >(rRoom.mRows - 1) + (cHeadRow + cStageRow) * 0.5f : rRoom.mHeight;
            const f32 body = least(rRoom.mHeight, most(reach, cPanelLeast * 2.0f + cPanelGap));
            const f32 bodyTop = top - (rRoom.mHeight - body) * 0.5f;
            const f32 high = (body - cPanelGap) * 0.5f;
            r.mPanels[0] = {left, bodyTop, half, high};
            r.mPanels[1] = {left, bodyTop - high - cPanelGap, half, high};
            r.mTable = {left + half + cGutter, bodyTop, half, body};
        } else {
            // The figures take what they need at full size, the graphs the rest, down to their least.
            const f32 panels = shape == ShapeStacked ? 2.0f : 1.0f;
            const f32 gaps = cPanelGap * panels;
            const f32 high = least(most((rRoom.mHeight - gaps - rows) / panels, cPanelLeast), cPanelMost);
            const f32 wide = shape == ShapeStacked ? rRoom.mWidth : half;
            r.mPanels[0] = {left, top, wide, high};
            r.mPanels[1] = shape == ShapeStacked ? Box{left, top - high - cPanelGap, wide, high} : Box{left + half + cGutter, top, wide, high};
            const f32 used = high * panels + gaps;
            r.mTable = {left, top - used, rRoom.mWidth, rRoom.mHeight - used};
        }
        if (shape != ShapeTable) {
            for (u32 i = 0; i < 2; i++) {
                r.mPlots[i] = plotOf(r.mPanels[i], rRoom.mAxis);
                if (r.mPlots[i].mHeight < cPlotLeast - 0.01f || r.mPlots[i].mWidth < cPlotLeastWidth) {
                    return false;
                }
            }
        }
        if (r.mTable.mHeight <= 0.0f) {
            return false;
        }
        r.mScale = tableScale(rRoom, r.mTable.mWidth, r.mTable.mHeight);
        const f32 count = static_cast< f32 >(rRoom.mRows);
        if (shape == ShapeColumns && rRoom.mRows > 1) {
            // The first figure level with the upper graph's name, the last with the lower one's stage numbers.
            const f32 span = r.mTable.mHeight - (cHeadRow + cStageRow) * 0.5f;
            r.mPitch = least(span / (count - 1.0f), cRowPitchMost);
            r.mFirst = r.mTable.mTop - cHeadRow * 0.5f;
        } else {
            r.mPitch = rRoom.mRows > 0 ? least(r.mTable.mHeight / count, cRowPitchMost) : 0.0f;
            // On the middle of its room, under the graphs by their gap when there are any.
            const f32 spare = r.mTable.mHeight - r.mPitch * count;
            r.mFirst = r.mTable.mTop - (shape == ShapeTable ? spare * 0.5f : least(spare * 0.5f, cPanelGap)) - r.mPitch * 0.5f;
        }
        return true;
    }

    // The arrangement with the largest figures, but for a little the two columns first, then the graphs over each other; the
    // figures alone when no graph can be read. Two columns shorter than their room (a tall one) have no such favour, and give
    // way to figures as large.
    inline Places arrange(const Room& rRoom, bool graphs) {
        Places best;
        tryShape(rRoom, ShapeTable, &best);
        if (!graphs) {
            return best;
        }
        bool found = false;
        const Shape cTried[] = {ShapeColumns, ShapeStacked, ShapeAbove};
        for (const Shape shape : cTried) {
            Places tried;
            const bool capped = found && best.mShape == ShapeColumns && best.mTable.mHeight < rRoom.mHeight - 0.01f;
            if (tryShape(rRoom, shape, &tried) && (!found || (capped ? tried.mScale >= best.mScale : tried.mScale > best.mScale * cFavour))) {
                best = tried;
                found = true;
            }
        }
        return best;
    }

    // A graph's scale: its values from 0 in equal steps, cTicksMost at most.
    struct Axis {
        f32 mTop, mStep;
        u32 ticks() const { return static_cast< u32 >(mTop / mStep + 0.5f) + 1; }
    };

    // `most` in steps of `step` times 1, 2, 4...: the smallest that reach it in four.
    inline Axis axisFor(f32 most, f32 step) {
        while (step * static_cast< f32 >(cTicksMost - 1) < most) {
            step *= 2.0f;
        }
        u32 steps = 1;
        while (step * static_cast< f32 >(steps) < most) {
            steps++;
        }
        return {step * static_cast< f32 >(steps), step};
    }

    // The frame rate's: over the fastest moment and 60 FPS, in steps of 30 FPS times 1, 2, 4...
    inline Axis fpsAxis(const f32* pMeanMs, u32 count) {
        f32 fastest = cReferenceFps[0] * 1.05f;
        for (u32 i = 0; i < count; i++) {
            fastest = NebulaRunGraph::known(pMeanMs[i]) ? most(fastest, 1030.0f / pMeanMs[i]) : fastest;
        }
        return axisFor(fastest, 30.0f);
    }

    // The frame time's: over 33.3 ms and over the longest frame of 49 moments in 50, in steps of 10 ms times 1, 2, 4...; the
    // rest stand to the plot's top edge, so that one long load does not press the whole run flat.
    inline Axis msAxis(const f32* pLongestMs, u32 count) {
        f32 bound = 1000.0f / cReferenceFps[1];
        const u32 spared = count / 50;
        // The (spared + 1)th longest, when it is over 33.3 ms.
        for (u32 i = 0; i < count; i++) {
            if (!NebulaRunGraph::known(pLongestMs[i]) || pLongestMs[i] <= bound) {
                continue;
            }
            u32 over = 0;
            u32 least = 0;
            for (u32 k = 0; k < count; k++) {
                const bool time = NebulaRunGraph::known(pLongestMs[k]);
                over += time && pLongestMs[k] > pLongestMs[i] ? 1 : 0;
                least += time && pLongestMs[k] >= pLongestMs[i] ? 1 : 0;
            }
            if (over <= spared && spared < least) {
                bound = pLongestMs[i];
                break;
            }
        }
        return axisFor(bound * 1.05f, 10.0f);
    }

    // Two plots of everything below.
    const u32 cMostQuads = 2 * (1 + cTicksMost + cStagesMost + cReferences * 96 + cColumnsMost * 5) + 64;
    typedef NebulaRunGraph::QuadList< cMostQuads > Quads;

    // Edges on the screen's lines: `unit` is one of its lines in the menu's units.
    inline f32 snap(f32 value, f32 unit) { return unit > 0.0f ? std::floor(value / unit + 0.5f) * unit : value; }
    inline f32 hair(f32 unit) { return most(unit, snap(0.5f, unit)); }

    inline void levelLine(Quads& rOut, f32 left, f32 right, f32 y, f32 unit, u32 color) {
        const f32 top = snap(y, unit);
        rOut.box(left, top, right, top - hair(unit), color);
    }

    // A reference's broken line from `left` to `right`.
    inline void dashes(Quads& rOut, u32 reference, f32 left, f32 right, f32 y, f32 unit) {
        const f32 thick = most(hair(unit), snap(1.0f, unit));
        const f32 top = snap(y + thick * 0.5f, unit);
        f32 step = cDash[reference] + cDashGap[reference];
        step = most(step, (right - left) / 95.0f);
        for (f32 x = left; x < right; x += step) {
            rOut.box(x, top, least(x + cDash[reference], right), top - thick, cReferenceInk[reference]);
        }
    }

    // A graph's plot: its ground, its values' lines, the stages' edges, then each moment: the line at its mean, a band to its
    // longest frame, red where that was a stutter; the references over them. `rate`: in frames a second, else in milliseconds.
    inline void plot(Quads& rOut, const Box& rPlot, const Axis& rAxis, bool rate, const f32* pMeanMs, const f32* pLongestMs, u32 count,
                     const u32* pStages, u32 stages, f32 unit) {
        rOut.box(rPlot.mLeft, rPlot.mTop, rPlot.right(), rPlot.bottom(), NebulaRunGraph::cPlot);
        for (u32 i = 0; i < rAxis.ticks(); i++) {
            levelLine(rOut, rPlot.mLeft, rPlot.right(), NebulaRunGraph::lineY(rPlot, rAxis.mStep * static_cast< f32 >(i), rAxis.mTop), unit, cGrid);
        }
        count = count < cColumnsMost ? count : cColumnsMost;
        const f32 step = count > 0 ? rPlot.mWidth / static_cast< f32 >(count) : 0.0f;
        for (u32 i = 1; i < stages && i < cStagesMost; i++) {
            const f32 x = snap(rPlot.mLeft + step * static_cast< f32 >(pStages[i]), unit);
            rOut.box(x, rPlot.mTop, x + hair(unit), rPlot.bottom(), cStageLine);
        }
        const auto height = [&](f32 ms) { return NebulaRunGraph::lineY(rPlot, rate ? 1000.0f / ms : ms, rAxis.mTop); };
        u32 stage = 0;
        for (u32 i = 0; i < count; i++) {
            if (!NebulaRunGraph::known(pMeanMs[i]) || !NebulaRunGraph::known(pLongestMs[i])) {
                continue;
            }
            const f32 x0 = rPlot.mLeft + step * static_cast< f32 >(i);
            const f32 y = height(pMeanMs[i]);
            const f32 far = height(pLongestMs[i]);
            rOut.box(x0, most(y, far), x0 + step, least(y, far), pLongestMs[i] > NebulaRunGraph::cStutterMs ? cSlowBand : cBand);
            // On to the next moment's middle, not across a stage's edge.
            while (stage + 1 < stages && pStages[stage + 1] <= i) {
                stage++;
            }
            const bool edge = stage + 1 < stages && pStages[stage + 1] == i + 1;
            if (i + 1 < count && !edge && NebulaRunGraph::known(pMeanMs[i + 1])) {
                NebulaRunGraph::piece(rOut, x0 + step * 0.5f, y, x0 + step * 1.5f, height(pMeanMs[i + 1]), NebulaRunGraph::cLine);
            }
        }
        for (u32 i = 0; i < cReferences; i++) {
            dashes(rOut, i, rPlot.mLeft, rPlot.right(), height(1000.0f / cReferenceFps[i]), unit);
        }
    }
}  // namespace NebulaBenchmarkSummary
