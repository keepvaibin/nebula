// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// From the scene's light to the display's, for C++: the shader's own text (runtime/shaders/pbr/display_transform.hlsli),
// and a picture at a time for what leaves the game as a file (screenshots, the calibration page's preview).
#pragma once

#include <cstdint>
#include <span>

#include "galaxy/render/pbr/shader_words.h"

namespace galaxy::pbr {
#include "../../../../shaders/pbr/display_transform.hlsli"

// The signal a display is sent.
enum class DisplaySignal : std::uint32_t {
    Srgb,   // a standard display: 0 to 1, sRGB's own curve
    Pq,     // HDR10: Rec.2020, ST 2084
    ScRgb   // Windows' linear floats: 1.0 is 80 cd/m2
};

struct Display {
    DisplaySignal signal = DisplaySignal::Srgb;
    float paper = 100.0f;  // cd/m2 of paper white
    float peak = 100.0f;   // cd/m2 at its brightest; a standard display's is its paper white

    // The peak over paper white the operator works to: 1 for a standard display.
    float headroom() const { return signal == DisplaySignal::Srgb ? 1.0f : max(peak / max(paper, 1.0f), 1.0f); }
};

// One colour of the scene (linear Rec.709 after exposure, 1 = reference white) as the display's signal.
float3 display_signal(float3 scene, const Display& display);
// A picture of them; `out` is as long as `scene`.
void display_picture(std::span<const float3> scene, const Display& display, std::span<float3> out);
// A signal of 0 to 1 in the wire's whole steps (8 or 10 bits a channel), the nearest.
std::uint32_t signal_code(float value, std::uint32_t bits);

}  // namespace galaxy::pbr
