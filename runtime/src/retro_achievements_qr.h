// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// A QR code for a short address: byte mode, error correction M, versions 1 to 6 (106 bytes at most).
#pragma once

#include <cstdint>
#include <string_view>
#include <vector>

namespace galaxy::retro {

struct QrCode {
    int size = 0;                       // modules a side; 0 when the text is too long
    std::vector<std::uint8_t> modules;  // row by row, 1 is dark
    [[nodiscard]] bool dark(int x, int y) const { return modules[static_cast<std::size_t>(y * size + x)] != 0; }
};

[[nodiscard]] QrCode make_qr(std::string_view text);

}  // namespace galaxy::retro
