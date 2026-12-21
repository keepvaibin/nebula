// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The sign in the picture's corner while a mod hears the microphone or sees the camera (audit 06, M-16): the words the
// game draws over everything a mod can draw, one line for each open device.
#pragma once

#include <string>

namespace galaxy::ui {
// The line of the open device `index` (the longest open first), UTF-8 in the player's language, with the mod's own name:
// "Voice Chat is using the microphone". Empty past the last. Any thread; with no device open it costs one lock.
[[nodiscard]] std::string device_sign(unsigned index);
}  // namespace galaxy::ui
