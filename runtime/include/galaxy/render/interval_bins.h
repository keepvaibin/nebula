// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// A window of samples for a diagnostics line, in fixed memory: counted in bins one unit wide (bin i holds the samples of
// i whole units; the last bin also holds every larger one), with their count, sum and largest. The render thread fills
// one per measure and prints its percentiles every few seconds (render_core.cpp: --diagnostics frame-tails and
// pointer-latency); nothing here allocates or locks.
#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>

namespace galaxy::render {

struct IntervalBins {
    static constexpr std::size_t kBins = 512u;

    std::array<std::uint64_t, kBins> bins{};
    std::uint64_t count = 0u;
    std::uint64_t total = 0u;
    std::uint64_t largest = 0u;

    // A sample of `value`, in bins `unit` wide (a nanosecond sample in millisecond bins: unit 1'000'000).
    constexpr void add(std::uint64_t value, std::uint64_t unit) noexcept {
        ++count;
        total += value;
        largest = std::max(largest, value);
        ++bins[std::min<std::uint64_t>(value / unit, kBins - 1u)];
    }

    constexpr void clear() noexcept {
        bins.fill(0u);
        count = 0u;
        total = 0u;
        largest = 0u;
    }

    [[nodiscard]] constexpr std::uint64_t mean() const noexcept { return count != 0u ? total / count : 0u; }

    // The bin holding the sample of rank ceil(count * percent / 100); kBins when there is no sample.
    [[nodiscard]] constexpr std::size_t percentile_bin(unsigned percent) const noexcept {
        const std::uint64_t rank = (count * percent + 99u) / 100u;
        if (rank == 0u) {
            return kBins;
        }
        std::uint64_t seen = 0u;
        for (std::size_t i = 0; i < kBins; ++i) {
            seen += bins[i];
            if (seen >= rank) {
                return i;
            }
        }
        return kBins;
    }

    // For nanosecond samples in millisecond bins: the percentile's bin's upper edge in microseconds, the largest sample
    // for the last bin (it has no edge), 0 with no samples.
    [[nodiscard]] constexpr std::uint64_t upper_us(unsigned percent) const noexcept {
        const std::size_t bin = percentile_bin(percent);
        if (bin == kBins) {
            return 0u;
        }
        return bin == kBins - 1u ? largest / 1000u : (static_cast<std::uint64_t>(bin) + 1u) * 1000u;
    }
};

}  // namespace galaxy::render
