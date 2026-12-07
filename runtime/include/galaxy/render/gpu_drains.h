#pragma once

#include <cstdint>

// GPU drains in play (P-030): every wait for the whole GPU a renderer makes while the game plays is counted, from
// note_play_frame with a frame number past 0 (the first frame's start is the start's, not play) to end_play, which
// prints the count once as "[<renderer>] GPU drains in play: N in frames 1 to M"; the first few drains are printed with
// their frame as they come ("[<renderer>] a GPU drain in play: <call> at frame F"). What each renderer counts: Vulkan,
// vkDeviceWaitIdle and vkQueueWaitIdle (volk's pointers, the libraries' calls too); Direct3D 12, wait_for_gpu (a
// fence signalled on the queue and waited for); Direct3D 11, wait_for_gpu_idle (the same on the context's fence). A run
// that only changes settings at frames' starts reads 0. A wait inside a BetweenFrames scope (a size or format change: the
// swap chain made again or resized, the scene targets made for a new internal resolution, as a window resize does) is
// not play's: end_play names those apart.
namespace galaxy::render::gpu_drains {

void note_play_frame(std::uint64_t frame) noexcept;
void note(const char* renderer, const char* call) noexcept;
void end_play(const char* renderer) noexcept;
[[nodiscard]] std::uint64_t count() noexcept;
[[nodiscard]] std::uint64_t between_frames_count() noexcept;

class BetweenFrames {
public:
    BetweenFrames() noexcept;
    ~BetweenFrames();
    BetweenFrames(const BetweenFrames&) = delete;
    BetweenFrames& operator=(const BetweenFrames&) = delete;
};

}  // namespace galaxy::render::gpu_drains
