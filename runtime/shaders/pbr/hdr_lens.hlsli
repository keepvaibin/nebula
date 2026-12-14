// SPDX-License-Identifier: GPL-3.0-only
// The lens's own effects on the linear light, one text for the shaders (hdr_lens.hlsl) and for C++ (galaxy/render/pbr/
// hdr_post.h): what the game's screen effects drew with copies of the frame in the original look, the enhanced and the
// traced pictures take here from the light and the depth alone, between the upscale and the bloom.
//
//    field   the fall-out field: the game's clip volumes as distance functions at each pixel's place, the fill where the
//            game's stencil filled and a glow by the true distance to their edge (FallOutFieldDraw's half-size mask)
//    haze    the air's shimmer behind a heat board, by the curl of a noise (a flow with no source), and frost at the
//            picture's edges (HeatHazeEffect's ShimmerBoard over a copy of the frame)
//    focus   the depth of field: each pixel's circle of confusion by the thin lens, the light gathered from every disc
//            that reaches it, read from the picture halved (`halve`) so that the gather's places stand closer than a
//            texel apart (DepthOfFieldBlur's 160 x 114 blur weighed by an 8-bit depth)
//    sweep   the radial blur toward a centre, the steady state of the frames' feedback in one pass, and the comet's
//            grade on the light at the end (FullScreenBlur, CenterScreenBlur, ScreenBlurEffect; the comet filter's overlay)
//
// The flare is hdr_core.hlsli's, from the sun and the depth (LensFlare's two copies of the frame): the game's flare areas
// set its share (PostChoices::flare).
#ifndef NEBULA_PBR_HDR_LENS_HLSLI
#define NEBULA_PBR_HDR_LENS_HLSLI

#include "hdr_core.hlsli"

static const uint kLensShapes = 8u;

// A clip volume: `rows` take the eye's space to the shape's own units, its scale divided out; `size` x its radius, y its
// height, z the least of its scale's three (a distance of the shape's units is at least that many of the eye's), w its kind.
struct LensShape {
    float4 rows[3];
    float4 size;
};
static const uint kLensSphere = 1u;     // ClipAreaShapeSphere: |p| < r
static const uint kLensBox = 2u;        // ClipAreaShapeBox, origin 0: |x|, |y|, |z| < r
static const uint kLensBoxBase = 3u;    // origin 1: 0 < y < 2r
static const uint kLensCone = 4u;       // ClipAreaShapeCone, origin 0: 0 < y < h, the radius r y / h
static const uint kLensConeDown = 5u;   // origin 1: the radius r (1 - y / h)

// A beam of light (VolumeModelDrawer): a cone cut square at both ends along its own y. `rows` take the eye's space to its
// own units; `size` x its radius at y 0, y at y = size.z, z its height, w the least of its model's scales; `light` rgb
// what a face standing in it takes (linear, over white), w what the air across its mean width sends of it.
static const uint kLensBeams = 4u;
// The air across a beam's mean width sends the eye this share of the light a face in it takes: a beam seen across glows
// as a lit haze, thinner than what it lights (VolumeModelDrawer's draws lit no air).
static const float kLensBeamAir = 0.35f;
struct LensBeam {
    float4 rows[3];
    float4 size;
    float4 light;
};

// What a frame's lens is asked for. Every effect is off at zero.
struct PostLens {
    float4 away;           // the depth target's value to the eye's distance: EnhancedView::depth (pbr_away's terms), set by SkyPostGpu
    float focus_near;      // the eye's distance where the blur starts, stage units
    float focus_far;       // and where it is whole; not beyond focus_near: whole at once
    float focus_most;      // the whole blur's radius, in picture heights; 0: no depth of field
    float clock;           // seconds, for the haze's flow
    float2 sweep_centre;   // -1 to 1, across and down
    float sweep_length;    // the share of each pixel's way to the centre its light is swept along; 0: no sweep
    float sweep_keep;      // 0 to 1: of each frame's blur, the share the next keeps (the trail)
    float sweep_beyond;    // the eye's distance from which on alone it sweeps; 0: everything
    float haze_strength;   // the shimmer's reach, in picture heights; 0: no haze
    float haze_near;       // the eye's distance of the heat's board: nothing nearer shimmers
    float frost;           // 0 to 1
    float3 grade_tint;     // the comet's light, linear, its luminance 1
    float grade_share;     // 0 to 1; 0: no grade
    float3 field_glow;     // the field edge's light, over white (1: what the eye takes as white)
    float field_width;     // the glow's reach, in picture heights
    uint field_inside;     // 1: the shapes' insides are filled; 0: their outsides
    uint field_count;      // shapes; 0: no field
    uint beam_count;       // beams; 0: none
    uint free1;
    LensShape shapes[kLensShapes];
    LensBeam beams[kLensBeams];
};

// ---- Places.
inline float lens_away(PostLens l, float depth) {
    const float ndc = (depth - l.away.z) / max(l.away.w - l.away.z, 1e-7f);
    return min(l.away.y / max(ndc + l.away.x, 1e-9f), 1e7f);  // nothing drawn: far, and never past what a place can hold
}
// The eye's place of a pixel at `uv` (0 to 1, across and down) at the eye's distance `z`.
inline float3 lens_place(PostFrame f, float2 uv, float z) {
    return float3((uv.x * 2.0f - 1.0f) * f.half_view.x * z, (1.0f - uv.y * 2.0f) * f.half_view.y * z, -z);
}
// Stage units across one pixel at the eye's distance `z`.
inline float lens_pixel_units(PostFrame f, float z) {
    return 2.0f * f.half_view.y * z / max(float(f.size.y), 1.0f);
}

// ---- The field: the game's volumes as distance functions, negative inside. A distance in the shape's own units is turned
// into the eye's by the least of its scales: never more than the true one, so the sign is the game's own test and the glow
// never too wide.
inline float lens_shape_distance(LensShape s, float3 p) {
    const float3 q = float3(s.rows[0].x * p.x + s.rows[0].y * p.y + s.rows[0].z * p.z + s.rows[0].w, s.rows[1].x * p.x + s.rows[1].y * p.y + s.rows[1].z * p.z + s.rows[1].w,
                            s.rows[2].x * p.x + s.rows[2].y * p.y + s.rows[2].z * p.z + s.rows[2].w);
    const float r = s.size.x, h = s.size.y;
    const uint kind = uint(s.size.w + 0.5f);
    float d = 1e30f;
    if (kind == kLensSphere) {
        d = sqrt(dot(q, q)) - r;
    } else if (kind == kLensBox || kind == kLensBoxBase) {
        const float y = kind == kLensBox ? q.y : q.y - r;
        const float3 e = float3(abs(q.x) - r, abs(y) - r, abs(q.z) - r);
        const float3 out_ = max(e, float3(0.0f, 0.0f, 0.0f));
        d = sqrt(dot(out_, out_)) + min(max(e.x, max(e.y, e.z)), 0.0f);
    } else if (kind == kLensCone || kind == kLensConeDown) {
        // In the plane of the axis: the triangle (0, 0), (r, h), (0, h), or (0, 0), (r, 0), (0, h) for the downward one.
        const float across = sqrt(q.x * q.x + q.z * q.z);
        const float y = kind == kLensCone ? q.y : h - q.y;
        const float slant = sqrt(r * r + h * h);
        const float side = (across * h - y * r) / slant;  // to the slanted side, outside positive
        const float ends = max(-y, y - h);                 // to the base and past the apex
        const float a = max(side, ends);
        // Past the rim the nearest point is the rim itself.
        const float2 rim = float2(across - r, y - h);
        d = (a > 0.0f && rim.x > 0.0f && rim.y > 0.0f) ? sqrt(rim.x * rim.x + rim.y * rim.y) : a;
    }
    return d * s.size.z;
}
inline float lens_field_distance(PostLens l, float3 p) {
    float d = 1e30f;
    for (uint n = 0u; n < l.field_count && n < kLensShapes; ++n) {
        d = min(d, lens_shape_distance(l.shapes[n], p));
    }
    return d;
}
// The light at a pixel of place `p` (the eye's distance `z`): none where the game fills, its glow beside the edge.
inline float3 lens_field(PostFrame f, PostLens l, float3 light, float3 p, float z) {
    const float d = lens_field_distance(l, p);
    const bool inside = d < 0.0f;
    if (inside == (l.field_inside != 0u)) {
        return float3(0.0f, 0.0f, 0.0f);
    }
    const float pixels = abs(d) / lens_pixel_units(f, z);
    const float reach = max(l.field_width * float(f.size.y), 0.5f);
    const float glow = exp(-(pixels * pixels) / (reach * reach));
    return light + l.field_glow * (glow * f.white_low / kPbrReferenceNits);
}

// ---- The haze: a flow with no source, the curl of a sum of turned waves, so the picture is moved and not thinned or
// thickened anywhere. `q` in picture heights; what comes back is a way of length about 1.
inline float2 lens_curl(float2 q, float t) {
    float2 v = float2(0.0f, 0.0f);
    for (uint n = 0u; n < 4u; ++n) {
        const float turn = float(n) * 2.3999632f + 0.4f;
        const float2 k = float2(cos(turn), sin(turn)) * (6.0f * exp2(float(n) * 0.75f));
        const float phase = (k.x * q.x + k.y * q.y) + t * (1.7f + float(n) * 0.9f);
        const float a = 1.0f / (1.0f + float(n));
        // The potential a sin(phase); its curl (d/dy, -d/dx).
        const float c = a * cos(phase);
        v = v + float2(k.y * c, -k.x * c) * (1.0f / sqrt(k.x * k.x + k.y * k.y));
    }
    return v * 0.48f;
}
// How much of the haze a place at the eye's distance `z` takes: none before the board, all a quarter of its distance on.
inline float lens_haze_depth(PostLens l, float z) {
    return saturate((z - l.haze_near) / max(0.25f * l.haze_near, 1.0f));
}
// The frost's share at `uv`: from the picture's edges in, a tenth of its height wide at full frost.
inline float lens_frost_edge(PostFrame f, PostLens l, float2 uv) {
    const float aspect = float(f.size.x) / max(float(f.size.y), 1.0f);
    const float edge = min(min(uv.x, 1.0f - uv.x) * aspect, min(uv.y, 1.0f - uv.y));
    const float width = 0.1f + 0.15f * l.frost;
    return l.frost * saturate(1.0f - edge / width);
}
// Where the haze and the frost move a pixel's look to, in uv.
inline float2 lens_haze_offset(PostFrame f, PostLens l, float2 uv, float z) {
    const float aspect = float(f.size.x) / max(float(f.size.y), 1.0f);
    const float2 q = float2(uv.x * aspect, uv.y);
    const float2 flow = lens_curl(q, l.clock);
    const float frost = lens_frost_edge(f, l, uv);
    const float reach = l.haze_strength * lens_haze_depth(l, z) + 0.004f * frost;
    const float2 grains = lens_curl(float2(q.x * 7.0f, q.y * 7.0f), 0.0f);  // the frost's crystals stand still
    return float2((flow.x * reach + grains.x * 0.003f * frost) / aspect, flow.y * reach + grains.y * 0.003f * frost);
}
// The frost's cold light over what it covers.
inline float3 lens_frost(PostFrame f, PostLens l, float3 light, float2 uv) {
    const float share = lens_frost_edge(f, l, uv) * 0.6f;
    const float grey = pbr_luminance(light);
    const float3 rime = float3(0.86f, 0.94f, 1.0f) * (grey * 1.15f + 0.04f * f.white_low / kPbrReferenceNits);
    return lerp(light, rime, share);
}

// ---- The beams: each one's air sends the eye its light along the chord of the pixel's ray through it, and a face standing
// in it takes its light (the game's own glow on what its volume holds, now in linear light). The chord is exact: the ray
// met with the cone's quadric and its two end planes in closed form. The cut cone is convex, so the ray is in it along
// one piece at most.
inline float3 lens_beam_own(LensBeam b, float3 p) {
    const float4 q = float4(p.x, p.y, p.z, 1.0f);
    return float3(dot(b.rows[0], q), dot(b.rows[1], q), dot(b.rows[2], q));
}
// The share of the eye's ray to `p` (0 the eye, 1 the place) inside the beam.
inline float lens_beam_share(LensBeam b, float3 p) {
    const float3 o = lens_beam_own(b, float3(0.0f, 0.0f, 0.0f));
    const float3 d = lens_beam_own(b, p) - o;
    const float h = max(b.size.z, 1e-6f);
    float lo = 0.0f, hi = 1.0f;
    if (abs(d.y) > 1e-12f) {
        const float a0 = -o.y / d.y, a1 = (h - o.y) / d.y;
        lo = max(lo, min(a0, a1));
        hi = min(hi, max(a0, a1));
    } else if (o.y < 0.0f || o.y > h) {
        return 0.0f;
    }
    if (hi <= lo) {
        return 0.0f;
    }
    // Inside where x^2 + z^2 <= (r0 + k y)^2 along the ray: qa t^2 + qb t + qc <= 0.
    const float k = (b.size.y - b.size.x) / h;
    const float r = b.size.x + k * o.y, dr = k * d.y;
    const float qa = d.x * d.x + d.z * d.z - dr * dr;
    const float qb = 2.0f * (o.x * d.x + o.z * d.z - r * dr);
    const float qc = o.x * o.x + o.z * o.z - r * r;
    const float scale = max(max(abs(qa), abs(qb)), abs(qc));
    if (scale <= 0.0f) {
        return hi - lo;
    }
    if (abs(qa) <= 1e-7f * scale) {
        if (abs(qb) <= 1e-7f * scale) {
            return qc <= 0.0f ? hi - lo : 0.0f;
        }
        const float t = -qc / qb;
        return qb > 0.0f ? max(min(hi, t) - lo, 0.0f) : max(hi - max(lo, t), 0.0f);
    }
    const float disc = qb * qb - 4.0f * qa * qc;
    if (disc < 0.0f) {
        return qa > 0.0f ? 0.0f : hi - lo;
    }
    const float root = sqrt(disc);
    const float q = -0.5f * (qb + (qb >= 0.0f ? root : -root));
    const float t0 = abs(q) > 0.0f ? qc / q : 0.0f;
    const float t1 = q / qa;
    const float near_ = min(t0, t1), far_ = max(t0, t1);
    if (qa > 0.0f) {
        return max(min(hi, far_) - max(lo, near_), 0.0f);
    }
    return max(min(hi, near_) - lo, 0.0f) + max(hi - max(lo, far_), 0.0f);
}
// How far `p` stands outside the beam, in its own units (below 0 inside): the side's distance along the normal to it,
// or the nearer end plane's beyond.
inline float lens_beam_distance(LensBeam b, float3 p) {
    const float3 s = lens_beam_own(b, p);
    const float h = max(b.size.z, 1e-6f);
    const float k = (b.size.y - b.size.x) / h;
    const float side = (sqrt(s.x * s.x + s.z * s.z) - (b.size.x + k * s.y)) / sqrt(1.0f + k * k);
    return max(side, max(-s.y, s.y - h));
}
// The beams' light over `light` at the place `p` (the eye's distance `z`), in the picture's units.
inline float3 lens_beams(PostFrame f, PostLens l, float3 light, float3 p, float z) {
    float3 added = float3(0.0f, 0.0f, 0.0f);
    const float pixel = lens_pixel_units(f, z);
    const float way = sqrt(dot(p, p));
    for (uint n = 0u; n < l.beam_count && n < kLensBeams; ++n) {
        const LensBeam b = l.beams[n];
        const float least = max(b.size.w, 1e-6f);
        const float face = saturate(0.5f - lens_beam_distance(b, p) * least / max(pixel, 1e-6f));
        const float width = max((b.size.x + b.size.y) * least, 1e-3f);
        const float air = lens_beam_share(b, p) * way / width;
        added = added + float3(b.light.x, b.light.y, b.light.z) * (face + b.light.w * air);
    }
    return light + added * (f.white_low / kPbrReferenceNits);
}
// The field's glow and the beams' light at a place.
inline float3 lens_lit(PostFrame f, PostLens l, float3 light, float3 p, float z) {
    const float3 fielded = l.field_count > 0u ? lens_field(f, l, light, p, z) : light;
    return l.beam_count > 0u ? lens_beams(f, l, fielded, p, z) : fielded;
}

// ---- The focus: the thin lens focused at focus_near takes a place at the eye's distance z to a circle of a radius in
// proportion to 1 / focus_near - 1 / z, the whole one at focus_far. Nearer than focus_near stays sharp: the game's areas
// blur what lies behind alone.
static const uint kLensDisc = 64u;
inline float lens_circle(PostLens l, float z) {
    if (l.focus_most <= 0.0f || z <= l.focus_near) {
        return 0.0f;
    }
    const float span = 1.0f / l.focus_near - 1.0f / max(l.focus_far, l.focus_near);
    return span > 1e-9f ? l.focus_most * saturate((1.0f / l.focus_near - 1.0f / z) / span) : l.focus_most;
}
// The places of the gather, evenly by area within a disc of radius 1 (a sunflower's).
inline float2 lens_disc(uint n) {
    const float r = sqrt((float(n) + 0.5f) / float(kLensDisc));
    const float turn = float(n) * 2.3999632f;
    return float2(r * cos(turn), r * sin(turn));
}
// How much of a sample's light reaches the pixel `reach` pixels from it, its circle `circle` pixels, the pixel's own
// `own`; `behind`: the sample lies farther than the pixel, and so cannot spread over it past the pixel's own circle. A
// circle under half a pixel is its pixel alone; each is weighed by one over its area, so a wide one spreads its light thin.
inline float lens_disc_weight(float reach, float circle, float own, bool behind) {
    const float c = behind ? min(circle, own) : circle;
    return c < 0.5f ? 0.0f : saturate((c - reach) * 2.0f + 0.5f) / (c * c);
}
inline float lens_own_weight(float own) {
    const float r = max(own, 0.5f);
    return 1.0f / (r * r);
}
// How much of a pixel is the gather's rather than its own sharp light: none under half a pixel, all from two.
inline float lens_focus_mix(float own) {
    return saturate((own - 0.5f) / 1.5f);
}

// ---- The sweep: the light along each pixel's way to the centre. The game's feedback (each frame its blur, grown, over
// the next at `keep`) settles to taps that fall off by keep along the way; a pixel nearer than sweep_beyond is not swept.
static const uint kLensSweep = 16u;
inline float lens_sweep_weight(PostLens l, uint n) {
    return pow(max(l.sweep_keep, 0.0f), float(n) * (4.0f / float(kLensSweep)));
}
inline float2 lens_sweep_place(PostLens l, float2 uv, uint n) {
    const float2 centre = float2(l.sweep_centre.x * 0.5f + 0.5f, l.sweep_centre.y * 0.5f + 0.5f);
    const float t = l.sweep_length * float(n) / float(kLensSweep - 1u);
    return float2(uv.x + (centre.x - uv.x) * t, uv.y + (centre.y - uv.y) * t);
}
inline float lens_sweep_depth(PostLens l, float z) {
    return l.sweep_beyond <= 0.0f ? 1.0f : saturate((z - l.sweep_beyond) / max(0.02f * l.sweep_beyond, 1.0f) + 0.5f);
}

// ---- The comet's grade: the light toward the tint at its own luminance. Nothing is held to 1: a highlight stays one.
inline float3 lens_grade(PostLens l, float3 light) {
    const float grey = pbr_luminance(light);
    return lerp(light, l.grade_tint * grey, saturate(l.grade_share));
}

#endif
