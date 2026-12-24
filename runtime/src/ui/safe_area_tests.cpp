// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The display's safe area as the fitted picture sees it (galaxy/ui/safe_area.h).
#include "galaxy/ui/safe_area.h"

#include <iostream>
#include <string_view>

namespace {
int failures = 0;
void expect(bool ok, std::string_view what) {
    if (!ok) {
        ++failures;
        std::cerr << "FAIL: " << what << '\n';
    }
}
bool is(galaxy::ui::SafeInsets a, unsigned left, unsigned top, unsigned right, unsigned bottom) {
    return a.left == left && a.top == top && a.right == right && a.bottom == bottom;
}
}  // namespace

int main() {
    using galaxy::ui::picture_insets;
    const galaxy::ui::SafeInsets phone{120u, 0u, 60u, 54u};
    expect(is(picture_insets(2400u, 1080u, phone, 2400.0 / 1080.0), 50u, 0u, 25u, 50u), "a picture that fills the window has all four");
    // A 16:9 picture on it is 1920 wide: 240 on either side keep both sides clear; the bottom stays.
    expect(is(picture_insets(2400u, 1080u, phone, 16.0 / 9.0), 0u, 0u, 0u, 50u), "the bars beside a picture keep its sides clear");
    // 21:9 is 2520 wide for this height, so it is 1028.6 high: bars of 25.7 above and below, 34.3 left of 60.
    expect(is(picture_insets(2400u, 1080u, {120u, 0u, 60u, 60u}, 21.0 / 9.0), 50u, 0u, 25u, 33u), "bars above take their part");
    expect(is(picture_insets(1170u, 2532u, {0u, 141u, 0u, 102u}, 16.0 / 9.0), 0u, 0u, 0u, 0u), "upright, the picture is clear of both");
    expect(is(picture_insets(0u, 0u, phone, 1.7), 0u, 0u, 0u, 0u), "no window, no insets");
    expect(is(picture_insets(100u, 100u, {500u, 0u, 0u, 0u}, 0.0), 1000u, 0u, 0u, 0u), "never more than the picture");
    // The corner displays (2520 x 1080, a folding phone's outer screen): only what stands in a corner moves them.
    using galaxy::ui::Cutout;
    using galaxy::ui::corner_insets;
    expect(is(corner_insets(2520u, 1080u, {}), 0u, 0u, 0u, 0u), "no cutout: the corners are the picture's");
    const Cutout middle[] = {{0u, 500u, 110u, 580u}};
    expect(is(corner_insets(2520u, 1080u, middle), 0u, 0u, 0u, 0u), "a camera hole in the middle of a side moves nothing");
    const Cutout notch[] = {{980u, 0u, 1540u, 74u}};
    expect(is(corner_insets(2520u, 1080u, notch), 0u, 0u, 0u, 0u), "nor does a notch in the middle of the top");
    const Cutout corner[] = {{30u, 40u, 100u, 110u}};
    expect(is(corner_insets(2520u, 1080u, corner), 100u, 0u, 0u, 0u), "a hole in the top-left corner moves the left side past it");
    const Cutout under[] = {{2300u, 1010u, 2380u, 1080u}};
    expect(is(corner_insets(2520u, 1080u, under), 0u, 0u, 0u, 70u), "one along the bottom, by the shorter way up");
    const Cutout wide[] = {{0u, 300u, 90u, 780u}};
    expect(is(corner_insets(2520u, 1080u, wide), 90u, 0u, 0u, 0u), "a notch so wide that it reaches into the corners does");
    const Cutout wrong[] = {{0u, 0u, 5000u, 50u}, {10u, 10u, 10u, 90u}};
    expect(is(corner_insets(2520u, 1080u, wrong), 0u, 0u, 0u, 0u), "one that is not in the window counts for nothing");
    for (const unsigned width : {1080u, 1350u, 1440u, 1728u, 1920u, 2520u, 3840u, 5760u}) {
        const Cutout hole[] = {{0u, 500u, 110u, 580u}};
        expect(is(corner_insets(width, 1080u, hole), 0u, 0u, 0u, 0u), "the same from 1:1 to 48:9");
    }
    expect(galaxy::ui::pack_insets(50u, 25u) == (25u << 16u | 50u), "packed");
    if (failures == 0) std::cout << "safe area: all passed\n";
    return failures == 0 ? 0 : 1;
}
