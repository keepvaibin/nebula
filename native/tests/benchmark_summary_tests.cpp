// The benchmark results' summary (NebulaBenchmarkSummary.hpp): on every shape of screen its graphs and figures stand inside
// their room and clear of one another; in two columns they are of one width, with their first and last words level; the
// figures are as large as any arrangement allows, but for a little; the graphs' scales start at 0 and reach over their lines
// and their frames; and everything a graph draws stays on its plot.
#include "Game/Screen/NebulaBenchmarkSummary.hpp"

#include <cmath>
#include <cstdio>
#include <initializer_list>
#include <limits>

namespace {
    using namespace NebulaBenchmarkSummary;
    int sFailures = 0;

    void expect(bool ok, const char* pWhere, const char* pWhat, double a = 0.0, double b = 0.0) {
        if (!ok) {
            sFailures++;
            std::fprintf(stderr, "FAIL: %s: %s (%.3f, %.3f)\n", pWhere, pWhat, a, b);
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
    // `over` drawn on `under` by its own alpha.
    u32 on(u32 over, u32 under) {
        const u32 alpha = over & 0xFF;
        u32 out = 0xFF;
        for (int shift = 8; shift < 32; shift += 8) {
            const u32 c = ((over >> shift & 0xFF) * alpha + (under >> shift & 0xFF) * (255 - alpha)) / 255;
            out |= c << shift;
        }
        return out;
    }

    bool inside(const Box& rBox, const Box& rRoom) {
        return rBox.mLeft >= rRoom.mLeft - 0.01f && rBox.right() <= rRoom.right() + 0.01f && rBox.mTop <= rRoom.mTop + 0.01f &&
               rBox.bottom() >= rRoom.bottom() - 0.01f;
    }
    bool apart(const Box& a, const Box& b, f32 by) {
        return a.right() + by <= b.mLeft + 0.01f || b.right() + by <= a.mLeft + 0.01f || a.bottom() - by >= b.mTop - 0.01f ||
               b.bottom() - by >= a.mTop - 0.01f;
    }

    // The results window's room on a screen (NebulaSettingsMenu.cpp place, placeResults): 456 units high, at least 480 wide.
    struct Screen {
        const char* mName;
        f32 mAspect;
        Shape mShape;  // with figures of everyday width
    };
    const Screen cScreens[] = {{"4:3", 4.0f / 3.0f, ShapeColumns},   {"3:2", 1.5f, ShapeColumns},          {"16:10", 1.6f, ShapeColumns},
                               {"16:9", 16.0f / 9.0f, ShapeColumns}, {"20:9", 20.0f / 9.0f, ShapeColumns}, {"21:9", 64.0f / 27.0f, ShapeColumns},
                               {"32:9", 32.0f / 9.0f, ShapeColumns}, {"1:1", 1.0f, ShapeAbove},          {"3:4", 0.75f, ShapeStacked},
                               {"9:16", 9.0f / 16.0f, ShapeStacked}, {"9:20", 9.0f / 20.0f, ShapeStacked}};
    Room roomOf(f32 aspect) {
        f32 high = 456.0f;
        f32 wide = high * aspect;
        if (wide < 480.0f) {
            high = 480.0f / aspect;
            wide = 480.0f;
        }
        const f32 panel = least(wide - 24.0f, 900.0f) - 24.0f;
        const f32 tallest = high - 48.0f;
        const f32 tall = least(panel * 1.2f, tallest);  // NebulaSettingsMenu.cpp cResultsMostHigh
        return {panel - 44.0f, tall - 44.0f - 19.0f * 0.52f - 30.0f - 32.0f, 20.0f, 13, 262.0f};
    }

    void checkPlaces(const char* pWhere, const Room& rRoom, const Places& rPlaces) {
        const Box room = {-rRoom.mWidth * 0.5f, rRoom.mHeight * 0.5f, rRoom.mWidth, rRoom.mHeight};
        expect(inside(rPlaces.mTable, room), pWhere, "the figures in the room", rPlaces.mTable.bottom(), room.bottom());
        expect(rRoom.mRowWidth * rPlaces.mScale <= rPlaces.mTable.mWidth + 0.01f, pWhere, "the widest figure in its column",
               rRoom.mRowWidth * rPlaces.mScale, rPlaces.mTable.mWidth);
        const f32 half = cRowPitch * rPlaces.mScale * 0.5f;
        const f32 last = rPlaces.mFirst - rPlaces.mPitch * static_cast< f32 >(rRoom.mRows - 1);
        expect(rPlaces.mPitch >= cRowPitch * rPlaces.mScale * 0.95f, pWhere, "a figure's line no lower than its words", rPlaces.mPitch,
               cRowPitch * rPlaces.mScale);
        // A capital is about 0.52 of 13.5 units high: the words themselves stay in the column, whatever their line's room.
        const f32 capital = 13.5f * 0.52f * rPlaces.mScale * 0.5f;
        expect(rPlaces.mFirst + capital <= rPlaces.mTable.mTop + 0.01f && last - capital >= rPlaces.mTable.bottom() - 0.01f, pWhere,
               "the figures' words in their column", rPlaces.mFirst + half, last - half);
        if (rPlaces.mShape == ShapeTable) {
            return;
        }
        for (u32 i = 0; i < 2; i++) {
            const Box& rPanel = rPlaces.mPanels[i];
            const Box& rPlot = rPlaces.mPlots[i];
            expect(inside(rPanel, room) && inside(rPlot, rPanel), pWhere, "a graph in the room, its plot in it", i);
            expect(apart(rPanel, rPlaces.mTable, rPlaces.mShape == ShapeColumns ? cGutter : cPanelGap), pWhere, "a graph clear of the figures", i);
            expect(near(rPlot.mLeft - rPanel.mLeft, rRoom.mAxis + cTickGap) && near(rPlot.right(), rPanel.right()), pWhere,
                   "room for a plot's values, and its right edge on the column's", i);
            expect(rPlot.mHeight >= cPlotLeast - 0.01f && rPlot.mWidth >= cPlotLeastWidth, pWhere, "a plot that can be read", rPlot.mWidth,
                   rPlot.mHeight);
            expect(near(rPanel.mTop - rPlot.mTop, cHeadRow + cHeadGap) && near(rPlot.bottom() - rPanel.bottom(), cStageGap + cStageRow), pWhere,
                   "room for its name and its stages", i);
        }
        const Box& a = rPlaces.mPanels[0];
        const Box& b = rPlaces.mPanels[1];
        expect(apart(a, b, rPlaces.mShape == ShapeAbove ? cGutter : cPanelGap), pWhere, "the two graphs apart");
        expect(near(a.mWidth, b.mWidth) && near(a.mHeight, b.mHeight) && near(rPlaces.mPlots[0].mHeight, rPlaces.mPlots[1].mHeight), pWhere,
               "the two graphs of one size");
        if (rPlaces.mShape == ShapeColumns) {
            expect(near(a.mWidth, rPlaces.mTable.mWidth) && near(a.mLeft, -rPlaces.mTable.right()), pWhere, "two equal columns round the middle",
                   a.mWidth, rPlaces.mTable.mWidth);
            expect(near(rPlaces.mFirst, a.mTop - cHeadRow * 0.5f), pWhere, "the first figure level with the first graph's name", rPlaces.mFirst,
                   a.mTop);
            // Level unless the graphs' least height holds the body higher than the figures' lines at their most apart reach.
            const f32 reach = cRowPitchMost * static_cast< f32 >(rRoom.mRows - 1) + (cHeadRow + cStageRow) * 0.5f;
            if (rRoom.mRows > 1 && (rPlaces.mPitch < cRowPitchMost - 0.001f || reach >= cPanelLeast * 2.0f + cPanelGap)) {
                expect(near(last, b.bottom() + cStageRow * 0.5f), pWhere, "the last figure level with the last graph's stages", last, b.bottom());
            }
            expect(near(room.mTop - a.mTop, b.bottom() - room.bottom()) && near(a.mTop, rPlaces.mTable.mTop) &&
                       near(b.bottom(), rPlaces.mTable.bottom()),
                   pWhere, "the body on the room's middle, the figures' column as high as the graphs", room.mTop - a.mTop, b.bottom() - room.bottom());
        }
    }

    // Everything drawn stands on the plot, a line's thickness past it at most.
    void checkDrawn(const char* pWhere, const Quads& rQuads, const Box& rPlot) {
        expect(rQuads.count() > 0 && rQuads.count() < cMostQuads, pWhere, "shapes, and room for all of them", rQuads.count(), cMostQuads);
        const f32 soft = NebulaRunGraph::cLineHalf + NebulaRunGraph::cLineSoft + 0.02f;
        for (u32 i = 0; i < rQuads.count() * 4; i++) {
            const Corner& c = rQuads.corners()[i];
            const bool in = std::isfinite(c.x) && std::isfinite(c.y) && c.x >= rPlot.mLeft - soft && c.x <= rPlot.right() + soft &&
                            c.y <= rPlot.mTop + soft && c.y >= rPlot.bottom() - soft;
            expect(in, pWhere, "a shape on the plot", c.x, c.y);
            if (!in) {
                return;
            }
        }
    }
    u32 countOf(const Quads& rQuads, u32 color) {
        u32 count = 0;
        for (u32 i = 0; i < rQuads.count(); i++) {
            bool all = true;
            for (u32 k = 0; k < 4; k++) {
                all = all && rQuads.corners()[i * 4 + k].color == color;
            }
            count += all ? 1 : 0;
        }
        return count;
    }
}  // namespace

int main() {
    // Every shape of screen, with few and many figures, short and long ones (a long language), narrow and wide values.
    for (const Screen& rScreen : cScreens) {
        const Room everyday = roomOf(rScreen.mAspect);
        const Places places = arrange(everyday, true);
        expect(places.mShape == rScreen.mShape, rScreen.mName, "its arrangement", places.mShape, rScreen.mShape);
        for (const u32 rows : {2u, 8u, 13u, 15u}) {
            for (const f32 wide : {120.0f, 262.0f, 330.0f, 430.0f}) {
                for (const f32 axis : {14.0f, 24.0f, 38.0f}) {
                    Room room = everyday;
                    room.mRows = rows;
                    room.mRowWidth = wide;
                    room.mAxis = axis;
                    const Places at = arrange(room, true);
                    checkPlaces(rScreen.mName, room, at);
                    expect(at.mShape != ShapeTable, rScreen.mName, "the graphs are shown", rows, wide);
                    expect(at.mScale >= 0.62f, rScreen.mName, "figures that can be read", at.mScale, wide);
                    // No other arrangement has figures much larger.
                    for (const Shape shape : {ShapeColumns, ShapeAbove, ShapeStacked}) {
                        Places other;
                        if (tryShape(room, shape, &other)) {
                            expect(other.mScale <= at.mScale * cFavour * cFavour + 0.001f, rScreen.mName, "the largest figures, but for a little",
                                   other.mScale, at.mScale);
                        }
                    }
                    const Places alone = arrange(room, false);
                    expect(alone.mShape == ShapeTable, rScreen.mName, "no graphs: the figures alone");
                    checkPlaces(rScreen.mName, room, alone);
                }
            }
        }
    }
    {
        // A tall room: two columns would stand far shorter than it, so they win only with figures as large: here the graphs over
        // the figures have them a twentieth larger, which the columns' favour alone would have outweighed.
        const Room tall = {400.0f, 900.0f, 20.0f, 13, 196.0f};
        Places columns;
        expect(tryShape(tall, ShapeColumns, &columns) && columns.mTable.mHeight < tall.mHeight - 1.0f, "a tall room", "two columns shorter than it");
        checkPlaces("a tall room's two columns", tall, columns);
        const Places places = arrange(tall, true);
        expect(places.mShape == ShapeStacked && places.mScale > columns.mScale, "a tall room", "the graphs over the larger figures",
               places.mShape, places.mScale);
        checkPlaces("a tall room", tall, places);
        // Short figures, as large either way: the graphs over them, which fill the room's height.
        Room narrow = tall;
        narrow.mRowWidth = 120.0f;
        Places beside;
        const Places over = arrange(narrow, true);
        expect(tryShape(narrow, ShapeColumns, &beside) && near(beside.mScale, over.mScale) && over.mShape == ShapeStacked, "a tall room",
               "short figures: the graphs over them", over.mShape, over.mScale);
    }
    {
        // No room for a graph: the figures alone, in their room.
        const Room tiny = {200.0f, 70.0f, 20.0f, 6, 180.0f};
        const Places places = arrange(tiny, true);
        expect(places.mShape == ShapeTable, "a tiny room", "the figures alone");
        checkPlaces("a tiny room", tiny, places);
    }

    // The scales: from 0, at most four steps, over 60 FPS and 33.3 ms always, and over what was measured.
    const auto fpsOf = [](f32 fps) {
        const f32 ms[] = {1000.0f / fps, 1000.0f / (fps * 0.5f)};
        return fpsAxis(ms, 2);
    };
    const f32 cFastest[] = {24.0f, 60.0f, 75.0f, 118.0f, 143.0f, 240.0f, 650.0f, 3200.0f};
    const f32 cTops[] = {90.0f, 90.0f, 90.0f, 180.0f, 180.0f, 360.0f, 720.0f, 3840.0f};
    for (u32 i = 0; i < 8; i++) {
        const Axis axis = fpsOf(cFastest[i]);
        expect(near(axis.mTop, cTops[i]), "the frame rate's scale", "its top", axis.mTop, cTops[i]);
        expect(axis.ticks() >= 2 && axis.ticks() <= cTicksMost, "the frame rate's scale", "its values", axis.ticks());
        expect(axis.mTop >= cFastest[i] && axis.mTop > cReferenceFps[0], "the frame rate's scale", "over 60 FPS and the fastest", axis.mTop);
    }
    f32 ms[240];
    for (f32& rMs : ms) {
        rMs = 12.0f;
    }
    expect(near(msAxis(ms, 240).mTop, 40.0f) && near(msAxis(ms, 240).mStep, 10.0f), "the frame time's scale", "over 33.3 ms on a fast device");
    ms[10] = 900.0f;
    ms[90] = 700.0f;
    expect(near(msAxis(ms, 240).mTop, 40.0f), "the frame time's scale", "two long loads do not press the run flat", msAxis(ms, 240).mTop);
    for (u32 i = 100; i < 160; i++) {
        ms[i] = 70.0f;
    }
    expect(near(msAxis(ms, 240).mTop, 80.0f), "the frame time's scale", "a slow device's frames are on it", msAxis(ms, 240).mTop);
    ms[5] = 0.0f;
    ms[6] = std::numeric_limits< f32 >::quiet_NaN();
    expect(near(msAxis(ms, 240).mTop, 80.0f), "the frame time's scale", "what is no time has no say", msAxis(ms, 240).mTop);

    // The plots: two stages of steady frames with one stutter.
    static Quads quads;
    static f32 mean[cColumnsMost];
    static f32 longest[cColumnsMost];
    for (u32 i = 0; i < cColumnsMost; i++) {
        mean[i] = 10.0f;
        longest[i] = 12.0f;
    }
    longest[40] = 50.0f;
    const u32 stages[] = {0, 100};
    const Box box = {-200.0f, 90.0f, 310.0f, 80.0f};
    for (const bool rate : {true, false}) {
        const char* const pWhere = rate ? "the frame rate's plot" : "the frame time's plot";
        const Axis axis = rate ? fpsAxis(mean, 240) : msAxis(longest, 240);
        quads.clear();
        plot(quads, box, axis, rate, mean, longest, 240, stages, 2, 456.0f / 1080.0f);
        checkDrawn(pWhere, quads, box);
        expect(countOf(quads, cGrid) == axis.ticks(), pWhere, "a line for each value", countOf(quads, cGrid), axis.ticks());
        expect(countOf(quads, cStageLine) == 1, pWhere, "the second stage's edge");
        expect(countOf(quads, cSlowBand) == 1 && countOf(quads, cBand) == 239, pWhere, "the stutter's band is red, no other", countOf(quads, cSlowBand));
        // The line has a piece between each two moments but across the stages' edge.
        expect(countOf(quads, NebulaRunGraph::cLine) == 238, pWhere, "the line, broken at the stage's edge", countOf(quads, NebulaRunGraph::cLine));
        expect(countOf(quads, cReferenceInk[0]) == 31 && countOf(quads, cReferenceInk[1]) == 62, pWhere, "the references' dashes",
               countOf(quads, cReferenceInk[0]), countOf(quads, cReferenceInk[1]));
        // Each reference at its own value's height, and 30 FPS under 60 (33.3 ms over 16.7).
        f32 heights[2] = {0.0f, 0.0f};
        for (u32 i = 0; i < quads.count(); i++) {
            const Corner* const pCorners = quads.corners() + i * 4;
            for (u32 k = 0; k < 2; k++) {
                heights[k] = pCorners[0].color == cReferenceInk[k] ? (pCorners[0].y + pCorners[2].y) * 0.5f : heights[k];
            }
        }
        for (u32 k = 0; k < 2; k++) {
            const f32 value = rate ? cReferenceFps[k] : 1000.0f / cReferenceFps[k];
            expect(near(heights[k], box.bottom() + box.mHeight * value / axis.mTop, 0.5f), pWhere, "a reference at its value", heights[k], value);
        }
        expect(rate ? heights[0] > heights[1] : heights[0] < heights[1], pWhere, "which of the two is higher", heights[0], heights[1]);
        // Slower is lower in one and higher in the other.
        f32 slowTo = 0.0f;
        for (u32 i = 0; i < quads.count(); i++) {
            const Corner* const pCorners = quads.corners() + i * 4;
            if (pCorners[0].color == cSlowBand) {
                slowTo = rate ? pCorners[2].y : pCorners[0].y;
            }
        }
        expect(rate ? near(slowTo, box.bottom() + box.mHeight * 20.0f / axis.mTop) : near(slowTo, box.mTop), pWhere,
               "the stutter goes to its longest frame, or the plot's edge", slowTo);
    }
    {
        // The fullest plot there is fits, with the most moments, stages and the widest place, in both graphs.
        u32 many[cStagesMost];
        for (u32 i = 0; i < cStagesMost; i++) {
            many[i] = i * 10;
        }
        const Box wide = {-400.0f, 60.0f, 800.0f, 120.0f};
        quads.clear();
        plot(quads, wide, fpsAxis(mean, cColumnsMost), true, mean, longest, cColumnsMost, many, cStagesMost, 0.0f);
        plot(quads, wide, msAxis(longest, cColumnsMost), false, mean, longest, cColumnsMost, many, cStagesMost, 0.0f);
        for (u32 i = 0; i < 24; i++) {
            levelLine(quads, 0.0f, 1.0f, 0.0f, 0.0f, cRule);
        }
        checkDrawn("the fullest plots", quads, wide);
        // What is no time breaks the line and draws nothing.
        for (u32 i = 0; i < cColumnsMost; i++) {
            mean[i] = i % 3 == 0 ? 0.0f : i % 3 == 1 ? std::numeric_limits< f32 >::quiet_NaN() : 10.0f;
        }
        quads.clear();
        plot(quads, wide, fpsAxis(mean, cColumnsMost), true, mean, longest, cColumnsMost, many, cStagesMost, 0.5f);
        checkDrawn("a plot with no times", quads, wide);
        expect(countOf(quads, NebulaRunGraph::cLine) == 0, "a plot with no times", "no line");
    }

    // The marks are seen: the line and the references on the plot and on the bands, and a graph's dashes on the window.
    const u32 cWindow = NebulaSettingsPalette::cWindowArt;
    for (const u32 ink : {NebulaRunGraph::cLine, cReferenceInk[0], cReferenceInk[1]}) {
        expect(contrast(ink, NebulaRunGraph::cPlot) >= 3.0, "the colours", "a line on the plot", contrast(ink, NebulaRunGraph::cPlot));
        expect(contrast(ink, cWindow) >= 3.0, "the colours", "its sample on the window", contrast(ink, cWindow));
    }
    expect(contrast(NebulaRunGraph::cLine, on(cBand, NebulaRunGraph::cPlot)) >= 3.0, "the colours", "the line on its band",
           contrast(NebulaRunGraph::cLine, on(cBand, NebulaRunGraph::cPlot)));
    expect(contrast(on(cSlowBand, NebulaRunGraph::cPlot), NebulaRunGraph::cPlot) >= 3.0, "the colours", "a stutter on the plot",
           contrast(on(cSlowBand, NebulaRunGraph::cPlot), NebulaRunGraph::cPlot));
    expect(cDash[0] >= cDash[1] * 2.0f, "the references", "told apart without colour", cDash[0], cDash[1]);

    if (sFailures == 0) {
        std::printf("benchmark summary: all passed\n");
    }
    return sFailures == 0 ? 0 : 1;
}
