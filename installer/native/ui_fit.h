#pragma once
// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only

// The DPI a window is laid out at: the monitor's, lowered only as far as its frame needs to fit the monitor's work area
// (a screen of 768 lines at 150 %, or one the taskbar takes much of). Never below 96, at which the layout's units are pixels.

namespace nebula::ui {

// `frame(dpi)` gives the window's outer width and height, as `first` and `second`, with its contents laid out at `dpi`.
template <class Frame>
unsigned FitDpi(unsigned dpi, long workWidth, long workHeight, const Frame& frame) {
    for (; dpi > 96; --dpi) {
        const auto size = frame(dpi);
        if (size.first <= workWidth && size.second <= workHeight) break;
    }
    return dpi;
}

}  // namespace nebula::ui
