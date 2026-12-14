// SPDX-License-Identifier: GPL-3.0-only
// Text (Game/Ui/CharWriter.cpp): the glyph sheet (texture 0, the first coordinate) mapped between two
// colours (lerp(C0, C1, tex); 0 and 1 without a mapping: the glyph as it is), times the vertex colour. A sheet of letters
// holds distances in texels, params.y of them from 0 to 1, the edge at one half. Two kinds:
//   form.x 0  nebula-import cook::distance, from the disc's pictures: the letter's distance in rgb, the letter with its
//             ring's in alpha
//   form.x 1  nebula-import cook::font_mtsdf, from outlines: three channels whose median keeps the corners, and the whole
//             outline's true distance in alpha. The letter grows by params.z texels and gets a ring of params.w.
//   form.x 2  no sheet: a button icon's shapes (Game/Ui/IconInk.hpp has the rows), each one's distance worked out here
// Either is drawn as the letter's share of the ring's coverage: C1 in the letter, C0 in the ring. The coverage is one
// screen pixel wide at any size, and mixes as light does. A picture (params.y 0) stays as it is; params.x 1: its alpha
// alone, in the vertex colour.
struct MaterialConstants {
    float4 color_min;  // rgba, 0-1
    float4 color_max;
    float4 params;     // x: 1 an intensity font; y: the sheet's distance range in texels, 0 a picture; z, w: form.x 1
    float4 form;       // x: 1 fields made from outlines, 2 an icon's shapes; y, z: the sheet's size in texels; w: what a quad is widened by
};

#define NATIVE_COORDS 2
#include "native_material.hlsli"

#if !NATIVE_OWN_VERTEX
void material_vertex(NativeVertex v, inout NativeVaryings o) {
    o.color = v.color0;
    o.uv[0] = float4(v.uv[0], 1.0, 0.0);
    o.uv[1] = float4(0.0, 0.0, 1.0, 1.0);
}
#endif

float3 text_to_light(float3 c) {
    return lerp(c / 12.92, pow(max((c + 0.055) / 1.055, 0.0), 2.4), step(0.04045, c));
}

float3 text_from_light(float3 c) {
    return lerp(c * 12.92, 1.055 * pow(max(c, 1e-7), 1.0 / 2.4) - 0.055, step(0.0031308, c));
}

// The blend mixes encoded colours; this is the share that makes it come to the mix of their light, over what stands out
// most from the colour (its opposite).
float text_light_share(float share, float3 color) {
    const float ink = saturate(dot(color, float3(0.2126, 0.7152, 0.0722)));
    const float ground = 1.0 - ink;
    const float apart = ink - ground;
    const float mixed = text_from_light(lerp(text_to_light(ground.xxx), text_to_light(ink.xxx), share)).x;
    return abs(apart) < 1.0 / 64.0 ? share : saturate((mixed - ground) / apart);
}

// The whole outline's distance at a place of the sheet, in texels; past the glyph's own cell the field has ended.
float text_outline(float2 at, float4 cell, float2 sheet, float range) {
    const float2 uv = at / sheet;
    const bool within = all(uv >= cell.xy) && all(uv <= cell.zw);
    return within ? (TEX(0).SampleLevel(SAMP(0), uv, 0.0).a - 0.5) * range : -0.5 * range;
}

float4 text_ink(NativeVaryings i) {
    float2 sheet;
    TEX(0).GetDimensions(sheet.x, sheet.y);
    const float2 at = i.uv[0].xy * sheet;
    const float2 across = ddx(at);
    const float2 down = ddy(at);
    // A pixel's width on the sheet, in texels.
    const float pixel = max(sqrt(0.5 * (dot(across, across) + dot(down, down))), 1e-5);
    const float range = material.params.y;
    const float4 field = TEX(0).Sample(SAMP(0), i.uv[0].xy);
    float letter = (field.r - 0.5) * range;
    float whole = (field.a - 0.5) * range;
    if (material.form.x != 0.0) {
        const float grow = material.params.z;
        const float ring = material.params.w;
        const bool within = all(i.uv[0].xy >= i.uv[1].xy) && all(i.uv[0].xy <= i.uv[1].zw);
        const float median = max(min(field.r, field.g), min(max(field.r, field.g), field.b));
        const float outline = within ? whole : -0.5 * range;
        // The letter's own sharp edge, and its round growth.
        letter = within ? max((median - 0.5) * range, outline + grow) : -0.5 * range;
        whole = letter;
        if (ring > 0.0) {
            // A ring past the field's end: the field spread by the rest, along sixteen directions.
            const float reach = 0.5 * range - 0.75;
            const float spread = max(grow + ring - reach, 0.0);
            float most = outline;
            if (spread > 0.0) {
                [unroll] for (uint k = 0u; k < 16u; ++k) {
                    float s;
                    float c;
                    sincos(float(k) * (6.28318531 / 16.0), s, c);
                    most = max(most, text_outline(at + float2(c, s) * spread, i.uv[1], sheet, range));
                }
            }
            whole = max(letter, most + min(grow + ring, reach));
        }
    }
    const float letter_share = saturate(letter / pixel + 0.5);
    const float whole_share = max(saturate(whole / pixel + 0.5), letter_share);
    const float3 ring_color = material.color_min.rgb * i.color.rgb;
    const float3 letter_color = material.color_max.rgb * i.color.rgb;
    const float part = letter_share / max(whole_share, 1e-5);
    const float3 edge_color = whole_share > letter_share ? lerp(ring_color, letter_color, part) : letter_color;
    const float3 color = text_from_light(lerp(text_to_light(saturate(ring_color)), text_to_light(saturate(letter_color)), part));
    const float share = text_light_share(whole_share, edge_color);
    return float4(color, lerp(material.color_min.a, material.color_max.a, share) * i.color.a);
}

// How far a place is outside a rounded box; a circle's three numbers are the same.
float icon_box(float2 from_middle, float2 half_size, float radius) {
    const float2 q = abs(from_middle) - (half_size - radius);
    return length(max(q, 0.0)) + min(max(q.x, q.y), 0.0) - radius;
}

// The distance to a stroke's middle line: a segment, or an arc turning clockwise on the screen, half a turn at most.
float icon_stroke(float2 p, uint at) {
    const float4 a = rows[at];
    const float4 b = rows[at + 1u];
    float d = 0.0;
    if (a.x == 0.0) {
        const float2 along = float2(a.w, b.x) - a.yz;
        const float2 from = p - a.yz;
        d = length(from - along * saturate(dot(from, along) / max(dot(along, along), 1e-9)));
    } else {
        const float2 from = p - a.yz;
        const bool within = b.x * from.y - b.y * from.x >= 0.0 && from.x * b.w - from.y * b.z >= 0.0;
        d = within ? abs(length(from) - a.w) : min(length(from - a.w * b.xy), length(from - a.w * b.zw));
    }
    return d;
}

// How far a place is outside a layer's shape, in the icon's pixels.
float icon_distance(float2 p, uint at, float4 head, float4 place, float4 more) {
    const float2 from = p - place.xy;
    float d = 1e6;
    if (head.x == 0.0) {
        d = icon_box(from, place.zw, more.x);
    } else if (head.x == 1.0) {
        d = min(icon_box(from, place.wz, more.x), icon_box(from, place.zw, more.x));
    } else if (head.x == 2.0) {
        // A bar with round ends, dented by a circle of 1.2 of its half length that reaches 0.7 of its half width into it.
        const bool upright = more.z != 0.0;
        const float2 at_bar = upright ? from.yx : from;
        const float2 bar = upright ? place.wz : place.zw;
        const float body = length(float2(max(abs(at_bar.x) - (bar.x - bar.y), 0.0), at_bar.y)) - bar.y;
        const float dent = bar.x * 1.2;
        d = max(body, dent - length(float2(at_bar.x, at_bar.y - more.y * (bar.y * 0.3 + dent))));
    } else {
        const uint strokes = uint(head.w + 0.5);
        [loop] for (uint k = 0u; k < strokes; ++k) {
            d = min(d, icon_stroke(p, at + 5u + k * 2u));
        }
        d -= more.x;
    }
    return head.z > 0.0 ? abs(d) - head.z : d;
}

float4 icon_colour(uint word) {
    return float4(uint4(word >> 24u, word >> 16u, word >> 8u, word) & 255u) / 255.0;
}

// An icon: its layers one over another, each a ring and the face inside it, an edge one pixel of the screen wide.
float4 icon_ink(NativeVaryings i) {
    const float2 p = i.uv[0].xy;
    const float2 across = ddx(p);
    const float2 down = ddy(p);
    const float pixel = max(sqrt(0.5 * (dot(across, across) + dot(down, down))), 1e-5);
    const uint layers = uint(i.uv[1].y + 0.5);
    uint at = uint(i.uv[1].x + 0.5);
    float4 drawn = 0.0;  // its colour times its coverage, and that
    [loop] for (uint n = 0u; n < layers; ++n) {
        const float4 head = rows[at];
        const float4 place = rows[at + 1u];
        const float4 more = rows[at + 2u];
        const float4 cut = rows[at + 3u];
        const uint4 colours = asuint(rows[at + 4u]);
        const float d = icon_distance(p, at, head, place, more);
        const float past = max(max(cut.x - p.x, p.x - cut.z), max(cut.y - p.y, p.y - cut.w));
        const float within = saturate(0.5 - past / pixel);
        const float wide = more.w > 0.0 ? more.w : pixel;
        if (head.y > 0.0) {
            const float4 ring = icon_colour(colours.x);
            const float share = saturate(0.5 - d / wide) * within * ring.a;
            drawn = drawn * (1.0 - share) + float4(ring.rgb, 1.0) * share;
        }
        const float down_face = saturate((p.y - (place.y - place.w)) / max(place.w * 2.0, 1e-5));
        const float4 face = lerp(icon_colour(colours.y), icon_colour(colours.z), down_face);
        const float share = saturate(0.5 - (d + head.y) / wide) * within * face.a;
        drawn = drawn * (1.0 - share) + float4(face.rgb, 1.0) * share;
        at += 5u + uint(head.w + 0.5) * 2u;
    }
    return float4(drawn.rgb / max(drawn.a, 1e-5), drawn.a) * i.color;
}

float4 material_color(NativeVaryings i) {
    float4 c = 0.0;
    if (material.form.x == 2.0) {
        c = icon_ink(i);
    } else if (material.params.y != 0.0) {
        c = text_ink(i);
    } else {
        const float4 t = TEX(0).Sample(SAMP(0), i.uv[0].xy);
        c = material.params.x != 0.0 ? float4(i.color.rgb, t.a * i.color.a) : lerp(material.color_min, material.color_max, t) * i.color;
    }
    return c;
}
