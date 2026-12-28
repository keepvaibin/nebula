// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The pictures a second on the screen, as the FPS counter and the FRAME RATE row show them.
#pragma once

#include <algorithm>
#include <cstdint>

namespace galaxy::render {

// How many pictures one present puts on the screen. A frame generator adds its own to the game's: AMD's one, DLSS as many
// as the library reports for the frame (`dlss`: two to four, or a changing number with dynamic multi frame generation).
// One while none is generated: off, or a menu, a load or another scene on the screen.
[[nodiscard]] constexpr unsigned pictures_per_present(bool running, bool allowed, bool fsr, unsigned dlss) noexcept {
    return !running || !allowed ? 1u : fsr ? 2u : std::max(dlss, 1u);
}

// The rates of the last whole second. Each present is counted with the pictures it showed, so a second in which generation
// starts, stops or changes its number is still counted right; a rate multiplied by the newest number is not.
class PresentRate {
public:
    // One present at `now` that put `pictures` on the screen. True once a second, when the rates below are new.
    bool note(std::int64_t now, std::int64_t frequency, unsigned pictures) noexcept {
        presents_ += 1u;
        pictures_ += pictures;
        if (start_ == 0) {
            start_ = now;
            presents_ = pictures_ = 0u;
            return false;
        }
        if (frequency <= 0 || now - start_ < frequency) {
            return false;
        }
        const double seconds = static_cast<double>(now - start_) / static_cast<double>(frequency);
        presents_hz_ = static_cast<double>(presents_) / seconds;
        shown_hz_ = static_cast<double>(pictures_) / seconds;
        start_ = now;
        presents_ = pictures_ = 0u;
        return true;
    }
    [[nodiscard]] double presents_hz() const noexcept { return presents_hz_; }  // the game's own presents
    [[nodiscard]] double shown_hz() const noexcept { return shown_hz_; }        // with the generated pictures

private:
    std::int64_t start_ = 0;
    std::uint64_t presents_ = 0u, pictures_ = 0u;
    double presents_hz_ = 0.0, shown_hz_ = 0.0;
};

}  // namespace galaxy::render
