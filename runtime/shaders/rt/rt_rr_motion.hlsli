// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// Where a mirror's picture moves from frame to frame: the motion the denoiser's guides give a reflection (rt_rr_guides.hlsl).
// Plain arithmetic on what it is handed, so the same text runs on the processor (rt/rt_rr_motion_tests.cpp).
//
// What a flat mirror shows stands behind it: the point O its ray met, seen across the mirror's plane. The eye sees that
// image V at the surface point plus the ray's length along its own ray. V is a place of its own, not a place on the mirror:
// while neither mirror nor O moves it stays put in the world, whatever the eye does, and so moves over the surface as the
// eye goes by. Its place in the frame before is therefore that frame's camera's view of it, its step as well as its turn.
// Where the mirror itself moved, V is O seen across the plane where the mirror was then.
#ifndef NEBULA_RT_RR_MOTION_HLSLI
#define NEBULA_RT_RR_MOTION_HLSLI

#ifndef RT_OUT
#define RT_OUT(type) out type
#endif

static const float kRrFarImage = 100000.0f;  // what a mirror shows of the open sky, or of nothing known: this far along the eye's ray

// A row of the camera's move (a 3x4 matrix, rt_frame.hlsli g_before) on a direction.
float rr_row(float4 row, float3 way) {
    return row.x * way.x + row.y * way.y + row.z * way.z;
}
// A place of this frame's eye space in the frame before's, by the camera's move.
float3 rr_before(float4 row0, float4 row1, float4 row2, float3 at) {
    return float3(rr_row(row0, at) + row0.w, rr_row(row1, at) + row1.w, rr_row(row2, at) + row2.w);
}

// The pixel the frame before saw a place of its eye space at (`ray_before`: rt_eye_ray's terms then). False behind its eye.
bool rr_seen_before(float4 ray_before, float3 at, RT_OUT(float2) pixel) {
    pixel = float2(0.0f, 0.0f);
    if (at.z >= -1.0f) {
        return false;
    }
    pixel = float2((at.x / -at.z - ray_before.y) / ray_before.x, (at.y / -at.z - ray_before.w) / ray_before.z);
    return true;
}

// What the upscaler's jitter alone adds to a motion worked out through the two frames' eye rays (rt_eye_ray's terms, `ray` this
// frame's): each frame's rays hold its own part of a pixel, so a thing at rest before an eye at rest seemed to move by the step
// between the two. The pixel the eye looks straight along moves by just that step. The tracer's filters want it, for their
// images are jittered; DLSS is told its motions are not (Constants::motionVectorsJittered), so the guide is given less it.
float2 rr_jitter_step(float4 ray, float4 ray_before) {
    return float2(ray.y / ray.x - ray_before.y / ray_before.x, ray.w / ray.z - ray_before.w / ray_before.z);
}

// The image across a mirror of what stands at `seen`; the mirror passes `on` and faces along the unit `normal`.
float3 rr_image(float3 seen, float3 on, float3 normal) {
    return seen - normal * (2.0f * dot(seen - on, normal));
}

// A direction carried as a triangle was, from its corners now to its corners then (both turning the same way): its whole turn,
// about its own normal too. The direction itself where either has no area.
float3 rr_carried(float3 now0, float3 now1, float3 now2, float3 then0, float3 then1, float3 then2, float3 way) {
    const float3 a1 = now1 - now0, b1 = then1 - then0;
    const float3 a3 = cross(a1, now2 - now0), b3 = cross(b1, then2 - then0);
    if (dot(a3, a3) <= 0.0f || dot(b3, b3) <= 0.0f) {
        return way;
    }
    const float3 ax = normalize(a1), az = normalize(a3), ay = cross(az, ax);
    const float3 bx = normalize(b1), bz = normalize(b3), by = cross(bz, bx);
    return bx * dot(way, ax) + by * dot(way, ay) + bz * dot(way, az);
}

// Where a mirror's point stood in the frame before and how it faced (its eye's space), carried as its triangle was: `on` the point and `normal` its
// facing now.
void rr_mirror_before(float3 now0, float3 now1, float3 now2, float3 then0, float3 then1, float3 then2, float3 on, float3 normal, RT_OUT(float3) on_then, RT_OUT(float3) faced) {
    on_then = then0 + rr_carried(now0, now1, now2, then0, then1, then2, on - now0);
    faced = normalize(rr_carried(now0, now1, now2, then0, then1, then2, normal));
}

// ---- What is seen through a flat water. The picture of the bed stands neither on the water nor where the bed is: the eye sees a point of it by the way Snell's
// law bends, and as the eye goes by, the place on the water it is seen at slides. Both ways start from the water's point `on`, whose unit `normal` looks to
// the eye's side; `ior` the index beyond the water over the index on the eye's side.
// The point `deep` beyond the surface that the eye sees at `on`, along the unit `look`; `through` false where the water throws all of it back.
float3 rr_seen_under(float3 on, float3 look, float3 normal, float deep, float ior, RT_OUT(bool) through) {
    const float eta = 1.0f / ior, c = -dot(look, normal), k = 1.0f - eta * eta * (1.0f - c * c);
    through = k > 1e-4f && c > 0.0f;
    const float under = sqrt(max(k, 1e-4f));
    const float3 way = look * eta + normal * (eta * c - under);
    return through ? on + way * (deep / under) : on;
}
// Where on the water through `on` the eye at the origin sees `bed`: the lateral ways to both sides whose sines are as the indices. `ahead`: how far short of
// the bed's foot the ray met the water in the other frame, which is where the search starts, so an eye at rest is given the same place again. Newton's steps kept
// between what is known to be too near and too far (a halving where one would leave it): kRrBends of them, the test's worst place far under a hundredth of a pixel off; with four a sixth.
static const int kRrBends = 5;
float3 rr_seen_through(float3 on, float3 normal, float3 bed, float ior, float ahead) {
    const float high = -dot(on, normal), deep = dot(on - bed, normal);
    const float3 foot = normal * -high, along = bed + normal * deep - foot;
    const float far_ = length(along);
    if (high < 1e-3f) {
        return on;  // the eye is in the water's own plane
    }
    if (deep < 1e-3f || far_ < 1e-3f) {
        return foot + along;  // nothing between, or straight down
    }
    float near = 0.0f, past = far_, x = clamp(far_ - ahead, 0.0f, far_);
    for (int k = 0; k < kRrBends; ++k) {
        const float left = far_ - x, a = x * x + high * high, b = left * left + deep * deep;
        const float bent = x / sqrt(a) - ior * left / sqrt(b);
        const float slope = high * high / (a * sqrt(a)) + ior * deep * deep / (b * sqrt(b));
        if (bent > 0.0f) {
            past = x;
        } else {
            near = x;
        }
        const float next = x - bent / slope;
        x = next >= near && next <= past ? next : 0.5f * (near + past);
    }
    return foot + along * (x / far_);
}
// How deep the light seen through `deep` of a water stands on average that lets `clear` (over 0, under 1) of it through: the bed where the water is clear, and
// no deeper than its own light where none of the bed is left.
float rr_light_deep(float deep, float clear) {
    const float dims = -0.69314718f * log2(clamp(clear, 1e-6f, 0.9999f));
    return deep * (1.0f - exp(-dims)) / dims;
}
// Whether a point of a water, `there`, that faces along `faces` is of the sheet through `on` facing `normal` (one item's water; `away` the point from the eye).
// Across the sheet and not along the eye's ray: at a low look a wave a hand high stands metres nearer than the still water, and a rule of two
// hundredths of the distance threw the memory away on every crest. The waves lean by up to kRrWaveLean, so a sheet carried on from a crest may miss
// the water beside it by as much of the way there.
static const float kRrWaveLean = 0.3f, kRrWaveFaces = 0.5f;
bool rr_on_water(float3 there, float3 faces, float3 on, float3 normal, float away) {
    const float3 off = there - on;
    return abs(dot(off, normal)) < 1.0f + 0.02f * away + kRrWaveLean * length(off) && dot(faces, normal) >= kRrWaveFaces;
}

// How much of a mirror's picture can be followed over a face that turns by `turn` (radians) within the pixel. A round face draws the picture in to a
// small near image that all but stays with it: where it turns by kRrTurnWhole a pixel that strays from the face by a fortieth of what a flat mirror's
// does, half a pixel in a quick step. A line or a bevel no wider than a few pixels has no neighbours to tell its bend by, and past its own edge no picture
// of its own: read as a flat mirror's it was looked for tens of pixels off. So it goes with its face whole (rt_rr_guides.hlsl rr_turn).
static const float kRrTurnLeast = 0.01f, kRrTurnWhole = 0.03f;
float rr_turn_share(float turn) {
    return 1.0f - smoothstep(kRrTurnLeast, kRrTurnWhole, turn);
}

// How much of what a face mirrors still moves as a mirror's picture does, the rest staying with the face: 1 for a mirror, 0 for
// chalk. The share by which the middle of a rough lobe leaves the normal for the mirror's way (Lagarde and de Rousiers, "Moving
// Frostbite to Physically Based Rendering", 2014).
float rr_mirror_share(float roughness) {
    const float smooth_ = 1.0f - saturate(roughness);
    return smooth_ * (sqrt(smooth_) + saturate(roughness));
}

// A rough face sends one ray of its lobe a frame, and beside a ray that met a wall at 80 stands one that met nothing: by each
// ray's own length the picture's motion jumped from pixel to pixel. So what the rays near a pixel met is taken together, the
// more the wider the lobe: not at all under kRrLobeLeast, whole from kRrLobeWhole. Polished brass (0.25) is far past both: with its own
// ray's length and motion at each pixel, the denoiser fetched every pixel's past from another place, and the metal kept single bright dots.
static const float kRrLobeLeast = 0.06f, kRrLobeWhole = 0.15f;
float rr_lobe_held(float roughness) {
    return smoothstep(kRrLobeLeast, kRrLobeWhole, roughness);
}
// Lengths are taken together by how far the eye's step moves an image: one over its distance from the eye, `eye` to the face and
// `way` on from it (`none` or more: it met nothing, and its image does not move). A mean of the lengths would be the misses' alone.
float rr_parallax(float eye, float way, float none) {
    return way >= none ? 0.0f : 1.0f / max(eye + way, 1e-3f);
}
// Where a clear layer lies over a surface the guides are of the one that carries more of the light, and go over from one to the other as the layer's share of it
// (`f`, Fresnel's) grows: a step at a half drew a line across every sheet of water where the look grew steep enough.
static const float kRrLayerLeast = 0.25f, kRrLayerWhole = 0.75f;
float rr_layer_share(float f) {
    return smoothstep(kRrLayerLeast, kRrLayerWhole, f);
}
// The length that moves as `parallax` says, at most `none`.
float rr_parallax_way(float eye, float parallax, float none) {
    return parallax * (eye + none) <= 1.0f ? none : max(1.0f / parallax - eye, 0.0f);
}

#endif
