// SPDX-License-Identifier: GPL-3.0-only
// The movie pass at the output's resolution (galaxy/render/movie_upscale.h; its C++ reference is
// movie_reference_pixel, the same arithmetic). One thread a pixel, 8 x 8 a group:
// - each plane (Y full size, Cb and Cr half size at their siting) read by a separable Lanczos-3, six taps each way, the
//   result held inside the four nearest texels' range (anti-ringing);
// - YCbCr to R'G'B' by the source's matrix and range (BT.601, BT.709 or BT.2020, full or studio), then to linear light
//   through its transfer (sRGB, BT.1886, or PQ: HDR10, brought to BT.709's primaries with 203 nits at 1);
// - written as linear light, or sRGB-encoded 8 or 10 bits (an HDR10 source's highlights brought under white), or HDR10 (PQ
//   in BT.2020, white at the paper-white level), each quantised
//   with the 64 x 64 blue-noise threshold map, every channel at its own place in it, moved each frame by the golden ratio.
// dxc -T cs_6_6 -E main (DXIL), and with -spirv -fspv-target-env=vulkan1.2 (SPIR-V; the vk::binding numbers below);
// glslang's HLSL front end (-D -V -S comp, NEBULA_VULKAN) takes it too.

struct MovieUpscaleConstants {
    float4 decode_row0;  // matrix row 0 (xyz), offset 0 (w)
    float4 decode_row1;
    float4 decode_row2;
    uint2 luma_size;
    uint2 chroma_size;
    uint2 output_size;
    float2 chroma_siting;
    uint transfer;  // 0 sRGB, 1 BT.1886, 2 PQ in BT.2020
    uint output;    // 0 linear float, 1 SDR 8-bit, 2 SDR 10-bit, 3 HDR10
    float paper_white_nits;
    uint frame;
    uint anti_ringing;
    uint pad0;
    uint pad1;
    uint pad2;
};

// Vulkan's bindings (set 0), one number each: DXIL has register spaces per kind, SPIR-V one list. dxc -spirv defines
// __spirv__; the renderer's own compiler (glslang, vk/shader_compile_vk.cpp) defines NEBULA_VULKAN.
#if defined(__spirv__) || defined(NEBULA_VULKAN)
#define MOVIE_BINDING(n) [[vk::binding(n, 0)]]
#else
#define MOVIE_BINDING(n)
#endif

MOVIE_BINDING(0) ConstantBuffer<MovieUpscaleConstants> g_movie : register(b0);
MOVIE_BINDING(1) Texture2D<float> g_luma : register(t0);
MOVIE_BINDING(2) Texture2D<float> g_cb : register(t1);
MOVIE_BINDING(3) Texture2D<float> g_cr : register(t2);
MOVIE_BINDING(4) StructuredBuffer<uint> g_blue_noise : register(t3);  // 4096 ranks, row by row
MOVIE_BINDING(5) RWTexture2D<float4> g_out : register(u0);

static const float kPi = 3.14159265358979f;
static const uint kNoiseSize = 64u;

float lanczos3(float x) {
    const float a = abs(x);
    if (a < 1e-7f) {
        return 1.0f;
    }
    if (a >= 3.0f) {
        return 0.0f;
    }
    const float px = kPi * a;
    return 3.0f * sin(px) * sin(px / 3.0f) / (px * px);
}

void lanczos3_weights(float f, out float w[6]) {
    float sum = 0.0f;
    [unroll] for (int k = 0; k < 6; ++k) {
        w[k] = lanczos3(float(k - 2) - f);
        sum += w[k];
    }
    [unroll] for (int j = 0; j < 6; ++j) {
        w[j] /= sum;
    }
}

float source_position(uint o, uint source, uint output, float siting) {
    return (float(o) + 0.5f) * float(source) / float(output) - 0.5f + siting;
}

float texel(Texture2D<float> plane, uint2 size, int x, int y) {
    const int2 at = int2(clamp(x, 0, int(size.x) - 1), clamp(y, 0, int(size.y) - 1));
    return plane.Load(int3(at, 0));
}

float sample_lanczos3(Texture2D<float> plane, uint2 size, float x, float y, bool anti_ringing) {
    const float fx = floor(x);
    const float fy = floor(y);
    const int ix = int(fx);
    const int iy = int(fy);
    float wx[6];
    float wy[6];
    lanczos3_weights(x - fx, wx);
    lanczos3_weights(y - fy, wy);
    float sum = 0.0f;
    [unroll] for (int j = 0; j < 6; ++j) {
        float row = 0.0f;
        [unroll] for (int i = 0; i < 6; ++i) {
            row += wx[i] * texel(plane, size, ix - 2 + i, iy - 2 + j);
        }
        sum += wy[j] * row;
    }
    if (anti_ringing) {
        const float a = texel(plane, size, ix, iy);
        const float b = texel(plane, size, ix + 1, iy);
        const float c = texel(plane, size, ix, iy + 1);
        const float d = texel(plane, size, ix + 1, iy + 1);
        sum = clamp(sum, min(min(a, b), min(c, d)), max(max(a, b), max(c, d)));
    }
    return sum;
}

float transfer_to_linear(uint curve, float encoded) {
    const float v = saturate(encoded);
    if (curve == 1u) {
        return pow(v, 2.4f);
    }
    if (curve == 2u) {
        const float p = pow(v, 32.0f / 2523.0f);
        return 10000.0f / 203.0f * pow(max(p - 0.8359375f, 0.0f) / (18.8515625f - 18.6875f * p), 16384.0f / 2610.0f);
    }
    return v <= 0.04045f ? v / 12.92f : pow((v + 0.055f) / 1.055f, 2.4f);
}

float3 bt2020_to_bt709(float3 c) {
    return float3(dot(c, float3(1.660491f, -0.587641f, -0.072850f)), dot(c, float3(-0.124550f, 1.132900f, -0.008349f)),
                  dot(c, float3(-0.018151f, -0.100579f, 1.118730f)));
}

float3 bt709_to_bt2020(float3 c) {
    return float3(dot(c, float3(0.627404f, 0.329283f, 0.043313f)), dot(c, float3(0.069097f, 0.919540f, 0.011362f)),
                  dot(c, float3(0.016391f, 0.088013f, 0.895595f)));
}

// movie_highlights: lights above white on a display that has none.
float3 highlights(float3 light) {
    const float most = max(light.r, max(light.g, light.b));
    return most > 0.75f ? light * ((1.0f - 0.25f * exp(-(most - 0.75f) / 0.25f)) / most) : light;
}

float linear_to_srgb(float light) {
    const float v = saturate(light);
    return v <= 0.0031308f ? v * 12.92f : 1.055f * pow(v, 1.0f / 2.4f) - 0.055f;
}

float pq_encode(float nits) {
    const float m1 = 2610.0f / 16384.0f;
    const float m2 = 2523.0f / 4096.0f * 128.0f;
    const float c1 = 3424.0f / 4096.0f;
    const float c2 = 2413.0f / 4096.0f * 32.0f;
    const float c3 = 2392.0f / 4096.0f * 32.0f;
    const float p = pow(saturate(nits / 10000.0f), m1);
    return pow((c1 + c2 * p) / (1.0f + c3 * p), m2);
}

float blue_noise_offset(uint x, uint y, uint frame) {
    const uint r = g_blue_noise[(y % kNoiseSize) * kNoiseSize + x % kNoiseSize];
    float t = (float(r) + 0.5f) / float(kNoiseSize * kNoiseSize);
    t += float(frame % 4096u) * 0.6180339887f;
    return frac(t) - 0.5f;
}

float quantize(float value, uint bits, float offset) {
    const float most = float((1u << bits) - 1u);
    return clamp(floor(saturate(value) * most + 0.5f + offset), 0.0f, most) / most;
}

[numthreads(8, 8, 1)] void main(uint3 id : SV_DispatchThreadID) {
    if (id.x >= g_movie.output_size.x || id.y >= g_movie.output_size.y) {
        return;
    }
    const bool anti = g_movie.anti_ringing != 0u;
    const float lx = source_position(id.x, g_movie.luma_size.x, g_movie.output_size.x, 0.0f);
    const float ly = source_position(id.y, g_movie.luma_size.y, g_movie.output_size.y, 0.0f);
    const float cx = source_position(id.x, g_movie.chroma_size.x, g_movie.output_size.x, g_movie.chroma_siting.x);
    const float cy = source_position(id.y, g_movie.chroma_size.y, g_movie.output_size.y, g_movie.chroma_siting.y);
    const float3 v = float3(sample_lanczos3(g_luma, g_movie.luma_size, lx, ly, anti),
                            sample_lanczos3(g_cb, g_movie.chroma_size, cx, cy, anti),
                            sample_lanczos3(g_cr, g_movie.chroma_size, cx, cy, anti));
    const float3 centred = v - float3(g_movie.decode_row0.w, g_movie.decode_row1.w, g_movie.decode_row2.w);
    const float3 encoded = float3(dot(g_movie.decode_row0.xyz, centred), dot(g_movie.decode_row1.xyz, centred),
                                  dot(g_movie.decode_row2.xyz, centred));
    const uint2 shift[3] = {uint2(0u, 0u), uint2(21u, 43u), uint2(42u, 21u)};
    float4 result = float4(0.0f, 0.0f, 0.0f, 1.0f);
    float3 light = float3(transfer_to_linear(g_movie.transfer, encoded.r), transfer_to_linear(g_movie.transfer, encoded.g),
                          transfer_to_linear(g_movie.transfer, encoded.b));
    if (g_movie.transfer == 2u) {
        light = max(bt2020_to_bt709(light), 0.0f);
        if (g_movie.output == 1u || g_movie.output == 2u) {
            light = highlights(light);
        }
    }
    if (g_movie.output == 3u) {
        light = bt709_to_bt2020(light);
    }
    [unroll] for (uint c = 0u; c < 3u; ++c) {
        if (g_movie.output == 0u) {
            result[c] = light[c];
            continue;
        }
        const float signal = g_movie.output == 3u ? pq_encode(light[c] * g_movie.paper_white_nits) : linear_to_srgb(light[c]);
        const uint bits = g_movie.output == 1u ? 8u : 10u;
        result[c] = quantize(signal, bits, blue_noise_offset(id.x + shift[c].x, id.y + shift[c].y, g_movie.frame));
    }
    g_out[id.xy] = result;
}
