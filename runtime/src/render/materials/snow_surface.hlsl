// SPDX-License-Identifier: GPL-3.0-only
// A snow floor's layer in the enhanced and ray-traced looks (SnowFloor, SnowFloorTile; color_tex_alpha.hlsl in the original
// look): drawn where the floor's height field (snow_field.hlsl, texture 0, filtered) stands above the layer's threshold, as
// the original drew it, in the layer's colour lit as snow (snow_core.hlsli): the field's own normal, a wrapped diffuse, the
// cool fill of the light scattered through the grains where the light does not fall, warm light through thin edges seen
// against the light, and glints that settle into their mean where a pixel covers many of them.
//
// The field's frame is the floor's: a flat floor's axes (across, along, up) as constants in world space; a drum's (SnowFloor:
// a floor bent about an axis) from its centre and axis, up the way out from the axis at each vertex. Each goes to eye space
// through the draw's own normal rows, so a picture between game steps keeps the frame.
#define NATIVE_COORDS 5
#include "snow_core.hlsli"

struct MaterialConstants {
    float4 color;     // the layer's colour, its alpha the layer's
    float4 layer;     // x: its threshold (0-255, the field's units), y: world units a field unit, z, w: world units a texel
                      // across and along
    float4 sky;       // rgb: the light all about; w: the cool fill, a share of it
    float4 look;      // x: the light through thin edges, y: the glints, z: 1 a drum (0 flat), w: world units across the field
    float4 axis_a;    // flat: across (world); a drum: its centre; w: world units along the field
    float4 axis_b;    // flat: along; a drum: its axis (the field's along runs against it)
    float4 axis_c;    // flat: up
    float4 sun;       // xyz: toward the light (world) where the draw has no lights; w: its strength
};

#include "native_material.hlsli"

float3 snow_to_eye(NativeVertex v, float3 w) {
    return float3(dot(native_normal_row(v.pn_row).xyz, w), dot(native_normal_row(v.pn_row + 1u).xyz, w),
                  dot(native_normal_row(v.pn_row + 2u).xyz, w));
}

void material_vertex(NativeVertex v, inout NativeVaryings o) {
    o.color = material.color;
    float3 across = material.axis_a.xyz, along = material.axis_b.xyz, up = material.axis_c.xyz;
    if (material.look.z != 0.0) {
        const float3 axis = normalize(material.axis_b.xyz);
        const float3 out_ = v.pos - material.axis_a.xyz;
        up = normalize(out_ - axis * dot(out_, axis));
        across = cross(axis, up);
        along = -axis;
    }
    // The field's coordinate and the draw's light set (z: the vertex stage alone knows it), then the floor's frame and the
    // place in eye space (one in each of the next three coordinates' w).
    o.uv[0] = float4(v.uv[0], float(g_light_base), 0.0);
    o.uv[1] = float4(snow_to_eye(v, across), v.eye.x);
    o.uv[2] = float4(snow_to_eye(v, along), v.eye.y);
    o.uv[3] = float4(snow_to_eye(v, up), v.eye.z);
    // The floor's own light, for a draw with none of the game's: toward it in eye space, its strength.
    o.uv[4] = float4(snow_to_eye(v, material.sun.xyz), material.sun.w);
}

float snow_height(float2 p) {
    const float4 t = TEX(0).Sample(SAMP(0), p);
    return snow_unpack(t.r, t.g);
}

float4 material_color(NativeVaryings i) {
    const float2 p = i.uv[0].xy;
    if (!(snow_height(p) > material.layer.x)) {
        discard;
    }
    const float step_ = 1.0 / float(kSnowFieldSide);
    const float3 n = snow_normal(snow_height(p - float2(step_, 0.0)), snow_height(p + float2(step_, 0.0)),
                                 snow_height(p - float2(0.0, step_)), snow_height(p + float2(0.0, step_)), material.layer.y,
                                 material.layer.z, material.layer.w);
    const float3 across = normalize(i.uv[1].xyz), along = normalize(i.uv[2].xyz), up = normalize(i.uv[3].xyz);
    const float3 eye = float3(i.uv[1].w, i.uv[2].w, i.uv[3].w);
    const float3 to_eye = normalize(-eye);
    const float3 v = float3(dot(to_eye, across), dot(to_eye, along), dot(to_eye, up));
    // The pixel's width on the snow, world units.
    const float footprint = max(length(ddx(eye)), length(ddy(eye)));
    const float at_x = p.x * material.look.w, at_y = p.y * material.axis_a.w;

    SnowLook s;
    s.albedo = material.color.rgb;
    s.sky = material.sky.rgb;
    s.fill = material.sky.w;
    s.through = material.look.x;
    s.glint = material.look.y;
    float3 c = float3(0.0, 0.0, 0.0);
    float lit = 0.0;
    // The actor's two lights (0 and 1: a material names the rest for its own ends), their colours 0-255 as the game's.
    // Without the set's place this stage reads the rows' start, another draw's matrices: the snow came out mint green.
    g_light_base = uint(i.uv[0].z + 0.5);
    const uint count = min(native_light_count(), 2u);
    for (uint k = 0u; k < count; ++k) {
        const float3 lpos = float3(native_light_row(k, 2u).z, native_light_row(k, 2u).w, native_light_row(k, 3u).x);
        const float3 delta = lpos - eye;
        if (dot(delta, delta) <= 0.0) {
            continue;
        }
        const float3 le = normalize(delta);
        const float3 l = float3(dot(le, across), dot(le, along), dot(le, up));
        const float3 light = channel_light(k, 2u, 0u, eye, up).rgb / 255.0;
        c += snow_lit(s, n, l, v, light, at_x, at_y, footprint);
        lit += saturate(dot(n, l)) * saturate(max(light.r, max(light.g, light.b)));
    }
    if (count == 0u && i.uv[4].w > 0.0 && dot(i.uv[4].xyz, i.uv[4].xyz) > 0.0) {
        // No light of the draw's own: the floor's light from the constants.
        const float3 le = normalize(i.uv[4].xyz);
        const float3 l = float3(dot(le, across), dot(le, along), dot(le, up));
        const float3 light = float3(i.uv[4].w, i.uv[4].w, i.uv[4].w);
        c += snow_lit(s, n, l, v, light, at_x, at_y, footprint);
        lit += saturate(dot(n, l)) * i.uv[4].w;
    }
    c += snow_ambient(s, lit);
    return float4(c, material.color.a);
}
