#pragma once

// What a first start (no config.ini) chooses for the player, apart from the renderer: the size it measures against, whether
// the resolution is still its own to choose, and an even frame rate. RenderCore gives these what it sees and does what they
// say (calibrate_first_start, choose_even_first_rate). Tested in render_config_tests.cpp.

#include <cstdint>

#include "galaxy/render/render_config.h"
#include "galaxy/render/resolution_fit.h"

namespace galaxy::render {

// The window's picture once it has stopped changing. A phone starts the game upright and turns it, and its surface begins at a
// size of its own: a height measured against either would be the wrong one, kept in config.ini for good.
class SettledSize {
public:
    static constexpr unsigned kSame = 30u;      // frames in a row at one size
    static constexpr unsigned kUpright = 300u;  // the same of a window taller than wide: one that stays so is the player's

    // A frame's window; true once it has settled, and false again from the first frame of another size.
    bool note(unsigned width, unsigned height) noexcept {
        if (width != width_ || height != height_) {
            width_ = width;
            height_ = height;
            frames_ = 0u;
        }
        if (frames_ < kUpright) {
            ++frames_;
        }
        return settled();
    }
    [[nodiscard]] bool settled() const noexcept {
        return width_ != 0u && height_ != 0u && frames_ >= (height_ > width_ ? kUpright : kSame);
    }

private:
    unsigned width_ = 0u, height_ = 0u, frames_ = 0u;
};

// The resolution as a start with no choice of the player's has it: nothing enlarges a smaller picture, no exact height, all of
// the output's lines.
[[nodiscard]] inline bool resolution_unchosen(const RenderConfig& cfg) noexcept {
    return cfg.upscaler == 0u && cfg.internal_height == 0u && cfg.chosen.render_scale == 100u;
}
// Whether two settings ask for one resolution: the first start ends, keeping nothing, where the player's is another.
[[nodiscard]] inline bool same_resolution(const RenderConfig& a, const RenderConfig& b) noexcept {
    return a.internal_height == b.internal_height && a.upscaler == b.upscaler && a.chosen.upscaler == b.chosen.upscaler &&
           a.chosen.render_scale == b.chosen.render_scale;
}

// The heights a first start times on an output of `lines`: its own start's, then the other (480 against 1080 or the output's).
// Nothing to time (false) on an output no taller than 480.
struct FirstHeights {
    unsigned start = 0u, other = 0u;
    bool measures = false;
};
[[nodiscard]] inline FirstHeights first_heights(bool shared_memory, unsigned lines) noexcept {
    FirstHeights heights;
    heights.start = first_start_internal_height(shared_memory, lines);
    heights.measures = lines > kFitLowestHeight;
    heights.other = heights.start == kFitLowestHeight ? (lines > 1080u ? 1080u : 0u) : kFitLowestHeight;
    return heights;
}

// The game's 60 shown evenly, at every ordinary start. On a fixed display whose rate is no whole number of refreshes a step,
// the display is first asked for a rate of its own that is (`even_hz`, 0 where it has none or the system does not say). Only a
// first start whose display does not take it turns the frame rate setting to the display's own, with in-between pictures:
// those cost a slow device what it needs for the game.
struct EvenRateInputs {
    float max_fps = 0.0f;
    bool first_start = false;
    double hz = 0.0;                            // the display's, as measured
    RefreshKind kind = RefreshKind::kUnknown;
    double even_hz = 0.0;
    std::int64_t now_ns = 0;
};
class EvenRate {
public:
    enum class Step { Wait, Keep, TakeDisplay };
    static constexpr std::int64_t kAnswerNs = 5'000'000'000;  // a display asked for another rate has it by then, or does not

    // Wait: call again. Keep: done. TakeDisplay: done, the setting becomes the display's own.
    [[nodiscard]] Step next(const EvenRateInputs& in) noexcept;
    // The display is to be asked for its even rate: from the first frame it is seen uneven, unless it does not take it.
    [[nodiscard]] bool asking() const noexcept { return asking_; }

private:
    std::int64_t asked_ns_ = 0;
    bool asking_ = false;
};

inline EvenRate::Step EvenRate::next(const EvenRateInputs& in) noexcept {
    if (in.kind == RefreshKind::kUnknown || !(in.hz > 1.0)) {
        return Step::Wait;
    }
    if (even_first_frame_rate(in.max_fps, in.hz, in.kind) == in.max_fps) {
        return Step::Keep;
    }
    if (!asking_ && in.even_hz > 1.0) {
        asking_ = true;
        asked_ns_ = in.now_ns;
    }
    if (asking_ && in.now_ns - asked_ns_ < kAnswerNs) {
        return Step::Wait;
    }
    asking_ = false;
    return in.first_start ? Step::TakeDisplay : Step::Keep;
}

// The same for the settings in use (`in.max_fps` is read from them): `set`s the frame rate and `save`s it, or leaves the saving
// for later while `measuring`, when the height in use is one being timed. True once done. The caller writes: only the engine's
// own files may (galaxy/ui/commit_token.h).
template <typename Set, typename Save>
[[nodiscard]] bool choose_even_rate(EvenRate& state, EvenRateInputs in, bool measuring, Set&& set, Save&& save) {
    RenderConfig chosen = get_render_config_chosen();
    in.max_fps = chosen.max_fps;
    const EvenRate::Step step = state.next(in);
    if (step == EvenRate::Step::TakeDisplay) {
        chosen.max_fps = 0.0f;
        set(chosen);
        if (!measuring) {
            save();
        }
    }
    return step != EvenRate::Step::Wait;
}

}  // namespace galaxy::render
