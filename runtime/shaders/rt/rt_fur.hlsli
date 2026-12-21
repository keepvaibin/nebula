// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// Fur in the traced picture (W4b): how the sun lights the skin of a furred part (FurCtrl's shapes: rt_glue.cpp marks
// their items with item word 15 bit 31, kLookFur) as strands, Kajiya and Kay's (1989) cylinders standing along the
// skin's normal as the game's shells stand. Written once for the shaders (rt_apply.hlsl) and for C++
// (galaxy/render/pbr/shader_words.h): the tests run this text.
//
// What the eye meets on a furred skin is strands or the skin between them, by the strands' cover of its view: from
// straight above it sees the strands' tips (kFurTips of the skin) and the skin between them; as it tilts it sees the
// strands' sides, kFurSide of the skin's area for each unit of tan(theta) (Beer and Lambert: a ray passes a layer of
// standing cylinders with no strand in its way by exp(-side x tan(theta))). At the silhouette the eye meets strands
// alone: the fuzz a fur's outline shows, which the shells' fins give a raster picture.
//
// A strand takes the light by the sine between it and the light (its cylinder faces the light from every side but
// along itself), held by the skin's side it stands on (half wrapped: the strands on the dark side keep the light that
// passes into the fur); the skin between them takes it by n.l. A strand's highlight is the cone of directions it
// mirrors the light into: in the half vector's form sin(T, H)^kFurShine (the cone the highlight forms about the strand's
// axis), normalised over every direction of H, by keratin's reflectance head-on (index 1.55, kFurSheen).
#ifndef RT_FUR_HLSLI
#define RT_FUR_HLSLI

static const float kFurTips = 0.15f;      // the strands' tips' share of the skin seen from straight above
static const float kFurSide = 0.35f;      // the strands' sides' area over the skin's, for each unit of tan(theta)
static const float kFurWrap = 0.5f;       // the light the strands on the skin's dark side keep: half wrapped
static const float kFurShine = 48.0f;     // the highlight's exponent about its cone
static const float kFurSheen = 0.0465f;   // keratin's reflectance head-on: ((1.55 - 1) / (1.55 + 1))^2
static const float kFurLobeArea = 2.2385f;  // the integral of sin(T, H)^48 over every direction H: 2 pi x 2 x prod (2k / (2k + 1)), k 1..24

// The share of the eye's view that meets strands at `nv`, the cosine between the view and the skin's normal.
inline float rt_fur_cover(float nv) {
    const float c = clamp(nv, 0.02f, 1.0f);
    const float tangent = sqrt(max(1.0f - c * c, 0.0f)) / c;
    return 1.0f - (1.0f - kFurTips) * exp(-kFurSide * tangent);
}

// The sun's share as a furred skin takes it, in place of its n.l (0 to 1): the strands' sine between them and the
// light, wrapped by the skin's side, over the cover the eye sees; the skin's own n.l between them.
inline float rt_fur_facing(float nl, float nv) {
    const float strand = sqrt(saturate(1.0f - nl * nl)) * saturate(kFurWrap + (1.0f - kFurWrap) * nl);
    return lerp(saturate(nl), strand, rt_fur_cover(nv));
}

// A strand's highlight lobe along `t` for the light `l` and the eye `v` (unit vectors), times pi and a reflectance of
// one: pi x D(H) / (4 h.v), D = sin(T, H)^kFurShine normalised over every direction of H. Its peak lies where the half
// vector is square to the strand: the eye on the cone the strand mirrors the light into (T.V = -T.L), never back toward
// the light. materials/fur.hlsl lights the drawn shells by the same lobe.
inline float rt_fur_lobe(float3 t, float3 l, float3 v) {
    const float3 sum = l + v;
    const float length2 = dot(sum, sum);
    if (length2 <= 1e-8f) {
        return 0.0f;
    }
    const float3 h = sum / sqrt(length2);
    const float th = dot(t, h);
    const float sine = sqrt(saturate(1.0f - th * th));
    const float hv = max(dot(h, v), 0.1f);
    return 3.14159265f * pow(sine, kFurShine) / (kFurLobeArea * 4.0f * hv);
}

// The strands' highlight, in light units (what a white Lambert face square to the light shows is 1): pi x F0 x D(H) /
// (4 h.v), D the cone's lobe normalised over every direction; by the cover the eye sees and the skin's side.
inline float rt_fur_shine(float3 n, float3 l, float3 v) {
    const float nl = dot(n, l);
    return kFurSheen * rt_fur_lobe(n, l, v) * rt_fur_cover(dot(n, v)) * saturate(kFurWrap + (1.0f - kFurWrap) * nl);
}

#endif  // RT_FUR_HLSLI
