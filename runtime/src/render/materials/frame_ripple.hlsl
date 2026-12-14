// SPDX-License-Identifier: GPL-3.0-only
// MarioActor's heat and cold water ripples (Game/Player/MarioActorSpecialDraw.cpp): the frame (texture 0) bent by a
// wave in two dimensions (W4). The game's wave, its phase moving down the rows, moves each pixel sideways as the console
// moved its rows; a second wave of the same kind runs across the columns, its phase moving along x in the same units
// (screen rows, so a wide screen keeps the wave's own wavelength: Hor+), and moves it up and down by half as much: a
// refraction of the air or the water, not a row shear. One draw over the screen; a pixel whose bent place is past the
// screen's edge keeps the frame unmoved there.
struct MaterialConstants {
    float4 wave;  // x: amplitude in screen units; y: the screen's height in rows; z: the screen's width in units;
                  // w: 0 the cold wave, 1 the heat wave
    float4 time;  // x: the wave's phase; y: its change per row
};

#define NATIVE_COORDS 1
#include "native_material.hlsli"

void material_vertex(NativeVertex v, inout NativeVaryings o) {
    o.uv[0] = float4(v.uv[0], 0.0, 0.0);
}

// The game's wave at `along` rows (or columns, in row units) from the edge, its phase `phase`: screen units.
float ripple_wave(float along, float phase) {
    const float pi = 3.14159265358979;
    return material.wave.w < 0.5 ? material.wave.x * sin(2.0 * pi * (phase + along * material.time.y) / material.wave.y)
                                 : material.wave.x * sin(sin(material.time.y * along) * pi + phase);
}

float4 material_color(NativeVaryings i) {
    const float row = i.uv[0].y * material.wave.y;
    // The columns in row units: the screen's width in rows (its aspect times its height) across.
    const float column = i.uv[0].x * material.wave.z * (material.wave.y / max(material.wave.z, 1.0));
    // Across: the console's own row wave. Down: the column wave a quarter turn behind (the cold wave's phase is in rows
    // of a whole screen a turn, the heat wave's in radians), half as tall.
    const float quarter = material.wave.w < 0.5 ? 0.25 * material.wave.y : 1.57079632679490;
    const float2 offset = float2(ripple_wave(row, material.time.x), 0.5 * ripple_wave(column, material.time.x + quarter));
    const float2 uv = i.uv[0].xy - offset / float2(material.wave.z, material.wave.y);
    // Opaque over the taken frame: a bent place past the screen's edge shows the frame unmoved; the frame's alpha kept.
    const float4 frame = TEX(0).Sample(SAMP(0), i.uv[0].xy);
    if (any(uv < 0.0) || any(uv > 1.0)) {
        return frame;
    }
    return float4(TEX(0).Sample(SAMP(0), uv).rgb, frame.a);
}
