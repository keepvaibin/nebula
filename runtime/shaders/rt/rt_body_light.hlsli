// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The light of a body that fills a part of the sky (a lava sun overhead, a planet under a deck) on a surface. Plain arithmetic:
// rt_reference_tests.cpp runs the same text.
// A sun's disc is a point to every face but at the edge of its own shade. A body 72 degrees about its middle is not: a wall it
// stands over takes the half of it above the wall's horizon, and between two of them no face is dark. By its middle alone such
// a wall took nothing (Melty Molten's stands: 0.20 of white on their tops, none on their sides).
#ifndef NEBULA_RT_BODY_LIGHT_HLSLI
#define NEBULA_RT_BODY_LIGHT_HLSLI

static const float kRtBodyWide = 0.35f;  // the tangent of a body's radius from which it is one: 19 degrees; every sun is far under it
static const float kRtBodyPi = 3.14159265f;
static const uint kRtBodyTries = 4u;

bool rt_body_wide(float spread) {
    return spread > kRtBodyWide;
}
// The light an even body lays on a face, over what it lays on one square to it: `turned` the cosine from the face's normal to the
// body's middle, `sin2` the square of its radius' sine. The whole of it over the horizon: the cosine. A part of it: Snyder 1996,
// "Area Light Sources for Real-Time Graphics", as Lagarde and de Rousiers write it out ("Moving Frostbite to PBR", 2014, 4.7.1).
float rt_body_share(float turned, float sin2) {
    const float wide = sqrt(sin2);
    if (turned >= wide) {
        return turned;
    }
    if (turned <= -wide) {
        return 0.0f;
    }
    const float side = sqrt(max(1.0f - turned * turned, 1e-6f));
    const float x = sqrt(max(1.0f / sin2 - 1.0f, 0.0f));
    const float y = clamp(-x * turned / side, -1.0f, 1.0f);
    const float r = side * sqrt(max(1.0f - y * y, 0.0f));
    return max(turned * acos(y) - x * r + atan2(r, max(x, 1e-6f)) / sin2, 0.0f) / kRtBodyPi;
}
// The way a face turned to `n` is lit from by the body about `axis` (`spread` the tangent of its radius), and by its like across from it
// (`both`): a unit way whose cosine to the face is the share of the light it takes. Narrow: the body's middle, of two the nearer.
float3 rt_body_way(float3 axis, float spread, bool both, float3 n) {
    const float to = dot(axis, n);
    const bool across = both && to < 0.0f;
    const float3 near_ = across ? axis * -1.0f : axis;
    if (!rt_body_wide(spread)) {
        return near_;
    }
    const float turned = across ? -to : to, sin2 = spread * spread / (1.0f + spread * spread);
    const float share = min(rt_body_share(turned, sin2) + (both ? rt_body_share(-turned, sin2) : 0.0f), 1.0f);
    const float3 aside = near_ - n * turned;
    const float l = length(aside);
    if (share <= 0.0f || l < 1e-4f) {
        return near_;
    }
    return n * share + aside * (sqrt(max(1.0f - share * share, 0.0f)) / l);
}
// Two ways at right angles to `n` and to each other.
float3 rt_body_side(float3 n) {
    return normalize(abs(n.y) < 0.9f ? cross(n, float3(0.0f, 1.0f, 0.0f)) : cross(n, float3(1.0f, 0.0f, 0.0f)));
}
// About `about`, `cos_` the cosine to it, `turn` 0 to 1 the way round.
float3 rt_body_dir(float3 about, float cos_, float turn) {
    const float3 side = rt_body_side(about), up = cross(side, about);
    const float r = sqrt(max(1.0f - cos_ * cos_, 0.0f)), phi = 2.0f * kRtBodyPi * turn;
    return normalize(side * (r * cos(phi)) + up * (r * sin(phi)) + about * cos_);
}
// A way to the part of a wide body (or of the two) that a face turned to `n` sees, each part as often as it lights the face (the cosine):
// what shades the face is then the mean over these ways of what each meets. The face's own cosine ways, those that miss the body drawn anew
// (Roberts 2018's two steps, so a pixel's tries stay spread). Spread over the body's flat disc instead, half the ways of one 72 degrees
// wide went out within 10 degrees of its rim, along the ground, and met everything that stands on it. `u`: two numbers, 0 to 1.
float3 rt_body_ray(float3 axis, float spread, bool both, float3 n, float2 u) {
    const float least = 1.0f / sqrt(1.0f + spread * spread);
    const float3 face = dot(axis, n) <= -sqrt(1.0f - least * least) && !both ? n * -1.0f : n;  // a sheet lit from behind
    float2 at = u;
    for (uint t = 0u; t < kRtBodyTries; ++t) {
        const float3 way = rt_body_dir(face, sqrt(max(1.0f - at.x, 0.0f)), at.y);
        const float to = dot(way, axis);
        if ((both ? abs(to) : to) >= least) {
            return way;
        }
        at = float2(at.x + 0.7548777f, at.y + 0.5698403f);
        at = float2(at.x - floor(at.x), at.y - floor(at.y));
    }
    // A small part of it over the horizon: some ways to the body, each drawn alike, one kept as often as it lights the face (Talbot 2005).
    const float pick = u.x * 37.31f + u.y * 61.7f;
    float left = pick - floor(pick), sum = 0.0f;
    at = float2(u.x * 113.7f + u.y * 271.9f, u.x * 269.5f + u.y * 183.3f);  // apart from those that missed
    at = float2(at.x - floor(at.x), at.y - floor(at.y));
    float3 kept = rt_body_way(axis, spread, both, face);
    for (uint k = 0u; k < 2u * kRtBodyTries; ++k) {
        float3 way = rt_body_dir(axis, 1.0f - at.x * (1.0f - least), at.y);
        if (both && dot(way, face) < 0.0f) {
            way = way * -1.0f;  // its like's, straight across
        }
        const float lays = max(dot(way, face), 0.0f);
        sum += lays;
        const float share = sum > 0.0f ? lays / sum : 0.0f;
        if (left < share) {
            kept = way;
            left = left / share;
        } else {
            left = (left - share) / max(1.0f - share, 1e-6f);
        }
        at = float2(at.x + 0.7548777f, at.y + 0.5698403f);
        at = float2(at.x - floor(at.x), at.y - floor(at.y));
    }
    return kept;
}
// Any way to a wide body, all alike: the air's, which takes light from every side.
float3 rt_body_any(float3 axis, float spread, float2 u) {
    return rt_body_dir(axis, 1.0f - u.x * (1.0f - 1.0f / sqrt(1.0f + spread * spread)), u.y);
}

// How far a lamp's shadow ray from `from` along `dir` (toward a point `far_` off, within the lamp's sphere `place`: xyz
// its centre, w its radius) goes before that sphere begins: what lies inside a lamp's bound is the source itself (its
// casing, its bulb's cage), never its shadow. At least 10 units short of the point; 0 from inside the sphere (unshadowed).
// A fixed 60 units short let a lamp wider than that (a beacon, a large glowing part) shadow itself by its own casing.
float rt_short_of_light(float3 from, float3 dir, float far_, float4 place) {
    const float3 oc = from - float3(place.x, place.y, place.z);
    const float b = dot(oc, dir);
    const float c = dot(oc, oc) - place.w * place.w;
    if (c <= 0.0f) {
        return 0.0f;
    }
    const float h = b * b - c;
    const float enter = h > 0.0f ? -b - sqrt(h) : far_ - max(place.w, 10.0f);
    return min(enter, far_ - 10.0f);
}

#endif
