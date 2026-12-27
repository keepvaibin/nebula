// SPDX-License-Identifier: GPL-3.0-only
// svc.viewport 1.1: up to four views over black in one pass, each its picture through its shape, mask, border and
// opacity (Game/System/ViewShape.hpp lays out the constants; its `cover` and `Stack` are this shader's rules).
// Textures 0-3 the views' pictures from the front, 4-7 their masks. A view's rows: 0 its rect; 1 x the shape (0 rect,
// 1 polygon, 2 rounded), y corners, z radius, w feather (both 1/1080 of the screen's height); 2 x border width (same
// unit), y opacity, z masked; 3 border colour; 4-7 the corners, two to a row.
struct MaterialConstants {
    float4 head;      // x views
    float4 view[32];
};

#define NATIVE_COORDS 1
#include "native_material.hlsli"

void material_vertex(NativeVertex v, inout NativeVaryings o) {
    o.uv[0] = float4(v.uv[0], 1.0, 0.0);
}

static const float kSlack = 1.0e-4;

bool on_screen_edge(float2 a, float2 b) {
    return (a.x <= kSlack && b.x <= kSlack) || (a.x >= 1.0 - kSlack && b.x >= 1.0 - kSlack) ||
           (a.y <= kSlack && b.y <= kSlack) || (a.y >= 1.0 - kSlack && b.y >= 1.0 - kSlack);
}

// x the pixel's coverage by the view's shape, y the border's share of it.
float2 view_cover(uint at, float2 p, float2 size) {
    const float4 rect = material.view[at];
    const float4 shape = material.view[at + 1u];
    const float unit = size.y / 1080.0;
    const float2 low = rect.xy * size;
    const float2 span = rect.zw * size;
    const float4 sides = float4(p.x - low.x, low.x + span.x - p.x, p.y - low.y, low.y + span.y - p.y);
    const bool4 edge = bool4(rect.x <= kSlack, rect.x + rect.z >= 1.0 - kSlack, rect.y <= kSlack, rect.y + rect.w >= 1.0 - kSlack);
    float inward_least = 1.0e9;
    inward_least = edge.x ? inward_least : min(inward_least, sides.x);
    inward_least = edge.y ? inward_least : min(inward_least, sides.y);
    inward_least = edge.z ? inward_least : min(inward_least, sides.z);
    inward_least = edge.w ? inward_least : min(inward_least, sides.w);
    float coverage = saturate(min(min(sides.x, sides.y), min(sides.z, sides.w)) + 0.5);
    const float soft = max(shape.w * unit, 1.0);
    const uint kind = uint(shape.x);
    if (kind == 1u) {
        const uint count = min(uint(shape.y), 8u);
        float d = 1.0e9;
        for (uint i = 0u; i < count; ++i) {
            const uint j = i + 1u == count ? 0u : i + 1u;
            const float4 ra = material.view[min(at + 4u + i / 2u, 31u)];
            const float4 rb = material.view[min(at + 4u + j / 2u, 31u)];
            const float2 a = (i & 1u) != 0u ? ra.zw : ra.xy;
            const float2 b = (j & 1u) != 0u ? rb.zw : rb.xy;
            if (!on_screen_edge(a, b)) {
                const float2 from = a * size;
                const float2 e = b * size - from;
                d = min(d, dot(p - from, float2(-e.y, e.x)) / length(e));
            }
        }
        inward_least = min(inward_least, d);
        coverage *= count == 0u ? 0.0 : saturate(d / soft + 0.5);
    } else if (kind == 2u) {
        const float2 half_span = span * 0.5;
        const float2 q = p - (low + half_span);
        const float least = min(half_span.x, half_span.y);
        const float r = shape.z * unit;
        float d;
        if (r >= least - 0.01) {
            const float k1 = length(q / half_span);
            const float k2 = length(q / (half_span * half_span));
            d = k2 > 1.0e-8 ? k1 * (1.0 - k1) / k2 : least;
            inward_least = d;
        } else {
            const float2 o = abs(q) - (half_span - r);
            if (o.x > 0.0 && o.y > 0.0) {
                d = r - length(o);
                inward_least = d;
            } else {
                d = min(half_span.x - abs(q.x), half_span.y - abs(q.y));
            }
        }
        coverage *= saturate((d - (soft - 1.0) * 0.5) / soft + 0.5);
    }
    const float bar = material.view[at + 2u].x;
    return float2(coverage, bar > 0.0 ? saturate(bar * unit - inward_least + 0.5) : 0.0);
}

float4 material_color(NativeVaryings i) {
    const float2 uv = i.uv[0].xy;
    // The screen's pixels, from the quad's own coordinates.
    const float2 size = round(1.0 / float2(abs(ddx(uv.x)), abs(ddy(uv.y))));
    const float2 p = uv * size;
    const uint count = min(uint(material.head.x), 4u);
    float open = 1.0;
    float under = 1.0;
    float3 colour = float3(0.0, 0.0, 0.0);
    [unroll] for (uint v = 0u; v < 4u; ++v) {
        if (v < count) {
            const uint at = v * 8u;
            const float4 rect = material.view[at];
            const float4 style = material.view[at + 2u];
            const float2 cover = view_cover(at, p, size);
            const float2 inside = (p - rect.xy * size) / (rect.zw * size);
            float g = cover.x;
            if (style.z > 0.5) {
                const float4 m = FORM(v + 4u, MAP_AT(v + 4u).SampleLevel(SAMP(v), inside, 0.0));
                g *= saturate(m.a * dot(m.rgb, float3(0.2126, 0.7152, 0.0722)));
            }
            float3 picture = FORM(v, MAP_AT(v).SampleLevel(SAMP(v), inside, 0.0)).rgb;
            const float4 line_colour = material.view[at + 3u];
            picture = lerp(picture, line_colour.rgb, line_colour.a * cover.y);
            // ViewShape.hpp Stack::add.
            const float fresh = min(g, open);
            const float over = g - fresh;
            const float amount = style.y * (fresh + over * under);
            const float covered = 1.0 - open;
            if (covered + fresh > 0.0) {
                under = (covered * under - over * under * style.y + fresh * (1.0 - style.y)) / (covered + fresh);
            }
            open -= fresh;
            colour += amount * picture;
        }
    }
    return float4(colour, 1.0);
}
