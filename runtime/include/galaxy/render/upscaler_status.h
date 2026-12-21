// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// Which upscaler and denoiser drew the last frames, as the renderer that drew them says it: what the settings page, the log and a
// report may name as running. The configuration and the device's answers (upscaler_caps) say only what could run: a scaler still
// being made, one the driver refused and one that fails on every frame all looked the same there (D-29).
//
// One 64-bit word, so a reader on another thread never mixes two frames. Only the renderer writes it (UpscalerReport).
#pragma once

#include <atomic>
#include <cstdint>

namespace galaxy::render {

enum class UpscalerApi : std::uint8_t { None, D3D12, Vulkan, Metal, D3D11 };
enum class UpscalerState : std::uint8_t {
    Off,      // none asked for, or no renderer runs
    Waiting,  // asked for, and no frame went through it yet or of late (a title, a menu, a loading screen)
    Making,   // being made on a worker: the picture is enlarged without it
    Running,  // the last scene went through it
    Failed,   // it could not be made, or it refused the last scene: the picture is enlarged without it
};
enum class UpscalerReason : std::uint8_t {
    None,
    NotHere,       // the chosen one does not run here (its files, this graphics card, this system): `engine` stands in, or none
    NotEnlarging,  // the scene is drawn larger than the picture: nothing to upscale
    NotMade,       // the driver or the vendor's library refused to make it for these sizes
    Refused,       // it was made and refused the last scene
    BeingMade,
};
enum class TracedDenoiser : std::uint8_t { None, Own, RayReconstruction, MetalFx };

struct UpscalerStatus {
    UpscalerApi api = UpscalerApi::None;
    std::uint8_t requested = 0u;  // RenderConfig::upscaler's numbers: 0 none, 1 FSR 1, 2 FSR 3.1, 3 DLSS, 4 XeSS, 5 SGSR 2, 6 MetalFX
    std::uint8_t engine = 0u;     // the one that stands for it here: another than `requested` with the reason NotHere
    UpscalerState state = UpscalerState::Off;
    UpscalerReason reason = UpscalerReason::None;
    TracedDenoiser denoiser = TracedDenoiser::None;         // what cleaned the last traced scene; None: it was not traced
    TracedDenoiser denoiser_wanted = TracedDenoiser::None;  // what the settings and this device ask for
    UpscalerReason denoiser_reason = UpscalerReason::None;  // why the two differ
    std::uint16_t render_height = 0u, output_height = 0u;   // of the last scene that went through it; 0 none

    // The engine whose picture is on the screen; 0: none.
    [[nodiscard]] constexpr unsigned running() const noexcept { return state == UpscalerState::Running ? engine : 0u; }
    constexpr bool operator==(const UpscalerStatus&) const = default;
};

[[nodiscard]] constexpr std::uint64_t pack(const UpscalerStatus& s) noexcept {
    const auto bits = [](auto value, unsigned count, unsigned at) {
        return (static_cast<std::uint64_t>(value) & ((std::uint64_t{1} << count) - 1u)) << at;
    };
    return bits(s.api, 3u, 0u) | bits(s.requested, 4u, 3u) | bits(s.engine, 4u, 7u) | bits(s.state, 3u, 11u) | bits(s.reason, 4u, 14u) |
           bits(s.denoiser, 2u, 18u) | bits(s.denoiser_wanted, 2u, 20u) | bits(s.denoiser_reason, 4u, 22u) |
           bits(s.render_height, 16u, 26u) | bits(s.output_height, 16u, 42u);
}
[[nodiscard]] constexpr UpscalerStatus unpack_upscaler_status(std::uint64_t word) noexcept {
    const auto bits = [word](unsigned count, unsigned at) { return (word >> at) & ((std::uint64_t{1} << count) - 1u); };
    UpscalerStatus s;
    s.api = static_cast<UpscalerApi>(bits(3u, 0u));
    s.requested = static_cast<std::uint8_t>(bits(4u, 3u));
    s.engine = static_cast<std::uint8_t>(bits(4u, 7u));
    s.state = static_cast<UpscalerState>(bits(3u, 11u));
    s.reason = static_cast<UpscalerReason>(bits(4u, 14u));
    s.denoiser = static_cast<TracedDenoiser>(bits(2u, 18u));
    s.denoiser_wanted = static_cast<TracedDenoiser>(bits(2u, 20u));
    s.denoiser_reason = static_cast<UpscalerReason>(bits(4u, 22u));
    s.render_height = static_cast<std::uint16_t>(bits(16u, 26u));
    s.output_height = static_cast<std::uint16_t>(bits(16u, 42u));
    return s;
}

namespace detail {
inline std::atomic<std::uint64_t> upscaler_status_word{0u};
inline std::atomic<std::uint32_t> spatial_upscale_word{0u};  // engine, render height, output height of the frame's spatial upscale
}  // namespace detail

// Any thread.
[[nodiscard]] inline UpscalerStatus upscaler_status() noexcept {
    return unpack_upscaler_status(detail::upscaler_status_word.load(std::memory_order_acquire));
}

// The post passes, where they enlarged the picture: FSR 1 (1) or MetalFX's spatial scaler (6).
inline void note_spatial_upscale(unsigned engine, unsigned render_height, unsigned output_height) noexcept {
    detail::spatial_upscale_word.store((engine & 7u) | ((render_height & 0x3FFFu) << 3u) | ((output_height & 0x3FFFu) << 17u),
                                       std::memory_order_relaxed);
}

// A renderer's own account, kept on its render thread and published when it changes.
class UpscalerReport {
public:
    static constexpr unsigned kOfLate = 60u;  // frames without a scene after which it waits rather than runs

    explicit UpscalerReport(UpscalerApi api) noexcept : api_(api) {}

    // At a frame's start, after the upscaler was made or let go: `requested` the configured one, `engine` the temporal one that
    // stands for it here (0: none), `have` it exists, `making` a worker makes it, `fits` the scene is no larger than the picture.
    void frame(unsigned requested, unsigned engine, bool have, bool making, bool fits) noexcept {
        const std::uint32_t spatial = detail::spatial_upscale_word.exchange(0u, std::memory_order_relaxed);
        if (requested != now_.requested || engine != now_.engine || (!have && now_.state == UpscalerState::Running && engine > 1u)) {
            // Another one, or this one let go: nothing said of the old one holds.
            now_ = {};
            refused_ = false;
            since_ = kOfLate;
        }
        now_.api = api_;
        now_.requested = static_cast<std::uint8_t>(requested);
        now_.engine = static_cast<std::uint8_t>(engine);
        if (requested == 0u) {
            now_.state = UpscalerState::Off;
            now_.reason = UpscalerReason::None;
        } else if (engine == 0u || !fits) {
            // No temporal one: the post passes' spatial one, where the last frame had it.
            const unsigned ran = spatial & 7u;
            if (ran != 0u) {
                now_.state = UpscalerState::Running;
                now_.render_height = static_cast<std::uint16_t>((spatial >> 3u) & 0x3FFFu);
                now_.output_height = static_cast<std::uint16_t>((spatial >> 17u) & 0x3FFFu);
                since_ = 0u;
                spatial_ = ran;
            } else if (since_ < kOfLate) {
                ++since_;
            } else {
                now_.state = UpscalerState::Waiting;
                spatial_ = 0u;
            }
            now_.reason = !fits ? UpscalerReason::NotEnlarging : requested == 1u || spatial_ == requested ? UpscalerReason::None : UpscalerReason::NotHere;
            publish(spatial_);
            return;
        } else if (!have) {
            now_.state = making ? UpscalerState::Making : UpscalerState::Failed;
            now_.reason = making ? UpscalerReason::BeingMade : UpscalerReason::NotMade;
        } else {
            if (now_.state == UpscalerState::Making || now_.reason == UpscalerReason::NotMade) {
                since_ = kOfLate;  // just made: no scene yet
            }
            if (since_ < kOfLate) {
                ++since_;
            } else if (!refused_) {
                now_.state = UpscalerState::Waiting;
            }
            now_.reason = refused_ ? UpscalerReason::Refused : engine != requested ? UpscalerReason::NotHere : UpscalerReason::None;
        }
        publish(0u);
    }

    // After a scene's upscale was recorded, or refused.
    void scene(bool recorded, unsigned render_height, unsigned output_height) noexcept {
        refused_ = !recorded;
        since_ = 0u;
        now_.state = recorded ? UpscalerState::Running : UpscalerState::Failed;
        now_.reason = !recorded ? UpscalerReason::Refused : now_.engine != now_.requested ? UpscalerReason::NotHere : UpscalerReason::None;
        now_.render_height = static_cast<std::uint16_t>(recorded ? render_height : 0u);
        now_.output_height = static_cast<std::uint16_t>(recorded ? output_height : 0u);
        publish(0u);
    }

    // What cleans the traced light: `ran` in the last scene, `wanted` by the settings on this device, `why` they differ.
    void denoiser(TracedDenoiser ran, TracedDenoiser wanted, UpscalerReason why) noexcept {
        now_.denoiser = ran;
        now_.denoiser_wanted = wanted;
        now_.denoiser_reason = ran == wanted ? UpscalerReason::None : why;
        publish(spatial_);
    }

    // The device went, the renderer ends or another takes over: nothing runs until the next scene says so.
    void cleared() noexcept {
        now_ = {};
        refused_ = false;
        since_ = kOfLate;
        spatial_ = 0u;
        detail::spatial_upscale_word.store(0u, std::memory_order_relaxed);
        publish(0u);
    }

private:
    void publish(unsigned spatial) noexcept {
        UpscalerStatus out = now_;
        if (spatial != 0u) {
            out.engine = static_cast<std::uint8_t>(spatial);
        }
        if (const std::uint64_t word = pack(out); word != detail::upscaler_status_word.load(std::memory_order_relaxed)) {
            detail::upscaler_status_word.store(word, std::memory_order_release);
        }
    }

    UpscalerStatus now_{};
    unsigned since_ = kOfLate;  // frames since the last scene
    unsigned spatial_ = 0u;     // the spatial one that ran
    bool refused_ = false;
    UpscalerApi api_;
};

}  // namespace galaxy::render
