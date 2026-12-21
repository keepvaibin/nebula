// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The Apple devices under LumaCore's capture services (luma_capture.cpp): AVAudioEngine's input for the microphone and
// AVCaptureSession with a video data output for the camera, on macOS and iOS alike. Each call runs on the device
// thread luma_capture.cpp made and returns only when `stopped` answers true or the device ended. The return is
// LUMA_OK (closed by the mod), LUMA_E_ABSENT (none, or the player's system refused it) or LUMA_E_IO (lost).
#pragma once

#include <cstddef>
#include <cstdint>

namespace galaxy::luma_capture::apple {

using StoppedFn = bool (*)(void* user);

// Float samples at `rate` and `channels` (1 or 2), interleaved, as many frames as the device gave.
using SamplesFn = void (*)(void* user, const float* samples, std::size_t frames);
[[nodiscard]] std::int32_t run_microphone(std::uint32_t rate, std::uint32_t channels, StoppedFn stopped,
                                          SamplesFn samples, void* user) noexcept;

// RGBA bytes, rows top first, alpha opaque, `width * 4` bytes a row. `width` and `height` of 0 take the camera's own.
using PictureFn = void (*)(void* user, const std::uint8_t* rgba, std::uint32_t width, std::uint32_t height);
[[nodiscard]] std::int32_t run_camera(std::uint32_t width, std::uint32_t height, std::uint32_t fps, StoppedFn stopped,
                                      PictureFn picture, void* user) noexcept;

}  // namespace galaxy::luma_capture::apple
