// SPDX-License-Identifier: GPL-3.0-only
// A Mii's face texture parts (Game/Mii/MiiFaceTexture.cpp makeFaceTexture: the eyes, eyebrows, mouth, mustache and mole drawn
// into the face texture), texture 0 at the quad's coordinates, read along its edges (picture_edges.hlsli: a part's 64 texels
// cover some 400 of the face's):
//   form (params.x): 0 the colour c0 at the texture's alpha (mole, eyebrows, mustache); 1 the mouth, c0 red + c1 green
//   + blue (swap tables R, G, B); 2 the eye, c0 red + c1 blue + green (the channels' swap a swizzle). Alpha the
//   texture's; drawn where above zero. The sum's terms are 0 or more, so its one clamp (native_ps) is what the stages'
//   chain of clamps gave.
//   3 a level of the finished face (mii_levels.hlsli): each pixel the mean of the 2^params.y by 2^params.y texels it
//   stands for, its colour times its alpha, from the pixel params.zw on.
//   4 a head part's finished picture, for a ray (MiiFaceTexture.cpp makePartPicture): the colour mii_face.hlsl's form
//   params.y (2 the face, 4 the nose line, 5 the glasses) mixes from the part's texture and c0, over two whole coordinates.
struct MaterialConstants {
    float4 c0;      // colour register 0 (rgba, 0-1)
    float4 c1;      // colour register 1
    float4 params;  // x the form, y a level's number or a part's form, zw the level's first pixel
};

#define NATIVE_COORDS 1
#include "native_material.hlsli"
#include "picture_edges.hlsli"

void material_vertex(NativeVertex v, inout NativeVaryings o) {
    o.color = v.color0;
    o.uv[0] = float4(v.uv[0], 1.0, 0.0);
}

// The mean of the face's texels under a level's pixel, colours times their alpha.
float4 face_level(float2 pixel) {
    const int side = int(1u << uint(material.params.y));
    const int2 first = int2(floor(pixel - material.params.zw)) * side;
    float4 sum = 0.0;
    [loop] for (int y = 0; y < side; ++y) {
        [loop] for (int x = 0; x < side; ++x) {
            const float4 t = TEX(0).Load(int3(first + int2(x, y), 0));
            sum += float4(t.rgb * t.a, t.a);
        }
    }
    return sum / float(side * side);
}

float4 part_finished(float2 uv) {
    const uint part = uint(material.params.y);
    const float4 t = TEX(0).SampleLevel(SAMP(0), uv * 2.0, 0.0);
    const float3 k = material.c0.rgb;
    return part == 2u ? float4(lerp(k, t.rab, t.g), 1.0) : part == 5u ? float4(k * t.rgb, t.a) : float4(0.0, 0.0, 0.0, t.a);
}

float4 material_color(NativeVaryings i) {
    const uint form = uint(material.params.x);
    const float4 t = picture_map(0u, i.uv[0].xy, true);
    float4 c;
    [branch] if (form == 3u) {
        c = face_level(i.pos.xy);
    } else if (form == 4u) {
        c = part_finished(i.uv[0].xy);
    } else {
        if (t.a <= 0.0) {
            discard;
        }
        const float3 s = form == 1u ? t.rgb : t.rbg;
        c = float4(form == 0u ? material.c0.rgb : material.c0.rgb * s.r + material.c1.rgb * s.g + s.b, t.a);
    }
    return c;
}
