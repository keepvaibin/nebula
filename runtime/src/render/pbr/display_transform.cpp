// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
#include "galaxy/render/pbr/display_transform.h"

#include <cassert>

namespace galaxy::pbr {

float3 display_signal(float3 scene, const Display& display) {
    const float3 shown = pbr_display(scene, display.headroom());
    switch (display.signal) {
        case DisplaySignal::Pq: return pbr_encode_pq(shown, display.paper);
        case DisplaySignal::ScRgb: return pbr_encode_scrgb(shown, display.paper);
        case DisplaySignal::Srgb: break;
    }
    return pbr_encode_sdr(shown);
}

void display_picture(std::span<const float3> scene, const Display& display, std::span<float3> out) {
    assert(out.size() == scene.size());
    for (std::size_t n = 0; n < scene.size() && n < out.size(); ++n) {
        out[n] = display_signal(scene[n], display);
    }
}

std::uint32_t signal_code(float value, std::uint32_t bits) {
    return static_cast<std::uint32_t>(saturate(value) * static_cast<float>((1u << bits) - 1u) + 0.5f);
}

}  // namespace galaxy::pbr
