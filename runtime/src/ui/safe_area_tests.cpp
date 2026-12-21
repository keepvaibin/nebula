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
    expect(galaxy::ui::pack_insets(50u, 25u) == (25u << 16u | 50u), "packed");
    if (failures == 0) std::cout << "safe area: all passed\n";
    return failures == 0 ? 0 : 1;
}
