// SPDX-License-Identifier: GPL-3.0-only
// The renderer's own, never the game's (G10.15, core/fade_stencil.h): one bit of the fade's stipple steps written into
// the stencil's high four bits. The draw covers its viewport with one triangle made from the vertex number (no vertex
// input, no material); the pixel stage keeps the pixels whose step (fade_step: the top four bits of kFadeNoise, the
// blue-noise tile's rank at the pixel's place in its 16x16 tile, the tile moved by the frame's shift in draw_flags bits
// 12-19) has the bit draw_flags bits 8-9 name, and the pipeline's stencil writes that bit where a pixel is kept;
// draw_flags bit 10 (the erase) keeps every pixel, and the pipeline writes the four bits 0. Nothing else is written.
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

// core/fade_stencil.h kFadeNoise, the same numbers (frame_schedule_tests reads them from both).
static const uint kFadeNoise[256] = {
    184u, 50u, 7u, 23u, 188u, 39u, 155u, 194u, 125u, 146u, 109u, 16u, 44u, 245u, 212u, 29u,
    253u, 171u, 229u, 209u, 81u, 99u, 15u, 227u, 59u, 251u, 37u, 222u, 150u, 63u, 111u, 134u,
    34u, 121u, 62u, 157u, 136u, 247u, 175u, 90u, 28u, 181u, 74u, 100u, 173u, 91u, 195u, 73u,
    220u, 93u, 107u, 198u, 43u, 219u, 70u, 117u, 160u, 215u, 133u, 240u, 24u, 208u, 12u, 162u,
    189u, 4u, 242u, 27u, 126u, 8u, 204u, 144u, 46u, 197u, 2u, 56u, 124u, 232u, 142u, 52u,
    130u, 149u, 77u, 182u, 165u, 57u, 102u, 237u, 18u, 113u, 87u, 154u, 186u, 41u, 84u, 249u,
    19u, 211u, 45u, 234u, 88u, 190u, 35u, 224u, 80u, 168u, 254u, 218u, 105u, 69u, 178u, 115u,
    97u, 170u, 67u, 143u, 110u, 250u, 153u, 131u, 179u, 64u, 14u, 202u, 31u, 164u, 10u, 201u,
    246u, 36u, 228u, 122u, 0u, 17u, 72u, 210u, 26u, 118u, 145u, 49u, 135u, 236u, 221u, 55u,
    132u, 159u, 25u, 193u, 207u, 174u, 51u, 98u, 230u, 191u, 243u, 96u, 75u, 116u, 148u, 89u,
    79u, 183u, 104u, 60u, 82u, 226u, 161u, 140u, 40u, 83u, 3u, 176u, 214u, 22u, 192u, 6u,
    48u, 216u, 255u, 152u, 38u, 127u, 114u, 248u, 61u, 203u, 163u, 128u, 42u, 65u, 158u, 238u,
    120u, 20u, 137u, 95u, 231u, 199u, 9u, 185u, 21u, 151u, 103u, 225u, 252u, 180u, 108u, 205u,
    169u, 71u, 11u, 177u, 53u, 30u, 76u, 92u, 217u, 119u, 32u, 54u, 13u, 94u, 141u, 33u,
    223u, 196u, 241u, 112u, 213u, 166u, 139u, 235u, 172u, 68u, 239u, 138u, 200u, 78u, 233u, 58u,
    101u, 86u, 147u, 129u, 66u, 244u, 106u, 47u, 5u, 206u, 85u, 187u, 167u, 123u, 1u, 156u,
};

void native_ps(PatternVaryings i) {
    const uint shift = (draw_flags >> 12u) & 0xFFu;
    const uint2 p = (uint2(i.pos.xy) + uint2(shift & 15u, shift >> 4u)) & 15u;
    const uint step = kFadeNoise[p.y * 16u + p.x] >> 4u;
    if ((draw_flags & 0x400u) == 0u && ((step >> ((draw_flags >> 8u) & 3u)) & 1u) == 0u) {
        discard;
    }
}
