// SPDX-License-Identifier: GPL-3.0-only
// The renderer's own, never the game's (G10.15, core/fade_stencil.h): one bit of the fade's dither steps written into
// the stencil's high four bits. The draw covers its viewport with one triangle made from the vertex number (no vertex
// input, no material); the pixel stage keeps the pixels whose step (kBayer4 by the pixel's place in its 4x4 square) has
// the bit draw_flags bits 8-9 name, and the pipeline's stencil writes that bit where a pixel is kept; draw_flags bit 10
// (the erase) keeps every pixel, and the pipeline writes the four bits 0. Nothing else is written.
#define NATIVE_COORDS 0
#include "program.hlsli"

struct PatternVaryings {
    float4 pos : SV_Position;
};

PatternVaryings native_vs(uint id : SV_VertexID) {
    PatternVaryings o;
    const float2 t = float2(id == 1u ? 2.0 : 0.0, id == 2u ? 2.0 : 0.0);
    o.pos = float4(t.x * 2.0 - 1.0, 1.0 - t.y * 2.0, 0.0, 1.0);
    return o;
}

void native_ps(PatternVaryings i) {
    static const uint kBayer4[16] = {0u, 8u, 2u, 10u, 12u, 4u, 14u, 6u, 3u, 11u, 1u, 9u, 15u, 7u, 13u, 5u};
    const uint2 p = uint2(i.pos.xy) & 3u;
    const uint step = kBayer4[p.y * 4u + p.x];
    if ((draw_flags & 0x400u) == 0u && ((step >> ((draw_flags >> 8u) & 3u)) & 1u) == 0u) {
        discard;
    }
}
