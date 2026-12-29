// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// A SPIR-V program with one of its outputs at another location. The scene's reactive programs write the mask to output 1,
// which in the shared temporal pass (program_table.h aux 8 to 10) is the motion's: there the mask is output 2. The build's
// programs and a mod's are the same bytes as before; only the module made from them for that pass differs.
#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

namespace galaxy::render::core {

// `spirv` (a module of `words` words) with every output variable decorated Location `from` at `to`. Unchanged where it has
// none, or past a cut instruction.
[[nodiscard]] inline std::vector<std::uint32_t> move_spirv_output(const std::uint32_t* spirv, std::size_t words, std::uint32_t from,
                                                                  std::uint32_t to) {
    constexpr std::uint32_t kOpVariable = 59u, kOpDecorate = 71u, kDecorationLocation = 30u, kStorageOutput = 3u;
    std::vector<std::uint32_t> moved(spirv, spirv + words);
    const auto each = [&](auto&& take) {
        for (std::size_t at = 5u; at < words && (moved[at] >> 16u) != 0u && (moved[at] >> 16u) <= words - at; at += moved[at] >> 16u) {
            take(at, moved[at] & 0xFFFFu, moved[at] >> 16u);
        }
    };
    std::vector<std::uint32_t> outputs;
    each([&](std::size_t at, std::uint32_t op, std::uint32_t length) {
        if (op == kOpVariable && length >= 4u && moved[at + 3u] == kStorageOutput) {
            outputs.push_back(moved[at + 2u]);
        }
    });
    each([&](std::size_t at, std::uint32_t op, std::uint32_t length) {
        if (op != kOpDecorate || length < 4u || moved[at + 2u] != kDecorationLocation || moved[at + 3u] != from) {
            return;
        }
        for (const std::uint32_t output : outputs) {
            if (output == moved[at + 1u]) {
                moved[at + 3u] = to;
                return;
            }
        }
    });
    return moved;
}

}  // namespace galaxy::render::core
