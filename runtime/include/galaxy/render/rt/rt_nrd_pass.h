// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
#pragma once

// The built-in denoiser's passes: the plug-in (rt_nrd_library.h) says what to dispatch, and here its instance, its own pictures and its settings are kept and
// its list is recorded through the back end (Backend::dispatch_bytecode). The tracer's walk (core/rt_walk.h) packs the frame's rays into the pictures it takes
// (rt_nrd_pack.hlsl, rt_sun.hlsl; rt_nrd_words.hlsli has the forms) and reads what it leaves.
//
// The spaces: the world is the stage's by its axes and stands about this frame's eye, so its numbers stay small wherever the eye is; the eye looks along -z; a
// matrix's columns lie one after the other, for vectors that are columns.

#include "galaxy/render/rt/rt_nrd_library.h"

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <string>
#include <utility>
#include <vector>

namespace galaxy::render::rt {

// How a preset has the light denoised. `max_frames` how long a history is held; `reconstruct` a pixel with no ray takes the way of those about it (3 x 3), which
// NRD leaves out where the lights come on a board; `board` the lights come at half the pixels each, side by side (rt_nrd_pack.hlsl).
struct NrdPreset {
    bool performance = false;
    std::uint32_t max_frames = 30u;
    bool reconstruct = true;
    bool board = false;
    bool operator==(const NrdPreset&) const = default;
};
// By the tracer's quality, 1 Low to 4 Ultra.
[[nodiscard]] constexpr NrdPreset nrd_preset(unsigned level, bool board) noexcept {
    return level >= 3u ? NrdPreset{false, 30u, true, board} : level == 2u ? NrdPreset{true, 24u, true, board} : NrdPreset{true, 16u, false, board};
}

// What the frame's pictures lie in: one name a picture of the plug-in's that is the tracer's (rt_nrd_abi.h NebulaNrdPicture, up to OUT_VALIDATION); kNoImage: not given.
using NrdImages = std::array<std::uint32_t, NEBULA_NRD_PERMANENT>;

struct NrdFrame {
    std::uint32_t width = 0u, height = 0u;            // the pictures'
    std::uint32_t used_width = 0u, used_height = 0u;  // the part of them drawn this frame
    std::uint32_t frame = 0u;  // counts by one: the board turns with it (g_more.y)
    bool restart = false;      // nothing is kept of the frames before: a cut, a new size, the first frame
    float ray[4]{};            // the eye's way through pixel p, jitter and all: (p.x ray[0] + ray[1], p.y ray[2] + ray[3], -1)
    float eye_from_world[3][4]{}, before_from_eye[3][4]{};  // this frame's eye from the world; the frame before's eye from this one's
    float to_sun[3]{};         // in this frame's eye space; 0 none
    float milliseconds = 1000.0f / 60.0f;
    NrdPreset preset{};
    bool validation = false;   // the picture that shows what it takes (NEBULA_NRD_OUT_VALIDATION) is asked for
};

class NrdPass {
public:
    // Upload memory of the frame, 256-byte aligned; {nullptr, 0} when there is none.
    using Allocate = std::function<std::pair<void*, gpu::Address>(std::size_t bytes)>;
    using Retire = std::function<void(std::uint32_t image)>;  // an image no later frame reads: freed when no recorded one does

    NrdPass() = default;
    NrdPass(const NrdPass&) = delete;
    NrdPass& operator=(const NrdPass&) = delete;
    ~NrdPass();

    // The instance and its pictures for this size and mode, made where they are not there; `retire` takes those of another. `until`: no picture is made past it but the
    // first (a stage's warming), and left() says that some are still to make. False: there is no denoiser, and why() says why.
    bool prepare(Backend& backend, std::uint32_t width, std::uint32_t height, bool performance, const Retire& retire,
                 const std::chrono::steady_clock::time_point* until = nullptr);
    [[nodiscard]] bool left() const noexcept { return permanent_.size() + transient_.size() < std::size_t{desc_.permanent_count} + desc_.transient_count; }
    // The frame's settings, once a frame before record: prepare first.
    bool begin(const NrdFrame& frame);
    // The dispatches of the light (NEBULA_NRD_LIGHT) or the sun (NEBULA_NRD_SUN), within the back end's begin. False when one was refused: what it writes is not to be read,
    // and the next frame starts again.
    bool record(Backend& backend, std::uint32_t denoisers, const NrdImages& images, const Allocate& allocate);
    // The pictures given up, the instance ended. The names of its programs go with the back end (`backend_gone`), whose stop frees the pictures itself.
    void release(const Retire& retire) noexcept;
    void backend_gone() noexcept;
    [[nodiscard]] std::uint64_t bytes() const noexcept { return bytes_; }  // of its own pictures
    [[nodiscard]] const char* why() const noexcept { return why_; }

private:
    bool refuse(const char* why);
    std::uint32_t program(Backend& backend, std::uint32_t pipeline);

    const NrdLibrary* library_ = nullptr;
    NebulaNrdInstance* instance_ = nullptr;
    NebulaNrdDesc desc_{};
    std::uint32_t width_ = 0u, height_ = 0u;
    bool performance_ = false;
    bool fresh_ = true;  // the next frame takes nothing from the ones before
    bool set_ = false;   // begin gave this frame's settings
    std::vector<std::uint32_t> permanent_, transient_;  // the back end's names
    std::vector<std::uint32_t> programs_;               // by the instance's pipelines, made when first dispatched
    std::deque<std::string> names_;                     // of the programs made here, which the back end keeps by their address
    std::uint64_t bytes_ = 0u;
    // The frame before's, as it was given.
    float clip_before_[16]{}, jitter_before_[2]{};
    std::uint32_t used_before_[2]{};
    const char* why_ = nullptr;
};

// The matrices and the jitter of a frame.
void nrd_view_to_clip(const NrdFrame& frame, float (&out)[16]) noexcept;
void nrd_jitter(const NrdFrame& frame, float (&out)[2]) noexcept;
// This frame's eye from the world that stands about it, and the frame before's eye from the same world.
void nrd_world_to_view(const NrdFrame& frame, float (&now)[16], float (&before)[16]) noexcept;

}  // namespace galaxy::render::rt
