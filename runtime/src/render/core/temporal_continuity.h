// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
#pragma once

// F5 (galaxy/render/frame_snapshot.h): the walk's temporal resets once a shot. Every picture the walk draws is a
// PictureRequest of its list's game frame: a list that starts a shot (the game's camera cut against the list before, or
// the schedule's reset after dropped steps) begins a new shot id at its game frame once, however many pictures of it
// are drawn (four at 240 Hz, each a walk of the same list, and the in-between pictures toward it), and each temporal
// consumer's ShotContinuityTracker resets on the shot's first picture only: the upscaler's history (DLSS, FSR, XeSS,
// DLSS-RR: the renderer's reset_temporal_history) and the tracer's (its reservoirs, cache and denoiser histories:
// RtFrameInput::cut).

#include "galaxy/render/frame_snapshot.h"

#include <cstdint>

namespace galaxy::render::core {

class TemporalContinuity {
public:
    struct Resets {
        bool upscaler = false;  // the upscaler's history starts over at this picture
        bool rt = false;        // the tracer's
        bool stale = false;     // a picture of an older shot than one already drawn: it adds nothing to a history
        std::uint64_t shot = 0u;
    };

    // A picture of the list made at `game_frame`, at `t` toward it; `cut`: the list starts a shot, for `reason`.
    Resets picture(std::uint32_t game_frame, float t, bool cut, CutReason reason) noexcept {
        if (cut && (!cut_known_ || game_frame != cut_frame_)) {
            ++shot_;
            cut_known_ = true;
            cut_frame_ = game_frame;
            cut_reason_ = reason;
        }
        PictureRequest picture;
        picture.step_index = game_frame;
        picture.t = t;
        picture.shot_id = shot_;
        picture.cut_reason = cut_known_ && game_frame == cut_frame_ ? cut_reason_ : CutReason::None;
        picture.picture_index = pictures_++;
        const ShotTransition upscaler = upscaler_.observe(picture);
        const ShotTransition rt = rt_.observe(picture);
        return {upscaler.reset, rt.reset, upscaler.stale || rt.stale, shot_};
    }
    // The tracer lost its histories on its own (a stop and start): its next picture resets.
    void forget_rt() noexcept { rt_.forget(); }
    [[nodiscard]] std::uint64_t upscaler_resets() const noexcept { return upscaler_.resets(); }
    [[nodiscard]] std::uint64_t rt_resets() const noexcept { return rt_.resets(); }

private:
    ShotContinuityTracker upscaler_{TemporalConsumer::Upscaler};
    ShotContinuityTracker rt_{TemporalConsumer::RtHistory};
    std::uint64_t shot_ = 0u;
    bool cut_known_ = false;
    std::uint32_t cut_frame_ = 0u;
    CutReason cut_reason_ = CutReason::None;
    std::uint32_t pictures_ = 0u;
};

}  // namespace galaxy::render::core
