// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The arithmetic of the tracer's lights over time and beside each other: light as the eye tells it apart, how the raw signals' lone bright rays are held
// (rt_raw_hold.hlsl), the clear layer's memory (rt_clear_time.hlsl), and a mirror image's place (rt_rr_guides.hlsl, rt_reflect.hlsl).
// Every length here is a count of frames at 60 pictures a second, times `rate`, the pictures a second over 60 (rt_history_scale): the same seconds
// at any rate. As fixed counts a memory lasted a second at 30 pictures and trailed, and an eighth of one at 240 and smoothed half as much.
// C++ compiles this file too (rt_reuse_tests.cpp): what a ray and a memory may weigh.
#ifndef NEBULA_RT_HISTORY_HLSLI
#define NEBULA_RT_HISTORY_HLSLI

#ifndef RT_OUT
#define RT_OUT(type) out type
#endif

// ---- Whose kept bounce sample a pixel takes over where another denoiser follows (raw signals: rt_walk.h kRtRawSignals): one's of its own square of four
// by four, another each frame, all the picture's the same way (`turn`: a number of the frame's), and none taken twice (Wyman and Panteleev's
// permutation sampling). Handed on from the pixel's own place a bright sample stood there for as long as it was kept: no noise to that denoiser
// but the cloth's own pattern, which it drew sharp, a sleeve full of red sparks. The square's own checkerboard stays as it is.
int2 rt_shuffled(int2 at, uint turn) {
    const int across = int(turn & 3u), down = int(turn >> 2u & 3u);
    return int2(((at.x + across) ^ 3) - across, ((at.y + down) ^ 3) - down);
}
// Only from the same piece of surface: `facing` the two normals' dot, `away` and `other` their distances.
bool rt_same_piece(float facing, float away, float other) {
    return facing >= 0.9f && abs(other - away) < 0.01f * away + 1.0f;
}

// ---- Perceptual colour: x = log2(1 + luma), y and z the orange and the green chroma as shares of the luma (Co within -2 to
// 2, Cg within -1 to 1), weighed by x. A light of 0.002 is told from one of 0.004 as surely as 1 from 2, and red from blue of one
// brightness; near black the chroma counts for as little as the light does.
float rt_ycocg_luma(float3 c) {
    return 0.25f * c.x + 0.5f * c.y + 0.25f * c.z;
}
float rt_perceived(float luma) {
    return log2(1.0f + max(luma, 0.0f));
}
// How far a light strays from frame to frame, from its perceived spread.
float rt_unperceived(float spread, float light) {
    return spread * 0.6931472f * (1.0f + light);
}
float3 rt_perceive(float3 c) {
    const float luma = rt_ycocg_luma(c);
    const float y = rt_perceived(luma);
    const float share = luma > 1e-7f ? y / luma : 0.0f;
    return float3(y, 0.5f * (c.x - c.z) * share, (0.5f * c.y - 0.25f * (c.x + c.z)) * share);
}
// How far two perceived colours stand apart, by their luma or either chroma, the largest. (A chroma's range is twice the luma's.)
float rt_apart(float3 a, float3 b) {
    return max(abs(a.x - b.x), 0.5f * max(abs(a.y - b.y), abs(a.z - b.z)));
}

// The frames a denoiser's memory holds: a mirror's place is told as finely as such a memory asks (rt_lobe_tells).
static const float kRtSlowFrames = 30.0f;

// ---- A lone bright ray among those about it, measured against the others alone: with the ray in its own mean and spread nothing was ever past them.
float rt_lone_room(float mean, float strays) {  // how far over the others' mean a ray is still one of them
    return 3.0f * strays + 0.1f * mean + 0.01f;
}

// A window of rays as another denoiser is handed them (rt_raw_hold.hlsl): how many, and the sums of their perceived lumas and of those squared.
struct RtRays {
    float first, square, count;
};
RtRays rt_rays(float first, float square, float count) {
    RtRays r;
    r.first = first;
    r.square = square;
    r.count = count;
    return r;
}
// The share of its light that one of them, `seen` its perceived luma, keeps: what stands further over the others than rt_lone_room is cut off. All of it where
// fewer than two others are there to say.
float rt_ray_kept(RtRays r, float seen) {
    const float n = max(r.count - 1.0f, 1.0f), mean = max((r.first - seen) / n, 0.0f), strays = sqrt(max((r.square - seen * seen) / n - mean * mean, 0.0f));
    const float most = mean + rt_lone_room(mean, strays);
    return r.count > 2.5f && seen > most ? (exp2(most) - 1.0f) / (exp2(seen) - 1.0f) : 1.0f;
}
// The same of a mirror's ray: a steady light (rt_mirror_steady) is no lone ray, however far it stands over those about it. It keeps all of itself and gives none away.
float rt_mirror_kept(RtRays r, float seen, bool steady) {
    return steady ? 1.0f : rt_ray_kept(r, seen);
}
// The share of it that goes to the window's rays: what was cut, as far as kRtLoneGives of the light the others have in all. More is a patch the window's size: a
// green ray of two whites given whole stood on dim gold as a green square, and the denoiser that follows kept it for a thing of the scene.
static const float kRtLoneGives = 0.1f;
float rt_ray_given(RtRays r, float seen, float kept) {
    const float mean = max((r.first - seen) / max(r.count - 1.0f, 1.0f), 0.0f), cut_ = (1.0f - kept) * (exp2(seen) - 1.0f);
    return (1.0f - kept) * min(kRtLoneGives * r.count * (exp2(mean) - 1.0f) / max(cut_, 1e-6f), 1.0f);
}

// The frames a length holds at `rate`, one at the least.
float rt_lasts(float frames, float rate) {
    return max(frames * rate, 1.0f);
}

// ---- The clear layer's memory (rt_clear_time.hlsl): kRtClearFrames where it stands still, down to kRtClearMovingFrames where what is seen in it moves over it by
// itself: waves that bend it, a fall's water, a mirrored thing that slides as the eye goes by. `slides`: by how many pixels, a sixtieth of a second for what the
// eye does. Under kRtSlidesLeast no pixel holds another's light; at kRtSlidesWhole a memory of eight spread a wave's glint over thirty pixels.
static const float kRtClearFrames = 8.0f, kRtClearMovingFrames = 2.5f;
static const float kRtSlidesLeast = 0.5f, kRtSlidesWhole = 4.0f;
float rt_clear_frames(float slides, float rate) {
    return rt_lasts(lerp(kRtClearFrames, kRtClearMovingFrames, smoothstep(kRtSlidesLeast, kRtSlidesWhole, slides)), rate);
}
// How much of that move a memory of `frames` tells of, 0 to 1 (the memory just begun, too: there is as little behind it). For the upscaler's mask.
float rt_clear_moved(float frames, float rate) {
    return saturate((kRtClearFrames * rate - frames) / ((kRtClearFrames - kRtClearMovingFrames) * rate));
}
// The upscaler's mask on a sea whose waves move: from kRtSeaMarkLeast to kRtSeaMarkMost, and none on a calm one; no less from a third of that move on.
static const float kRtSeaMarkLeast = 0.35f, kRtSeaMarkMost = 0.5f;
float rt_sea_mark(float frames, float rate) {
    const float moved = rt_clear_moved(frames, rate);
    return lerp(kRtSeaMarkLeast, kRtSeaMarkMost, moved) * saturate(3.0f * moved);
}

// How far a signal's shown light went in this frame where it is sure to be another (`changed`), 0 to 1: nothing under kRtWentLeast, whole from kRtWentWhole
// on, a light that halves or doubles (perceived). The upscalers' reactive mask takes it (rt_reactive.hlsl): a memory follows a light that changes slowly by
// itself, and a mark for all of a step that small threw the upscaler's history away wherever the light still settled, twice the unrest there was.
static const float kRtWentLeast = 0.1f, kRtWentWhole = 1.0f;
float rt_light_went(float3 slow, float3 was, float changed) {
    return saturate(changed) * saturate((rt_apart(rt_perceive(slow), rt_perceive(was)) - kRtWentLeast) / (kRtWentWhole - kRtWentLeast));
}

// ---- A spike: the most a ray may bring where one brings `usual`: kRtOutlier more of log(headroom + usual), headroom - 1 more again.
// The headroom is a white's worth down to kRtOutlierFloor, a thousandth of white, as the usual light falls to none (the air's froxels:
// rt_volume.hlsl; the clear layer: rt_clear_time.hlsl).
static const float kRtOutlier = 1.1f, kRtOutlierFloor = 0.001f, kRtOutlierDark = 4.0f;
float rt_outlier(float usual) {
    const float u = max(usual, 0.0f), headroom = clamp(kRtOutlierDark * u, kRtOutlierFloor, 1.0f);
    return (u + headroom) * exp(kRtOutlier) - headroom;
}

// ---- Two lights fused into one signal: how far off what brings it stands, by how much of the light each is.
float rt_fused_hit(float light_a, float hit_a, float light_b, float hit_b) {
    return (light_a * hit_a + light_b * hit_b) / max(light_a + light_b, 1e-6f);
}

// How wide the penumbra is that a round lamp of radius `size`, `away` from the surface, throws from an edge `stopped` along the way to it.
float rt_penumbra(float size, float stopped, float away) {
    return max(2.0f * size * stopped / max(away - stopped, 0.05f * away), 0.1f);
}
// The roughness a mirror's pixel is filtered by where its surface turns by `turn` (radians) within it: a bevel three pixels wide shows a
// whole room in each of them, a wide lobe for all the smoothness of its metal. None of that on a face that is flat or gently round.
static const float kRtCurvedLeast = 0.03f, kRtCurvedMost = 0.35f;
float rt_curved_rough(float rough, float turn) {
    return max(rough, min(sqrt(rough * rough + 0.5f * max(turn - kRtCurvedLeast, 0.0f)), kRtCurvedMost));
}
// Where a tap `by` pixels from the pixel goes, along one way of a picture `size` wide: past its edge, as far to the other side of the pixel. So at the picture's
// border and in its corners a disc has as many taps as in the middle. (The pixel itself where neither is on the picture.)
int rt_within(int pixel, int by, int size) {
    const int at = pixel + by, across = pixel - by;
    return at >= 0 && at < size ? at : across >= 0 && across < size ? across : pixel;
}

// What a mirror's ray met (ReflectHitInfo z): 1 where it moves by itself, 2 more where it changes by itself, 4 more where its light is `steady`
// (rt_mirror_steady).
float rt_met_told(bool moves, bool changes, bool steady) {
    return (moves ? 1.0f : 0.0f) + (changes ? 2.0f : 0.0f) + (steady ? 4.0f : 0.0f);
}
bool rt_met_moves(float told) {
    return (uint(told + 0.5f) & 1u) != 0u;
}
bool rt_met_changes(float told) {
    return (uint(told + 0.5f) & 2u) != 0u;
}
bool rt_met_steady(float told) {
    return told > 3.5f;
}
// Whether no chance is in the light a mirror's ray brings: the mirror is exact (its lobe under kRtSteadyRough, and no clear coat to draw between), and what a draw
// among the lamps laid on the thing met (`drawn`) is a small part of the light seen. A lamp's bulb, a star, a window are as bright there in every frame, however
// small; a wall that one lamp of many lights in a few frames is not.
static const float kRtSteadyRough = 0.06f, kRtSteadyDrawn = 0.25f;
bool rt_mirror_steady(float rough, bool coated, float drawn, float seen) {
    return rough < kRtSteadyRough && !coated && drawn <= kRtSteadyDrawn * seen;
}

// ---- A shadow's history (rt_sun.hlsl): each ray a coin toss, lit or not.
// Whether a pixel whose history holds `was` (under 0: none) is worth two tosses this frame (Ultra's: rt_sun.hlsl): in a penumbra or a
// tint. Where every ray of many frames fell one way a second one falls the same way. By the history alone, never by this frame's
// first toss: the two then bring the same light on average.
static const float kRtTossSettled = 0.004f;
bool rt_toss_twice(float was) {
    return was < 0.0f || (was > kRtTossSettled && was < 1.0f - kRtTossSettled);
}

// ---- A mirror image's place.
// How far behind a surface the image stands that a ray of `length` finds in it, seen along the view: as far as the ray is long in
// a plane, nearer in a bulge of curvature `curve` (one over its radius), a convex mirror's small near image: 1 / i = 1 / t + 2 / r.
// A ball's image taken for a plane's was looked for far off where it had stood, and none was found, or another's.
float rt_image_distance(float length_, float curve) {
    return length_ / (1.0f + 2.0f * max(curve, 0.0f) * length_);
}
// How much a surface bulges between two of its points `apart`, their normals `turn` apart: 0 for a hollow, and for a turn under
// what the stored normals can say (kRtTurnLeast), or a flat floor's rounding were a ball.
static const float kRtTurnLeast = 0.004f;
float rt_bulge(float3 apart, float3 turn) {
    const float along = dot(apart, turn);
    return dot(turn, turn) > kRtTurnLeast * kRtTurnLeast && along > 0.0f ? along / max(dot(apart, apart), 1e-6f) : 0.0f;
}
// A surface's bulge for its mirror image from its two ways on the screen (rt_bulge each; 0 where a way is not read): the flatter.
// The image stands far along a flat way as in a plane and slides with the eye as a plane's does, whatever the other way bends: a
// ring's face, round across and flat along it, read by the mean of its two ways put the image half its radius behind it, the history
// was taken where the surface stood, and the lamps and Mario it mirrored dragged round the Observatory's gold rings as he walked.
float rt_bulge_of(float one, float other) {
    return min(one, other);
}
// How the ray mirrored at a point goes elsewhere a step beside it, by the place it reaches `far_` on (across its own way `way`): `look` the eye's way to
// the point, `away` its distance, `n` its normal; `step_` along the surface, over which the normal turns by `turn` (Igehy 1999, "Tracing Ray
// Differentials").
float3 rt_mirror_step(float3 look, float away, float3 n, float3 step_, float3 turn, float3 way, float far_) {
    const float3 looks = (step_ - look * dot(look, step_)) / away;
    const float3 goes = step_ + (looks - (n * (dot(looks, n) + dot(look, turn)) + turn * dot(look, n)) * 2.0f) * far_;
    return goes - way * dot(way, goes);
}
// How far beside its own place the surface showed `seen` in the frame before, in steps (`across`, `down`: a pixel's, along the surface), whatever way it
// bends: round one way and flat the other as a ring, a hollow as a ring's inner wall. The steps whose mirrored ray meets `seen` again. All in the frame before's eye
// space: `on` the point's place then, `n` its normal, `turn_across` and `turn_down` how that turns over a step. One distance for the image
// (rt_image_distance) holds for a plane and for a ball: in a hollow it stands before the surface or past its focus, and read as a plane's the gold rings'
// inner walls were smeared round as the eye went by.
// Near a hollow's focus every step's ray meets the same place, and the answer ran off by hundreds of pixels, each pixel's elsewhere: grains of a lamp's
// image strewn over the rings. So the steps leave `flat` (a flat mirror's) only as far as the lobe can tell (`blurs`, rt_lobe_tells): kRtImageSteps of
// such a leave count for as much, a least square with a prior.
static const float kRtImageSteps = 8.0f;
// How far a lobe's place at `way` may slide a frame, unseen after the `frames` of a whole memory: half the rays of a GGX lobe turn by less than twice its
// alpha, and a quarter of that hides.
static const float kRtLobePart = 0.25f;
float rt_lobe_tells(float rough, float way, float frames) {
    return kRtLobePart / frames * 2.0f * rough * rough * way;
}
float2 rt_image_steps(float3 on, float3 n, float3 across, float3 down, float3 turn_across, float3 turn_down, float3 seen, float2 flat, float blurs) {
    const float away = max(length(on), 1e-3f), far_ = length(seen - on);
    const float3 look = on / away, way = look - n * (2.0f * dot(look, n));
    const float3 a = rt_mirror_step(look, away, n, across, turn_across, way, far_), b = rt_mirror_step(look, away, n, down, turn_down, way, far_);
    const float3 miss = seen - on - way * far_ - a * flat.x - b * flat.y;
    const float sure = (blurs / kRtImageSteps) * (blurs / kRtImageSteps);
    const float aa = dot(a, a) + sure, ab = dot(a, b), bb = dot(b, b) + sure, am = dot(a, miss), bm = dot(b, miss);
    const float det = max(aa * bb - ab * ab, 1e-6f * aa * bb + 1e-20f);
    return flat + float2(am * bb - bm * ab, bm * aa - am * ab) * (1.0f / det);
}
// The mirror image of the point `seen` in a surface through `on` facing `normal` with a bulge of `curve`: the plane's image, drawn
// toward the surface as it is nearer there (rt_image_distance).
float3 rt_mirrored(float3 seen, float3 on, float3 normal, float curve) {
    const float3 to = seen - on;
    const float far_ = length(to);
    return on + (to - normal * (2.0f * dot(to, normal))) * (rt_image_distance(far_, curve) / max(far_, 1e-6f));
}

// ---- A history read between its pixels.
// The shares of the four pixels in a row about a place `t` past the second (Catmull-Rom). Two pixels' straight mix, taken again
// each frame the picture moves, softens what it holds a little each time: a shadow line three pixels wide kept less than
// two thirds of its depth in a slow turn of the eye, and came back when the eye stood still.
float4 rt_cubic(float t) {
    const float a = t * t, b = a * t;
    return float4(a - 0.5f * (t + b), 1.0f - 2.5f * a + 1.5f * b, 0.5f * t + 2.0f * a - 1.5f * b, 0.5f * (b - a));
}

#endif  // NEBULA_RT_HISTORY_HLSLI
