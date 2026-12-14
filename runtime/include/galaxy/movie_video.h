// Movie frame decoder (the game's movies: baseline 4:2:0 JPEG frames).
#pragma once
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace galaxy::movie {

// The decoder's fused multiply-add: ExactSse2 computes it exactly in SSE2, Fma3 uses the instruction (FMA3 on x86,
// fmadd on AArch64; an error on a CPU without it), Automatic takes Fma3 when the CPU has it. Both give identical planes.
enum class VideoKernel : std::uint8_t { Automatic, ExactSse2, Fma3 };

// What is done to the planes once decoded. Smoothed (the default): smooth_blocks on each, by its own quantizer.
enum class VideoCleanup : std::uint8_t { None, Smoothed };

// How coarsely a plane's 8x8 blocks were quantized, in texel values: the steps of a block's mean and of its two lowest
// waves as the frame's table gives them.
struct BlockSteps {
    float mean = 0.0f;
    float across = 0.0f;
    float down = 0.0f;
};

// Takes the marks of 8x8 quantization off a plane: at each block's edges a step no larger than the quantizer makes is
// spread over up to three texels either side (one that is larger is the picture's own edge and stays), and inside a block
// the ripples beside a hard edge are averaged with their like neighbours. No texel moves by more than the quantizer's own
// error.
void smooth_blocks(std::uint8_t* plane, std::size_t pitch, std::uint16_t width, std::uint16_t height, const BlockSteps& steps);

// Decodes one frame into Y, U and V planes, each rows of 8-bit texels from the top (width, then half width, across),
// `pitches` bytes apart (0: packed); 0 on success, else a decoder error code.
// Adapted from Aurora's THPDec.cpp (MIT; movie_video.cpp carries the notice).
std::int32_t decode_video(std::span<const std::uint8_t> input,
    std::uint16_t width, std::uint16_t height,
    std::span<std::uint8_t> y, std::span<std::uint8_t> u,
    std::span<std::uint8_t> v, VideoKernel kernel = VideoKernel::Automatic,
    std::array<std::uint32_t, 3> pitches = {}, VideoCleanup cleanup = VideoCleanup::Smoothed);
}
