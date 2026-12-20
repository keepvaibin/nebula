#pragma once

#include "Game/Screen/NebulaRunGraph.hpp"
#include "Game/Screen/NebulaSettingsLayout.hpp"

#include <nebula_types.h>

// Where everything of the benchmark's run panel goes, in the panel's units (its middle 0, y up): bands from the top down,
// none over another. A word's box is all the ink its line can have, accents and tails too, in any of the 14 languages.
// runtime/src/ui/benchmark_panel_tests.cpp works them out.
namespace NebulaRunPanel {
    using NebulaRunGraph::Box;
    using NebulaSettingsLayout::cRunKeyGap;
    using NebulaSettingsLayout::cRunListGap;
    using NebulaSettingsLayout::cRunPad;
    using NebulaSettingsLayout::cRunSmallSize;
    using NebulaSettingsLayout::cRunWidth;

    const f32 cTitleSize = 17.0f;
    const f32 cLineSize = 13.0f;
    const f32 cRowGap = 10.0f;    // one band to the next
    const f32 cProgressHeight = 6.0f;
    const f32 cPlotGap = 6.0f;    // "Frame rate" to the plot
    const f32 cPlotHeight = 34.0f;
    const f32 cListGap = 7.0f;    // a list's name to its first part
    const f32 cPartHeight = 19.0f;  // a part's word and its bar under it, and the room to the next
    const f32 cPartBarGap = 3.5f;
    const f32 cPartBar = 3.5f;
    // The ink past a capital's height, as shares of the text's size (measured in the panel's words, all languages).
    const f32 cInkAbove = 0.26f;
    const f32 cInkBelow = 0.24f;

    // A line of words: its capitals' middle and the room its ink can take.
    struct Line {
        f32 mMiddle;
        Box mInk;
    };
    // What is measured in the played language before anything is placed.
    struct Words {
        f32 mCapHeight;  // a capital's, as a share of the text's size (NebulaUi's cCapHeight)
        f32 mStopRow;    // the stop's row: its key's or its capitals' height
        f32 mBudget;     // "60 FPS", as wide as it is
        f32 mTime;       // the widest time of a part
    };
    struct Layout {
        Box mCard;
        Line mTitle;     // the stage, the frame rate
        Line mStep;      // the step, what it measures
        Box mProgress;
        Line mTime;      // "Frame rate", the rate
        Box mPlot;
        Box mBudget;     // the room of the 60 FPS line's name, right of the plot
        Line mLists[2];  // "Processor", "Graphics card"
        Line mParts[NEBULA_BENCHMARK_BUCKETS];
        f32 mPartRoom;   // a part's name, beside its time
        Box mBars[NEBULA_BENCHMARK_BUCKETS];
        Box mTables[2];  // each list whole, its name to its last bar
        Box mStop;
    };

    inline f32 widthOn(f32 screenWidth) {
        const f32 room = screenWidth - NebulaSettingsLayout::cMargin * 2.0f;
        return cRunWidth < room ? cRunWidth : room;
    }

    // A line whose capitals' top is at `top`.
    inline Line lineAt(f32 left, f32 width, f32 top, f32 size, f32 capHeight) {
        const f32 caps = size * capHeight;
        return {top - caps * 0.5f, {left, top + size * cInkAbove, width, caps + size * (cInkAbove + cInkBelow)}};
    }

    // The bands under one another from the top of a card around 0; only the sum of them gives the card's height, so they
    // are placed from 0 down and moved up by half of it after.
    inline void place(Layout& rOut, f32 width, const Words& rWords) {
        const f32 left = -width * 0.5f + cRunPad;
        const f32 inner = width - cRunPad * 2.0f;
        const f32 smallCaps = cRunSmallSize * rWords.mCapHeight;
        f32 y = -cRunPad;
        rOut.mTitle = lineAt(left, inner, y, cTitleSize, rWords.mCapHeight);
        y -= cTitleSize * rWords.mCapHeight + cRowGap;
        rOut.mStep = lineAt(left, inner, y, cLineSize, rWords.mCapHeight);
        y -= cLineSize * rWords.mCapHeight + cRowGap;
        rOut.mProgress = {left, y, inner, cProgressHeight};
        y -= cProgressHeight + cRowGap;
        rOut.mTime = lineAt(left, inner, y, cRunSmallSize, rWords.mCapHeight);
        y -= smallCaps + cPlotGap;
        rOut.mPlot = {left, y, inner - rWords.mBudget - cRunKeyGap, cPlotHeight};
        rOut.mBudget = {rOut.mPlot.right() + cRunKeyGap, y, rWords.mBudget, cPlotHeight};
        y -= cPlotHeight + cRowGap;

        const f32 list = (inner - cRunListGap) * 0.5f;
        const f32 partsTop = y - smallCaps - cListGap;
        rOut.mPartRoom = list - rWords.mTime - cRunKeyGap;
        f32 foot = y;
        for (u32 i = 0; i < 2; i++) {
            rOut.mLists[i] = lineAt(left + (list + cRunListGap) * static_cast< f32 >(i), list, y, cRunSmallSize, rWords.mCapHeight);
            rOut.mTables[i] = rOut.mLists[i].mInk;
        }
        for (u32 i = 0; i < NEBULA_BENCHMARK_BUCKETS; i++) {
            Box& rTable = rOut.mTables[NebulaRunGraph::isCpu(i) ? 0 : 1];
            const f32 top = partsTop - cPartHeight * static_cast< f32 >(NebulaRunGraph::rowOf(i));
            rOut.mParts[i] = lineAt(rTable.mLeft, list, top, cRunSmallSize, rWords.mCapHeight);
            rOut.mBars[i] = {rTable.mLeft, top - smallCaps - cPartBarGap, list, cPartBar};
            rTable.mHeight = rTable.mTop - rOut.mBars[i].bottom();
            foot = rOut.mBars[i].bottom() < foot ? rOut.mBars[i].bottom() : foot;
        }
        y = foot - cRowGap - cLineSize * cInkAbove;
        rOut.mStop = {left, y, inner, rWords.mStopRow};
        const f32 height = cRunPad - rOut.mStop.bottom();
        rOut.mCard = {-width * 0.5f, 0.0f, width, height};

        const f32 up = height * 0.5f;
        Line* const lines[] = {&rOut.mTitle, &rOut.mStep, &rOut.mTime, &rOut.mLists[0], &rOut.mLists[1]};
        for (Line* pLine : lines) {
            pLine->mMiddle += up;
            pLine->mInk.mTop += up;
        }
        Box* const boxes[] = {&rOut.mCard, &rOut.mProgress, &rOut.mPlot, &rOut.mBudget, &rOut.mTables[0], &rOut.mTables[1], &rOut.mStop};
        for (Box* pBox : boxes) {
            pBox->mTop += up;
        }
        for (u32 i = 0; i < NEBULA_BENCHMARK_BUCKETS; i++) {
            rOut.mParts[i].mMiddle += up;
            rOut.mParts[i].mInk.mTop += up;
            rOut.mBars[i].mTop += up;
        }
    }

    // The middle of the 60 FPS line's name: level with the line, its ink never above or below the plot.
    inline f32 budgetMiddle(const Layout& rLayout, f32 lineY, f32 capHeight) {
        const f32 half = cRunSmallSize * capHeight * 0.5f;
        const f32 highest = rLayout.mPlot.mTop - half - cRunSmallSize * cInkAbove;
        const f32 lowest = rLayout.mPlot.bottom() + half + cRunSmallSize * cInkBelow;
        return lineY > highest ? highest : lineY < lowest ? lowest : lineY;
    }
}  // namespace NebulaRunPanel
