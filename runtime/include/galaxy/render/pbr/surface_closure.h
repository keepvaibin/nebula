// SPDX-License-Identifier: GPL-3.0-only
// What a surface does with light, for C++: the shader's own text (runtime/shaders/pbr/surface_closure.hlsli) and what the
// furnace test and the tools ask of it.
#pragma once

#include <optional>
#include <string>

#include "galaxy/render/pbr/shader_words.h"
#include "galaxy/render/pbr/surface_record.h"

namespace galaxy::pbr {
#include "../../../../shaders/pbr/surface_closure.hlsli"

// A record's surface before its maps are read, as surface_record.hlsli pbr_open has it.
PbrSurface closure_surface(const SurfaceNumbers& numbers);

// A surface at one look: the layers' shares once, then a light at a time.
class SurfaceClosure {
public:
    // `nv`: the look against the normal. `thickness`: units of a body the look goes through. `bend`: the surface's
    // radius of curvature, units. `round`: the look's angle from the tangent, radians.
    SurfaceClosure(const PbrSurface& surface, float nv, float thickness, float bend = 1e6f, float round = 0.0f);

    const PbrSurface& surface() const { return surface_; }
    const PbrLook& look() const { return look_; }
    // To the eye for a light of unit irradiance on a face square to it. `toward`: unit, z the normal, x the tangent.
    float3 light(float3 toward) const;
    // What comes back, through and from behind of an even white room: the sum of the shares. Nothing lost: 1.
    float3 even() const;
    // The same of the lobes alone (the straight way left out), summed over every direction a light can stand in: the
    // lobes' shares and their shapes must tell one story. `turns`: directions round; a fourth as many rings.
    float3 summed(int turns) const;

private:
    PbrSurface surface_;
    PbrLook look_;
    float3 eye_;
};

// The surface with nothing in it that absorbs: every colour it keeps is white.
PbrSurface whitened(const PbrSurface& surface);

// What is wrong with a surface in the white room (V-14, C-15): more than all the light comes back, or, with nothing
// that absorbs, less than 98 hundredths. `floor` is a light painted on top, 0 in the game.
std::optional<std::string> furnace_fault(const PbrSurface& surface, float floor = 0.0f);

}  // namespace galaxy::pbr
