// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The benchmark's run panel as it is drawn (native/petari/include/Game/Screen/NebulaRunPanel.hpp, NebulaRunGraph.hpp): its
// bands stand under one another and inside the card on every shape of screen, the two lists beside one another, and the
// graph's line and bars land in their own places once the pane has turned them over, not on another row's words.
#include "Game/Screen/NebulaBenchmarkSummary.hpp"
#include "Game/Screen/NebulaRunPanel.hpp"

#include "galaxy/ui/settings_benchmark_page.h"

#include <algorithm>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

namespace {
using NebulaRunGraph::Box;
using NebulaRunGraph::Corner;
using NebulaRunPanel::Layout;
using NebulaRunPanel::Words;

int failures = 0;

void expect(bool ok, const std::string& where, const char* what, double a = 0.0, double b = 0.0) {
    if (ok) return;
    ++failures;
    std::fprintf(stderr, "FAIL: %s: %s (%.3f, %.3f)\n", where.c_str(), what, a, b);
}

// The summary's graphs take every moment the host sends.
static_assert(galaxy::ui::kBenchmarkGraphColumns <= NebulaBenchmarkSummary::cColumnsMost);

constexpr float kCapHeight = 0.52f;  // NebulaUi's cCapHeight; the source check below holds it to that
// The least clear room between two bands, and between anything and the card's edge.
constexpr float kClear = 1.0f;

struct Screen {
    const char* name;
    double aspect;
};
constexpr Screen kScreens[] = {{"16:9", 16.0 / 9.0}, {"21:9", 21.0 / 9.0}, {"32:9", 32.0 / 9.0}, {"16:10", 1.6},
                               {"4:3", 4.0 / 3.0},   {"3:4 upright", 0.75}, {"9:16 upright", 9.0 / 16.0}};

// The layout canvas of a screen (NebulaFrameClock, ScreenUtil): 16:9's 810 by 456, wider or higher past it.
float canvas_width(double aspect) { return static_cast<float>(608.0 * 4.0 / 3.0 * std::max(1.0, aspect / (16.0 / 9.0))); }
float canvas_height(double aspect) { return static_cast<float>(456.0 * std::max(1.0, (16.0 / 9.0) / aspect)); }

Box join(const Box& a, const Box& b) {
    const float left = std::min(a.mLeft, b.mLeft), top = std::max(a.mTop, b.mTop);
    return {left, top, std::max(a.right(), b.right()) - left, top - std::min(a.bottom(), b.bottom())};
}
bool inside(const Box& a, const Box& in, float by) {
    return a.mLeft >= in.mLeft + by && a.right() <= in.right() - by && a.mTop <= in.mTop - by && a.bottom() >= in.bottom() + by;
}
bool apart(const Box& a, const Box& b) {
    return a.right() <= b.mLeft || b.right() <= a.mLeft || a.bottom() >= b.mTop || b.bottom() >= a.mTop;
}

// Where one quad of the graph lands: a pane's corners are y down from its place, and its matrix turns them over
// (Ui::Pane::LoadMtx, ReverseYAxis).
Box drawn(const Corner* quad) {
    float left = 1e9f, right = -1e9f, top = -1e9f, bottom = 1e9f;
    for (int i = 0; i < 4; ++i) {
        const Corner pane = NebulaRunGraph::toPane(quad[i]);
        const float y = -pane.y;
        left = std::min(left, pane.x);
        right = std::max(right, pane.x);
        top = std::max(top, y);
        bottom = std::min(bottom, y);
    }
    return {left, top, right - left, top - bottom};
}

void check_bands(const Layout& at, const std::string& where) {
    const Box header = join(at.mTitle.mInk, at.mStep.mInk);
    const Box& processor = at.mTables[0];
    const Box& gpu = at.mTables[1];
    // y is up: what stands lower has the smaller y.
    expect(at.mTitle.mInk.bottom() >= at.mStep.mInk.mTop + kClear, where, "the stage over the step");
    expect(header.bottom() >= at.mProgress.mTop + kClear, where, "the header over the progress bar", header.bottom(), at.mProgress.mTop);
    expect(at.mProgress.bottom() >= at.mTime.mInk.mTop + kClear, where, "the progress bar over the frame time");
    expect(at.mProgress.bottom() >= at.mPlot.mTop + kClear, where, "the progress bar over the graph");
    expect(at.mTime.mInk.bottom() >= at.mPlot.mTop + kClear, where, "the frame time over the graph", at.mTime.mInk.bottom(), at.mPlot.mTop);
    expect(at.mPlot.bottom() >= processor.mTop + kClear, where, "the graph over the processor's list", at.mPlot.bottom(), processor.mTop);
    expect(at.mPlot.bottom() >= gpu.mTop + kClear, where, "the graph over the graphics card's list", at.mPlot.bottom(), gpu.mTop);
    expect(processor.right() + kClear <= gpu.mLeft, where, "the lists beside one another", processor.right(), gpu.mLeft);
    expect(std::min(processor.bottom(), gpu.bottom()) >= at.mStop.mTop + kClear, where, "the lists over the footer",
           std::min(processor.bottom(), gpu.bottom()), at.mStop.mTop);
    expect(at.mPlot.right() + kClear <= at.mBudget.mLeft, where, "the 60 FPS line's name beside the graph");

    const Box* const all[] = {&header, &at.mProgress, &at.mTime.mInk, &at.mPlot, &at.mBudget, &processor, &gpu, &at.mStop};
    for (const Box* box : all) expect(inside(*box, at.mCard, 8.0f), where, "inside the card", box->mTop, box->bottom());
    expect(at.mCard.mTop == -at.mCard.bottom() && at.mCard.mLeft == -at.mCard.right(), where, "the card round its middle");

    // Each part's word over its own bar, and the bar clear of the next word.
    expect(at.mPartRoom > 60.0f, where, "room for a part's name", at.mPartRoom);
    for (u32 i = 0; i < NEBULA_BENCHMARK_BUCKETS; ++i) {
        const Box& table = at.mTables[NebulaRunGraph::isCpu(i) ? 0 : 1];
        expect(inside(at.mParts[i].mInk, table, 0.0f) && inside(at.mBars[i], table, 0.0f), where, "a part inside its list");
        for (u32 j = 0; j < NEBULA_BENCHMARK_BUCKETS; ++j) {
            expect(apart(at.mBars[i], at.mParts[j].mInk), where, "a bar over no word", i, j);
            expect(i == j || apart(at.mParts[i].mInk, at.mParts[j].mInk), where, "a word over no word", i, j);
        }
        for (const auto& list : at.mLists) expect(apart(at.mParts[i].mInk, list.mInk), where, "a list's name over its parts", i);
    }
}

// The graph as the game fills it, looked at where it lands.
void check_drawing(const Layout& at, const std::string& where, float frame_ms) {
    float frames[NEBULA_BENCHMARK_COLUMNS];
    for (u32 i = 0; i < NEBULA_BENCHMARK_COLUMNS; ++i) frames[i] = i % 7u == 3u ? frame_ms * 2.5f : frame_ms;
    std::vector<const Box*> words = {&at.mTitle.mInk, &at.mStep.mInk, &at.mTime.mInk, &at.mLists[0].mInk, &at.mLists[1].mInk, &at.mStop};
    for (const auto& part : at.mParts) words.push_back(&part.mInk);
    const auto over_words = [&](const Box& box) {
        return std::any_of(words.begin(), words.end(), [&](const Box* word) { return !apart(box, *word); });
    };

    static NebulaRunGraph::Quads quads;
    quads = NebulaRunGraph::Quads();
    NebulaRunGraph::line(quads, at.mPlot, frames, NEBULA_BENCHMARK_COLUMNS);
    const float soft = NebulaRunGraph::cLineHalf + NebulaRunGraph::cLineSoft + 0.01f;
    const Box plot = {at.mPlot.mLeft - soft, at.mPlot.mTop + soft, at.mPlot.mWidth + soft * 2.0f, at.mPlot.mHeight + soft * 2.0f};
    for (u32 i = 0; i < quads.count(); ++i) {
        const Box box = drawn(quads.corners() + i * 4u);
        expect(inside(box, plot, 0.0f), where, "the graph drawn in its place", box.mTop, at.mPlot.mTop);
        expect(!over_words(box), where, "the graph drawn over no word", box.mTop, box.bottom());
        expect(apart(box, at.mProgress) && apart(box, at.mBudget), where, "the graph clear of the bar and the line's name");
    }
    for (u32 part = 0; part < NEBULA_BENCHMARK_BUCKETS; ++part) {
        quads = NebulaRunGraph::Quads();
        NebulaRunGraph::bar(quads, at.mBars[part], 4.0f, 16.0f, NebulaRunGraph::isCpu(part));
        expect(quads.count() == 2u, where, "a bar on its track");
        for (u32 i = 0; i < quads.count(); ++i) {
            const Box box = drawn(quads.corners() + i * 4u);
            expect(inside(box, at.mBars[part], -0.01f), where, "a bar drawn in its place", box.mTop, at.mBars[part].mTop);
            expect(!over_words(box), where, "a bar drawn over no word", part, box.mTop);
        }
    }
    // The line's name stands level with the line and never leaves the graph's height.
    const float line = NebulaRunGraph::lineY(at.mPlot, NebulaRunGraph::cTargetFps, NebulaRunGraph::plotFps(frames, NEBULA_BENCHMARK_COLUMNS));
    const float middle = NebulaRunPanel::budgetMiddle(at, line, kCapHeight);
    const float half = NebulaRunPanel::cRunSmallSize * kCapHeight * 0.5f;
    expect(middle + half + NebulaRunPanel::cRunSmallSize * NebulaRunPanel::cInkAbove <= at.mPlot.mTop + 0.01f &&
               middle - half - NebulaRunPanel::cRunSmallSize * NebulaRunPanel::cInkBelow >= at.mPlot.bottom() - 0.01f,
           where, "the 60 FPS line's name within the graph's height", middle, line);
    expect(std::max(line - middle, middle - line) < 4.0f, where, "and beside its line", middle, line);
}

std::string text_of(const char* path) {
    std::ifstream in(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}
}  // namespace

int main() {
    // "60 FPS" and a part's widest time, from the narrowest language to well past the widest (39.3 units); the stop's row as
    // words alone, a keyboard's key and a controller's button.
    constexpr float kBudgets[] = {24.0f, 32.0f, 48.0f};
    constexpr float kTimes[] = {34.0f, 40.0f, 52.0f};
    constexpr float kStops[] = {13.0f * kCapHeight, 13.0f * 1.3f * 0.62f, 13.0f * 1.35f};
    for (const Screen& screen : kScreens) {
        const float wide = canvas_width(screen.aspect), high = canvas_height(screen.aspect);
        for (const float budget : kBudgets) {
            for (const float time : kTimes) {
                for (const float stop : kStops) {
                    Layout at;
                    NebulaRunPanel::place(at, NebulaRunPanel::widthOn(wide), Words{kCapHeight, stop, budget, time});
                    const std::string where = std::string(screen.name) + ", stop " + std::to_string(stop);
                    const float margin = NebulaSettingsLayout::cMargin;
                    expect(at.mCard.mWidth + margin * 2.0f <= wide && at.mCard.mHeight + margin * 2.0f <= high, where, "the card on the screen",
                           at.mCard.mHeight, high);
                    check_bands(at, where);
                    for (const float ms : {4.0f, 12.3f, 16.7f, 40.0f, 170.0f}) check_drawing(at, where, ms);
                }
            }
        }
    }

    // The game draws the graph through toPane, and its capitals are as high as they are here.
    const std::string menu = text_of(NEBULA_GAME_SCREEN "/src/Game/Screen/NebulaSettingsMenu.cpp");
    const std::size_t pane = menu.find("void drawQuads(");
    const std::size_t end = pane == std::string::npos ? pane : menu.find("class RunGraphPane", pane);
    const std::string draws = end == std::string::npos ? std::string() : menu.substr(pane, end - pane);
    expect(draws.find("NebulaRunGraph::toPane(pFrom[i])") != std::string::npos && draws.find("pFrom[i].y") == std::string::npos, "the game",
           "its graph goes through toPane");
    expect(menu.find("NebulaRunPanel::place(mPlaces,") != std::string::npos, "the game", "its panel is placed by NebulaRunPanel");
    expect(text_of(NEBULA_GAME_SCREEN "/include/Game/Screen/NebulaUi.hpp").find("cCapHeight = 0.52f;") != std::string::npos, "the game",
           "a capital's height");

    if (failures == 0) std::printf("benchmark panel: all passed\n");
    return failures == 0 ? 0 : 1;
}
