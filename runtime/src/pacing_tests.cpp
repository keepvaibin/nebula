// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// galaxy::pacing::Window on synthetic runs whose measures are known by arithmetic: a clock of 10 MHz, steps at 60 a
// second, a display at 60 Hz or 120 Hz.
#include "galaxy/pacing.h"
#include "galaxy/pacing_recorder.h"
#include "galaxy/platform_time.h"
#include "galaxy/render/list_still.h"
#include "galaxy/render/pace_fault.h"
#include "galaxy/render/present_clock.h"

#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <thread>
#include <vector>

namespace {

constexpr std::int64_t kHz = 10'000'000;               // ticks a second
constexpr double kStep = kHz / 60.0;                   // 166666.67 ticks
constexpr std::int64_t kRefresh60 = kHz / 60;          // 166666
constexpr std::int64_t kRefresh120 = kHz / 120;        // 83333

std::int64_t at(double ticks) { return static_cast<std::int64_t>(std::llround(ticks)); }

bool expect(bool ok, const char* what) {
    if (!ok) std::fprintf(stderr, "FAILED: %s\n", what);
    return ok;
}

bool close_to(double a, double b, double within) { return std::abs(a - b) <= within; }

// n steps at 60 a second; one real picture per step, shown `latency` refreshes after its step began; picture `late`
// (when not negative) one refresh later than that; picture `lost` (when not negative) with no report (displayed 0).
galaxy::pacing::Window sixty(int n, int latency, int late, int lost = -1) {
    galaxy::pacing::Window w;
    for (int i = 0; i < n; ++i) {
        const double step = 1'000'000.0 + i * kStep;
        w.add_step(at(step));
        galaxy::pacing::Picture p;
        p.step_qpc = at(step);
        p.content_qpc = at(step);
        p.asked_qpc = at(step + latency * kStep);
        p.displayed_qpc = i == lost ? 0 : at(step + (latency + (i == late ? 1 : 0)) * kStep);
        p.render_ns = 2'000'000;
        w.add_picture(p);
    }
    return w;
}

// Ten pictures at 60 Hz, one a step; those from `late` on shown a refresh later than asked (one missed refresh, before
// picture `late`). Each takes its still run from `runs` (pacing.h Picture::still_run).
galaxy::pacing::Summary held(const std::vector<std::uint64_t>& runs, int late, bool called_early = false) {
    galaxy::pacing::Window w;
    for (int i = 0; i < static_cast<int>(runs.size()); ++i) {
        galaxy::pacing::Picture p;
        p.content_qpc = at(i * kStep);
        p.asked_qpc = at(1'000'000.0 + i * kStep);
        p.displayed_qpc = at(1'000'000.0 + (i + (i >= late ? 1 : 0)) * kStep);
        p.called_qpc = called_early ? p.asked_qpc - 2 * kRefresh60 : p.asked_qpc + 2 * kRefresh60;
        p.still_run = runs[static_cast<std::size_t>(i)];
        w.add_picture(p);
    }
    return w.summarize(kRefresh60, kHz);
}

// A list as a load draws it: one pass of one item, a block with one joint, rows of constants and one ring vertex. A copy
// of it at other addresses draws the same.
struct List {
    NebulaFramePass pass{};
    NebulaFrameItem item{};
    float joints[3][4]{{1, 0, 0, 0}, {0, 1, 0, 0}, {0, 0, 1, 0}};
    std::uint32_t scale_flags = ~0u;
    NebulaFrameBlock block{};
    float rows[2][4]{{1, 1, 1, 1}, {0, 0, 0, 1}};
    std::uint32_t coord_rows = 0u;
    NebulaFrameConstants constants{};
    float ring[4]{10, 20, 0, 1};  // a moving overlay's corner: the scenario select, the pointer, a loading mark
    NebulaCall call{};
    NebulaFrameList list{};
    List() {
        pass.kind = NEBULA_PASS_DRAW;
        pass.item_count = 1;
        item.count = 1;
        block.joint_count = 1;
        constants.slot = NEBULA_NONE32;
        constants.vertex_rows = 1;
        constants.pixel_rows = 1;
        constants.coord_row_count = 1;
    }
    const NebulaFrameList* built() {
        block.joints = joints;
        block.scale_flags = &scale_flags;
        constants.rows = rows;
        constants.coord_rows = &coord_rows;
        list.passes = &pass;
        list.pass_count = 1;
        list.items = &item;
        list.item_count = 1;
        list.blocks = &block;
        list.block_count = 1;
        list.constants = &constants;
        list.constants_count = 1;
        list.ring_vertices = ring;
        list.ring_vertex_bytes = sizeof(ring);
        return &list;
    }
};

bool still_cases() {
    bool ok = true;
    // The count: a miss between two pictures of one still run is counted apart; anything else stays a player's miss.
    {
        const galaxy::pacing::Summary s = held({7, 7, 7, 7, 7, 7, 7, 7, 7, 7}, 5);
        ok &= expect(s.missed_refreshes == 1 && s.missed_still == 1 && s.missed_system == 0, "a miss on a still picture");
        ok &= expect(held({0, 0, 0, 0, 0, 0, 0, 0, 0, 0}, 5).missed_still == 0, "a moving miss is not still");
        ok &= expect(held({7, 7, 7, 7, 7, 0, 0, 0, 0, 0}, 5).missed_still == 0, "the late picture moving: a player's miss");
        ok &= expect(held({0, 0, 0, 0, 0, 7, 7, 7, 7, 7}, 5).missed_still == 0, "the held picture moving: a player's miss");
        ok &= expect(held({7, 7, 7, 7, 7, 8, 8, 8, 8, 8}, 5).missed_still == 0, "two runs: the picture changed");
        const galaxy::pacing::Summary system = held({7, 7, 7, 7, 7, 7, 7, 7, 7, 7}, 5, true);
        ok &= expect(system.missed_system == 1 && system.missed_still == 0, "the system's miss stays the system's");
        // A picture between the two with no display report (it may have been on the screen) breaks the run.
        galaxy::pacing::Window w;
        for (int i = 0; i < 3; ++i) {
            galaxy::pacing::Picture p;
            p.asked_qpc = at(1'000'000.0 + i * kStep);
            p.displayed_qpc = i == 0 ? p.asked_qpc : i == 1 ? 0 : at(1'000'000.0 + 4 * kStep);
            p.still_run = i == 1 ? 0u : 7u;
            w.add_picture(p);
        }
        const galaxy::pacing::Summary s2 = w.summarize(kRefresh60, kHz);
        ok &= expect(s2.missed_refreshes == 2 && s2.missed_still == 0, "a moving picture between the two: a player's miss");
    }
    // The lists: the same draws while covered are one run; any change of what is drawn is a moving picture.
    {
        galaxy::render::ListStill still;
        List a, b, c;
        ok &= expect(still.arrive(a.built(), true, false) == 0u, "the first covered list: moving");
        const std::uint64_t run = still.arrive(b.built(), true, false);
        ok &= expect(run != 0u, "the same draws at other addresses: still");
        c.list.game_frame = 99;
        ok &= expect(still.arrive(c.built(), true, false) == run, "again: the same run (the host's frame number aside)");
        ok &= expect(still.arrive(a.built(), false, false) == 0u, "in play: never still");
        ok &= expect(still.arrive(a.built(), true, false) == 0u, "the first covered list after play: moving");
        const std::uint64_t next = still.arrive(a.built(), true, false);
        ok &= expect(next != 0u && next != run, "a new run after play");
        ok &= expect(still.arrive(a.built(), true, true) == 0u, "an image written again: moving");
        ok &= expect(still.arrive(nullptr, true, false) == 0u, "no list: moving");
    }
    // Each thing a moving overlay changes, behind the same pointers.
    const auto moves = [&ok](void (*change)(List&), const char* what) {
        galaxy::render::ListStill still;
        List a;
        (void)still.arrive(a.built(), true, false);
        const bool was = still.arrive(a.built(), true, false) != 0u;
        change(a);
        ok &= expect(was && still.arrive(a.built(), true, false) == 0u, what);
    };
    moves([](List& l) { l.ring[0] += 1.0f; }, "a ring vertex moved (an overlay over a black load)");
    moves([](List& l) { l.joints[0][3] += 1.0f; }, "a joint moved behind the same pointer");
    moves([](List& l) { l.scale_flags = 0u; }, "a scale flag changed");
    moves([](List& l) { l.rows[1][3] = 0.5f; }, "a material's row changed (a fade, a blink)");
    moves([](List& l) { l.coord_rows = 1u; }, "a coordinate row changed");
    moves([](List& l) { l.item.textures = 3u; }, "an item changed");
    moves([](List& l) { l.pass.clear_rgba = 0xFFFFFFFFu; }, "a pass changed");
    moves([](List& l) { l.list.flags = NEBULA_FRAME_HAS_SCENE; }, "the list's flags changed");
    moves([](List& l) { l.list.native_calls = &l.call; l.list.native_call_count = 1; }, "a native call draws by itself");
    {
        galaxy::render::ListStill still;
        List a;
        a.pass.kind = NEBULA_PASS_POST;
        (void)still.arrive(a.built(), true, false);
        ok &= expect(still.arrive(a.built(), true, false) == 0u, "a post program draws by itself: never still");
    }
    // The recorder: the line carries missed_still; a picture not told its run is moving.
    for (const bool told : {true, false}) {
        static std::vector<std::string> lines;
        lines.clear();
        galaxy::pacing::reset_for_test([](const std::string& text) { lines.push_back(text); });
        const std::int64_t f = galaxy::qpc_frequency();
        // A picture's call is stamped by the real clock as it is presented, so its shown time must lie in the past for the
        // call to come after its refresh was due (the game's miss), and above 0: a negative shown time is a picture that
        // never reached the display. A fresh WSL machine's clock starts at 0 (Icarus: 10 s when the tests began), so only
        // the two seconds around the late picture are drawn, shown 5 to 3 s ago; the steps run on from now.
        while (galaxy::qpc_now() < 6 * f) {
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
        }
        const std::int64_t now = galaxy::qpc_now();
        const auto moment = [&](int i) { return now + static_cast<std::int64_t>(std::llround(i * static_cast<double>(f) / 60.0)); };
        const auto shown = [&](int i) { return now - 3 * f + static_cast<std::int64_t>(std::llround((i - 360) * static_cast<double>(f) / 60.0)); };
        for (int i = 0; i <= 601; ++i) {
            galaxy::pacing::step(moment(i));
            if (i < 240 || i > 360) continue;
            // Picture 300 on, shown a refresh later than asked; its call after its refresh was due (the game's miss).
            galaxy::pacing::describe(moment(i + 1000), moment(i), moment(i), false);
            if (told) galaxy::pacing::shows_still_run(5);
            galaxy::pacing::presented(static_cast<std::uint64_t>(i + 1));
            galaxy::pacing::displayed(static_cast<std::uint64_t>(i + 1), shown(i + (i >= 300 ? 1 : 0)), f / 60);
        }
        const std::string l = lines.empty() ? std::string{} : lines.front();
        const auto value = [&l](const char* key) {
            const std::string k = std::string(" ") + key + "=";
            const std::size_t found = l.find(k);
            return found == std::string::npos ? -1.0 : std::strtod(l.c_str() + found + k.size(), nullptr);
        };
        ok &= expect(value("missed") == 1.0 && value("missed_system") == 0.0 && value("missed_still") == (told ? 1.0 : 0.0),
                     told ? "the line: the miss on a still picture" : "the line: no run told, a player's miss");
        galaxy::pacing::reset_for_test(nullptr);
    }
    // No moment reported (Vulkan under X11): the window's refresh_ms is the display's stated period, no picture is
    // judged (displayed=0, on_time=0); a reported period still wins over the stated one.
    for (const bool reports : {false, true}) {
        static std::vector<std::string> lines;
        lines.clear();
        galaxy::pacing::reset_for_test([](const std::string& text) { lines.push_back(text); });
        const std::int64_t f = galaxy::qpc_frequency();
        const std::int64_t now = galaxy::qpc_now();
        const auto moment = [&](int i) { return now + static_cast<std::int64_t>(std::llround(i * static_cast<double>(f) / 60.0)); };
        for (int i = 0; i <= 601; ++i) {
            galaxy::pacing::step(moment(i));
            if (i > 590) continue;
            galaxy::pacing::describe(moment(i + 1), moment(i), moment(i), false);
            galaxy::pacing::presented(reports ? static_cast<std::uint64_t>(i + 1) : 0u);
            galaxy::pacing::stated_period(reports ? 0 : f / 240);
            if (reports) galaxy::pacing::displayed(static_cast<std::uint64_t>(i + 1), moment(i + 1), f / 60);
        }
        const std::string l = lines.empty() ? std::string{} : lines.front();
        const auto value = [&l](const char* key) {
            const std::string k = std::string(" ") + key + "=";
            const std::size_t found = l.find(k);
            return found == std::string::npos ? -1.0 : std::strtod(l.c_str() + found + k.size(), nullptr);
        };
        if (reports) {
            ok &= expect(std::abs(value("refresh_ms") - 16.667) < 0.01, "a reported period is the line's");
        } else {
            const bool stated = std::abs(value("refresh_ms") - 4.167) < 0.01 && value("displayed") == 0.0 &&
                                value("on_time") == 0.0 && value("pictures") > 500.0;
            ok &= expect(stated, "no moment reported: the display's stated period, nothing judged");
            if (!stated) std::fprintf(stderr, "%s\n", l.c_str());
        }
        galaxy::pacing::reset_for_test(nullptr);
    }
    return ok;
}

}  // namespace

int main() {
    bool ok = true;

    // The GPU's time per scene frame (gold6 playtest): a window whose frames ran past the refresh says so, apart from
    // the misses the present call's time alone puts on the system.
    {
        galaxy::pacing::Window w = sixty(601, 2, -1);
        std::vector<float> ms(600, 12.0f);
        for (std::size_t i = 0; i < 87u; ++i) ms[i * 6u] = 19.0f;  // 87 frames past 16.667 ms
        w.set_gpu_ms(ms, 31.0f);
        const galaxy::pacing::Summary s = w.summarize(kRefresh60, kHz);
        ok &= expect(s.gpu_known && s.gpu_frames == 600u, "the window's GPU frames");
        ok &= expect(s.gpu_over_refresh == 87u, "the frames past the refresh, counted");
        ok &= expect(close_to(s.gpu_p99_us, 19000.0, 1.0) && close_to(s.gpu_max_us, 31000.0, 1.0), "p99 and the longest of all");
        const std::string l = galaxy::pacing::line(s);
        ok &= expect(l.find(" gpu_over_refresh=87") != std::string::npos && l.find(" gpu_p99_us=19000.0") != std::string::npos,
                     "and the line says them");
        w.next();
        const galaxy::pacing::Summary none = w.summarize(kRefresh60, kHz);
        ok &= expect(!none.gpu_known && galaxy::pacing::line(none).find(" gpu_") == std::string::npos,
                     "the next window starts with none, and its line leaves them out");
    }

    // Even pictures at 60 Hz: 601 steps over exactly 10 s.
    {
        const galaxy::pacing::Summary s = sixty(601, 2, -1).summarize(kRefresh60, kHz);
        ok &= expect(close_to(s.seconds, 10.0, 1e-6), "601 steps span 10 s");
        ok &= expect(close_to(s.steps_per_second, 60.0, 0.006), "60.000 steps a second (within 0.01%)");
        ok &= expect(s.pictures == 601 && s.displayed == 601, "every picture displayed");
        ok &= expect(s.animation_within_1ms == 1.0 && s.animation_p99_us < 1.0, "no animation error");
        ok &= expect(s.missed_refreshes == 0 && s.doubled_pictures == 0 && s.on_time == 600, "every refresh on time");
        ok &= expect(close_to(s.delay_avg_us, 2 * 1e6 / 60, 1.0), "delay: two refreshes");
        ok &= expect(close_to(s.render_avg_us, 2000.0, 0.01) && s.generated == 0, "render time 2 ms, none generated");
    }
    // One picture a refresh late: the gap before it is two refreshes (one missed), the one after is none (the next
    // picture reaches the display in the same refresh: doubled), and its animation error is a refresh.
    {
        const galaxy::pacing::Summary s = sixty(601, 2, 300).summarize(kRefresh60, kHz);
        ok &= expect(s.missed_refreshes == 1, "a late picture: one missed refresh");
        ok &= expect(s.doubled_pictures == 1, "the picture after it: doubled");
        ok &= expect(s.on_time == 598, "the rest on time");
        ok &= expect(close_to(s.animation_within_1ms, 600.0 / 601.0, 1e-9), "one picture outside 1 ms");
        ok &= expect(close_to(s.animation_p99_us, 0.0, 1.0), "p99 of 601: still none (one picture is the top 0.2%)");
    }
    // 120 Hz with in-between pictures: two pictures per step, the second at t = 0.5, each shown one refresh after the
    // one before; the in-between one costs 0.5 ms.
    {
        galaxy::pacing::Window w;
        for (int i = 0; i < 600; ++i) {
            const double step = 1'000'000.0 + i * kStep;
            w.add_step(at(step));
            for (int half = 0; half < 2; ++half) {
                galaxy::pacing::Picture p;
                p.step_qpc = at(step);
                p.content_qpc = at(step + half * kStep / 2);
                p.asked_qpc = at(step + kStep + half * kStep / 2);
                p.displayed_qpc = p.asked_qpc;
                p.generated = half == 1;
                p.render_ns = half == 1 ? 500'000 : 3'000'000;
                w.add_picture(p);
            }
        }
        const galaxy::pacing::Summary s = w.summarize(kRefresh120, kHz);
        ok &= expect(s.pictures == 1200 && s.generated == 600, "1200 pictures, 600 in between");
        ok &= expect(s.missed_refreshes == 0 && s.doubled_pictures == 0 && s.on_time == 1199, "120 Hz: one refresh each");
        ok &= expect(s.animation_within_1ms == 1.0, "in-between pictures show their own moment");
        ok &= expect(close_to(s.generated_render_avg_us, 500.0, 0.01) && close_to(s.render_avg_us, 3000.0, 0.01),
                     "render time apart for real and in-between pictures");
        ok &= expect(close_to(s.delay_avg_us, 1e6 / 60, 1.0), "delay counted on real pictures: one step");
    }
    // An in-between picture that shows the wrong moment (its content 2 ms off) is an animation error of 2 ms even when
    // it reaches the display on time.
    {
        galaxy::pacing::Window w;
        for (int i = 0; i < 100; ++i) {
            galaxy::pacing::Picture p;
            p.content_qpc = at(i * kStep) + (i == 50 ? 20'000 : 0);  // 2 ms at 10 MHz
            p.asked_qpc = at(i * kStep + kStep);
            p.displayed_qpc = p.asked_qpc;
            w.add_picture(p);
        }
        const galaxy::pacing::Summary s = w.summarize(kRefresh60, kHz);
        ok &= expect(close_to(s.animation_within_1ms, 0.99, 1e-9), "99 of 100 within 1 ms");
        ok &= expect(close_to(s.animation_p99_us, 0.1, 0.2), "p99 of 100 excludes the one");
    }
    // Pictures whose display moment is unknown count as pictures but in no display measure.
    {
        galaxy::pacing::Window w;
        for (int i = 0; i < 10; ++i) {
            galaxy::pacing::Picture p;
            p.asked_qpc = i * kRefresh60;
            w.add_picture(p);
        }
        const galaxy::pacing::Summary s = w.summarize(kRefresh60, kHz);
        ok &= expect(s.pictures == 10 && s.displayed == 0 && s.on_time == 0 && s.missed_refreshes == 0,
                     "no display moments: nothing judged");
        ok &= expect(s.steps == 0 && s.steps_per_second == 0.0, "no steps: no rate");
    }

    // A picture the renderer knows never reached the display counts as doubled, not as displayed.
    {
        galaxy::pacing::Window w = sixty(10, 2, -1);
        galaxy::pacing::Picture p;
        p.displayed_qpc = -1;
        w.add_picture(p);
        const galaxy::pacing::Summary s = w.summarize(kRefresh60, kHz);
        ok &= expect(s.pictures == 11 && s.displayed == 10 && s.doubled_pictures == 1, "never shown: doubled");
    }

    // A picture whose report never came (Android's loader lost its record, G10.5m) is unreported: not displayed, not doubled,
    // and the next shown picture is judged against the last shown one by the refreshes asked: no miss, no jump.
    {
        const galaxy::pacing::Summary even = sixty(601, 2, -1).summarize(kRefresh60, kHz);
        const galaxy::pacing::Summary s = sixty(601, 2, -1, 300).summarize(kRefresh60, kHz);  // the 300th's report lost
        ok &= expect(s.pictures == even.pictures && s.displayed + 1 == even.displayed && s.unreported == 1 &&
                         s.doubled_pictures == 0 && s.missed_refreshes == 0 && s.jumps == 0 && even.unreported == 0,
                     "a lost report: unreported, no miss, no jump, no doubled picture");
    }

    // Jumps (brief AD bar 2): the picture a refresh late changes (display - content) by a refresh, and the one after it
    // changes it back: two jumps of 16.7 ms. Even pictures: none.
    {
        const galaxy::pacing::Summary even = sixty(601, 2, -1).summarize(kRefresh60, kHz);
        ok &= expect(even.jumps == 0 && even.jump_max_us < 1.0, "even pictures: no jump");
        const galaxy::pacing::Summary s = sixty(601, 2, 300).summarize(kRefresh60, kHz);
        ok &= expect(s.jumps == 2 && close_to(s.jump_max_us, 1e6 / 60, 1.0), "a late picture: two jumps of a refresh");
        ok &= expect(s.missed_system == 0, "a call time not known: the miss is the game's");
    }
    // A change of 0.9 ms is no jump; one of 1.1 ms is.
    {
        for (const int off : {9'000, 11'000}) {  // 0.9 and 1.1 ms at 10 MHz
            galaxy::pacing::Window w = sixty(100, 2, -1);
            galaxy::pacing::Picture p;
            p.content_qpc = at(1'000'000.0 + 100 * kStep) - off;
            p.asked_qpc = at(1'000'000.0 + 102 * kStep);
            p.displayed_qpc = p.asked_qpc;
            w.add_picture(p);
            const galaxy::pacing::Summary s = w.summarize(kRefresh60, kHz);
            ok &= expect(s.jumps == (off > 10'000 ? 1u : 0u) && close_to(s.jump_max_us, off / 10.0, 0.5),
                         off > 10'000 ? "a change of 1.1 ms: one jump" : "a change of 0.9 ms: no jump");
        }
    }
    // A seam (a closed wipe, a new swap chain, another refresh period): its change is no jump.
    {
        galaxy::pacing::Window w;
        for (int i = 0; i < 20; ++i) {
            galaxy::pacing::Picture p;
            p.content_qpc = at(i * kStep) - (i >= 10 ? 50'000 : 0);  // 5 ms more from picture 10 on
            p.asked_qpc = at(i * kStep + 2 * kStep);
            p.displayed_qpc = p.asked_qpc;
            p.seam = i == 10;
            w.add_picture(p);
        }
        const galaxy::pacing::Summary s = w.summarize(kRefresh60, kHz);
        ok &= expect(s.jumps == 0 && s.jump_max_us < 1.0, "a change at a seam: no jump");
    }
    // The next window's first picture is compared with the window before's last shown one (Window::next); clear() forgets it.
    {
        for (const bool forget : {false, true}) {
            galaxy::pacing::Window w = sixty(10, 2, -1);
            (void)w.summarize(kRefresh60, kHz);
            if (forget) {
                w.clear();
            } else {
                w.next();
            }
            galaxy::pacing::Picture p;
            p.content_qpc = at(1'000'000.0 + 10 * kStep) - 30'000;  // 3 ms behind
            p.asked_qpc = at(1'000'000.0 + 12 * kStep);
            p.displayed_qpc = p.asked_qpc;
            w.add_picture(p);
            const galaxy::pacing::Summary s = w.summarize(kRefresh60, kHz);
            ok &= expect(s.jumps == (forget ? 0u : 1u), forget ? "clear(): nothing before to compare" : "a jump across two windows");
        }
    }
    // A missed refresh whose present call came half a refresh or more before the refresh it was due at is the system's; a
    // call later than that is the game's.
    {
        for (const double early : {1.0, 0.25}) {  // refreshes before it was due
            galaxy::pacing::Window called;
            for (int i = 0; i < 601; ++i) {
                const double step = 1'000'000.0 + i * kStep;
                called.add_step(at(step));
                galaxy::pacing::Picture p;
                p.step_qpc = at(step);
                p.content_qpc = at(step);
                p.asked_qpc = at(step + 2 * kStep);
                p.displayed_qpc = at(step + (2 + (i == 300 ? 1 : 0)) * kStep);
                p.called_qpc = at(step + (2 - early) * kStep);
                called.add_picture(p);
            }
            const galaxy::pacing::Summary s = called.summarize(kRefresh60, kHz);
            ok &= expect(s.missed_refreshes == 1 && s.missed_system == (early >= 0.5 ? 1u : 0u),
                         early >= 0.5 ? "called a refresh early and missed: the system's" : "called a quarter refresh early: the game's");
        }
    }

    // Ticks as nanoseconds past the 9.2 seconds where ticks times 10^9 leaves 64 bits (the recorder's step and walk
    // times: a step that long, a stage's load, overflowed; the address and undefined-behaviour job found it).
    {
        const std::int64_t f = galaxy::qpc_frequency();
        ok &= expect(galaxy::qpc_to_ns(20 * f) == 20'000'000'000 && galaxy::qpc_to_ns(-10 * f) == -10'000'000'000 &&
                         galaxy::qpc_to_ns(3600 * f + f / 2) == 3'600'500'000'000 && galaxy::qpc_to_ns(f / 1000) == 1'000'000,
                     "ticks as nanoseconds: 20 s, -10 s, an hour and a half second, 1 ms");
    }

    // Step work: its average, 99th percentile and longest.
    {
        galaxy::pacing::Window w;
        for (int i = 1; i <= 100; ++i) w.add_step_work(i * 100'000);  // 0.1 ms .. 10 ms
        const galaxy::pacing::Summary s = w.summarize(kRefresh60, kHz);
        ok &= expect(close_to(s.step_work_avg_us, 5050.0, 0.01) && close_to(s.step_work_p99_us, 9900.0, 0.01) &&
                         close_to(s.step_work_max_us, 10000.0, 0.01),
                     "step work: 5.05 ms average, 9.9 ms p99, 10 ms longest");
    }

    // The window's processor time per step: 600 steps that used 3 s of processor time are 5000 us a step; not known
    // (-1, or no steps) is not a number.
    {
        galaxy::pacing::Window w;
        for (int i = 0; i < 600; ++i) w.add_step(at(1'000'000.0 + i * kStep));
        w.set_cpu_ns(3'000'000'000);
        galaxy::pacing::Summary s = w.summarize(kRefresh60, kHz);
        ok &= expect(s.cpu_known && close_to(s.cpu_us_per_step, 5000.0, 0.001), "3 s over 600 steps: 5000 us a step");
        w.set_cpu_ns(0);
        s = w.summarize(kRefresh60, kHz);
        ok &= expect(s.cpu_known && s.cpu_us_per_step == 0.0, "no processor time used is a known 0");
        w.set_cpu_ns(-1);
        s = w.summarize(kRefresh60, kHz);
        ok &= expect(!s.cpu_known, "a processor time of -1 is not known");
        w.set_cpu_ns(1'000'000);
        w.clear();
        for (int i = 0; i < 600; ++i) w.add_step(at(1'000'000.0 + i * kStep));  // the next window's steps
        ok &= expect(!w.summarize(kRefresh60, kHz).cpu_known, "a cleared window forgets its processor time");
        galaxy::pacing::Window none;
        none.set_cpu_ns(1'000'000);
        ok &= expect(!none.summarize(kRefresh60, kHz).cpu_known, "no steps: no per step figure");
    }
    // The [pace] line: cpu_us_per_step at its end when known, nothing of it when not.
    {
        galaxy::pacing::Summary s;
        s.steps = 600;
        const std::string without = galaxy::pacing::line(s);
        ok &= expect(without.find("cpu_us_per_step") == std::string::npos && without.find("step_work_max_us=") != std::string::npos,
                     "not known: the field is left out of the line");
        s.cpu_known = true;
        s.cpu_us_per_step = 3350.55;
        const std::string with = galaxy::pacing::line(s);
        ok &= expect(with.size() > without.size() && with.compare(0, without.size(), without) == 0 &&
                         with.substr(without.size()) == " cpu_us_per_step=3350.6",
                     "known: the field follows the others, one decimal");
        s.cpu_us_per_step = 0.0;
        ok &= expect(galaxy::pacing::line(s).find(" cpu_us_per_step=0.0") != std::string::npos, "a known 0 is written as 0.0");
    }
    // Cycles as time by the counter's rate over the span: a counter of 3 GHz over one second of the clock, 6e9 cycles are
    // 2 s; a span of two seconds with the counter at 2 GHz makes 1e9 cycles half a second.
    {
        ok &= expect(galaxy::cycles_to_ns(6'000'000'000ULL, 3'000'000'000ULL, kHz, kHz) == 2'000'000'000LL,
                     "6e9 cycles on a 3 GHz counter: 2 s");
        ok &= expect(galaxy::cycles_to_ns(1'000'000'000ULL, 4'000'000'000ULL, 2 * kHz, kHz) == 500'000'000LL,
                     "1e9 cycles on a 2 GHz counter: 0.5 s");
        ok &= expect(galaxy::cycles_to_ns(5, 0, kHz, kHz) == -1 && galaxy::cycles_to_ns(5, 7, 0, kHz) == -1 &&
                         galaxy::cycles_to_ns(5, 7, kHz, 0) == -1,
                     "an empty span is not known");
        galaxy::ProcessCpuStamp a, b;
        ok &= expect(galaxy::process_cpu_ns_between(a, b) == -1, "stamps that are not known give -1");
        if (galaxy::process_cpu_known()) {
            // Spin this thread for 300 ms of the clock: the process used at least a tenth of that and no more than all of
            // the machine's processors could give (a count of 64 here).
            a = galaxy::process_cpu_stamp();
            const std::int64_t until = galaxy::qpc_now() + galaxy::qpc_frequency() / 1000 * 300;
            volatile std::uint64_t sink = 0;
            while (galaxy::qpc_now() < until) sink = sink + 1;
            b = galaxy::process_cpu_stamp();
            const std::int64_t ns = galaxy::process_cpu_ns_between(a, b);
            ok &= expect(a.known && b.known, "this machine's stamps are known");
            ok &= expect(ns >= 30'000'000 && ns <= 64 * 600'000'000LL, "a 300 ms spin: its processor time in the stamps");
        }
    }
    // The frame threads' work per step: 600 steps in which the game thread worked 1.2 s and the render thread 0.6 s are 2000 and
    // 1000 us a step, together 3000; no threads read is not a number.
    {
        galaxy::pacing::Window w;
        for (int i = 0; i < 600; ++i) w.add_step(at(1'000'000.0 + i * kStep));
        w.set_thread_work({{"game", 1'200'000'000}, {"render", 600'000'000}});
        galaxy::pacing::Summary s = w.summarize(kRefresh60, kHz);
        ok &= expect(s.work_known && s.thread_cpu.size() == 2 && s.thread_cpu[0].name == "game" &&
                         close_to(s.thread_cpu[0].us_per_step, 2000.0, 0.001) && s.thread_cpu[1].name == "render" &&
                         close_to(s.thread_cpu[1].us_per_step, 1000.0, 0.001) && close_to(s.cpu_work_us_per_step, 3000.0, 0.001),
                     "frame threads' work: 2000 and 1000 us a step, 3000 together");
        w.set_thread_work({});
        ok &= expect(!w.summarize(kRefresh60, kHz).work_known, "no threads: the work is not known");
        w.set_thread_work({{"game", 1'000'000}});
        w.clear();
        for (int i = 0; i < 600; ++i) w.add_step(at(1'000'000.0 + i * kStep));
        ok &= expect(!w.summarize(kRefresh60, kHz).work_known, "a cleared window forgets its threads' work");
        galaxy::pacing::Window none;
        none.set_thread_work({{"game", 1'000'000}});
        ok &= expect(!none.summarize(kRefresh60, kHz).work_known, "no steps: no per step figure");
    }
    // Their fields in the line: the sum, then each thread by its name; none when not known.
    {
        galaxy::pacing::Summary s;
        s.steps = 600;
        const std::string without = galaxy::pacing::line(s);
        ok &= expect(without.find("cpu_work_us_per_step") == std::string::npos && without.find("cpu_game_us_per_step") == std::string::npos,
                     "not read: no cpu_work fields in the line");
        s.work_known = true;
        s.cpu_work_us_per_step = 2500.04;
        s.thread_cpu = {{"game", 1900.0}, {"render", 600.04}, {"step_worker", 0.0}};
        const std::string with = galaxy::pacing::line(s);
        ok &= expect(with.compare(0, without.size(), without) == 0 &&
                         with.substr(without.size()) == " cpu_work_us_per_step=2500.0 cpu_game_us_per_step=1900.0 "
                                                       "cpu_render_us_per_step=600.0 cpu_step_worker_us_per_step=0.0",
                     "known: the sum, then each thread by its name, one decimal");
    }
    // Units as nanoseconds: a cycle count by the counter's rate over the span the stamps close (Windows on x64), nanoseconds as
    // they are elsewhere.
    {
        galaxy::ProcessCpuStamp a, b;
        ok &= expect(galaxy::cpu_units_to_ns(5, a, b) == -1, "stamps that are not known: -1");
        a.known = b.known = true;
#if defined(GALAXY_PROCESS_CYCLES)
        a.counter = 1'000;
        b.counter = 1'000 + 3'000'000'000ULL;
        a.qpc = 5;
        b.qpc = 5 + galaxy::qpc_frequency();  // one second of the clock: the counter ran at 3 GHz
        ok &= expect(galaxy::cpu_units_to_ns(6'000'000'000ULL, a, b) == 2'000'000'000LL, "6e9 cycles on a 3 GHz counter: 2 s");
        b.counter = a.counter;
        ok &= expect(galaxy::cpu_units_to_ns(1, a, b) == -1, "an empty counter span: -1");
#else
        ok &= expect(galaxy::cpu_units_to_ns(1234, a, b) == 1234, "nanoseconds stay as they are");
#endif
    }
    // The recorder reads the frame threads at the window's first step and at its end: here a reader whose "game" thread did all
    // of the process's work in the window and whose "render" thread half of it, so the fields hold that.
    {
        static std::vector<std::string> work_lines;
        work_lines.clear();
        galaxy::pacing::reset_for_test([](const std::string& text) { work_lines.push_back(text); });
        galaxy::pacing::set_work_reader([](galaxy::ThreadCpuSample* out, std::size_t capacity) -> std::size_t {
            if (capacity < 2 || !galaxy::process_cpu_known()) return 0;
            const galaxy::ProcessCpuStamp now = galaxy::process_cpu_stamp();
            out[0] = {"game", now.cycles};
            out[1] = {"render", now.cycles / 2};
            return 2;
        });
        const std::int64_t f = galaxy::qpc_frequency();
        const std::int64_t base = galaxy::qpc_now();
        for (int i = 0; i <= 601; ++i) {
            if (i == 300) {  // some work in the window
                const std::int64_t until = galaxy::qpc_now() + f / 1000 * 20;
                volatile std::uint64_t sink = 0;
                while (galaxy::qpc_now() < until) sink = sink + 1;
            }
            galaxy::pacing::step(base + static_cast<std::int64_t>(std::llround(i * static_cast<double>(f) / 60.0)));
        }
        ok &= expect(work_lines.size() == 1, "one window with the reader set");
        if (!work_lines.empty()) {
            const std::string& l = work_lines.front();
            const auto value = [&l](const char* key) {
                const std::string k = std::string(" ") + key + "=";
                const std::size_t at = l.find(k);
                return at == std::string::npos ? std::nan("") : std::strtod(l.c_str() + at + k.size(), nullptr);
            };
            if (galaxy::process_cpu_known()) {
                const double game = value("cpu_game_us_per_step"), render = value("cpu_render_us_per_step"), sum = value("cpu_work_us_per_step");
                ok &= expect(game > 0.0 && close_to(render, game / 2.0, game * 0.1) && close_to(sum, game + render, 0.31),
                             "the reader's threads: game all of the window's work, render half of it, together the sum");
                // The reader's "game" thread worked the whole process's window: only what it did since the window's first step counts.
                const double whole = value("cpu_us_per_step");
                ok &= expect(close_to(game, whole, whole * 0.2),
                             "the window's start reading is taken off: game is the process's own figure, not the thread's total");
                ok &= expect(l.find("cpu_work_us_per_step") < l.find("cpu_game_us_per_step") &&
                                 l.find("cpu_game_us_per_step") < l.find("cpu_render_us_per_step"),
                             "the fields in the order of the sum, game, render");
            } else {
                ok &= expect(std::isnan(value("cpu_work_us_per_step")), "no processor time known: no work fields");
            }
        }
        galaxy::pacing::reset_for_test(nullptr);
        // No reader: the line has no work fields.
        work_lines.clear();
        galaxy::pacing::reset_for_test([](const std::string& text) { work_lines.push_back(text); });
        for (int i = 0; i <= 601; ++i) {
            galaxy::pacing::step(base + static_cast<std::int64_t>(std::llround(i * static_cast<double>(f) / 60.0)));
        }
        ok &= expect(work_lines.size() == 1 && work_lines.front().find("cpu_work_us_per_step") == std::string::npos,
                     "no reader: no cpu_work fields in the line");
        galaxy::pacing::reset_for_test(nullptr);
    }
    // The recorder: steps on a step clock, pictures described and presented, display reports as DXGI gives them (only
    // the latest shown, two presents behind), one window written after ten seconds of steps.
    {
        static std::vector<std::string> lines;
        lines.clear();
        galaxy::pacing::reset_for_test([](const std::string& text) { lines.push_back(text); });
        const std::int64_t f = galaxy::qpc_frequency();
        const std::int64_t base = galaxy::qpc_now();
        const auto moment = [&](int i) { return base + static_cast<std::int64_t>(std::llround(i * static_cast<double>(f) / 60.0)); };
        for (int i = 0; i <= 601; ++i) {
            galaxy::pacing::step(moment(i));
            galaxy::pacing::step_done();
            galaxy::pacing::walk_began();
            galaxy::pacing::walk_ended();
            galaxy::pacing::describe(moment(i + 2), moment(i + 1), moment(i), false);
            galaxy::pacing::presented(static_cast<std::uint64_t>(i + 1));
            if (i >= 2) {
                // Present i - 1 (id i - 1) shown at its asked moment: steps i - 2's picture, asked for step i.
                galaxy::pacing::displayed(static_cast<std::uint64_t>(i - 1), moment(i), f / 60);
            }
        }
        ok &= expect(lines.size() == 1 && galaxy::pacing::windows_written() == 1, "one window after ten seconds");
        if (!lines.empty()) {
            const std::string& l = lines.front();
            // A key's value in the line, NaN when it is missing.
            const auto value = [&l](const char* key) {
                const std::string k = std::string(" ") + key + "=";
                const std::size_t at = l.find(k);
                return at == std::string::npos ? std::nan("") : std::strtod(l.c_str() + at + k.size(), nullptr);
            };
            const double steps = value("steps"), rate = value("steps_per_second"), pictures = value("pictures");
            const double displayed = value("displayed"), on_time = value("on_time"), missed = value("missed");
            const double within = value("animation_within_1ms"), delay = value("delay_avg_us");
            ok &= expect(l.rfind("[pace] seconds=", 0) == 0 && !std::isnan(delay), "the [pace] line reads back");
            ok &= expect(steps == 600 && close_to(rate, 60.0, 0.006), "600 steps in ten seconds at 60 a second");
            // Pictures 0..597 settled into the window: each reported, two presents behind the last.
            ok &= expect(pictures >= 595 && pictures == displayed, "every settled picture displayed");
            ok &= expect(missed == 0 && on_time + 1 == displayed, "every one a refresh after the one before");
            ok &= expect(within == 1.0, "no animation error");
            ok &= expect(value("jumps") == 0 && value("missed_system") == 0, "no jump, no miss of the system's, in the line");
            ok &= expect(close_to(delay, 2e6 / 60, 2.0), "delay: two steps");
            ok &= expect(!std::isnan(value("step_work_max_us")), "the step's work in the line");
            // The processor time of the whole process: in the line when the machine gives it (a positive time per step: the
            // loop ran a few milliseconds), else not in it.
            ok &= expect(galaxy::process_cpu_known() == !std::isnan(value("cpu_us_per_step")),
                         "cpu_us_per_step in the line exactly where the processor time is known");
            ok &= expect(!galaxy::process_cpu_known() || value("cpu_us_per_step") > 0.0, "the processor time per step is above 0");
        }
        // A new swap chain (ids from 1 again) closes the old ones still waiting as unknown.
        galaxy::pacing::describe(1, 1, 1, false);
        galaxy::pacing::presented(1);
        galaxy::pacing::reset_for_test(nullptr);
    }
    // Reports refused (game (10).log: present timing's 8 reports on another clock, then refused): their moments and their
    // 4.167 ms period leave the window, which reads as not reported; it was delay_avg_us=99469231398.4, refresh_ms=4.167.
    {
        static std::vector<std::string> lines;
        lines.clear();
        galaxy::pacing::reset_for_test([](const std::string& text) { lines.push_back(text); });
        const std::int64_t f = galaxy::qpc_frequency();
        const std::int64_t base = galaxy::qpc_now();
        const auto moment = [&](int i) { return base + static_cast<std::int64_t>(std::llround(i * static_cast<double>(f) / 60.0)); };
        for (int i = 0; i <= 601; ++i) {
            galaxy::pacing::step(moment(i));
            galaxy::pacing::describe(moment(i + 2), moment(i + 1), moment(i), false);
            galaxy::pacing::presented(static_cast<std::uint64_t>(i + 1));
            if (i >= 2 && i < 10) {
                // A day off: another clock's moments, at a period of 4.167 ms.
                galaxy::pacing::displayed(static_cast<std::uint64_t>(i - 1), moment(i) + 99469 * f, f / 240);
            }
            if (i == 10) galaxy::pacing::reports_refused();
        }
        const std::string l = lines.empty() ? std::string{} : lines.front();
        const auto value = [&l](const char* key) {
            const std::string k = std::string(" ") + key + "=";
            const std::size_t at = l.find(k);
            return at == std::string::npos ? std::nan("") : std::strtod(l.c_str() + at + k.size(), nullptr);
        };
        ok &= expect(value("displayed") == 0.0 && value("delay_avg_us") == 0.0,
                     "refused reports leave no display moment and no delay of a day in the line");
        ok &= expect(value("refresh_ms") == 0.0, "nor their 4.167 ms period");
        galaxy::pacing::reset_for_test(nullptr);
    }
    // The recorder's seams: ten pictures showing a moment 5 ms behind make two jumps (in and out of them); described while a
    // closed wipe covers the screen (g_screen_covered), none.
    for (const bool covered : {false, true}) {
        static std::vector<std::string> lines;
        lines.clear();
        galaxy::pacing::reset_for_test([](const std::string& text) { lines.push_back(text); });
        const std::int64_t f = galaxy::qpc_frequency();
        const std::int64_t base = galaxy::qpc_now();
        const auto moment = [&](int i) { return base + static_cast<std::int64_t>(std::llround(i * static_cast<double>(f) / 60.0)); };
        for (int i = 0; i <= 601; ++i) {
            galaxy::pacing::step(moment(i));
            const bool behind = i >= 300 && i < 310;
            galaxy::render::g_screen_covered.store(covered && behind ? 1 : 0);
            galaxy::pacing::describe(moment(i + 2), moment(i + 1) - (behind ? f / 200 : 0), moment(i), false);
            galaxy::pacing::presented(static_cast<std::uint64_t>(i + 1));
            if (i >= 2) galaxy::pacing::displayed(static_cast<std::uint64_t>(i - 1), moment(i), f / 60);
        }
        galaxy::render::g_screen_covered.store(-1);
        const std::string l = lines.empty() ? std::string{} : lines.front();
        const std::size_t at = l.find(" jumps=");
        const double jumps = at == std::string::npos ? -1.0 : std::strtod(l.c_str() + at + 7, nullptr);
        ok &= expect(jumps == (covered ? 0.0 : 2.0), covered ? "under a closed wipe: no jump" : "5 ms behind in play: two jumps");
        galaxy::pacing::reset_for_test(nullptr);
    }
    // P-335: a renderer whose report of the refresh is not the display's (Android's loader answered 33.333 ms on a 120 Hz
    // panel). The [pace] line's refresh is the display's, from the gaps of the pictures shown: 8.333 ms at 120 Hz (an
    // in-between picture after each step's) and 16.667 at 60; a picture shown a refresh after the one before is on time, not
    // doubled. The report taken as it came gave refresh_ms=33.333 and every picture doubled.
    for (const int hz : {120, 60}) {
        static std::vector<std::string> lines;
        lines.clear();
        galaxy::pacing::reset_for_test([](const std::string& text) { lines.push_back(text); });
        const std::int64_t f = galaxy::qpc_frequency();
        const std::int64_t base = galaxy::qpc_now();
        const int per_step = hz / 60;
        const auto refresh = [&](int k) { return base + static_cast<std::int64_t>(std::llround(k * static_cast<double>(f) / hz)); };
        std::uint64_t id = 0;
        for (int i = 0; i <= 601; ++i) {
            galaxy::pacing::step(refresh(i * per_step));
            for (int j = 0; j < per_step; ++j) {
                const int k = i * per_step + j;
                galaxy::pacing::describe(refresh(k + 2), refresh(k + 1), refresh(i * per_step), j != 0);
                galaxy::pacing::presented(++id);
                galaxy::pacing::displayed(id, refresh(k + 2), f / 30);  // the driver's 33.333 ms
            }
        }
        const std::string l = lines.empty() ? std::string{} : lines.front();
        const auto value = [&l](const char* key) {
            const std::string k = std::string(" ") + key + "=";
            const std::size_t at = l.find(k);
            return at == std::string::npos ? std::nan("") : std::strtod(l.c_str() + at + k.size(), nullptr);
        };
        ok &= expect(close_to(value("refresh_ms"), 1000.0 / hz, 0.001),
                     hz == 120 ? "a wrong report at 120 Hz: refresh_ms=8.333" : "a wrong report at 60 Hz: refresh_ms=16.667");
        ok &= expect(value("doubled") == 0 && value("missed") == 0 && value("on_time") + 1 >= value("displayed") &&
                         value("displayed") >= 590.0 * per_step,
                     hz == 120 ? "120 Hz: every picture on time, none doubled" : "60 Hz: every picture on time, none doubled");
        galaxy::pacing::reset_for_test(nullptr);
    }
    // A report that fits the pictures stays: 8.333 ms with a picture every second refresh (60 pictures on 120 Hz) is the
    // display's, though the median gap is 16.667 ms.
    {
        galaxy::pacing::Window w = sixty(601, 2, -1);
        const galaxy::pacing::Summary s = w.summarize(kRefresh120, kHz);
        ok &= expect(close_to(s.refresh_ms, 1000.0 / 120, 0.001), "a report shorter than the gaps is kept");
    }

    // The planted fault (--diagnostics pace-fault, render/pace_fault.h): armed at the first call, one firing every 2 s,
    // four refreshes long at the rate the display then runs at, counted.
    {
        galaxy::PaceFaultPlant plant;
        ok &= expect(plant.take(kHz, kHz, 60.0).number == 0 && plant.take(3 * kHz - 1, kHz, 60.0).number == 0,
                     "pace-fault: the first call arms, nothing fires within 2 s");
        const galaxy::PaceFaultFiring first = plant.take(3 * kHz, kHz, 60.0);
        ok &= expect(first.number == 1 && first.sleep_ns == 66'666'667 && first.refresh_hz == 60.0,
                     "pace-fault: at 60 Hz four refreshes are 66.7 ms");
        ok &= expect(plant.take(3 * kHz + 1, kHz, 120.0).number == 0, "pace-fault: once in 2 s");
        const galaxy::PaceFaultFiring second = plant.take(5 * kHz + 7, kHz, 120.0);
        ok &= expect(second.number == 2 && second.sleep_ns == 33'333'333, "pace-fault: at 120 Hz four refreshes are 33.3 ms");
        const galaxy::PaceFaultFiring third = plant.take(60 * kHz, kHz, 0.0);
        ok &= expect(third.number == 3 && third.sleep_ns == 66'666'667 && plant.take(60 * kHz, kHz, 0.0).number == 0,
                     "pace-fault: an unknown rate is 60 Hz, and a late look fires once");
        ok &= expect(plant.fired() == 3, "pace-fault: every firing counted");
        galaxy::PaceFaultPlant run;
        for (std::int64_t ms = 0; ms <= 80'000; ++ms) run.take(kHz + ms * (kHz / 1000), kHz, 120.0);
        ok &= expect(run.fired() == 40, "pace-fault: 40 firings in 80 s");
    }

    ok &= still_cases();

    std::printf("%s\n", ok ? "pacing: every case holds" : "pacing: FAILED");
    return ok ? 0 : 1;
}
