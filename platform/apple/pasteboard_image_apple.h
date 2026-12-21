// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The pictures on Apple's pasteboards, decoded by ImageIO (M-090): a picture another program put there is never
// handed to the game's own codec (stb_image); the system's decoder reads it, its sides are checked from its header
// before any pixel is made, and what the service gets is RGBA, 8 bits a channel, straight alpha, rows top first.
#pragma once

#include "galaxy/luma_system_platform.h"

#include <TargetConditionals.h>

#include <cstddef>
#include <cstdint>
#include <functional>

namespace galaxy::luma_system::pasteboard_image {

// A PNG, TIFF, JPEG, GIF, BMP or HEIC file's bytes into `image.rgba`, `width` and `height`. LUMA_OK, LUMA_E_FORMAT (not a
// picture ImageIO reads, or one with no pixels) or LUMA_E_TOO_LARGE (a side over 8192 pixels or over 64 MiB of RGBA).
// Any thread.
[[nodiscard]] std::int32_t decode(const void* bytes, std::size_t length, Image& image) noexcept;

#if !TARGET_OS_IOS
// The general pasteboard's picture on macOS, in two parts. grab_general (main thread: NSPasteboard's) takes what is on
// it: the PNG, else the TIFF, else the first picture any other type of it gives (NSImage's readers: JPEG, HEIC, PDF, a
// file's icon and the like); an empty function when it holds none (LUMA_E_NOT_FOUND). The function it returns decodes
// that, on any thread, into `image` with the status decode gives.
using Grabbed = std::function<std::int32_t(Image& image)>;
[[nodiscard]] Grabbed grab_general() noexcept;
#endif

}  // namespace galaxy::luma_system::pasteboard_image
